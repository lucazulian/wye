// platform/window: the graphical half of the platform layer: one window with
// an OpenGL context, its event loop, timers and the clipboard.
//
// Nothing outside src/platform includes SDL; swapping the windowing library
// means rewriting window_sdl.c only.
#ifndef WYE_WINDOW_H
#define WYE_WINDOW_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

typedef enum EventKind {
    EV_NONE,
    EV_QUIT,
    EV_RESIZE, // size or pixel density changed
    EV_REDRAW, // the window was exposed
    EV_KEY_DOWN,
    EV_KEY_UP,
    EV_TEXT,         // committed text input (UTF-8)
    EV_TEXT_EDITING, // text being composed by an input method (may be empty)
    EV_MOUSE_MOVE,
    EV_MOUSE_DOWN,
    EV_MOUSE_UP,
    EV_SCROLL,
    EV_TIMER,
    EV_WAKE, // window_wake was called from another thread
    EV_FILE_DROP,
} EventKind;

// Printable keys use their lowercase ASCII code; the rest are listed here.
typedef enum Key {
    KEY_UNKNOWN = 0,
    KEY_BACKSPACE = 8,
    KEY_TAB = 9,
    KEY_ENTER = 13,
    KEY_ESCAPE = 27,
    KEY_DELETE = 127,
    KEY_LEFT = 256,
    KEY_RIGHT,
    KEY_UP,
    KEY_DOWN,
    KEY_PAGE_UP,
    KEY_PAGE_DOWN,
    KEY_HOME,
    KEY_END,
    KEY_F1,
    KEY_F2,
    KEY_F3,
    KEY_F4,
    KEY_F5,
    KEY_F6,
    KEY_F7,
    KEY_F8,
    KEY_F9,
    KEY_F10,
    KEY_F11,
    KEY_F12,
} Key;

enum { MOD_SHIFT = 1, MOD_CTRL = 2, MOD_ALT = 4, MOD_SUPER = 8 };

typedef struct Event {
    EventKind kind;
    u32 mods;
    // EV_KEY_*
    u32 key;
    bool repeat;
    // EV_TEXT, EV_FILE_DROP (path)
    char text[1024];
    // EV_MOUSE_* and EV_SCROLL: position in framebuffer pixels
    f32 x, y;
    u32 button; // 1 left, 2 middle, 3 right
    u32 clicks;
    // EV_SCROLL: distance in framebuffer pixels, positive scrolls content down/right
    f32 scroll_x, scroll_y;
    bool scroll_precise; // trackpad: already smooth, apply as is
    // EV_TIMER
    u32 timer_id;
} Event;

typedef struct Window Window;

typedef struct WindowOptions {
    const char *title;
    int width, height; // in points
    bool hidden;       // for screenshots and benchmarks driven from scripts
    bool vsync;
} WindowOptions;

// Returns NULL (after logging why) when no window or GL context can be made.
Window *window_open(WindowOptions options);
void window_close(Window *window);

// Non-blocking; false when no event is pending.
bool window_poll(Window *window, Event *event);
// Blocks up to timeout_ms (-1: forever) for an event.
bool window_wait(Window *window, Event *event, int timeout_ms);
// Thread-safe: makes the event loop return an EV_WAKE.
void window_wake(Window *window);

// Framebuffer size in pixels and pixels per point (2.0 on a Retina display).
void window_size(Window *window, int *width_px, int *height_px, f32 *scale);
// Refresh rate of the display the window is on, in Hz (60 when unknown).
f32 window_refresh_rate(Window *window);
void window_swap(Window *window);
void window_set_title(Window *window, const char *title);
void window_show(Window *window);
// Sets the window's icon (and, on macOS, the application's icon in the Dock)
// from RGBA pixels, top row first.
void window_set_icon(Window *window, const u8 *rgba, int width, int height);

// Tells the input method where the text cursor is (framebuffer pixels), so
// its candidate window appears next to it.
void window_set_ime_rect(Window *window, f32 x, f32 y, f32 w, f32 h);

// Fires EV_TIMER events with the returned id every interval_ms until removed.
u32 window_timer_add(Window *window, u32 interval_ms);
void window_timer_remove(Window *window, u32 timer_id);

bool clipboard_set(Str text);
// Empty string when the clipboard holds no text.
Str clipboard_get(Arena *arena);

// Saves RGBA pixels (top row first) as a BMP file.
bool window_save_bmp(const char *path, const u8 *rgba, int width, int height);

#endif
