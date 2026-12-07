#include "platform/window.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>

struct Window {
    SDL_Window *sdl;
    SDL_GLContext gl;
    u32 wake_event;
    u32 timer_event;
    f32 scale;
};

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

Window *window_open(WindowOptions opt) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "wye: SDL_Init failed: %s\n", SDL_GetError());
        return NULL;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);

    SDL_WindowFlags flags =
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (opt.hidden) flags |= SDL_WINDOW_HIDDEN;
    Window *w = calloc(1, sizeof *w);
    ASSERT(w);
    w->sdl = SDL_CreateWindow(opt.title ? opt.title : "Wye", opt.width, opt.height, flags);
    if (!w->sdl) {
        fprintf(stderr, "wye: cannot create a window: %s\n", SDL_GetError());
        free(w);
        SDL_Quit();
        return NULL;
    }
    w->gl = SDL_GL_CreateContext(w->sdl);
    if (!w->gl) {
        fprintf(stderr, "wye: cannot create an OpenGL 3.3 context: %s\n", SDL_GetError());
        SDL_DestroyWindow(w->sdl);
        free(w);
        SDL_Quit();
        return NULL;
    }
    SDL_GL_MakeCurrent(w->sdl, w->gl);
    SDL_GL_SetSwapInterval(opt.vsync ? 1 : 0);
    u32 base = SDL_RegisterEvents(2);
    w->wake_event = base;
    w->timer_event = base + 1;
    SDL_StartTextInput(w->sdl);
    return w;
}

void window_close(Window *w) {
    if (!w) return;
    SDL_GL_DestroyContext(w->gl);
    SDL_DestroyWindow(w->sdl);
    free(w);
    SDL_Quit();
}

static void copy_text(Event *ev, const char *text) {
    if (!text) text = "";
    usize n = strlen(text);
    if (n >= sizeof ev->text) n = sizeof ev->text - 1;
    memcpy(ev->text, text, n);
    ev->text[n] = 0;
}

// Fills *ev from an SDL event; false for events Wye does not care about.
static bool translate(Window *w, const SDL_Event *e, Event *ev) {
    // Clear everything but the (large) text buffer, which only needs a terminator.
    ev->kind = EV_NONE;
    ev->key = 0;
    ev->repeat = false;
    ev->text[0] = 0;
    ev->x = ev->y = ev->scroll_x = ev->scroll_y = 0;
    ev->button = ev->clicks = ev->timer_id = 0;
    ev->scroll_precise = false;
    f32 scale = SDL_GetWindowPixelDensity(w->sdl);
    if (scale <= 0) scale = 1;
    ev->mods = translate_mods(SDL_GetModState());
    switch (e->type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        ev->kind = EV_QUIT;
        return true;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        ev->kind = EV_RESIZE;
        return true;
    case SDL_EVENT_WINDOW_EXPOSED:
        ev->kind = EV_REDRAW;
        return true;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        ev->kind = e->type == SDL_EVENT_KEY_DOWN ? EV_KEY_DOWN : EV_KEY_UP;
        ev->key = translate_key(e->key.key);
        ev->mods = translate_mods(e->key.mod);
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
        // useful distance and pass trackpad motion through one to one.
        bool notch = dx == (f32)(int)dx && dy == (f32)(int)dy;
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
        copy_text(ev, e->drop.data);
        return true;
    default:
        break;
    }
    if (e->type == w->wake_event) {
        ev->kind = EV_WAKE;
        return true;
    }
    if (e->type == w->timer_event) {
        ev->kind = EV_TIMER;
        ev->timer_id = (u32)e->user.code;
        return true;
    }
    return false;
}

bool window_poll(Window *w, Event *ev) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (translate(w, &e, ev)) return true;
    }
    return false;
}

bool window_wait(Window *w, Event *ev, int timeout_ms) {
    SDL_Event e;
    if (!SDL_WaitEventTimeout(&e, timeout_ms)) return false;
    if (translate(w, &e, ev)) return true;
    return window_poll(w, ev);
}

void window_wake(Window *w) {
    SDL_Event e;
    SDL_zero(e);
    e.type = w->wake_event;
    SDL_PushEvent(&e);
}

void window_size(Window *w, int *width_px, int *height_px, f32 *scale) {
    SDL_GetWindowSizeInPixels(w->sdl, width_px, height_px);
    if (scale) {
        *scale = SDL_GetWindowPixelDensity(w->sdl);
        if (*scale <= 0) *scale = 1;
    }
}

f32 window_refresh_rate(Window *w) {
    const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(w->sdl));
    return mode && mode->refresh_rate > 1 ? mode->refresh_rate : 60.0f;
}

void window_swap(Window *w) {
    SDL_GL_SwapWindow(w->sdl);
}

void window_set_title(Window *w, const char *title) {
    SDL_SetWindowTitle(w->sdl, title);
}

void window_show(Window *w) {
    SDL_ShowWindow(w->sdl);
    SDL_RaiseWindow(w->sdl);
}

// Runs on SDL's timer thread: forward to the event queue.
static Uint32 SDLCALL timer_callback(void *userdata, SDL_TimerID id, Uint32 interval) {
    SDL_Event e;
    SDL_zero(e);
    e.type = (Uint32)(uintptr_t)userdata;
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

void window_set_ime_rect(Window *w, f32 x, f32 y, f32 width, f32 height) {
    f32 scale = SDL_GetWindowPixelDensity(w->sdl);
    if (scale <= 0) scale = 1;
    SDL_Rect r = {(int)(x / scale), (int)(y / scale), (int)(width / scale) + 1,
                  (int)(height / scale) + 1};
    SDL_SetTextInputArea(w->sdl, &r, 0);
}

u32 window_timer_add(Window *w, u32 interval_ms) {
    return (u32)SDL_AddTimer(interval_ms, timer_callback, (void *)(uintptr_t)w->timer_event);
}

void window_timer_remove(Window *w, u32 timer_id) {
    UNUSED(w);
    SDL_RemoveTimer((SDL_TimerID)timer_id);
}

bool clipboard_set(Str text) {
    char *z = malloc(text.len + 1);
    ASSERT(z);
    if (text.len) memcpy(z, text.ptr, text.len);
    z[text.len] = 0;
    bool ok = SDL_SetClipboardText(z);
    free(z);
    return ok;
}

Str clipboard_get(Arena *arena) {
    char *text = SDL_GetClipboardText();
    if (!text) return (Str){0};
    Str out = str_dup(arena, str_from_cstr(text));
    SDL_free(text);
    return out;
}

bool window_save_bmp(const char *path, const u8 *rgba, int width, int height) {
    SDL_Surface *surface =
        SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, (void *)rgba, width * 4);
    if (!surface) return false;
    bool ok = SDL_SaveBMP(surface, path);
    SDL_DestroySurface(surface);
    return ok;
}
