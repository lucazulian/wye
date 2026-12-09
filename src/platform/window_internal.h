// Shared between window_sdl.c and cocoa.m.
#ifndef WYE_WINDOW_INTERNAL_H
#define WYE_WINDOW_INTERNAL_H

#include "platform/window.h"

// Queues an EV_ACTION for the application. Safe from inside the event pump.
void window_post_action(const char *action);

#ifdef __APPLE__
// nswindow is the application's NSWindow.
void cocoa_set_menus(void *nswindow, const MenuItem *items, u32 count, MenuEnabled enabled,
                     void *user);
// 0: no such item, 1: chosen, 2: it is disabled.
int cocoa_menu_click(const char *path);
bool cocoa_trash(const char *path);
u8 *cocoa_decode_image(const void *data, usize len, int *width, int *height);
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
#endif

#endif
