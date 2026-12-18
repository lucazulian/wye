// Whether there is a Wye newer than this one (net/update.h): asked of the hosting service in
// the background, once for the process whatever its windows, when Wye starts and once a day
// after that. "updates.channel" says what is asked: the latest release, or the commits of the
// main branch this build lacks. What is found is an item of the status bar and, from it, a
// card with what is new and what to do about it. Nothing is downloaded or installed.
//
// A window nobody sees (a script, a test, a screenshot, a benchmark) never asks by itself:
// only check-for-updates does there.
#include "app/app.h"

#include "net/http.h"
#include "net/update.h"
#include "version.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UPDATE_COMMAND "git pull && make release"

struct UpdateCheck {
    HttpCall *call; // the question on its way; NULL for none
    ByteBuf body;
    u8 channel;  // UpdateChannel of the call, then of `found`
    bool manual; // asked by check-for-updates: what comes of it is said
    bool asked;  // a question was made in this run, at asked_ns of the real clock
    bool failed; // the last one had no answer that could be read
    bool has;    // `found` is the answer to the last one
    u64 asked_ns;
    Update found;
    // The Update.id the person chose not to hear of again, kept in the configuration folder.
    char skipped[sizeof(((Update *)0)->id)];
    bool skipped_read;
};

enum { BUTTON_VIEW, BUTTON_COPY, BUTTON_SKIP };
static const char *const k_button_actions[UPDATE_BUTTONS] = {"update-view", "update-copy-command",
                                                             "update-skip"};

static struct UpdateCheck *check_of(App *app) {
    Wye *wye = app->wye;
    if (!wye->update) {
        wye->update = calloc(1, sizeof *wye->update);
        ASSERT(wye->update);
    }
    return wye->update;
}

void update_forget(Wye *wye) {
    if (!wye->update) return;
    if (wye->update->call) http_free(wye->update->call);
    array_free(&wye->update->body);
    free(wye->update);
    wye->update = NULL;
}

static void wake(void *user) {
    UNUSED(user);
    platform_wake();
}

static void redraw_all(App *app) {
    for (usize i = 0; i < app->wye->apps.len; i++) app->wye->apps.items[i]->dirty = true;
}

// --- what was skipped -----------------------------------------------------------

static char *skipped_path(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%.*s/updates.json", STR_ARG(config_dir(arena))));
}

static const char *skipped(App *app) {
    struct UpdateCheck *u = check_of(app);
    if (u->skipped_read) return u->skipped;
    u->skipped_read = true;
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    if (os_read_file(scratch.arena, skipped_path(scratch.arena), &text)) {
        Str id = json_str(json_get(json_parse(scratch.arena, text, NULL), "skipped"), S(""));
        if (id.len < sizeof u->skipped)
            snprintf(u->skipped, sizeof u->skipped, "%.*s", STR_ARG(id));
    }
    scratch_end(scratch);
    return u->skipped;
}

static bool skip(App *app, const Update *found) {
    struct UpdateCheck *u = check_of(app);
    snprintf(u->skipped, sizeof u->skipped, "%s", found->id);
    u->skipped_read = true;
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 4);
    json_begin_object(&w);
    json_key(&w, "skipped");
    json_write_str(&w, str_from_cstr(found->id));
    json_end_object(&w);
    array_push(&out, '\n');
    bool written =
        os_write_file(skipped_path(scratch.arena), (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
    return written;
}

// --- asking -----------------------------------------------------------------------

// The answer in hand when it says there is something newer of the kind the settings ask for.
static const Update *newer(App *app) {
    struct UpdateCheck *u = check_of(app);
    bool current = u->has && u->found.newer && u->channel == app->settings.updates.channel;
    return current ? &u->found : NULL;
}

static void start(App *app, bool manual) {
    struct UpdateCheck *u = check_of(app);
    ArenaMark scratch = scratch_begin(NULL);
    const UpdateSettings *set = &app->settings.updates;
    Str api = str_from_cstr(set->api[0] ? set->api : UPDATE_DEFAULT_API);
    Str url = set->channel == UPDATES_UNSTABLE
                  ? update_commits_address(scratch.arena, api, S(WYE_COMMIT))
                  : update_release_address(scratch.arena, api);
    u->channel = set->channel;
    u->manual = manual;
    u->asked = true;
    u->asked_ns = os_now_ns();
    u->has = false;
    u->failed = !url.len;
    if (url.len) {
        static const HttpHeader headers[] = {
            {{"User-Agent", 10}, {"wye", 3}},
            {{"Accept", 6}, {"application/vnd.github+json", 27}},
        };
        HttpRequest req = {.method = "GET",
                           .url = url,
                           .headers = headers,
                           .header_count = ARRAY_LEN(headers),
                           .body_limit = UPDATE_BODY_MAX,
                           .idle_timeout_ms = 30000};
        array_clear(&u->body);
        u->call = http_start(&req, wake, NULL);
        if (manual) app_set_status(app, "checking for updates...");
    } else if (manual) {
        app_set_status(app, "this build does not know its commit: only releases can be checked");
    }
    scratch_end(scratch);
    redraw_all(app);
}

static void on_body(void *user, Str bytes) {
    struct UpdateCheck *u = user;
    array_append(&u->body, (const u8 *)bytes.ptr, bytes.len);
}

static void finish(App *app) {
    struct UpdateCheck *u = check_of(app);
    const char *error = http_error(u->call);
    int status = http_status(u->call);
    Str body = {(const char *)u->body.items, u->body.len};
    bool read = false;
    if (!error && status == 200)
        read = u->channel == UPDATES_UNSTABLE
                   ? update_read_commits(body, &u->found)
                   : update_read_release(body, S(WYE_VERSION), &u->found);
    http_free(u->call);
    u->call = NULL;
    array_free(&u->body);
    u->has = read;
    u->failed = !read;
    // What a person asked for is answered in the window they have in front.
    App *front = app->wye->front ? app->wye->front : app;
    if (!u->manual) {
    } else if (error) {
        app_set_status(front, "cannot check for updates: %s", error);
    } else if (status != 200) {
        app_set_status(front, "cannot check for updates: the service answered %d", status);
    } else if (!read) {
        app_set_status(front, "cannot check for updates: the answer is not one that can be read");
    } else if (u->found.newer) {
        char title[128];
        update_title(&u->found, title, sizeof title);
        app_set_status(front, "%s", title);
        front->update_card.open = true;
    } else if (u->found.commits) {
        app_set_status(front, "Wye has every commit of " UPDATE_BRANCH);
    } else {
        app_set_status(front, "Wye " WYE_VERSION " is the latest release");
    }
    redraw_all(app);
}

// Whether this run asks by itself: not one made for a script, a test or a measurement.
static bool asks_alone(const App *app) {
    const Options *o = &app->opt;
    return !o->hidden && !o->script && !o->screenshot && o->bench_seconds <= 0;
}

void update_tick(App *app) {
    // One window speaks for the process: the one in front.
    if (app->wye->front && app != app->wye->front) return;
    struct UpdateCheck *u = check_of(app);
    if (u->call) {
        if (!http_poll(u->call, on_body, u)) finish(app);
        return;
    }
    u8 channel = app->settings.updates.channel;
    if (channel == UPDATES_OFF || !asks_alone(app)) return;
    if (update_due(u->asked, u->channel == channel, u->asked_ns, os_now_ns())) start(app, false);
}

bool update_busy(App *app) {
    return app->wye->update && app->wye->update->call;
}

// --- the status bar and the card ----------------------------------------------------

bool update_status_text(App *app, char *out, usize cap) {
    const Update *found = newer(app);
    if (!found || !strcmp(found->id, skipped(app))) return false;
    char label[64];
    update_label(found, label, sizeof label);
    snprintf(out, cap, "Update: %s", label);
    return true;
}

// The words of the card, which the tests read too.
typedef struct CardText {
    char title[128], have[128], more[64];
    const char *buttons[UPDATE_BUTTONS]; // NULL: not on this card
} CardText;

static void card_text(const Update *found, CardText *t) {
    *t = (CardText){0};
    update_title(found, t->title, sizeof t->title);
    if (found->commits) {
        snprintf(t->have, sizeof t->have, "You built %.7s, of Wye %s", WYE_COMMIT, WYE_VERSION);
        if (found->more) snprintf(t->more, sizeof t->more, "and %u more", found->more);
        t->buttons[BUTTON_VIEW] = "View Changes";
        t->buttons[BUTTON_COPY] = "Copy Update Command";
        t->buttons[BUTTON_SKIP] = "Skip These Commits";
    } else {
        snprintf(t->have, sizeof t->have, "You have Wye %s", WYE_VERSION);
        if (found->more)
            snprintf(t->more, sizeof t->more, "and %u more in the release notes", found->more);
        t->buttons[BUTTON_VIEW] = "View Release";
        t->buttons[BUTTON_SKIP] = "Skip This Version";
    }
}

static void text_at(App *app, Str s, f32 x, f32 y, Color c, f32 clip_r) {
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    draw_text(app->win->renderer, app->win->ui_fonts, s, x, y + m.baseline, c, x, clip_r);
}

void update_draw(App *app) {
    UpdateCard *card = &app->update_card;
    const Update *found = newer(app);
    card->rect = (RectF){0};
    memset(card->buttons, 0, sizeof card->buttons);
    if (!found) card->open = false;
    if (!card->open) return;
    Renderer *r = app->win->renderer;
    FontSet *fonts = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fonts);
    ArenaMark scratch = scratch_begin(NULL);
    CardText t;
    card_text(found, &t);
    f32 pad = px(app, UI_CARD_PAD), row_h = m.line_height + px(app, 4),
        button_h = m.line_height + px(app, 8);
    u32 rows = found->line_count + (t.more[0] ? 1 : 0);
    f32 head_h = 2 * m.line_height + px(app, 2),
        rows_h = rows ? px(app, 16) + (f32)rows * row_h : 0;
    RectF bar = app->win->status_rect;
    f32 w = MIN(px(app, 440), (f32)app->win->fb_w - px(app, 16));
    f32 h = pad + head_h + rows_h + px(app, 12) + button_h + pad;
    // Above its item of the status bar; at the right when the bar does not show it.
    f32 x = bar.x + bar.w - px(app, 8) - w;
    for (u32 i = 0; i < app->win->status_count; i++) {
        const StatusItem *it = &app->win->status_items[i];
        if (!strcmp(it->action, "toggle-update")) x = it->rect.x + (it->rect.w - w) * 0.5f;
    }
    x = roundf(CLAMP(x, px(app, 8), MAX((f32)app->win->fb_w - w - px(app, 8), px(app, 8))));
    f32 y = MAX(roundf(bar.y - px(app, 6) - h), px(app, 8));
    card->rect = (RectF){x, y, w, h};
    Color fill = g_theme.panel, shadow = color_alpha(color_rgb(0), 0.25f);
    fill.a = 1;
    gfx_rect_styled(r, (RectF){x + px(app, 2), y + px(app, 4), w, h}, shadow,
                    px(app, UI_RADIUS_CARD), 0, shadow);
    ui_card(app, card->rect, fill, g_theme.panel_border);

    f32 left = x + pad, right = x + w - pad, cy = y + pad;
    draw_text_styled(r, fonts, str_from_cstr(t.title), left, cy + m.baseline, g_theme.text, left,
                     right, FONT_BOLD);
    cy += m.line_height + px(app, 2);
    text_at(app, str_from_cstr(t.have), left, cy, g_theme.dim, right);
    cy += m.line_height;
    if (rows) {
        cy += px(app, 8);
        gfx_rect(r, (RectF){x, cy, w, ui_hair(app)}, g_theme.panel_border);
        cy += px(app, 8);
    }
    // A commit's short name before its line, the names in a column; a note after a dash.
    f32 mark_w = found->commits ? ceilf(text_width(fonts, S("0000000"))) + px(app, 10)
                                : ceilf(text_width(fonts, S("- ")));
    for (u32 i = 0; i < found->line_count; i++) {
        const UpdateLine *line = &found->lines[i];
        f32 ty = cy + px(app, 2);
        if (found->commits)
            text_at(app, str_from_cstr(line->mark), left, ty, g_theme.accent, left + mark_w);
        else
            text_at(app, S("-"), left, ty, g_theme.dim, left + mark_w);
        Str text = text_fit(scratch.arena, fonts, str_from_cstr(line->text), right - left - mark_w);
        text_at(app, text, left + mark_w, ty, g_theme.text, right);
        cy += row_h;
    }
    if (t.more[0]) {
        text_at(app, str_from_cstr(t.more), left + mark_w, cy + px(app, 2), g_theme.dim, right);
        cy += row_h;
    }
    cy += px(app, 12);
    // What to do: the page first, then the command, and at the right the way out.
    static const UiButtonKind kinds[UPDATE_BUTTONS] = {UI_BUTTON_PRIMARY, UI_BUTTON_OUTLINE,
                                                       UI_BUTTON_FLAT};
    f32 bx = left;
    for (u32 i = 0; i < UPDATE_BUTTONS; i++) {
        if (!t.buttons[i]) continue;
        Str label = str_from_cstr(t.buttons[i]);
        f32 bw = ui_button_width(app, label, 0);
        RectF box = {i == BUTTON_SKIP ? right - bw : bx, cy, bw, button_h};
        ui_button(app, box, label, kinds[i], 0);
        card->buttons[i] = box;
        bx += bw + px(app, UI_GAP);
    }
    scratch_end(scratch);
}

bool update_mouse_down(App *app, f32 x, f32 y) {
    UpdateCard *card = &app->update_card;
    if (!card->open) return false;
    if (!rect_contains(card->rect, x, y)) {
        // A click on its item of the status bar toggles it; anywhere else closes the card and
        // goes on to what is there.
        for (u32 i = 0; i < app->win->status_count; i++)
            if (rect_contains(app->win->status_items[i].rect, x, y) &&
                !strcmp(app->win->status_items[i].action, "toggle-update"))
                return false;
        card->open = false;
        app->dirty = true;
        return false;
    }
    for (u32 i = 0; i < UPDATE_BUTTONS; i++)
        if (rect_contains(card->buttons[i], x, y)) app_run_action(app, k_button_actions[i]);
    app->dirty = true;
    return true;
}

RectF update_button_rect(App *app, Str label) {
    const Update *found = newer(app);
    CardText t;
    if (!found || !app->update_card.open) return (RectF){0};
    card_text(found, &t);
    for (u32 i = 0; i < UPDATE_BUTTONS; i++)
        if (t.buttons[i] && str_eq(label, str_from_cstr(t.buttons[i])))
            return app->update_card.buttons[i];
    return (RectF){0};
}

Str update_state_text(App *app, Arena *arena) {
    struct UpdateCheck *u = check_of(app);
    const Update *found = newer(app);
    if (u->call) return S("checking");
    if (app->settings.updates.channel == UPDATES_OFF) return S("off");
    if (found) {
        CardText t;
        card_text(found, &t);
        return str_fmt(arena, "%s%s", t.title, strcmp(found->id, skipped(app)) ? "" : " (skipped)");
    }
    if (u->channel != app->settings.updates.channel) return S("not checked");
    return u->failed ? S("failed") : u->has ? S("up to date") : S("not checked");
}

Str update_card_text(App *app, Arena *arena) {
    const Update *found = newer(app);
    if (!found || !app->update_card.open) return S("closed");
    CardText t;
    card_text(found, &t);
    Str out = str_fmt(arena, "%s\n%s", t.title, t.have);
    for (u32 i = 0; i < found->line_count; i++) {
        const UpdateLine *line = &found->lines[i];
        out = str_fmt(arena, "%.*s\n%s%s%s", STR_ARG(out), line->mark, line->mark[0] ? " " : "- ",
                      line->text);
    }
    if (t.more[0]) out = str_fmt(arena, "%.*s\n%s", STR_ARG(out), t.more);
    for (u32 i = 0; i < UPDATE_BUTTONS; i++)
        if (t.buttons[i]) out = str_fmt(arena, "%.*s\n[%s]", STR_ARG(out), t.buttons[i]);
    return out;
}

// --- actions ------------------------------------------------------------------------

void act_update(App *app, int what, int b) {
    UNUSED(b);
    struct UpdateCheck *u = check_of(app);
    UpdateCard *card = &app->update_card;
    if (what == UPDATE_CHECK) {
        if (app->settings.updates.channel == UPDATES_OFF) {
            app_set_status(app, "updates are off: \"updates.channel\" in the settings is \"off\"");
        } else if (u->call) {
            u->manual = true;
            app_set_status(app, "checking for updates...");
        } else {
            start(app, true);
        }
        return;
    }
    const Update *found = newer(app);
    if (!found) {
        app_set_status(app, "no update was found: Check for Updates asks again");
        return;
    }
    switch (what) {
    case UPDATE_TOGGLE:
        card->open = !card->open;
        break;
    case UPDATE_VIEW:
        // The address was read as https and nothing else (net/update.c).
        app_set_status(app, "opening %s", found->url);
        window_open_url(app->win->window, found->url);
        card->open = false;
        break;
    case UPDATE_COPY:
        if (!found->commits)
            app_set_status(app, "a release is downloaded from its page: View Release");
        else if (clipboard_set(S(UPDATE_COMMAND)))
            app_set_status(app, "copied: " UPDATE_COMMAND);
        break;
    case UPDATE_SKIP:
        if (skip(app, found))
            app_set_status(app, "skipped: it is not shown again, the next one is");
        else
            app_set_status(app, "skipped until Wye is closed: updates.json could not be written");
        card->open = false;
        redraw_all(app);
        break;
    }
    app->dirty = true;
}
