// Data sources: the Database panel, the connections behind it and their passwords,
// the catalog it shows, DDL, and the Output tab. Grids are in grid.c, consoles in console.c;
// what the three share is in database.h.
#include "app/database.h"

#include "base/fuzzy.h"
#include "base/secret.h"
#include "db/sql.h"
#include "platform/os.h"
#include "platform/socket.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

typedef struct DbRow {
    u32 source;
    u64 serial; // 0: the source's own row
    u8 depth;
} DbRow;

static f32 row_height(const App *app) {
    return fontset_metrics(app->win->ui_fonts).line_height + px(app, g_look.row_padding);
}

Database *database_of(App *app) {
    return app->db;
}

DbSource *database_source(App *app, Str name) {
    Database *d = app->db;
    for (usize i = 0; d && i < d->sources.len; i++)
        if (str_eq(str_from_cstr(d->sources.items[i]->cfg.name), name)) return d->sources.items[i];
    return NULL;
}

Color database_source_color(const DbSource *s, bool *production) {
    if (production) *production = s->cfg.production;
    if (s->cfg.color) return color_rgb(s->cfg.color >> 8);
    return s->cfg.production ? g_theme.bad : (Color){0, 0, 0, 0};
}

// --- passwords, off the main thread --------------------------------------------------------

struct SecretJob {
    pthread_mutex_t lock;
    bool done, abandoned;
    DataSource cfg;  // a copy: the source may be reconfigured meanwhile
    u16 tunnel_port; // when not 0, wait until the tunnel listens there
    SecretStatus status;
    char secret[1024];
    char error[256];
    Window *window;
};

static void job_free(SecretJob *j) {
    crypto_wipe(j->secret, sizeof j->secret);
    pthread_mutex_destroy(&j->lock);
    free(j);
}

// Whether something listens on the local end of a tunnel yet.
static bool port_open(u16 port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(0x7f000001);
    bool ok = connect(fd, (struct sockaddr *)&a, sizeof a) == 0;
    close(fd);
    return ok;
}

static void *secret_thread(void *arg) {
    SecretJob *j = arg;
    j->status = sources_resolve(&j->cfg, j->secret, sizeof j->secret, j->error, sizeof j->error);
    if (j->tunnel_port && j->status != SECRET_FAILED) {
        u64 end = os_now_ns() + 15000000000ull;
        while (!port_open(j->tunnel_port) && os_now_ns() < end) os_sleep_ms(50);
        if (!port_open(j->tunnel_port)) {
            j->status = SECRET_FAILED;
            snprintf(j->error, sizeof j->error,
                     "the SSH tunnel to %s did not open within 15 s (see `ssh %s` in a terminal)",
                     j->cfg.ssh.host, j->cfg.ssh.host);
        }
    }
    pthread_mutex_lock(&j->lock);
    j->done = true;
    bool abandoned = j->abandoned;
    if (!abandoned) platform_wake(); // under the lock: the window outlives an abandon
    pthread_mutex_unlock(&j->lock);
    if (abandoned) job_free(j);
    return NULL;
}

static void job_abandon(SecretJob *j) {
    if (!j) return;
    pthread_mutex_lock(&j->lock);
    bool done = j->done;
    j->abandoned = true;
    pthread_mutex_unlock(&j->lock);
    if (done) job_free(j);
}

// --- SSH tunnels -------------------------------------------------------------------------

static u16 free_port(void) {
    u16 port = 0;
    int fd = socket_listen("127.0.0.1", 0, &port);
    if (fd >= 0) close(fd);
    return port;
}

static void tunnel_stop(DbSource *s) {
    if (!s->tunnel) return;
    process_stop(s->tunnel, 500);
    s->tunnel = NULL;
    s->tunnel_port = 0;
}

static bool tunnel_start(App *app, DbSource *s, char *error, usize cap) {
    if (s->tunnel) return true;
    UNUSED(app);
    u16 port = free_port();
    if (!port) {
        snprintf(error, cap, "no free local port for the SSH tunnel");
        return false;
    }
    char forward[400], dest[400], sshport[16];
    snprintf(forward, sizeof forward, "127.0.0.1:%u:%s:%u", port, s->cfg.host, s->cfg.port);
    if (s->cfg.ssh.user[0])
        snprintf(dest, sizeof dest, "%s@%s", s->cfg.ssh.user, s->cfg.ssh.host);
    else
        snprintf(dest, sizeof dest, "%s", s->cfg.ssh.host);
    snprintf(sshport, sizeof sshport, "%u", s->cfg.ssh.port ? s->cfg.ssh.port : 22);
    // The person's own configuration and agent; no password prompt (there is no terminal).
    char *argv[] = {
        "ssh",           "-N", "-L", forward, "-p", sshport, "-o", "ExitOnForwardFailure=yes", "-o",
        "BatchMode=yes", "--", dest, NULL};
    s->tunnel = process_start(argv, NULL, NULL, NULL, NULL);
    if (!s->tunnel) {
        snprintf(error, cap, "cannot start ssh: %s", strerror(errno));
        return false;
    }
    os_child_named(process_pid(s->tunnel), "SSH tunnel");
    s->tunnel_port = port;
    return true;
}

// --- links -------------------------------------------------------------------------------

static void wake_window(void *user) {
    platform_wake();
}

static bool source_usable(App *app, DbSource *s, char *why, usize cap) {
    if (s->cfg.error[0]) {
        snprintf(why, cap, "%s", s->cfg.error);
        return false;
    }
    if (s->cfg.project && !config_is_trusted(str_from_cstr(app->root))) {
        snprintf(why, cap,
                 "the project's data sources are used once the folder is trusted "
                 "(Help > Trust This Folder)");
        return false;
    }
    return true;
}

static void link_fail(DbLink *link, const char *why) {
    link->state = LINK_FAILED;
    snprintf(link->error, sizeof link->error, "%s", why);
}

// db_open with the password in `secret` (wiped by db_open), or none.
static void link_open(App *app, DbSource *s, DbLink *link, char *secret) {
    DbConnect o = sources_connect_options(&s->cfg);
    o.application_name = "Wye";
    char file[2048];
    if (s->cfg.driver == SQL_SQLITE && s->cfg.file[0] != '/') {
        snprintf(file, sizeof file, "%s/%s", app->root, s->cfg.file);
        o.database = file;
    }
    if (s->tunnel) {
        o.host = "127.0.0.1";
        o.port = s->tunnel_port;
        o.tls_host = s->cfg.host;
    }
    link->conn = db_open(&o, secret, wake_window, app->win->window);
    link->state = LINK_CONNECTING;
    link->error[0] = 0;
}

bool database_link_start(App *app, DbSource *s, DbLink *link) {
    if (link->state == LINK_READY || link->state == LINK_CONNECTING ||
        link->state == LINK_RESOLVING || link->state == LINK_ASKING)
        return true;
    char why[256];
    if (!source_usable(app, s, why, sizeof why)) {
        link_fail(link, why);
        return false;
    }
    if (s->cfg.ssh.on && !tunnel_start(app, s, why, sizeof why)) {
        link_fail(link, why);
        return false;
    }
    link->asked = false;
    SecretJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    pthread_mutex_init(&j->lock, NULL);
    j->cfg = s->cfg;
    j->tunnel_port = s->tunnel_port;
    j->window = app->win->window;
    // A password the person typed is used as it is; references are read on a thread.
    if (s->typed && !s->tunnel) {
        j->status = SECRET_FOUND;
        memcpy(j->secret, s->typed, MIN(s->typed_len + 1, sizeof j->secret - 1));
        j->done = true;
    } else {
        if (s->typed) j->cfg.secret = SECRET_NONE; // only the tunnel is waited for
        pthread_t t;
        if (pthread_create(&t, NULL, secret_thread, j) != 0) {
            job_free(j);
            link_fail(link, "cannot start a thread");
            return false;
        }
        pthread_detach(t);
    }
    link->job = j;
    link->state = LINK_RESOLVING;
    link->error[0] = 0;
    app->dirty = true;
    return true;
}

static void pending_free(DbPending *p) {
    free(p->error);
    p->error = NULL;
}

void database_link_close(App *app, DbLink *link) {
    UNUSED(app);
    job_abandon(link->job);
    link->job = NULL;
    if (link->conn) db_close(link->conn);
    link->conn = NULL;
    for (usize i = 0; i < link->pending.len; i++) pending_free(&link->pending.items[i]);
    array_free(&link->pending);
    link->state = LINK_IDLE;
}

u64 database_link_run(App *app, DbLink *link, const PgQuery *q, DbPending pending) {
    UNUSED(app);
    if (!link->conn) return 0;
    pending.request = db_run(link->conn, q);
    pending.error = NULL;
    array_push(&link->pending, pending);
    return pending.request;
}

static DbPending *pending_of(DbLink *link, u64 request) {
    for (usize i = 0; i < link->pending.len; i++)
        if (link->pending.items[i].request == request) return &link->pending.items[i];
    return NULL;
}

static bool node_pending(DbLink *link, u64 serial) {
    for (usize i = 0; i < link->pending.len; i++)
        if (link->pending.items[i].kind == WAIT_CATALOG && link->pending.items[i].serial == serial)
            return true;
    return false;
}

bool database_node_pending(DbSource *s, u64 serial) {
    return node_pending(&s->link, serial);
}

// The password picker: every link of the source that waits for it gets it.

static void password_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    DbSource *s = database_source(app, str_from_cstr(app->win->asked.source));
    if (!s) return;
    if (s->typed) {
        crypto_wipe(s->typed, s->typed_len);
        free(s->typed);
    }
    s->typed = calloc(1, text.len + 1);
    ASSERT(s->typed);
    memcpy(s->typed, text.ptr, text.len);
    s->typed_len = text.len;
    char copy[1024];
    // Every link of the source that asked: the source's own and its consoles'.
    DbLink *links[65];
    u32 n = 0;
    links[n++] = &s->link;
    Database *d = app->db;
    for (usize i = 0; i < d->consoles.len && n < ARRAY_LEN(links); i++) {
        Console *c = d->consoles.items[i];
        if (console_source(app, c) == s) links[n++] = console_link(c);
    }
    for (u32 i = 0; i < n; i++) {
        if (links[i]->state != LINK_ASKING) continue;
        snprintf(copy, sizeof copy, "%.*s", (int)MIN(text.len, sizeof copy - 1), text.ptr);
        link_open(app, s, links[i], copy);
        crypto_wipe(copy, sizeof copy);
    }
}

static void ask_password(App *app, DbSource *s, DbLink *link) {
    link->state = LINK_ASKING;
    if (app->win->picker.open && app->win->picker.kind == PICK_SECRET) return; // already asking
    snprintf(app->win->asked.source, sizeof app->win->asked.source, "%s", s->cfg.name);
    char title[160];
    snprintf(title, sizeof title,
             "Password of %s@%s for \"%s\" (kept in memory until it is "
             "disconnected)",
             s->cfg.user, s->cfg.host, s->cfg.name);
    picker_open(app, PICK_SECRET, title, password_answer);
}

// A finished password job: connect, or ask, or say why not.
static void link_resolved(App *app, DbSource *s, DbLink *link) {
    SecretJob *j = link->job;
    pthread_mutex_lock(&j->lock);
    bool done = j->done;
    pthread_mutex_unlock(&j->lock);
    if (!done) return;
    link->job = NULL;
    if (j->status == SECRET_FAILED) {
        link_fail(link, j->error);
    } else if (j->status == SECRET_FOUND) {
        link_open(app, s, link, j->secret);
    } else if (s->typed) {
        char copy[1024];
        snprintf(copy, sizeof copy, "%s", s->typed);
        link_open(app, s, link, copy);
        crypto_wipe(copy, sizeof copy);
    } else {
        // Nothing found: try without (trust, peer), and ask if the server wants one.
        link_open(app, s, link, NULL);
    }
    job_free(j);
    app->dirty = true;
}

// --- the catalog -------------------------------------------------------------------------

static void load_node(App *app, DbSource *s, CatNode *n) {
    if (s->link.state != LINK_READY && s->link.state != LINK_CONNECTING) {
        database_link_start(app, s, &s->link);
        return; // loaded once connected (expanded nodes are looked at then)
    }
    CatQuery qs[3];
    u32 count = catalog_loads(n, qs);
    if (!count || node_pending(&s->link, n->serial)) return;
    ArenaMark scratch = scratch_begin(NULL);
    for (u32 i = 0; i < count; i++) {
        PgQuery q;
        catalog_query(&s->catalog, n, qs[i], scratch.arena, &q);
        database_link_run(app, &s->link, &q,
                          (DbPending){.kind = WAIT_CATALOG, .serial = n->serial, .query = qs[i]});
    }
    scratch_end(scratch);
}

// Expanded nodes that are not loaded yet: after connecting, and after a refresh.
static void load_expanded(App *app, DbSource *s, CatNode *n) {
    if (!n->expanded && n != s->catalog.root) return;
    if (!n->loaded && !n->error) load_node(app, s, n);
    for (usize i = 0; i < n->children.len; i++) load_expanded(app, s, n->children.items[i]);
}

static void catalog_reset(DbSource *s) {
    if (s->catalog_ready) catalog_free(&s->catalog);
    // A SQLite database is its file: the catalog names it by the file's name.
    catalog_init(&s->catalog, s->cfg.name,
                 s->cfg.driver == SQL_SQLITE ? s->cfg.file : s->cfg.database);
    s->catalog.dialect = s->cfg.driver;
    for (u32 i = 0; i < s->cfg.schema_count; i++)
        snprintf(s->catalog.schemas[i], sizeof s->catalog.schemas[i], "%s", s->cfg.schemas[i]);
    s->catalog.schema_count = s->cfg.schema_count;
    s->catalog.root->expanded = s->expanded;
    s->catalog_ready = true;
}

static void show_table_ddl(App *app, DbSource *s, CatNode *n) {
    ArenaMark scratch = scratch_begin(NULL);
    Str ddl = catalog_table_ddl(&s->catalog, n, scratch.arena);
    char title[160];
    snprintf(title, sizeof title, "DDL %s · %s", n->name, s->cfg.name);
    database_show_text(app, title, ddl, true);
    scratch_end(scratch);
}

static void catalog_event(App *app, DbSource *s, const PgEvent *e, DbPending *p) {
    CatNode *n = catalog_find(&s->catalog, p->serial);
    switch (e->kind) {
    case PG_EV_COLUMNS:
        if (n) catalog_begin(&s->catalog, n, p->query);
        break;
    case PG_EV_ROWS:
        if (n) catalog_rows(&s->catalog, n, p->query, e->page);
        break;
    case PG_EV_DONE:
        if (!n) break;
        catalog_end(&s->catalog, n, p->query, p->error);
        // The database connected to opens by itself, and so does the only schema shown.
        if (p->query == CQ_DATABASES)
            for (usize i = 0; i < n->children.len; i++)
                if (n->children.items[i]->current) n->children.items[i]->expanded = true;
        if (p->query == CQ_SCHEMAS && n->children.len == 1) n->children.items[0]->expanded = true;
        load_expanded(app, s, s->catalog.root);
        if (s->ddl_wanted == n->serial && n->loaded) {
            s->ddl_wanted = 0;
            show_table_ddl(app, s, n);
        }
        app->dirty = true;
        break;
    default:
        break;
    }
}

static void ddl_event(App *app, DbSource *s, const PgEvent *e, DbPending *p) {
    CatNode *n = catalog_find(&s->catalog, p->serial);
    u32 col = n ? catalog_ddl_column(&s->catalog, n) : 0;
    if (e->kind == PG_EV_ROWS && n && e->page->rows && e->page->cols > col &&
        !e->page->nulls[col]) {
        ArenaMark scratch = scratch_begin(NULL);
        Str ddl = catalog_ddl_wrap(&s->catalog, n, e->page->cells[col], scratch.arena);
        char title[160];
        snprintf(title, sizeof title, "DDL %s · %s", n->name, s->cfg.name);
        database_show_text(app, title, ddl, true);
        scratch_end(scratch);
    }
    if (e->kind == PG_EV_DONE && p->error) app_set_status(app, "DDL: %s", p->error);
}

static void grid_event(App *app, const PgEvent *e, DbPending *p) {
    Grid *g = grid_find(app, p->grid);
    if (!g) return;
    if (p->kind == WAIT_EDIT) {
        grid_edit_event(app, g, e);
        return;
    }
    if (p->kind == WAIT_COUNT) {
        if (e->kind == PG_EV_ROWS && e->page->rows && e->page->cols) {
            char v[32];
            snprintf(v, sizeof v, "%.*s", (int)MIN(e->page->cells[0].len, 31),
                     e->page->cells[0].ptr);
            grid_count(g, strtoull(v, NULL, 10), S(""));
        }
        if (e->kind == PG_EV_DONE && p->error) grid_count(g, 0, str_from_cstr(p->error));
        return;
    }
    switch (e->kind) {
    case PG_EV_COLUMNS:
        grid_columns(g, e->columns, e->column_count);
        break;
    case PG_EV_ROWS:
        grid_rows(app, g, e->page);
        ((PgEvent *)e)->page = NULL; // the grid took it
        break;
    case PG_EV_COMPLETE:
        grid_complete(g, e->text, e->rows, e->truncated, e->elapsed_ns);
        break;
    case PG_EV_ERROR:
        grid_error(g, e->has_notice ? e->notice.message : e->text);
        break;
    case PG_EV_DONE:
        grid_done(app, g, p->kind);
        break;
    default:
        break;
    }
}

// What waits on a link that is gone hears it.
static void link_lost(App *app, DbSource *s, DbLink *link, Console *console, const char *why) {
    for (usize i = 0; i < link->pending.len; i++) {
        DbPending *p = &link->pending.items[i];
        if (p->kind == WAIT_GRID || p->kind == WAIT_COUNT || p->kind == WAIT_EDIT) {
            Grid *g = grid_find(app, p->grid);
            if (g) grid_lost(g, why);
        } else if (p->kind == WAIT_CATALOG && s) {
            CatNode *n = catalog_find(&s->catalog, p->serial);
            if (n) catalog_end(&s->catalog, n, p->query, why);
        }
        pending_free(p);
    }
    array_clear(&link->pending);
    if (console) console_link_lost(app, console, why);
}

// In the Output tab, and in the status bar on one line, since the Output tab may be behind
// another and the connection may be waiting on what the notice says.
static void session_notice(App *app, DbSource *s, const PgEvent *e) {
    Str severity = e->notice.severity.len ? e->notice.severity : S("NOTICE");
    Str msg = e->has_notice ? e->notice.message : e->text;
    database_output(app, "%s> %.*s: %.*s", s->cfg.name, STR_ARG(severity), STR_ARG(msg));
    char line[300];
    snprintf(line, sizeof line, "%.*s", (int)MIN(msg.len, sizeof line - 1), msg.ptr);
    for (char *p = line; *p; p++)
        if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    app_set_status(app, "%s: %s", s->cfg.name, line);
}

void database_link_poll(App *app, DbSource *s, DbLink *link, Console *console) {
    if (link->state == LINK_RESOLVING && link->job) link_resolved(app, s, link);
    if (link->state == LINK_ASKING &&
        !(app->win->picker.open && app->win->picker.kind == PICK_SECRET))
        link_fail(link, "no password was given");
    if (!link->conn) return;
    PgEvent e;
    while (db_poll(link->conn, &e)) {
        app->dirty = true;
        switch (e.kind) {
        case PG_EV_CONNECTED:
            link->state = LINK_READY;
            snprintf(link->version, sizeof link->version, "%.*s", (int)MIN(e.text.len, 63),
                     e.text.ptr);
            if (!console) {
                catalog_reset(s);
                load_expanded(app, s, s->catalog.root);
            }
            pg_event_free(&e);
            continue;
        case PG_EV_NEED_PASSWORD:
            pg_event_free(&e);
            // The connection fails right after this: ask, and connect again with the answer.
            db_close(link->conn);
            link->conn = NULL;
            // What was sent to that connection is not sent again to the next one.
            link_lost(app, s, link, console, "the server asked for a password: run it again");
            link->asked = true;
            ask_password(app, s, link);
            return;
        case PG_EV_FAILED:
        case PG_EV_LOST: {
            char why[256];
            snprintf(why, sizeof why, "%s%.*s", e.kind == PG_EV_LOST ? "connection lost: " : "",
                     (int)MIN(e.text.len, 200), e.text.ptr);
            // A typed password the server refused is forgotten, so the next attempt asks.
            if (e.kind == PG_EV_FAILED && e.has_notice && str_eq(e.notice.code, S("28P01")) &&
                s->typed) {
                crypto_wipe(s->typed, s->typed_len);
                free(s->typed);
                s->typed = NULL;
            }
            pg_event_free(&e);
            db_close(link->conn);
            link->conn = NULL;
            link_lost(app, s, link, console, why);
            link_fail(link, why);
            if (!console && s->catalog_ready) {
                free(s->catalog.root->error);
                s->catalog.root->error = NULL;
            }
            return;
        }
        case PG_EV_NOTICE:
            // A notice of the session itself, not of a statement: a bastion such as Warpgate
            // sends the link where the login is approved this way, while the connection waits.
            if (!e.request) {
                session_notice(app, s, &e);
                pg_event_free(&e);
                continue;
            }
            break;
        default:
            break;
        }
        DbPending *p = pending_of(link, e.request);
        if (!p) {
            pg_event_free(&e);
            continue;
        }
        if (e.kind == PG_EV_ERROR && !p->error) {
            Str msg = e.has_notice && e.notice.message.len ? e.notice.message : e.text;
            p->error = calloc(1, msg.len + 1);
            ASSERT(p->error);
            memcpy(p->error, msg.ptr, msg.len);
        }
        switch (p->kind) {
        case WAIT_CATALOG:
            catalog_event(app, s, &e, p);
            break;
        case WAIT_DDL:
            ddl_event(app, s, &e, p);
            break;
        case WAIT_GRID:
        case WAIT_COUNT:
        case WAIT_EDIT:
            grid_event(app, &e, p);
            break;
        case WAIT_CONSOLE:
            if (console) console_event(app, console, &e, p);
            break;
        case WAIT_QUIET:
            if (e.kind == PG_EV_DONE && p->error) app_set_status(app, "%s", p->error);
            break;
        }
        bool done = e.kind == PG_EV_DONE;
        u64 request = e.request;
        pg_event_free(&e);
        if (done) {
            p = pending_of(link, request); // a handler may have added requests
            if (p) {
                pending_free(p);
                array_remove(&link->pending, (usize)(p - link->pending.items));
            }
        }
    }
}

// --- configuration -----------------------------------------------------------------------

static void source_free(App *app, DbSource *s) {
    database_link_close(app, &s->link);
    tunnel_stop(s);
    if (s->catalog_ready) catalog_free(&s->catalog);
    if (s->typed) {
        crypto_wipe(s->typed, s->typed_len);
        free(s->typed);
    }
    free(s);
}

static void project_file(App *app, char *out, usize cap) {
    snprintf(out, cap, "%s/.wye/data_sources.json", app->root);
}

// The sources of the settings and of the project; those whose settings did not change keep
// their connection.
// A source that is replaced or taken away: its grids and its consoles hear it, and no console
// is left talking to the server the old settings named.
static void source_gone(App *app, DbSource *s, const char *why) {
    link_lost(app, s, &s->link, NULL, why);
    console_source_gone(app, s->cfg.name, why);
}

static void apply_sources(App *app, const DataSources *list) {
    Database *d = app->db;
    Array(DbSource *) next = {0};
    for (usize i = 0; i < list->len; i++) {
        const DataSource *cfg = &list->items[i];
        DbSource *keep = NULL;
        for (usize k = 0; k < d->sources.len; k++) {
            DbSource *old = d->sources.items[k];
            if (!old || strcmp(old->cfg.name, cfg->name)) continue;
            if (!memcmp(&old->cfg, cfg, sizeof *cfg)) {
                keep = old;
            } else {
                source_gone(app, old, "its settings changed: disconnected");
                source_free(app, old);
            }
            d->sources.items[k] = NULL;
            break;
        }
        if (!keep) {
            keep = calloc(1, sizeof *keep);
            ASSERT(keep);
            keep->cfg = *cfg;
            catalog_reset(keep);
        }
        array_push(&next, keep);
    }
    for (usize k = 0; k < d->sources.len; k++) {
        if (!d->sources.items[k]) continue;
        source_gone(app, d->sources.items[k], "it is no longer in the settings: disconnected");
        source_free(app, d->sources.items[k]);
    }
    array_free(&d->sources);
    d->sources.items = next.items;
    d->sources.len = next.len;
    d->sources.cap = next.cap;
    app->dirty = true;
}


static void reload(App *app) {
    Database *d = app->db;
    ArenaMark scratch = scratch_begin(NULL);
    DataSources list = {0};
    if (app->user_sources_text.len) {
        const JsonValue *v = json_parse(scratch.arena, app->user_sources_text, NULL);
        sources_load(&list, v, false);
    }
    char path[4200];
    project_file(app, path, sizeof path);
    d->project_mtime = os_file_info(path).mtime_ns;
    Str json;
    if (!app->no_project && os_read_file(scratch.arena, path, &json)) {
        const JsonValue *root = json_parse(scratch.arena, json, NULL);
        const JsonValue *v = json_get(root, "data_sources");
        DataSources project = {0};
        sources_load(&project, v ? v : root, true);
        // The person's own settings win over the project's for the same name.
        for (usize i = 0; i < project.len; i++)
            if (sources_find(&list, str_from_cstr(project.items[i].name)) < 0)
                array_push(&list, project.items[i]);
        array_free(&project);
    }
    apply_sources(app, &list);
    array_free(&list);
    scratch_end(scratch);
}

void database_configure(App *app, const JsonValue *settings) {
    if (!app->db) return;
    free((void *)app->user_sources_text.ptr);
    app->user_sources_text = (Str){0};
    // Not kept as it is: the settings' arena goes; written again as text.
    const JsonValue *sources = json_get(settings, "data_sources");
    if (sources) {
        ByteBuf out = {0};
        JsonWriter w = json_writer(&out);
        json_write_value(&w, sources);
        app->user_sources_text = (Str){(const char *)out.items, out.len};
    }
    reload(app);
}

void database_init(App *app) {
    app->db = calloc(1, sizeof *app->db);
    ASSERT(app->db);
    app->db->next_id = 1;
}

void database_shutdown(App *app) {
    Database *d = app->db;
    if (!d) return;
    console_shutdown(app);
    for (usize i = 0; i < d->sources.len; i++) source_free(app, d->sources.items[i]);
    array_free(&d->sources);
    array_free(&d->grids);
    for (u32 i = 0; i < d->history_len; i++) free(d->history[i].sql);
    free(d->history);
    free(d->rows);
    free((void *)app->user_sources_text.ptr);
    app->user_sources_text = (Str){0};
    free(d);
    app->db = NULL;
    // Connection threads end on their own; at exit they are given a moment.
    db_wait_all(1000);
}

void database_doc_dropped(App *app, OpenDoc *od) {
    Database *d = app->db;
    if (!d) return;
    if (d->output == od) d->output = NULL;
    Console *c = console_bound(app, od);
    if (c) console_free(app, c);
}

void database_tick(App *app) {
    Database *d = app->db;
    if (!d) return;
    // The project's file is read again when it changes (and once the folder is trusted).
    if (app->now_ns - d->file_checked_ns > 1000000000ull) {
        d->file_checked_ns = app->now_ns;
        char path[4200];
        project_file(app, path, sizeof path);
        if (os_file_info(path).mtime_ns != d->project_mtime) reload(app);
    }
    for (usize i = 0; i < d->sources.len; i++) {
        DbSource *s = d->sources.items[i];
        database_link_poll(app, s, &s->link, NULL);
    }
    grid_tick(app);
    console_tick(app);
}

// --- the panel ---------------------------------------------------------------------------

static bool expandable(const CatNode *n) {
    switch (n->kind) {
    case CAT_ROOT:
    case CAT_SCHEMA:
    case CAT_GROUP:
    case CAT_TABLE:
    case CAT_PARTITIONED:
    case CAT_VIEW:
    case CAT_MATVIEW:
    case CAT_FOREIGN:
        return true;
    case CAT_DATABASE:
        return n->current;
    default:
        return false;
    }
}

static void push_row(Database *d, u32 source, u64 serial, u8 depth) {
    if (d->row_count == d->row_cap) {
        d->row_cap = d->row_cap ? d->row_cap * 2 : 64;
        d->rows = realloc(d->rows, d->row_cap * sizeof *d->rows);
        ASSERT(d->rows);
    }
    d->rows[d->row_count++] = (DbRow){source, serial, depth};
}

// Whether the filter matches the node or something loaded below it.
static bool matches(const CatNode *n, Str filter) {
    i32 score;
    if (fuzzy_match(filter, str_from_cstr(n->name), &score, NULL)) return true;
    for (usize i = 0; i < n->children.len; i++)
        if (matches(n->children.items[i], filter)) return true;
    return false;
}

static void add_rows(Database *d, u32 source, const CatNode *n, u8 depth, Str filter) {
    for (usize i = 0; i < n->children.len; i++) {
        const CatNode *c = n->children.items[i];
        if (filter.len && !matches(c, filter)) continue;
        push_row(d, source, c->serial, depth);
        if ((c->expanded || filter.len) && depth < 12) add_rows(d, source, c, depth + 1, filter);
    }
}

static void panel_rows(App *app) {
    Database *d = app->db;
    d->row_count = 0;
    Str filter = str_from_cstr(d->filter);
    for (usize i = 0; i < d->sources.len; i++) {
        DbSource *s = d->sources.items[i];
        i32 score;
        bool self = !filter.len || fuzzy_match(filter, str_from_cstr(s->cfg.name), &score, NULL);
        if (!self && !(s->catalog_ready && matches(s->catalog.root, filter))) continue;
        push_row(d, (u32)i, 0, 0);
        if ((s->expanded || filter.len) && s->catalog_ready)
            add_rows(d, (u32)i, s->catalog.root, 1, filter);
    }
    if (d->selected >= d->row_count) d->selected = d->row_count ? d->row_count - 1 : 0;
}

static DbSource *row_source(App *app, const DbRow *r) {
    return r && r->source < app->db->sources.len ? app->db->sources.items[r->source] : NULL;
}

static CatNode *row_node(App *app, const DbRow *r) {
    DbSource *s = row_source(app, r);
    if (!s || !s->catalog_ready) return NULL;
    return r->serial ? catalog_find(&s->catalog, r->serial) : s->catalog.root;
}

static const DbRow *selected_row(App *app) {
    Database *d = app->db;
    panel_rows(app);
    return d->selected < d->row_count ? &d->rows[d->selected] : NULL;
}

static const char *kind_label(const CatNode *n) {
    switch (n->kind) {
    case CAT_VIEW:
        return "view";
    case CAT_MATVIEW:
        return "materialized view";
    case CAT_FOREIGN:
        return "foreign table";
    case CAT_PARTITIONED:
        return "partitioned";
    case CAT_SEQUENCE:
        return "sequence";
    case CAT_PROCEDURE:
        return "procedure";
    case CAT_AGGREGATE:
        return "aggregate";
    default:
        return NULL;
    }
}

static void draw_source_row(App *app, DbSource *s, RectF row, f32 baseline, f32 pad) {
    Renderer *r = app->win->renderer;
    bool prod;
    Color stripe = database_source_color(s, &prod);
    if (stripe.a > 0) gfx_rect(r, (RectF){row.x, row.y, MAX(3, px(app, 3)), row.h}, stripe);
    f32 x = row.x + pad;
    ui_disclosure(app, x, row.y + row.h * 0.5f, px(app, 4), s->expanded, g_theme.dim);
    x += px(app, 12);
    // A dot: green when connected, amber while connecting, red after a failure.
    f32 dot = px(app, 7);
    Color dc = s->link.state == LINK_READY    ? g_theme.good
               : s->link.state == LINK_FAILED ? g_theme.bad
               : s->link.state == LINK_IDLE   ? g_theme.dim
                                              : g_theme.warn;
    if (s->link.state == LINK_IDLE)
        gfx_rect_styled(r, (RectF){x, row.y + (row.h - dot) * 0.5f, dot, dot}, color_alpha(dc, 0),
                        dot * 0.5f, ui_hair(app), dc);
    else
        gfx_rect_styled(r, (RectF){x, row.y + (row.h - dot) * 0.5f, dot, dot}, dc, dot * 0.5f, 0,
                        dc);
    x += dot + px(app, 6);
    f32 right = row.x + row.w - pad;
    x = draw_text(r, app->win->ui_fonts, str_from_cstr(s->cfg.name), x, baseline,
                  s->cfg.error[0] ? g_theme.bad : g_theme.text, row.x, right);
    char detail[128] = "";
    const char *state = s->link.state == LINK_RESOLVING    ? "password…"
                        : s->link.state == LINK_ASKING     ? "password?"
                        : s->link.state == LINK_CONNECTING ? "connecting…"
                                                           : NULL;
    if (s->cfg.error[0] || s->link.state == LINK_FAILED)
        snprintf(detail, sizeof detail, "%s", s->cfg.error[0] ? s->cfg.error : s->link.error);
    else if (state)
        snprintf(detail, sizeof detail, "%s", state);
    else if (s->link.state == LINK_READY)
        snprintf(detail, sizeof detail, "pg %.*s", (int)strcspn(s->link.version, " ("),
                 s->link.version);
    if (prod) {
        Str tag = S("PROD");
        f32 w = text_width(app->win->ui_fonts, tag);
        draw_text(r, app->win->ui_fonts, tag, right - w, baseline, g_theme.bad, row.x, right);
        right -= w + px(app, 8);
    }
    if (detail[0]) {
        bool bad = s->cfg.error[0] || s->link.state == LINK_FAILED;
        draw_text(r, app->win->ui_fonts, str_from_cstr(detail), x + px(app, 8), baseline,
                  bad ? g_theme.bad : g_theme.dim, row.x, right);
    }
}

static void draw_node_row(App *app, const CatNode *n, RectF row, f32 baseline, f32 x) {
    Renderer *r = app->win->renderer;
    f32 right = row.x + row.w - px(app, 10);
    if (expandable(n))
        ui_disclosure(app, x, row.y + row.h * 0.5f, px(app, 4), n->expanded, g_theme.dim);
    x += px(app, 12);
    Color name_color = n->kind == CAT_GROUP                     ? g_theme.dim
                       : n->kind == CAT_COLUMN                  ? g_theme.text
                       : n->kind == CAT_DATABASE && !n->current ? g_theme.dim
                                                                : g_theme.text;
    x = draw_text(r, app->win->ui_fonts, str_from_cstr(n->name), x, baseline, name_color, row.x,
                  right);
    char detail[200] = "";
    if (n->error)
        snprintf(detail, sizeof detail, "%s", n->error);
    else if (n->loading && n->expanded)
        snprintf(detail, sizeof detail, "loading…");
    else if (n->kind == CAT_GROUP && n->loaded)
        snprintf(detail, sizeof detail, "%zu", n->children.len);
    else if (n->kind == CAT_COLUMN)
        snprintf(detail, sizeof detail, "%s%s%s", n->detail ? n->detail : "",
                 n->primary ? "  PK" : "", n->not_null && !n->primary ? "  not null" : "");
    else if (n->kind == CAT_FUNCTION || n->kind == CAT_PROCEDURE || n->kind == CAT_AGGREGATE)
        snprintf(detail, sizeof detail, "(%s)", n->detail ? n->detail : "");
    else if (kind_label(n))
        snprintf(detail, sizeof detail, "%s", kind_label(n));
    if (detail[0])
        draw_text(r, app->win->ui_fonts, str_from_cstr(detail), x + px(app, 8), baseline,
                  n->error ? g_theme.bad : g_theme.dim, row.x, right);
}

// A ring with a notch, for "refresh".
static void refresh_icon(App *app, RectF box, Color c) {
    Renderer *r = app->win->renderer;
    f32 d = px(app, 11), cx = box.x + (box.w - d) * 0.5f, cy = box.y + (box.h - d) * 0.5f;
    gfx_rect_styled(r, (RectF){cx, cy, d, d}, color_alpha(c, 0), d * 0.5f, MAX(1, px(app, 1.5f)),
                    c);
    gfx_rect(r, (RectF){cx + d * 0.55f, cy - px(app, 1), px(app, 4), px(app, 4)}, g_theme.sidebar);
    gfx_rect(r, (RectF){cx + d * 0.6f, cy - px(app, 1), px(app, 3), MAX(1, px(app, 1.5f))}, c);
}

static void plus_icon(App *app, RectF box, Color c) {
    f32 len = roundf(px(app, 10)), thick = MAX(1, roundf(px(app, 1.5f)));
    f32 cx = roundf(box.x + box.w * 0.5f), cy = roundf(box.y + box.h * 0.5f);
    gfx_rect(app->win->renderer, (RectF){cx - len * 0.5f, cy - thick * 0.5f, len, thick}, c);
    gfx_rect(app->win->renderer, (RectF){cx - thick * 0.5f, cy - len * 0.5f, thick, len}, c);
}

void database_panel_draw(App *app, RectF area) {
    Database *d = app->db;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    f32 pad = px(app, UI_PANEL_PAD), rh = row_height(app);
    bool focused = app->win->focus == FOCUS_DATABASE;
    // The filter, and the buttons + and refresh.
    f32 bw = px(app, 26);
    d->toolbar = (RectF){area.x, area.y, area.w, rh};
    d->refresh_button = (RectF){area.x + area.w - bw - px(app, 4), area.y, bw, rh};
    d->add_button = (RectF){d->refresh_button.x - bw, area.y, bw, rh};
    for (int i = 0; i < 2; i++) {
        RectF b = i ? d->refresh_button : d->add_button;
        bool hover = rect_contains(b, app->assist.mouse_x, app->assist.mouse_y);
        if (hover)
            gfx_rect_styled(
                r, (RectF){b.x + px(app, 2), b.y + px(app, 2), b.w - px(app, 4), b.h - px(app, 4)},
                g_theme.line_highlight, px(app, UI_RADIUS), 0, g_theme.line_highlight);
        if (i)
            refresh_icon(app, b, hover ? g_theme.text : g_theme.dim);
        else
            plus_icon(app, b, hover ? g_theme.text : g_theme.dim);
    }
    f32 baseline = area.y + roundf((rh - m.line_height) * 0.5f) + m.baseline;
    if (d->filter[0])
        draw_text(r, app->win->ui_fonts, str_from_cstr(d->filter), area.x + pad, baseline,
                  g_theme.text, area.x, d->add_button.x);
    else
        draw_text(r, app->win->ui_fonts, focused ? S("Type to filter") : S("Data sources"),
                  area.x + pad, baseline, g_theme.dim, area.x, d->add_button.x);
    gfx_rect(r, (RectF){area.x, area.y + rh - 1, area.w, ui_hair(app)}, g_theme.panel_border);
    RectF list = {area.x, area.y + rh, area.w, MAX(area.h - rh, 0)};
    d->list = list;
    d->row_h = rh;
    panel_rows(app);
    if (!d->row_count) {
        const char *why =
            d->sources.len ? "Nothing matches." : "No data sources. + adds one to the settings.";
        draw_text(r, app->win->ui_fonts, str_from_cstr(why), list.x + pad,
                  list.y + px(app, 4) + m.baseline, g_theme.dim, list.x, list.x + list.w);
        return;
    }
    if (focused && (d->selected != d->revealed || !d->was_focused)) {
        f64 top = (f64)d->selected * rh;
        if (top < d->scroll) d->scroll = top;
        if (top + rh > d->scroll + list.h) d->scroll = top + rh - list.h;
        d->revealed = d->selected;
    }
    d->was_focused = focused;
    d->scroll = CLAMP(d->scroll, 0, MAX((f64)d->row_count * rh - list.h, 0));
    gfx_clip(r, &list);
    for (u32 i = (u32)(d->scroll / rh); i < d->row_count; i++) {
        f32 y = list.y + (f32)((f64)i * rh - d->scroll);
        if (y > list.y + list.h) break;
        const DbRow *row = &d->rows[i];
        RectF rect = {list.x, y, list.w, rh};
        if (i == d->selected)
            gfx_rect(r, rect, focused ? g_theme.selection : g_theme.line_highlight);
        f32 base = y + roundf((rh - m.line_height) * 0.5f) + m.baseline;
        DbSource *s = row_source(app, row);
        if (!row->serial) {
            draw_source_row(app, s, rect, base, pad);
            continue;
        }
        CatNode *n = row_node(app, row);
        if (n) draw_node_row(app, n, rect, base, list.x + pad + (f32)row->depth * px(app, 12));
    }
    scrollbar_draw(app, d, list, d->scroll, MAX((f64)d->row_count * rh - list.h, 0), 0, 0);
    gfx_clip(r, NULL);
}

static void toggle(App *app, const DbRow *row, bool open) {
    DbSource *s = row_source(app, row);
    if (!s) return;
    if (!row->serial) {
        s->expanded = open;
        if (s->catalog_ready) s->catalog.root->expanded = open;
        if (open && !database_link_start(app, s, &s->link))
            app_set_status(app, "%s: %s", s->cfg.name, s->link.error);
        if (open && s->link.state == LINK_READY) load_expanded(app, s, s->catalog.root);
        app->dirty = true;
        return;
    }
    CatNode *n = row_node(app, row);
    if (!n || !expandable(n)) return;
    n->expanded = open;
    if (open) load_node(app, s, n);
    app->dirty = true;
}

static void open_table(App *app, DbSource *s, CatNode *n) {
    const char *schema, *name;
    if (!catalog_object_name(n, &schema, &name) || n->kind == CAT_SEQUENCE) {
        app_set_status(app, "only tables and views open as a grid");
        return;
    }
    const char *keys[32];
    u32 key_count = 0;
    for (usize i = 0; i < n->children.len && key_count < 32; i++)
        if (n->children.items[i]->kind == CAT_COLUMN && n->children.items[i]->primary)
            keys[key_count++] = n->children.items[i]->name;
    char title[200];
    snprintf(title, sizeof title, "%s · %s", name, s->cfg.name);
    for (const char *p = title; *p; p++)
        if (*p == '/') title[p - title] = '_';
    OpenDoc *od = app_add_virtual(app, doc_new(1), title);
    Tab *t = app_show_doc(app, od);
    t->kind = TAB_GRID;
    t->grid = grid_new(app, GRID_TABLE, s->cfg.name);
    grid_set_table(t->grid, schema, name, keys, key_count, n->estimate);
    // A table whose key is not known yet loads its columns first, so that every page, the
    // first included, is in the order of the key and the next one starts after the last.
    if (!n->loaded) {
        load_node(app, s, n);
        grid_wait_keys(t->grid, n->serial);
    } else {
        grid_reload(app, t->grid);
    }
}

// A file imported into a table: its grid opens, then asks for the file.
static void import_into(App *app, DbSource *s, CatNode *n) {
    if (n->kind != CAT_TABLE && n->kind != CAT_PARTITIONED) {
        app_set_status(app, "only a table takes an import");
        return;
    }
    open_table(app, s, n);
    Tab *t = app_active_tab(app);
    if (t && t->kind == TAB_GRID) grid_import_after_load(t->grid);
}

static void activate(App *app, const DbRow *row) {
    DbSource *s = row_source(app, row);
    CatNode *n = row_node(app, row);
    if (!s) return;
    if (!row->serial || (n && expandable(n) && !catalog_is_relation(n->kind))) {
        bool open = !row->serial ? !s->expanded : !n->expanded;
        toggle(app, row, open);
        return;
    }
    if (n && catalog_is_relation(n->kind) && n->kind != CAT_SEQUENCE) {
        open_table(app, s, n);
        return;
    }
    if (n && (n->kind == CAT_FUNCTION || n->kind == CAT_PROCEDURE || n->kind == CAT_AGGREGATE))
        act_database(app, DB_SHOW_DDL, 0);
}

void database_panel_click(App *app, const Event *ev) {
    Database *d = app->db;
    app->win->focus = FOCUS_DATABASE;
    app->dirty = true;
    if (rect_contains(d->add_button, ev->x, ev->y)) {
        act_database(app, DB_ADD_SOURCE, 0);
        return;
    }
    if (rect_contains(d->refresh_button, ev->x, ev->y)) {
        act_database(app, DB_REFRESH, 0);
        return;
    }
    if (!rect_contains(d->list, ev->x, ev->y) || d->row_h <= 0) return;
    panel_rows(app);
    u32 i = (u32)(((f64)(ev->y - d->list.y) + d->scroll) / d->row_h);
    if (i >= d->row_count) return;
    d->selected = i;
    const DbRow *row = &d->rows[i];
    // A click on the triangle opens or closes; a double click does what Enter does.
    f32 arrow_x = d->list.x + px(app, 10) + (f32)row->depth * px(app, 12);
    bool on_arrow = ev->x >= arrow_x - px(app, 4) && ev->x <= arrow_x + px(app, 12);
    if (on_arrow || ev->clicks >= 2) {
        if (on_arrow) {
            DbSource *s = row_source(app, row);
            CatNode *n = row_node(app, row);
            toggle(app, row, !row->serial ? !s->expanded : n && !n->expanded);
        } else {
            activate(app, row);
        }
    }
}

void database_panel_scroll(App *app, f64 dy) {
    app->db->scroll = MAX(app->db->scroll + dy, 0);
    app->dirty = true;
}

void database_panel_context(App *app, const Event *ev) {
    Database *d = app->db;
    app->win->focus = FOCUS_DATABASE;
    if (rect_contains(d->list, ev->x, ev->y) && d->row_h > 0) {
        panel_rows(app);
        u32 i = (u32)(((f64)(ev->y - d->list.y) + d->scroll) / d->row_h);
        if (i < d->row_count) d->selected = i;
    }
    const DbRow *row = selected_row(app);
    CatNode *n = row ? row_node(app, row) : NULL;
    if (!row) {
        static const MenuRowDef none[] = {{"New Data Source…", "db-add-source"}};
        menus_open_rows(app, ev->x, ev->y, none, ARRAY_LEN(none));
        return;
    }
    if (!row->serial) {
        static const MenuRowDef rows[] = {{"Connect", "db-connect"},
                                          {"Disconnect", "db-disconnect"},
                                          {"Refresh", "db-refresh"},
                                          {"-", NULL},
                                          {"New Query Console", "db-new-console"},
                                          {"-", NULL},
                                          {"Copy Name", "db-copy-name"},
                                          {"Properties", "db-properties"},
                                          {"-", NULL},
                                          {"New Data Source…", "db-add-source"}};
        menus_open_rows(app, ev->x, ev->y, rows, ARRAY_LEN(rows));
        return;
    }
    static const MenuRowDef rows[] = {{"Open Table", "db-open-table"},
                                      {"Show DDL", "db-show-ddl"},
                                      {"Import Data…", "db-import"},
                                      {"-", NULL},
                                      {"New Query Console", "db-new-console"},
                                      {"Refresh", "db-refresh"},
                                      {"-", NULL},
                                      {"Copy Name", "db-copy-name"},
                                      {"Copy Qualified Name", "db-copy-qualified-name"},
                                      {"-", NULL},
                                      {"Properties", "db-properties"}};
    UNUSED(n);
    menus_open_rows(app, ev->x, ev->y, rows, ARRAY_LEN(rows));
}

void database_type(App *app, Str text) {
    Database *d = app->db;
    usize len = strlen(d->filter);
    for (usize i = 0; i < text.len && len + 1 < sizeof d->filter; i++)
        if ((u8)text.ptr[i] >= ' ') d->filter[len++] = text.ptr[i];
    d->filter[len] = 0;
    d->selected = 0;
    d->scroll = 0;
    app->dirty = true;
}

bool database_enabled(App *app, const char *action) {
    Database *d = app->db;
    if (!d) return false;
    if (!strcmp(action, "database-panel") || !strcmp(action, "db-add-source") ||
        !strcmp(action, "db-output"))
        return true;
    const DbRow *row = selected_row(app);
    DbSource *s = row ? row_source(app, row) : NULL;
    CatNode *n = row ? row_node(app, row) : NULL;
    if (!s) return false;
    if (!strcmp(action, "db-connect")) return s->link.state != LINK_READY;
    if (!strcmp(action, "db-disconnect")) return s->link.state != LINK_IDLE;
    if (!strcmp(action, "db-open-table"))
        return n && catalog_is_relation(n->kind) && n->kind != CAT_SEQUENCE;
    if (!strcmp(action, "db-import"))
        return n && (n->kind == CAT_TABLE || n->kind == CAT_PARTITIONED) && !s->cfg.read_only;
    if (!strcmp(action, "db-show-ddl"))
        return n && (n->kind == CAT_TABLE || n->kind == CAT_PARTITIONED || n->kind == CAT_VIEW ||
                     n->kind == CAT_MATVIEW || n->kind == CAT_FUNCTION ||
                     n->kind == CAT_PROCEDURE || n->kind == CAT_FOREIGN);
    if (!strcmp(action, "db-copy-qualified-name")) {
        const char *a, *b;
        return n && catalog_object_name(n, &a, &b);
    }
    return true;
}

// --- text tabs and the Output tab --------------------------------------------------------

Tab *database_show_text(App *app, const char *title, Str text, bool sql) {
    Document *doc = doc_new(1);
    buf_edit(doc->buf, 0, 0, text);
    OpenDoc *od = app_add_virtual(app, doc, title);
    if (sql) app_set_language(app, od, "sql");
    Tab *t = app_show_doc(app, od);
    editor_set_cursor(t->ed, 0);
    return t;
}

void database_output(App *app, const char *fmt, ...) {
    Database *d = app->db;
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (!d->output) {
        d->output = app_add_virtual(app, doc_new(1), "Output");
        Pane *pane = app->win->active_pane;
        u32 active = pane->active, dock_active = app->win->dock->active;
        bool dock_had_tabs = app->win->dock->tabs.len > 0;
        Focus focus = app->win->focus;
        app_dock_tab(app, d->output);
        // A result already in the dock stays in front: the Output tab waits to be chosen.
        if (dock_had_tabs) app->win->dock->active = dock_active;
        app_activate(app, pane, active);
        app->win->focus = focus;
    }
    // The time, then the line.
    char stamp[16];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(stamp, sizeof stamp, "%H:%M:%S", &tm);
    Buffer *b = d->output->doc->buf;
    ArenaMark scratch = scratch_begin(NULL);
    Str add = str_fmt(scratch.arena, "%s  %s\n", stamp, line);
    buf_edit(b, buf_len(b), buf_len(b), add);
    // Its views follow the end.
    for (usize i = 0; i < app->win->dock->tabs.len; i++) {
        Tab *t = app->win->dock->tabs.items[i];
        if (t->od == d->output) editor_set_cursor(t->ed, buf_len(b));
    }
    scratch_end(scratch);
    app->dirty = true;
}

// --- actions ------------------------------------------------------------------------------

static void copy_text(App *app, const char *text) {
    clipboard_set(str_from_cstr(text));
    app_set_status(app, "copied %s", text);
}

static void properties(App *app, DbSource *s, CatNode *n) {
    ArenaMark scratch = scratch_begin(NULL);
    Str t;
    if (!n || n == s->catalog.root) {
        const DataSource *c = &s->cfg;
        static const char *const drivers[SQL_DIALECT_COUNT] = {"postgres", "mysql", "sqlserver",
                                                               "sqlite"};
        const char *secrets[] = {c->driver == SQL_POSTGRES ? "~/.pgpass, then asked" : "asked",
                                 "1Password", "environment"};
        t = str_fmt(scratch.arena,
                    "name        %s\ndriver      %s\n%s%s%shost        %s\nport        %u\n"
                    "database    %s\nuser        "
                    "%s\npassword    %s%s%s\nsslmode     %s\nread_only   %s\nproduction  %s\n"
                    "ssh         %s\nfrom        %s\nserver      %s\nstate       %s\n",
                    c->name, drivers[c->driver], c->file[0] ? "file        " : "", c->file,
                    c->file[0] ? "\n" : "", c->host, c->port, c->database, c->user,
                    secrets[c->secret], c->secret_ref[0] ? " " : "",
                    c->secret == SECRET_ENV ? "(variable)"
                    : c->secret_ref[0]      ? "(reference)"
                                            : "",
                    db_ssl_mode_name(c->sslmode), c->read_only ? "true" : "false",
                    c->production ? "true" : "false", c->ssh.on ? c->ssh.host : "no",
                    c->project ? ".wye/data_sources.json" : "settings.json",
                    s->link.version[0] ? s->link.version : "-",
                    s->link.state == LINK_READY    ? "connected"
                    : s->link.state == LINK_FAILED ? s->link.error
                                                   : "not connected");
    } else {
        const char *schema = "", *name = n->name;
        catalog_object_name(n, &schema, &name);
        t = str_fmt(scratch.arena,
                    "name      %s\nschema    %s\nkind      %s\noid       %u\n%s%s%s"
                    "%s%s%s",
                    n->name, schema, kind_label(n) ? kind_label(n) : "-", n->oid,
                    n->detail ? "detail    " : "", n->detail ? n->detail : "",
                    n->detail ? "\n" : "", n->comment ? "comment   " : "",
                    n->comment ? n->comment : "", n->comment ? "\n" : "");
        if (n->estimate >= 0 && catalog_is_relation(n->kind))
            t = str_fmt(scratch.arena, "%.*srows      ~%.0f\n", STR_ARG(t), n->estimate);
    }
    char title[160];
    snprintf(title, sizeof title, "Properties %s", n ? n->name : s->cfg.name);
    database_show_text(app, title, t, false);
    scratch_end(scratch);
}

static void show_ddl(App *app, DbSource *s, CatNode *n) {
    ArenaMark scratch = scratch_begin(NULL);
    PgQuery q;
    if (catalog_ddl_query(&s->catalog, n, scratch.arena, &q)) {
        if (s->link.state == LINK_READY || s->link.state == LINK_CONNECTING)
            database_link_run(app, &s->link, &q,
                              (DbPending){.kind = WAIT_DDL, .serial = n->serial});
    } else if (n->kind == CAT_TABLE || n->kind == CAT_PARTITIONED || n->kind == CAT_FOREIGN) {
        if (n->loaded) {
            show_table_ddl(app, s, n);
        } else {
            s->ddl_wanted = n->serial;
            load_node(app, s, n);
        }
    }
    scratch_end(scratch);
}

static void add_source(App *app) {
    // The settings, with a template to fill in when there are no data sources yet.
    app_run_action(app, "open-settings");
    Tab *t = app_text_tab(app);
    if (!t) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(t->od->doc->buf), scratch.arena);
    usize has = str_find(text, S("\"data_sources\""));
    usize brace = str_find(text, S("{"));
    scratch_end(scratch);
    if (has != STR_NPOS) {
        editor_set_cursor(t->ed, (u32)has);
        app_set_status(app, "add an entry to \"data_sources\"");
        return;
    }
    if (brace == STR_NPOS) return;
    static const char k_template[] =
        "\n    // Data sources (Database panel). A password is never written here: \"password\"\n"
        "    // is an op:// reference or $VARIABLE; without it ~/.pgpass is read, then Wye asks.\n"
        "    \"data_sources\": {\n"
        "        \"local\": {\n"
        "            \"driver\": \"postgres\",\n"
        "            \"host\": \"localhost\",\n"
        "            \"port\": 5432,\n"
        "            \"database\": \"postgres\",\n"
        "            \"user\": \"postgres\",\n"
        "            \"read_only\": true\n"
        "        }\n"
        "    },";
    Replacement edit = {(u32)brace + 1, (u32)brace + 1, S(k_template)};
    app_edit_doc(app, t->od, &edit, 1);
    editor_set_cursor(t->ed, (u32)brace + 1);
}

void act_database(App *app, int what, int b) {
    UNUSED(b);
    Database *d = app->db;
    if (!d) return;
    app->dirty = true;
    if (what == DB_PANEL) {
        app_toggle_side(app, SIDE_DATABASE, FOCUS_DATABASE);
        return;
    }
    if (what == DB_ADD_SOURCE) {
        add_source(app);
        return;
    }
    if (what == DB_OUTPUT) {
        if (!d->output) database_output(app, "Output of the statements run from consoles");
        for (usize i = 0; i < app->win->dock->tabs.len; i++)
            if (app->win->dock->tabs.items[i]->od == d->output)
                app_activate(app, app->win->dock, (u32)i);
        app->win->dock_visible = true;
        return;
    }
    panel_rows(app);
    const DbRow *row = d->selected < d->row_count ? &d->rows[d->selected] : NULL;
    DbSource *s = row ? row_source(app, row) : NULL;
    CatNode *n = row ? row_node(app, row) : NULL;
    switch (what) {
    case DB_UP:
        if (d->selected > 0) d->selected--;
        break;
    case DB_DOWN:
        if (d->selected + 1 < d->row_count) d->selected++;
        break;
    case DB_EXPAND:
        if (row) toggle(app, row, true);
        break;
    case DB_COLLAPSE:
        if (!row) break;
        // Closed already, or a leaf: the selection goes to the parent row.
        if ((row->serial && n && (!n->expanded || !expandable(n))) ||
            (!row->serial && !s->expanded)) {
            for (u32 i = d->selected; i-- > 0;)
                if (d->rows[i].depth < row->depth) {
                    d->selected = i;
                    break;
                }
        } else {
            toggle(app, row, false);
        }
        break;
    case DB_ACTIVATE:
        if (row) activate(app, row);
        break;
    case DB_ERASE: {
        usize len = strlen(d->filter);
        while (len > 0 && ((u8)d->filter[--len] & 0xC0) == 0x80) {
        }
        d->filter[len] = 0;
        break;
    }
    case DB_ESCAPE:
        if (d->filter[0])
            d->filter[0] = 0;
        else
            app->win->focus = FOCUS_EDITOR;
        break;
    case DB_CONNECT:
        if (!s) break;
        s->expanded = true;
        if (s->catalog_ready) s->catalog.root->expanded = true;
        if (!database_link_start(app, s, &s->link))
            app_set_status(app, "%s: %s", s->cfg.name, s->link.error);
        break;
    case DB_DISCONNECT:
        if (!s) break;
        link_lost(app, s, &s->link, NULL, "disconnected");
        database_link_close(app, &s->link);
        tunnel_stop(s);
        if (s->typed) {
            crypto_wipe(s->typed, s->typed_len);
            free(s->typed);
            s->typed = NULL;
        }
        catalog_reset(s);
        app_set_status(app, "%s: disconnected", s->cfg.name);
        break;
    case DB_REFRESH:
        if (!s || !s->catalog_ready) {
            for (usize i = 0; i < d->sources.len && !s; i++) {
                DbSource *each = d->sources.items[i];
                if (each->link.state != LINK_READY) continue;
                catalog_clear(&each->catalog, each->catalog.root);
                load_expanded(app, each, each->catalog.root);
            }
            reload(app);
            break;
        }
        if (!n) n = s->catalog.root;
        if (n->kind == CAT_COLUMN || n->kind == CAT_KEY || n->kind == CAT_INDEX ||
            n->kind == CAT_GROUP)
            while (n->parent && !catalog_loads(n, (CatQuery[3]){0}) && n->kind != CAT_TABLE &&
                   n->kind != CAT_SCHEMA && n->kind != CAT_VIEW)
                n = n->parent;
        catalog_clear(&s->catalog, n);
        if (s->link.state == LINK_READY)
            load_expanded(app, s, s->catalog.root);
        else
            database_link_start(app, s, &s->link);
        break;
    case DB_NEW_CONSOLE: {
        if (!s) break;
        const char *schema = NULL;
        for (CatNode *p = n; p; p = p->parent)
            if (p->kind == CAT_SCHEMA) schema = p->name;
        console_open(app, s, schema);
        break;
    }
    case DB_OPEN_TABLE:
        if (s && n) open_table(app, s, n);
        break;
    case DB_SHOW_DDL:
        if (s && n) show_ddl(app, s, n);
        break;
    case DB_IMPORT:
        if (s && n && s->cfg.read_only)
            app_set_status(app, "not imported: the data source is read-only");
        else if (s && n)
            import_into(app, s, n);
        break;
    case DB_COPY_NAME:
        if (s) copy_text(app, n && row->serial ? n->name : s->cfg.name);
        break;
    case DB_COPY_QUALIFIED: {
        const char *schema, *name;
        if (!n || !catalog_object_name(n, &schema, &name)) break;
        ArenaMark scratch = scratch_begin(NULL);
        Str q =
            sql_qualified(scratch.arena, s->cfg.driver, str_from_cstr(schema), str_from_cstr(name));
        copy_text(app, str_cstr(scratch.arena, q));
        scratch_end(scratch);
        break;
    }
    case DB_PROPERTIES:
        if (s) properties(app, s, row->serial ? n : NULL);
        break;
    default:
        break;
    }
}

bool database_tab_color(App *app, const Tab *t, Color *color, bool *production) {
    if (!app->db) return false;
    const char *name = NULL;
    if (t->kind == TAB_GRID && t->grid) name = grid_source(t->grid);
    Console *c = t->kind == TAB_TEXT ? console_of(app, t->od) : NULL;
    DbSource *s = c      ? console_source(app, c)
                  : name ? database_source(app, str_from_cstr(name))
                         : NULL;
    if (!s) return false;
    *color = database_source_color(s, production);
    return color->a > 0 || *production;
}

// --- state for scripts -------------------------------------------------------------------

Str database_state_text(App *app, Arena *arena) {
    Database *d = app->db;
    ByteBuf out = {0};
    if (!d) return S("");
    ArenaMark scratch = scratch_begin(arena);
    panel_rows(app);
    for (u32 i = 0; i < d->row_count; i++) {
        const DbRow *row = &d->rows[i];
        DbSource *s = row_source(app, row);
        Str line;
        if (!row->serial) {
            line = str_fmt(scratch.arena, "source %s [%s]%s%s\n", s->cfg.name,
                           s->link.state == LINK_READY        ? "connected"
                           : s->link.state == LINK_FAILED     ? "failed"
                           : s->link.state == LINK_CONNECTING ? "connecting"
                           : s->link.state == LINK_IDLE       ? "idle"
                                                              : "password",
                           s->link.error[0] ? " " : "", s->link.error);
        } else {
            CatNode *n = row_node(app, row);
            if (!n) continue;
            line = str_fmt(scratch.arena, "%*s%s%s%s\n", row->depth * 2, "", n->name,
                           n->detail ? " " : "", n->detail ? n->detail : "");
        }
        array_append(&out, line.ptr, line.len);
    }
    // Where the panel is scrolled to, as it was last drawn.
    Str view = str_fmt(scratch.arena, "panel top=%u selected=%u\n",
                       d->row_h > 0 ? (u32)(d->scroll / d->row_h) : 0, d->selected);
    array_append(&out, view.ptr, view.len);
    Tab *t = app_active_tab(app);
    if (t && t->kind == TAB_GRID) {
        Str g = grid_state_text(app, t, scratch.arena);
        array_append(&out, g.ptr, g.len);
    }
    // The grids in the dock, too: results land there.
    for (usize i = 0; i < app->win->dock->tabs.len; i++) {
        Tab *dt = app->win->dock->tabs.items[i];
        if (dt == t || dt->kind != TAB_GRID) continue;
        Str g = grid_state_text(app, dt, scratch.arena);
        array_append(&out, g.ptr, g.len);
    }
    if (d->output) {
        Str o = rope_to_str(buf_text(d->output->doc->buf), scratch.arena);
        array_append(&out, "output:\n", 8);
        array_append(&out, o.ptr, o.len);
    }
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
    return result;
}
