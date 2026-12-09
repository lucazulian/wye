# Previews

Some files are better seen than read as text. Wye shows Markdown as it reads, image files in a
viewer, and SVG files as the picture their text draws.

In the tables, "Cmd" is Command on macOS and Control on Linux. "Alt" is the Option key on a Mac.

## Using it

### Markdown preview

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `markdown-preview` | Cmd+Shift+V | View > Preview; editor context menu > Preview | Switch the tab between the Markdown text and the preview, at the same place |
| `markdown-preview-to-the-side` | Alt+Cmd+V | View > Preview to the Side | Open the preview in the pane to the right, keeping the text where you type |

The eye button at the right end of the tab bar does the same as Cmd+Shift+V; with Alt held it
opens the preview to the side. In the preview, the button is a pencil that goes back to the
text, and the context menu has Edit Markdown.

The preview follows the text as you type, including unsaved changes. Opened to the side, it
also keeps the block the editor's cursor is in on screen.

Keys while the preview has the keyboard:

| Action | Key | What it does |
| --- | --- | --- |
| `preview-up`, `preview-down` | Up, Down | Scroll a little |
| `preview-page-up`, `preview-page-down` | Page Up, Page Down, Shift+Space, Space | Scroll a page |
| `preview-top`, `preview-bottom` | Cmd+Up, Cmd+Down, Home, End | Go to the top or the bottom |
| `select-all` | Cmd+A | Select all the text of the page |
| `copy` | Cmd+C | Copy the selected text |

With the mouse:

- Drag to select text; a double click selects a word, a triple click a line, Shift+click
  extends.
- A click on a link follows it: `#heading` scrolls to that heading, a web or `mailto:` address
  opens in the browser, a path opens that file (a Markdown file opens in its preview). Paths
  starting with `/` are taken from the project folder, others from the document's folder.
- A click on a task list checkbox ticks or unticks it in the text.

A copy is plain text: a paragraph on one line, a line for each list item and each line of code,
an empty line between blocks, tabs between the cells of a table.

**What is shown.** The parser follows CommonMark and GitHub's extensions in the parts people
use:

| Element | Supported |
| --- | --- |
| Headings | `#` to `######`, and text underlined with `===` or `---` |
| Paragraphs and line breaks | Two spaces or a backslash at the end of a line, or `<br>`, break the line |
| Emphasis | `*italic*`, `**bold**`, `~~strikethrough~~`, `` `code` `` |
| Lists | Bullets, numbered lists, task lists (`- [ ]`, `- [x]`), nested |
| Block quotes | `>`, nested |
| Code | Fenced (```` ``` ```` or `~~~`) and indented blocks; fenced blocks are colored by their language |
| Tables | GitHub tables, with left, center and right alignment |
| Horizontal rules | `---`, `***`, `___` |
| Links | `[text](url)`, reference links `[text][id]`, `<https://...>`, and bare `http://` and `https://` addresses |
| Images | `![alt](path)` and `<img src=... width=... alt=...>` |
| HTML | Comments and other tags are dropped; `<img>` and `<br>` are kept |
| Entities | `&amp;`, `&lt;`, `&gt;`, `&quot;`, `&nbsp;`, `&copy;`, `&mdash;`, `&ndash;`, `&hellip;`, `&rarr;` and a few more |
| Front matter | A block between `---` lines at the top, whose first line has a `:`, is not shown |

A code block is colored when its language is one Wye knows, by name or by a common short name
(`sh`, `js`, `ts`, `py`, `rs`, `yml`, `c++`, `ex`, `erl`...). Blocks over 200 KB stay plain.

**Images in Markdown** are loaded only from files: below the project folder (a path starting
with `/`) or relative to the document. Images on the network are never fetched, since that
would tell others what you are reading. An image that cannot be shown appears as its
description in brackets.

### Image viewer

Opening an image file shows it in a viewer instead of as text. These files are images:
`.png`, `.jpg`, `.jpeg`, `.gif`, `.webp`, `.bmp`, `.tif`, `.tiff`, `.ico`, `.heic`, `.icns` and
`.avif`.

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `image-zoom-in` | Cmd+=, Cmd+Shift+= | Image context menu > Zoom In | Zoom in, by a tenth each time |
| `image-zoom-out` | Cmd+- | Image context menu > Zoom Out | Zoom out |
| `image-actual-size` | Cmd+0, Cmd+1 | Image context menu > Actual Size | Show at 100%, centered |
| `image-fit` | Cmd+Shift+0 | Image context menu > Fit to View | Fit the window, centered |

- An image opens at its real size, or reduced to fit when it is larger than the view. At 100%,
  one pixel of the image is one point on screen, as in a browser.
- Cmd with the wheel zooms around the pointer, from 10% to 2000%. Dragging or scrolling moves
  the picture.
- A checkered background shows what is transparent.
- The status bar shows the size in points, the size of the file and the zoom.
- When the file changes on disk, the new picture replaces the old one.
- An image cannot be edited or saved from Wye.

**Formats.** PNG is decoded by Wye itself, on every system. On macOS the system decodes every
other format in the list (GIF shows its first frame). On Linux only PNG can be shown; other
images say "this image cannot be shown". Files over 256 MB are not opened as pictures.

### SVG files

An `.svg` file opens as text, to edit. Cmd+Shift+V (or the eye button) switches the same tab to
the picture its text draws, and back; Alt+Cmd+V shows the picture in the pane to the right. The
picture is drawn from the text as it is in the editor, saved or not, so it follows your typing.
While the text is not a valid SVG, the last good picture stays and the status bar says so.

The picture uses the image viewer and its zoom keys; 100% is the size the file states. Its
context menu has Edit SVG, which goes back to the text.

SVG pictures are drawn by the system, on macOS only. Elsewhere the preview says that the SVG
cannot be drawn, and SVG images inside Markdown are shown as their description.

### Context menus

| Where | Items |
| --- | --- |
| Markdown preview | Edit Markdown, Copy, Select All, Copy Path, Reveal in Finder or File Manager, Open in Terminal, Reveal in File Tree |
| Image | Zoom In, Zoom Out, Actual Size, Fit to View, Copy Path, Reveal in Finder or File Manager, Open in Terminal, Reveal in File Tree |
| SVG picture | Edit SVG, then the same as an image |

A tab showing a preview is restored as a preview with the session.

## Limits

- Not supported in Markdown: footnotes, math, Mermaid diagrams, most HTML. Documents over 4 MB
  are not laid out.
- Text in a Markdown preview cannot be searched. Its selection has no keyboard movement and is
  dropped when the page is laid out again (the text changed, the pane was resized, an image
  arrived). Checkboxes and images are left out of a copy.
- On Linux only PNG images can be shown, and SVG cannot be drawn.
- An SVG is drawn again in full after each change, one drawing at a time.
- The preview's fonts are the system's proportional fonts (Helvetica on macOS, DejaVu Sans or
  Liberation Sans on Linux), sized from the editor's font.
