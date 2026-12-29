# Background work

What Wye does away from the main thread, who owns it, and what becomes of it when a file, a
window or a project is closed. This page is for whoever changes the code; nothing here is a
setting.

## The main thread and the pool

One thread, the main one, owns every window, every project (`App`) and every document. It is
the only thread that reads or changes them. Work that would hold a frame up goes to the thread
pool (`base/pool.h`): one pool for the whole process, shared by the projects that are open, with
as many workers as the machine has cores, less one.

| Rule | Why |
| --- | --- |
| A job gets what it needs when it is submitted: an immutable `BufferSnapshot`, copies of paths and settings, an arena of its own | The buffer, the project and the window may change, or be gone, while the job runs |
| A job never touches an `App`, a window or a live buffer | They belong to the main thread |
| A result comes back with `pool_post_main`: a function the main thread runs from its loop (`pool_run_main`) | Only there is it safe to change what is shown |
| The job owns its arena and frees it in that function, after the result was taken | One owner at a time: the worker, then the main thread |

A result that arrives late is checked before it is used: against the buffer's edit count for
what was computed from a snapshot, against a serial number for a write that a newer one
replaced (the unsaved texts of [hot exit](hot-exit.md)), against a flag for a part of the
project that is closing (git, the debugger).

## What else runs beside the main thread

| What | Where | Owned by | How it ends |
| --- | --- | --- | --- |
| Child processes: language servers, debug adapters, terminals and tasks, kernels, git, `kubectl`, `llama-server`, `whisper-server`, a browser | `platform/process.h`, `platform/pty.h`, `net/spawn.h` | The module that started it, in the project's state | `process_stop`: its input is closed, it is given a moment to leave, then it and what it started are ended |
| The reader and writer of a pipe or a socket | `platform/channel.h` | The process or connection it belongs to | With it |
| The file watcher | `platform/watch.c` | The project | `watch_stop`, first thing when a project closes |
| A file read in the background | `text/document.h` (`DocLoad`) | The document and the job, freed by whichever lets it go last | Stopped at its next chunk when the tab is closed |
| The relay of a session hosted here, the control socket, the small HTTP server | `collab/relay.c`, `net/control.c`, `net/http_serve.c` | The session, the window, the feature that opened it | Stopped when their owner is freed |
| A screen recording's encoder | `record/writer.c` | The recording | The file is finished and the thread joined when the recording stops, or the project closes |
| Queries of a data source | `db/db.c` | The connection | Ended when the connection is closed |
| The connection to a screen reader on Linux | `a11y/atspi_bridge.c` | The process | With the process |

## Closing

Closing the last window of a project, opening another folder in it, and quitting all shut the
project down the same way (`app_shutdown_workspace`); the first and the last then free it
(`wye_close_app`):

1. The unsaved texts are written and the session is saved.
2. The watcher stops. A project search and a walk for the sizes of the tree are told to stop;
   git is told the project is closing, so the answers still on their way change nothing.
3. The main thread waits until the pool is idle, and runs the results that were waiting. A job
   that had started is finished, not interrupted.
4. Each part lets go of what it owns, in an order that keeps what the others still point
   into: models and agents, the session shared with other people, the debugger, kernels, then
   the tabs, then what the tabs used.
5. Before a project's memory is freed the pool is waited for once more, since a job or a
   result that names the project may have been started by step 4.

## Tests

A test settles after every command, and what it waits for is this page seen from outside: no
job on the pool, no result waiting for the main thread, no scan, no file loading, no child
that a feature is still starting (see [Application tests](testing.md#settling)). A new kind of
background work that a test can start gets a line in `app_pending` (`src/app/script.c`), or
tests of it pass or fail by how fast the machine is.

## Limits

- A job is not cancelled when its project closes: step 3 waits for it. The jobs of the pool
  work on this machine's files and end by themselves, with two exceptions that can keep a
  window from closing for as long as the network takes to give up: the fetch of a pull
  request's commits (`git fetch`, see [Hosting services](hosting.md)) and the requests to a
  hosting service that are under way. Pull, push and fetch from the git panel run in a
  terminal, which is ended at once.
- The pool is one for the process: a long job of one project delays the jobs of the others
  when every worker is taken.
- Nothing measures how long closing takes, and no test closes a project while a job that
  waits on the network runs.
