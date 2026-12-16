# Previews

Some files are better seen than read as text. Wye shows Markdown as it reads, image files in a
viewer, SVG files as the picture their text draws, and PDF files as their pages. The files of
a printed circuit board are drawn as the board: see [Circuit boards](circuit-boards.md).

In the tables, "Cmd" is Command on macOS and Control on Linux. "Alt" is the Option key on a Mac.

## Using it

### Markdown preview

![A Markdown file and its preview to the side: a footnote, formulas and a flowchart](screenshots/markdown-preview.png)

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `markdown-preview` | Cmd+Shift+V | View > Preview; editor context menu > Preview | Switch the tab between the Markdown text and the preview, at the same place |
| `markdown-preview-to-the-side` | Alt+Cmd+V | View > Preview to the Side | Open the preview in the pane to the right, keeping the text where you type |

The eye button at the right end of the tab bar does the same as Cmd+Shift+V; with Alt held it
opens the preview to the side. In the preview, the button is a pencil that goes back to the
text, and the context menu has Edit Markdown.

**Footnotes.** `[^id]` in the text is the mark of a footnote and `[^id]: text` is the note.
The marks are numbered in the order they appear and shown as `[1]`, a link to the note; the
notes are shown at the end of the page, after a rule, each under its number. Lines indented
under a note are more of its text. A mark whose note does not exist stays as written, and a
note that nothing marks is not shown.

**Formulas.** `$...$` in a line and `$$...$$` or a fenced block of `math` on lines of their
own are formulas written in LaTeX. The preview writes them with the characters Unicode has:
Greek letters and the common symbols (`\alpha` α, `\leq` ≤, `\sum` ∑, `\to` →, `\mathbb{R}`
ℝ...), `\frac{a}{b}` as `a/b`, `\sqrt{x}` as `√x`, powers and indices as superscripts and
subscripts where those characters exist (`x^2` x², `a_{n}` aₙ) and as `^(...)` or `_(...)`
where they do not. A formula is set in italics, and one on lines of its own is centred; a
line that starts with `$$` ends the paragraph before it, as a fence does. A
dollar is the start of a formula only when what follows it is not a blank, the closing
dollar is not preceded by one, and no digit follows it: `$5 and $10` stays text.

**Flowcharts.** A fenced block of `mermaid` that holds a flowchart (`graph TD`,
`flowchart LR`) is drawn: boxes `A[text]`, rounded `A(text)`, diamonds `A{text}` and circles
`A((text))`, joined by links `-->`, `---`, `-.->` (dotted) and `==>` (thick), with a label as
`-->|text|` or `-- text -->`, in chains (`A --> B --> C`). Nodes are placed in layers, each
one layer after the nodes that lead to it, down the page for `TD` and `TB` and across it for
`LR`. A link to the very next layer is three straight pieces; one that goes back, stays in
its layer or skips a layer leaves its node into the room between two layers, goes round
beyond the nodes of the layers it passes and comes into the other node from the room between
two layers, so that no line goes through a node. The labels can be selected and copied like
the rest of the page.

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

### PDF files

Opening a `.pdf` file shows its pages one under the other, the first at the top, fitted to the
width of the pane. Pages are shown as the file turns them (`/Rotate`), cropped to their crop box.

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `preview-up`, `preview-down` | Up, Down | | Scroll a little |
| `preview-page-up`, `preview-page-down` | Page Up, Page Down, Shift+Space, Space | | Scroll most of the pane's height |
| `preview-top`, `preview-bottom` | Cmd+Up, Cmd+Down, Home, End | | Go to the first page or the end of the last |
| `image-zoom-in` | Cmd+=, Cmd+Shift+= | PDF context menu > Zoom In | Zoom in, by a tenth each time |
| `image-zoom-out` | Cmd+- | PDF context menu > Zoom Out | Zoom out |
| `image-actual-size` | Cmd+0, Cmd+1 | PDF context menu > Actual Size | Show at 100%: a point of the page is a point on screen |
| `image-fit` | Cmd+Shift+0 | PDF context menu > Fit to View | Fit the widest page to the width of the pane |

- The wheel and the trackpad scroll the pages; Cmd with the wheel zooms around the pointer,
  from 10% to 800%. Dragging moves the pages. Zooming with the keys keeps the page being read
  in view.
- Pages are drawn at the size they are shown, in the background, a few at a time; a page not
  drawn yet is white. Only the pages near the view are kept drawn.
- The status bar shows the page being read (the one a third of the way down the pane), the
  number of pages, that page's size in points, the size of the file and the zoom.
- When the file changes on disk, for example after `latexmk -pdf`, the new pages replace the
  old ones; until each is drawn again the old picture stays. A change that leaves a file the
  system cannot read keeps the last pages shown.
- A PDF cannot be edited or saved from Wye.

**Who draws them.** On macOS, the system reads and draws the pages (Core Graphics). Elsewhere,
and for a file the system cannot read or that is locked by a password, the tab says "this PDF
cannot be shown". Files over 256 MB, or with more than 20000 pages, are not opened.

### Context menus

| Where | Items |
| --- | --- |
| Markdown preview | Edit Markdown, Copy, Select All, Copy Path, Reveal in Finder or File Manager, Open in Terminal, Reveal in File Tree |
| Image, PDF | Zoom In, Zoom Out, Actual Size, Fit to View, Copy Path, Reveal in Finder or File Manager, Open in Terminal, Reveal in File Tree |
| SVG picture | Edit SVG, then the same as an image |
| Circuit board | Edit Text, the zoom commands, then the board's own: see [Circuit boards](circuit-boards.md) |

A tab showing a preview is restored as a preview with the session.

## Limits

- Not supported in Markdown: most HTML. Documents over 4 MB are not laid out.
- Formulas are text, not typesetting: fractions are not stacked, roots have no bar, sums and
  integrals have their limits beside them, and there are no matrices, cases or aligned
  equations. A command that is not known shows as its name. A formula is read up to 8 KB,
  and braces nested deeper than 24 lose what is inside the deepest.
- Of Mermaid only flowcharts are drawn. Sequence, class, state and Gantt diagrams, pie
  charts and the rest show as the code they are, and so does a flowchart with something
  that is not understood: several nodes joined with `&`, a link that starts with an arrow
  (`<-->`), more than 128 nodes or 256 links, a source over 32 KB or one that is not
  valid UTF-8. Subgraphs are read as
  their nodes and links, without their frame or title; styles, classes and click actions
  are passed over; `BT` and `RL` are drawn as `TD` and `LR`. Labels are one line (`<br>` is
  a blank) of at most 120 bytes; a node with no shape shows its id, cut the same way. A diagram wider than the column is not scaled down: its
  right part is cut. Links may cross one another and share a stretch where several leave or
  reach one node, and a label may sit on another link's line; no link goes through a node.
  A dotted link is dashed in the picture.
- A footnote's text is one paragraph: it holds no lists or code blocks. The page does not
  link back from a note to its mark.
- The reading of footnotes, formulas and flowcharts and the layout of flowcharts
  (`src/text/markdown.c`, `md_math.c`, `mermaid.c`) have unit, property and fuzz tests and
  were mutation tested; the drawing of a flowchart in the preview is covered by an
  application test through the text of the page and was looked at in a screenshot with the
  Metal renderer.
- Text in a Markdown preview cannot be searched. Its selection has no keyboard movement and is
  dropped when the page is laid out again (the text changed, the pane was resized, an image
  arrived). Checkboxes and images are left out of a copy.
- On Linux only PNG images can be shown, and SVG and PDF files cannot be drawn.
- In a PDF, text cannot be selected, copied or searched; links, the outline, forms and
  annotations do nothing, and there is no way to go to a page by its number. A password is
  never asked for.
- A PDF page is never drawn with more than 8192 pixels on a side or 24 million pixels: beyond,
  zooming in stretches it.
- The PDF viewer is drawing code in `src/app` over the system's renderer: it is checked by
  application tests on macOS, not by property tests, mutation testing or a fuzz target (the
  file is parsed by the system, not by Wye).
- An SVG is drawn again in full after each change, one drawing at a time.
- The preview's fonts are the system's proportional fonts (Helvetica on macOS, DejaVu Sans or
  Liberation Sans on Linux), sized from the editor's font.
