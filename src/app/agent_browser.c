// The Browser tab: the page an agent thread's browser is on, as it changes. Its address and
// title, the pages it has open, and four buttons: Take Over (the calls wait and what the person
// does goes to the page, and nowhere else), Screenshot, Record, and Open in System Browser.
// Where the agent last pointed is marked "AGENT · browsing".
//
// The pictures are the browser's own (a screencast); a browser that gives none is asked for a
// picture after each change. Every thread's browser is moved on from here once a frame, the
// ones nothing uses are closed (ai.browser.idle_close), and a recording is written through
// browser/capture.h into the thread's folder.
#include "app/app.h"

#include "base/png.h"
#include "browser/browser.h"
#include "browser/capture.h"
#include "platform/os.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { THREADS_MAX = 64, POINTER_SHOWN_MS = 2500 };

typedef enum Hit { HIT_TAKE, HIT_SHOT, HIT_RECORD, HIT_SYSTEM, HIT_PAGE } Hit;

typedef struct Target {
    Hit kind;
    u32 index; // HIT_PAGE: which, from 1
    RectF rect;
} Target;

struct AgentBrowserView {
    Tab *tab;
    char thread[40]; // whose browser the tab shows
    char title[400]; // the tab's, as it was last set
    u32 texture;     // the page's picture, 0 for none
    u32 tex_w, tex_h;
    u64 frame_serial;
    RectF area, page; // of the tab, and of the picture in it
    Target targets[4 + BROWSER_PAGES_MAX];
    u32 target_count;
    i32 pressed;
    bool pressed_in_page;
    // A picture asked of a browser that sends none by itself, or by the person (kept).
    BrowserOp *shot;
    bool shot_kept;
    u64 shot_changes; // browser_changes when the last one was asked
    // The recording under way: one at a time.
    BrowserCapture *capture;
    char capture_thread[40];
    char capture_path[1400];
    bool capture_ending;
    u64 capture_frame;        // the serial of the last picture given to it
    char recorded_once[40];   // ai.browser.record started one for this thread's session
    char brought_forward[40]; // the thread the tab was last brought forward for
    bool was_working;
};

static struct AgentBrowserView *view_of(App *app) {
    if (!app->agent_browser) {
        app->agent_browser = calloc(1, sizeof *app->agent_browser);
        ASSERT(app->agent_browser);
        app->agent_browser->pressed = -1;
    }
    return app->agent_browser;
}

// The pane the tab is in, and where in it. NULL when it is in none.
static Pane *pane_of(App *app, const Tab *tab, u32 *index) {
    Pane *stack[64];
    u32 top = 0;
    stack[top++] = app->win->root_pane;
    while (top) {
        Pane *p = stack[--top];
        if (p->split) {
            if (top + 2 <= ARRAY_LEN(stack)) stack[top++] = p->a, stack[top++] = p->b;
            continue;
        }
        for (usize i = 0; i < p->tabs.len; i++)
            if (p->tabs.items[i] == tab) {
                *index = (u32)i;
                return p;
            }
    }
    return NULL;
}

static bool tab_visible(App *app, const Tab *tab) {
    u32 index;
    Pane *p = pane_of(app, tab, &index);
    return p && p->active == index;
}

bool agent_browser_is(const Tab *t) {
    return t && t->kind == TAB_BROWSER;
}

// The thread the tab shows, among those that have a browser.
static bool shown(App *app, AgentBrowserThread *out) {
    struct AgentBrowserView *v = app->agent_browser;
    AgentBrowserThread all[THREADS_MAX];
    u32 n = v ? agent_browser_threads(app, all, THREADS_MAX) : 0;
    for (u32 i = 0; i < n; i++)
        if (!strcmp(all[i].id, v->thread)) {
            *out = all[i];
            return true;
        }
    return false;
}

static bool current_page(Browser *b, BrowserPageInfo *out, u32 *number) {
    for (u32 i = 0; i < browser_page_count(b); i++)
        if (browser_page_info(b, i, out) && out->current) {
            if (number) *number = i + 1;
            return true;
        }
    return false;
}

static void drop_texture(App *app, struct AgentBrowserView *v) {
    if (v->texture) gfx_texture_free(app->win->renderer, v->texture);
    v->texture = 0;
    v->tex_w = v->tex_h = 0;
    v->frame_serial = 0;
}

static void set_texture(App *app, struct AgentBrowserView *v, const u8 *rgba, u32 w, u32 h) {
    if (v->texture) gfx_texture_free(app->win->renderer, v->texture);
    v->texture = gfx_texture_new(app->win->renderer, rgba, (int)w, (int)h);
    v->tex_w = w, v->tex_h = h;
    app->dirty = true;
}

// --- the recording ---------------------------------------------------------------------------

// False with why: one recording at a time, of a browser that runs.
static bool recording_start(App *app, const AgentBrowserThread *t, char *said, usize cap) {
    struct AgentBrowserView *v = view_of(app);
    if (v->capture) {
        snprintf(said, cap, "a recording of a browser is already under way");
        return false;
    }
    if (!browser_running(t->browser)) {
        snprintf(said, cap, "the thread's browser is not running: there is nothing to record");
        return false;
    }
    u32 w, h;
    char why[200] = "";
    ArenaMark scratch = scratch_begin(NULL);
    agent_web_browser(app, &w, &h);
    Str folder = str_fmt(scratch.arena, "%s/recordings", t->dir);
    os_make_dir(str_cstr(scratch.arena, folder));
    snprintf(v->capture_path, sizeof v->capture_path, "%.*s/%lld.mp4", STR_ARG(folder),
             (long long)os_wall_ms());
    v->capture = capture_start(v->capture_path, w, h, app->settings.record.ffmpeg, NULL, NULL, why,
                               sizeof why);
    scratch_end(scratch);
    if (!v->capture) {
        snprintf(said, cap, "the browser is not recorded: %s", why);
        return false;
    }
    snprintf(v->capture_thread, sizeof v->capture_thread, "%s", t->id);
    v->capture_ending = false;
    v->capture_frame = 0;
    browser_watch(t->browser, true);
    browser_record(t->browser, v->capture);
    app->dirty = true;
    return true;
}

static void recording_stop(App *app) {
    struct AgentBrowserView *v = view_of(app);
    if (!v->capture || v->capture_ending) return;
    AgentBrowserThread all[THREADS_MAX];
    u32 n = agent_browser_threads(app, all, THREADS_MAX);
    for (u32 i = 0; i < n; i++)
        if (!strcmp(all[i].id, v->capture_thread)) browser_record(all[i].browser, NULL);
    capture_finish(v->capture, os_now_ns());
    v->capture_ending = true;
    app->dirty = true;
}

// The file is written: a line in the conversation says where, for the person alone.
static void recording_tick(App *app) {
    struct AgentBrowserView *v = app->agent_browser;
    if (!v || !v->capture || !v->capture_ending || !capture_done(v->capture)) return;
    char why[200] = "";
    ArenaMark scratch = scratch_begin(NULL);
    if (capture_failed(v->capture, why, sizeof why)) {
        app_set_status(app, "the recording of the browser failed: %s", why);
    } else {
        agent_browser_note(app, v->capture_thread,
                           str_fmt(scratch.arena, "Recorded the browser: %s", v->capture_path));
        app_set_status(app, "the browser was recorded as %s", v->capture_path);
    }
    scratch_end(scratch);
    capture_free(v->capture);
    v->capture = NULL;
    v->capture_thread[0] = 0;
    app->dirty = true;
}

bool agent_browser_recording(App *app) {
    struct AgentBrowserView *v = app->agent_browser;
    return v && v->capture && !v->capture_ending;
}

// --- pictures asked for ----------------------------------------------------------------------

static void shot_ask(struct AgentBrowserView *v, Browser *b, bool kept) {
    if (v->shot) return;
    BrowserCall call = {.kind = BROWSER_SCREENSHOT};
    v->shot = browser_start(b, &call);
    v->shot_kept = kept;
    v->shot_changes = browser_changes(b);
}

static void shot_drop(struct AgentBrowserView *v) {
    browser_op_free(v->shot);
    v->shot = NULL;
}

static void shot_tick(App *app, const AgentBrowserThread *t) {
    struct AgentBrowserView *v = app->agent_browser;
    if (!v->shot || browser_op_poll(v->shot)) return;
    BrowserResult r;
    browser_op_result(v->shot, &r);
    ArenaMark scratch = scratch_begin(NULL);
    if (r.failed && v->shot_kept) {
        app_set_status(app, "no picture of the page: %.*s", (int)MIN(r.text.len, 200), r.text.ptr);
    } else if (!r.failed && v->shot_kept) {
        Str folder = str_fmt(scratch.arena, "%s/screenshots", t->dir);
        os_make_dir(str_cstr(scratch.arena, folder));
        const char *path =
            str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/%lld.png", STR_ARG(folder),
                                            (long long)os_wall_ms()));
        if (capture_save(path, r.png))
            app_set_status(app, "the page's picture is %s", path);
        else
            app_set_status(app, "the page's picture could not be written to %s", path);
    } else if (!r.failed) {
        int w = 0, h = 0;
        u8 *rgba = png_decode(r.png, &w, &h);
        if (rgba && w > 0 && h > 0) set_texture(app, v, rgba, (u32)w, (u32)h);
        free(rgba);
    }
    scratch_end(scratch);
    shot_drop(v);
}

// --- once a frame ----------------------------------------------------------------------------

static void show_tab(App *app, const char *thread, bool take_focus);

void agent_browser_tick(App *app) {
    AgentBrowserThread all[THREADS_MAX];
    u32 n = agent_browser_threads(app, all, THREADS_MAX);
    struct AgentBrowserView *v = app->agent_browser;
    if (!n && !v) return;
    v = view_of(app);
    u32 idle_close = agent_web_browser_idle_close(app);
    bool visible = v->tab && tab_visible(app, v->tab);
    bool found = false;
    for (u32 i = 0; i < n; i++) {
        AgentBrowserThread *t = &all[i];
        Browser *b = t->browser;
        bool is_shown = !strcmp(t->id, v->thread);
        browser_poll(b);
        if (is_shown) {
            found = true;
            browser_watch(b, visible || (v->capture && !strcmp(v->capture_thread, t->id)));
            shot_tick(app, t);
        }
        // ai.browser.record: each session of a thread's browser, from its first page.
        if (agent_web_browser_records(app) && browser_running(b) && !v->capture &&
            strcmp(v->recorded_once, t->id) != 0) {
            snprintf(v->recorded_once, sizeof v->recorded_once, "%s", t->id);
            char why[240] = "";
            if (!recording_start(app, t, why, sizeof why)) app_set_status(app, "%s", why);
        }
        if (!browser_running(b) && !strcmp(v->recorded_once, t->id)) v->recorded_once[0] = 0;
        // The agent of the thread shown starts browsing: the tab comes forward when it is
        // followed, and the keyboard stays where it is.
        if (t->current && browser_busy(b) && agent_following(app) &&
            strcmp(v->brought_forward, t->id) != 0) {
            snprintf(v->brought_forward, sizeof v->brought_forward, "%s", t->id);
            show_tab(app, t->id, false);
        }
        if (t->current && !t->working) v->brought_forward[0] = 0;
        bool recorded = v->capture && !strcmp(v->capture_thread, t->id);
        if (recorded && !browser_running(b)) recording_stop(app);
        if (idle_close && browser_running(b) && !browser_busy(b) && !browser_taken_over(b) &&
            !recorded && !(is_shown && v->shot) && browser_idle_ms(b) > (u64)idle_close * 1000) {
            browser_stop(b);
            app->dirty = true;
        }
    }
    recording_tick(app);
    if (!found) {
        // The thread is gone, or has no browser any more.
        if (v->shot) shot_drop(v);
        if (v->texture) drop_texture(app, v), app->dirty = true;
        return;
    }
    AgentBrowserThread t;
    if (!shown(app, &t)) return;
    u64 serial;
    const u8 *pixels;
    u32 w, h;
    if (browser_frame(t.browser, &serial, &pixels, &w, &h)) {
        if (serial != v->frame_serial && visible) {
            v->frame_serial = serial;
            set_texture(app, v, pixels, w, h);
        }
    } else if (visible && browser_running(t.browser) && !browser_busy(t.browser) && !v->shot &&
               browser_changes(t.browser) != v->shot_changes && browser_page_count(t.browser)) {
        // No screencast from this browser: a picture after each change.
        shot_ask(v, t.browser, false);
    }
    if (!browser_running(t.browser) && v->texture) drop_texture(app, v), app->dirty = true;
    // The agent's pointer fades by itself: frames while it shows.
    f32 x, y;
    u64 ago;
    if (visible && browser_pointer(t.browser, &x, &y, &ago) && ago < POINTER_SHOWN_MS)
        app->animating = true;
    // The tab is named after the thread. A tab shows what follows the last slash of its
    // name, as for a file's path, so a slash of the thread's title (an address the person
    // wrote) is written as the division slash, which looks the same and is none.
    char title[400] = "Browser \xc2\xb7 ";
    usize at = strlen(title);
    for (const char *c = t.title[0] ? t.title : "New thread"; *c && at + 4 < sizeof title; c++) {
        if (*c == '/')
            at += (usize)snprintf(title + at, sizeof title - at, "\xe2\x88\x95");
        else
            title[at++] = *c;
    }
    title[at] = 0;
    if (v->tab && strcmp(title, v->title) != 0) {
        snprintf(v->title, sizeof v->title, "%s", title);
        free(v->tab->od->title);
        v->tab->od->title = strdup(title);
        ASSERT(v->tab->od->title);
        app->dirty = true;
    }
}

// A call of an agent is its thread at work, which is asked about elsewhere; here, what the tab
// itself started and what the person did to a page they took over.
bool agent_browser_busy(App *app) {
    struct AgentBrowserView *v = app->agent_browser;
    if (!v) return false;
    AgentBrowserThread t;
    if (shown(app, &t) && browser_settling(t.browser)) return true;
    return v->shot || (v->capture && v->capture_ending);
}

// --- the tab ---------------------------------------------------------------------------------

static void show_tab(App *app, const char *thread, bool take_focus) {
    struct AgentBrowserView *v = view_of(app);
    if (strcmp(v->thread, thread) != 0) {
        // Another thread's browser: what was asked of the one shown is given up.
        AgentBrowserThread was;
        if (shown(app, &was))
            browser_watch(was.browser, v->capture && !strcmp(v->capture_thread, was.id));
        if (v->shot) shot_drop(v);
        drop_texture(app, v);
        snprintf(v->thread, sizeof v->thread, "%s", thread);
        v->shot_changes = 0;
    }
    Pane *keep_pane = app->win->active_pane;
    Focus keep_focus = app->win->focus;
    u32 index;
    Pane *pane = v->tab ? pane_of(app, v->tab, &index) : NULL;
    if (pane) {
        app_activate(app, pane, index);
    } else {
        OpenDoc *od = app_add_virtual(app, doc_new(1), "Browser");
        Tab *t = app_show_doc(app, od);
        t->kind = TAB_BROWSER;
        v->tab = t;
        v->title[0] = 0;
    }
    if (take_focus) {
        app->win->focus = FOCUS_EDITOR;
    } else {
        app->win->active_pane = keep_pane;
        app->win->focus = keep_focus;
    }
    app->dirty = true;
}

void agent_browser_tab_free(App *app, Tab *t) {
    struct AgentBrowserView *v = app->agent_browser;
    if (!v || v->tab != t) return;
    AgentBrowserThread at;
    if (shown(app, &at)) {
        // A page nobody looks at is not taken over, and its pictures are not asked for.
        browser_take_over(at.browser, false);
        browser_watch(at.browser, v->capture && !strcmp(v->capture_thread, at.id));
    }
    if (v->shot) shot_drop(v);
    drop_texture(app, v);
    v->tab = NULL;
    v->target_count = 0;
    v->pressed = -1;
}

void agent_browser_thread_gone(App *app, const char *thread) {
    struct AgentBrowserView *v = app->agent_browser;
    if (!v) return;
    if (v->capture && !strcmp(v->capture_thread, thread)) {
        // Its folder is about to be removed: the file is given up with it.
        AgentBrowserThread all[THREADS_MAX];
        u32 n = agent_browser_threads(app, all, THREADS_MAX);
        for (u32 i = 0; i < n; i++)
            if (!strcmp(all[i].id, thread)) browser_record(all[i].browser, NULL);
        capture_finish(v->capture, os_now_ns());
        capture_free(v->capture);
        v->capture = NULL;
        v->capture_thread[0] = 0;
    }
    if (!strcmp(v->thread, thread)) {
        if (v->shot) shot_drop(v);
        v->thread[0] = 0;
    }
}

void agent_browser_shutdown(App *app) {
    struct AgentBrowserView *v = app->agent_browser;
    if (!v) return;
    if (v->shot) shot_drop(v);
    if (v->capture) {
        AgentBrowserThread all[THREADS_MAX];
        u32 n = agent_browser_threads(app, all, THREADS_MAX);
        for (u32 i = 0; i < n; i++) browser_record(all[i].browser, NULL);
        if (!v->capture_ending) capture_finish(v->capture, os_now_ns());
        capture_free(v->capture);
    }
    if (v->texture && app->win) gfx_texture_free(app->win->renderer, v->texture);
    free(v);
    app->agent_browser = NULL;
}

// --- actions ---------------------------------------------------------------------------------

// The thread an action is about: the one the tab shows when the tab is in front, else the one
// in the agent panel.
static bool acted_on(App *app, AgentBrowserThread *out) {
    struct AgentBrowserView *v = view_of(app);
    AgentBrowserThread all[THREADS_MAX];
    u32 n = agent_browser_threads(app, all, THREADS_MAX);
    bool in_front = v->tab && app_active_tab(app) == v->tab;
    for (u32 i = 0; i < n; i++)
        if (in_front ? !strcmp(all[i].id, v->thread) : all[i].current) {
            *out = all[i];
            return true;
        }
    return false;
}

static void say_no_browser(App *app) {
    u32 w, h;
    if (!agent_web_browser(app, &w, &h))
        app_set_status(app, "no browser for the agents: %s", agent_web_browser_why(app));
    else
        app_set_status(app,
                       "this thread has no browser yet: its agent opens one with browser_open");
}

// Ends a thread's browser; its profile stays. False with why while a call is using it.
static bool close_browser(App *app, const AgentBrowserThread *t, char *why, usize cap) {
    struct AgentBrowserView *v = view_of(app);
    bool own_shot = v->shot && !strcmp(v->thread, t->id);
    if (browser_busy(t->browser) && !own_shot) {
        snprintf(why, cap, "the browser is in use: stop the thread first");
        return false;
    }
    if (v->capture && !strcmp(v->capture_thread, t->id)) recording_stop(app);
    if (own_shot) shot_drop(v);
    browser_take_over(t->browser, false);
    browser_stop(t->browser);
    app->dirty = true;
    return true;
}

static bool thread_of(App *app, const char *id, AgentBrowserThread *out) {
    AgentBrowserThread all[THREADS_MAX];
    u32 n = agent_browser_threads(app, all, THREADS_MAX);
    for (u32 i = 0; i < n; i++)
        if (!strcmp(all[i].id, id)) {
            *out = all[i];
            return true;
        }
    return false;
}

bool agent_browser_record_of(App *app, const char *id, bool on, char *why, usize cap) {
    struct AgentBrowserView *v = view_of(app);
    AgentBrowserThread t;
    if (!thread_of(app, id, &t)) {
        snprintf(why, cap, "the thread has no browser yet: open a page first");
        return false;
    }
    if (on) return recording_start(app, &t, why, cap);
    if (!v->capture || strcmp(v->capture_thread, id) != 0) {
        snprintf(why, cap, "the thread's browser is not being recorded");
        return false;
    }
    recording_stop(app);
    return true;
}

bool agent_browser_close_thread(App *app, const char *id, char *why, usize cap) {
    AgentBrowserThread t;
    if (!thread_of(app, id, &t)) {
        snprintf(why, cap, "the thread has no browser");
        return false;
    }
    return close_browser(app, &t, why, cap);
}

void act_agent_browser(App *app, int what, int b) {
    UNUSED(b);
    struct AgentBrowserView *v = view_of(app);
    AgentBrowserThread t;
    char why[240] = "";
    bool has = acted_on(app, &t);
    switch (what) {
    case AGENT_BROWSER_SHOW:
        // The tab opens even before there is a browser: it says what is missing.
        show_tab(app, has ? t.id : agent_current_thread(app), true);
        break;
    case AGENT_BROWSER_TAKE_OVER:
        if (!has || !browser_running(t.browser)) {
            say_no_browser(app);
            break;
        }
        show_tab(app, t.id, true);
        browser_take_over(t.browser, !browser_taken_over(t.browser));
        app_set_status(app, browser_taken_over(t.browser)
                                ? "the page is yours: the agent waits, and nothing you type is kept"
                                : "the page is the agent's again");
        break;
    case AGENT_BROWSER_SCREENSHOT:
        if (!has || !browser_running(t.browser)) {
            say_no_browser(app);
            break;
        }
        show_tab(app, t.id, false);
        if (v->shot) shot_drop(v);
        shot_ask(v, t.browser, true);
        break;
    case AGENT_BROWSER_RECORD:
        if (agent_browser_recording(app)) {
            recording_stop(app);
        } else if (!has) {
            say_no_browser(app);
        } else if (!recording_start(app, &t, why, sizeof why)) {
            app_set_status(app, "%s", why);
        }
        break;
    case AGENT_BROWSER_CLOSE:
        if (!has) {
            say_no_browser(app);
        } else if (!close_browser(app, &t, why, sizeof why)) {
            app_set_status(app, "%s", why);
        } else {
            app_set_status(app, "the thread's browser was closed; its profile is kept");
        }
        break;
    }
    app->dirty = true;
}

bool agent_browser_enabled(App *app, const char *action) {
    AgentBrowserThread t;
    bool has = acted_on(app, &t) && browser_running(t.browser);
    if (!strcmp(action, "agent-browser-show")) return true;
    if (!strcmp(action, "agent-browser-record")) return has || agent_browser_recording(app);
    return has;
}

bool agent_browser_checked(App *app, const char *action) {
    AgentBrowserThread t;
    if (!strcmp(action, "agent-browser-record")) return agent_browser_recording(app);
    if (!strcmp(action, "agent-browser-take-over"))
        return acted_on(app, &t) && browser_taken_over(t.browser);
    return false;
}

// --- drawing ---------------------------------------------------------------------------------

static void add_target(struct AgentBrowserView *v, Hit kind, u32 index, RectF rect) {
    if (v->target_count < ARRAY_LEN(v->targets))
        v->targets[v->target_count++] = (Target){kind, index, rect};
}

static f32 button(App *app, struct AgentBrowserView *v, Hit kind, const char *label, f32 right,
                  f32 y, f32 h, u32 state) {
    Str text = str_from_cstr(label);
    f32 w = ui_button_width(app, text, state);
    RectF box = {right - w, y, w, h};
    ui_button(app, box, text, UI_BUTTON_FLAT, state);
    add_target(v, kind, 0, box);
    return box.x - px(app, UI_GAP);
}

static void message(App *app, RectF area, const char *line, const char *second) {
    FontSet *ui = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(ui);
    f32 y = area.y + area.h * 0.4f;
    Str a = str_from_cstr(line), b = str_from_cstr(second);
    draw_text(app->win->renderer, ui, a, area.x + (area.w - text_width(ui, a)) * 0.5f,
              y + m.baseline, g_theme.text, area.x, area.x + area.w);
    draw_text(app->win->renderer, ui, b, area.x + (area.w - text_width(ui, b)) * 0.5f,
              y + m.line_height * 1.5f + m.baseline, g_theme.dim, area.x, area.x + area.w);
}

void agent_browser_draw(App *app, Tab *tab, RectF area) {
    UNUSED(tab);
    struct AgentBrowserView *v = view_of(app);
    Renderer *r = app->win->renderer;
    FontSet *ui = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(ui);
    ArenaMark scratch = scratch_begin(NULL);
    v->area = area;
    v->target_count = 0;
    v->page = (RectF){0};
    gfx_rect(r, area, g_theme.background);
    gfx_clip(r, &area);

    AgentBrowserThread t;
    bool has = shown(app, &t);
    bool running = has && browser_running(t.browser);
    bool taken = running && browser_taken_over(t.browser);
    BrowserPageInfo page = {0};
    u32 number = 0;
    bool on_page = running && current_page(t.browser, &page, &number);

    // The bar: the pages, the address and the title, then the buttons from the right.
    f32 inset = px(app, UI_INSET), bar_h = m.line_height + 2 * px(app, UI_PAD);
    RectF bar = {area.x, area.y, area.w, bar_h};
    gfx_rect(r, bar, g_theme.panel);
    gfx_rect(r, (RectF){bar.x, bar.y + bar.h - px(app, 1), bar.w, px(app, 1)},
             g_theme.panel_border);
    f32 by = bar.y + inset, bh = bar.h - 2 * inset;
    f32 right = bar.x + bar.w - px(app, UI_PANEL_PAD);
    u32 off = running ? 0 : UI_DISABLED;
    right = button(app, v, HIT_SYSTEM, "Open in System Browser", right, by, bh,
                   on_page ? 0 : UI_DISABLED);
    right = button(app, v, HIT_RECORD, agent_browser_recording(app) ? "Stop Recording" : "Record",
                   right, by, bh,
                   (agent_browser_recording(app) ? UI_ON : 0) |
                       (running || agent_browser_recording(app) ? 0 : UI_DISABLED));
    right = button(app, v, HIT_SHOT, "Screenshot", right, by, bh, off);
    right = button(app, v, HIT_TAKE, taken ? "Hand Back" : "Take Over", right, by, bh,
                   (taken ? UI_ON : 0) | off);
    f32 x = bar.x + px(app, UI_PANEL_PAD);
    u32 pages = running ? browser_page_count(t.browser) : 0;
    for (u32 i = 0; pages > 1 && i < pages; i++) {
        char label[8];
        snprintf(label, sizeof label, "%u", i + 1);
        Str text = str_from_cstr(label);
        f32 w = ui_button_width(app, text, 0);
        RectF box = {x, by, w, bh};
        ui_button(app, box, text, UI_BUTTON_FLAT, i + 1 == number ? UI_ON : 0);
        add_target(v, HIT_PAGE, i + 1, box);
        x += w + px(app, UI_GAP);
    }
    if (on_page && right > x) {
        f32 baseline = bar.y + px(app, UI_PAD) + m.baseline;
        Str url = text_fit(scratch.arena, ui, str_from_cstr(page.url), (right - x) * 0.6f);
        f32 after = draw_text(r, ui, url, x, baseline, g_theme.text, x, right);
        Str title = text_fit(scratch.arena, ui, str_from_cstr(page.title),
                             right - after - 2 * px(app, UI_GAP));
        draw_text(r, ui, title, after + 2 * px(app, UI_GAP), baseline, g_theme.dim, x, right);
    }

    // The page, as large as fits with its shape kept.
    RectF room = {area.x, area.y + bar_h, area.w, area.h - bar_h};
    u32 w, h;
    if (!has || !running) {
        const char *program = agent_web_browser(app, &w, &h);
        if (!program)
            message(app, room, "No browser for the agents", agent_web_browser_why(app));
        else if (has && browser_failure(t.browser)[0])
            message(app, room, "The browser is not running", browser_failure(t.browser));
        else
            message(app, room, "This thread has no page open",
                    "Its agent opens one with browser_open, when a task needs a browser.");
    } else if (!v->texture) {
        message(app, room, page.loading ? "Loading..." : "Waiting for the page's picture", "");
    } else {
        f32 pad = px(app, UI_PANEL_PAD);
        f32 scale = MIN((room.w - 2 * pad) / (f32)v->tex_w, (room.h - 2 * pad) / (f32)v->tex_h);
        scale = MAX(scale, 0.01f);
        f32 pw = roundf((f32)v->tex_w * scale), ph = roundf((f32)v->tex_h * scale);
        v->page = (RectF){roundf(room.x + (room.w - pw) * 0.5f), roundf(room.y + pad), pw, ph};
        gfx_image(r, v->texture, v->page);
        Color edge = taken ? g_theme.accent : g_theme.panel_border;
        f32 line = px(app, taken ? 2 : 1);
        gfx_rect_styled(r,
                        (RectF){v->page.x - line, v->page.y - line, pw + 2 * line, ph + 2 * line},
                        (Color){0}, px(app, UI_RADIUS_MARK), line, edge);
        // Whose page it is now: the agent's, with where it last pointed, or the person's.
        f32 ax, ay;
        u64 ago;
        u32 vw, vh;
        agent_web_browser(app, &vw, &vh);
        f32 badge_h = m.line_height + px(app, 4);
        if (taken) {
            Str label = S("YOU \xc2\xb7 the agent waits");
            RectF box = {v->page.x + px(app, UI_GAP), v->page.y + px(app, UI_GAP),
                         ui_badge_width(app, label), badge_h};
            ui_badge(app, box, label, g_theme.accent, true);
        } else if (browser_pointer(t.browser, &ax, &ay, &ago) && ago < POINTER_SHOWN_MS && vw &&
                   vh) {
            f32 sx = v->page.x + ax / (f32)vw * pw, sy = v->page.y + ay / (f32)vh * ph;
            f32 fade = 1.0f - (f32)ago / (f32)POINTER_SHOWN_MS;
            f32 dot = px(app, 14);
            gfx_rect_styled(r, (RectF){sx - dot * 0.5f, sy - dot * 0.5f, dot, dot},
                            color_alpha(g_theme.accent, 0.35f * fade), dot * 0.5f, px(app, 2),
                            color_alpha(g_theme.accent, fade));
            Str label = S("AGENT \xc2\xb7 browsing");
            f32 lw = ui_badge_width(app, label);
            RectF box = {MIN(sx + dot, v->page.x + pw - lw),
                         MIN(sy + dot * 0.5f, v->page.y + ph - badge_h), lw, badge_h};
            ui_badge(app, box, label, g_theme.accent, true);
        } else if (t.working && browser_busy(t.browser)) {
            Str label = S("AGENT \xc2\xb7 browsing");
            RectF box = {v->page.x + px(app, UI_GAP), v->page.y + px(app, UI_GAP),
                         ui_badge_width(app, label), badge_h};
            ui_badge(app, box, label, g_theme.accent, false);
        }
        if (page.dialog) {
            Str label = S("A dialog of the page waits for an answer");
            RectF box = {v->page.x + (pw - ui_badge_width(app, label)) * 0.5f,
                         v->page.y + ph * 0.5f, ui_badge_width(app, label), badge_h};
            ui_badge(app, box, label, g_theme.warn, true);
        }
    }
    gfx_clip(r, NULL);
    scratch_end(scratch);
}

// --- input -----------------------------------------------------------------------------------

static i32 target_at(const struct AgentBrowserView *v, f32 x, f32 y) {
    for (u32 i = 0; i < v->target_count; i++)
        if (rect_contains(v->targets[i].rect, x, y)) return (i32)i;
    return -1;
}

// A point of the tab as a point of the page. False outside the picture.
static bool to_page(App *app, const struct AgentBrowserView *v, f32 x, f32 y, f32 *px_out,
                    f32 *py_out) {
    u32 w, h;
    if (v->page.w <= 0 || v->page.h <= 0 || !rect_contains(v->page, x, y)) return false;
    agent_web_browser(app, &w, &h);
    *px_out = (x - v->page.x) / v->page.w * (f32)w;
    *py_out = (y - v->page.y) / v->page.h * (f32)h;
    return true;
}

static bool taken_over(App *app, AgentBrowserThread *t) {
    return shown(app, t) && browser_running(t->browser) && browser_taken_over(t->browser);
}

void agent_browser_mouse_down(App *app, Tab *tab, const Event *ev) {
    UNUSED(tab);
    struct AgentBrowserView *v = view_of(app);
    AgentBrowserThread t;
    f32 x, y;
    app->win->focus = FOCUS_EDITOR;
    v->pressed = ev->button == 1 ? target_at(v, ev->x, ev->y) : -1;
    v->pressed_in_page = false;
    if (v->pressed < 0 && ev->button == 1 && taken_over(app, &t) &&
        to_page(app, v, ev->x, ev->y, &x, &y)) {
        v->pressed_in_page = true;
        browser_mouse(t.browser, BROWSER_MOUSE_DOWN, x, y, MAX(ev->clicks, 1), ev->mods);
    }
}

void agent_browser_mouse_up(App *app, Tab *tab, f32 mx, f32 my) {
    UNUSED(tab);
    struct AgentBrowserView *v = view_of(app);
    AgentBrowserThread t;
    if (v->pressed_in_page) {
        v->pressed_in_page = false;
        f32 x, y;
        // Let go outside the picture: at its nearest edge.
        f32 cx = CLAMP(mx, v->page.x, v->page.x + v->page.w - 1),
            cy = CLAMP(my, v->page.y, v->page.y + v->page.h - 1);
        if (taken_over(app, &t) && to_page(app, v, cx, cy, &x, &y))
            browser_mouse(t.browser, BROWSER_MOUSE_UP, x, y, 1, 0);
        return;
    }
    i32 at = target_at(v, mx, my), pressed = v->pressed;
    v->pressed = -1;
    if (at < 0 || at != pressed) return;
    Target hit = v->targets[at];
    bool has = shown(app, &t) && browser_running(t.browser);
    BrowserPageInfo page;
    switch (hit.kind) {
    case HIT_TAKE:
        act_agent_browser(app, AGENT_BROWSER_TAKE_OVER, 0);
        break;
    case HIT_SHOT:
        act_agent_browser(app, AGENT_BROWSER_SCREENSHOT, 0);
        break;
    case HIT_RECORD:
        act_agent_browser(app, AGENT_BROWSER_RECORD, 0);
        break;
    case HIT_SYSTEM:
        if (has && current_page(t.browser, &page, NULL) && strncmp(page.url, "http", 4) == 0)
            window_open_url(app->win->window, page.url);
        break;
    case HIT_PAGE:
        // Which page the agent is on is the agent's: the list says it, a click does not move it.
        app_set_status(app, "page %u of the thread's browser", hit.index);
        break;
    }
    app->dirty = true;
}

void agent_browser_mouse_move(App *app, f32 mx, f32 my) {
    struct AgentBrowserView *v = app->agent_browser;
    AgentBrowserThread t;
    f32 x, y;
    if (!v || !v->tab || app_active_tab(app) != v->tab) return;
    if (taken_over(app, &t) && to_page(app, v, mx, my, &x, &y))
        browser_mouse(t.browser, BROWSER_MOUSE_MOVE, x, y, 0, 0);
}

void agent_browser_scroll(App *app, Tab *tab, const Event *ev) {
    UNUSED(tab);
    struct AgentBrowserView *v = view_of(app);
    AgentBrowserThread t;
    f32 x, y;
    if (taken_over(app, &t) && to_page(app, v, ev->x, ev->y, &x, &y))
        browser_wheel(t.browser, x, y, ev->scroll_x, ev->scroll_y);
}

// While the person has the page and the tab has the keyboard, what they type is the page's:
// it goes to the browser and nowhere else, not to a keymap, a macro or the keystrokes shown.
// Keys with Cmd, or with Ctrl and Shift together, stay the editor's, so that its commands are
// still at hand.
bool agent_browser_takes_keys(App *app) {
    struct AgentBrowserView *v = app->agent_browser;
    AgentBrowserThread t;
    return v && v->tab && app->win->focus == FOCUS_EDITOR && app_active_tab(app) == v->tab &&
           !app->win->picker.open && taken_over(app, &t);
}

static bool editors_key(u32 mods) {
    return (mods & MOD_SUPER) || ((mods & MOD_CTRL) && (mods & MOD_SHIFT));
}

bool agent_browser_key(App *app, const Event *ev, bool down) {
    AgentBrowserThread t;
    if (!agent_browser_takes_keys(app) || editors_key(ev->mods) || !shown(app, &t)) return false;
    browser_key(t.browser, ev->key, ev->mods, down);
    return true;
}

bool agent_browser_text(App *app, const Event *ev) {
    AgentBrowserThread t;
    if (!agent_browser_takes_keys(app) || !shown(app, &t)) return false;
    browser_text(t.browser, str_from_cstr(ev->text));
    return true;
}

// --- for scripted tests ----------------------------------------------------------------------

Str agent_browser_state(App *app, Arena *arena) {
    struct AgentBrowserView *v = app->agent_browser;
    AgentBrowserThread all[THREADS_MAX];
    u32 n = agent_browser_threads(app, all, THREADS_MAX), w, h;
    const char *program = agent_web_browser(app, &w, &h);
    Str out = str_fmt(arena, "browser:%s viewport:%ux%u tab:%s recording:%s",
                      program ? "found" : "none", w, h, v && v->tab ? "open" : "closed",
                      !v || !v->capture   ? "no"
                      : v->capture_ending ? "ending"
                                          : "yes");
    if (!program) out = str_fmt(arena, "%.*s why:%s", STR_ARG(out), agent_web_browser_why(app));
    for (u32 i = 0; i < n; i++) {
        Browser *b = all[i].browser;
        BrowserPageInfo page = {0};
        u32 number = 0;
        current_page(b, &page, &number);
        bool is_shown = v && !strcmp(v->thread, all[i].id);
        out = str_fmt(arena,
                      "%.*s\nthread:\"%s\"%s%s running:%s pages:%u page:%u url:%s title:\"%s\" "
                      "taken-over:%s dialog:%s loading:%s busy:%s",
                      STR_ARG(out), all[i].title, all[i].current ? " current" : "",
                      is_shown ? " shown" : "", browser_running(b) ? "yes" : "no",
                      browser_page_count(b), number, page.url[0] ? page.url : "-", page.title,
                      browser_taken_over(b) ? "yes" : "no", page.dialog ? "yes" : "no",
                      page.loading ? "yes" : "no", browser_busy(b) ? "yes" : "no");
        if (is_shown) out = str_fmt(arena, "%.*s picture:%ux%u", STR_ARG(out), v->tex_w, v->tex_h);
        if (browser_failure(b)[0])
            out = str_fmt(arena, "%.*s failure:%s", STR_ARG(out), browser_failure(b));
    }
    return out;
}

bool agent_browser_target(App *app, Str what, Str arg, RectF *out) {
    static const struct {
        const char *name;
        Hit kind;
    } k_names[] = {{"browser-take-over", HIT_TAKE},
                   {"browser-screenshot", HIT_SHOT},
                   {"browser-record", HIT_RECORD},
                   {"browser-system", HIT_SYSTEM}};
    struct AgentBrowserView *v = app->agent_browser;
    if (!v || !v->tab) return false;
    if (str_eq(what, S("browser-page"))) {
        // A point of the page, in its own points: "X,Y".
        char buf[40];
        unsigned x, y;
        u32 w, h;
        snprintf(buf, sizeof buf, "%.*s", (int)MIN(arg.len, sizeof buf - 1), arg.ptr);
        agent_web_browser(app, &w, &h);
        if (sscanf(buf, "%u,%u", &x, &y) != 2 || v->page.w <= 0 || x >= w || y >= h) return false;
        *out = (RectF){v->page.x + (f32)x / (f32)w * v->page.w,
                       v->page.y + (f32)y / (f32)h * v->page.h, 1, 1};
        return true;
    }
    for (usize k = 0; k < ARRAY_LEN(k_names); k++) {
        if (!str_eq(what, str_from_cstr(k_names[k].name))) continue;
        for (u32 i = 0; i < v->target_count; i++)
            if (v->targets[i].kind == k_names[k].kind) {
                *out = v->targets[i].rect;
                return true;
            }
    }
    return false;
}
