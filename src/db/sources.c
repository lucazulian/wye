#include "db/sources.h"

#include "base/secret.h"
#include "platform/os.h"
#include "platform/process.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

u32 sources_color(Str text) {
    static const struct {
        const char *name;
        u32 rgba;
    } k_colors[] = {
        {"red", 0xe05561ff},  {"orange", 0xe0904aff}, {"yellow", 0xd8b44cff}, {"green", 0x6cb36cff},
        {"blue", 0x4f9ee0ff}, {"purple", 0xb07ad8ff}, {"gray", 0x8a8f98ff},   {"grey", 0x8a8f98ff},
    };
    for (usize i = 0; i < ARRAY_LEN(k_colors); i++)
        if (str_eq(text, str_from_cstr(k_colors[i].name))) return k_colors[i].rgba;
    if (text.len == 7 && text.ptr[0] == '#') {
        u32 v = 0;
        for (usize i = 1; i < 7; i++) {
            char c = text.ptr[i];
            u32 d = c >= '0' && c <= '9'   ? (u32)(c - '0')
                    : c >= 'a' && c <= 'f' ? (u32)(c - 'a' + 10)
                    : c >= 'A' && c <= 'F' ? (u32)(c - 'A' + 10)
                                           : 99;
            if (d > 15) return 0;
            v = v << 4 | d;
        }
        return v << 8 | 0xff;
    }
    return 0;
}

bool sources_driver_parse(Str name, SqlDialect *out) {
    static const struct {
        const char *name;
        SqlDialect dialect;
    } k_drivers[] = {
        {"postgres", SQL_POSTGRES}, {"postgresql", SQL_POSTGRES}, {"mysql", SQL_MYSQL},
        {"mariadb", SQL_MYSQL},     {"sqlserver", SQL_SQLSERVER}, {"sqlite", SQL_SQLITE},
    };
    for (usize i = 0; i < ARRAY_LEN(k_drivers); i++) {
        if (str_eq(name, str_from_cstr(k_drivers[i].name))) {
            *out = k_drivers[i].dialect;
            return true;
        }
    }
    return false;
}

static void copy_str(char *dst, usize cap, const JsonValue *v) {
    Str s = json_str(v, S(""));
    snprintf(dst, cap, "%.*s", (int)MIN(s.len, cap - 1), s.ptr);
}

static void load_one(DataSource *d, Str name, const JsonValue *v, bool project) {
    memset(d, 0, sizeof *d);
    snprintf(d->name, sizeof d->name, "%.*s", (int)MIN(name.len, sizeof d->name - 1), name.ptr);
    d->project = project;
    d->port = 5432;
    d->sslmode = DB_SSL_PREFER;
    d->read_only = true;
    snprintf(d->host, sizeof d->host, "localhost");
    if (!v || v->type != JSON_OBJECT) {
        snprintf(d->error, sizeof d->error, "\"%s\" is not an object", d->name);
        return;
    }
    Str driver = json_str(json_get(v, "driver"), S("postgres"));
    if (!sources_driver_parse(driver, &d->driver)) {
        snprintf(d->error, sizeof d->error,
                 "driver \"%.*s\" is not one of postgres, mysql, mariadb, sqlserver, sqlite",
                 (int)MIN(driver.len, 40), driver.ptr);
    }
    if (d->driver == SQL_SQLITE) {
        copy_str(d->file, sizeof d->file, json_get(v, "file"));
        if (!d->file[0] && !d->error[0])
            snprintf(d->error, sizeof d->error,
                     "a SQLite source needs \"file\": the database file");
    }
    if (json_get(v, "host")) copy_str(d->host, sizeof d->host, json_get(v, "host"));
    u16 default_port = d->driver == SQL_MYSQL ? 3306 : d->driver == SQL_SQLSERVER ? 1433 : 5432;
    i64 port = json_int(json_get(v, "port"), default_port);
    d->port = (u16)CLAMP(port, 1, 65535);
    copy_str(d->database, sizeof d->database, json_get(v, "database"));
    copy_str(d->user, sizeof d->user, json_get(v, "user"));
    if (!d->user[0] && d->driver == SQL_SQLSERVER && !d->error[0])
        snprintf(d->error, sizeof d->error,
                 "a SQL Server source needs \"user\": a SQL Server login (Windows logins are "
                 "not supported)");
    if (!d->user[0]) {
        const char *who = getenv("USER");
        snprintf(d->user, sizeof d->user, "%s", who ? who : "postgres");
    }
    // libpq's default; the other servers have a default database of the login's own.
    if (!d->database[0] && d->driver == SQL_POSTGRES)
        snprintf(d->database, sizeof d->database, "%s", d->user);
    Str password = json_str(json_get(v, "password"), S(""));
    if (str_starts_with(password, S("op://"))) {
        d->secret = SECRET_OP;
        snprintf(d->secret_ref, sizeof d->secret_ref, "%.*s",
                 (int)MIN(password.len, sizeof d->secret_ref - 1), password.ptr);
    } else if (password.len > 1 && password.ptr[0] == '$') {
        d->secret = SECRET_ENV;
        snprintf(d->secret_ref, sizeof d->secret_ref, "%.*s",
                 (int)MIN(password.len - 1, sizeof d->secret_ref - 1), password.ptr + 1);
    } else if (password.len) {
        // Not even kept: the error says what to write instead.
        snprintf(d->error, sizeof d->error,
                 "a password cannot be written in the settings: give \"op://Vault/Item/field\", "
                 "\"$VARIABLE\", or leave it out to use ~/.pgpass or be asked");
    }
    Str mode = json_str(json_get(v, "sslmode"), S("prefer"));
    if (!db_ssl_mode_parse(mode, &d->sslmode) && !d->error[0])
        snprintf(d->error, sizeof d->error,
                 "sslmode \"%.*s\" is not one of disable, allow, "
                 "prefer, require, verify-ca, verify-full",
                 (int)MIN(mode.len, 30), mode.ptr);
    copy_str(d->sslrootcert, sizeof d->sslrootcert, json_get(v, "sslrootcert"));
    d->read_only = json_bool(json_get(v, "read_only"), true);
    d->production = json_bool(json_get(v, "production"), false);
    Str color = json_str(json_get(v, "color"), S(""));
    d->color = color.len ? sources_color(color) : 0;
    if (!d->color && d->production) d->color = sources_color(S("red"));
    const JsonValue *schemas = json_get(v, "schemas");
    for (u32 i = 0; schemas && schemas->type == JSON_ARRAY && i < schemas->item_count &&
                    d->schema_count < SOURCE_MAX_SCHEMAS;
         i++) {
        Str s = json_str(schemas->items[i], S(""));
        if (!s.len) continue;
        snprintf(d->schemas[d->schema_count++], sizeof d->schemas[0], "%.*s", (int)MIN(s.len, 63),
                 s.ptr);
    }
    i64 timeout = json_int(json_get(v, "connect_timeout"), 10);
    d->connect_timeout_ms = (u32)CLAMP(timeout, 1, 300) * 1000;
    i64 max_mb = json_int(json_get(v, "max_result_mb"), 256);
    d->max_result_bytes = MB(CLAMP(max_mb, 1, 4096));
    const JsonValue *ssh = json_get(v, "ssh");
    if (ssh && ssh->type == JSON_OBJECT) {
        copy_str(d->ssh.host, sizeof d->ssh.host, json_get(ssh, "host"));
        copy_str(d->ssh.user, sizeof d->ssh.user, json_get(ssh, "user"));
        d->ssh.port = (u16)CLAMP(json_int(json_get(ssh, "port"), 22), 1, 65535);
        d->ssh.on = d->ssh.host[0] != 0;
        // ssh reads its own options from a host name it is given: one starting with '-'
        // would be read as an option.
        if (d->ssh.host[0] == '-' || d->ssh.user[0] == '-') {
            d->ssh.on = false;
            if (!d->error[0])
                snprintf(d->error, sizeof d->error, "ssh host and user cannot start with '-'");
        }
    }
}

void sources_load(DataSources *out, const JsonValue *obj, bool project) {
    if (!obj || obj->type != JSON_OBJECT) return;
    for (u32 i = 0; i < obj->member_count && i < 256; i++) {
        DataSource d;
        load_one(&d, obj->members[i].key, obj->members[i].value, project);
        i32 at = sources_find(out, str_from_cstr(d.name));
        if (at >= 0)
            out->items[at] = d;
        else
            array_push(out, d);
    }
}

i32 sources_find(const DataSources *s, Str name) {
    for (usize i = 0; i < s->len; i++)
        if (str_eq(str_from_cstr(s->items[i].name), name)) return (i32)i;
    return -1;
}

DbConnect sources_connect_options(const DataSource *s) {
    DbConnect o = {0};
    o.driver = s->driver;
    o.host = s->host;
    o.port = s->port;
    o.database = s->driver == SQL_SQLITE ? s->file : s->database;
    o.user = s->user;
    o.application_name = "Wye";
    o.sslmode = s->sslmode;
    o.sslrootcert = s->sslrootcert;
    o.read_only = s->read_only;
    o.max_result_bytes = s->max_result_bytes;
    o.connect_timeout_ms = s->connect_timeout_ms;
    return o;
}

// --- the password file -----------------------------------------------------------------

const char *sources_pgpass_path(char *buf, usize cap) {
    const char *env = getenv("PGPASSFILE");
    if (env && *env) {
        snprintf(buf, cap, "%s", env);
        return buf;
    }
    const char *home = getenv("HOME");
    snprintf(buf, cap, "%s/.pgpass", home ? home : "");
    return buf;
}

// One field of a line, with "\:" and "\\" unescaped, into out. Returns where the next starts.
static usize pgpass_field(Str line, usize at, char *out, usize cap, bool last) {
    usize o = 0;
    while (at < line.len) {
        char c = line.ptr[at];
        if (c == ':' && !last) {
            at++;
            break;
        }
        if (c == '\\' && at + 1 < line.len) c = line.ptr[++at];
        if (o + 1 < cap) out[o++] = c;
        at++;
    }
    out[o] = 0;
    return at;
}

static bool pgpass_match(const char *field, const char *value) {
    return !strcmp(field, "*") || !strcmp(field, value);
}

bool sources_pgpass(const char *path, const char *host, u16 port, const char *database,
                    const char *user, char *out, usize cap, const char **warning) {
    *warning = NULL;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return false;
    if (st.st_mode & (S_IRWXG | S_IRWXO)) {
        *warning = "the password file can be read by others than its owner: it is ignored "
                   "(chmod 600 it)";
        return false;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool found = false;
    if (os_read_file(scratch.arena, path, &text)) {
        char port_text[8];
        snprintf(port_text, sizeof port_text, "%u", (unsigned)port);
        // libpq matches a Unix socket connection as "localhost".
        const char *h = host[0] == '/' ? "localhost" : host;
        usize i = 0;
        while (i < text.len && !found) {
            usize end = i;
            while (end < text.len && text.ptr[end] != '\n') end++;
            Str line = {text.ptr + i, end - i};
            if (line.len && line.ptr[line.len - 1] == '\r') line.len--;
            i = end + 1;
            if (!line.len || line.ptr[0] == '#') continue;
            char f[4][256], pw[1024];
            usize at = 0;
            for (int k = 0; k < 4; k++) at = pgpass_field(line, at, f[k], sizeof f[k], false);
            pgpass_field(line, at, pw, sizeof pw, true);
            if (pgpass_match(f[0], h) && pgpass_match(f[1], port_text) &&
                pgpass_match(f[2], database) && pgpass_match(f[3], user)) {
                snprintf(out, cap, "%s", pw);
                found = true;
            }
            crypto_wipe(pw, sizeof pw);
        }
        crypto_wipe((void *)text.ptr, text.len);
    }
    scratch_end(scratch);
    return found;
}

// --- resolving -------------------------------------------------------------------------

static char g_op_program[1024] = "op";

void sources_set_op_program(const char *path) {
    snprintf(g_op_program, sizeof g_op_program, "%s", path && *path ? path : "op");
}

SecretStatus sources_resolve(const DataSource *s, char *out, usize cap, char *error,
                             usize error_cap) {
    error[0] = 0;
    out[0] = 0;
    switch (s->secret) {
    case SECRET_OP: {
        // argv, not a shell: the reference is one argument whatever it holds. The value comes
        // back on a pipe, never on a command line or in another process's environment.
        char *argv[] = {g_op_program, "read", "--no-newline", (char *)s->secret_ref, NULL};
        usize len = 0;
        char err[512];
        int code = process_capture(argv, out, cap - 1, &len, err, sizeof err, 60000);
        if (code != 0) {
            crypto_wipe(out, cap);
            char *nl = strchr(err, '\n');
            if (nl) *nl = 0;
            snprintf(error, error_cap, "op read %s: %s", s->secret_ref,
                     err[0]     ? err
                     : code < 0 ? "the 1Password CLI (op) did not run or did not answer in time"
                                : "failed");
            return SECRET_FAILED;
        }
        // Some versions add a newline despite --no-newline.
        while (len && (out[len - 1] == '\n' || out[len - 1] == '\r')) len--;
        out[len] = 0;
        return SECRET_FOUND;
    }
    case SECRET_ENV: {
        const char *v = getenv(s->secret_ref);
        if (!v || !*v) {
            snprintf(error, error_cap, "the environment variable %s is not set", s->secret_ref);
            return SECRET_FAILED;
        }
        snprintf(out, cap, "%s", v);
        return SECRET_FOUND;
    }
    default: {
        char path[1024];
        const char *warning = NULL;
        sources_pgpass_path(path, sizeof path);
        if (s->driver != SQL_POSTGRES) return SECRET_MISSING; // the password file is libpq's
        if (sources_pgpass(path, s->host, s->port, s->database, s->user, out, cap, &warning))
            return SECRET_FOUND;
        if (warning) snprintf(error, error_cap, "%s: %s", path, warning);
        return SECRET_MISSING;
    }
    }
}
