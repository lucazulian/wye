# 3D models

Wye draws the model an STL file describes: the triangles of a part exported for printing or
from a CAD program, seen in three dimensions, turned with the pointer. It is a viewer, to look
at a part next to the code that makes it. It does not edit models, and it reads STL only: a
STEP file is text here (see [Languages](languages.md)).

![A gear drawn from a binary STL file](screenshots/3d-model.png)

In the tables, "Cmd" is Command on macOS and Control on Linux. "Alt" is the Option key on a Mac.

## Using it

An STL file has two forms, with the same name. Wye tells them apart by the file's bytes.

- **The binary form**, which most programs write, has no text. It opens as the model.
- **The text form** (`solid`, `facet`, `vertex`...) opens as text, colored. The model is its
  preview:

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `markdown-preview` | Cmd+Shift+V | View > Preview; the eye button of the tab bar | Switch the tab between the text and the model |
| `markdown-preview-to-the-side` | Alt+Cmd+V | View > Preview to the Side | Show the model in the pane to the right, keeping the text |

![An STL file in its text form, colored, and its model in the pane to the right](screenshots/3d-model-text.png)

The model of a text file is drawn from the text as it is in the editor, saved or not. While
the text is not a model, the last picture stays and the status bar says so. A file that cannot
be read says what stopped it and at which line, in the tab and in the status bar. A binary
file is read again when it changes on disk, within a second.

A file is binary when it is as long as the number of triangles written after its first 80
bytes says, or when those first bytes hold a zero byte, which text never does. Starting with
`solid` proves nothing: programs write it at the start of binary files too.

### Looking at the model

The model opens seen from its front right, a little above, and fitted to the pane. It is drawn
without perspective: lines that are parallel in the model are parallel on the screen.

| Gesture | What it does |
| --- | --- |
| Drag | Turns the model with the pointer: half a degree for each point, around its vertical axis and up to seeing it from the top or from the bottom |
| Shift+drag, or a scroll | Moves the model |
| Cmd+scroll | Zooms on what is under the pointer |

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `image-zoom-in`, `image-zoom-out` | Cmd+=, Cmd+- | the model's context menu | Zoom in or out by a tenth, from 5% to 20000% |
| `image-fit`, `image-actual-size` | Cmd+Shift+0, Cmd+0 | the model's context menu (Fit to View) | Fit the model to the pane again: that is its 100% |
| `mesh-reset-view` | | View > 3D Model > Reset View | The view the model opened with, fitted to the pane |
| `mesh-view-front`, `mesh-view-back` | | View > 3D Model > Front, Back | Look at the model from the side of -y, or of +y |
| `mesh-view-left`, `mesh-view-right` | | View > 3D Model > Left, Right | From the side of -x, or of +x |
| `mesh-view-top`, `mesh-view-bottom` | | View > 3D Model > Top, Bottom | From above (+z), or from below |

The same items are in the context menu of the model, with Edit Text for a file in the text
form, which goes back to the text. They act on the tab that shows a model, and say "no 3D
model is shown" elsewhere. Each tab has its own view; it is not kept across restarts, which
bring the model back as it opens.

The model's z axis is up, as slicers and most CAD programs export it. A face is lit by a lamp
to the upper left of the viewer, whichever way its corners turn, so a file with faces turned
inside out looks the same as a correct one.

The status bar shows the number of triangles, the size of the box around the model in the
file's own unit (millimetres, most often: an STL file does not say), where the viewer stands
(degrees around the model, counter-clockwise seen from above, 0 being in front; and degrees
above it) and the zoom: `12 triangles   20 x 10 x 5   around 45, above 30   100%`.

## Settings

None.

## Limits

- STL only. STEP, IGES, OBJ, 3MF, glTF and the others are not drawn. STEP in particular
  describes curved surfaces, not triangles, and drawing them needs a geometry kernel that Wye
  does not have.
- A viewer: nothing is measured, cut, selected or edited, and the model cannot be exported.
- No perspective, no wireframe, no edges drawn over the faces, no smooth shading: a curved
  surface shows its triangles. One colour for every model; the colours some programs write in
  the two spare bytes of a binary triangle are not read.
- The normals written in the file are not read: a face is lit from its corners.
- The model is drawn on the processor, not by the graphics card. A picture is the size of the
  pane, up to 12 million pixels; a picture of up to 3 million pixels has four samples a pixel,
  which smooths its edges, and a larger one has one. A larger pane is drawn coarser and
  stretched. While a model of millions of triangles is turned, the picture follows with a
  delay.
- A file over 256 MB is not read, nor one of more than 5 million triangles; the error says
  so. Coordinates further than a billion units from the origin are refused.
- A binary file whose length is not what its number of triangles says, and that has no zero
  byte in its first 84 bytes, is taken for text. A binary file cut short says so. In a text
  file, a facet of more than three corners is an error.
- A binary file cannot be saved or edited: Save says so. The hex editor opens it as any file.
- The view (the angles, the zoom) is not kept across restarts.
- A text file's model is read again, whole, at each change of the text.
- A file that changes from one form to the other on disk while it is open keeps the tab it
  had; close it and open it again.

How it is checked: the reader and the renderer are in `src/mesh`, without a window, with
example and property tests (`build/debug/wye_tests mesh_` and `stl_`) and the fuzz target
`fuzz_mesh`. What the tab shows is checked by the application tests in `tests/app/stl/` through
the status bar's text. The pixels on the screen were looked at on macOS with the Metal
renderer, on the two small models of `tests/app/fixtures/models`, not on models from real
projects. The view draws its picture as an image, with nothing of its own in either renderer.
