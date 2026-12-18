// Screen recording: the whole window, or the pane of one tab, as a video with the microphone
// as its sound. The front end of src/record: frames are read back from the renderer once they
// are drawn (gfx_capture), only when something changed and at most record.fps a second, and go
// with the microphone's samples to a RecordWriter, which encodes them on its own thread.
//
// While a recording runs, the status bar shows a red mark with the elapsed time (a click on
// it stops the recording) and buttons to pause and stop; with no status bar (zen mode, or
// hidden by the settings) the same controls float at the window's bottom right corner. A tab
// being recorded has a red outline, drawn just outside what is recorded.
#include "app/app.h"
#include "platform/os.h"
#include "record/record.h"
#include "record/writer.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct Recorder {
    RecordClock clock; // RECORD_IDLE when nothing is recorded
    RecordWriter *writer;
    AppWindow *win; // the window recorded, one of the project's
    bool tab;       // the pane of a tab, not the whole window
    Pane *pane;     // that pane
    i32 video_w, video_h;
    char path[1024];
    bool audio;      // the microphone is recorded
    char note[200];  // why it is not, when it was asked for
    char reason[96]; // why it stopped by itself
    // The frame copied last frame, read back on this one.
    bool pending;
    u64 pending_pts;
    RecordRect pending_crop;
    f32 pointer_x, pointer_y; // where the pointer was then, in framebuffer pixels
    u8 *capture;
    usize capture_cap;
    u64 shown_second; // the elapsed time the status bar shows, to redraw when it changes
    // The floating controls, when there is no status bar: of the last frame.
    RectF float_mark, float_pause, float_stop;
    // The last recording.
    char last_path[1024];
    char last_error[256];
    u32 finished;
    u64 last_frames;
    u64 last_dropped;
} Recorder;

void record_init(App *app) {
    app->rec = calloc(1, sizeof *app->rec);
    ASSERT(app->rec);
}

static void finish(App *app);
static void stop(App *app);

void record_shutdown(App *app) {
    Recorder *r = app->rec;
    if (!r) return;
    if (r->clock.state == RECORD_RECORDING || r->clock.state == RECORD_PAUSED) stop(app);
    if (r->writer) {
        while (!record_writer_done(r->writer)) os_sleep_ms(5);
        finish(app);
    }
    free(r->capture);
    free(r);
    app->rec = NULL;
}

static bool active(const Recorder *r) {
    return r && (r->clock.state == RECORD_RECORDING || r->clock.state == RECORD_PAUSED);
}

static void wake_window(void *user) {
    UNUSED(user);
    platform_wake();
}

// --- where it goes -----------------------------------------------------------------------

// The folder of the settings ("~/" is the home folder, a relative path is in the project), or
// the system's Movies folder.
static void folder(App *app, char *out, usize cap) {
    const char *home = getenv("HOME");
    if (!home || !*home) home = "/tmp";
    const char *want = app->settings.record.folder;
    if (want[0] == '~' && (want[1] == '/' || !want[1])) {
        snprintf(out, cap, "%s%s", home, want + 1);
    } else if (want[0] == '/') {
        snprintf(out, cap, "%s", want);
    } else if (want[0]) {
        snprintf(out, cap, "%s/%s", app->root, want);
    } else {
        // macOS has Movies, a desktop on Linux Videos; else the home folder.
        snprintf(out, cap, "%s/Movies", home);
        if (!os_file_info(out).is_dir) snprintf(out, cap, "%s/Videos", home);
        if (!os_file_info(out).is_dir) snprintf(out, cap, "%s", home);
    }
}

// A name in the folder that is not taken.
static bool new_path(App *app, char *out, usize cap) {
    char dir[1024];
    folder(app, dir, sizeof dir);
    if (!os_file_info(dir).is_dir && !os_make_dir(dir)) {
        app_set_status(app, "recording: cannot make the folder %s", dir);
        return false;
    }
    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    for (u32 attempt = 0; attempt < 1000; attempt++) {
        record_file_name(out, cap, dir, t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour,
                         t.tm_min, t.tm_sec, attempt);
        if (!os_file_info(out).exists) return true;
    }
    app_set_status(app, "recording: no free name in %s", dir);
    return false;
}

// --- what is recorded --------------------------------------------------------------------

static bool pane_in(const Pane *p, const Pane *want) {
    if (!p) return false;
    if (p == want) return true;
    return p->split && (pane_in(p->a, want) || pane_in(p->b, want));
}

// The rectangle of the recorded window's frame to take now; zero sized when there is none (the
// pane is gone).
static RecordRect crop_now(App *app) {
    Recorder *r = app->rec;
    AppWindow *w = r->win;
    if (!w) return (RecordRect){0};
    RecordRect want = {0, 0, w->fb_w, w->fb_h};
    if (r->tab) {
        Pane *p = r->pane;
        if (!pane_in(w->root_pane, p) && !pane_in(w->dock, p)) return (RecordRect){0};
        if (w->dock == p && !w->dock_visible) return (RecordRect){0};
        want = (RecordRect){(i32)roundf(p->rect.x), (i32)roundf(p->rect.y), (i32)roundf(p->rect.w),
                            (i32)roundf(p->rect.h)};
    }
    return record_crop(want, w->fb_w, w->fb_h);
}

static void close_audio(App *app) {
    Recorder *r = app->rec;
    if (r->audio) mic_close(app, MIC_RECORD);
    r->audio = false;
}

static void start(App *app, bool tab) {
    Recorder *r = app->rec;
    if (r->clock.state != RECORD_IDLE) {
        app_set_status(app, r->clock.state == RECORD_FINISHING
                                ? "recording: the last one is still being written"
                                : "recording: one is running already");
        return;
    }
    r->win = app->win;
    r->tab = tab;
    r->pane = app->win->active_pane;
    if (tab && (!r->pane || !r->pane->tabs.len)) {
        app_set_status(app, "recording: no tab to record");
        return;
    }
    RecordRect crop = crop_now(app);
    if (crop.w <= 0) {
        app_set_status(app, "recording: nothing to record");
        return;
    }
    if (!new_path(app, r->path, sizeof r->path)) return;
    record_video_size(crop.w, crop.h, &r->video_w, &r->video_h);

    // The microphone: when it cannot be had, the video goes on without sound, and says why.
    const RecordSettings *s = &app->settings.record;
    r->note[0] = 0;
    r->audio = false;
    if (s->audio) {
        char error[200];
        bool fell_back;
        r->audio = mic_open(app, MIC_RECORD, s->device, &fell_back, error, sizeof error);
        if (!r->audio)
            snprintf(r->note, sizeof r->note, "no sound: %s", error);
        else if (fell_back)
            snprintf(r->note, sizeof r->note, "\"%s\" is not connected: the default microphone",
                     s->device);
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str log =
        str_fmt(scratch.arena, "%.*s/record-ffmpeg.log", STR_ARG(config_data_dir(scratch.arena)));
    os_make_dir(str_cstr(scratch.arena, config_data_dir(scratch.arena)));
    RecordWriterOptions o = {.path = r->path,
                             .width = (u32)r->video_w,
                             .height = (u32)r->video_h,
                             .fps = s->fps,
                             .audio = r->audio,
                             .backend = s->encoder == RECORD_ENCODER_FFMPEG ? RECORD_BACKEND_FFMPEG
                                                                            : RECORD_BACKEND_AUTO,
                             .ffmpeg = s->ffmpeg,
                             .log_path = str_cstr(scratch.arena, log),
                             .wake = wake_window,
                             .user = app};
    char error[256];
    r->writer = record_writer_start(&o, error, sizeof error);
    scratch_end(scratch);
    if (!r->writer) {
        close_audio(app);
        app_set_status(app, "recording: %s", error);
        return;
    }
    record_clock_start(&r->clock, app->now_ns, s->fps);
    r->reason[0] = 0;
    r->pending = false;
    r->shown_second = 0;
    const char *name = strrchr(r->path, '/');
    app_set_status(app, "recording %s to %s%s%s", tab ? "the tab" : "the window",
                   name ? name + 1 : r->path, r->note[0] ? "; " : "", r->note);
    app->dirty = true; // the first frame
}

// The frame copied last frame, now drawn: into a buffer of the writer, the pointer over it.
static void take_pending(App *app) {
    Recorder *r = app->rec;
    if (!r->pending) return;
    r->pending = false;
    RecordRect c = r->pending_crop;
    usize need = (usize)c.w * (usize)c.h * 4;
    if (r->capture_cap < need) {
        free(r->capture);
        r->capture = malloc(need);
        ASSERT(r->capture);
        r->capture_cap = need;
    }
    int w, h;
    if (!gfx_capture_read(r->win->renderer, r->capture, r->capture_cap, &w, &h)) return;
    u8 *buf = record_writer_buffer(r->writer);
    if (!buf) return; // the encoder is behind: this frame is dropped
    Color bg = g_theme.background;
    const u8 fill[4] = {(u8)lroundf(bg.b * 255), (u8)lroundf(bg.g * 255), (u8)lroundf(bg.r * 255),
                        255};
    record_blit(r->capture, w, h, (usize)w * 4, buf, r->video_w, r->video_h, fill);
    if (app->settings.record.cursor) {
        // Where the picture went in the video: the pointer goes the same way.
        RecordRect fit = record_fit(w, h, r->video_w, r->video_h);
        f32 sx = (f32)fit.w / (f32)w, sy = (f32)fit.h / (f32)h;
        f32 x = r->pointer_x - (f32)c.x, y = r->pointer_y - (f32)c.y;
        if (x >= 0 && y >= 0 && x < (f32)w && y < (f32)h)
            record_draw_pointer(buf, r->video_w, r->video_h, (f32)fit.x + x * sx,
                                (f32)fit.y + y * sy, r->win->scale * sx);
    }
    record_writer_frame(r->writer, buf, r->pending_pts);
}

void record_frame(App *app) {
    Recorder *r = app->rec;
    if (!r || !r->writer || app->win != r->win) return; // another window of the project

    take_pending(app);
    if (r->clock.state != RECORD_RECORDING) return;
    RecordRect c = crop_now(app);
    if (c.w <= 0) return; // the pane went away: record_tick stops
    u64 pts;
    if (!record_clock_frame(&r->clock, app->now_ns, &pts)) return;
    gfx_capture(app->win->renderer, c.x, c.y, c.w, c.h);
    r->pending = true;
    r->pending_pts = pts;
    r->pending_crop = c;
    r->pointer_x = app->assist.mouse_x;
    r->pointer_y = app->assist.mouse_y;
}

// --- its course --------------------------------------------------------------------------

// The microphone's samples since the last call: into the video while recording, dropped while
// paused.
static void take_audio(App *app) {
    Recorder *r = app->rec;
    if (!r->audio) return;
    i16 buf[4096];
    for (;;) {
        usize n = mic_read(app, MIC_RECORD, buf, ARRAY_LEN(buf));
        if (!n) break;
        if (r->clock.state != RECORD_RECORDING) continue;
        u64 silence;
        u64 at = record_clock_audio(&r->clock, app->now_ns, n, &silence);
        static const i16 quiet[4096];
        for (u64 done = 0; done < silence;) {
            usize k = (usize)MIN(silence - done, (u64)ARRAY_LEN(quiet));
            record_writer_audio(r->writer, quiet, k, at - silence + done);
            done += k;
        }
        record_writer_audio(r->writer, buf, n, at);
    }
}

static void stop(App *app) {
    Recorder *r = app->rec;
    if (!active(r)) return;
    take_audio(app);
    take_pending(app); // the last frame copied is drawn by now
    u64 end = record_clock_stop(&r->clock, app->now_ns);
    close_audio(app);
    record_writer_finish(r->writer, end);
    app_set_status(app, "recording: writing the file");
    app->dirty = true;
}

static void reveal_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 0) window_reveal(app->win->window, app->rec->last_path);
}

// The writer is done: the file is written, or why not.
static void finish(App *app) {
    Recorder *r = app->rec;
    char error[256] = "";
    bool failed = record_writer_failed(r->writer, error, sizeof error);
    r->last_frames = r->clock.frames;
    r->last_dropped = record_writer_dropped(r->writer);
    record_writer_free(r->writer);
    r->writer = NULL;
    r->clock.state = RECORD_IDLE;
    r->finished++;
    snprintf(r->last_path, sizeof r->last_path, "%s", r->path);
    snprintf(r->last_error, sizeof r->last_error, "%s", failed ? error : "");
    app->dirty = true;
    const char *name = strrchr(r->path, '/');
    name = name ? name + 1 : r->path;
    if (failed) {
        app_set_status(app, "recording failed: %s", error);
        return;
    }
    app_set_status(app, "recording saved as %s%s%s%s", name, r->reason[0] ? " (" : "", r->reason,
                   r->reason[0] ? ")" : "");
    char title[400];
    snprintf(title, sizeof title, "Recording saved as %s", name);
    static const char *const choices[] = {"Reveal in File Manager", "Done"};
    app_ask(app, title, choices, 2, reveal_answer);
}

void record_tick(App *app) {
    Recorder *r = app->rec;
    if (!r || !r->writer) return;
    if (active(r)) {
        take_audio(app);
        char error[256];
        if (record_writer_failed(r->writer, error, sizeof error)) {
            stop(app);
        } else if (crop_now(app).w <= 0) {
            snprintf(r->reason, sizeof r->reason, "the tab's pane was closed");
            stop(app);
        }
    }
    if (r->clock.state == RECORD_RECORDING) {
        // The elapsed time in the status bar, once a second; a frame that was skipped for
        // coming too soon, drawn again now that its turn has come.
        u64 second = record_clock_media_ns(&r->clock, app->now_ns) / 1000000000ull;
        if (second != r->shown_second) {
            r->shown_second = second;
            app->dirty = true;
        }
        if (record_clock_wait_ms(&r->clock, app->now_ns, 1000) == 0) app->dirty = true;
    }
    if (r->clock.state == RECORD_FINISHING && record_writer_done(r->writer)) finish(app);
}

u32 record_wait_ms(App *app, u32 ms) {
    Recorder *r = app->rec;
    if (!r || !r->writer) return ms;
    if (r->clock.state == RECORD_FINISHING) return MIN(ms, 50u);
    if (r->clock.state != RECORD_RECORDING) return ms;
    u64 media = record_clock_media_ns(&r->clock, app->now_ns);
    u32 to_second = (u32)((1000000000ull - media % 1000000000ull) / 1000000ull) + 1;
    ms = MIN(ms, to_second);
    if (r->audio) ms = MIN(ms, 50u); // the microphone's samples, taken often
    return record_clock_wait_ms(&r->clock, app->now_ns, ms);
}

// --- what it shows -----------------------------------------------------------------------

bool record_status(App *app, bool *paused, char *elapsed, usize cap, bool *lit) {
    Recorder *r = app->rec;
    if (!active(r)) return false;
    u64 media = record_clock_media_ns(&r->clock, app->now_ns);
    *paused = r->clock.state == RECORD_PAUSED;
    record_elapsed_text(media, elapsed, cap);
    *lit = *paused || (media / 1000000000ull) % 2 == 0;
    return true;
}

// The controls by themselves, at the bottom right corner, when there is no status bar.
static void draw_floating(App *app) {
    Recorder *r = app->rec;
    r->float_mark = r->float_pause = r->float_stop = (RectF){0};
    bool paused, lit;
    char elapsed[32], text[48];
    if (app->win != r->win || app->win->status_rect.h > 0 ||
        !record_status(app, &paused, elapsed, sizeof elapsed, &lit))
        return;
    snprintf(text, sizeof text, "%s %s", paused ? "Paused" : "REC", elapsed);
    FontSet *fonts = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fonts);
    f32 h = m.line_height + px(app, 10), dot = px(app, 8), pad = px(app, UI_PAD);
    f32 text_w = ceilf(text_width(fonts, str_from_cstr(text)));
    f32 mark_w = pad + dot + px(app, 6) + text_w + pad, button = h;
    f32 w = mark_w + 2 * button + px(app, 4);
    RectF box = {(f32)app->win->fb_w - w - px(app, 12), (f32)app->win->fb_h - h - px(app, 12), w,
                 h};
    Color fill = g_theme.popup;
    fill.a = 1;
    gfx_rect_styled(app->win->renderer, box, fill, px(app, UI_RADIUS_CARD), ui_hair(app),
                    g_theme.popup_border);
    Color red = paused ? g_theme.warn : g_theme.bad;
    r->float_mark = (RectF){box.x, box.y, mark_w, h};
    gfx_rect_styled(app->win->renderer, (RectF){box.x + pad, box.y + (h - dot) / 2, dot, dot},
                    color_alpha(red, lit ? 1.0f : 0.3f), dot / 2, 0, red);
    draw_text(app->win->renderer, fonts, str_from_cstr(text), box.x + pad + dot + px(app, 6),
              ui_text_base(fonts, box.y, h), red, box.x, box.x + mark_w);
    r->float_pause = (RectF){box.x + mark_w, box.y, button, h};
    r->float_stop = (RectF){box.x + mark_w + button, box.y, button, h};
    ui_icon_draw(app, paused ? UI_PLAY : UI_PAUSE, r->float_pause, g_theme.text);
    ui_icon_draw(app, UI_STOP, r->float_stop, g_theme.bad);
}

void record_draw(App *app) {
    Recorder *r = app->rec;
    if (!active(r) || app->win != r->win) return; // drawn in the window recorded only
    if (r->tab) {
        // Just outside what is recorded, so that the video does not have it.
        RecordRect c = crop_now(app);
        if (c.w > 0) {
            f32 t = MAX(px(app, 2), 2);
            Color red = r->clock.state == RECORD_PAUSED ? g_theme.warn : g_theme.bad;
            f32 x0 = (f32)c.x, y0 = (f32)c.y, x1 = x0 + (f32)c.w, y1 = y0 + (f32)c.h;
            gfx_rect(app->win->renderer, (RectF){x0 - t, y0 - t, x1 - x0 + 2 * t, t}, red);
            gfx_rect(app->win->renderer, (RectF){x0 - t, y1, x1 - x0 + 2 * t, t}, red);
            gfx_rect(app->win->renderer, (RectF){x0 - t, y0, t, y1 - y0}, red);
            gfx_rect(app->win->renderer, (RectF){x1, y0, t, y1 - y0}, red);
        }
    }
    draw_floating(app);
}

bool record_mouse_down(App *app, f32 x, f32 y) {
    Recorder *r = app->rec;
    if (!active(r) || app->win != r->win || app->win->status_rect.h > 0) return false;
    if (rect_contains(r->float_pause, x, y)) {
        act_record(app, RECORD_PAUSE, 0);
        return true;
    }
    if (rect_contains(r->float_mark, x, y) || rect_contains(r->float_stop, x, y)) {
        act_record(app, RECORD_STOP, 0);
        return true;
    }
    return false;
}

void record_window_closing(App *app, AppWindow *w) {
    Recorder *r = app->rec;
    if (!r || r->win != w) return;
    if (active(r)) {
        snprintf(r->reason, sizeof r->reason, "its window was closed");
        stop(app);
    }
    r->pending = false; // nothing more is read back from that window's renderer
    r->win = NULL;
}

bool record_active(App *app) {
    return active(app->rec);
}

bool record_finishing(App *app) {
    return app->rec && app->rec->clock.state == RECORD_FINISHING;
}

RectF record_control_rect(App *app, Str which) {
    Recorder *r = app->rec;
    if (!active(r) || app->win != r->win || app->win->status_rect.h > 0) return (RectF){0};
    if (str_eq(which, S("mark"))) return r->float_mark;
    if (str_eq(which, S("pause"))) return r->float_pause;
    if (str_eq(which, S("stop"))) return r->float_stop;
    return (RectF){0};
}

bool record_enabled(App *app, const char *action) {
    Recorder *r = app->rec;
    if (!r) return false;
    if (!strcmp(action, "record-window")) return r->clock.state == RECORD_IDLE;
    if (!strcmp(action, "record-tab"))
        return r->clock.state == RECORD_IDLE && app->win->active_pane &&
               app->win->active_pane->tabs.len;
    if (!strcmp(action, "record-pause") || !strcmp(action, "record-stop")) return active(r);
    if (!strcmp(action, "record-reveal")) return r->last_path[0] && !r->last_error[0];
    return true;
}

Str record_state_text(App *app, Arena *arena) {
    Recorder *r = app->rec;
    static const char *const states[] = {"idle", "recording", "paused", "finishing"};
    if (!r || r->clock.state == RECORD_IDLE) return S("idle");
    return str_fmt(arena, "%s %s %dx%d frames %llu%s", states[r->clock.state],
                   r->tab ? "tab" : "window", r->video_w, r->video_h,
                   (unsigned long long)r->clock.frames, r->audio ? " audio" : "");
}

Str record_last_file(App *app, Arena *arena) {
    Recorder *r = app->rec;
    if (!r || !r->finished) return S("");
    if (r->last_error[0]) return str_fmt(arena, "failed: %s", r->last_error);
    const char *name = strrchr(r->last_path, '/');
    return str_fmt(arena, "%s frames %llu", name ? name + 1 : r->last_path,
                   (unsigned long long)r->last_frames);
}

Str record_script_text(App *app, Arena *arena) {
    Recorder *r = app->rec;
    Str state = record_state_text(app, arena);
    if (!r) return state;
    return str_fmt(arena, "state %.*s\nfinished %u\nfile %s\nframes %llu\ndropped %llu\nerror %s\n",
                   STR_ARG(state), r->finished, r->last_path, (unsigned long long)r->last_frames,
                   (unsigned long long)r->last_dropped, r->last_error);
}

void act_record(App *app, int what, int b) {
    UNUSED(b);
    Recorder *r = app->rec;
    switch (what) {
    case RECORD_WINDOW:
    case RECORD_TAB:
        start(app, what == RECORD_TAB);
        break;
    case RECORD_PAUSE:
        if (!active(r)) {
            app_set_status(app, "recording: nothing is being recorded");
            break;
        }
        if (record_clock_pause(&r->clock, app->now_ns) == RECORD_PAUSED) {
            take_pending(app); // the frame before the pause
            app_set_status(app, "recording paused");
        } else {
            app_set_status(app, "recording again");
        }
        app->dirty = true; // the controls change, and on resuming a frame is due
        break;
    case RECORD_STOP:
        if (!active(r)) {
            app_set_status(app, "recording: nothing is being recorded");
            break;
        }
        stop(app);
        break;
    case RECORD_MENU: {
        // Above the status bar's button.
        f32 x = app->win->status_rect.x + app->win->status_rect.w - 240 * app->win->scale;
        for (u32 i = 0; i < app->win->status_count; i++)
            if (!strcmp(app->win->status_items[i].action, "record-menu"))
                x = app->win->status_items[i].rect.x;
        static const MenuRowDef rows[] = {
            {"Record Window", "record-window"},
            {"Record Tab", "record-tab"},
            {"-", NULL},
            {"Reveal Last Recording", "record-reveal"},
        };
        menus_open_rows(app, x, app->win->status_rect.y, rows, ARRAY_LEN(rows));
        break;
    }
    case RECORD_REVEAL:
        if (r->last_path[0]) window_reveal(app->win->window, r->last_path);
        break;
    }
}
