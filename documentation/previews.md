# Previews

Some files are better seen than read as text. Wye shows Markdown as it reads, image files in a
viewer, SVG files as the picture their text draws, and PDF files as their pages. The files of
a printed circuit board are drawn as the board: see [Circuit boards](circuit-boards.md). STL
files are drawn as the model in three dimensions: see [3D models](3d-models.md).
Spreadsheets, and CSV files through Preview, are shown as tables: see
[Spreadsheets](spreadsheets.md). The receipts of the Agenzia delle Entrate (`.rel`) are shown as
the text they print.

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

**Diagrams.** A fenced block of `mermaid` is drawn as the diagram it describes, for every kind
of diagram Mermaid has but ZenUML (see [Mermaid diagrams](#mermaid-diagrams) below). Its texts
are in the font of code and can be selected and copied like the rest of the page; its colors
are the theme's, except those the diagram writes itself (`style`, `classDef`...). A block that
is not understood all the way shows as the code it is. The setting `markdown.mermaid` set to
`false` shows every block as its code.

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

### Mermaid diagrams

![A sequence diagram with numbered messages and a note, and a pie chart with its legend](screenshots/mermaid.png)

The first word of the block says which kind of diagram it is. Before it may come a front matter
between two lines of `---`, whose `title:` is drawn above the diagram, directives
(`%%{init: ...}%%`) and comments (`%%`), which are passed over. `accTitle` and `accDescr` are not
drawn: they are the name and the description a screen reader is given for the diagram
([Accessibility](accessibility.md)).

| Kind | First word | What is drawn |
| --- | --- | --- |
| Flowchart | `graph`, `flowchart`, `flowchart-elk` | See below |
| Sequence | `sequenceDiagram` | Participants and actors (with their symbols for boundary, control, entity, database, collections and queue), messages with every arrow, activations, notes, boxes, loops, alternatives and the other blocks, numbers |
| Class | `classDiagram`, `classDiagram-v2` | Classes with their members, generics and annotations, relations with their ends, labels and multiplicities, namespaces, notes |
| State | `stateDiagram`, `stateDiagram-v2` | States, start and end, transitions, composite states, forks, joins, choices, notes, concurrent regions |
| Entity relationship | `erDiagram` | Entities with their attributes and keys, relationships with crow's feet |
| Requirement | `requirementDiagram` | Requirements and elements as boxes of fields, their relations |
| C4 | `C4Context`, `C4Container`, `C4Component`, `C4Dynamic`, `C4Deployment` | People, systems, containers, components and nodes, boundaries, relations |
| Pie | `pie` | Slices with their share, a legend |
| Gantt | `gantt` | Tasks as bars on a time axis, sections, milestones, dependencies |
| XY chart | `xychart`, `xychart-beta` | Bars and lines on two axes |
| Quadrant | `quadrantChart` | Four quadrants with their names, points |
| Sankey | `sankey`, `sankey-beta` | Flows between nodes, as wide as their values |
| Radar | `radar`, `radar-beta` | Axes from a center, a polygon per series |
| Treemap | `treemap`, `treemap-beta` | Nested rectangles as large as their values |
| Packet | `packet`, `packet-beta` | Fields of bits in rows of 32 |
| User journey | `journey` | Sections and tasks with their score as a face, actors |
| Timeline | `timeline` | Periods with their events, sections |
| Git graph | `gitGraph` | Branches as lanes, commits, merges, cherry-picks, tags |
| Mind map | `mindmap` | The root in the middle, branches on both sides, every node shape |
| Kanban | `kanban` | Columns of cards with ticket, person and priority |
| Block | `block`, `block-beta` | Blocks in columns, with their shapes, spans and links |
| Architecture | `architecture`, `architecture-beta` | Groups, services with their pictogram, junctions, edges between sides |

**Flowcharts.** `graph` or `flowchart`, then the way it runs: `TD` or `TB` down the page, `BT`
up it, `LR` across it, `RL` from right to left. Nodes have the shapes Mermaid writes with
brackets: `A[box]`, `A(round)`, `A([stadium])`, `A[[subroutine]]`, `A[(database)]`,
`A((circle))`, `A(((double circle)))`, `A>flag]`, `A{diamond}`, `A{{hexagon}}`,
`A[/parallelogram/]`, `A[\parallelogram\]`, `A[/trapezoid\]` and `A[\trapezoid/]`, and those it
names, `A@{ shape: cyl, label: "Text" }`. Links are `-->` and `---`, `-.->` and `-.-` (dotted),
`==>` and `===` (thick), `~~~` (not drawn, it only places), with an arrow, a circle (`--o`) or
a cross (`--x`) at their end and at their start too (`<-->`, `o--o`, `x--x`). Each `-`, `.` or
`=` more makes a link longer by a layer (`--->`). A label is written `-->|text|` or
`-- text -->`. Links go in chains (`A --> B --> C`) and between groups (`A & B --> C & D`
is four links). `subgraph id [Title]` ... `end` draws a frame with its title around the nodes
first named inside it, and subgraphs can be nested; a link to a subgraph's id goes to its first
node. `style`, `classDef`, `class`, `:::name` and `linkStyle` give fills, outlines, their width,
dashes and text colors; a `classDef default` applies to every node. Labels can be quoted,
hold `<br>` to start a line, entities (`#quot;`, `#35;`, `&amp;`) and Markdown strings
(`` "`**bold**`" ``, shown without their marks).

Nodes are placed in layers, each one layer after the nodes that lead to it, down the page for
`TD` and across it for `LR`; the nodes of a subgraph are kept next to one another in each
layer. A link to the very next layer is three straight pieces; one that goes back, stays in
its layer or skips a layer leaves its node into the room between two layers, goes round
beyond the nodes of the layers it passes and comes into the other node from the room between
two layers, so that no line goes through a node. The room between two layers grows to hold the
labels of the links that cross it. A link back to the layer just before goes straight back when
it has no label, and round beside the nodes when it has one; the label of a link that goes round
is beside its outer side, clear of the nodes.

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

### Receipts of the Agenzia delle Entrate

A `.rel` file is the receipt the Agenzia delle Entrate sends back for a file filed through
Entratel or Fisconline, F24 payments among them. It is one record of 2000 characters a line: the
protocol, the record's type and its fields, then the text the receipt prints, in lines of 80
columns. As text it is hard to read, so it opens as text, to look at the records, and Preview
shows what the receipt says.

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `markdown-preview` | Cmd+Shift+V | View > Preview; editor context menu > Preview; Edit Text in the preview's context menu | Switch the tab between the records and the text they print, at the same place |
| `markdown-preview-to-the-side` | Alt+Cmd+V | View > Preview to the Side | Show the text in the pane to the right, keeping the records where you type |

- Each record's text is a block of its own, in the font of code, so its columns stay aligned.
  The blank lines a record's text starts and ends with, and the spaces at the end of its
  lines, are left out. A record with no text has no block.
- The fields before the text (column 1 to 160) are not shown: the text says the same things,
  and Wye does not name the fields.
- The records may end with CR LF or LF, and may be shorter than 2000 characters when the
  spaces at their end were taken away. Columns are counted in characters, so a receipt with
  accented letters keeps them aligned in any encoding Wye reads it in.
- A file that has a line that is not a record (17 digits and a capital letter at its start) is
  not shown in part: the preview says which line it is.
- The preview follows the text as you edit it, and keeps the record the editor's cursor is in
  on screen; its keys, selection and copy are those of the Markdown preview.

### Context menus

| Where | Items |
| --- | --- |
| Markdown preview | Edit Markdown, Copy, Select All, Copy Path, Reveal in Finder or File Manager, Open in Terminal, Reveal in File Tree |
| Image, PDF | Zoom In, Zoom Out, Actual Size, Fit to View, Copy Path, Reveal in Finder or File Manager, Open in Terminal, Reveal in File Tree |
| SVG picture | Edit SVG, then the same as an image |
| Receipt (`.rel`) | Edit Text, then the same as a Markdown preview |
| Circuit board | Edit Text, the zoom commands, then the board's own: see [Circuit boards](circuit-boards.md) |
| 3D model | Edit Text for a file in the text form, the zoom commands, then the views: see [3D models](3d-models.md) |

A tab showing a preview is restored as a preview with the session.

## Limits

- Not supported in Markdown: most HTML. Documents over 4 MB are not laid out.
- Formulas are text, not typesetting: fractions are not stacked, roots have no bar, sums and
  integrals have their limits beside them, and there are no matrices, cases or aligned
  equations. A command that is not known shows as its name. A formula is read up to 8 KB,
  and braces nested deeper than 24 lose what is inside the deepest.
- Mermaid diagrams: ZenUML is not drawn (Mermaid itself needs a plug-in for it). Themes and
  configuration (`%%{init}%%`, `config:` in the front matter, `themeVariables`) are passed
  over: colors are the editor theme's. Icons (`fa:fa-car`, `::icon()`), images, click actions,
  links and tooltips are not drawn. Every diagram is read from at most 32 KB of valid UTF-8,
  and a line of a label is cut at 120 bytes. A diagram wider than the column is laid out
  again with its text a quarter smaller; if it is still too wide, it is not scaled down
  further and its right part is cut. Text is in the font of code: its width is counted in
  columns.
- Flowcharts: at most 128 nodes, 256 links and 32 subgraphs. The shapes Mermaid names that
  have no bracket form (documents, notched and lined rectangles, bolts, braces...) are drawn
  as boxes. `direction` inside a subgraph is passed over. A link to a subgraph goes to its
  first node, not to its frame. The layout does not know the frames: a frame may cover a node
  that is not in it, when that node's layer is placed beside the subgraph's. Links may cross
  one another and share a stretch where several leave or reach one node, a label may lie on the
  line of another link that crosses the same room, which its background hides, and the labels
  of two links that cross one room side by side may touch when they are wide; no link goes
  through a node and no label lies on a node. A dotted link is dashed in the picture.
- Sequence diagrams: at most 64 participants, 4096 messages and other events, and blocks nested
  32 deep. `link`, `links`, `properties` and `details` lines are passed over; the half arrows
  and the central connections of Mermaid 11.12 are refused.
- User journeys: at most 200 tasks, 64 sections and 32 actors. A score outside 1 to 5 is held
  to the scale, where Mermaid draws it off its scale.
- Timelines: at most 100 periods, 50 events in a period and 32 sections. `disableMulticolor`
  is not read.
- Git graphs: at most 300 commits, 32 branches and 8 tags on a commit. Their configuration is
  not read: the first branch is always `main`, branches and commit labels are always shown,
  labels are level, not tilted, and commits are not drawn in parallel. A commit's `msg` is read
  but not shown, as in Mermaid. Ids Wye makes up for commits are the same at every drawing.
- C4 diagrams: sprites, tags and links are read but not shown, and there is no legend;
  `LAYOUT_*`, `SHOW_LEGEND`, `HIDE_*` and the `Add*Tag` lines are passed over. `Rel_U`, `Rel_D`,
  `Rel_L` and `Rel_R` are drawn as `Rel`, as Mermaid does. The number of a `RelIndex` is not
  shown. Relations are straight, from edge to edge; elements are laid out in rows, then the
  boundaries.
- Mind maps: `::icon()` and `:::class` are read but not drawn. The tree is laid out on both
  sides of its root, not by Mermaid's forces. A node's text is cut after 8 lines.
- Kanban boards: `ticketBaseUrl` makes no links, cards written under cards become cards of the
  column, and classes are not read. A card's text is cut after 12 lines.
- Block diagrams: links are straight, from edge to edge; a composite block has no label, and a
  `space` only keeps room.
- Architecture diagrams: services are placed on a grid from the sides their edges name, not by
  Mermaid's forces, so a group's frame may overlap a service of another group. Only the
  `cloud`, `database`, `disk`, `internet` and `server` pictograms are drawn; any other icon is a
  question mark. A group's head shows the first line of its title, and an empty group is not
  drawn.
- Class diagrams: at most 128 classes and notes and 256 relations. Namespaces inside
  namespaces and notes without quotes are refused. `click`, `link` and `callback` lines are
  passed over. A link from outside a namespace to a class in it goes to the frame, then
  straight in, and may cross a class on the way.
- State diagrams: at most 256 states and 256 transitions, and composite states 10 deep. Notes
  over a state and floating notes are refused. A state belongs to the composite state where it
  is first named. A transition from outside to a state inside a composite state goes to the
  frame, then straight in, and may cross what is on the way.
- Entity relationship diagrams: at most 128 entities and 256 relationships; keys other than
  `PK`, `FK` and `UK` are refused.
- Requirement diagrams: at most 128 requirements and elements and 256 relations; fields,
  risks, verification methods and relations other than Mermaid's are refused.
- Pie charts: at most 200 slices. A slice under 1% is left out of the disc but stays in the
  legend, as in Mermaid.
- Gantt charts: at most 300 tasks. Everything is in UTC. `todayMarker` is read and never drawn,
  since a picture does not depend on the day; a task that names a task that does not exist, a
  first task without a start and dates outside the years 0 to 9999 are refused. Fields a date
  format leaves out are taken from 1970-01-01, not from today. The compact display mode,
  which only configuration sets, is not drawn.
- XY charts: at most 32 series of 500 values. Bars of several series stand side by side, not
  over one another, and rise from 0. Labels written after values are read but not shown.
- Quadrant charts: at most 500 points. The y axis's labels are written across, not turned.
- Sankey diagrams: at most 200 nodes and 600 flows. Flows that go round in a circle are
  refused. A flow takes its source's color; Mermaid's default blends the two ends.
- Radar charts: at most 64 axes, 64 curves and 32 rings.
- Treemaps: at most 500 boxes, 32 levels deep. A name that does not fit is cut with an
  ellipsis, where Mermaid makes its font smaller.
- Packet diagrams: at most 512 fields.
- A footnote's text is one paragraph: it holds no lists or code blocks. The page does not
  link back from a note to its mark.
- The reading of footnotes, formulas and Mermaid diagrams and the layout of every kind of
  diagram (`src/text/markdown.c`, `md_math.c`, `mermaid*.c`) have unit, property and fuzz
  tests and were mutation tested; the mutants left are mostly sizes of drawing (offsets,
  strokes, margins) that no test pins. The drawing of diagrams in the preview is covered by
  application tests through the text of the page and was looked at in screenshots with the
  Metal renderer, and in some with the OpenGL one on macOS, where they look the same.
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
- Receipts: only the file's name says it is one, and only the `.rel` ending: a signed receipt
  (`.rel.p7m`) is not read. The layout of the records was taken from receipts of F24 payments
  and of their cancellation, not from the Agenzia's specification; the marks before each line
  of text other than F are passed over. The reader (`src/office/receipt.c`) has unit, property
  and fuzz tests and was mutation tested; what is drawn is the Markdown preview's, checked by
  application tests and looked at in a screenshot of real receipts.
- The preview's fonts are the system's proportional fonts (Helvetica on macOS, DejaVu Sans or
  Liberation Sans on Linux), sized from the editor's font.
