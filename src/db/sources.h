// db/sources: the data sources named in the settings, and where their passwords come from.
// Headless.
//
//   "data_sources": {
//       "dev": { "driver": "postgres", "host": "localhost", "database": "app", "user": "me",
//                "password": "op://Vault/Item/password", "read_only": true, "color": "green" },
//       "local": { "driver": "sqlite", "file": "data/app.db" }
//   }
//
// The drivers are "postgres", "mysql" (or "mariadb"), "sqlserver" and "sqlite". A SQLite source
// is a file, relative to the project or absolute, opened by the sqlite3 program.
//
// In the person's settings.json, and in a project's .wye/data_sources.json once the folder is
// trusted. A password is never written there: "password" names where it is, a 1Password
// reference ("op://Vault/Item/field", read with `op read`) or an environment variable
// ("$NAME"); without it ~/.pgpass is read (PostgreSQL only), and then the person is asked. A
// literal password is refused with a message saying how to do it instead.
#ifndef WYE_SOURCES_H
#define WYE_SOURCES_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/json.h"
#include "base/str.h"
#include "db/db.h"
#include "db/sql.h"

#define SOURCE_MAX_SCHEMAS 16

typedef enum SecretKind {
    SECRET_NONE, // ~/.pgpass, then the person is asked
    SECRET_OP,   // a 1Password reference
    SECRET_ENV,  // an environment variable of Wye's
} SecretKind;

typedef struct DataSource {
    char name[64];
    SqlDialect driver;
    char host[256];
    u16 port;
    char database[128];
    char user[128];
    char file[1024]; // SQLite: the database file, as written (relative to the project or not)
    SecretKind secret;
    char secret_ref[512]; // "op://..." or the variable's name, without the '$'
    DbSslMode sslmode;
    char sslrootcert[1024];
    bool read_only;                       // true unless the settings say otherwise
    bool production;                      // red unless a color is given; every write asks
    u32 color;                            // 0xRRGGBBAA; 0 for none
    char schemas[SOURCE_MAX_SCHEMAS][64]; // shown; none means every schema but the system's
    u32 schema_count;
    u32 connect_timeout_ms;
    usize max_result_bytes;
    struct {
        char host[256], user[64];
        u16 port;
        bool on;
    } ssh;           // "ssh": { "host": "bastion", "user": "me", "port": 22 }
    bool project;    // from the project's .wye/data_sources.json
    char error[256]; // why it cannot be used (a literal password...); "" when it can
} DataSource;

typedef Array(DataSource) DataSources;

// Appends the sources of a "data_sources" object (later ones of the same name replace earlier
// ones). Entries with a mistake are kept, with `error` saying what is wrong, so the panel can
// show it on their row.
void sources_load(DataSources *out, const JsonValue *data_sources, bool project);
// "postgres" (or "postgresql"), "mysql", "mariadb", "sqlserver", "sqlite". False otherwise.
bool sources_driver_parse(Str name, SqlDialect *out);
// The index of a source by name, or -1.
i32 sources_find(const DataSources *s, Str name);
// The connection options of a source (pointing into it). A SQLite file is as written: the
// caller makes a relative one absolute.
DbConnect sources_connect_options(const DataSource *s);
// "#rrggbb" or a name: red, orange, yellow, green, blue, purple, gray. 0 when unknown.
u32 sources_color(Str text);

// The password of a ~/.pgpass entry (or $PGPASSFILE) for these coordinates, copied into out
// (NUL-terminated). False when there is no file, no line matches, or the file can be read by
// others than its owner (then *warning says so, as libpq does).
bool sources_pgpass(const char *path, const char *host, u16 port, const char *database,
                    const char *user, char *out, usize cap, const char **warning);
// The path of the password file: $PGPASSFILE, else ~/.pgpass.
const char *sources_pgpass_path(char *buf, usize cap);

typedef enum SecretStatus {
    SECRET_FOUND,   // out holds it
    SECRET_MISSING, // nothing found: ask the person (or try without)
    SECRET_FAILED,  // the reference could not be read; error says why
} SecretStatus;

// Where the password of a source is, read now: `op read` (which may ask the person to unlock
// 1Password, so this blocks for up to a minute: call it off the main thread), the environment,
// or the password file. out is wiped by the caller once used.
SecretStatus sources_resolve(const DataSource *s, char *out, usize cap, char *error,
                             usize error_cap);
// The program run for "op://" references: "op" (found on the PATH Wye searches) unless the
// tests give a stand-in. Not for anything else.
void sources_set_op_program(const char *path);

#endif
