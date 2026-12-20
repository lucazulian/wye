# Python

Wye finds the Python a project uses and runs everything Python with it: the language server,
the tests of the gutter, the debugger, terminals and tasks. It makes an environment for a
project that has none, installs what the project depends on and lists the packages of the
environment. A Python file cut into cells with `# %%` lines runs cell by cell in a console.

Jupyter notebooks (`.ipynb`), the kernel that runs them and **View as Table**, which shows a
DataFrame, an array or a list of a kernel or of a program stopped in the debugger, are in
[Notebooks](notebooks.md). They use the interpreter this page is about.

![A Python file cut into cells, the packages of the environment in the dock and the interpreter in the status bar](screenshots/python.png)

The picture is of the scripted interpreter of the tests.

Refactorings (Extract Method, Change Signature, Move), inspections with their fixes, and live
and postfix templates are on their own page: [Python refactoring](refactoring.md).

## The project's interpreter

The interpreter is looked for in this order. The first place that has one is the answer.

| Order | Where | What is taken |
| --- | --- | --- |
| 1 | The interpreter chosen in the list (see below), else the `python.interpreter` setting | A Python program, or an environment's folder; a relative path starts at the project's folder |
| 2 | The `VIRTUAL_ENV` variable Wye was started with | That environment |
| 3 | `.venv`, `venv` or `env` in the project's folder | The first that has a `pyvenv.cfg` and a `bin/python` |
| 4 | Poetry, when `pyproject.toml` has a `[tool.poetry]` table | What `poetry env info -p` answers |
| 5 | conda, when `environment.yml` has a `name:` | The environment of that name in `conda env list --json` |
| 6 | `.python-version` | That version in pyenv's folder (`$PYENV_ROOT`, else `~/.pyenv`); `3.12` takes the newest `3.12.x` |
| 7 | `PATH` | `python3` |

The version comes from the environment's `pyvenv.cfg`. When that does not say it, Wye runs
`python -c "import sys; print(sys.version)"` once, in the background.

The interpreter is found again when one of these files of the project's folder changes:
`.venv/pyvenv.cfg`, `venv/pyvenv.cfg`, `env/pyvenv.cfg`, `pyproject.toml`, `.python-version`,
`environment.yml`, `poetry.lock`, `uv.lock`. It is also found again when the settings change,
when the folder is trusted, and after a task of this page ends.

### The status bar

With a Python file in front, the status bar shows the interpreter: its name and its version,
such as `.venv 3.12.4` or `python3 3.9.6`. A click opens the list of interpreters. `no python`
means there is no `python3` in `PATH` either.

### Trust

An interpreter inside the project's folder, or one the project's files choose (Poetry, conda,
`.python-version`), is a program the project brings. It is used only once the folder is
trusted. Until then:

- the interpreter is `python3` from `PATH`, and the status bar names what waits:
  `python3 3.9.6 (.venv not trusted)`;
- Poetry and conda are not asked anything;
- the first time a Python file is in front, Wye asks "This project brings its own Python
  (.venv). Run it? Do you trust its authors?", with Not now first.

The setting and `VIRTUAL_ENV` are your own: they are used in a folder that is not trusted, as
long as they point outside the project.

### Choosing

| Where | What |
| --- | --- |
| A click on the status bar's item, Run > Python Interpreter…, `python-choose-interpreter` | Opens the list |
| `python-refresh-interpreter` (command palette) | Looks for the interpreter again and says which it is |

The list has "Detect automatically" first, then the interpreter in use, then every other one
Wye found: the places of the table above, the versions pyenv has, and `python3` from `PATH`.
A path typed in the field is taken too ("Use this path"): a Python program or an environment's
folder.

The choice is kept per project in `python.json` of the configuration folder. It comes before
the `python.interpreter` setting. "Detect automatically" forgets it. An environment is kept by
its folder, so one that is made again is still the choice.

## Where the interpreter is used

| What | How |
| --- | --- |
| The language server | pyright asks for the `python` section of its configuration. Wye answers with `pythonPath`, the interpreter, added to what your settings give for the server; a `pythonPath` of your own wins. When the interpreter changes, the server is told |
| Tests and scripts of the gutter | The ▶ of a test runs `PYTHON -m pytest FILE::NAME`, that of `if __name__ == "__main__":` runs `PYTHON FILE`. The tab's name says `python` |
| The debugger | The `debugpy` adapter runs as `PYTHON -m debugpy.adapter`, and the program is debugged with the same interpreter, unless the configuration has a `"python"` of its own. See [Debugger](debugger.md) |
| Terminals and tasks | They run in the environment: see below |
| The console of the cells | See [Code cells](#code-cells) |
| A notebook's kernel | `PYTHON -m ipykernel_launcher`, once the folder is trusted. See [Notebooks](notebooks.md#the-kernel) |

When the environment does not have debugpy, starting a Python debug session does not start the
adapter. Wye asks "debugpy is not installed in .venv. Install it to debug?", and Install debugpy
runs the installation as a task. Whether a module is installed is read from the environment's
`site-packages`; for an interpreter without an environment Wye cannot tell, and tries.

### Terminals and tasks

With `python.activate_in_terminal` on, a new terminal, a task and a ▶ run in the project's
environment: `VIRTUAL_ENV` is set (`CONDA_PREFIX` for a conda environment) and the
environment's `bin` comes first in `PATH`, so `python` and `pip` are the environment's. The
prompt is left alone, and no `activate` script is run.

For `sh`, `bash`, `zsh`, `dash` and `ksh` this is written before the command, after the login
shell has built its `PATH`. Another shell gets the two variables in its environment. An
interpreter without an environment (`python3` from `PATH`, a pyenv version) changes nothing.

### Remote projects

In a remote project the files are on the other machine, so the question is asked there:
Wye runs `wye-host --python-env [--trusted] [--interpreter PATH] FOLDER` over the same ssh or
`docker exec` as the project. It prints the answer as one line of JSON and ends. `--trusted`
is passed when the folder is trusted here, and `--interpreter` carries the choice or the
setting. Tasks and ▶ in a remote project then run in that environment.

## Environments and packages

| Menu (Run) | Action | What it does |
| --- | --- | --- |
| Create Python Environment | `python-create-environment` | Makes `.venv` in the project's folder: `uv venv` when `uv` is in `PATH`, else `python3 -m venv .venv` with `python3` from `PATH`. Says so when the project has an environment already |
| Install Python Dependencies | `python-install-dependencies` | Installs what the project says it depends on (table below) |
| Install Python Package… | `python-install-package` | Asks for a name and installs it in the environment |
| Python Packages | `python-show-packages` | Opens the list of the environment's packages in the dock |

Each runs as a task in the terminal dock, named `Python: create environment`,
`Python: install dependencies`, `Python: install requests`. When the task ends, the interpreter
is found again and the list of packages is read again.

Installing runs code the project chooses (a `setup.py`, a build backend). In a folder that is
not trusted, installing, upgrading and uninstalling ask "Installing runs code this project
chooses. Do you trust its authors?" and run nothing; run the command again after trusting.

What Install Python Dependencies runs:

| The project has | Command |
| --- | --- |
| A `[tool.uv]` table in `pyproject.toml`, or `uv.lock` | `uv sync` |
| A `[tool.poetry]` table in `pyproject.toml`, or `poetry.lock` | `poetry install` |
| `requirements.txt` | `PYTHON -m pip install -r requirements.txt` |
| `environment.yml` | `conda env update --file environment.yml` |
| A `pyproject.toml` and none of the above | `PYTHON -m pip install -e .` |

A table in `pyproject.toml` comes before the lock files, and those in the order of the table.

Install Python Package… takes a name, with extras and a version if you like
(`requests[socks]>=2`, `numpy==2.1.0`), or several separated by spaces. An option, a path or
a URL is refused. In a project uv manages, with `uv` in `PATH`, packages go through
`uv pip install --python PYTHON`; otherwise through `PYTHON -m pip install`.

### The list of packages

The Python Packages tab shows what `pip list --format=json` answers, with what
`pip list --outdated` adds: the columns Package, Version, Latest (empty when the installed
version is the newest) and Editable in (the folder of an editable install). The tab's tag
says `12 packages, 2 to upgrade`. The list is sorted by name. The outdated list needs the
network: without an answer the Latest column stays empty. Refresh (`grid-refresh`) reads the
list again.

The context menu of a row:

| Row | Action | What it does |
| --- | --- | --- |
| Upgrade | `python-upgrade-package` | `pip install --upgrade NAME` |
| Uninstall… | `python-uninstall-package` | Asks "Uninstall NAME from .venv?", with Keep first, then `pip uninstall -y NAME` |
| Install Package… | `python-install-package` | As in the Run menu |

Copy, Copy as CSV, Select All and Refresh follow, as in any table.

### A project without an environment

When a Python file is in front, the project has a `requirements.txt`, a `pyproject.toml` or a
`uv.lock` that pip or uv would install, and the interpreter is `python3` from `PATH`, Wye asks
once per window: "This project says what it depends on and has no Python environment. Create
one?". The answers are Not now, Create Environment, and Do not ask again for this project,
which is kept in `python.json`. It is not asked in a remote project, nor while an environment
waits for trust.

## Code cells

A Python file is cut into cells by marker lines:

```python
import math

# %% Load
x = 1

# %% [markdown] Notes
# Some words about what follows.

# %%
print(math.pi * x)
```

- A marker is a comment that starts at the left margin with `# %%` or `#%%`. What follows on
  the line is the cell's title.
- `[markdown]` or `[md]` after the marker says the cell is prose. It is never run.
- What is above the first marker is a cell too, unless it is only blank lines.
- A file without markers has no cells.

Each marker has a thin line across the view above it and a ▶ in the gutter. The outline, the
breadcrumbs and the sticky lines list the cells as `%% Load`, and a cell without a title by
its place among the cells (`%% 3`); what a cell defines is nested inside it.

### Running

| Where | Action | What it does |
| --- | --- | --- |
| Cmd+Enter or Ctrl+Enter, Run > Run Python Cell, Run Cell in the context menu | `python-run-cell` | Runs the cell the cursor is in |
| Shift+Enter, Run > Run Python Cell and Advance, Run Cell and Advance in the context menu | `python-run-cell-and-advance` | Runs it and puts the cursor on the first line of the next cell |
| The ▶ beside a marker | | Runs that cell, wherever the cursor is |
| Run > Run All Python Cells, Run All Cells in the context menu | `python-run-all-cells` | Runs every cell from the top, in order; a file without cells runs whole |
| Run > Restart Python Console, in the context menu too | `python-restart-console` | Ends the interpreter and starts a new one; what waited to run is dropped |

The keys work only in a Python file that has cells. There Cmd+Enter runs the cell and no
longer inserts a line below, as it does elsewhere in the editor. In a Python file without cells
the keys are the editor's own.

With a selection, only the selection runs. In a file without cells, Run Python Cell from the
menu runs the line the cursor is on, and Run Python Cell and Advance then goes to the next
line.

A cell runs without its marker and without the blank lines before and after it. A cell that is
indented as a whole (inside an `if`) runs as if it were not. A Markdown cell says "A Markdown
cell is not run" in the status bar, an empty one "Nothing to run here".

### The console

Cells run in the Python Console, a terminal tab of the dock that Wye starts when the first
cell runs. It runs `PYTHON -m IPython` when the project's environment has IPython, else
`PYTHON`, in the project's folder and in the environment like any task. The file keeps the
keyboard: running a cell shows the console and leaves the cursor where it was. Click the
console to type in it yourself. Closing the tab, or leaving the interpreter, ends it; the next
cell starts a new one.

How the code gets there depends on the interpreter:

- IPython and the console of Python 3.13 and later take a paste in brackets. A cell goes as
  one paste, exactly as it is written, followed by Enter. The next cell goes when the
  interpreter is reading again.
- An older console reads line by line. The cell is typed as a person would have to type it:
  no blank line inside a block, and an empty line after a block. Wye takes a console for this
  kind when it shows `>>>` without asking for bracketed paste, or after three seconds.

Control characters in a cell are never sent.

## Settings

```jsonc
{
    "python": {
        // The interpreter to use: a Python program or an environment's folder, absolute or
        // from the project's folder. "" detects it. A value that starts with "-" or holds a
        // control character keeps the previous one. An interpreter chosen in the list comes
        // before this. Default: "".
        "interpreter": "",
        // Whether terminals, tasks and the ▶ of the gutter run in the project's environment
        // (VIRTUAL_ENV, its bin first in PATH). true or false. Default: true.
        "activate_in_terminal": true
    }
}
```

| File | What it holds |
| --- | --- |
| `python.json` in the configuration folder | Per project: the interpreter chosen in the list, and "Do not ask again" for the environment question. Written by Wye |

## Limits

- uv has no step of its own in the detection: a project uv manages is found through its
  `.venv`. Environments uv keeps elsewhere are not found.
- A new terminal in a remote project is not put in the environment; tasks and ▶ are. The
  far side's shell is taken for a POSIX shell.
- A local shell that is not `sh`, `bash`, `zsh`, `dash` or `ksh` gets the variables only. Its
  startup files may put other folders before the environment's in `PATH`.
- A path that is not UTF-8 does not survive the answer of a remote project.
- The list of interpreters shows none of the other machine's for a remote project: only the
  one in use, and a path typed by hand.
- Whether IPython is installed is not known for a remote project: the console is the plain
  interpreter there.
- `python.activate_in_terminal` set to false does not change which interpreter the ▶ and the
  console run: they name it by its path.
- The list of packages is pip's. An environment without pip shows an error instead, also in a
  project uv manages.
- In a console that reads line by line (Python before 3.13 without IPython), a blank line
  inside a multi-line string is dropped and a tab inside a line becomes a space.
- A cell is sent as text. Wye does not know whether it failed, shows no result beside the
  cell, and does not wait for one cell before typing the next into a line-by-line console.
- Cells are found from the syntax tree: `# %%` inside a string is not a marker, and neither is
  an indented one.
- The console is not restored with the session.
- A `# %%` cell runs in the console, not in a kernel: its values cannot be viewed as a table.
  A notebook's can; see [Notebooks](notebooks.md#view-as-table).
- The cells are Python's. Another language gets markers, lines and the outline's entries from
  a `cells.scm` of its own (see [Languages](languages.md)), but the keys and the console are
  for Python files only.
- What was checked by a machine: unit, property, fuzz and application tests, against a
  scripted interpreter. By hand, once: cells run in the real consoles of Python 3.9, Python
  3.15 and IPython 9 on macOS. Poetry, conda, pyenv and uv are tested with scripted tools
  only, as are conda's and Poetry's install commands. A remote project's interpreter is
  tested only against the scripted remote. pyright and debugpy with the project's
  interpreter are tested against the scripted server and adapter, not the real ones.
