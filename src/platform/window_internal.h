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
#endif

#endif
