// Shared between window_sdl.c and cocoa.m.
#ifndef WYE_WINDOW_INTERNAL_H
#define WYE_WINDOW_INTERNAL_H

#include "platform/window.h"

// Queues an EV_ACTION for the application. Safe from inside the event pump.
void window_post_action(const char *action);
// Queues an EV_A11Y for the window: what a screen reader asked (A11yRequestKind), of which
// node, with a range and a value (may be NULL). Safe from inside the event pump.
void window_post_a11y(Window *w, u8 request, u64 id, u32 start, u32 len, const char *value);
// Where the window's content is on the screen, for what a screen reader asks in screen
// coordinates. False for a hidden window, which has no place there.
bool window_screen_origin(Window *w, int *x, int *y);
// Ends what the accessibility bridge keeps for the process (its connection, elsewhere than on
// macOS). Called by platform_shutdown.
void platform_a11y_shutdown(void);
// The system's window: an NSWindow on macOS. NULL for a hidden window, and elsewhere.
void *window_native(Window *w);

#ifdef __APPLE__
// nswindow is the application's NSWindow.
void cocoa_set_menus(void *nswindow, const MenuItem *items, u32 count, MenuEnabled enabled,
                     void *user);
// 0: no such item, 1: chosen, 2: it is disabled.
int cocoa_menu_click(const char *path);
// The Dock icon: its menu has New Window, and a click on it with no window open opens one.
// Once, after the application object exists.
void cocoa_install_dock(void);
// The icon in the menu bar, as platform_tray_show, platform_tray_hide and
// platform_tray_set_count say.
void cocoa_tray_show(const u8 *rgba, int size, TrayMenu menu, void *user);
void cocoa_tray_hide(void);
void cocoa_tray_set_count(u32 count);
u8 *cocoa_tray_picture(int *width, int *height);
bool cocoa_trash(const char *path);
u8 *cocoa_decode_image(const void *data, usize len, int *width, int *height);
// PDF documents through Core Graphics, as platform_pdf_pages and platform_pdf_render say.
f32 *cocoa_pdf_pages(const void *data, usize len, u32 *count);
u8 *cocoa_pdf_render(const void *data, usize len, u32 page, int width, int height);
void cocoa_reveal(const char *path);
// Whether the event being handled is a scroll with exact distances: a
// trackpad or a Magic Mouse, as opposed to a wheel that turns in notches.
bool cocoa_scroll_is_precise(void);
// layer is the window's CAMetalLayer. With vsync a frame is shown at the next
// refresh of the display; without, as soon as it is presented.
void cocoa_layer_set_vsync(void *layer, bool vsync);
// A notification of the system; nothing when Wye is not an application bundle,
// or when the person has not allowed them.
void cocoa_notify(const char *title, const char *body);
void cocoa_beep(void);
// The picture on the clipboard as PNG bytes (malloc'd, *len filled), as clipboard_get_image
// describes; NULL when there is none.
u8 *cocoa_clipboard_image(usize *len);
// The title bar made transparent, with the content view reaching the top of the window.
void cocoa_unify_titlebar(void *nswindow);
// The height of the title bar over the content, in points, and where its buttons end; 0 in
// full screen or before cocoa_unify_titlebar.
float cocoa_titlebar_height(void *nswindow, float *buttons_end);
// The Dock icon's badge: a number, or none for 0.
void cocoa_set_badge(u32 count);
// Puts the pointer's shape on screen now. SDL shows its cursor through a cursor rectangle
// over the whole view, which AppKit applies only when the pointer enters it: a shape asked
// for while the pointer is already in the window does not show until it leaves and comes
// back. The images are those SDL loads, so the two never disagree on what is drawn.
void cocoa_set_cursor(MouseCursor cursor);
#endif

#endif
