#include "collab/hosting.h"

#include "base/array.h"
#include "collab/crypto.h"
#include "language/language.h"
#include "platform/os.h"
#include "platform/socket.h"
#include "text/document.h"
#include "workspace/hot_exit.h"
#include "workspace/project.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

bool hosting_start(Hosting *h, const char *relay_address, u16 listen_port, char *error, usize cap) {
    memset(h, 0, sizeof *h);
    os_random(h->invitation.room, sizeof h->invitation.room);
    os_random(h->invitation.secret, sizeof h->invitation.secret);
    Invitation shown = h->invitation;
    if (relay_address) {
        if (!socket_parse_address(relay_address, h->invitation.host, sizeof h->invitation.host,
                                  &h->invitation.port)) {
            snprintf(error, cap, "\"%s\" is not host:port", relay_address);
            return false;
        }
        shown = h->invitation;
    } else {
        u16 port = 0;
        int fd = socket_listen(NULL, listen_port, &port);
        if (fd < 0) {
            snprintf(error, cap, "cannot listen: %s", strerror(errno));
            return false;
        }
        // A relay of our own, for this one room.
        h->relay = relay_new(fd, &(RelayConfig){.max_rooms = 1});
        relay_start(h->relay);
        snprintf(h->invitation.host, sizeof h->invitation.host, "127.0.0.1");
        h->invitation.port = port;
        shown = h->invitation;
        socket_local_address(shown.host, sizeof shown.host);
    }
    invitation_format(&shown, h->shown, sizeof h->shown);
    crypto_wipe(&shown, sizeof shown);
    return true;
}

void hosting_stop(Hosting *h) {
    relay_free(h->relay);
    crypto_wipe(h, sizeof *h);
}

// --- a folder without a window -----------------------------------------------------

typedef struct HostDoc {
    char *path; // relative
    Document *doc;
    LspDoc *lsp;
    u32 holds;
    bool kept; // asked for through project_host_buffer
} HostDoc;

struct ProjectHost {
    char *root;
    ProjectSnapshot *snap;
    u64 published; // fingerprint of the list the session has
    u64 scan_at_ns, disk_at_ns;
    Array(HostDoc) docs;
    LanguageRegistry *languages;
    ThreadPool *pool;
    LspManager *lsp;
};

static void quiet(void *user, Str text) {
    UNUSED(user);
    UNUSED(text);
}

ProjectHost *project_host_new(const char *root, bool servers) {
    char resolved[PATH_MAX];
    if (!realpath(root, resolved)) return NULL;
    ProjectSnapshot *snap = project_scan(resolved);
    if (!snap) return NULL;
    ProjectHost *p = calloc(1, sizeof *p);
    ASSERT(p);
    p->root = strdup(resolved);
    p->snap = snap;
    if (servers) {
        p->languages = registry_new(true);
        p->pool = pool_new(2);
        p->lsp = lsp_new((LspHost){.user = p, .message = quiet}, p->root, NULL, p->pool);
        lsp_configure(p->lsp, NULL);
    }
    return p;
}

static HostDoc *host_doc(ProjectHost *p, Str path) {
    for (usize i = 0; i < p->docs.len; i++)
        if (str_eq(str_from_cstr(p->docs.items[i].path), path)) return &p->docs.items[i];
    return NULL;
}

static HostDoc *host_doc_of(ProjectHost *p, const Buffer *buf) {
    for (usize i = 0; i < p->docs.len; i++)
        if (p->docs.items[i].doc->buf == buf) return &p->docs.items[i];
    return NULL;
}

static HostDoc *host_doc_open(ProjectHost *p, Str path, char *error, usize cap) {
    HostDoc *d = host_doc(p, path);
    if (d) return d;
    ArenaMark scratch = scratch_begin(NULL);
    char *abs = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%.*s", p->root, STR_ARG(path)));
    Document *doc = doc_open(SESSION_HOST_REPLICA, abs);
    if (!doc) {
        snprintf(error, cap, "%s", strerror(errno));
        scratch_end(scratch);
        return NULL;
    }
    HostDoc add = {.path = strndup(path.ptr, path.len), .doc = doc};
    const Language *lang = p->lsp ? registry_for_path(p->languages, path) : NULL;
    if (lang) add.lsp = lsp_doc_open(p->lsp, language_name(lang), abs, doc->buf);
    scratch_end(scratch);
    array_push(&p->docs, add);
    return &array_last(&p->docs);
}

static void host_doc_drop(ProjectHost *p, HostDoc *d) {
    lsp_doc_close(d->lsp);
    doc_free(d->doc);
    free(d->path);
    array_remove(&p->docs, (usize)(d - p->docs.items));
}

static Buffer *ops_open(void *user, Str path, char *error, usize cap) {
    HostDoc *d = host_doc_open(user, path, error, cap);
    if (!d) return NULL;
    d->holds++;
    return d->doc->buf;
}

static void ops_release(void *user, Str path, Buffer *buf) {
    UNUSED(path);
    ProjectHost *p = user;
    HostDoc *d = host_doc_of(p, buf);
    if (!d || !d->holds) return;
    // Unsaved changes stay in memory until somebody saves them.
    if (--d->holds == 0 && !d->kept && !doc_is_dirty(d->doc)) host_doc_drop(p, d);
}

// Writes the document to its file, or says in `error` why nothing was written.
static bool host_doc_save(HostDoc *d, char *error, usize cap) {
    if (doc_unencodable(d->doc, NULL)) {
        snprintf(error, cap, "the file is %s, which cannot write a character of the text",
                 encoding_name(d->doc->encoding));
        return false;
    }
    switch (doc_save_if_unchanged(d->doc)) {
    case DOC_SAVED:
        return true;
    case DOC_SAVE_CHANGED_ON_DISK:
        // Nobody here can be asked which of the two texts to keep.
        snprintf(error, cap, "the file changed on disk since it was read");
        return false;
    case DOC_SAVE_FAILED:
        break;
    }
    snprintf(error, cap, "%s", strerror(errno));
    return false;
}

static bool ops_save(void *user, Str path, Buffer *buf, char *error, usize cap) {
    UNUSED(path);
    HostDoc *d = host_doc_of(user, buf);
    if (!d) {
        snprintf(error, cap, "the file is not open");
        return false;
    }
    if (!host_doc_save(d, error, cap)) return false;
    lsp_doc_saved(d->lsp);
    return true;
}

static bool ops_dirty(void *user, Str path, Buffer *buf) {
    UNUSED(path);
    HostDoc *d = host_doc_of(user, buf);
    return d && doc_is_dirty(d->doc);
}

static LspDoc *ops_lsp(void *user, Str path, Buffer *buf) {
    UNUSED(path);
    HostDoc *d = host_doc_of(user, buf);
    return d ? d->lsp : NULL;
}

SessionHostOps project_host_ops(ProjectHost *p) {
    return (SessionHostOps){.user = p,
                            .open = ops_open,
                            .release = ops_release,
                            .save = ops_save,
                            .dirty = ops_dirty,
                            .lsp = ops_lsp};
}

const char *project_host_root(const ProjectHost *p) {
    return p->root;
}

Buffer *project_host_buffer(ProjectHost *p, const char *path) {
    char error[64];
    HostDoc *d = host_doc_open(p, str_from_cstr(path), error, sizeof error);
    if (!d) return NULL;
    d->kept = true;
    return d->doc->buf;
}

// Keeps the text of a document that was not written, for the next Wye on the folder.
static bool host_doc_keep(const ProjectHost *p, const HostDoc *d, Str keep_dir) {
    ArenaMark scratch = scratch_begin(NULL);
    Str path = str_fmt(scratch.arena, "%s/%s", p->root, d->path);
    Str name = hot_exit_file_name(scratch.arena, path);
    HotExitBackup kept;
    // A text kept for the file already is somebody's unsaved work too.
    bool ok = keep_dir.len && hot_exit_can_keep(path, buf_len(d->doc->buf)) &&
              hot_exit_read(scratch.arena, keep_dir, name, &kept) == HOT_EXIT_MISSING;
    if (ok) {
        HotExitBackup b = {.path = path,
                           .text = rope_to_str(buf_text(d->doc->buf), scratch.arena),
                           .encoding = d->doc->encoding,
                           .bom = d->doc->has_bom,
                           .on_disk = d->doc->on_disk,
                           .disk_size = d->doc->disk_size,
                           .disk_mtime_ns = d->doc->disk_mtime_ns};
        ok = hot_exit_write(keep_dir, name, &b);
    }
    scratch_end(scratch);
    return ok;
}

HostSaved project_host_save_all(ProjectHost *p, Str keep_dir) {
    HostSaved all = {0};
    for (usize i = 0; i < p->docs.len; i++) {
        HostDoc *d = &p->docs.items[i];
        if (!doc_is_dirty(d->doc)) continue;
        char why[128];
        if (host_doc_save(d, why, sizeof why)) {
            all.saved++;
        } else if (host_doc_keep(p, d, keep_dir)) {
            all.kept++;
            fprintf(stderr, "cannot save %s: %s; its text is kept\n", d->path, why);
        } else {
            all.lost++;
            fprintf(stderr, "cannot save %s: %s; its text could not be kept\n", d->path, why);
        }
    }
    return all;
}

void project_host_publish(ProjectHost *p, Session *s) {
    u32 n = MIN(p->snap->count, SESSION_MAX_FILES);
    SessionFile *files = malloc(MAX(n, 1) * sizeof *files);
    ASSERT(files);
    for (u32 i = 0; i < n; i++)
        files[i] = (SessionFile){p->snap->entries[i].path, p->snap->entries[i].is_dir};
    session_set_files(s, files, n, p->snap->truncated || n < p->snap->count);
    free(files);
    p->published = p->snap->fingerprint | 1;
}

void project_host_tick(ProjectHost *p, Session *s) {
    if (p->lsp) lsp_poll(p->lsp);
    u64 now = os_now_ns();
    if (now >= p->disk_at_ns) {
        p->disk_at_ns = now + 1000000000ull;
        // A file changed by a build or by git, with nothing unsaved here: follow it.
        for (usize i = 0; i < p->docs.len; i++) {
            Document *doc = p->docs.items[i].doc;
            if (doc_disk_state(doc) == DISK_MODIFIED && !doc_is_dirty(doc)) doc_reload(doc);
        }
    }
    if (now >= p->scan_at_ns) {
        // Without a window nothing else waits on this thread.
        p->scan_at_ns = now + 3000000000ull;
        ProjectSnapshot *snap = project_scan(p->root);
        if (snap) {
            project_snapshot_free(p->snap);
            p->snap = snap;
        }
    }
    if (p->published != (p->snap->fingerprint | 1)) project_host_publish(p, s);
}

void project_host_free(ProjectHost *p) {
    if (!p) return;
    while (p->docs.len) host_doc_drop(p, &array_last(&p->docs));
    array_free(&p->docs);
    lsp_free(p->lsp);
    if (p->pool) pool_free(p->pool);
    if (p->languages) registry_free(p->languages);
    project_snapshot_free(p->snap);
    free(p->root);
    free(p);
}
