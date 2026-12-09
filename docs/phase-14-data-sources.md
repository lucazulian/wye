# Phase 14: data sources

Connections to PostgreSQL chosen by name, a Database panel to explore them, a grid for tables
and results, and SQL consoles, after DataGrip. The protocol, the connections, the catalog, the
SQL tokenizer and the settings are headless, in `src/db`; TLS is `src/platform/tls.c`, the only
file that includes OpenSSL. What shows is in `src/app/database.c` (the panel, connections and
passwords), `src/app/grid.c` (the grid) and `src/app/console.c` (consoles, safety, completion).
The plan and the analysis are in [DATA_SOURCE_PROMPT.md](DATA_SOURCE_PROMPT.md).

**Exit criterion** (from [DATA_SOURCE_PROMPT.md](DATA_SOURCE_PROMPT.md#implementation-prompt)),
item by item:

| Item | State |
| --- | --- |
| SCRAM over TLS `verify-full` with the password from `op://...`, found in no file, log, process list or core dump | Shown by `make pg` against PostgreSQL 18.6 with the password from an environment variable (`"$NAME"`), not from 1Password: `op read` was only run as a stand-in script in the tests. The process list and the server's log were searched for the password; core dumps were not looked at. |
| The schema of 500 tables opens without a frame over 8 ms | The work of the main thread was measured by `make pg`: 0.4 ms for the 500 tables. The panel draws only the visible rows. The frame meter was not watched by a person on such a schema. |
| The first page of 1,000,000 rows within 300 ms, ten pages smoothly | `make pg`: 1.1 ms for the first page, ten more by key at 1.3 ms each at worst, a console's portal the same. Scrolling in the window was not timed. |
| `SELECT pg_sleep(30)` stops within 1 s of Stop, the connection usable | Met: 30 ms against PostgreSQL 18.6, and in `make smoke-db`. |
| `UPDATE` refused on a read-only source naming the setting; `DELETE` without `WHERE` asks | Met: `make smoke-db`. |
| No transaction open more than 60 s after the last fetch | Met: `make pg` reads `pg_stat_activity` before and 61 s after. |
| `make test`, `make smoke`, `make smoke-db`, `make pg` pass | See [Verification](#verification). |

## Using it

| Where | What |
| --- | --- |
| View > Database Panel, Cmd+Shift+J, the cylinder in the status bar | The panel |
| In the panel: Up, Down, Right, Left, Enter | Move, open, close; Enter on a source connects it, on a table opens it, on a function shows its DDL |
| In the panel: typing, Backspace, Escape | Filter every loaded node by name; Escape clears it, then leaves the panel |
| The panel's **+** | Opens the settings at a new data source, without a password |
| The panel's ring | Refresh the selected node, or everything |
| Right button on a source | Connect, Disconnect, Refresh, New Query Console, Copy Name, Properties, New Data Source… |
| Right button on an object | Open Table, Show DDL, New Query Console, Refresh, Copy Name, Copy Qualified Name, Properties |
| In a SQL file: Cmd+Enter (Ctrl+Enter) | Run the statement at the cursor, or the selection |
| Cmd+. in a SQL file or a grid | Stop: cancel what runs |
| Database > Choose Data Source…, or the source in the status bar | Bind the SQL file to a data source |
| Database > Choose Schema… | The console's `search_path` |
| Database > History… | The statements run on this source in this session, the newest first |
| Database > Output | The Output tab: what each statement did, notices, errors, timings |
| Ctrl+Space in a console | Completion of schemas, tables and columns |
| In a grid: arrows, Page Up, Page Down, Cmd+Up, Cmd+Down, Home, End | Move the current cell |
| Shift+arrows, a click with Shift, a drag | Extend the selection |
| A click on a row number, on a result's header | Select the row, the column |
| A click on a table's header | Sort by the column, again for descending, a third time for none |
| A drag on a header's right border | Resize the column |
| Cmd+C, Cmd+Shift+C | Copy as TSV, as CSV; JSON and `INSERT` are in the right button's menu |
| Enter, a double click | The value viewer (JSON pretty printed) |
| Cmd+R, Cmd+F | Refresh; the `WHERE` field (Tab to `ORDER BY`, Enter applies, Escape leaves) |
| The grid's toolbar | Refresh, the rows shown and the estimate, Count, Fetch all, Export…, `WHERE`, `ORDER BY` |
| Export Data… (right button, Database menu, the toolbar) | Every row of the table or result to a file: asks the format, then the path |
| Pin or Unpin Tab on a result | Keeps the result from being reused by the next one |

The menu bar has a **Database** menu with the actions above. SQL files have Run Statement,
Stop, Choose Data Source, Choose Schema and History at the top of their context menu.

A console is the file `<config>/consoles/<source>.sql`, opened by New Query Console and saved
each time a statement runs from it. Any other `.sql` file can be bound to a source the same way;
the first Cmd+Enter in an unbound one asks which. Results open in the bottom dock, one grid per
result set, beside the Output tab; the keyboard stays in the console.

### Export

Export Data… writes every row of the grid, not only the selection, in one of six formats:

| Format | What is written |
| --- | --- |
| CSV | RFC 4180, names first, a NULL as an empty field |
| TSV | Tab separated with `COPY`'s escapes, names first, a NULL as `\N` |
| JSON | An array of objects; numbers and booleans as such, other values (`json` too) as strings, a NULL as `null` |
| SQL INSERT | One `INSERT INTO "schema"."table" (...) VALUES (...);` per row (`result` for a console's) |
| Markdown | A table, number columns aligned right |
| HTML | A page with a table, values escaped |

The path is asked with `<table>.<extension>` already written, relative to the project; an existing
file is replaced only once confirmed. Rows the grid does not have yet are fetched first, as
Fetch all does, and the file is written once they are all in. The action `grid-export:FORMAT:PATH`
(for example `grid-export:csv:/tmp/users.csv`) does the same without asking, for scripts; it
never replaces a file.

### Settings

`"data_sources"` in `settings.json`, by name; every key is in
[settings.example.jsonc](settings.example.jsonc):

```jsonc
"data_sources": {
    "app-dev": {
        "host": "localhost", "database": "app", "user": "readonly",
        "password": "op://Company/Postgres dev/password",
        "sslmode": "verify-full", "color": "green", "schemas": ["public"]
    },
    "app-prod": {
        "host": "db.internal.example.com", "database": "app", "user": "readonly",
        "password": "$APP_PROD_PASSWORD", "sslmode": "verify-full", "production": true
    }
}
```

A project may have `.wye/data_sources.json` (the same object, alone or under `"data_sources"`).
It is read again when it changes, and its sources connect only once the folder is trusted; one
of the person's own of the same name wins. `"panel_positions": {"database": "right"}` moves the
panel.

### Passwords

`"password"` never holds a password; one written there is refused, with a message saying what to
write instead. It names where the password is:

- `"op://Vault/Item/field"`: `op read` runs at every connection, on a thread of its own (it may
  wait for 1Password to be unlocked). The value comes back on a pipe into a buffer that is wiped
  as soon as the connection has it; it is never in a command line or an environment.
- `"$NAME"`: Wye's environment, so `op run --env-file=... -- wye` works too.
- Nothing: `~/.pgpass` (or `$PGPASSFILE`), with libpq's rules, refused when others can read it.
  Then Wye asks in a password field: the characters go into a fixed buffer, drawn as dots, never
  into a text buffer (whose history would keep them) and never into a file. What was typed is
  kept in memory for that source until it is disconnected or Wye quits, so that a second
  connection (a console's) does not ask again; a wrong password forgets it.

Passwords from a reference live only until the connection has authenticated. Nothing about a
password is written to the session, the Output tab, the status bar or a log.

## Design

- **Threads.** Each connection is a thread of `src/db/db.c` with its socket; the main thread
  queues requests and reads events with `db_poll` once per loop, woken by the connection when
  there is something. Opening, running, cancelling and closing never wait. Passwords from
  references are resolved on a detached thread, and an SSH tunnel's port is waited for there too.
- **Links.** A source has one connection for the panel and the table grids; every console has its
  own, so a long statement in a console does not hold the panel. A connection that drops reports
  it once and is dead; the next request opens another, resolving the password again.
- **The protocol** (`pg_proto.c`, `pg.c`): version 3.0, `SSLRequest` with libpq's meaning of
  `sslmode`, SCRAM-SHA-256, MD5, clear text only over TLS. Queries use the extended protocol with
  parameters; several statements at once go through the simple protocol. A console's single
  statement runs with a portal of 500 rows and Flush, so the next page is fetched on demand; the
  portal is closed by the next statement, by Fetch all, or after 60 s without a fetch. Every
  length from the server is bounded; a result keeps at most `max_result_mb` in memory and says
  when rows were left out. Cancel opens a second connection (with TLS when the first has it).
- **TLS** is OpenSSL 3, behind `tls.h`: certificates checked against the system's roots or
  `sslrootcert`, the name against the host (or the address), and nothing else of OpenSSL used.
- **Table grids** ask for a page at a time with a query of their own: by the primary key after
  the last row when the table has one (`WHERE (pk) > ($1) ORDER BY pk LIMIT 500`), by `OFFSET`
  otherwise. A table opened before its columns are loaded waits for them, so that its first page
  is already in key order. Nothing stays open between pages. The count is `count(*)`, run when
  asked; until then the estimate of `pg_class.reltuples` shows with `~`. `WHERE` and `ORDER BY`
  are checked by the tokenizer (no `;`; quotes, comments and parentheses closed) before they
  are put in the query.
- **The grid** draws only the visible cells, from pages that are never copied; column widths come
  from the first page. Copy and export share one writer (`src/db/export.c`, headless, fed a row
  at a time), so the formats quote the same way in both: CSV as RFC 4180, JSON with numbers and
  booleans as such, `INSERT` with Wye's quoting. An export goes to `PATH.part` in pieces of 1 MB
  and is renamed to `PATH` at the end, so a failed one leaves no half file under the name asked
  for. It scrolls as the editor does: a
  wheel notch glides, a trackpad gesture keeps to the axis it began on, thumbs show where the
  view is. The panel brings its selection into view when the selection moves or the panel
  takes the keyboard, never on its own while the wheel scrolls.
- **The catalog** (`catalog.c`) fills a node when it opens, with the queries of
  [DATA_SOURCE_PROMPT.md](DATA_SOURCE_PROMPT.md#introspection), all with parameters, and keeps it
  until refreshed. Results find their node again by serial, so one that arrives after a refresh
  is dropped. DDL is `pg_get_viewdef`, `pg_get_functiondef`, and for tables a `CREATE TABLE`
  assembled from columns, constraints and indexes, every identifier quoted.
- **Safety** (`sql.c`). Before anything is sent, the statements are split and classified by a
  tokenizer that skips comments, quotes and dollar quotes: `SELECT`, `VALUES`, `TABLE`, `SHOW`,
  `EXPLAIN` without `ANALYZE`, and `WITH` whose parts only select are reads, transaction control
  and settings are session statements, everything else writes. On a read-only source a write is
  refused, naming `"read_only": false`; the server refuses it too
  (`default_transaction_read_only`). On a writable source `DROP`, `TRUNCATE`, `ALTER` and
  `UPDATE` or `DELETE` without `WHERE` ask; on a production source every write asks, with the
  source's name in the question. Opening a console, a file or a grid runs nothing.
- **Completion** in a console comes from one query per connection that lists every column of
  every visible table. Tables and schemas are offered everywhere, columns of the tables the
  statement names first, and after `name.` the columns of that table or the tables of that
  schema. It goes through the editor's completion menu when the file has no language server
  that completes.
- **SSH tunnels.** `"ssh"` starts `ssh -N -L 127.0.0.1:PORT:host:port` on a free local port with
  the person's own configuration and agent (`BatchMode`: it cannot ask for a password), and the
  connection goes through it with the certificate still checked against the database's name.
- **Scripts** have two more commands, `wait-db TEXT` and `db-state PATH`, over
  `database_state_text`: the panel's rows, the active grid and those of the dock, and the Output
  tab.

## Verification

- `tests/test_db.c`, 44 tests. The protocol: MD5, PBKDF2 and SCRAM against RFC 7677's vectors,
  the parser fed a byte at a time and refusing malformed messages, every field of a notice;
  sessions driven in memory: paging through a portal, the next statement closing it, the idle
  close, errors with positions, the simple protocol, the memory cap, refused authentications, a
  connection lost half way, the read-only startup. The tokenizer: splitting with quotes, dollar
  quotes and comments, the statement under the cursor, the kinds and the dangerous statements,
  including ones hidden behind comments, dollar quotes and `WITH`; quoting. Settings: every key,
  literal passwords refused, `.pgpass` with its permissions, `$NAME`, and `op://` through a
  stand-in script. The catalog's tree, DDL and table pages. Ten end-to-end tests against
  `tests/fake_pg.c` as a real process: SCRAM over TLS with `verify-full` and three pages of rows,
  a wrong password, MD5 without TLS, clear text refused without TLS, `require` refused by a
  server without TLS, a wrong name and a wrong authority, a password asked for, cancel, errors,
  notices and scripts, a connection lost. The export writer: CSV quoting and NULLs, TSV escapes,
  JSON types, `INSERT` quoting, Markdown and HTML escaping, formats found by name or extension.
- `tests/test_tls.c`, 7 tests: no verification, the chain (an expired certificate and one of
  another authority refused), the name, errors of setup, data both ways in pieces, the peer
  closing, connections on several threads at once.
- `syntax_sql_colors_folds_and_outline` in `tests/test_language.c`, for the grammar.
- `fuzz/fuzz_pg.c`: the parser fed in pieces with every decoder, SCRAM's server messages, and the
  session's state machine fed answers to its own requests. `fuzz/fuzz_sql.c`: tokens tile the
  text, statements are ordered and inside it, the statement at four places, positions, fragments.
- `make smoke-db`: the panel connects a source whose password comes from an environment variable,
  opens a table, pages to its end, counts, scrolls it with the wheel, exports it as JSON through
  the format and path questions, filters with `WHERE`, shows the DDL, then a console
  runs a paged query, exports it as CSV (which fetches the rest of its rows first), a notice, a completion from the catalog, an `UPDATE` refused on the
  read-only source, an error whose position moves the cursor, a `pg_sleep(30)` stopped, and on a
  writable production source a `DELETE` without `WHERE` declined and an `UPDATE` confirmed; a
  third source asks for its password, typed into the password field. Last, with a large font,
  the panel scrolls under the pointer while it has the keyboard and a row selected, instead of
  springing back to that row. The Makefile then checks
  the state files, the console file, the two exported files (every row, no `.part` left), and that the password is in no file but the script.
- `make pg` (not in CI): a throwaway cluster with SCRAM and TLS only, from a CA made for the
  run; the items of the exit criterion above, plus a certificate for another name refused, a
  table's key loaded, and the server's own refusal of a write on a read-only connection.
- Looked at: the panel connected, a table grid with its toolbar, the password field, a console
  with its result and Output tabs in the dock.

## Limits

- PostgreSQL only. No cell editing, no transactions held across statements (each runs on its
  own unless the script says `BEGIN`), no `LISTEN`, no explain plans, no import, no
  SCRAM-SHA-256-PLUS, no client certificates, no GSSAPI.
- A typed password stays in memory until the source is disconnected or Wye quits: a core dump of
  Wye taken meanwhile can hold it. Passwords from references are wiped once the connection has
  authenticated.
- `op://` was run only through a stand-in for `op`, not against 1Password.
- A console's result keeps its portal until the next statement of that console: running another
  one closes it, and the grid says rows were left out.
- A statement the tokenizer does not know counts as a write, so a typo (`SELEC`) or a `CALL` is
  refused on a read-only source instead of reaching the server.
- The history of statements is kept in memory for the session only.
- Export writes what the grid holds: a result cut at `max_result_mb`, or whose portal was closed
  by a later statement, exports the rows it has, and the status bar says rows were left out. There
  is no streaming straight from the server to the file, no Excel format, and no export of a
  whole schema. The file is written on the main thread, so a very large export holds the window
  for as long as writing takes.
- In a SQL file Cmd+. is Stop, so a SQL language server's code actions are only in the menu, and
  Cmd+Enter runs a statement instead of inserting a line below.
- Completion knows schemas, tables and columns, not keywords or functions; a column is offered
  first when its table's name appears anywhere in the statement.
- The SQL grammar does not parse PL/pgSQL inside function bodies (`IF`, `LOOP`, `RAISE`, `DO`):
  those show as a string. Its scanner leaks about 1.25 KB on one kind of `$$` body; it is in
  `third_party/` and was not patched.
- On macOS OpenSSL does not read the Keychain: a company CA that lives only there must be given
  as `sslrootcert`.
- The SSH tunnel was not run against a real SSH server here, and cannot ask for a password.
- Data sources are not shared with collaboration guests and not given to agents.
- Built and tested with Apple clang on macOS. The headless part is written to be portable but
  was not compiled with gcc or on Linux here.
