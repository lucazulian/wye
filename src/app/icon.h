// app/icon: Wye's logo, drawn by code so there is no image asset to ship.
#ifndef WYE_ICON_H
#define WYE_ICON_H

#include "base/base.h"

// Renders the icon into size x size RGBA pixels (straight alpha, top row first).
void icon_render(u8 *rgba, int size);
// The logo's two currents alone, black on nothing, filling the picture: what the system's
// menu bar colors by itself (a template image). Same layout of pixels.
void icon_render_template(u8 *rgba, int size);
// Writes RGBA pixels as a PNG file (uncompressed). Returns false on I/O error.
bool icon_write_png(const char *path, const u8 *rgba, int width, int height);

#endif
