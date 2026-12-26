# Circuit boards

Wye draws a printed circuit board from the files that describe it: the Gerber files and the
drill file a fabricator receives, or a KiCad board. It is a viewer, to look at a board next to
the code that runs on it and to check what will be sent to fabrication. It does not edit boards.

![A KiCad board with a microcontroller, three pin headers and their tracks](screenshots/circuit-board.png)

In the tables, "Cmd" is Command on macOS and Control on Linux. "Alt" is the Option key on a Mac.

## Using it

A board's file is text, and opens as text. Its preview is the board:

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `markdown-preview` | Cmd+Shift+V | View > Preview; the eye button of the tab bar | Switch the tab between the text and the board |
| `markdown-preview-to-the-side` | Alt+Cmd+V | View > Preview to the Side | Show the board in the pane to the right, keeping the text |

![The text of a KiCad board, and the board in the pane to the right](screenshots/circuit-board-text.png)

The files that have this preview, by their extension:

| Kind | Extensions |
| --- | --- |
| Gerber | `.gbr`, `.ger`, `.pho`, and Protel's `.gtl`, `.gbl`, `.gts`, `.gbs`, `.gto`, `.gbo`, `.gtp`, `.gbp`, `.gko`, `.gm1`, `.gml`, `.g1` to `.g4` |
| Drill (Excellon) | `.drl`, `.xln`, `.drd` |
| KiCad board | `.kicad_pcb` |

What a file is comes from its text first (`%FS` in a Gerber file, `M48` in a drill file,
`(kicad_pcb` in a KiCad board), and from its extension when the text does not say.

The board is drawn from the text as it is in the editor, saved or not. While the text is not a
board, the last picture stays and the status bar says so. A file that cannot be read says what
stopped it, in the tab and in the status bar.

### One file, or the whole board

A Gerber or drill file is one layer of a board. Its preview shows that layer alone, in the
colour of what it is: copper, the openings of the solder mask, silkscreen, paste, the outline,
holes.

| Action | Menu | What it does |
| --- | --- | --- |
| `pcb-whole-board` | View > Circuit Board > Whole Board; the board's context menu | Add the other Gerber and drill files of the same board, from the same folder, or go back to this file alone |

The files of one board are those whose names start alike: `amp-F_Cu.gbr`, `amp-B_Cu.gbr`,
`amp.drl` and `amp.GTL` belong together, `other-F_Cu.gbr` does not. The part they share is the
name cut at its last `-`, or at its first `.` when it has none. Files of the folder that cannot
be read are left out, and the status bar says how many.

What each file is comes from its `TF.FileFunction` attribute when it has one (Gerber X2, which
KiCad writes), and otherwise from its name: KiCad's (`F_Cu`, `B_Cu`, `In1_Cu`, `F_Mask`,
`F_SilkS` or `F_Silkscreen`, `F_Paste`, `Edge_Cuts`) and Protel's extensions (`.gtl` top
copper, `.gbl` bottom copper, `.gts` and `.gbs` masks, `.gto` and `.gbo` silkscreen, `.gtp` and
`.gbp` paste, `.gko`, `.gm1` and `.gml` the outline, `.g1` to `.g4` inner copper).

A KiCad file holds every layer, so it is always the whole board.

### How a whole board is drawn

As the board looks from one side: the substrate in the shape of its outline, the copper of the
side seen, the solder mask over everything except where its layer opens it, the silkscreen on
top, and holes that go through to the background. Copper under the mask is seen through it;
pads, where the mask opens, are bare.

The shape of the board comes from its outline layer (`Edge.Cuts`, or the Gerber file whose
function is `Profile`): its lines and arcs are joined end to end into closed loops, and what is
inside a loop inside another is a cutout. Ends closer than 0.02 mm are one corner. When the
outline does not close, or there is none, the board is the rectangle around everything drawn.

| Action | Menu | What it does |
| --- | --- | --- |
| `pcb-flip` | View > Circuit Board > Other Side | Look at the board from below, left and right exchanged, and back |
| `pcb-toggle-copper` | View > Circuit Board > Copper | Show or hide the copper of the side seen |
| `pcb-toggle-inner-layers` | View > Circuit Board > Inner Layers | Show or hide the copper layers inside the board, in a darker colour; hidden at first |
| `pcb-toggle-mask` | View > Circuit Board > Solder Mask | Show or hide the solder mask |
| `pcb-toggle-silkscreen` | View > Circuit Board > Silkscreen | Show or hide the silkscreen |
| `pcb-toggle-paste` | View > Circuit Board > Paste | Show or hide the solder paste; hidden at first |
| `pcb-toggle-outline` | View > Circuit Board > Outline | Show or hide the line of the outline |
| `pcb-toggle-holes` | View > Circuit Board > Holes | Show or hide the holes |
| `pcb-toggle-drawings` | View > Circuit Board > Drawings | Show or hide the other layers (fabrication notes, courtyards, drawings), each in a colour of its own; hidden at first |

None has a default key. The same items are in the context menu of the board, with Edit Text,
which goes back to the text, and the zoom commands. They act on the tab that shows a board, and
say "no circuit board is shown" elsewhere. Each tab has its own side and its own layers; they
are not kept across restarts, while the tab itself is restored as a preview.

### Zooming and moving

| Action | Default key | What it does |
| --- | --- | --- |
| `image-zoom-in` | Cmd+=, Cmd+Shift+= | Zoom in, by a tenth each time |
| `image-zoom-out` | Cmd+- | Zoom out |
| `image-actual-size` | Cmd+0, Cmd+1 | Show at 100%: the board at its real size, 96 points to the inch |
| `image-fit` | Cmd+Shift+0 | Fit the board to the pane, which is how it opens |

Cmd with the wheel zooms around the pointer, from 5% to 40000%. The wheel, the trackpad and a
drag move the board. The board is drawn again for the part of it in the pane, at the pane's own
resolution, so that a track stays sharp at any zoom; while it is drawn, the earlier picture is
shown stretched. A line thinner than a pixel is drawn about a pixel wide, so that tracks stay
visible when the whole board is on the screen.

The status bar shows the size of the board in millimetres, its layers, the side seen, the zoom,
the number of files of a whole board, and the kinds of layer that are not as they are at first
("no mask", "with paste").

## What is read

**Gerber** (RS-274X and X2). The coordinate format (`FS`, with leading or trailing zeros left
out, absolute or incremental), millimetres and inches (`MO`), the standard apertures (circle,
rectangle, obround, polygon, each with its hole), aperture macros (circle, vector line, center
line, outline, polygon, thermal, moiré, with variables and arithmetic), draws, arcs in single
and multi quadrant mode (`G74`, `G75`), flashes, regions (`G36`, `G37`), dark and clear polarity
(`LP`), mirroring, rotation and scaling (`LM`, `LR`, `LS`), step and repeat (`SR`), block
apertures (`AB`), and the `TF.FileFunction` attribute. Of the deprecated commands: `G54`,
`G70`, `G71`, `G90`, `G91`, sequence numbers, a coordinate without its operation, and several
commands between one pair of `%`.

**Excellon.** The header (`M48` to `%`), `METRIC` and `INCH` with `LZ`, `TZ` and a digit
pattern (`000.000`), `;FILE_FORMAT=4:4`, tools (`T01C0.8`, with feeds and speeds between),
holes, slots (`G85`), routed slots (`G00`, `M15`, `G01`, `M16`), repeats (`R3X1.0`), absolute
and incremental coordinates (`G90`, `G91`). Numbers with a decimal point are read as written;
without one they are placed by the header, or as 2.4 digits in inches and 3.3 in millimetres.

**KiCad** (`.kicad_pcb`, as KiCad 5 to 9 write it). Tracks and their arcs, vias (a through via
on every copper layer), the filled areas of zones, graphics on any layer (lines, rectangles,
circles, arcs, polygons, curves), and footprints with their graphics and pads: circle, rectangle,
rounded rectangle, oval and custom pads, round and oval holes, `*.Cu`, `*.Mask` and `F&B.Cu`.

## Settings

None.

## Limits

- A viewer only: nothing of a board can be selected, measured or edited, and there is no list of
  layers to click. Nets, components and design rules are not read.
- Two dimensions only. There is no 3D view of a board, and component models are not read.
- Text is not drawn: a KiCad board's references, values and other texts are missing from its
  silkscreen. Gerber files have them, since there text is already lines.
- The colours are fixed (green mask, white silkscreen) and do not follow the theme.
- KiCad: a zone must have been filled when the file was saved (its outline alone draws
  nothing). Trapezoid pads are drawn as rectangles, and chamfered pads without their
  chamfers; a pad's own mask and paste margins are not applied, so an opening is the size of
  its pad. Vias are drawn covered by the mask. Dimensions, images and tables are skipped.
  Buried and micro vias are drawn on the two layers they name, not on those between.
- Gerber: an arc drawn with a rectangular aperture is drawn with a round one. A moiré is drawn
  as its outer ring and its cross, without the rings inside. The commands that
  change the whole image (`IP`, `MI`, `SF`, `OF`, `IR`, `AS`) are ignored, as are attributes
  other than the file function. A clear shape inside a block aperture removes from the layer
  under it, not from the block alone.
- Excellon: routed arcs (`G02`, `G03`) are cut as straight lines. Plated and unplated holes
  look the same.
- A board file over 128 MB is not read, nor one that would hold more than four million shapes
  and points; the error says so. Coordinates further than 100 m from the origin are refused.
- A picture is at most 8192 pixels on a side and 12 million pixels.
- `.drl` is also the extension of other kinds of file, and some programs write Gerber files as
  `.txt`: the first open as text with a preview that says they cannot be drawn, the second have
  no preview.
- The files of a whole board are found by the start of their names, which can also match the
  files of another board in the same folder when one name starts with the other.
- The text of these files is not colored: there is no grammar for them.

How it is checked: the readers and the renderer are in `src/pcb`, without a window, with
example and property tests (`build/debug/wye_tests pcb_`) and the fuzz target `fuzz_pcb`.
Mutation testing was run on samples, not on every mutant: of 298 mutants taken across the five
files, 83% were killed (the renderer 92%, the KiCad reader 86%, the board model 85%, the drill
reader 80%, the Gerber reader 70%); tests were added for the survivors that showed a behaviour
nobody checked, and the others are left, most of them in the Gerber reader's less common
commands. What the tab shows is checked by the application tests in `tests/app/pcb/` through
the status bar's text. The pixels on the screen were looked at by a person on macOS with the
Metal renderer, on the small boards of `tests/data/pcb`, not on boards from real projects, and
not with the OpenGL renderer.
