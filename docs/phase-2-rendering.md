# Phase 2: rendering

A GPU renderer, fonts and a read-only view: a file opens and scrolls. Code lives in `src/gfx`
(renderer, fonts) and `src/app` (view, frame meter, main loop).

**Exit criterion** (from [PROMPT.md](PROMPT.md)): a file opens read-only and scrolls without
dropping frames, with frame time under 8 ms.

Measured with `build/release/wye --bench`, which sweeps through the file at 4,000 points per
second: a 200,000-line, 20 MB file, 2200x1520 framebuffer, 120 Hz display, Apple silicon.

| | mean | p50 | p99 | max |
| --- | --- | --- | --- | --- |
| Frame time over four runs | 1.1-1.2 ms | 0.8-0.9 ms | 3.1-3.7 ms | 4.2-5.9 ms |

- No frame exceeded the 8 ms budget in those runs. The time includes the GPU (`glFinish`;
  these runs were with OpenGL, before the Metal backend below).
- Frames presented: 95% to 99% of display refreshes in those runs, with the machine heavily
  loaded (load average above 35 on 10 cores); one run at a worse moment reached only 61%.
- Repeated later with the editable view of phase 3 and a lighter load (load average about 8,
  a virtual machine using more than two cores): three 10-second runs presented 99.3%, 98.8%
  and 99.2% of refreshes (1186 to 1192 frames of 1201), frame time mean 1.5-1.8 ms, max 7.2 ms.
- So frame time is comfortably inside the budget, but a few refreshes per thousand are still
  missed. With frame time this low the likely cause is scheduling on a busy machine, which
  could not be ruled out: the machine was never idle. "Without dropping frames" stays
  **unproven** until the benchmark is run with nothing else going on.
- Interactive scrolling (trackpad, wheel, keys) was not exercised by an automated test.

## Renderer

`gfx.h` is the whole interface: begin a frame, queue rectangles and glyphs, end the frame,
present it. Coordinates are framebuffer pixels, origin top left.

There are two backends, one built into a given `wye`, and nothing outside `src/gfx` knows
which:

| Backend | File | Built |
| --- | --- | --- |
| Metal | `renderer_metal.m` | On macOS, unless `-DWYE_RENDERER=OPENGL` |
| OpenGL 3.3 core | `renderer.c` | Elsewhere, and on macOS with `-DWYE_RENDERER=OPENGL` |

`batch.c` is shared: it turns the drawing calls into instances and batches, and a backend
only uploads them and draws. The window makes what the backend draws to (`window_surface`: a
`CAMetalLayer` from SDL, or a current OpenGL context).

There are two shaders, written once in each backend's language, each drawing instanced quads
(one 64-byte instance per primitive, four vertices generated from the vertex number):

| Shader | Draws | How |
| --- | --- | --- |
| Rectangle | filled, rounded, bordered | Signed distance to a rounded box, evaluated per pixel: one formula gives the fill, the border and antialiased edges |
| Glyph | text and emoji | Samples the glyph atlas. Mask glyphs are tinted with the text color; color glyphs keep their own |

Primitives are batched in submission order, so painter's order is preserved and a new draw
call starts only when the primitive type or the clip rectangle changes. A full screen of text
(about 3,200 glyphs and 120 rectangles) is 6 draw calls. Blending uses premultiplied alpha.

**Metal.** A frame is drawn into a texture of the renderer's own (`gfx_end`) and copied to
the window's layer in `gfx_present`. Asking the layer for a drawable is where a frame waits
for the display, so that wait stays out of the measured frame time, as the buffer swap does
with OpenGL, and a screenshot reads back exactly the frame that was drawn. Each of up to
three frames in flight has its own buffer of instances. The layer is given the sRGB color
space, and colors are blended as plain numbers, as with OpenGL.

Checked on one machine (Apple silicon, 120 Hz, 2400x1600 framebuffer, release builds of the
same sources, hidden windows):

- Screenshots of four files (C source, Markdown, a PNG shown reduced, text with emoji and
  CJK) are the same in every pixel with Metal and with OpenGL, leaving out the frame meter
  and the blinking cursor, which differ from run to run with one backend too.
- Every run under Metal's validation layer (`MTL_DEBUG_LAYER=1`) reported nothing.
- `--bench 3` on a 400-line file: mean frame time 1.5 ms with Metal and 1.9 ms with OpenGL,
  both presenting every refresh. One run each, so the difference is an indication only.
- The `make smoke-*` targets pass with Metal.

Not checked: a visible window (resizing, moving between displays of different density, the
colors on a wide-gamut display next to the OpenGL build), an Intel Mac, and the OpenGL
backend on Linux after `batch.c` was split out of it (it was built and run on macOS only).

## Fonts

`font.h` knows nothing about OpenGL: it produces positioned glyphs and an RGBA atlas image.
A `FontSet` is a primary font plus fallbacks at one pixel size.

**Shaping.** `fontset_shape(line)` splits the line into grapheme clusters, picks a font for
each, and shapes each run of same-font clusters with HarfBuzz.

- Fallback: the first font in the list that has every code point of the cluster. A cluster
  that asks for emoji presentation (U+FE0F) tries color fonts first.
- Cache: results are kept per line of text, keyed by its hash and verified against the text.
  A line that is not drawn for 240 frames is dropped. While scrolling, the hit rate is about
  96%: only lines entering the screen are shaped.

**Rasterisation.** `fontset_glyph` renders a glyph with FreeType the first time it is needed
and packs it into a 2048x2048 atlas in shelves. Only the rows that changed are uploaded.

- Subpixel positioning: glyphs are unhinted and positioned at fractional pixels. Each glyph
  is rasterised at up to four horizontal offsets (quarter pixels), the outline shifted before
  rendering, and the cache key includes the offset. Text keeps its natural spacing and stays
  sharp.
- Emoji: bitmap strikes are chosen at or above the needed size and scaled down. When a
  strike lacks a glyph's image (Apple Color Emoji references another glyph, which FreeType
  does not follow), the image is borrowed from the nearest strike that has it.
- A full atlas is reset and the frame redrawn.

**HiDPI.** The window reports framebuffer pixels and a pixels-per-point scale. Fonts are
rasterised at `points x scale`, so text is native resolution on Retina displays, and every
measurement in the view is multiplied by the scale. Moving the window to a display with
another density re-rasterises.

Default fonts on macOS: Menlo, then Apple Color Emoji, Hiragino Sans GB, Apple Symbols and
Arial Unicode as fallbacks. `--font PATH` puts another font first.

## View

This section describes the read-only view this phase ended with. Phase 3 replaced it with the
editable view in `src/app/editor_view.c`, which keeps the same approach.

- **Visible lines only.** The first row is `scroll / line height`; rows are fetched from the
  rope, shaped and drawn until the bottom of the window. Cost does not depend on file size.
- **Smooth scrolling.** Keys and wheel notches set a target and the view eases towards it
  with an exponential curve that does not depend on the frame rate. Trackpad motion is applied
  as is, since the system already smooths it, and the glide after the fingers leave is the
  system's too: on macOS SDL is asked for it (`SDL_HINT_MAC_SCROLL_MOMENTUM`), since it is off
  by default. A gesture keeps to one axis, chosen from its first 8 points of travel, until it
  clearly turns.
- Line numbers, a scrollbar thumb, tabs to the next multiple of four spaces.
- The event loop redraws only while something moves, then sleeps.

## Frame-time meter

Always on (since phase 3 it sits in the status bar). The number is the average time spent producing a frame over the last
120 frames, next to the presented frames per second. Below it, one bar per frame: green under
half the 8 ms budget, yellow under the budget, red above. The line marks the budget.

`--bench SECONDS` prints the same data as statistics, together with draw calls and cache
figures, and is the way to check the exit criterion after a change.

## Limits

- Lines longer than 4,096 bytes are cut when drawn. Soft wrap is phase 3.
- No bidirectional text: right-to-left runs are shaped, but not reordered within a line.
- Grayscale antialiasing only, blended in gamma space.
- Ligatures are whatever the font enables by default; there is no setting yet.
- With Metal, a hidden window is held to the display's rate even with `--no-vsync`, so that
  flag does not show how many frames per second are possible there. Frame times are right.
- The Metal backend copies each frame once more than it would drawing straight to the layer.
- A change to the shaders has to be made twice, in GLSL and in Metal's language.
