# Data sources

Wye connects to PostgreSQL, MySQL, MariaDB, SQL Server and SQLite databases that you name in the
settings. The Database panel shows their schemas, tables, views and functions. A table opens as a grid that pages through its rows.
A SQL file bound to a data source becomes a console: Cmd+Enter runs the statement at the cursor,
and the results open as grids in the bottom dock. Explain Plan shows how the server would run a
statement, as a tree with the time and rows of each step, next to the plan it had before.

![The panel of data sources and a table of a PostgreSQL database as a grid](screenshots/data-sources.png)

Wye speaks each server's protocol itself: PostgreSQL's, MySQL's (MariaDB speaks the same) and
SQL Server's TDS. A SQLite file is opened through the `sqlite3` program. Explain Plan is
PostgreSQL's alone. Passwords are never written in the settings: they come from 1Password, an
environment variable, `~/.pgpass` (PostgreSQL), or a field that asks for them.

In the tables below, Cmd is Command on macOS and Control on Linux.

## Using it

### The Database panel

Open it with View > Database Panel, Database > Database Panel, Cmd+Shift+J, or the database icon
in the status bar. Each data source is a row with a dot: hollow when not connected, amber while
it connects or waits for a password, green when connected, red after a failure. A connected
source shows the server version. A source with a mistake in its settings is drawn in red, with
the reason on its row. A production source has a red stripe (or its own color) and says `PROD`.

Opening a source connects it. Below it are its databases. The current database holds the schemas,
and each schema holds groups: tables, views, materialized views, foreign tables, sequences and
functions. A table holds its columns (with type, `PK` and `not null`), keys and indexes. Nodes
are loaded from the server when you open them, and kept until you refresh them.

| Key in the panel | What it does |
| --- | --- |
| Up, Down | Move the selection |
| Right, Left | Open, close; Left on a closed row goes to its parent |
| Enter | On a source or a group: open or close it. On a table or view: open it as a grid. On a function: show its DDL |
| Typing, Backspace | Filter every loaded row by name (fuzzy match) |
| Escape | Clear the filter, then leave the panel |

A click on the triangle opens or closes a row. A double click does what Enter does. The **+** at
the top of the panel opens the settings at `"data_sources"`. If there is no such key yet, it
inserts a template entry. The ring button refreshes the selected node. With no source
selected, it reloads the data sources and refreshes every connected one.

Right-click a source for: Connect, Disconnect, Refresh, New Query Console, Copy Name, Properties,
New Data Source…. Right-click an object for: Open Table, Show DDL, New Query Console, Refresh,
Copy Name, Copy Qualified Name, Properties.

When a source is disconnected, changed in the settings or removed from them, its connections
are closed, its consoles' too: a grid that was still loading says so, and a statement that was
waiting is not run. Nothing keeps talking to the server the old settings named. The same holds
when the server asks for a password after a statement was sent: run the statement again once
connected.

- **Show DDL** opens a SQL tab with the definition. For a table, Wye builds the `CREATE TABLE`
  from its columns, constraints and indexes. For a view it uses `pg_get_viewdef`, and for a
  function `pg_get_functiondef`.
- **Properties** opens a tab with the connection settings of a source, its state and server
  version. For an object it shows its kind, oid, comment and estimated rows. It never shows a
  password.
- **New Query Console** on an object inside a schema opens the console with that schema as its
  `search_path`.

### Table grids

A table or view opens as a grid in a tab named `table · source`. The tab is in the color of its
source and starts with `PROD` for a production source. The grid asks for 500 rows at a time, and
asks for the next page as you scroll near the end. When the table has a primary key, pages follow
the key. Otherwise they use `OFFSET`. Nothing stays open on the server between pages.

The toolbar has Refresh, the rows loaded ("1–500 of ~120000", where `~` is the estimate from
`pg_class`), Count (runs `count(*)`), Fetch all (while more rows exist), Export…, and two
fields, `WHERE` and `ORDER BY`. Their text is checked before it is used. It cannot contain `;`,
and quotes, comments and parentheses must be closed.

A click on a column header sorts by that column. A second click sorts descending, and a third
removes the sort. Sorting writes the `ORDER BY` field.

### Changing cells

The cells of a table can be changed, and its rows added and deleted, when its source is
writable (`"read_only": false`); changing or deleting a row read also needs a primary key.
Changes are kept in the grid until you submit them, as DataGrip does:

1. Edit Cell (F2) asks for the current cell's value in a field above the grid; Enter sets it.
   Set NULL (Cmd+Alt+N) sets every selected cell to NULL. A changed cell is tinted, and shows
   its new value.
2. Add Row (Cmd+N) adds an empty row at the end of the grid; Duplicate Row (Cmd+D) adds a copy
   of the current row without its primary key. A row added is tinted green, and its cells are
   edited like any other. A cell never set shows `DEFAULT`: it is left out of the `INSERT`, so
   the column's default fills it.
3. Delete Rows (Cmd+Backspace) marks the selected rows: they are tinted red and struck through
   until the changes are submitted. Deleting a row added takes it away at once.
4. Revert Changes (Cmd+Alt+Z) takes back the changes under the selection (cells, rows added and
   rows marked deleted), or all of them when none is under it. Setting a cell back to the value
   read takes its change away too.
5. Submit Changes… (Cmd+Enter in the grid) opens the statements in a SQL tab, then asks
   `Submit 1 deleted row, 2 changed rows and 1 new row of users to dev?` (with `(PRODUCTION)`
   for a production source). Submit runs them; Cancel keeps the changes.

The statements come in the order `DELETE`, `UPDATE`, `INSERT`. A `DELETE` or an `UPDATE` finds
its row by its primary key as it was read, so a key can be changed as well. An `INSERT` names
only the cells set, or is `DEFAULT VALUES` when none is:

```sql
DELETE FROM "public"."users" WHERE "id" = E'3';
UPDATE "public"."users" SET "email" = E'new@example.com' WHERE "id" = E'1';
UPDATE "public"."users" SET "email" = NULL WHERE "id" = E'2';
INSERT INTO "public"."users" ("email") VALUES (E'ada@example.com');
```

They go to the server as one simple query, which PostgreSQL runs as one transaction: all of
them happen, or none. The Output tab says how many rows were deleted, updated and inserted, as
the server's command tags count them, and whether a row to delete or update was not found
because someone changed or removed it meanwhile. The grid then loads its first page again. On an
error nothing is changed, the changes stay, and the status bar gives the server's message.

While rows are added, the grid loads no further page, and Fetch All and Export are refused until
the rows are submitted or reverted.

While changes wait, Refresh, sorting and the `WHERE` and `ORDER BY` fields are refused, since a
change knows its row by its position in the grid. Values are typed on one line: a value of
several lines is changed with `UPDATE` in a console. Set NULL changes at most 10,000 cells at
once. A read-only source, a view, a table without a primary key and a console's result say why
their cells cannot be changed.

### Results of a console

A result grid's toolbar shows the command tag, the number of rows, and the time the statement
took. It says "so far" while more rows remain on the server, and "cut at the memory limit" when
`max_result_mb` was reached. It also has Fetch all while rows remain, and Export….
A click on a result's column header selects the column.

### Keys and mouse in a grid

| Key or mouse | What it does |
| --- | --- |
| Arrows, Page Up, Page Down | Move the current cell |
| Cmd+Up, Cmd+Down | First row, last row |
| Home, End | First column, last column |
| Shift+arrows, Shift+click, a drag | Extend the selection |
| Cmd+A | Select all |
| A click on a row number | Select the row |
| Shift+click on a table's header | Select columns instead of sorting |
| A drag on a header's right border | Resize the column |
| Enter, a double click | Open the value in a text tab (JSON is pretty printed) |
| F2 | Edit the current cell |
| Cmd+Alt+N | Set the selected cells to NULL |
| Cmd+Alt+Z | Revert the changes under the selection, or all of them |
| Cmd+N | Add a row |
| Cmd+D | Duplicate the current row, without its primary key |
| Cmd+Backspace | Mark the selected rows deleted |
| Cmd+Enter | Submit the changes: shows the statements, then asks |
| Cmd+C | Copy the selection as tab-separated values, without the column names |
| Cmd+Shift+C | Copy as CSV, with the column names |
| Cmd+R | Refresh |
| Cmd+F | Go to the `WHERE` field |
| Tab, in a field | Go to the other field |
| Enter, in a field | Apply both fields |
| Escape, in a field | Leave it |
| Cmd+. | Stop what the grid is waiting for |

Copy as JSON and Copy as INSERT are in the grid's context menu.

### SQL consoles

New Query Console opens the file `<config folder>/consoles/<source>.sql`. The file is created
empty the first time and kept between runs, and it is saved each time a statement runs from it.
The config folder is described in [settings.md](settings.md).

Any other `.sql` file can be bound to a data source with Database > Choose Data Source…, or with
a click on the source name in the status bar. Pressing Cmd+Enter in an unbound SQL file asks
which source to use, then runs. The status bar shows the source, the schema, and the state:
connecting, running, more rows, or failed.

| Key | What it does |
| --- | --- |
| Cmd+Enter (also Ctrl+Enter) | Run the selection, or the statement at the cursor |
| Cmd+. | Stop: ask the server to cancel what runs |
| Ctrl+Space | Complete schemas, tables and columns from the catalog |

Several statements can run at once (at most 64), for example a selection of a script. Each
result opens as a grid in the dock, next to the Output tab, and the keyboard stays in the
console. The next run reuses the console's last result grid, unless you pinned it with Pin
Result in the grid's context menu.

A single statement's result is fetched 500 rows at a time: scroll down, or use Fetch all. The
server keeps the rest open until the next statement of that console, Fetch all, or 60 seconds
without a fetch. After that the grid says rows were left out.

When a statement fails, its error (with the code and hint) goes to the Output tab and the
status bar. If the server gives a position, the cursor moves there.

**Choose Schema…** sets the console's `search_path`. You can pick a schema of the current
database or type a name. **History…** lists the statements run on this source in this session,
newest first (at most 500 in total). Choosing one appends it to the end of the file.

### Query plans

Explain Plan (Cmd+Shift+Enter) asks the server how it would run the statement at the cursor, or
the selection, with `EXPLAIN (FORMAT JSON)`. Nothing runs: the plan has costs and estimated rows
only. Explain Analyze (Cmd+Alt+Enter) sends `EXPLAIN (ANALYZE, BUFFERS, FORMAT JSON)`, which
runs the statement and measures it. Both explain one statement at a time, and refuse one that
is already an `EXPLAIN`.

The plan opens in a tab of the dock named `Plan · source`, one per console and source. The
keyboard stays in the console. The toolbar gives the execution and planning time (or the
estimated cost), then what the baseline took, and two buttons. Below it each node of the plan is
a row, indented under its parent:

| Column | What it shows |
| --- | --- |
| Node | What the node does: `Index Scan using users_pkey on users u`, `Hash Left Join`... |
| Own time | The time spent in the node itself, without its children (own cost without `ANALYZE`) |
| The bar | The node's share of the whole plan: red from a quarter, amber from a tenth |
| Total | The node with its children |
| Rows | The rows it returned, over all its loops (the planned rows without `ANALYZE`) |
| Estimate | The planned rows, or how far off they were: `100× under` when 100 times more rows came than planned, `5× over` when fewer came |
| Loops | How many times the node ran |
| Change | While comparing: the own time (or cost) against the same node of the baseline, or `new` |

In a narrow dock the Loops, Total, Estimate and Rows columns are left out, in that order.

After the name of a node comes what is worth a look:

| Mark | Meaning |
| --- | --- |
| `slow` | A quarter or more of the time is spent in this node itself, and at least 1 ms |
| `estimate` | Ten times more or fewer rows came than planned. Fewer rows under a `Limit` do not count, since a `Limit` stops its input early |
| `filter` | A scan removed at least 1000 rows with its filter, ten times more than it kept: an index may help |
| `disk` | A sort that went to disk, or a hash split in batches: it did not fit in `work_mem` |

The plan opens with its slowest node selected. With room in the dock, the selected node is
spelt out on the right: its relation and index, its conditions, cost, planned and actual rows,
buffers, and a sentence for each mark.

| Key or mouse in a plan | What it does |
| --- | --- |
| Up, Down, Page Up, Page Down | Move the selection |
| Cmd+Up, Home; Cmd+Down, End | First node, last node |
| Left | Close the node, or go to its parent |
| Right | Open the node, or go to its first child |
| A click on the triangle, a double click | Open or close the node |
| Enter | Open the plan as text in a tab: the statement, the tree, the selected node, and the server's JSON |
| Cmd+C | Copy the tree as text |
| Cmd+. | Stop the statement being explained |

**Comparing.** When a console explains again, the plan that was shown becomes the baseline, and
the new plan is drawn against it: the toolbar says `before 481 ms (-99%)`, the Change column
gives each node's own time against what it was, the detail has a `Before` line, and the toolbar
counts the nodes that are gone. So the usual round is: Explain Analyze, add an index or rewrite
the statement, Explain Analyze again. Two analyzed plans compare times; if either is not
analyzed, costs are compared.

- **Compare** (the button, or Compare Plan with Baseline) puts the comparison away and brings
  it back.
- **Keep as Baseline** makes the plan shown the baseline of every plan that follows, instead
  of each plan being compared with the one before it. Choosing it again lets it go.
- Pin Plan, in the plan's context menu, keeps the tab as it is: the next plan opens in a new
  tab, with no baseline.

Nodes are matched in the order of the two trees: a node with the same type on the same table and
index, or else a node on the same table, which is how a `Seq Scan` that became an `Index Scan`
is shown as one node that changed.

**Explain Analyze runs the statement.** A statement that only reads is run as it is. One that
writes is refused on a read-only source, where Explain Plan still shows its plan. On a writable
source Wye asks first, then sends `BEGIN`, the `EXPLAIN` and `ROLLBACK` together, so the changes
are measured and taken back. If the statement fails, Wye sends the `ROLLBACK` itself. What a
transaction cannot take back is not taken back: sequences that advanced, and whatever a
function did outside the database.

An error in the statement goes to the Output tab and the status bar, and the cursor moves to
where the server says it is. The statement history does not hold explained statements.

### The Output tab

Database > Output shows the Output tab in the dock. Each statement run from a console adds a
line with the time, the source, the first line of the statement, and what happened: the command
tag and the time, a notice, an error, "not run" when you declined a question, or "refused".
A notice the server sends while a connection is being opened, before any statement, gets a line
too (`source> NOTICE: message`), and is shown in the status bar.

### Export

Export Data… is in the Database menu, the grid's context menu and the grid toolbar. It writes
every row of the table or result to a file, not only the selection. It first asks for the format,
then for a path relative to the project, with `<table>.<extension>` already filled in
(`result.<extension>` for a console result). An existing file is replaced only after you confirm.
Rows the grid does not have yet are fetched first, as Fetch all does.

| Format | Name in `grid-export:` | What is written |
| --- | --- | --- |
| CSV | `csv` | RFC 4180, column names first, NULL as an empty field, an empty text as `""` |
| TSV | `tsv` | PostgreSQL's `COPY` text format, column names first, NULL as `\N` |
| JSON | `json` | An array of objects; numbers and booleans as such, NULL as `null`, other values as strings |
| SQL INSERT | `sql` or `insert` | One `INSERT INTO "schema"."table" (...) VALUES (...);` per row (`result` for a console result) |
| Markdown | `md` or `markdown` | A table, numbers aligned right, NULL as an empty cell |
| HTML | `html` or `htm` | A page with one table, values escaped |

The file is written to `PATH.part` and renamed to `PATH` at the end. A failed export leaves
nothing under the name you asked for.

The action `grid-export:FORMAT:PATH` exports the active grid without asking. An example is
`grid-export:csv:/tmp/users.csv`. A relative path is taken from the project folder. It never
replaces an existing file.

### Import

Import Data… loads a file into a table. It is in the Database menu and the grid's context menu,
for the table grid in front, and in the panel's context menu on a table, which opens the table's
grid first. It asks for a path relative to the project, reads the file, shows in a tab what will
happen, and asks `Import 120 rows into users on dev?` (with `(PRODUCTION)` for a production
source).

| Format | Told by the name | How it is read |
| --- | --- | --- |
| CSV | anything else | RFC 4180: `,` or `;` (whichever the first line has more of), quotes doubled inside quotes, fields over several lines, CRLF, a byte order mark skipped |
| TSV | `.tsv`, `.tab` | PostgreSQL's `COPY` text format: `\t`, `\n`, `\\` and the like unescaped, `\N` is NULL |
| JSON | `.json` | An array of objects; a key an object does not have is NULL |
| JSON lines | `.jsonl`, `.ndjson` | One object per line, blank lines skipped |

The file's columns are matched to the table's by name: exactly, then ignoring case, spaces, `_`
and `-`. A file column that names no table column is skipped; a table column the file does not
have is left out of the `INSERT`, so it takes its default. A file without a header row fills
the table's columns in order. The tab lists each table column with the file column that fills
it, the file columns skipped, and the first five rows.

Whether a CSV or TSV file's first row names its columns is guessed: it does when one of its
fields names a column of the table, or when it has no number where the rows below have one. The
question has two more answers, to read the first row the other way and to read empty fields as
empty text instead of NULL (the default); the tab and the count follow. A quoted empty field
(`""`) is always an empty text. In JSON, numbers are sent as written (no rounding), `true` and
`false` as booleans, nested arrays and objects as their JSON text.

The rows go as `INSERT` statements of at most 500 rows or 1 MB each, all in one transaction: the
whole file is imported, or none of it. The Output tab says how many rows are being imported and
in how many batches, then how far it has got every tenth of the way, then how many rows were
imported and in how long. On an error it names the batch, its rows and the lines of the file
they come from, with the server's message, for example `batch 3 of 4 (rows 1001 to 1500, lines
1002 to 1501 of users.csv) failed: duplicate key value violates unique constraint "users_pkey"`.
The grid then loads its first page again.

An import is refused on a read-only source, while the grid has changes not submitted, and when
no column of the file names a column of the table. Files larger than 256 MB, with more than
1600 columns, or JSON whose objects have no key at all, are refused.

The action `grid-import:PATH` imports into the active table grid without asking for the path; it
still shows the tab and asks before running.

### Actions

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `database-panel` | Cmd+Shift+J | View, Database | Show or hide the Database panel |
| `db-add-source` | | Database; panel | Open the settings at `"data_sources"` |
| `db-connect` | | Database; source menu | Connect the selected source |
| `db-disconnect` | | Database; source menu | Disconnect it, forget a typed password |
| `db-refresh` | | Database; panel menus | Load the selected node again |
| `db-new-console` | | Database; panel menus | Open the source's console |
| `db-open-table` | | Database; object menu | Open the selected table or view as a grid |
| `db-show-ddl` | | Database; object menu | Show the selected object's definition |
| `db-copy-name` | | Panel menus | Copy the name |
| `db-copy-qualified-name` | | Object menu | Copy `"schema"."name"` |
| `db-properties` | | Database; panel menus | Show the properties |
| `db-output` | | Database | Show the Output tab |
| `db-run` | Cmd+Enter, Ctrl+Enter in a SQL file | Database; SQL file menu | Run the selection or the statement at the cursor |
| `db-explain` | Cmd+Shift+Enter in a SQL file | Database; SQL file menu | Show the plan of the statement, without running it |
| `db-explain-analyze` | Cmd+Alt+Enter in a SQL file | Database; SQL file menu | Run the statement and show its plan with times and rows |
| `db-plan-compare` | | Database; plan menu | Show the plan against its baseline, or alone |
| `db-plan-keep-baseline` | | Database; plan menu | Keep the plan shown as the baseline of those that follow, or let it go |
| `db-stop` | Cmd+. in a SQL file or a grid | Database; SQL file and grid menus | Cancel what runs |
| `db-choose-source` | | Database; SQL file menu | Bind the SQL file to a source |
| `db-choose-schema` | | Database; SQL file menu | Set the console's `search_path` |
| `db-history` | | Database; SQL file menu | Pick a statement run before |
| `grid-copy` | Cmd+C in a grid | Grid menu | Copy as tab-separated values |
| `grid-copy-csv` | Cmd+Shift+C in a grid | Grid menu | Copy as CSV |
| `grid-copy-json` | | Grid menu | Copy as JSON |
| `grid-copy-insert` | | Grid menu | Copy as `INSERT` statements |
| `grid-select-all` | Cmd+A in a grid | Grid menu | Select every loaded row |
| `grid-export` | | Database; grid menu | Export every row to a file |
| `grid-export:FORMAT:PATH` | | | The same without asking; never replaces a file |
| `grid-view-value` | Enter in a grid | Grid menu | Open the current value in a tab |
| `grid-refresh` | Cmd+R in a grid | Grid menu | Load the first page again |
| `grid-count-rows` | | Grid menu | Count the table's rows |
| `grid-fetch-all` | | Grid menu | Fetch every remaining row |
| `grid-filter` | Cmd+F in a grid | Grid menu | Go to the `WHERE` field |
| `grid-order-by` | | Grid menu | Go to the `ORDER BY` field |
| `grid-edit-cell` | F2 in a grid | Database; grid menu | Change the current cell's value |
| `grid-set-null` | Cmd+Alt+N in a grid | Database; grid menu | Set the selected cells to NULL |
| `grid-revert-changes` | Cmd+Alt+Z in a grid | Database; grid menu | Take back changes not submitted |
| `grid-import` | | Database; grid menu | Import a CSV, TSV or JSON file into the table |
| `db-import` | | Panel menu on a table | Open the table and import a file into it |
| `grid-add-row` | Cmd+N in a grid | Database; grid menu | Add a row to the table |
| `grid-duplicate-row` | Cmd+D in a grid | Database; grid menu | Add a copy of the current row, without its key |
| `grid-delete-rows` | Cmd+Backspace in a grid | Database; grid menu | Mark the selected rows deleted |
| `grid-submit-changes` | Cmd+Enter in a grid | Database; grid menu | Show the `DELETE`, `UPDATE` and `INSERT` statements, then run them |
| `pin-tab` | | Grid menu (Pin Result) | Keep a result from being reused |

The panel keys are the actions `db-panel-up`, `db-panel-down`, `db-panel-expand`,
`db-panel-collapse`, `db-panel-activate`, `db-panel-erase` and `db-panel-escape`. The grid keys
are `grid-up`, `grid-down`, `grid-left`, `grid-right`, `grid-page-up`, `grid-page-down`,
`grid-first-row`, `grid-last-row`, `grid-first-column`, `grid-last-column`, `grid-select-up`,
`grid-select-down`, `grid-select-left`, `grid-select-right`, `grid-apply`, `grid-leave` and
`grid-next-field`. A plan is a grid without cells: it answers `grid-up`, `grid-down`,
`grid-left`, `grid-right`, the page and first and last keys, `grid-copy` and `grid-view-value`,
and its context is `grid`. Their contexts in `keymap.json` are `database` (the panel), `grid`,
`grid-field` and `console` (a SQL file). See [keymap.md](keymap.md).

## Settings

Data sources are the `"data_sources"` object of `settings.json`, keyed by name. Every key is
optional.

```jsonc
{
    "data_sources": {
        "app-dev": {
            "driver": "postgres",        // "postgres" (or "postgresql"), "mysql", "mariadb",
                                         // "sqlserver", "sqlite"; default: "postgres"
            "host": "localhost",         // a name, an address, or a Unix socket folder
                                         // such as "/tmp"; default: "localhost"
            "port": 5432,                // 1 to 65535; default: 5432
            "database": "app",           // default: the same as "user"
            "user": "readonly",          // default: $USER, else "postgres"
            // Where the password is: "op://Vault/Item/field" or "$VARIABLE". Anything else
            // is refused. Default: none (~/.pgpass, then Wye asks).
            "password": "op://Company/Postgres-Dev/password",
            "sslmode": "verify-full",    // disable, allow, prefer, require, verify-ca,
                                         // verify-full; default: "prefer"
            "sslrootcert": "/Users/me/certs/company-ca.pem", // a PEM file of CAs;
                                         // default: "" (the system's CAs)
            "read_only": true,           // writes are refused; default: true
            "production": false,         // red, PROD on its tabs, every write asks;
                                         // default: false
            "color": "green",            // red, orange, yellow, green, blue, purple,
                                         // gray (or grey), or "#rrggbb";
                                         // default: none (red when "production")
            "schemas": ["public"],       // the schemas shown, at most 16;
                                         // default: every schema but the system's
            "connect_timeout": 10,       // seconds, 1 to 300; default: 10
            "max_result_mb": 256,        // memory one result may use, 1 to 4096; default: 256
            // An SSH tunnel; see below. "host" is required to turn it on; "user" default:
            // what ssh chooses; "port" 1 to 65535, default: 22.
            "ssh": { "host": "bastion.example.com", "user": "me", "port": 22 },
        },
        "app-staging": {
            "host": "db.staging.example.com",
            "database": "app",
            "user": "app",
            "password": "$APP_STAGING_PASSWORD",
            "sslmode": "verify-full",
            "read_only": false,
        },
        "app-prod": {
            "host": "db.internal.example.com",
            "database": "app",
            "user": "readonly",
            "password": "op://Company/Postgres-Prod/password",
            "sslmode": "verify-full",
            "production": true,
        },
    },
}
```

A source with a mistake stays in the panel, in red, with the reason. Examples are a literal
password, an unknown `sslmode` or driver, a SQLite source without `"file"`, or a SQL Server source
without `"user"`. It cannot connect until the
mistake is fixed. Out-of-range numbers are clamped to their range. If two entries have the same
name, the later one wins.

Changing a source's settings closes its connections. Sources whose settings did not change keep
theirs.

The panel's position is set with `"panel_positions": { "database": "right" }`. The side can be
`left`, `right`, `top` or `bottom`; see [settings.md](settings.md).

### Passwords

The `"password"` key never holds a password. It says where the password is:

| Value | Where the password comes from |
| --- | --- |
| `"op://Vault/Item/field"` | `op read` runs at every connection (the 1Password CLI must be on the PATH). It may wait up to a minute for 1Password to be unlocked. The password comes back over a pipe and is never on a command line or in an environment. |
| `"$NAME"` | The environment variable `NAME` of Wye's process. An error if it is not set. |
| Left out | `~/.pgpass`, or the file named by `PGPASSFILE`. If no line matches, Wye connects without a password. If the server asks for one, Wye shows a password field. |

For example, with `"password": "$APP_STAGING_PASSWORD"` you can start Wye under `op run`:

```sh
op run --env-file=.env.tpl -- wye .
```

where `.env.tpl` holds `APP_STAGING_PASSWORD=op://Company/Postgres-Staging/password`.

The password file follows libpq's format: `host:port:database:user:password` on each line, `*`
as a wildcard, `\:` and `\\` as escapes, and `#` for comments. A Unix socket connection matches
as `localhost`. The file is ignored, with a warning on the source, if anyone other than its owner
can read it (`chmod 600 ~/.pgpass`).

The password field draws dots and keeps the characters out of any text buffer or file. A typed
password stays in memory for that source until you disconnect it or quit Wye, so that a console's
own connection does not ask again. If the server refuses it, it is forgotten and the next
attempt asks again. A password from `op://` or `$NAME` is read again for each connection and
wiped once the connection has it.

Nothing about a password is written to the session, the Output tab, the status bar or a log.
Properties shows only where the password comes from.

### TLS

`sslmode` has libpq's meaning:

| Mode | What happens |
| --- | --- |
| `disable` | No TLS |
| `allow`, `prefer` | TLS when the server offers it, without checking the certificate (`allow` is treated as `prefer`) |
| `require` | TLS or no connection. The certificate is checked against `sslrootcert` only when that is given. |
| `verify-ca` | TLS, and the certificate must chain to a trusted CA |
| `verify-full` | As `verify-ca`, and the certificate must name the host |

A host that is a Unix socket folder (starting with `/`) never uses TLS. The CAs are the system's,
or those of `sslrootcert`. On macOS the Keychain is not read, so give a company CA that lives
only there as `sslrootcert`.

Authentication can be SCRAM-SHA-256, MD5, or a clear-text password. Wye sends a clear-text
password only over TLS.

### SSH tunnels

With `"ssh"`, Wye runs `ssh -N -L 127.0.0.1:PORT:host:port` to the SSH host, on a free local
port. It uses your own ssh configuration, keys and agent. It runs in batch mode, so it cannot
ask for a password or passphrase. Wye waits up to 15 seconds for the tunnel to open. The
database's certificate is still checked against `"host"`. The tunnel closes on Disconnect.

### Through Warpgate

[Warpgate](https://warpgate.null.page/) is a bastion that speaks PostgreSQL itself. Wye connects
to Warpgate as if it were the database, and Warpgate connects to the database (its "target").
Nothing in Wye is specific to Warpgate: these are ordinary settings.

```jsonc
{
    "data_sources": {
        "app-prod": {
            "host": "warpgate.example.com", // the Warpgate host
            "port": 55432,                  // Warpgate's PostgreSQL port (its default: 55432)
            "user": "me#app-db",            // your Warpgate user, "#", the target's name
            "database": "app",
            "password": "op://Company/Warpgate/password", // your Warpgate password
            "sslmode": "require",
            "production": true,
        },
    },
}
```

- **User.** Warpgate reads the target from the user name: `user#target` (or `user:target`).
  The password is your Warpgate password, not the database's: Warpgate holds the database's
  own credentials.
- **TLS.** Warpgate accepts only TLS and asks for the password in clear text inside it, which
  Wye sends only over TLS. `sslmode` must therefore be `require` or stricter; with the default
  `prefer` the connection still uses TLS when Warpgate offers it. Use `require` for a
  self-signed certificate. When the certificate comes from a CA, use `verify-full`, with
  `sslrootcert` for a company CA.
- **Approval in the browser.** When Warpgate needs a one-time code, single sign-on or an
  administrator's approval, it holds the connection and sends a login link with a security key
  as a PostgreSQL notice. Wye shows it in the status bar and as a line of the Output tab
  (Database > Output), such as `app-prod> NOTICE: ...`. Open the link, approve the login, and
  the connection goes on. You can also approve it from Warpgate's web interface. `connect_timeout`
  covers only opening the connection and TLS, so Wye waits for the approval without a limit.
  Warpgate can remember an approval for a while; until then, every connection asks again, and
  each console has its own connection.
- **Tickets.** A Warpgate ticket stands for a user and a target, so it is meant for programs
  rather than people. Wye has nothing of its own for tickets.

### Project data sources

A project may have `.wye/data_sources.json`, holding the same object either alone or under
`"data_sources"`. Wye reads it again when it changes. Its sources are listed, but they connect
only once the folder is trusted (Help > Trust This Folder…). If you have a source of the same
name in your own settings, yours wins.

## How it works

- **Connections.** A source has one connection for the panel and its table grids. Each console
  has its own connection, so a long statement in a console does not hold up the panel.
  Connecting, running and cancelling never block the window. A connection that drops says so
  once. The next request opens a new one and reads the password again. Each connection reports
  itself to the server as `Wye`.
- **Read-only sources.** Sources are read-only unless they say `"read_only": false`. Wye refuses
  a statement that writes before sending it. The Output tab and the status bar name the setting
  that would allow it. The server refuses writes too, because the connection starts with
  `default_transaction_read_only` on. That covers a function called from a `SELECT` that
  writes.
- **What counts as a write.** Before anything is sent, Wye splits the text into statements and
  classifies each one. Comments, quoted strings and dollar quotes are skipped. These only read:
  `SELECT`, `VALUES`, `TABLE`, `SHOW`, `EXPLAIN` without `ANALYZE`, and `WITH` whose parts only
  select. Transaction control and settings (`BEGIN`, `COMMIT`, `SET`...) are session
  statements. Everything else counts as a write, including a statement Wye does not recognise.
- **Questions before writing.** On a writable source, Wye asks before it runs `DROP`, `TRUNCATE`,
  `ALTER`, or an `UPDATE` or `DELETE` without `WHERE`. On a production source every write asks,
  and the question names the source. If you answer Cancel, nothing is sent and the Output tab
  says "not run".
- **Nothing runs by itself.** Opening a console, a SQL file or a grid runs no statement. A table
  grid runs only its own paging query, `count(*)` when you ask, and your `WHERE` and `ORDER BY`.
- **Plans.** The server's answer to `EXPLAIN` is read as untrusted input, at most 4096 nodes.
  A node's own time is its time over all its loops less its children's. Under a `Gather` the
  loops of the workers and the leader ran side by side, so they are divided by their number.
- **Memory.** A result keeps at most `max_result_mb` in memory. Beyond that, the grid says the
  result was cut at the memory limit.
- **Where state is.** Console files are in `<config folder>/consoles/`. The statement history
  lives only in memory for the session. Data sources are not shared with collaboration guests,
  and agents cannot use them.

## Limits

- PostgreSQL: there are no client certificates, no GSSAPI and no SCRAM-SHA-256-PLUS.
- MySQL, MariaDB and SQL Server were checked against scripted servers (`tests/fake_mysql.c`,
  `tests/fake_mssql.c`), in the unit tests and in `make smoke-db`, not against real servers.
  SQLite was checked against the real `sqlite3` program (`make sqlite`, `make smoke-db`).
- MySQL and MariaDB: caching_sha2_password's full authentication sends the password only over
  TLS or a Unix socket; over plain TCP it is refused, because its RSA exchange is not done.
  `LOAD DATA LOCAL INFILE` is refused. Read-only mode is `SET SESSION TRANSACTION READ ONLY`,
  which does not stop writes to temporary tables. Warnings are only counted (`SHOW WARNINGS`
  lists them). Stop sends `KILL QUERY` on a second connection, so the password stays in memory
  while the source is connected.
- SQL Server: there is no read-only mode, no Windows (integrated) authentication and no MARS.
  `varchar` in a code page other than 1252 or UTF-8 keeps ASCII and shows the rest as U+FFFD.
  After the first error of a batch, later errors become notices and later results are dropped.
  A login the server never answers waits: only the connection itself has a timeout.
- MySQL, MariaDB, SQL Server and SQLite read a result whole, up to `max_result_mb`: a console
  result does not page on the server as PostgreSQL's does. A script that is not run as one
  transaction stops at its first error, and the statements before it stay done.
- SQLite runs in the `sqlite3` program, which must be on the PATH; SQLite keeps no functions in
  the database, so the panel shows none.
- No `LISTEN`. A view and a console's result cannot be changed; a table without
  a primary key can only have rows added. Rows added are not checked against the table's
  constraints before they are submitted: the server's error says what is wrong.
- Import reads the whole file into memory and sends one request; it is not `COPY`, so a large
  file is slower than `psql \copy`. It cannot map columns by hand, skip rows, or take Excel files.
- Changed cells are lost when the grid's tab is closed before they are submitted.
- Each statement runs on its own, unless the script you run contains `BEGIN`.
- Query plans: own times are approximate where PostgreSQL's are, under parallel workers and
  for subplans and CTEs, whose time is counted where they are used; a node never shows less
  than zero. Two plans are matched in the order of their trees, so when a join swaps its two
  sides only one of them is matched and the other shows as new. Plans of more than 1024 nodes
  each are not matched at all, and a plan of more than 4096 nodes is refused. Only the baseline
  and the plan shown are kept, and neither outlives its tab. There is no graph view, no
  `EXPLAIN` options of your own (`VERBOSE`, `SETTINGS`, `WAL`), and no advice beyond the four
  marks. Triggers and JIT times are not shown. The plan view was checked against the scripted
  server and by eye; its drawing has no test of its own.
- A statement Wye does not recognise counts as a write. A typo such as `SELEC`, or a `CALL`, is
  refused on a read-only source instead of reaching the server.
- A console result keeps its rows on the server only until the next statement of that console.
  Running another statement closes it, and the grid says rows were left out.
- Completion knows schemas, tables and columns, but not keywords or functions.
- In a SQL file, Cmd+. is Stop, Cmd+Enter runs a statement, and Cmd+Shift+Enter, which
  elsewhere inserts a line above, explains it. A SQL language server's code
  actions are reachable only from the menu.
- Export writes what the grid holds. A result cut at `max_result_mb`, or one whose rows were
  closed by a later statement, exports only the rows it has. There is no Excel format and no
  export of a whole schema. The file is written on the main thread, so a very large export
  holds the window while it writes.
- The statement history is not kept after Wye quits.
- A typed password stays in memory until the source is disconnected or Wye quits.
- An SSH tunnel cannot ask for a password.
- Warpgate: the settings above follow Warpgate's documentation and Wye's protocol code. They
  were checked against the scripted server, which sends a login link as a notice the way
  Warpgate's documentation describes, but not against a running Warpgate. Whether Warpgate
  passes on a Stop (PostgreSQL's cancel request) is not known. Wye does not open the login link
  itself or make it clickable: copy it from the Output tab.
