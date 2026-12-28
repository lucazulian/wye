// platform/accessibility: the system's half of what a screen reader is told (a11y/a11y.h is
// the other half, without a window). A window publishes its tree after each frame it draws;
// the platform layer turns it into the system's accessibility elements (NSAccessibility on
// macOS, accessibility_cocoa.m) and the comparison's events into its notifications, and hands
// what the screen reader asks for back to the main loop as EV_A11Y events, to be carried out
// as a key or a click would.
//
// Elsewhere (accessibility_atspi.c) the trees go to AT-SPI over D-Bus, which is what Orca
// reads; the bridge is a11y/atspi_bridge.h. A hidden window publishes nothing, as it does not
// beep.
#ifndef WYE_ACCESSIBILITY_H
#define WYE_ACCESSIBILITY_H

#include "a11y/a11y.h"
#include "platform/window.h"

// Whether the system says a screen reader is on (VoiceOver, Orca). Cheap enough for every
// frame; where the answer takes a moment to come, false until it has, then EV_WAKE.
bool platform_screen_reader(void);
// The units the system counts text in.
A11yUnits platform_a11y_units(void);
// The window's tree as of the frame just drawn, and what changed since the last one. The
// platform layer reads the tree until the next call, from inside platform_poll and
// platform_wait: it must stay alive and unchanged until then. NULL withdraws it (the window
// closes, or the screen reader went away).
void window_a11y_publish(Window *w, const A11yTree *tree, const A11yEvent *events, u32 count);
// Something said without moving the focus: a file saved, a count of matches.
void window_a11y_announce(Window *w, Str text);

#endif
