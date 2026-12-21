# Color picker

Edit > Pick Color… (also in the editor's context menu) opens a popup under a color written in
the text, to change it with the mouse or by typing. Clicking the square of color that CSS, SCSS
and Less show before a color (see [Display](display.md)) opens it too.

## Using it

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `pick-color` | | Edit > Pick Color…, the editor's context menu | Opens the picker on the color at the cursor, or for a new color |

The color is the one under the cursor or just before it, on the cursor's line, in any file
(not only stylesheets): `#rgb`, `#rgba`, `#rrggbb`, `#rrggbbaa`, `rgb()`, `rgba()`, `hsl()`
and `hsla()`, with commas or blanks between their parts, percentages and an opacity, as the
squares of color read them. When there is none, the picker starts from `#3366cc` and its color
takes the place of the selection, or goes in at the cursor.

The popup has:

- a field with the color as text: typing a color there and pressing Enter writes it;
- a square of saturation (across) and value (down) for the hue chosen;
- a bar of hues;
- a bar of opacity, over a checkerboard;
- a strip with the color as it was at the left, and as it is now at the right.

Clicking or dragging in the square or the bars changes the color, and the field with it. Enter
writes the color in the text, in place of the one that was there, as one edit that Undo takes
back; Escape leaves the text as it was. A color is written back in its notation: hexadecimal
stays hexadecimal (`#rrggbb`, with `aa` when it is not opaque), `rgb()` and `hsl()` keep their
commas or blanks, and an opacity below 1 is written `rgba(r, g, b, 0.5)` or `rgb(r g b / 0.5)`
(`hsla`, `hsl` the same). Hue, saturation and lightness are written with one decimal at most.

Text typed in the field that is not a color is not written: the status bar says "not a color:
…".

## Settings

None of its own. `"color_swatches": false` takes away the squares of color, and with them the
click that opens the picker; Edit > Pick Color… still works.

## Limits

- Named colors (`red`, `transparent`), `hwb()`, `lab()`, `lch()`, `oklch()`, `color()` and
  colors made of variables are not read: the picker starts a new color instead.
- A color is looked for within 256 bytes of the cursor, on its line.
- The color picked is written as 8 bits a channel: a value with more precision is rounded.
- There is no eyedropper and no list of recent colors.
- The popup is checked in screenshots with the Metal renderer, not with OpenGL.
