// platform/window: the graphical half of the platform layer: windows, each with
// what the renderer draws to (a Metal layer or an OpenGL context, as Wye was
// built) and its timers, and what the process has once for all of them: the
// event loop and the clipboard.
//
// A process opens any number of windows. The events of all of them come from
// platform_poll and platform_wait, each with the window it is for.
//
// Nothing outside src/platform includes SDL; swapping the windowing library
// means rewriting window_sdl.c only.
#ifndef WYE_WINDOW_H
#define WYE_WINDOW_H

#include "base/arena.h"
#include "base/base.h"
#include "base/keys.h"
#include "base/str.h"

typedef enum EventKind {
    EV_NONE,
    EV_QUIT,   // the application is asked to end (the Dock's Quit, the session ending)
    EV_CLOSE,  // the window's close button
    EV_FOCUS,  // the window became the one the keys go to
    EV_RESIZE, // size or pixel density changed
    EV_REDRAW, // the window was exposed, or gained or lost the focus
    EV_KEY_DOWN,
    EV_KEY_UP,
    EV_TEXT,         // committed text input (UTF-8)
    EV_TEXT_EDITING, // text being composed by an input method (may be empty)
    EV_MOUSE_MOVE,
    EV_MOUSE_DOWN,
    EV_MOUSE_UP,
    EV_SCROLL,
    EV_TIMER,
    EV_WAKE,          // platform_wake was called from another thread
    EV_FILE_DROP,     // a path dropped on the window, or chosen in an open dialog
    EV_FILE_DRAG,     // something being dragged over the window, at x, y; no path yet
    EV_FILE_DRAG_END, // the drag was dropped or left the window
    EV_ACTION,        // chosen from the menu bar: text is the action's name
    EV_APPEARANCE,    // the system switched between light and dark
    EV_A11Y,          // a screen reader asks something of a node (platform/accessibility.h)
} EventKind;

typedef struct Window Window;

typedef struct Event {
    EventKind kind;
    // The window the event is for; NULL for those of the process: EV_QUIT, EV_WAKE, EV_ACTION
    // and EV_APPEARANCE.
    Window *window;
    u32 mods;
    // EV_KEY_*
    u32 key;
    // EV_KEY_*: the character the key makes with Shift on the current keyboard layout, when
    // Shift is held and it differs from key ('/' for Shift+7 on an Italian keyboard); else 0.
    // Bindings are looked up with it, without Shift, when the key itself has none.
    u32 key_char;
    bool repeat;
    // EV_TEXT, EV_FILE_DROP (path)
    char text[1024];
    // EV_MOUSE_*, EV_SCROLL and EV_FILE_DRAG: position in framebuffer pixels.
    // EV_FILE_DROP: where the file was dropped, or -1, -1 for a file chosen in a dialog
    f32 x, y;
    u32 button; // 1 left, 2 middle, 3 right
    u32 clicks;
    // EV_SCROLL: distance in framebuffer pixels, positive scrolls content down/right
    f32 scroll_x, scroll_y;
    bool scroll_precise; // trackpad: already smooth, apply as is
    // EV_TIMER
    u32 timer_id;
    // EV_A11Y: the request (A11yRequestKind), the node's id, a range of its text in the
    // system's units; a value in text.
    u8 a11y_request;
    u64 a11y_id;
    u32 a11y_start, a11y_len;
} Event;

typedef struct WindowOptions {
    const char *title;
    int width, height; // in points
    int x, y; // where its corner goes, in the system's coordinates; 0, 0: where the system puts it
    bool hidden; // for screenshots and benchmarks driven from scripts
    bool vsync;
} WindowOptions;

// Returns NULL (after logging why) when no window, or nothing to draw to, can
// be made. The first window starts the windowing system, which then stays until
// platform_shutdown: closing the last window does not end it.
Window *window_open(WindowOptions options);
void window_close(Window *window);
// Ends the windowing system, once every window is closed.
void platform_shutdown(void);

// Non-blocking; false when no event is pending.
bool platform_poll(Event *event);
// Blocks up to timeout_ms (-1: forever) for an event.
bool platform_wait(Event *event, int timeout_ms);
// Thread-safe: makes the event loop return an EV_WAKE. Does nothing before the first window.
void platform_wake(void);

// Whether the system's applications stay running with no window open, as on macOS, where one
// stays in the Dock with its menu bar.
bool platform_stays_without_windows(void);

// OpenGL: what is drawn next, and the textures made next, are this window's. Metal: nothing.
void window_make_current(Window *window);
// Brings the window in front of the others and gives it the keys; a minimized one is
// restored first. Does nothing for a hidden window.
void window_raise(Window *window);
void window_minimize(Window *window);
// Whether a frame drawn now would be seen: false for a window that is minimized or fully
// covered. Always true for a hidden window, which scripts read the pixels of.
bool window_is_drawn(Window *window);
// Where the window is and how large, in points, and the place of its display among those
// connected (for the session). window_frame_on_screen says whether a frame kept from an
// earlier run can still be reached on the displays there are now.
void window_frame(Window *window, int *x, int *y, int *width, int *height, u32 *display);
bool window_frame_on_screen(int x, int y, int width, int height);
// Moves and sizes the window, in points: the frame a session kept.
void window_place(Window *window, int x, int y, int width, int height);

// While the person drags an edge of the window, the system keeps the event loop
// waiting until the button is released, and the last frame would be stretched to the
// window's new size. redraw is called from inside window_poll or window_wait, on the
// main thread, each time the size may have changed during such a drag, to draw a frame
// at the new size. NULL stops it. Not called for a hidden window, which is never dragged.
typedef void (*WindowRedraw)(void *user);
void window_set_live_redraw(Window *window, WindowRedraw redraw, void *user);

// Framebuffer size in pixels and pixels per point (2.0 on a Retina display).
void window_size(Window *window, int *width_px, int *height_px, f32 *scale);
// Refresh rate of the display the window is on, in Hz (60 when unknown).
f32 window_refresh_rate(Window *window);
// What gfx_new draws to: the window's CAMetalLayer in a Metal build, NULL in
// an OpenGL one, where the context made current by window_open is all it needs.
void *window_surface(Window *window);
// OpenGL: shows the back buffer, waiting for the display when vsync is on.
// Metal: nothing, gfx_present did it.
void window_swap(Window *window);
void window_set_title(Window *window, const char *title);
// How opaque the whole window is, text included: 1 is opaque, less lets what is behind it
// show through. Where the system cannot do it nothing changes. window_opacity says what the
// window has now.
void window_set_opacity(Window *window, f32 opacity);
f32 window_opacity(Window *window);
// The band at the top of the window that the application draws its own title in, under the
// system's window buttons: on macOS the title bar, made transparent, with the content reaching
// the top of the window. Its height in points, and in *buttons_end (when not NULL) where the
// buttons end from the left edge. 0 elsewhere, in full screen and for a hidden window, whose
// content keeps the size it was asked for so scripted coordinates hold.
f32 window_titlebar_height(Window *window, f32 *buttons_end);
// Whether the window is the one the keys go to.
bool window_has_focus(Window *window);
// Whether the system's appearance is dark; true when the system does not say.
bool window_dark_appearance(Window *window);
// For a person who is looking elsewhere: the window asks for attention (the Dock
// icon bounces, the taskbar entry lights up) and, on macOS when Wye runs as an
// application bundle and the person allows it, the system shows a notification
// with this title and text (UTF-8). Does nothing for a hidden window.
void window_notify(Window *window, const char *title, const char *body);
// The system's alert sound, on macOS. Does nothing for a hidden window.
void window_beep(Window *window);
// A count on the application's icon (the Dock's badge on macOS); 0 takes it away. Elsewhere,
// and for a hidden window, nothing.
void window_set_badge(Window *window, u32 count);
void window_show(Window *window);
// Whether the window fills the screen, and making it do so or not (on macOS, in a Space of its
// own, as the green button does).
bool window_fullscreen(Window *window);
void window_set_fullscreen(Window *window, bool on);
// Sets the window's icon (and, on macOS, the application's icon in the Dock)
// from RGBA pixels, top row first.
void window_set_icon(Window *window, const u8 *rgba, int width, int height);

// Tells the input method where the text cursor is (framebuffer pixels), so
// its candidate window appears next to it.
void window_set_ime_rect(Window *window, f32 x, f32 y, f32 w, f32 h);

// The shape of the pointer, for what is under it.
typedef enum MouseCursor {
    MOUSE_ARROW,
    MOUSE_RESIZE_COLUMNS, // a vertical edge, dragged left and right
    MOUSE_RESIZE_ROWS,    // a horizontal edge, dragged up and down
    MOUSE_CURSOR_COUNT
} MouseCursor;
void window_set_cursor(Window *window, MouseCursor cursor);

// Fires EV_TIMER events with the returned id every interval_ms until removed.
u32 window_timer_add(Window *window, u32 interval_ms);
void window_timer_remove(Window *window, u32 timer_id);

// The menu bar, as a flat list: an item belongs to the nearest item above it
// with a lower level. Only macOS has one; elsewhere this does nothing.
typedef struct MenuItem {
    u8 level; // 0: a menu of the bar, 1: an item, 2: an item of a submenu
    bool separator;
    const char *title;
    // Sent back in an EV_ACTION. "native:NAME" is handled by the system: about,
    // hide, hide-others, show-all, minimize, zoom, fullscreen, front.
    const char *action;
    u32 mods, key; // the shortcut to show; key 0 for none
} MenuItem;
// Asked (on the main thread) whether an item can be chosen right now.
typedef bool (*MenuEnabled)(void *user, const char *action);
void window_set_menus(Window *window, const MenuItem *items, u32 count, MenuEnabled enabled,
                      void *user);
// Chooses an item as a click would ("File > Save"), for scripted tests.
// 0: there is no menu bar or no such item, 1: chosen, 2: the item is disabled.
int window_menu_click(Window *window, const char *path);

// The icon Wye keeps at the right of the system's menu bar, with a menu of its own (macOS;
// elsewhere these do nothing). `rgba` is a square picture of `size` pixels, straight alpha,
// top row first, shown at half as many points; only its alpha is used, the system colors it
// as the bar needs. `menu` is asked (on the main thread) for the items each time the menu
// opens: levels 1 and 2, as in one menu of the bar, kept by the application until it is asked
// again. An item chosen arrives as an EV_ACTION, with Wye brought in front of the other
// applications.
typedef u32 (*TrayMenu)(void *user, const MenuItem **items);
void platform_tray_show(const u8 *rgba, int size, TrayMenu menu, void *user);
void platform_tray_hide(void);
// A number beside the icon; none for 0.
void platform_tray_set_count(u32 count);
// For the documentation's pictures: the icon with its number and, under it, its menu open,
// each as the system draws it in its dark appearance, on a plain ground instead of the
// desktop: malloc'd RGBA pixels, top row first. The menu is opened on the screen, away from
// the pointer, for a third of a second to be drawn. NULL when there is no icon, or the system did
// not draw it.
u8 *platform_tray_picture(int *width, int *height);

// Shows the system's dialog to pick files, or a folder. Each choice arrives
// as an EV_FILE_DROP. Does nothing for a hidden window.
void window_open_dialog(Window *window, bool folder, const char *start_dir);
// Decodes an image file's contents into malloc'd RGBA pixels with premultiplied
// alpha. PNG everywhere; on macOS also what the system knows (JPEG, GIF, WebP,
// HEIC, TIFF, SVG...). NULL when it cannot. Safe from any thread.
u8 *platform_decode_image(Str data, int *width, int *height);
// PDF documents, read and drawn by the system: on macOS only, elsewhere both fail.
// The most pages a document may have; one with more is refused.
#define PLATFORM_PDF_MAX_PAGES 20000
// The size of each page in points as it is shown (its crop box, turned by its rotation):
// malloc'd pairs of width and height, `*count` pairs. NULL when the data is not a PDF that
// can be drawn, or is locked by a password. Safe from any thread.
f32 *platform_pdf_pages(Str data, u32 *count);
// Draws page `page` (from 0) on white to fill width x height pixels: malloc'd RGBA with
// premultiplied alpha, top row first. NULL when it cannot. Safe from any thread.
u8 *platform_pdf_render(Str data, u32 page, int width, int height);
// Opens a web address in the browser. Only http, https and mailto, and not
// for a hidden window.
void window_open_url(Window *window, const char *url);
// Opens a file with the program the system has for its kind (a video in the player). Not for
// a hidden window.
void window_open_file(Window *window, const char *path);
// Moves a file or folder to the Trash. With $WYE_TRASH_DIR set it is moved
// there instead (tests).
bool platform_trash(const char *path);
// Shows a file in the Finder or the file manager. Not for a hidden window.
void window_reveal(Window *window, const char *path);

// The microphone (voice input): a recording device, converted to 16-bit mono samples at
// `rate`. Opening it may make the system ask the person for permission. A hidden window never
// opens it, so a scripted run cannot record the room it runs in.
#define WINDOW_DEVICE_NAME 128
// The recording devices there are now, by name, at most cap of them. A hidden window lists
// two that do not exist, "Test Microphone" and "Test Headset", so that a script can choose
// one on any machine.
u32 window_audio_devices(Window *window, char (*names)[WINDOW_DEVICE_NAME], u32 cap);
// `device` is a name from window_audio_devices, or NULL or "" for the system's default
// device, which follows the system's choice. A named device that is not there (unplugged)
// falls back to the default and sets *fell_back. False with the reason in `error` when no
// device can be opened.
bool window_audio_open(Window *window, u32 rate, const char *device, bool *fell_back, char *error,
                       usize cap);
// The samples recorded since the last call, at most cap of them; 0 when there are none.
usize window_audio_read(Window *window, i16 *out, usize cap);
// Stops recording. Safe when it is not open.
void window_audio_close(Window *window);

// A short sound, played now or after those still playing: 16-bit mono samples at
// WINDOW_SOUND_RATE. The output device is opened at the first one and kept until the window
// closes. A hidden window plays nothing, and where no device opens nothing is heard.
#define WINDOW_SOUND_RATE 44100
void window_sound_play(Window *window, const i16 *samples, usize count);

// The system's clipboard; with a hidden window (scripts, tests) a private one inside the
// process instead.
bool clipboard_set(Str text);
// Empty string when the clipboard holds no text.
Str clipboard_get(Arena *arena);
// A picture on the clipboard, as the bytes of a PNG file (on macOS a TIFF, as some
// applications copy, is turned into one); empty when there is none, and when the clipboard
// holds files: a file copied in the Finder brings its icon along, which is not what was meant.
Str clipboard_get_image(Arena *arena);
// Puts a picture's bytes on the private clipboard of a hidden window, in place of its text;
// for scripts and tests. clipboard_set takes it away, as a copy replaces a picture.
void clipboard_set_private_image(Str bytes);

// Saves RGBA pixels (top row first) as a BMP file.
bool window_save_bmp(const char *path, const u8 *rgba, int width, int height);

#endif
