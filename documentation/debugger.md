# Debugger

Wye debugs programs through the Debug Adapter Protocol. It starts a
debug adapter such as `lldb-dap`, `gdb` or `debugpy`, and gives you breakpoints, stepping, the
call stack, variables, watches and a console. What to run is described in a `debug.json` file.

A program on a microcontroller, behind a debug probe or in an emulator, is debugged with Wye's
own `gdb-mi` adapter, which also shows the processor's registers and the chip's peripherals:
see [Boards and microcontrollers](embedded.md).

## Getting started

1. Choose Run > Edit Debug Configurations. Wye creates `.wye/debug.json` in the project, with a
   commented example, and opens it.
2. Set `program` to what you want to debug, and `adapter` to the debugger for its language.
3. Click beside a line number to set a breakpoint, or press F9 on the line.
4. Press F5. The first time, Wye lists the project's configurations; choose one.

When the program stops, the file of the innermost frame that has a source file opens at its
line. The line is tinted and a pointer marks it in the gutter. The debugger panel opens in the
sidebar with the call stack and the variables.

## Using it

### Keys

| Key | Action | What it does |
| --- | --- | --- |
| F5 | `debug-start` | Starts debugging; when the program is stopped, continues |
| Shift+F5 | `debug-stop` | Stops debugging |
| F9 | `debug-toggle-breakpoint` | Sets or removes a breakpoint on the cursor's line |
| F10 | `debug-step-over` | Steps over |
| F11 | `debug-step-into` | Steps into |
| Shift+F11 | `debug-step-out` | Steps out |

In the debugger panel:

| Key | What it does |
| --- | --- |
| Up, Down | Chooses a row |
| Right | Opens a variable to show its members |
| Left | Closes a variable, or goes to its parent |
| Enter | On a thread or a frame: shows it. On a variable: opens or closes it. On a breakpoint: goes to its line. On the Watches heading: adds a watch |
| Backspace, Delete | Removes the watch or breakpoint of the row |

In the debug console, Enter evaluates the line the cursor is on.

### Actions

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `debug-start` | F5 | Run > Start Debugging | Starts, or continues from a stop |
| `debug-continue` | | Run > Continue | Continues the stopped program |
| `debug-pause` | | Run > Pause | Pauses the running program |
| `debug-stop` | Shift+F5 | Run > Stop Debugging | Ends the run |
| `debug-restart` | | Run > Restart Debugging | Ends the run and starts the same configuration again |
| `debug-step-over` | F10 | Run > Step Over | Steps over |
| `debug-step-into` | F11 | Run > Step Into | Steps into |
| `debug-step-out` | Shift+F11 | Run > Step Out | Steps out |
| `debug-run-to-cursor` | | Run > Run to Cursor; editor menu | Continues until the cursor's line |
| `debug-toggle-breakpoint` | F9 | Run > Toggle Breakpoint; editor menu | Sets or removes a breakpoint |
| `debug-clear-breakpoints` | | Run > Clear All Breakpoints; panel menu | Removes every breakpoint |
| `debug-add-watch` | | Run > Add Watch…; panel menu | Adds an expression to the watches |
| `debug-edit-configurations` | | Run > Edit Debug Configurations; panel menu | Opens the project's `debug.json` |
| `debugger-panel` | | View > Debugger Panel; the bug icon in the status bar | Shows or hides the panel |
| `debug-console` | | Panel menu: Debug Console | Shows the debug console |
| `debug-panel-up` | Up, in the panel | | Previous row |
| `debug-panel-down` | Down, in the panel | | Next row |
| `debug-panel-expand` | Right, in the panel | | Opens a variable |
| `debug-panel-collapse` | Left, in the panel | | Closes a variable |
| `debug-panel-activate` | Enter, in the panel | | Acts on the row |
| `debug-panel-remove` | Backspace, Delete, in the panel | Panel menu: Remove | Removes a watch or breakpoint |
| `debug-evaluate` | Enter, in the console | | Evaluates the line |
| `debug-view-as-table` | | Run > View Variable as Table; panel menu: View as Table | Shows the selected variable of a stopped Python program as a table. See [below](#a-variable-as-a-table) |

Menu entries that do not apply right now are greyed out: Continue and the steps need a stopped
program, Pause a running one.

### Starting

F5 (or Run > Start Debugging) reads the configurations again, then:

- with no configuration, the status bar says so;
- after you chose a configuration in this session, F5 starts it again when it is the only one;
  with several, F5 asks, with the one used last at the top;
- a single configuration of your own (from your configuration folder) starts at once;
- a project's configuration is a command line written by somebody else: Wye shows it in the
  list, with its adapter and program, and runs it only when you choose it there. A
  configuration that starts a gdb server shows the server's command line instead of the
  program; one that only connects shows where, after the program.

Restart Debugging never asks: it starts the last configuration again.

### Breakpoints

Click in the gutter beside a line number, or press F9. A breakpoint is a red dot. It is drawn as
a ring when the adapter could not place it (for example, a line with no code). Breakpoints
follow the text as you edit: lines added above a breakpoint move it, and the adapter is told the
new line even while the program runs. When a deletion joins two lines with breakpoints, one
remains.

Breakpoints and watches are kept per project in the `debug/` folder of the configuration folder,
and come back when you open the project again.

### The debugger panel

At the top of the panel are six buttons: Start (Continue while stopped), Pause, Over, Into, Out
and Stop. Below them is a line saying what the run is doing, then these sections:

- **Threads**, only when the program is stopped and has more than one thread.
- **Call stack**, while stopped. Choose a frame to show its file and line, and its variables.
- **Variables**, while stopped: the variables of the chosen frame, as a tree. A variable you
  opened stays open across steps, with the new values.
- **Watches**: expressions evaluated at each stop, in the chosen frame. Add one with Run > Add
  Watch…, the panel's context menu, or by clicking "none: click here to add one".
- **Breakpoints**: each breakpoint, by file and line.

Right-click in the panel for Remove (on a watch or a breakpoint), Add Watch…, Clear All
Breakpoints, Debug Console and Edit Debug Configurations. A right click on a variable opens a
shorter menu: View as Table, Add Watch… and Debug Console.

The bug icon in the status bar is green while a program runs and yellow while it is stopped. At
each stop the status bar says why the program stopped.

### A variable as a table

While a Python program is stopped, a variable that holds a DataFrame, an array or a list
opens as a table in the dock: select it in the panel, then **View as Table** in its context
menu, or Run > View Variable as Table (`debug-view-as-table`). A member is asked for by its
path (`point.x`). The value is read with one `evaluate` request, in the `clipboard` context
when the adapter offers it, else `repl`. See [Notebooks](notebooks.md#view-as-table) for what
can be shown and how the table behaves.

### The debug console

The console is a tab named "Debug Console" in the bottom panel. It shows what the program and
the adapter write. The last line is yours: type an expression and press Enter, and the adapter
evaluates it in the chosen frame. Enter on an earlier line runs that line again. With `lldb-dap`
the line can also be an lldb command, such as `bt` or `register read`.

When the adapter asks to run the program in a terminal (`runInTerminal`), it runs in a terminal
tab of the bottom panel (see [terminal-and-tasks.md](terminal-and-tasks.md)).

## debug.json

Configurations are read from two files, each time you start:

1. `.wye/debug.json` in the project folder.
2. `debug.json` in the configuration folder (see [settings.md](settings.md)), for every project.

The project's configurations come first. The file is a JSON list of configurations, or an object
with a `configurations` list, in the shape of a `launch.json`. Comments and trailing commas are
allowed. Up to 256 configurations are read; a file over 4 MB is ignored.

```jsonc
[
    {
        // The name in the list. "name" is accepted too.
        // Default: "program", else the adapter's name.
        "label": "tests",

        // Which adapter runs it. "type" is accepted too. Default: "lldb-dap".
        //   "lldb-dap" or "lldb"     lldb-dap, for C, C++, Rust, Zig...
        //   "gdb"                    gdb --interpreter=dap
        //   "gdb-mi"                 gdb through a gdb server, for boards: see embedded.md
        //   "debugpy" or "python"    the project's Python, -m debugpy.adapter (python.md);
        //                            "python": "/path/to/python" names another
        //   any other name           needs "command"
        "adapter": "lldb-dap",

        // The adapter's command line, replacing the built-in one: a string (the
        // program alone) or a list of words. A program without "/" is searched in
        // PATH. Default: the built-in command of "adapter".
        // "command": ["/opt/llvm/bin/lldb-dap"],

        // "launch" starts the program; "attach" attaches to a running one (then
        // give what your adapter needs, usually "pid"). Default: "launch".
        "request": "launch",

        // What to debug. A relative path starts at the project folder.
        "program": "build/debug/wye_tests",

        // The folder to run in. Relative paths start at the project folder; "."
        // is the project folder. Default: the project folder.
        "cwd": ".",

        // Every other key goes to the adapter as written. These are the usual ones;
        // see your adapter's documentation for the rest.
        "args": ["rope"],
        "env": { "WYE_TEST": "1" },
        "stopOnEntry": false,
    },
    {
        "label": "attach to a process",
        "adapter": "lldb-dap",
        "request": "attach",
        "pid": 12345,
    },
    {
        "label": "script",
        "adapter": "debugpy",
        "program": "${workspaceFolder}/tools/script.py",
    },
]
```

Details:

- `${workspaceFolder}` is replaced by the project folder in every string value, also inside
  lists and objects.
- `label`, `name`, `adapter`, `type`, `command` and `request` are Wye's own and are not sent to
  the adapter. Everything else is.
- For `lldb-dap`, an `env` object is turned into the list of `NAME=value` that lldb-dap expects.
- When a key appears twice, the last one counts.

### Where the adapters are found

| Adapter | Where Wye looks |
| --- | --- |
| `lldb-dap` | `lldb-dap` in `PATH`. On macOS also Xcode (`/Applications/Xcode.app`), the Command Line Tools, and `xcrun lldb-dap`. Then `lldb-vscode`, its name before LLVM 18 |
| `gdb` | `gdb` in `PATH`, run as `gdb --interpreter=dap` |
| `debugpy` | The project's interpreter (see [Python](python.md)), run as `PYTHON -m debugpy.adapter`, and passed to debugpy as the `"python"` the program runs with. A configuration's own `"python"` (a path) is used instead, and an error says so when nothing is there. Without either, `python3` in `PATH`. When the project's environment does not have debugpy, the session does not start and Wye offers to install it |
| `gdb-mi` | `wye-gdb` beside Wye's own executable, else Wye itself as `wye gdb-adapter`. The gdb it drives is named by the configuration's `gdb` |

`PATH` here includes `/opt/homebrew/bin`, `/usr/local/bin` and the usual folders below your home
folder (see [terminal-and-tasks.md](terminal-and-tasks.md)). When the adapter is missing, the
status bar says so.

The adapter's error output goes to `logs/debug-adapter.log` in the configuration folder, not to
the console.

## Settings

The debugger has no keys in `settings.json`. Its panel can be moved with `panel_positions`:

```jsonc
{
    "panel_positions": {
        // "left", "right", "top" or "bottom". Absent: the side of "sidebar_position".
        "debug": "right",
    },
}
```

## How it works

- Stop ends a launched program. A program you attached to is left running when you stop.
- An adapter that does not leave within 2 seconds of being told to is ended, with what it
  started. Wye does not restart an adapter that dies: that run is over.
- The adapter is treated as untrusted input. Lists are capped: 200 frames, 1024 threads, 2000
  members under one variable, 20,000 rows of variables, 64 watches. Names and values are cut at
  4 KB. Breakpoints are kept up to 1024 per file, in up to 512 files.
- The console keeps the last 2 MB of text.

## Limits

- Tried with `lldb-dap` only. `gdb` and `debugpy` are started the documented way but have not
  been tried. That `debugpy` runs in the project's interpreter is tested against the scripted
  adapter only. `gdb-mi` has its own state in [Boards and microcontrollers](embedded.md).
- No conditional breakpoints, hit counts, logpoints, function or data breakpoints. Exceptions
  stop where the adapter's defaults say.
- Variables cannot be changed from the panel. With `lldb-dap` the console can (`expr x = 5`);
  the panel shows the new value at the next stop. There is no hover over the text for a value.
- Frames without a source file are listed but cannot be shown: no disassembly, and no sources
  the adapter would have to send.
- View as Table asks in Python, so it shows a table only for a Python program; the command is
  not greyed out for another debugger, which answers with an error. It is machine-tested
  against the scripted adapter only, and was run once by hand with a real debugpy.
- One run at a time. Child sessions (`startDebugging`) are refused.
- Breakpoints do not follow a file that is renamed.
- The console has no history keys and no completion. It is a plain document: it can be edited,
  and undo there undoes output too.
