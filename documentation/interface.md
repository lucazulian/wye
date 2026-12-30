# Interface controls

The buttons, checkboxes, text fields, badges and cards of every panel are drawn by one piece of
code, `src/app/widgets.c`, with one set of spacings. A button in the review, in the agent panel
or in the debugger has the same corner, border, padding, font and behaviour under the pointer.
There is nothing to set: this page says what to expect, and what a change to the interface
follows.

## Buttons

Every button has its label in the interface's font, centred, with 8 points between the label
and the button's edge, and corners of 4 points.

| Kind | Looks like | Used for |
| --- | --- | --- |
| Outlined | A thin border in `panel_border`; lit with `line_highlight` under the pointer | The ordinary button: Refresh, Export, Cancel, Accept All, the debugger's controls |
| Flat | No border; lit under the pointer; a border and a fill while it is on | Choices of a bar (Unified, Split), buttons inside a row (Reply, Resolve) |
| Primary | Filled with `accent`, its text in `background` | The one action that matters: Comment, Review, Review Changes, Share Project, Commit |
| Danger | Outlined in `bad` | Actions that destroy something: removing a container |

The options of a search, in the find bar and in the project search, are three flat buttons:
`Aa`, `W` and `.*`.

An outlined button that is on (Compare in a query plan, Include ignored files in the
statistics) has a border and a light fill in `accent`. A button that cannot be used is dim
and does not light up. A button that opens a menu ends with a small V.

## Other controls

| Control | Looks like |
| --- | --- |
| Checkbox | A square of 13 points (`UI_CHECKBOX_SIDE`) with corners of 2; filled with `accent` and ticked when on, a bar when only part is on |
| Text field | Corners of 4 points, a border in `panel_border` that takes the cursor's color with the keyboard, 8 points before its text |
| Options of a text field | The find bar and the project search draw `Aa`, `W` and `.*` inside the field, at its right end, where the text stops before them |
| File title | A file's icon, its folders dimmed and its name, as in the headers of search results and of a review's cards (`ui_file_title`) |
| Badge | A pill in the color of what it says: the state of a pull request, the count of a tab |
| Chart | Values over time (`ui_chart`): a title, the value now in the series' color, the average and the peak dim at the right, then bars, with gaps where there were no values, under faint lines at half and at the top of the scale, and a line in `warn` for a budget or a limit once the values come near it. The Performance panel and a container's Stats |
| Card, popup, menu | Corners of 6 points, a thin border, 12 points before what it holds |

## Fonts

The interface's font is for what the interface says: labels, buttons, states, counts,
placeholders. The text's font, monospaced, is for what is code or output: file contents, paths
in a diff, values in the debugger, the conversation with an agent, a terminal.

## Spacing

The constants are in `src/app/app.h`, in points; they are multiplied by the window's scale and
rounded to whole pixels.

| Constant | Points | Between |
| --- | --- | --- |
| `UI_RADIUS_MARK` | 2 | Corners of marks smaller than a line: checkboxes, small bars |
| `UI_RADIUS` | 4 | Corners of controls: buttons, fields, rows lit under the pointer |
| `UI_RADIUS_CARD` | 6 | Corners of what holds other things: cards, popups, menus |
| `UI_PAD` | 8 | A control's edge and its text |
| `UI_GAP` | 6 | Two controls of a row |
| `UI_INSET` | 4 | A control and the edge of the bar it is in |
| `UI_PANEL_PAD` | 10 | A panel's edge and what it holds |
| `UI_CARD_PAD` | 12 | The edge of a card, a popup or a menu and what it holds |

Borders are one point wide, and never less than one pixel.

In the review, the Reviewed box of a file's header and the box of each of its changes are in
one column.

## Limits

- The spacings and the corners cannot be set, by a setting or by a theme. A theme changes the
  colors only.
- The Containers graph, the Mermaid diagrams of the Markdown preview, the circuit boards and
  the 3D models draw shapes of their own, which follow their zoom and not these constants.
- Pills that are a shape and not a control keep their round ends: the dot of an unsaved tab,
  the bars of the statistics, scroll bars.
- A comment in the review is at most 760 points wide, so that its lines stay readable; the
  card of a file is as wide as the view. Their right edges differ on a wide window.
- Lists of rows (the file tree, the git panel, the picker) keep their own row heights.
- The three buttons of the About panel, the Revert of a change in the review and the small
  buttons over a message of the agent are still drawn by their own code, with the same corners.
- How the controls are drawn is not pinned by a headless test: no property or mutation test
  reaches drawing code. The application tests click the controls by name, and the pictures of
  `make screenshots` show them.
