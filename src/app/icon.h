// app/icon: Wye's logo, drawn by code so there is no image asset to ship.
#ifndef WYE_ICON_H
#define WYE_ICON_H

#include "base/base.h"

// Renders the icon into size x size RGBA pixels (straight alpha, top row first).
void icon_render(u8 *rgba, int size);
// Writes RGBA pixels as a PNG file (uncompressed). Returns false on I/O error.
bool icon_write_png(const char *path, const u8 *rgba, int width, int height);

#endif
