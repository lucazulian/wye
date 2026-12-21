# Spreadsheets

Wye shows spreadsheets as tables. An Excel workbook (`.xlsx`, `.xlsm`, `.xltx`, and the `.xls`
of Excel 97-2003) or an OpenDocument spreadsheet (`.ods`, `.ots`) opens in its tab as a table
of its first sheet, with its other sheets below. A CSV file opens as its text, and Preview
turns its tab into a table and back. The tables are read-only: you can select, copy and
export, but nothing is written to the file.

In the tables, "Cmd" is Command on macOS and Control on Linux.

![An Excel workbook as a table: its first sheet, a date written as a date, its sheets below](screenshots/spreadsheet.png)

## Using it

### Workbooks

Open a workbook as any other file: from the file tree, the file finder (Cmd+P) or the command
line. The table shows one sheet. Its columns are named A, B, C... and its rows are numbered
from 1, as a spreadsheet does, so an empty first row or column stays where it is. A cell shows
what the agent reads of it (see [the agent's documents](ai-agent.md)):

- a number as the file holds it (`350.5`, not `€ 350,50`);
- a date or a time as `2024-03-15`, `2024-03-15 12:30:00` or `12:30:00`, when the cell's
  number format is a date in an Excel workbook; an OpenDocument spreadsheet writes it the same
  way in its file;
- a formula as the value it had when the file was last saved;
- `TRUE` and `FALSE`, and errors such as `#DIV/0!`, as they are.

The sheets of the workbook are buttons in a bar below the table, in the workbook's order. The
sheet shown is lit, and a hidden sheet says `(hidden)`. A sheet that holds a chart and no
cells shows `a chart`, and an empty one shows `empty`.

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `sheet-next` | Ctrl+Page Down | View > Spreadsheet > Next Sheet; the table's context menu | Show the next sheet |
| `sheet-previous` | Ctrl+Page Up | View > Spreadsheet > Previous Sheet; the table's context menu | Show the previous sheet |
| `grid-refresh` | Cmd+R | The table's context menu | Read the file again |

A click on a sheet's button shows that sheet. When the file changes on disk, it is read again
within a second; the sheet shown stays the same, if the workbook still has one there.

What a file is comes from its content, not its name: an OpenDocument spreadsheet named `.xlsx`
is read as one. A file that is not a spreadsheet, or one protected by a password, shows why in
place of the table. Save refuses: "spreadsheets cannot be edited".

### CSV files

A `.csv` file opens as text, to be edited as any other. Preview shows it as a table:

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `markdown-preview` | Cmd+Shift+V | View > Preview; Edit CSV in the table's context menu | Switch the tab between the text and the table |
| `markdown-preview-to-the-side` | Alt+Cmd+V | View > Preview to the Side | Show the table in the pane to the right, keeping the text where you type |

The table is read from the tab's text, saved or not, and again when the text changes. Each
record is a row and each field a cell; the first record is a row like the others, not a header.
The fields are separated by commas or, when the first line has more of them outside quotes,
by semicolons. A field in double quotes may hold the separator, line breaks and `""` for a
quote. A record may have more or fewer fields than the others. A quote that is not closed, or
text after a closing quote, shows the line where it is in place of the table.

A tab that shows the table is restored as a table with the session, on its first sheet.

### The table

The table is the grid of [data sources](data-sources.md#keys-and-mouse-in-a-grid), with what
changes a table taken away. The arrows, Page Up and Page Down, Cmd+Up and Cmd+Down, Home and
End move the current cell; Shift extends the selection; Cmd+A selects every cell. A drag on a
column's right border resizes it.

| Key | What it does |
| --- | --- |
| Cmd+C | Copy the selection as tab-separated values |
| Cmd+Shift+C | Copy the selection as CSV, with the column names |
| Enter, a double click | Open the cell's value in a text tab |

Export Data… in the toolbar and the context menu writes the sheet shown to a file as CSV, TSV,
JSON, SQL INSERT, Markdown or HTML (see [Export](data-sources.md#export)). The toolbar says how
many rows the table has, and what is left out of it (see Limits).

### Context menus

| Where | Items |
| --- | --- |
| A workbook's table | Copy, Copy as CSV, Copy as JSON, Select All, View Value, Export Data…; Next Sheet, Previous Sheet, Refresh; Copy Path, Reveal in Finder or File Manager, Reveal in File Tree |
| A CSV file's table | Edit CSV; Copy, Copy as CSV, Copy as JSON, Select All, View Value, Export Data…; Copy Path, Reveal in Finder or File Manager, Reveal in File Tree |

## Settings

```jsonc
{
    // Rows of a spreadsheet or a CSV file shown as a table, 1000..1048576; those after are
    // left out, and the table's toolbar says so. Default: 100000.
    "spreadsheet": {
        "max_rows": 100000,
    },
}
```

The setting is read when a table is shown: a sheet already shown keeps its rows until it is
shown again or its file changes.

## Limits

- Read-only: no cell is edited, no formula is computed, and nothing is saved. A formula the
  file holds no value for shows an empty cell.
- What is drawn is the value alone: number formats other than dates (currencies, percentages,
  decimals, thousands), fonts, colors, column widths, merged cells, pictures, charts and
  comments are not shown. An OpenDocument percentage shows as its value (`0.125`), a currency
  as its value and its code (`3 EUR`).
- At most 1024 columns of a sheet are shown, and at most 4,194,304 cells are kept: a sheet
  with more shows its first rows, and the toolbar says which rows or columns are left out.
  Rows are shown up to `spreadsheet.max_rows`, and fewer when the columns are so many that
  the rows times the columns would be more than those cells.
- A file larger than 200 MB is not read. Excel 5 and 95 workbooks, binary workbooks (`.xlsb`)
  and files protected by a password are not read.
- The table cannot be sorted or filtered, and Find does not search it.
- A workbook restored with the session, or reopened, shows its first sheet, not the one it
  showed before.
- The bar of sheets does not scroll: sheets past the right edge are reached with Ctrl+Page
  Down or from View > Spreadsheet.
- A workbook's file is looked at once a second for a change; one written while it is read is
  read again after.
- Only `.csv` files have the table; a `.tsv` file stays text. The separator is a comma or a
  semicolon, never a tab. The first record is never taken as the names of the columns.
- The drawing of the bar of sheets is covered by the application tests (a click on a sheet
  by its name) but no headless test reaches it, so mutation testing does not cover it.
