# Notebooks

A Jupyter notebook (`.ipynb`) opens as its cells instead of its JSON: Markdown and code, each
code cell with its run count and its outputs. Cells run in a Python kernel that Wye starts with
the project's interpreter and talks to itself. A value of the kernel, or a variable of a Python
program stopped in the debugger, can be opened as a table.

The interpreter is the one the status bar names; see [Python](python.md).

![A notebook as its cells: Markdown, code with its run counts, printed text, a table and a chart](screenshots/notebook.png)

## The notebook tab

The file stays what it is on disk: JSON text in a buffer like any other file. The tab reads the
cells from that text, and everything done to a cell is an edit of the text: typing in a cell,
adding, deleting or moving one, an output the kernel sends. So a notebook is saved, undone,
compared, kept in the local history and shared with other people as a text file is.

- Only what changes is rewritten. Keys Wye does not know (metadata of the notebook, of a cell,
  of an output) stay as they are.
- Only notebooks of format 4 (`"nbformat": 4`) are shown as cells. Another file that ends in
  `.ipynb` shows one line, "This file cannot be shown as a notebook", with the reason; Run >
  Notebook > Show Notebook as JSON shows its text.
- **Show Notebook as JSON** (`notebook-toggle-raw`) switches a notebook between its cells and
  its text, in the same tab. The text is edited as any JSON file.

Above the cells are the kernel's name (the notebook's own, else "Python") and a badge with the
kernel's state. Each code cell has a prompt on its left: `[ ]:` for a cell never run, `[3]:`
for the third cell run, `[*]:` for a cell that runs or waits to run.

### Command mode and edit mode

A notebook has a selected cell and is in one of two modes.

- **Command mode**: the keys are commands on the selected cell. Undo and redo act on the file,
  so they bring a deleted cell back.
- **Edit mode**: the cursor is in the cell's text, which is an editor with the cell's language
  colored (Python, or Markdown). Every key and command of the editor works there; undo and
  redo act on the cell's text.

A click on a cell selects it; a click in its text also starts editing it. Escape goes back to
command mode.

| Key | In | Action | What it does |
| --- | --- | --- | --- |
| `up`, `k` | command mode | `notebook-select-previous-cell` | Selects the cell above |
| `down`, `j` | command mode | `notebook-select-next-cell` | Selects the cell below |
| `enter` | command mode | `notebook-edit-cell` | Edits the selected cell |
| `escape` | edit mode | `notebook-leave-cell` | Back to command mode |
| `a` | command mode | `notebook-add-cell-above` | Adds a code cell above and edits it |
| `b` | command mode | `notebook-add-cell-below` | Adds a code cell below and edits it |
| `delete` | command mode | `notebook-delete-cell` | Deletes the cell and selects its neighbour |
| `alt-up` | command mode | `notebook-move-cell-up` | Moves the cell one place up |
| `alt-down` | command mode | `notebook-move-cell-down` | Moves the cell one place down |
| `y` | command mode | `notebook-cell-to-code` | Makes the cell a code cell |
| `m` | command mode | `notebook-cell-to-markdown` | Makes the cell a Markdown cell; its outputs are dropped |
| `cmd-enter`, `ctrl-enter` | both | `notebook-run-cell` | Runs the cell |
| `shift-enter` | both | `notebook-run-cell-and-advance` | Runs the cell and selects the next one; after the last cell it adds a new one |

Without a key: `notebook-clear-outputs` and `notebook-clear-all-outputs` remove the outputs and
the run counts of the selected cell or of every cell, `notebook-toggle-raw` shows the JSON, and
the kernel's commands are below.

All of them are in **Run > Notebook** and, except Shut Down Kernel and Restart Kernel and Run
All Cells, in the menu a right click on a cell opens, which also has Copy and Paste.

### Outputs

| Output | Shown as |
| --- | --- |
| Printed text (`stdout`, `stderr`) and plain values | Text, with the colors of ANSI escape sequences; `stderr` in the color of errors |
| An error | Its traceback, with its colors |
| `image/png`, `image/jpeg`, `image/svg+xml` | The picture at its size in pixels, never wider than the cell |
| `text/markdown` | Its source text |
| `text/html`, widgets, JavaScript and any other type | The plain text the output also carries, then a line such as `[text/html is not shown]` |

A picture that cannot be decoded shows `[a picture that cannot be shown here]`.

## The kernel

A notebook has a kernel of its own, started the first time a cell is run:

```
PYTHON -m ipykernel_launcher -f CONNECTION_FILE
```

with the project's interpreter, in the notebook's folder. It needs the `ipykernel` package in
that environment. When it is missing Wye says so and offers to install it ("Install
ipykernel"), with the command of [Python](python.md#environments-and-packages).

A notebook's code is the project's code. In a folder that is not trusted, running a cell asks
"Running a cell runs this project's code. Do you trust its authors?" and starts nothing; after
**Trust this folder**, run the cell again. A notebook opened with no project needs no trust.

The badge above the cells says where the kernel is:

| Badge | Meaning |
| --- | --- |
| `not started` | No cell was run yet |
| `starting` | The interpreter was started and has not answered yet, or one of its channels is not connected yet: no cell runs before all are, so that what the kernel prints or asks is not lost |
| `idle` | Ready |
| `busy` | A cell runs |
| `waiting for input` | The running cell asks for a line |
| `ended: WHY` | It is gone: `shut down`, `restarting`, `it has left`, `it could not be started`, `it did not answer` (after 60 seconds), `ipykernel is not installed in NAME` |

| Action | Menu (Run > Notebook) | What it does |
| --- | --- | --- |
| `notebook-run-cell` | Run Cell | Runs the selected cell. Its old outputs are replaced |
| `notebook-run-cell-and-advance` | Run Cell and Advance | The same, then selects the next cell |
| `notebook-run-all-cells` | Run All Cells | Runs every code cell from the top |
| `notebook-interrupt-kernel` | Interrupt Kernel | Sends the kernel an interrupt signal (SIGINT) and drops the cells that wait |
| `notebook-restart-kernel` | Restart Kernel | Ends the kernel and starts a new one; its variables are lost |
| `notebook-restart-kernel-and-run-all` | Restart Kernel and Run All Cells | A new kernel, then every code cell from the top |
| `notebook-shut-down-kernel` | Shut Down Kernel | Ends the kernel |
| `notebook-view-as-table` | View as Table… | See [View as Table](#view-as-table) |

- Cells run one at a time, in the order they were asked; those that wait show `[*]:`.
- A cell that fails stops the queue: the cells after it do not run.
- The kernel ends when no tab shows the notebook any more, and when Wye quits.
- What the kernel sends is written into the file as edits, as Jupyter writes it, so the outputs
  are saved with the notebook. Text printed in pieces is joined into one output per stream. A
  stream's text stops growing at 1 MB.

### A cell that asks for a line

When the code calls `input()`, the cell shows the question and a field. Type the answer; Enter
(`notebook-submit-input`) sends it and Escape (`notebook-interrupt-kernel`) interrupts the
cell. For `getpass()` the characters are shown as dots. The question and the answer become
part of the cell's printed output; a password is written there as dots.

### The protocol

Wye speaks the Jupyter protocol (5.3) itself, with no ZeroMQ library: ZMTP 3.0 with the NULL
mechanism over TCP on this machine, and every message signed with HMAC-SHA256 and the key of the
connection file. A message whose signature is wrong is not read. A frame larger than 64 MB or a
message larger than 128 MB ends the connection.

## View as Table

A DataFrame, an array or a list opens as a table in the dock, in a tab named `Data: NAME`. It
is the grid of [data sources](data-sources.md), read-only.

![A DataFrame of a notebook's kernel as a table in the dock, under the notebook](screenshots/data-table.png)

The picture is of the scripted kernel of the tests.

| From | How |
| --- | --- |
| A notebook | Run > Notebook > View as Table… (`notebook-view-as-table`), also in a cell's context menu. In edit mode it takes the name at the cursor; otherwise it asks for one. The kernel must be running: run a cell first |
| The debugger | Select a variable in the Debugger panel, then **View as Table** in its context menu, or Run > View Variable as Table (`debug-view-as-table`). The program must be a Python program that is stopped. A member is asked for by its path, such as `point.x` |

What can be shown:

- pandas and polars DataFrames, and pandas Series. A pandas index is the first column, named
  `index` or by its own name.
- NumPy arrays of one or two dimensions.
- Lists and tuples of records (dictionaries) or of rows.

Only a name can be viewed: letters, digits and underscores, with dots for members (`df`,
`self.frame`). An expression such as `df.head()` or `frames[0]` is refused, so nothing but a
look at the value is ever run. Assign it to a name first.

- Rows come 200 at a time as you scroll. **Fetch All Rows** stops at 100000.
- At most 200 columns are shown; the tab's label then says `N of M columns`.
- A cell's text is cut at 200 characters. `None` and NaN are empty cells.
- A click on a column's header has the program order the whole table by it: ascending, then
  descending, then as it was. The view goes back to the top.
- **Refresh** reads the value again. Copy, Copy as CSV and Export Data… are the grid's.
- The table is read-only: no cell can be edited. Count Rows, Filter…, Order By…, Edit Cell,
  Set NULL and the commands that submit or revert changes are a database table's and stay
  disabled.

The value is read by code Wye runs in the kernel, silently, or evaluates in the debugger. That
code keeps to a namespace of its own, so it assigns no name of the program's, and it finds
pandas, polars and NumPy by the type's name: it imports only the standard `json` module.

## Settings

Notebooks have no settings of their own. The interpreter comes from `python.interpreter` and
the trust of the folder; see [Python](python.md#settings).

## How it is tested

| What | With |
| --- | --- |
| The notebook's text read and edited | `tests/test_notebook.c`, properties `notebook_prop_*`, `fuzz_notebook` |
| Two people editing one notebook at once | `notebook_two_peers_*` in `tests/test_notebook.c`: two buffers that exchange their operations |
| ZMTP framing and the handshake | `tests/test_jupyter.c`, `zmtp_prop_*`, `fuzz_zmtp` |
| Jupyter messages and their signatures | `tests/test_jupyter.c`, `jupyter_prop_*`, `fuzz_jupyter_msg` |
| The code that reads a table, and its answer | `tests/test_python_data.c`, `python_data_prop_*`, `fuzz_python_data` |
| The tab, the kernel and the table as a person sees them | `tests/app/notebook/`, `tests/app/debugger/`, `make smoke-notebook`, all against the scripted kernel `tests/fake_kernel.c` and the scripted debug adapter |
| A real kernel | `make jupyter`: the client against ipykernel, and tables of NumPy, pandas and polars values where they are installed |

`make jupyter` is not part of CI. It was run with numpy 2.5, pandas 3.1 and polars 2.2 on
Python 3.15. The debugger's table was run once by hand against a real debugpy; that run showed
that debugpy cuts a `repl` answer at 65536 characters and a `clipboard` answer not at all, so
Wye asks with `clipboard` when the adapter offers it.

## Limits

- Markdown cells and Markdown outputs are shown as colored source, not rendered.
- A traceback is text: the files and lines its frames name cannot be clicked.
- Two people can edit one notebook at once as they can any shared file. Changes to different
  cells, or to different lines of one, are both kept, and so are two cells added at one
  place; that is checked with two buffers in unit tests, not with two windows. An output
  written by each at the same moment to a cell that had none leaves text that is not JSON:
  the tab then says so, and Show Notebook as JSON shows the text to mend.
- JPEG and SVG pictures are shown only where the platform decodes them (macOS).
- Output lines are not wrapped. A text output shows its first 200 lines and then how many more
  there are; the file holds all of them.
- HTML, widgets and JavaScript outputs are not shown.
- No completion, hover or documentation from the kernel; a cell's text has no language server.
- Only Python kernels, started through `ipykernel`. Kernel specifications are not looked up and
  a kernel that already runs cannot be joined.
- No remote kernels. In a remote project running a cell starts nothing and the status bar says
  so: a kernel started on this machine would not see the project's files.
- Interrupting needs a kernel that takes SIGINT.
- Moving a cell is one coarse edit: the two cells are rewritten whole.
- A change of the cells that comes from another replica (a cell added, deleted or moved)
  ends edit mode.
- Every output written is a step of undo.
- Outputs are written compactly, on one line, not indented as Jupyter writes them.
- While a notebook is shown as JSON, what its kernel sends waits until the cells are shown
  again.
- A notebook holds at most 20000 cells and a cell 4000 outputs; a larger file is not shown as
  a notebook.
- Tables: only names, only the kinds of value listed above, read-only, at most 200 columns.
- The debugger's table is driven by a machine only against the scripted adapter; real debugpy
  was run by hand.
- Real kernels are checked by `make jupyter`, not in CI.
- Under the OpenGL renderer the application tests of notebooks and of the tables pass on
  macOS (a build with `-DWYE_RENDERER=OPENGL`); no person has looked at it on Linux.
- **View Variable as Table** is offered with any debug adapter; with one that is not Python's
  the value is not read and the tab shows the adapter's answer as its error.
