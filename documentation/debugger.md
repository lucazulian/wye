# Debugger

Wye debugs programs through the Debug Adapter Protocol. It starts a
debug adapter such as `lldb-dap`, `gdb` or `debugpy`, and gives you breakpoints (with
conditions, hit counts and log messages, on functions and on data), stepping by line or by
instruction, the call stack, variables you can change, values under the pointer, watches, the
disassembly, child sessions and a console with a history. What to run is described in a
`debug.json` file.

![A program stopped at a breakpoint: threads, call stack, variables and breakpoints in the panel, the console in the dock](screenshots/debugger.png)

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
| Shift+F9 | `debug-edit-breakpoint` | Gives the breakpoint of the cursor's line a condition, a hit count or a log message |
| F10 | `debug-step-over` | Steps over |
| F11 | `debug-step-into` | Steps into |
| Shift+F11 | `debug-step-out` | Steps out |

In the debugger panel:

| Key | What it does |
| --- | --- |
| Up, Down | Chooses a row |
| Right | Opens a variable to show its members |
| Left | Closes a variable, or goes to its parent |
| Enter | On a session, a thread or a frame: shows it. On a variable: opens or closes it. On a breakpoint: goes to its line. On the Watches heading: adds a watch |
| Backspace, Delete | Removes the watch or breakpoint of the row |

In the debug console, Enter evaluates the line the cursor is on. On the last line, Up and Down
go through what was evaluated before (the `debug-history` context of the keymap).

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
| `debug-edit-breakpoint` | Shift+F9 | Run > Edit Breakpoint…; editor menu; panel menu on a breakpoint | Sets the condition, hit count or log message of the breakpoint of the cursor's line (or of the one selected in the panel), adding the breakpoint if there is none |
| `debug-add-logpoint` | | Run > Add Logpoint…; editor menu | Asks for the log message of the cursor's line's breakpoint |
| `debug-add-function-breakpoint` | | Run > Add Function Breakpoint…; panel menu | Asks for the name of a function to break on |
| `debug-break-on-value-change` | | Run > Break When Value Changes; panel menu on a variable | Stops the program when the selected variable is written |
| `debug-set-value` | | Run > Set Value…; panel menu on a variable | Gives the selected variable a new value |
| `debug-disassembly` | | Run > Show Disassembly; panel menu | Shows the instructions at every stop, or only for frames without a file again |
| `debug-instruction-steps` | | Run > Step by Instruction | Makes the steps go one instruction at a time, or one line again |
| `debug-clear-breakpoints` | | Run > Clear All Breakpoints; panel menu | Removes every breakpoint, also those on functions and data |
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
| `debug-history-previous` | Up, on the console's last line | | The expression evaluated before the one shown |
| `debug-history-next` | Down, on the console's last line | | The expression evaluated after the one shown, then an empty line |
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

A breakpoint can do more than stop. Edit Breakpoint… (Shift+F9, or the context menu of the
text or of the breakpoint in the panel) first asks which setting, showing the current value of
each, then its text; an empty text removes that setting:

| Setting | What it is | Example |
| --- | --- | --- |
| Condition | An expression in the program's language: the program stops only when it is true | `count > 10` |
| Hit Count | Which hit stops, as the adapter reads it | `3`, `>= 5`, `% 2` (lldb-dap and debugpy take a number of hits to ignore, gdb a number) |
| Log Message | Text written in the console instead of stopping; each `{expression}` is replaced by its value | `count is {count}` |

Add Logpoint… asks for the log message at once. A breakpoint with a condition or a hit count has
a bar across its dot; one with a log message is a square. The panel shows the setting after
the line. When the adapter does not take a setting (its `supportsConditionalBreakpoints`,
`supportsHitConditionalBreakpoints` or `supportsLogPoints` is false), the breakpoint is sent
without it and the console says so once per run.

**On a function.** Add Function Breakpoint… asks for a name, which the adapter reads in its own
way (`main`, `Point::norm`, `module.function`). The program stops when the function is entered.
These are listed under Breakpoints as `name()`, drawn as a ring while the adapter could not
place them.

**On data.** While the program is stopped, Break When Value Changes on a variable of the panel
asks the adapter whether it can watch it (`dataBreakpointInfo`); the program then stops when it
is written. The status bar says what is watched, or why it cannot be. These last as long as the
run.

Breakpoints with their settings, breakpoints on functions and watches are kept per project in
the `debug/` folder of the configuration folder, and come back when you open the project again.

### The debugger panel

At the top of the panel are six buttons: Start (Continue while stopped), Pause, Over, Into, Out
and Stop. Below them is a line saying what the run is doing, then these sections:

- **Sessions**, only when there are several (see [Child sessions](#child-sessions)). The one
  shown is marked; choose another to show its threads, stack and variables.
- **Threads**, only when the program is stopped and has more than one thread.
- **Call stack**, while stopped. Choose a frame to show its file and line, and its variables.
- **Variables**, while stopped: the variables of the chosen frame, as a tree. A variable you
  opened stays open across steps, with the new values.
- **Disassembly**, while stopped, for a frame without a source file, or at every stop after Show
  Disassembly: the instructions around where the frame stands (24 before, 40 from it), with
  their addresses and the symbol they start, the current one marked. The heading says when the
  steps go by instruction.
- **Watches**: expressions evaluated at each stop, in the chosen frame. Add one with Run > Add
  Watch…, the panel's context menu, or by clicking "none: click here to add one".
- **Breakpoints**: each breakpoint by file and line with its setting, then those on functions and
  on data.

Right-click in the panel for Remove (on a watch or a breakpoint), Edit Breakpoint… (on a
breakpoint), Add Watch…, Add Function Breakpoint…, Clear All Breakpoints, Show Disassembly,
Debug Console and Edit Debug Configurations. A right click on a variable opens a shorter menu:
Set Value…, Break When Value Changes, View as Table, Add Watch… and Debug Console.

**Changing a variable.** Set Value… opens a field holding the variable's value; type the new one
in the program's language and press Enter. The adapter (`setVariable`) answers with the value as
it now reads, shown in the panel and in the status bar; the watches are evaluated again. When it
refuses, the status bar says why and nothing changes.

**Values under the pointer.** While the program is stopped, rest the pointer on a name in a file
and a box shows its value, asked in the adapter's `hover` context when it has one
(`supportsEvaluateForHovers`), else as a watch. A member is asked for with the names it is
reached through: `point.x`, `node->next`. Hover (`hover`, from the keyboard) asks about the name
at the cursor. While a program is stopped, this replaces the language server's hover.

**Stepping by instruction.** Step by Instruction makes Over, Into and Out go one instruction at a
time, where the adapter can (`supportsSteppingGranularity`); with Show Disassembly the current
instruction is marked after each step.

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

Up and Down on the last line bring back the expressions evaluated before, the last first, as at
a shell's prompt; Down past the newest leaves the line empty. The console remembers 100
expressions, while the editor runs. Elsewhere in the console Up and Down move the cursor.

When the adapter asks to run the program in a terminal (`runInTerminal`), it runs in a terminal
tab of the bottom panel (see [terminal-and-tasks.md](terminal-and-tasks.md)).

### Child sessions

An adapter may ask for a session of its own for a child process or a worker (`startDebugging`,
as `debugpy` does for subprocesses and `js-debug` for workers). Wye starts another instance of
the same adapter with the configuration it gives, with the same breakpoints and watches, which
follow those of the first. Up to 8 can run at once. The panel then lists the sessions; the one
that stopped last is shown, and another can be chosen. The buttons, steps and the console act on
the session shown. When a session ends it leaves the list; stopping the first stops them all.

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
- Conditions, hit counts, logpoints, breakpoints on functions and on data, changing variables,
  values under the pointer, the disassembly, stepping by instruction, child sessions and the
  console's history are machine-tested against the scripted adapter only (`tests/fake_dap.c`),
  not yet against `lldb-dap`, `gdb` or `debugpy`.
- Exceptions stop where the adapter's defaults say: their filters cannot be chosen.
- A breakpoint on a function has no condition or hit count from the interface (the protocol
  allows them); a breakpoint on data always watches writes, not reads.
- The disassembly is a list in the panel, not a view that scrolls through memory; breakpoints
  cannot be set on instructions. Sources the adapter would have to send are not shown.
- View as Table asks in Python, so it shows a table only for a Python program; the command is
  not greyed out for another debugger, which answers with an error. It is machine-tested
  against the scripted adapter only, and was run once by hand with a real debugpy.
- One run at a time, with up to 8 child sessions. A child is started with the same adapter
  command as the first session; an adapter that wants it to connect to a port it gives
  (`debugServer`) is not followed.
- Breakpoints do not follow a file that is renamed.
- The console's history is not kept when the editor closes, and it has no completion. It is a
  plain document: it can be edited, and undo there undoes output too.
