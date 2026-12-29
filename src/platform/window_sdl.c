#include "platform/window_internal.h"
#include "platform/accessibility.h"

#include "base/png.h"
#include "platform/os.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

struct Window {
    SDL_Window *sdl;
#ifdef WYE_METAL
    SDL_MetalView metal;
#else
    SDL_GLContext gl;
#endif
    u32 id; // SDL's, which its events name
    f32 scale;
    SDL_Cursor *cursors[MOUSE_CURSOR_COUNT]; // made when first asked for
    MouseCursor cursor;
    bool hidden;
    SDL_AudioStream *audio;   // the microphone, while voice input records
    SDL_AudioStream *sound;   // the output short sounds are played on, once one was
    WindowRedraw live_redraw; // see window_set_live_redraw
    void *live_redraw_user;
    bool in_live_redraw;
};

// What the process has once, whatever the number of windows: SDL itself, the events Wye adds
// to its queue, and the windows that are open, which an event's window id is looked up in.
static struct {
    bool started;
    u32 wake_event;
    u32 timer_event;              // windowID: the window the timer is of
    u32 action_event, open_event; // data1: a string to free; open_event has a windowID
    u32 a11y_event;               // windowID; data1: an A11yPost to free
    Window **windows;
    u32 count, cap;
} g_sdl;

// What a screen reader asked, on its way through SDL's queue.
typedef struct A11yPost {
    u8 request;
    u64 id;
    u32 start, len;
    char value[1024];
} A11yPost;

static Window *window_by_id(u32 id) {
    for (u32 i = 0; i < g_sdl.count; i++)
        if (g_sdl.windows[i]->id == id) return g_sdl.windows[i];
    return NULL;
}

#ifdef __APPLE__
// SDL does not say which device a wheel event came from, and the distance
// alone cannot tell: a trackpad moving exactly ten points looks like one notch
// of a wheel. The system knows, and is asked while the event is being queued.
static bool g_wheel_precise;

static bool SDLCALL wheel_watch(void *userdata, SDL_Event *e) {
    UNUSED(userdata);
    if (e->type == SDL_EVENT_MOUSE_WHEEL) g_wheel_precise = cocoa_scroll_is_precise();
    return true;
}
#endif

static u32 translate_mods(SDL_Keymod m) {
    u32 mods = 0;
    if (m & SDL_KMOD_SHIFT) mods |= MOD_SHIFT;
    if (m & SDL_KMOD_CTRL) mods |= MOD_CTRL;
    if (m & SDL_KMOD_ALT) mods |= MOD_ALT;
    if (m & SDL_KMOD_GUI) mods |= MOD_SUPER;
    return mods;
}

static u32 translate_key(SDL_Keycode k) {
    switch (k) {
    case SDLK_BACKSPACE:
        return KEY_BACKSPACE;
    case SDLK_TAB:
        return KEY_TAB;
    case SDLK_RETURN:
        return KEY_ENTER;
    case SDLK_ESCAPE:
        return KEY_ESCAPE;
    case SDLK_DELETE:
        return KEY_DELETE;
    case SDLK_LEFT:
        return KEY_LEFT;
    case SDLK_RIGHT:
        return KEY_RIGHT;
    case SDLK_UP:
        return KEY_UP;
    case SDLK_DOWN:
        return KEY_DOWN;
    case SDLK_PAGEUP:
        return KEY_PAGE_UP;
    case SDLK_PAGEDOWN:
        return KEY_PAGE_DOWN;
    case SDLK_HOME:
        return KEY_HOME;
    case SDLK_END:
        return KEY_END;
    default:
        break;
    }
    if (k >= SDLK_F1 && k <= SDLK_F12) return KEY_F1 + (u32)(k - SDLK_F1);
    if (k >= 32 && k < 127) return (u32)k;
    return KEY_UNKNOWN;
}

// A hidden window is driven by scripts and tests: its clipboard is this variable, so a run
// never reads or replaces what the person copied.
static bool g_private_clipboard;
static char *g_clipboard;
static Str g_clipboard_image; // malloc'd

Window *window_open(WindowOptions opt) {
    // The glide after the fingers leave a trackpad is the system's, and comes
    // as more wheel events. SDL asks macOS not to send it unless told otherwise,
    // and reads this only while it starts.
    if (!g_sdl.started) {
        SDL_SetHint(SDL_HINT_MAC_SCROLL_MOMENTUM, "1");
        // Closing the last window does not end the process by itself: the application decides
        // ("windows.quit_when_last_window_closes").
        SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            fprintf(stderr, "wye: SDL_Init failed: %s\n", SDL_GetError());
            return NULL;
        }
        u32 base = SDL_RegisterEvents(5);
        g_sdl.wake_event = base;
        g_sdl.timer_event = base + 1;
        g_sdl.action_event = base + 2;
        g_sdl.open_event = base + 3;
        g_sdl.a11y_event = base + 4;
#ifdef __APPLE__
        SDL_AddEventWatch(wheel_watch, NULL);
        cocoa_install_dock();
#endif
        g_sdl.started = true;
    }
#ifdef WYE_METAL
    SDL_WindowFlags flags = SDL_WINDOW_METAL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    // Every window's context shares its textures with the first, which is current while a
    // later one is made: a picture or the glyph atlas uploaded once is drawn in any of them.
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, g_sdl.count ? 1 : 0);
    if (g_sdl.count) SDL_GL_MakeCurrent(g_sdl.windows[0]->sdl, g_sdl.windows[0]->gl);

    SDL_WindowFlags flags =
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#endif
    if (opt.hidden) flags |= SDL_WINDOW_HIDDEN;
    Window *w = calloc(1, sizeof *w);
    ASSERT(w);
    w->hidden = opt.hidden;
    if (opt.hidden) g_private_clipboard = true;
    w->sdl = SDL_CreateWindow(opt.title ? opt.title : "Wye", opt.width, opt.height, flags);
    if (!w->sdl) {
        fprintf(stderr, "wye: cannot create a window: %s\n", SDL_GetError());
        free(w);
        return NULL;
    }
#ifdef WYE_METAL
    // The view covers the window and is backed by the layer the renderer
    // draws to; SDL keeps it the size of the window.
    w->metal = SDL_Metal_CreateView(w->sdl);
    void *layer = w->metal ? SDL_Metal_GetLayer(w->metal) : NULL;
    if (!layer) {
        fprintf(stderr, "wye: cannot create a Metal view: %s\n", SDL_GetError());
        if (w->metal) SDL_Metal_DestroyView(w->metal);
        SDL_DestroyWindow(w->sdl);
        free(w);
        return NULL;
    }
    cocoa_layer_set_vsync(layer, opt.vsync);
#else
    w->gl = SDL_GL_CreateContext(w->sdl);
    if (!w->gl) {
        fprintf(stderr, "wye: cannot create an OpenGL 3.3 context: %s\n", SDL_GetError());
        SDL_DestroyWindow(w->sdl);
        free(w);
        return NULL;
    }
    SDL_GL_MakeCurrent(w->sdl, w->gl);
    SDL_GL_SetSwapInterval(opt.vsync ? 1 : 0);
#endif
    w->id = SDL_GetWindowID(w->sdl);
    if (g_sdl.count == g_sdl.cap) {
        g_sdl.cap = g_sdl.cap ? g_sdl.cap * 2 : 4;
        g_sdl.windows = realloc(g_sdl.windows, g_sdl.cap * sizeof *g_sdl.windows);
        ASSERT(g_sdl.windows);
    }
    g_sdl.windows[g_sdl.count++] = w;
    if (opt.x || opt.y) SDL_SetWindowPosition(w->sdl, opt.x, opt.y);
    SDL_StartTextInput(w->sdl);
#ifdef __APPLE__
    if (!opt.hidden) {
        void *ns = SDL_GetPointerProperty(SDL_GetWindowProperties(w->sdl),
                                          SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
        if (ns) {
            cocoa_unify_titlebar(ns);
            // The content now covers the whole frame, which SDL is not told about: asking for
            // the size again makes it measure the window, title bar included.
            SDL_SetWindowSize(w->sdl, opt.width, opt.height);
            SDL_SyncWindow(w->sdl);
        }
    }
#endif
    return w;
}

// While the person drags the window's edge the system runs a loop of its own,
// and the application's does not get to draw until the button is released. SDL
// sends an expose event with data1 1 from inside that loop, on the main thread,
// to the event watches, which may draw there.
static bool SDLCALL live_resize_watch(void *userdata, SDL_Event *e) {
    Window *w = userdata;
    if (e->type != SDL_EVENT_WINDOW_EXPOSED || e->window.data1 != 1) return true;
    if (e->window.windowID != w->id) return true; // another window's
    if (!w->live_redraw || w->in_live_redraw) return true;
    w->in_live_redraw = true;
    w->live_redraw(w->live_redraw_user);
    w->in_live_redraw = false;
    return true;
}

void window_set_live_redraw(Window *w, WindowRedraw redraw, void *user) {
    if (!w->live_redraw && redraw) SDL_AddEventWatch(live_resize_watch, w);
    if (w->live_redraw && !redraw) SDL_RemoveEventWatch(live_resize_watch, w);
    w->live_redraw = redraw;
    w->live_redraw_user = user;
}

void window_close(Window *w) {
    if (!w) return;
    for (u32 i = 0; i < g_sdl.count; i++)
        if (g_sdl.windows[i] == w) {
            g_sdl.windows[i] = g_sdl.windows[--g_sdl.count];
            break;
        }
    if (w->live_redraw) SDL_RemoveEventWatch(live_resize_watch, w);
    window_a11y_publish(w, NULL, NULL, 0);
    window_audio_close(w);
    if (w->sound) SDL_DestroyAudioStream(w->sound);
    for (u32 i = 0; i < MOUSE_CURSOR_COUNT; i++)
        if (w->cursors[i]) SDL_DestroyCursor(w->cursors[i]);
#ifdef WYE_METAL
    SDL_Metal_DestroyView(w->metal);
#else
    SDL_GL_DestroyContext(w->gl);
#endif
    SDL_DestroyWindow(w->sdl);
    free(w);
}

void platform_shutdown(void) {
    free(g_clipboard);
    g_clipboard = NULL;
    free((char *)g_clipboard_image.ptr);
    g_clipboard_image = (Str){0};
    g_private_clipboard = false;
    platform_a11y_shutdown();
    if (!g_sdl.started) return;
#ifdef __APPLE__
    SDL_RemoveEventWatch(wheel_watch, NULL);
#endif
    free(g_sdl.windows);
    memset(&g_sdl, 0, sizeof g_sdl);
    SDL_Quit();
}

static void copy_text(Event *ev, const char *text) {
    if (!text) text = "";
    usize n = strlen(text);
    if (n >= sizeof ev->text) n = sizeof ev->text - 1;
    memcpy(ev->text, text, n);
    ev->text[n] = 0;
}

// The window an SDL event is for; NULL for one that is for none, or for a window that is gone.
static Window *event_window(const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        return window_by_id(e->key.windowID);
    case SDL_EVENT_TEXT_INPUT:
        return window_by_id(e->text.windowID);
    case SDL_EVENT_TEXT_EDITING:
        return window_by_id(e->edit.windowID);
    case SDL_EVENT_MOUSE_MOTION:
        return window_by_id(e->motion.windowID);
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        return window_by_id(e->button.windowID);
    case SDL_EVENT_MOUSE_WHEEL:
        return window_by_id(e->wheel.windowID);
    case SDL_EVENT_DROP_FILE:
    case SDL_EVENT_DROP_POSITION:
    case SDL_EVENT_DROP_COMPLETE:
        return window_by_id(e->drop.windowID);
    default:
        break;
    }
    if (e->type >= SDL_EVENT_WINDOW_FIRST && e->type <= SDL_EVENT_WINDOW_LAST)
        return window_by_id(e->window.windowID);
    if (e->type == g_sdl.timer_event || e->type == g_sdl.open_event)
        return window_by_id(e->user.windowID);
    return NULL;
}

// Fills *ev from an SDL event; false for events Wye does not care about.
static bool translate(const SDL_Event *e, Event *ev) {
    Window *w = event_window(e);
    ev->window = w;
    // Clear everything but the (large) text buffer, which only needs a terminator.
    ev->kind = EV_NONE;
    ev->key = ev->key_char = 0;
    ev->repeat = false;
    ev->text[0] = 0;
    ev->x = ev->y = ev->scroll_x = ev->scroll_y = 0;
    ev->button = ev->clicks = ev->timer_id = 0;
    ev->scroll_precise = false;
    f32 scale = w ? SDL_GetWindowPixelDensity(w->sdl) : 1;
    if (scale <= 0) scale = 1;
    ev->mods = translate_mods(SDL_GetModState());
    if (e->type == SDL_EVENT_QUIT) {
        ev->kind = EV_QUIT;
        return true;
    }
    if (e->type == SDL_EVENT_SYSTEM_THEME_CHANGED) {
        ev->kind = EV_APPEARANCE;
        return true;
    }
    if (e->type == g_sdl.wake_event) {
        ev->kind = EV_WAKE;
        return true;
    }
    if (e->type == g_sdl.a11y_event) {
        A11yPost *post = e->user.data1;
        ev->kind = EV_A11Y;
        ev->a11y_request = post->request;
        ev->a11y_id = post->id;
        ev->a11y_start = post->start;
        ev->a11y_len = post->len;
        copy_text(ev, post->value);
        free(post);
        return w != NULL; // a window closed meanwhile asks nothing
    }
    if (e->type == g_sdl.action_event || e->type == g_sdl.open_event) {
        ev->kind = e->type == g_sdl.action_event ? EV_ACTION : EV_FILE_DROP;
        ev->x = ev->y = -1;
        copy_text(ev, e->user.data1);
        SDL_free(e->user.data1);
        // The answer of a dialog whose window was closed meanwhile is for no one.
        return e->type == g_sdl.action_event || w;
    }
    // A file the system asks to open (the Finder, `open -a Wye`) while no window has the
    // keyboard is for the process: the application finds it a window.
    if (e->type == SDL_EVENT_DROP_FILE && !e->drop.windowID) {
        ev->kind = EV_FILE_DROP;
        ev->x = ev->y = -1;
        copy_text(ev, e->drop.data);
        return true;
    }
    // Everything below is for a window: one that was closed since gets nothing.
    if (!w) return false;
    switch (e->type) {
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        ev->kind = EV_CLOSE;
        return true;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        ev->kind = EV_RESIZE;
        return true;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        ev->kind = EV_FOCUS;
        return true;
    case SDL_EVENT_WINDOW_EXPOSED:
    case SDL_EVENT_WINDOW_FOCUS_LOST: // what shows only in a focused window, scroll bars
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_SHOWN:
        ev->kind = EV_REDRAW;
        return true;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        // While a system dialog has the keyboard, its keys are not ours.
        if (!(SDL_GetWindowFlags(w->sdl) & SDL_WINDOW_INPUT_FOCUS)) return false;
        ev->kind = e->type == SDL_EVENT_KEY_DOWN ? EV_KEY_DOWN : EV_KEY_UP;
        ev->key = translate_key(e->key.key);
        ev->mods = translate_mods(e->key.mod);
        if (e->key.mod & SDL_KMOD_SHIFT) {
            SDL_Keycode c = SDL_GetKeyFromScancode(e->key.scancode, SDL_KMOD_SHIFT, false);
            if (c > 32 && c < 127 && (u32)c != ev->key) ev->key_char = (u32)c;
        }
        ev->repeat = e->key.repeat;
        return true;
    case SDL_EVENT_TEXT_INPUT:
        ev->kind = EV_TEXT;
        copy_text(ev, e->text.text);
        return true;
    case SDL_EVENT_TEXT_EDITING:
        ev->kind = EV_TEXT_EDITING;
        copy_text(ev, e->edit.text);
        return true;
    case SDL_EVENT_MOUSE_MOTION:
        ev->kind = EV_MOUSE_MOVE;
        ev->x = e->motion.x * scale;
        ev->y = e->motion.y * scale;
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        ev->kind = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN ? EV_MOUSE_DOWN : EV_MOUSE_UP;
        ev->x = e->button.x * scale;
        ev->y = e->button.y * scale;
        ev->button = e->button.button;
        ev->clicks = e->button.clicks;
        return true;
    case SDL_EVENT_MOUSE_WHEEL: {
        ev->kind = EV_SCROLL;
        f32 dx = e->wheel.x, dy = e->wheel.y;
        if (e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) dx = -dx, dy = -dy;
        // SDL reports trackpad motion as fractions of a "line" (one tenth of a
        // point on macOS) and wheel notches as whole numbers. Give notches a
        // useful distance and pass trackpad motion through one to one: the
        // glide after the fingers leave is the system's, and arrives as more
        // of the same events.
        bool notch = dx == (f32)(int)dx && dy == (f32)(int)dy;
#ifdef __APPLE__
        if (g_wheel_precise) notch = false;
#endif
        f32 unit = (notch ? 48.0f : 10.0f) * scale;
        ev->scroll_x = dx * unit;
        ev->scroll_y = -dy * unit;
        ev->scroll_precise = !notch;
        ev->x = e->wheel.mouse_x * scale;
        ev->y = e->wheel.mouse_y * scale;
        return true;
    }
    case SDL_EVENT_DROP_FILE:
        ev->kind = EV_FILE_DROP;
        ev->x = e->drop.x * scale;
        ev->y = e->drop.y * scale;
        copy_text(ev, e->drop.data);
        return true;
    case SDL_EVENT_DROP_POSITION:
        ev->kind = EV_FILE_DRAG;
        ev->x = e->drop.x * scale;
        ev->y = e->drop.y * scale;
        return true;
    case SDL_EVENT_DROP_COMPLETE: // also sent when the drag leaves the window
        ev->kind = EV_FILE_DRAG_END;
        return true;
    default:
        break;
    }
    if (e->type == g_sdl.timer_event) {
        ev->kind = EV_TIMER;
        ev->timer_id = (u32)e->user.code;
        return true;
    }
    return false;
}

bool platform_poll(Event *ev) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (translate(&e, ev)) return true;
    }
    return false;
}

bool platform_wait(Event *ev, int timeout_ms) {
    SDL_Event e;
    if (!SDL_WaitEventTimeout(&e, timeout_ms)) return false;
    if (translate(&e, ev)) return true;
    return platform_poll(ev);
}

void platform_wake(void) {
    if (!g_sdl.started) return;
    SDL_Event e;
    SDL_zero(e);
    e.type = g_sdl.wake_event;
    SDL_PushEvent(&e);
}

bool platform_stays_without_windows(void) {
#ifdef __APPLE__
    return true;
#else
    return false;
#endif
}

void window_make_current(Window *w) {
#ifdef WYE_METAL
    UNUSED(w);
#else
    SDL_GL_MakeCurrent(w->sdl, w->gl);
#endif
}

void window_raise(Window *w) {
    if (w->hidden) return;
    if (SDL_GetWindowFlags(w->sdl) & SDL_WINDOW_MINIMIZED) SDL_RestoreWindow(w->sdl);
    SDL_RaiseWindow(w->sdl);
}

void window_minimize(Window *w) {
    if (!w->hidden) SDL_MinimizeWindow(w->sdl);
}

bool window_is_drawn(Window *w) {
    // A hidden window is a scripted one, which reads back what it draws.
    if (w->hidden) return true;
    return !(SDL_GetWindowFlags(w->sdl) &
             (SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED | SDL_WINDOW_HIDDEN));
}

void window_frame(Window *w, int *x, int *y, int *width, int *height, u32 *display) {
    SDL_GetWindowPosition(w->sdl, x, y);
    SDL_GetWindowSize(w->sdl, width, height);
    if (display) {
        // The place of the display among those connected, which is what stays the same from one
        // run to the next; SDL's own ids do not.
        SDL_DisplayID id = SDL_GetDisplayForWindow(w->sdl);
        int n = 0;
        SDL_DisplayID *all = SDL_GetDisplays(&n);
        *display = 0;
        for (int i = 0; all && i < n; i++)
            if (all[i] == id) *display = (u32)i;
        SDL_free(all);
    }
}

void window_place(Window *w, int x, int y, int width, int height) {
    SDL_SetWindowSize(w->sdl, width, height);
    SDL_SetWindowPosition(w->sdl, x, y);
}

bool window_frame_on_screen(int x, int y, int width, int height) {
    int n = 0;
    SDL_DisplayID *all = SDL_GetDisplays(&n);
    bool on = false;
    for (int i = 0; all && i < n && !on; i++) {
        SDL_Rect b;
        if (!SDL_GetDisplayBounds(all[i], &b)) continue;
        // Enough of the title bar to drag the window by.
        on = x + width > b.x + 40 && x < b.x + b.w - 40 && y >= b.y - 4 && y < b.y + b.h - 40;
    }
    SDL_free(all);
    return on && width >= 200 && height >= 150;
}

void window_size(Window *w, int *width_px, int *height_px, f32 *scale) {
    SDL_GetWindowSizeInPixels(w->sdl, width_px, height_px);
    if (scale) {
        *scale = SDL_GetWindowPixelDensity(w->sdl);
        if (*scale <= 0) *scale = 1;
    }
}

f32 window_titlebar_height(Window *w, f32 *buttons_end) {
    if (buttons_end) *buttons_end = 0;
#ifdef __APPLE__
    if (w->hidden) return 0;
    void *ns = SDL_GetPointerProperty(SDL_GetWindowProperties(w->sdl),
                                      SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
    return ns ? cocoa_titlebar_height(ns, buttons_end) : 0;
#else
    UNUSED(w);
    return 0;
#endif
}

f32 window_refresh_rate(Window *w) {
    const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(w->sdl));
    return mode && mode->refresh_rate > 1 ? mode->refresh_rate : 60.0f;
}

void *window_surface(Window *w) {
#ifdef WYE_METAL
    return SDL_Metal_GetLayer(w->metal);
#else
    UNUSED(w);
    return NULL;
#endif
}

void window_swap(Window *w) {
#ifdef WYE_METAL
    UNUSED(w); // the renderer presents its own frames
#else
    SDL_GL_SwapWindow(w->sdl);
#endif
}

void window_set_title(Window *w, const char *title) {
    SDL_SetWindowTitle(w->sdl, title);
}

void window_set_opacity(Window *w, f32 opacity) {
    SDL_SetWindowOpacity(w->sdl, opacity);
}

f32 window_opacity(Window *w) {
    f32 now = SDL_GetWindowOpacity(w->sdl);
    return now < 0 ? 1 : now; // the system could not say: opaque
}

void window_show(Window *w) {
    SDL_ShowWindow(w->sdl);
    SDL_RaiseWindow(w->sdl);
}

bool window_fullscreen(Window *w) {
    return (SDL_GetWindowFlags(w->sdl) & SDL_WINDOW_FULLSCREEN) != 0;
}

void window_set_fullscreen(Window *w, bool on) {
    SDL_SetWindowFullscreen(w->sdl, on);
}

// Runs on SDL's timer thread: forward to the event queue.
static Uint32 SDLCALL timer_callback(void *userdata, SDL_TimerID id, Uint32 interval) {
    SDL_Event e;
    SDL_zero(e);
    e.type = g_sdl.timer_event;
    e.user.windowID = (Uint32)(uintptr_t)userdata;
    e.user.code = (Sint32)id;
    SDL_PushEvent(&e);
    return interval;
}

void window_set_icon(Window *w, const u8 *rgba, int width, int height) {
    SDL_Surface *surface =
        SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, (void *)rgba, width * 4);
    if (!surface) return;
    SDL_SetWindowIcon(w->sdl, surface);
    SDL_DestroySurface(surface);
}

void window_set_cursor(Window *w, MouseCursor cursor) {
    static const SDL_SystemCursor k_shapes[MOUSE_CURSOR_COUNT] = {
        SDL_SYSTEM_CURSOR_DEFAULT, SDL_SYSTEM_CURSOR_EW_RESIZE, SDL_SYSTEM_CURSOR_NS_RESIZE};
    if (cursor >= MOUSE_CURSOR_COUNT) return;
    if (cursor != w->cursor) {
        if (!w->cursors[cursor]) w->cursors[cursor] = SDL_CreateSystemCursor(k_shapes[cursor]);
        if (!w->cursors[cursor] || !SDL_SetCursor(w->cursors[cursor])) return;
        w->cursor = cursor;
    }
#ifdef __APPLE__
    // Asked again at every move of the pointer: SDL alone leaves the arrow on screen until the
    // pointer leaves the window (see cocoa_set_cursor).
    if (!w->hidden) cocoa_set_cursor(cursor);
#endif
}

void window_set_ime_rect(Window *w, f32 x, f32 y, f32 width, f32 height) {
    f32 scale = SDL_GetWindowPixelDensity(w->sdl);
    if (scale <= 0) scale = 1;
    SDL_Rect r = {(int)(x / scale), (int)(y / scale), (int)(width / scale) + 1,
                  (int)(height / scale) + 1};
    SDL_SetTextInputArea(w->sdl, &r, 0);
}

u32 window_timer_add(Window *w, u32 interval_ms) {
    return (u32)SDL_AddTimer(interval_ms, timer_callback, (void *)(uintptr_t)w->id);
}

void window_timer_remove(Window *w, u32 timer_id) {
    UNUSED(w);
    SDL_RemoveTimer((SDL_TimerID)timer_id);
}

static void post_string(u32 type, u32 window_id, const char *text) {
    SDL_Event e;
    SDL_zero(e);
    e.type = type;
    e.user.windowID = window_id;
    e.user.data1 = SDL_strdup(text);
    SDL_PushEvent(&e);
}

void window_post_action(const char *action) {
    if (g_sdl.started) post_string(g_sdl.action_event, 0, action);
}

bool window_screen_origin(Window *w, int *x, int *y) {
    *x = *y = 0;
    if (w->hidden) return false;
    SDL_GetWindowPosition(w->sdl, x, y); // stays 0, 0 where the system does not say (Wayland)
    return true;
}

void window_post_a11y(Window *w, u8 request, u64 id, u32 start, u32 len, const char *value) {
    if (!g_sdl.started) return;
    A11yPost *post = calloc(1, sizeof *post);
    ASSERT(post);
    *post = (A11yPost){request, id, start, len, {0}};
    snprintf(post->value, sizeof post->value, "%s", value ? value : "");
    SDL_Event e;
    SDL_zero(e);
    e.type = g_sdl.a11y_event;
    e.user.windowID = w->id;
    e.user.data1 = post;
    SDL_PushEvent(&e);
}

void *window_native(Window *w) {
#ifdef __APPLE__
    if (w->hidden) return NULL;
    return SDL_GetPointerProperty(SDL_GetWindowProperties(w->sdl),
                                  SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
#else
    UNUSED(w);
    return NULL;
#endif
}

void window_set_menus(Window *w, const MenuItem *items, u32 count, MenuEnabled enabled,
                      void *user) {
#ifdef __APPLE__
    void *ns = SDL_GetPointerProperty(SDL_GetWindowProperties(w->sdl),
                                      SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
    if (ns) cocoa_set_menus(ns, items, count, enabled, user);
#else
    UNUSED(w), UNUSED(items), UNUSED(count), UNUSED(enabled), UNUSED(user);
#endif
}

int window_menu_click(Window *w, const char *path) {
    UNUSED(w);
#ifdef __APPLE__
    return cocoa_menu_click(path);
#else
    UNUSED(path);
    return 0;
#endif
}

void platform_tray_show(const u8 *rgba, int size, TrayMenu menu, void *user) {
#ifdef __APPLE__
    cocoa_tray_show(rgba, size, menu, user);
#else
    UNUSED(rgba), UNUSED(size), UNUSED(menu), UNUSED(user);
#endif
}

void platform_tray_hide(void) {
#ifdef __APPLE__
    cocoa_tray_hide();
#endif
}

void platform_tray_set_count(u32 count) {
#ifdef __APPLE__
    cocoa_tray_set_count(count);
#else
    UNUSED(count);
#endif
}

u8 *platform_tray_picture(int *width, int *height) {
#ifdef __APPLE__
    return cocoa_tray_picture(width, height);
#else
    UNUSED(width), UNUSED(height);
    return NULL;
#endif
}

// May run on another thread: hand the paths to the event queue.
static void SDLCALL dialog_done(void *userdata, const char *const *files, int filter) {
    UNUSED(filter);
    for (; files && *files; files++)
        post_string(g_sdl.open_event, (u32)(uintptr_t)userdata, *files);
}

static bool is_hidden(Window *w) {
    return (SDL_GetWindowFlags(w->sdl) & SDL_WINDOW_HIDDEN) != 0;
}

bool window_has_focus(Window *w) {
    return (SDL_GetWindowFlags(w->sdl) & SDL_WINDOW_INPUT_FOCUS) != 0;
}

bool window_dark_appearance(Window *w) {
    UNUSED(w);
    return SDL_GetSystemTheme() != SDL_SYSTEM_THEME_LIGHT;
}

void window_notify(Window *w, const char *title, const char *body) {
    if (is_hidden(w)) return;
#ifdef __APPLE__
    // One bounce of the Dock icon; "until focused" would bounce without end.
    SDL_FlashWindow(w->sdl, SDL_FLASH_BRIEFLY);
    cocoa_notify(title, body);
#else
    UNUSED(title), UNUSED(body);
    SDL_FlashWindow(w->sdl, SDL_FLASH_UNTIL_FOCUSED);
#endif
}

void window_beep(Window *w) {
    if (is_hidden(w)) return;
#ifdef __APPLE__
    cocoa_beep();
#endif
}

void window_set_badge(Window *w, u32 count) {
    if (is_hidden(w)) return;
#ifdef __APPLE__
    cocoa_set_badge(count);
#else
    UNUSED(count);
#endif
}

void window_open_dialog(Window *w, bool folder, const char *start_dir) {
    if (is_hidden(w)) return;
    if (folder)
        SDL_ShowOpenFolderDialog(dialog_done, (void *)(uintptr_t)w->id, w->sdl, start_dir, false);
    else
        SDL_ShowOpenFileDialog(dialog_done, (void *)(uintptr_t)w->id, w->sdl, NULL, 0, start_dir,
                               true);
}

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

// Moves path into dir under its own name, or with a number added when the
// name is taken. The name it got goes to `name`.
static bool move_into(const char *path, const char *dir, char *name, usize cap) {
    for (int n = 1; n < 1000; n++) {
        char target[4096];
        if (n == 1)
            snprintf(name, cap, "%s", base_name(path));
        else
            snprintf(name, cap, "%s.%d", base_name(path), n);
        snprintf(target, sizeof target, "%s/%s", dir, name);
        if (os_file_info(target).exists) continue;
        return rename(path, target) == 0;
    }
    return false;
}

#ifndef __APPLE__
// The freedesktop.org trash: the file, and a note of where it came from.
static bool xdg_trash(const char *path) {
    const char *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    char trash[2048], files[2100], info[2100], name[1024], note[4096];
    if (data && *data)
        snprintf(trash, sizeof trash, "%s/Trash", data);
    else if (home && *home)
        snprintf(trash, sizeof trash, "%s/.local/share/Trash", home);
    else
        return false;
    snprintf(files, sizeof files, "%s/files", trash);
    snprintf(info, sizeof info, "%s/info", trash);
    // The folders above it may not exist yet either.
    for (char *p = trash + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        mkdir(trash, 0700);
        *p = '/';
    }
    mkdir(trash, 0700);
    mkdir(files, 0700);
    mkdir(info, 0700);
    if (!move_into(path, files, name, sizeof name)) return false; // another disk, most likely
    snprintf(note, sizeof note, "%s/%s.trashinfo", info, name);
    FILE *f = fopen(note, "w");
    if (f) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        char when[32];
        strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%S", &tm);
        fputs("[Trash Info]\nPath=", f);
        for (const u8 *p = (const u8 *)path; *p; p++) {
            bool plain = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                         (*p >= '0' && *p <= '9') || strchr("/-_.~", *p);
            if (plain)
                fputc(*p, f);
            else
                fprintf(f, "%%%02X", *p);
        }
        fprintf(f, "\nDeletionDate=%s\n", when);
        fclose(f);
    }
    return true;
}
#endif

u8 *platform_decode_image(Str data, int *width, int *height) {
    if (png_is(data)) return png_decode(data, width, height);
#ifdef __APPLE__
    return cocoa_decode_image(data.ptr, data.len, width, height);
#else
    return NULL;
#endif
}

f32 *platform_pdf_pages(Str data, u32 *count) {
    *count = 0;
#ifdef __APPLE__
    return cocoa_pdf_pages(data.ptr, data.len, count);
#else
    return NULL;
#endif
}

u8 *platform_pdf_render(Str data, u32 page, int width, int height) {
#ifdef __APPLE__
    return cocoa_pdf_render(data.ptr, data.len, page, width, height);
#else
    UNUSED(data);
    UNUSED(page);
    UNUSED(width);
    UNUSED(height);
    return NULL;
#endif
}

void window_open_url(Window *w, const char *url) {
    bool web =
        !strncmp(url, "http://", 7) || !strncmp(url, "https://", 8) || !strncmp(url, "mailto:", 7);
    if (web && !is_hidden(w)) SDL_OpenURL(url);
}

void window_open_file(Window *w, const char *path) {
    if (is_hidden(w) || path[0] != '/') return;
    // The path as an address: every byte that is not plainly part of one written as %XX.
    char url[4200] = "file://";
    usize at = strlen(url);
    for (const char *c = path; *c && at + 4 < sizeof url; c++) {
        bool plain = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
                     (*c >= '0' && *c <= '9') || strchr("/-._~", *c);
        at +=
            (usize)snprintf(url + at, sizeof url - at, plain ? "%c" : "%%%02X", (unsigned char)*c);
    }
    SDL_OpenURL(url);
}

bool platform_trash(const char *path) {
    const char *dir = getenv("WYE_TRASH_DIR");
    char name[1024];
    if (dir && *dir) return move_into(path, dir, name, sizeof name);
#ifdef __APPLE__
    return cocoa_trash(path);
#else
    return xdg_trash(path);
#endif
}

void window_reveal(Window *w, const char *path) {
    if (is_hidden(w)) return;
#ifdef __APPLE__
    cocoa_reveal(path);
#else
    // The folder that holds it, in whatever file manager is set up.
    char dir[4096];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir && !os_file_info(path).is_dir) *slash = 0;
    char url[4200];
    snprintf(url, sizeof url, "file://%s", dir);
    SDL_OpenURL(url);
#endif
}

// Audio is started on first use: an editor that never records never opens a device.
static bool audio_init(char *error, usize cap) {
    if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) || SDL_InitSubSystem(SDL_INIT_AUDIO))
        return true;
    if (error) snprintf(error, cap, "no audio: %s", SDL_GetError());
    return false;
}

u32 window_audio_devices(Window *w, char (*names)[WINDOW_DEVICE_NAME], u32 cap) {
    if (w->hidden) {
        static const char *const fake[] = {"Test Microphone", "Test Headset"};
        u32 n = MIN(cap, (u32)ARRAY_LEN(fake));
        for (u32 i = 0; i < n; i++) snprintf(names[i], WINDOW_DEVICE_NAME, "%s", fake[i]);
        return n;
    }
    if (!audio_init(NULL, 0)) return 0;
    int count = 0;
    SDL_AudioDeviceID *ids = SDL_GetAudioRecordingDevices(&count);
    u32 n = 0;
    for (int i = 0; ids && i < count && n < cap; i++) {
        const char *name = SDL_GetAudioDeviceName(ids[i]);
        if (name && *name) snprintf(names[n++], WINDOW_DEVICE_NAME, "%s", name);
    }
    SDL_free(ids);
    return n;
}

// The recording device of that name now, or 0. Ids change when devices come and go.
static SDL_AudioDeviceID device_named(const char *name) {
    int count = 0;
    SDL_AudioDeviceID *ids = SDL_GetAudioRecordingDevices(&count), found = 0;
    for (int i = 0; ids && i < count && !found; i++) {
        const char *n = SDL_GetAudioDeviceName(ids[i]);
        if (n && !strncmp(n, name, WINDOW_DEVICE_NAME - 1)) found = ids[i];
    }
    SDL_free(ids);
    return found;
}

bool window_audio_open(Window *w, u32 rate, const char *device, bool *fell_back, char *error,
                       usize cap) {
    *fell_back = false;
    if (w->audio) return true;
    if (w->hidden) {
        snprintf(error, cap, "a hidden window does not record");
        return false;
    }
    if (!audio_init(error, cap)) return false;
    SDL_AudioDeviceID id = SDL_AUDIO_DEVICE_DEFAULT_RECORDING;
    if (device && *device) {
        SDL_AudioDeviceID named = device_named(device);
        if (named)
            id = named;
        else
            *fell_back = true;
    }
    // SDL converts whatever the device gives (often 48 kHz stereo float) to this.
    SDL_AudioSpec spec = {.format = SDL_AUDIO_S16, .channels = 1, .freq = (int)rate};
    w->audio = SDL_OpenAudioDeviceStream(id, &spec, NULL, NULL);
    if (!w->audio) {
        snprintf(error, cap, "cannot open the microphone: %s", SDL_GetError());
        return false;
    }
    if (!SDL_ResumeAudioStreamDevice(w->audio)) {
        snprintf(error, cap, "cannot start the microphone: %s", SDL_GetError());
        SDL_DestroyAudioStream(w->audio);
        w->audio = NULL;
        return false;
    }
    return true;
}

usize window_audio_read(Window *w, i16 *out, usize cap) {
    if (!w->audio || !cap) return 0;
    int n = SDL_GetAudioStreamData(w->audio, out, (int)MIN(cap, (usize)1 << 20) * 2);
    return n > 0 ? (usize)n / 2 : 0;
}

void window_audio_close(Window *w) {
    if (!w->audio) return;
    SDL_DestroyAudioStream(w->audio); // closes the device it opened
    w->audio = NULL;
}

void window_sound_play(Window *w, const i16 *samples, usize count) {
    char error[128];
    if (w->hidden || !count) return;
    if (!w->sound) {
        if (!audio_init(error, sizeof error)) return;
        SDL_AudioSpec spec = {.format = SDL_AUDIO_S16, .channels = 1, .freq = WINDOW_SOUND_RATE};
        w->sound = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (!w->sound) return;
        SDL_ResumeAudioStreamDevice(w->sound);
    }
    SDL_PutAudioStreamData(w->sound, samples, (int)(count * sizeof *samples));
}

bool clipboard_set(Str text) {
    if (g_private_clipboard) {
        free((char *)g_clipboard_image.ptr);
        g_clipboard_image = (Str){0};
        free(g_clipboard);
        g_clipboard = malloc(text.len + 1);
        ASSERT(g_clipboard);
        if (text.len) memcpy(g_clipboard, text.ptr, text.len);
        g_clipboard[text.len] = 0;
        return true;
    }
    char *z = malloc(text.len + 1);
    ASSERT(z);
    if (text.len) memcpy(z, text.ptr, text.len);
    z[text.len] = 0;
    bool ok = SDL_SetClipboardText(z);
    free(z);
    return ok;
}

Str clipboard_get(Arena *arena) {
    if (g_private_clipboard)
        return g_clipboard ? str_dup(arena, str_from_cstr(g_clipboard)) : (Str){0};
    char *text = SDL_GetClipboardText();
    if (!text) return (Str){0};
    Str out = str_dup(arena, str_from_cstr(text));
    SDL_free(text);
    return out;
}

Str clipboard_get_image(Arena *arena) {
    if (g_private_clipboard) return str_dup(arena, g_clipboard_image);
    usize len = 0;
#ifdef __APPLE__
    u8 *bytes = cocoa_clipboard_image(&len);
#else
    // Wayland and X11 offer what a program copied by type; a file manager's copy is a
    // text/uri-list, which is not asked for.
    u8 *bytes = SDL_HasClipboardData("image/png") ? SDL_GetClipboardData("image/png", &len) : NULL;
#endif
    Str out = bytes && len ? str_dup(arena, (Str){(const char *)bytes, len}) : (Str){0};
#ifdef __APPLE__
    free(bytes);
#else
    SDL_free(bytes);
#endif
    return out;
}

void clipboard_set_private_image(Str bytes) {
    if (!g_private_clipboard) return;
    free(g_clipboard);
    g_clipboard = NULL;
    free((char *)g_clipboard_image.ptr);
    g_clipboard_image = (Str){0};
    if (!bytes.len) return;
    char *copy = malloc(bytes.len);
    ASSERT(copy);
    memcpy(copy, bytes.ptr, bytes.len);
    g_clipboard_image = (Str){copy, bytes.len};
}

bool window_save_bmp(const char *path, const u8 *rgba, int width, int height) {
    SDL_Surface *surface =
        SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, (void *)rgba, width * 4);
    if (!surface) return false;
    bool ok = SDL_SaveBMP(surface, path);
    SDL_DestroySurface(surface);
    return ok;
}
