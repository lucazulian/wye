# Phase 10: debugger

A client of the Debug Adapter Protocol: breakpoints that move with the text, launch
configurations, a panel with the call stack, the variables and the watches, stepping, and a
console.

**Exit criterion** (from [PROMPT.md](PROMPT.md)): a Wye crash is investigated with Wye's own
debugger. **Possible, shown by machine on a stand-in, not yet practised on a real bug**:
`make dap` runs a real `lldb-dap` three times. The client alone, on a small program that writes
through NULL: breakpoint, stack with source lines, variables and their members, a watch, an
expression, a step, then the crash, stopped at its line with the stack that led to it. The
client alone, on Wye's own unit tests: a breakpoint in `src/text/rope.c`, reached from a test.
And the editor itself, hidden and scripted, running the crashing program: it stops on the
crash, shows the file at the line, and the caller's frame is chosen from the panel. What no
machine did: Wye has not crashed, so no crash of Wye itself was looked at; the day it does, a
person has to do it.

## Using it

| Keys | Action |
| --- | --- |
| F5 | Start debugging; when stopped, continue |
| Shift+F5 | Stop |
| F9, or a click beside the line number | Toggle a breakpoint |
| F10, F11, Shift+F11 | Step over, into, out |
| Up, Down, Left, Right, Enter, Backspace | In the panel: choose a row, close or open a variable, go to a frame or a breakpoint, remove a watch or a breakpoint |
| Enter | In the console: evaluate the line |

The Run menu has all of these, with Pause, Restart, Run to Cursor, Add Watch…, Clear All
Breakpoints and Edit Debug Configurations; Debugger Panel is under View and on the bug in the
status bar, which is green while a program runs and yellow when it is stopped. The editor's
menu has Toggle Breakpoint and Run to Cursor. `debug-console` shows the console (the panel's
menu has it).

Configurations are in `.wye/debug.json` of the project (Edit Debug Configurations writes a
commented example) and in `debug.json` of the configuration folder:

```json
[
    { "label": "tests", "adapter": "lldb-dap", "program": "build/debug/wye_tests",
      "args": ["rope"], "cwd": ".", "env": {}, "stopOnEntry": false }
]
```

`adapter` is `lldb-dap` (found in PATH, in Xcode, or through `xcrun`), `gdb` (run as
`gdb --interpreter=dap`), `debugpy` (`python3 -m debugpy.adapter`), or anything else with its
own `"command": ["program", "arguments"]`. `request` is `launch` or `attach`. Relative
`program` and `cwd` start at the project's folder, `${workspaceFolder}` is replaced by it, and
every other member goes to the adapter as written. A project's configuration is a command line
written by somebody else: the first time, it is shown in the picker and runs when chosen there,
as tasks do. After that F5 starts the only configuration directly; with several it asks, the one
used last first. Restart never asks.

When the program stops, the file of the innermost frame that has one opens at its line, which
is tinted, with a pointer in the gutter. A breakpoint is a red dot, a ring when the adapter
could not place it. The console is a tab in the dock: what the program and the adapter write,
and on the last line what you type. With `lldb-dap` that line can be an expression or an lldb
command (`bt`, `register read`). Enter on an earlier line runs it again.

Breakpoints and watches are kept per project in `debug/` of the configuration folder.

## Design

- **`src/debug/dap.c`** is the client, without a window. One `DapSession` lives as long as the
  project: it keeps breakpoints and watches, and while an adapter runs, the threads, the frames
  and the variables as the rows of a tree. `dap_poll` drives everything from the main thread;
  the adapter is a child process behind a channel, like a language server, and the framing is
  phase 6's `rpc.c`. Unlike the language client it does not restart an adapter that dies: a
  debugging run that ended is over.
- **Breakpoints are Anchors** at the start of their line while the file is open, rows
  otherwise. Every poll compares the rows with what the adapter was told and sends the file's
  list again when they differ. Lines joined by a deletion leave one breakpoint. The app tells
  the session which buffers exist by looking at the open documents once per tick, so the
  session never holds a buffer that was freed.
- **A stop** asks for the threads and the stack, picks the innermost frame with a real file (a
  crash is often reported inside a system library; frames whose source the adapter made up are
  skipped), then its scopes, the members of the first scope, and the watches. Answers carry
  the epoch of the stop they were asked in: a late one about an earlier stop is dropped.
- **The variables tree** is one flat list in display order. Opening a row asks for its members
  and inserts them. The rows that were open are remembered by their path of names, so a step
  shows the same shape with new values.
- **The adapter is not trusted.** Lists are capped (200 frames, 1024 threads, 2000 members per
  row, 20000 rows), strings cut at 4 KB on a character boundary, a message over 32 MB or a
  header that makes no sense ends the run, and so do 16 messages that are not JSON. Requests it
  never answers are dropped after 4096. An adapter that does not leave within 2 s of being told
  to is killed, with what it started.
- **`runInTerminal`** runs the command in a terminal of the dock; other reverse requests are
  refused.
- **`src/app/debug.c`** is the rest: choosing a configuration, the panel, the marks in the
  gutter, the jump to the place, the console. The console is an ordinary document: output goes
  above the last line, which stays the person's.

Shared files changed, each by a few lines next to phase 10's own: `app.h` (actions and five
declarations), `workspace.c` (actions, default keys, the console's key context), `panels.c`
(the click in the gutter), `editor_view.c` (the marks of a row), `status_bar.c` (the bug's
color), `main.c` (function keys and two commands for scripts), `CMakeLists.txt`, `Makefile`.

## Verification

- `tests/test_dap.c` against `tests/fake_dap.c`, a scripted adapter run as a child process:
  the whole life of a session and a second run of the same session, the variables tree
  (members, a list of 3000 cut at 2000, what stays open across steps), breakpoints following
  edits and sent again while the program runs, run to a row, stop on entry, pause, a crash of
  the program, a crash of the adapter, garbage on its stream, a refused launch,
  `runInTerminal` with and without a terminal, the exact messages written, configurations.
- `fuzz/fuzz_dap.c`: arbitrary bytes as the adapter's stream; an adapter that answers every
  request with JSON made from the input, in shape or not, with lists past every limit; the
  configuration file and the file of kept breakpoints on any text. It checks the limits, that
  every string kept is valid UTF-8, and that everything the client writes is a well-formed
  message.
- `make smoke-debug`: the editor, hidden, with the scripted adapter. A breakpoint by key and one
  by a click in the gutter, start through the picker, the stop, a variable opened from the
  keyboard, a watch, a step, a line typed above a breakpoint (the adapter is told the new
  line, and the program stops there), two lines in the console, the end. The debugger's state
  is written to files at each point and compared.
- `make dap`: the real `lldb-dap`, as described at the top. It needs Xcode or LLVM 18.

## Limits

- Tried with `lldb-dap` only. `gdb` and `debugpy` are started the documented way but were not
  run here (neither is installed on this machine).
- No conditional breakpoints, hit counts, logpoints, function or data breakpoints; exceptions
  stop where the adapter's defaults say.
- Variables cannot be changed from the panel (the console can, with `lldb-dap`: `expr x = 5`;
  the panel shows the new value at the next stop). No hover over the text for a value.
- Frames without a source file are listed but cannot be shown: no disassembly, no sources the
  adapter would have to send.
- The stack is the first 200 frames; a row shows the first 2000 members.
- One run at a time. Child sessions (`startDebugging`) are refused.
- Breakpoints do not follow a file that is renamed.
- The console has no history keys and no completion; it is a plain document, so it can be
  edited, and undo there undoes output too.
- The panel's status line is cut when the sidebar is narrow; the status bar shows it whole for
  a few seconds at each stop.
- The adapter's stderr goes to `logs/debug-adapter.log` in the configuration folder, not to
  the console.
