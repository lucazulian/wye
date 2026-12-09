# Data sources

How to bring a DataGrip-like database tool into Wye: connections to data sources chosen by name
(PostgreSQL first), a side panel to explore them in place of the files, a grid to read tables and
results, and a console to run SQL. This file holds the analysis, the decisions still open, and the
[prompt](#implementation-prompt) to hand to a coding agent. It is implemented: what was built,
how it was checked and what it does not do are in
[phase-14-data-sources.md](phase-14-data-sources.md). The decisions below say what was chosen.

Written on 2026-12-08, against the tree of that day. What is said of DataGrip comes from its
documented behaviour, not from a fresh reading of its manual.

## Summary

- **A new side panel, Database**, beside Files, Git, Agent...: the data sources by name, each one
  a tree of databases, schemas, tables, views, functions, and inside a table its columns, keys and
  indexes. Loaded lazily, as nodes open.
- **A new kind of tab, the grid**: a table or a query result as a virtual grid, a page of 500 rows
  at a time, with DataGrip's WHERE and ORDER BY fields above it, column widths, copy as
  TSV/CSV/JSON/INSERT, and a value viewer for long text and JSON.
- **A query console** per data source: an ordinary text tab in SQL, where Cmd+Enter runs the
  statement under the cursor and the results open as grids in the bottom dock.
- **The PostgreSQL protocol is written by hand**, like the LSP and DAP clients: startup, SCRAM-SHA-256,
  simple and extended queries, paging through a portal, cancel. It is headless and fuzzed.
- **TLS comes from OpenSSL 3**, the one new dependency, used only in `src/platform/tls.{c,h}`.
  Wye had no TLS in the process (HTTPS goes through `curl`), and real servers require it. Decided
  on 2026-12-08; the ground rules of [PROMPT.md](PROMPT.md) say so. See
  [Decisions](#decisions-open-and-taken).
- **Passwords are never written anywhere.** A data source names a 1Password reference
  (`op://Vault/Item/field`, read with `op read` when connecting), an environment variable, or
  `~/.pgpass`; otherwise Wye asks and keeps it in memory for the session.
- **Safe by default**: data sources are read-only unless said otherwise, production ones are
  coloured, and statements that change data ask first.

## What DataGrip does

What is worth taking:

- **Database Explorer.** A tree of data sources, then databases, schemas, and object kinds
  (tables, views, materialized views, functions, sequences), then columns with their type, keys,
  indexes, foreign keys. A filter field; a green dot on connected sources; refresh per node.
- **Data sources by name**, each with a driver, host, database, user, and options: read-only,
  colour (production in red, shown on every tab of that source), schemas to introspect.
- **Data editor.** Opening a table shows a grid of the first page (500 rows by default), with a
  toolbar: page navigation, row count on demand, refresh, and two text fields, `WHERE` and
  `ORDER BY`, that rewrite the query. Clicking a header sorts. A value viewer opens long text,
  JSON and binary. Copy in several formats.
- **Query consoles** attached to a data source and schema. Ctrl/Cmd+Enter runs the statement at
  the cursor, or the selection. Results go to a panel below, one tab per result, plus an output
  tab with notices, timings and row counts. A running query can be cancelled.
- **Safety.** Read-only sources; a confirmation before statements that modify data on sources
  marked as production; a warning on `UPDATE` or `DELETE` without `WHERE`.
- **Completion** of tables and columns from the introspected schema.

What is not worth taking now: cell editing with submit, diagrams, schema compare and migrations,
import/export wizards, explain-plan visualization, the many drivers.

## What Wye has and lacks

Has:

- **Side docks** (`SidePanel` in `src/app/app.h`, `panel_positions` in the settings): adding
  `SIDE_DATABASE` gives a panel with a tab in the dock, a button in the status bar, and a place
  chosen by the user.
- **Panes and tabs** with a `TabKind`; a new `TAB_GRID` can live in editor panes and in the
  bottom dock beside the terminals.
- **A model for headless clients polled by the main thread**: `src/language/lsp.c` and
  `src/debug/` over `src/platform/channel.h`; the front ends in `src/app/assist.c` and
  `src/app/debug.c`.
- **Sockets** (`src/platform/socket.c`), **SHA-256** (`src/base/sha256.c`), and **HMAC-SHA-256,
  HKDF, random bytes and wiping** (`src/collab/crypto.c`), which SCRAM-SHA-256 needs (with
  PBKDF2, a loop of HMAC).
- **Pickers, context menus, named actions and the menu bar** (`src/app/menus.c`), the file tree to
  copy for keyboard navigation, the agent panel's flat controls, and the debugger's variable tree.
- **A secrets policy**: keys come from the environment, with `op run` documented in
  `docs/phase-12-ai.md`; nothing secret is written to the settings.
- **Fakes for tests**: `tests/fake_lsp.c`, `fake_dap.c`, `fake_acp.c`, `fake_model.c`.

Lacks:

- **TLS in the process.** `src/ai/http.c` and `src/language/install.c` run `curl` for HTTPS. The
  PostgreSQL protocol negotiates TLS inside its own connection (`SSLRequest`), so a helper
  process does not fit well.
- **A SQL grammar** and SQL queries for colours, folds and outline.
- **A table widget.** Everything drawn so far is text rows; a grid with column widths, horizontal
  scrolling and cell selection is new.
- **A password field** (an input whose text is not shown and not kept in history).

## Design

### Modules

- `src/db/` is headless and never links graphics, like `src/language`. It uses `base` and
  `platform` only.
  - `pg_proto.{c,h}`: the wire protocol as pure functions: messages built into buffers, a parser
    fed bytes that returns events. Fuzzed.
  - `pg.{c,h}`: one connection, as a state machine over a socket (and TLS).
  - `db.{c,h}`: the connections of the window, each on its own thread through a `Channel`;
    `db_poll` once per loop, like `lsp_poll`.
  - `catalog.{c,h}`: introspection queries and their results.
  - `sources.{c,h}`: the settings of data sources, and resolving passwords.
- `src/app/database.c`: the side panel. `src/app/grid.c`: the grid tab. `src/app/console.c`:
  consoles and their results.
- `src/platform/tls.{c,h}`: TLS behind a small interface, the only file that includes OpenSSL.

### Layout

```
┌ Database ──────────────── + ⟳ ┐┌ users · public@sibill-dev ─────────────────────────────────────┐
│ ▾ ● sibill-dev   pg 16       ││ ⟳  ◀ 1–500 of ~12.4k ▶   WHERE status = 'active'   ORDER BY id │
│   ▾ sibill                   │├────┬──────────────┬──────────────────┬──────────────────────────┤
│     ▾ public                 ││  # │ id         ⚿ │ email            │ created_at               │
│       ▾ tables          42   ││  1 │ 0b1f…        │ anna@example.com │ 2026-11-02 09:14:03+01   │
│         ▸ companies          ││  2 │ 1c77…        │ NULL             │ 2026-11-02 09:15:40+01   │
│         ▾ users              ││ …                                                              │
│             id     uuid  ⚿   │└────────────────────────────────────────────────────────────────┘
│             email  text      │┌ console · sibill-dev ──────────────────────────────────────────┐
│           ▸ keys 2           ││ SELECT count(*) FROM users WHERE status = 'active';            │
│           ▸ indexes 3        │└────────────────────────────────────────────────────────────────┘
│       ▸ views 5              │┌ Result 1 │ Output ──────────────────────────────────── (dock) ─┐
│ ▸ ○ sibill-prod   PROD       ││ count │ 9 812                          1 row · 14 ms           │
└──────────────────────────────┘└────────────────────────────────────────────────────────────────┘
```

- A source's colour is a stripe at the left of its row and at the top of its tabs. A source marked
  `production` is red unless another colour is given, and its tabs say `PROD`.
- Opening a table (double click, Enter) opens a grid tab in the active pane. Running a console
  statement opens or reuses a result tab in the bottom dock; a pin keeps it from being reused.

### Settings and secrets

```jsonc
"data_sources": {
    "sibill-dev": {
        "driver": "postgres",
        "host": "localhost",
        "port": 5432,
        "database": "sibill",
        "user": "readonly",
        "password": "op://Company/Postgres dev/password",
        "sslmode": "verify-full",
        "read_only": true,
        "color": "green",
        "schemas": ["public"]
    },
    "sibill-prod": {
        "driver": "postgres",
        "host": "db.internal.example.com",
        "database": "sibill",
        "user": "readonly",
        "password": "op://Company/Postgres prod/password",
        "production": true
    }
}
```

- In the user's settings; also in `.wye/data_sources.json` of a project, read only when the
  folder is trusted, with the same rules.
- `password` may be: an `op://Vault/Item/field` reference, resolved by running `op read` (argv,
  not a shell; the value comes back on a pipe and never through the command line or the
  environment of another process); `$NAME`, read from Wye's environment (so `op run` works too);
  or absent, in which case `~/.pgpass` is read, and then Wye asks in a password field. A literal
  password in the settings is refused with a message saying how to use a reference.
- The password lives only until authentication is done, then it is wiped. It is never written to
  a log, the history, the crash report, a collaboration session or an agent. (As built: this
  holds for passwords from references; one typed into the password field is kept in memory for
  its source until it is disconnected or Wye quits, as the summary above says, so that a
  console's own connection does not ask again.)
- `read_only` defaults to true. It is enforced by the server (`default_transaction_read_only=on`
  in the startup options) and by Wye (statements that write are refused before being sent).

### Protocol

- Version 3.0. `SSLRequest` first unless `sslmode` is `disable`; then `StartupMessage` with
  `user`, `database`, `application_name=Wye`, `client_encoding=UTF8`, `DateStyle=ISO`, and the
  read-only option.
- Authentication: SCRAM-SHA-256 (RFC 5802, RFC 7677), MD5, and cleartext only over TLS. No
  channel binding at first (SCRAM-SHA-256-PLUS later).
- `BackendKeyData` is kept for `CancelRequest`, sent on a new connection (TLS too when used).
- Queries use the extended protocol (`Parse`, `Bind`, `Describe`, `Execute`, `Sync`), text
  format for results, parameters for every value the catalog queries need. Several statements in
  one run go through the simple protocol.
- `ErrorResponse` and `NoticeResponse` keep their fields: severity, SQLSTATE, message, detail,
  hint, position. A position is marked in the console.
- Every length from the server is bounded (a message at most 1 GB is the protocol's limit; Wye
  caps a row at 64 MB and a result in memory at a setting, 256 MB by default).

### Paging

- **Console results:** `Execute` with a row limit of 500 and `Flush` instead of `Sync`, so the
  portal stays open; scrolling near the end asks for the next 500. The portal is closed (and the
  implicit transaction ended) by the next statement, by "Fetch all", or after 60 s without
  fetching, since an open transaction holds locks and a snapshot.
- **Table grids:** a query of their own per page, with keyset paging when the table has a
  primary key (`WHERE (pk) > (last) ORDER BY pk LIMIT 500`) and `OFFSET` otherwise. Nothing stays
  open between pages.
- The row count is `SELECT count(*)`, run only when asked; until then the estimate from
  `pg_class.reltuples` is shown with `~`.

### Introspection

Run with parameters, lazily, and cached per connection until refreshed:

```sql
-- databases
SELECT datname FROM pg_database WHERE NOT datistemplate AND datallowconn ORDER BY 1;
-- schemas (system ones only when asked)
SELECT oid, nspname FROM pg_namespace
WHERE nspname NOT LIKE 'pg\_%' AND nspname <> 'information_schema' ORDER BY 2;
-- tables, views, materialized views, foreign and partitioned tables, sequences
SELECT c.oid, c.relname, c.relkind, c.reltuples, obj_description(c.oid, 'pg_class')
FROM pg_class c WHERE c.relnamespace = $1 AND c.relkind IN ('r','p','v','m','f','S') ORDER BY 2;
-- columns
SELECT a.attnum, a.attname, format_type(a.atttypid, a.atttypmod), a.attnotnull,
       pg_get_expr(d.adbin, d.adrelid), col_description(a.attrelid, a.attnum)
FROM pg_attribute a LEFT JOIN pg_attrdef d ON d.adrelid = a.attrelid AND d.adnum = a.attnum
WHERE a.attrelid = $1 AND a.attnum > 0 AND NOT a.attisdropped ORDER BY a.attnum;
-- keys and checks
SELECT conname, contype, pg_get_constraintdef(oid), conkey, confrelid::regclass::text
FROM pg_constraint WHERE conrelid = $1 ORDER BY conname;
-- indexes
SELECT i.relname, pg_get_indexdef(x.indexrelid), x.indisunique, x.indisprimary
FROM pg_index x JOIN pg_class i ON i.oid = x.indexrelid WHERE x.indrelid = $1 ORDER BY 1;
-- functions
SELECT p.oid, p.proname, pg_get_function_identity_arguments(p.oid), p.prokind
FROM pg_proc p WHERE p.pronamespace = $1 ORDER BY 2, 3;
```

DDL is shown read-only in a text tab: `pg_get_viewdef` for views, `pg_get_functiondef` for
functions, and for tables a `CREATE TABLE` assembled from the columns, constraints and indexes.
Identifiers are always quoted by Wye (doubling `"`), never pasted into SQL as they are.

### Safety

- Before sending, the console finds the kind of each statement with a small tokenizer (comments,
  quotes and dollar quotes skipped): `SELECT`, `SHOW`, `EXPLAIN` (without `ANALYZE`), `VALUES`,
  `TABLE`, `WITH` that only selects are reads; everything else writes.
- On a read-only source a write is refused, saying which setting allows it.
- On a writable source, `DROP`, `TRUNCATE`, `ALTER`, and `UPDATE` or `DELETE` without `WHERE`
  always ask; on a production source every write asks, with the source's name in the question.
- Nothing runs by itself: opening a console, a file, or a grid never executes user SQL.
- Data sources are local to the window: never shared with collaboration guests, never given to
  agents (a read-only tool for agents may come later, as its own decision).

## Decisions, open and taken

1. **TLS: taken on 2026-12-08, option A.** OpenSSL 3 is the one new dependency, isolated in
   `src/platform/tls.{c,h}`, with certificates checked against the system's roots (and a
   `sslrootcert` file when given). The ground rules of `docs/PROMPT.md` now allow it, for TLS
   only.
   - How it is found: `find_package(OpenSSL 3 REQUIRED)` in CMake; on macOS from Homebrew
     (`brew install openssl@3`, its prefix given to CMake as for the other Homebrew libraries);
     on Linux the distribution's package (`libssl-dev`, `openssl-devel`). The README and CI
     install it like FreeType.
   - On macOS OpenSSL does not read the Keychain: the system's roots come from Homebrew's
     `ca-certificates` bundle, which follows the Mozilla list. A company CA that only lives in the
     Keychain must be given as `sslrootcert`; say so in the phase document.
   - Rejected: two system back ends (Network.framework on macOS and OpenSSL on Linux: twice the
     code); libpq (a second dependency, its own connection model, less control over paging and
     cancel); TLS by hand (too large and too risky).
2. **SQL grammar: taken, `tree-sitter-sql`** (v0.3.13 as its authors publish it, 47 MB of
   generated C). It is the largest grammar after Lean; the build time it adds was accepted. It
   does not parse PL/pgSQL bodies.
3. **Where results go: taken, the bottom dock**, one grid per result set beside an Output tab,
   the last unpinned result tab of the console reused.
4. **Project-level data sources: taken.** `.wye/data_sources.json` is read, and its sources
   connect only in a trusted folder; the person's own of the same name win.
5. **Risk: open transactions.** Tested against PostgreSQL 18.6 by `make pg`: a waiting portal
   holds a transaction, and 60 s after the last fetch it is closed and the session is idle with
   no transaction. The next statement of a console closes it too (unit tests).
6. **Risk: huge cells and results.** Done as written: `max_result_mb` per result (256 MB by
   default), cells cut when drawn, whole in the value viewer, pages fetched on demand.
7. **Typed passwords: taken, kept in memory per source** until it is disconnected or Wye quits
   (DataGrip's "until restart"), never on disk. A keychain reference (`keychain:` through
   `security` on macOS and `secret-tool` on Linux) would be the way to keep one across restarts;
   not built.

## Implementation prompt

Everything below is meant to be given to a coding agent as it is.

---

Add data sources to Wye, a code editor in C11: connections to PostgreSQL chosen by name, a
Database side panel to explore them, a grid for tables and results, and SQL consoles. Read first:
the ground rules of `docs/PROMPT.md`, the sections above in this file, `docs/phase-6-lsp.md`,
`docs/phase-10-debugger.md`, `docs/phase-12-ai.md`, and the headers `src/platform/socket.h`,
`src/platform/channel.h`, `src/collab/crypto.h` and `src/app/app.h`. `src/language/lsp.c` with
`src/app/assist.c`, and `src/debug/` with `src/app/debug.c`, are the models for a headless client
polled by the main thread and for its front end. The file tree in `src/app/workspace.c` and
`src/app/panels.c` is the model for a keyboard-driven tree.

**Decision already taken:** TLS comes from OpenSSL 3, used only in `src/platform/tls.{c,h}`, as
described in "Decisions, open and taken" and allowed by the ground rules of `docs/PROMPT.md`. No
other file includes OpenSSL's headers, and nothing but TLS is taken from it: SCRAM's hashes stay
Wye's own.

**Rules**

- `src/db/` is headless and never links graphics; it is tested without a window.
- The main thread never blocks, and a frame stays under 8 ms with a grid of 100 columns and
  10,000 rows loaded. Connecting, running, cancelling and closing do not wait.
- Passwords follow "Settings and secrets" above: references, environment, `.pgpass`, or a
  password field; never written, never logged, wiped after use. A literal password in the
  settings is an error with a helpful message.
- Read-only by default; the safety rules above are not optional.
- Every length read from the network is bounded. The protocol parser is fed one byte at a time in
  the tests and has a fuzz target.
- Every command is a named action, in the palette and in the menus (`src/app/menus.c`), and in the
  context menu of what it acts on.

Work in this order. Each step builds, passes `make test` and leaves the editor usable.

1. **Protocol** (`src/db/pg_proto.{c,h}`). Building `SSLRequest`, `StartupMessage`,
   `PasswordMessage`, the SASL messages, `Query`, `Parse`, `Bind`, `Describe`, `Execute`,
   `Flush`, `Sync`, `Close`, `CancelRequest`, `Terminate`. Parsing every backend message into
   events, including `RowDescription` (names, type OIDs, sizes), `DataRow`, `CommandComplete`,
   `PortalSuspended`, `ErrorResponse` and `NoticeResponse` with their fields,
   `ParameterStatus`, `BackendKeyData`, `ReadyForQuery`. SCRAM-SHA-256 with PBKDF2 over
   `hmac_sha256` (move the hash primitives the two modules share to `base` if needed), checked
   against RFC 7677's example; MD5. Add `fuzz/fuzz_pg.c`.

2. **TLS** (`src/platform/tls.{c,h}`, OpenSSL 3): find it in `CMakeLists.txt`, link it to
   `wye_os` only, and install it in the README and CI. Connect over an existing socket, read and
   write without blocking, certificate and host name checks; `sslmode` `disable`, `prefer`,
   `require`, `verify-ca`, `verify-full` with PostgreSQL's meanings; `sslrootcert` for a private
   CA. A test with a local CA and a server certificate made at test time checks every `sslmode`,
   a wrong host name and an expired certificate.

3. **Connections** (`src/db/pg.{c,h}`, `src/db/db.{c,h}`). A connection is a state machine on its
   own thread; the main thread sends requests (connect, run, fetch more, cancel, close) and polls
   events through a `Channel`. Results arrive as immutable pages of rows in their own arenas.
   Paging, portal closing and the memory cap follow "Paging" above. `CancelRequest` on a second
   connection. A dropped connection is reported once and reconnected on the next request.

4. **Sources and secrets** (`src/db/sources.{c,h}`). The `data_sources` settings, reloaded like
   the others; the project file for trusted folders; the password rules; `.pgpass` (with its
   permission check); the password field in `src/app` (text not drawn, not kept in history).

5. **Catalog** (`src/db/catalog.{c,h}`): the introspection queries above, lazily per node, cached
   until refreshed, with quoting of identifiers. DDL for tables, views and functions.

6. **Database panel** (`src/app/database.c`): `SIDE_DATABASE`, its icon (`icons/ui_database.svg`)
   and its place in `panel_positions`. The tree of "Layout" above with icons per kind, the
   connected dot, colours and `PROD`; filter field; keyboard navigation like the file tree; a
   toolbar with **+** (new data source: opens the settings at a template) and refresh. Context
   menus: Connect, Disconnect, Refresh, New Query Console, Open Table, Show DDL, Copy Name, Copy
   Qualified Name, Properties. Errors of a source appear on its row and in its tooltip.

7. **Grid** (`src/app/grid.c`, `TAB_GRID`). Virtual drawing of only what is visible; sticky header
   with name, type on hover and a key mark; row numbers; column widths from the first page,
   resizable by dragging; horizontal and vertical scrolling; NULL drawn dim; numbers aligned
   right; long values cut with `…`. Selection of cells, rows and columns; copy as TSV, CSV, JSON
   and `INSERT`. The value viewer (a read-only text tab; JSON pretty printed). For tables: the
   toolbar with refresh, pages, count on demand, and the `WHERE` and `ORDER BY` fields; sorting
   by clicking a header. Grids work in editor panes and in the bottom dock.

8. **Consoles** (`src/app/console.c`). A text tab in SQL bound to a data source and a schema, shown
   in its tab and in the status bar, changed with a picker. Cmd+Enter (Ctrl+Enter elsewhere) runs
   the statement at the cursor or the selection; statements are split by the tokenizer (quotes,
   dollar quotes, comments). Results open in the bottom dock, one grid per result set, plus an
   Output tab with notices, timings and row counts; a pin keeps a result. Errors mark their
   position. Stop cancels. A history of statements per source, searchable from a picker.

9. **SQL language**: the grammar as decided, with queries for colours, folds, indents and outline
   under `queries/sql/`, files `.sql` and `.psql`; completion of schemas, tables and columns from
   the catalog, offered in the existing completion menu.

10. **Safety**: the statement kinds and the rules of "Safety" above, with the questions asked
    through `app_ask`, and tests for each case, including statements hidden behind comments,
    dollar quotes and `WITH`.

11. **SSH tunnels** (optional, last): `"ssh": {"host", "user", "port"}` starts `ssh -N -L` on a
    free local port, with the user's own SSH configuration and agent; Wye connects through it.

12. **Checks.**
    - `tests/fake_pg.c`, a PostgreSQL server with scripted answers: authentication (SCRAM, MD5,
      wrong password), rows in several pages, an error with a position, notices, a slow query to
      cancel, a connection closed half way. Unit tests with it, and `make smoke-db` that drives
      the panel, a grid and a console through a hidden-window script like the other smokes.
    - `make pg`, not in CI: against a real local PostgreSQL (Docker or Homebrew), load a sample
      schema with 500 tables and a table of 1,000,000 rows, and check browsing, paging, cancel,
      read-only refusal and TLS with `verify-full` on a local CA.
    - Fuzz targets for the protocol parser and the statement tokenizer.

13. **Document.** Write `docs/phase-14-data-sources.md` like the other phase documents, add the
    settings to `docs/settings.example.jsonc`, and update the README.

**Not now:** editing cells and submitting changes (keep the grid's model ready for a change set
turned into `UPDATE`s by primary key, previewed before commit), manual transaction mode, other
drivers (SQLite would be the next and easiest), diagrams, schema compare, import and export
files, explain plans, `LISTEN`/`NOTIFY`, SCRAM-SHA-256-PLUS, client certificates, GSSAPI, data
sources in collaboration sessions, tools for agents. Keep the interfaces open to them; write no
code for them.

**Done when**

- A local PostgreSQL with SCRAM over TLS `verify-full` connects with the password coming from
  `op://...`, and the password is found in no file, log, process list or core dump.
- The schema of a database with 500 tables opens without a frame over 8 ms.
- A table of 1,000,000 rows shows its first page within 300 ms on a local server, and scrolling
  through ten pages stays smooth.
- `SELECT pg_sleep(30)` stops within 1 s of Stop, and the connection stays usable.
- An `UPDATE` on a read-only source is refused with a message naming the setting; a `DELETE`
  without `WHERE` on a writable one asks first.
- No transaction stays open more than 60 s after the last fetch.
- `make test`, `make smoke`, `make smoke-db` and `make pg` pass.

---

## Sources

- PostgreSQL documentation, chapter "Frontend/Backend Protocol" (message formats, SSL session
  encryption, SASL authentication, cancelling requests) and "The Password File"; `libpq`'s
  `sslmode` table. postgresql.org/docs/current/protocol.html.
- RFC 5802 (SCRAM), RFC 7677 (SCRAM-SHA-256), RFC 8018 (PBKDF2), RFC 2104 (HMAC).
- DataGrip: Database Explorer, data sources and their options (read-only, colour), the data
  editor (paging, WHERE and ORDER BY filters), query consoles and the Services tool window, as
  documented on jetbrains.com/help/datagrip. Not re-read for this file.
- tree-sitter-sql: github.com/DerekStride/tree-sitter-sql.
