// Collaboration: sharing a project, joining one, who is there.
//
// The protocol is collab/session.h; this file is what the application puts
// around it. A host answers the session's questions with its own documents.
// A guest shows the host's files in the file tree, opens them as documents
// whose buffers the session feeds, and sends Save and the questions for the
// language server to the host.
//
// A remote project (Open Remote Project) is a session joined as a guest whose host is a
// wye-host started over ssh or docker exec (collab/remote.h): the same guest, a relay of our
// own on 127.0.0.1, and terminals that open through the same program.
#include "app/app.h"

#include "base/utf8.h"
#include "collab/crypto.h"
#include "collab/hosting.h"
#include "collab/remote.h"
#include "platform/os.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

// A file asked of the host, and what to do when it arrives.
typedef struct PendingOpen {
    u64 request;
    char *path;
    bool jump;
    LspPos pos;
} PendingOpen;

typedef struct Collab {
    // Settings.
    char relay[300], name[SESSION_NAME_MAX];
    bool guests_read_only;
    u16 listen_port;

    Session *session;
    bool host, closing;
    Hosting hosting;
    bool hosting_live;
    char note[200]; // why the last session ended, for the panel
    SessionState state_seen;
    u32 online[32]; // the replicas of the others online, as last announced
    u32 online_count;
    u64 revision_seen, files_seen;

    // Host.
    Array(OpenDoc *) held; // documents guests have open; each counts as a reference
    u64 published;         // fingerprint of the file list the session has

    // Guest.
    Array(OpenDoc *) remote; // documents fed by the session
    Array(PendingOpen) pending;
    ProjectSnapshot *local; // the folder's own files, put back on leaving
    bool swapped;
    u64 definition_request;

    // Following somebody.
    u32 following;
    char follow_asked[SESSION_MAX_PATH];
    u64 follow_retry_ns;
    u32 unfollowed;
    u64 unfollowed_ns;

    // A remote project: the transport and where it leads. The invitation is wiped once joined.
    RemoteLink *remote_link;
    RemoteTarget remote_target;
    char remote_label[300];
    Invitation remote_inv;
    bool remote_joined;

    // The panel.
    u32 selected; // a replica
    f64 scroll;
    f32 row_h;
    RectF list, share_button, join_button, copy_button, leave_button;
} Collab;

// One window, one App: the hooks that are given only a document find it here.

static bool is_guest(const Collab *c) {
    return c && c->session && !c->host;
}

bool collab_is_guest(const App *app) {
    return is_guest(app->collab);
}

// --- documents ------------------------------------------------------------------

static bool in_list(OpenDoc *const *items, usize len, const OpenDoc *od) {
    for (usize i = 0; i < len; i++)
        if (items[i] == od) return true;
    return false;
}

bool collab_is_remote(const OpenDoc *od) {
    Collab *c = od->app ? od->app->collab : NULL;
    return is_guest(c) && in_list(c->remote.items, c->remote.len, od) &&
           session_buffer_attached(c->session, od->doc->buf);
}

bool collab_remote_dirty(const OpenDoc *od, bool *dirty) {
    Collab *c = od->app ? od->app->collab : NULL;
    if (!is_guest(c) || !in_list(c->remote.items, c->remote.len, od)) return false;
    *dirty = session_buffer_dirty(c->session, od->doc->buf);
    return true;
}

bool collab_read_only(App *app, const OpenDoc *od) {
    return collab_is_remote(od) && session_read_only(app->collab->session);
}

static OpenDoc *remote_doc(Collab *c, Str path) {
    for (usize i = 0; i < c->remote.len; i++) {
        OpenDoc *od = c->remote.items[i];
        if (od->shared_name && str_eq(str_from_cstr(od->shared_name), path) &&
            session_buffer_attached(c->session, od->doc->buf))
            return od;
    }
    return NULL;
}

static Tab *show_doc(App *app, OpenDoc *od) {
    Pane *pane = app->win->active_pane;
    for (usize i = 0; pane != app->win->dock && i < pane->tabs.len; i++) {
        if (pane->tabs.items[i]->od != od || pane->tabs.items[i]->kind != TAB_TEXT) continue;
        app_activate(app, pane, (u32)i);
        app->win->focus = FOCUS_EDITOR;
        return pane->tabs.items[i];
    }
    return app_show_doc(app, od);
}

static void jump_to(App *app, Tab *t, LspPos pos) {
    editor_set_cursor(t->ed, lsp_pos_offset(buf_text(t->od->doc->buf), pos));
    t->view.seen_revision = 0;
}

// Opens a file of the host: at once when we have it, otherwise when it arrives.
static Tab *open_remote(App *app, Str path, bool jump, LspPos pos) {
    Collab *c = app->collab;
    OpenDoc *od = remote_doc(c, path);
    if (od) {
        Tab *t = show_doc(app, od);
        if (jump) jump_to(app, t, pos);
        return t;
    }
    for (usize i = 0; i < c->pending.len; i++) {
        PendingOpen *p = &c->pending.items[i];
        if (!str_eq(str_from_cstr(p->path), path)) continue;
        p->jump = p->jump || jump;
        if (jump) p->pos = pos;
        return NULL;
    }
    PendingOpen p = {.path = strndup(path.ptr, path.len), .jump = jump, .pos = pos};
    p.request = session_open(c->session, path);
    array_push(&c->pending, p);
    app_set_status(app, "opening %.*s from the host", STR_ARG(path));
    return NULL;
}

bool collab_open_path(App *app, const char *path, Tab **tab) {
    Collab *c = app->collab;
    if (!is_guest(c)) return false;
    Str p = str_from_cstr(path), root = str_from_cstr(app->root);
    if (str_starts_with(p, root) && p.len > root.len && p.ptr[root.len] == '/')
        p = str_sub(p, root.len + 1, p.len);
    if (!p.len || p.ptr[0] == '/') return false;
    // Only what the host offers; anything else is a file of this machine.
    const SessionFile *files;
    u32 n = session_files(c->session, &files, NULL);
    bool offered = false;
    for (u32 i = 0; i < n && !offered; i++) offered = !files[i].is_dir && str_eq(files[i].path, p);
    if (!offered) return false;
    *tab = open_remote(app, p, false, (LspPos){0});
    return true;
}

static void pending_remove(Collab *c, usize i) {
    free(c->pending.items[i].path);
    array_remove(&c->pending, i);
}

// The host's file has arrived: a document around the session's buffer.
static void remote_opened(App *app, const SessionEvent *ev) {
    Collab *c = app->collab;
    PendingOpen p = {0};
    for (usize i = 0; i < c->pending.len; i++) {
        if (c->pending.items[i].request != ev->request) continue;
        p = c->pending.items[i];
        array_remove(&c->pending, i);
        break;
    }
    Document *doc = doc_new(1);
    buf_free(doc->buf);
    doc->buf = ev->buf;
    OpenDoc *od = app_add_virtual(app, doc, "");
    free(od->title);
    od->title = NULL;
    od->shared_name = strndup(ev->path.ptr, ev->path.len);
    // Now that it has a name, the syntax of its language.
    syntax_free(od->syntax);
    od->syntax = NULL;
    app_wake_doc(app, od);
    array_push(&c->remote, od);
    Tab *t = app_show_doc(app, od);
    if (p.jump) jump_to(app, t, p.pos);
    free(p.path);
    app_set_status(app, "%s, from the host", od->shared_name);
}

void collab_doc_dropped(App *app, OpenDoc *od) {
    Collab *c = app->collab;
    if (!c || !c->session) return;
    for (usize i = 0; i < c->remote.len; i++) {
        if (c->remote.items[i] != od) continue;
        session_close(c->session, od->doc->buf);
        array_remove(&c->remote, i);
        return;
    }
    for (usize i = 0; i < c->held.len; i++) {
        if (c->held.items[i] != od) continue;
        // Closed under the guests' feet (the file was trashed, say).
        session_forget_buffer(c->session, od->doc->buf);
        array_remove(&c->held, i);
        return;
    }
}

bool collab_save(App *app, OpenDoc *od) {
    Collab *c = app->collab;
    if (!is_guest(c) || !in_list(c->remote.items, c->remote.len, od) || od->path) return false;
    if (!session_buffer_attached(c->session, od->doc->buf)) return false; // a copy now: Save As
    session_save(c->session, od->doc->buf);
    return true;
}

// --- the host's side of the session --------------------------------------------------

static OpenDoc *held_doc(Collab *c, const Buffer *buf) {
    for (usize i = 0; i < c->held.len; i++)
        if (c->held.items[i]->doc->buf == buf) return c->held.items[i];
    return NULL;
}

static Buffer *host_open(void *user, Str path, char *error, usize cap) {
    App *app = user;
    Collab *c = app->collab;
    ArenaMark scratch = scratch_begin(NULL);
    char *abs =
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%.*s", app->root, STR_ARG(path)));
    OpenDoc *od = preview_is_binary(abs) ? NULL : app_load_light(app, abs);
    if (!od) {
        snprintf(error, cap, "%s", preview_is_binary(abs) ? "not a text file" : strerror(errno));
    } else if (od == app->share_od || od == app->peer.od) {
        snprintf(error, cap, "the file is shared in another way already");
        od = NULL;
    }
    scratch_end(scratch);
    if (!od) return NULL;
    od->refs++;
    array_push(&c->held, od);
    // Guests ask the host's language server about it.
    od->light = false;
    if (!od->syntax)
        app_wake_doc(app, od);
    else if (!od->lsp)
        assist_attach(app, od);
    return od->doc->buf;
}

static void host_release(void *user, Str path, Buffer *buf) {
    UNUSED(path);
    App *app = user;
    Collab *c = app->collab;
    OpenDoc *od = held_doc(c, buf);
    if (!od) return;
    for (usize i = 0; i < c->held.len; i++) {
        if (c->held.items[i] != od) continue;
        array_remove(&c->held, i);
        break;
    }
    od->refs--;
    if (od->views > 0 || od->refs > 0) return;
    // What a guest typed and nobody saved gets a tab, where the host sees it.
    if (!c->closing && doc_is_dirty(od->doc))
        app_view_of(app, od);
    else
        app_drop_doc(app, od);
}

static bool host_save(void *user, Str path, Buffer *buf, char *error, usize cap) {
    UNUSED(path);
    App *app = user;
    OpenDoc *od = held_doc(app->collab, buf);
    if (!od) {
        snprintf(error, cap, "the file is not open on the host");
        return false;
    }
    if (doc_disk_state(od->doc) == DISK_MODIFIED) {
        snprintf(error, cap, "the file changed on the host's disk; the host must decide");
        return false;
    }
    if (!app_save_now(app, od)) {
        snprintf(error, cap, "the host could not write the file");
        return false;
    }
    return true;
}

static bool host_dirty(void *user, Str path, Buffer *buf) {
    UNUSED(path);
    OpenDoc *od = held_doc(((App *)user)->collab, buf);
    return od && doc_is_dirty(od->doc);
}

static LspDoc *host_lsp(void *user, Str path, Buffer *buf) {
    UNUSED(path);
    OpenDoc *od = held_doc(((App *)user)->collab, buf);
    return od ? od->lsp : NULL;
}

static void publish_files(App *app) {
    Collab *c = app->collab;
    const ProjectSnapshot *snap = app->project;
    if (!snap || c->published == (snap->fingerprint | 1)) return;
    u32 n = MIN(snap->count, SESSION_MAX_FILES);
    SessionFile *files = malloc(MAX(n, 1) * sizeof *files);
    ASSERT(files);
    // Guests see the project folder only, not the folders added to it: the
    // mounted entries come last, so the project's own are a prefix.
    // With folders added, the first entry is the project folder itself.
    u32 skip = snap->mount_count && snap->count ? 1 : 0, own = skip;
    while (own < snap->count && !snap->entries[own].mount) own++;
    n = MIN(n, own - skip);
    for (u32 i = 0; i < n; i++)
        files[i] = (SessionFile){snap->entries[skip + i].path, snap->entries[skip + i].is_dir};
    session_set_files(c->session, files, n, snap->truncated || n < own - skip);
    free(files);
    c->published = snap->fingerprint | 1;
}

// --- a guest's file tree ----------------------------------------------------------------

bool collab_keep_scan(App *app, ProjectSnapshot *snap) {
    Collab *c = app->collab;
    if (!c || !c->swapped) return false;
    project_snapshot_free(c->local);
    c->local = snap;
    return true;
}

// The host's list as a snapshot, so the tree and the file finder show it.
static void show_remote_files(App *app) {
    Collab *c = app->collab;
    const SessionFile *files;
    bool truncated = false;
    u32 n = session_files(c->session, &files, &truncated);
    Arena *arena = arena_new(0);
    ProjectSnapshot *snap = arena_alloc(arena, ProjectSnapshot);
    snap->arena = arena;
    snap->root = str_cstr(arena, str_from_cstr(app->root));
    snap->entries = arena_alloc_n(arena, ProjectEntry, MAX(n, 1));
    snap->truncated = truncated;
    u64 print = 0x636f6c6c6162ull;
    for (u32 i = 0; i < n; i++) {
        ProjectEntry *e = &snap->entries[snap->count++];
        e->path = str_dup(arena, files[i].path);
        e->is_dir = files[i].is_dir;
        usize slash = 0;
        for (usize k = 0; k < e->path.len; k++) {
            if (e->path.ptr[k] != '/') continue;
            e->depth++;
            slash = k + 1;
        }
        e->name = str_sub(e->path, slash, e->path.len);
        snap->file_count += !e->is_dir;
        print = hash_u64(print ^ str_hash(e->path)) + e->is_dir;
    }
    snap->fingerprint = print | 1;
    if (c->swapped) {
        project_snapshot_free(app->project);
    } else {
        c->local = app->project;
        c->swapped = true;
    }
    app->project = snap;
    app->win->tree.rows_stamp = 0;
    app->win->picker.seen_edits = (usize)-1;
    app->dirty = true;
}

static void restore_local_files(App *app) {
    Collab *c = app->collab;
    if (!c->swapped) return;
    project_snapshot_free(app->project);
    app->project = c->local;
    c->local = NULL;
    c->swapped = false;
    app->win->tree.rows_stamp = 0;
    app->win->picker.seen_edits = (usize)-1;
    app->dirty = true;
}

// --- starting and stopping ----------------------------------------------------------------

static void wake(void *user) {
    platform_wake();
}

static void remote_drop(Collab *c) {
    remote_stop(c->remote_link);
    c->remote_link = NULL;
    c->remote_joined = false;
    c->remote_label[0] = 0;
    crypto_wipe(&c->remote_inv, sizeof c->remote_inv);
}

static void stop(App *app) {
    Collab *c = app->collab;
    if (!c->session) {
        if (c->remote_link) remote_drop(c);
        return;
    }
    session_free(c->session); // a host's documents come back through host_release
    c->session = NULL;
    if (c->hosting_live) hosting_stop(&c->hosting);
    c->hosting_live = false;
    if (c->remote_link) remote_drop(c); // ends the far side, which saves what was left unsaved
    // A guest keeps what it had open, as copies of its own.
    array_clear(&c->remote);
    array_clear(&c->held);
    while (c->pending.len) pending_remove(c, c->pending.len - 1);
    restore_local_files(app);
    if (!c->closing && !c->host) app_rescan(app);
    c->following = 0;
    c->published = 0;
    c->host = false;
    app->dirty = true;
}

// Where scripts read the invitation instead of the clipboard, which belongs
// to the person at the keyboard.
static bool write_invitation_file(const char *text) {
    const char *path = getenv("WYE_COLLAB_INVITE_FILE");
    if (!path || !*path) return false;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return true;
    if (write(fd, text, strlen(text)) < 0) {
    }
    close(fd);
    return true;
}

static void copy_invitation(App *app) {
    Collab *c = app->collab;
    if (!c->session || !c->host) {
        app_set_status(app, "only the host has the invitation");
        return;
    }
    if (!write_invitation_file(c->hosting.shown)) clipboard_set(str_from_cstr(c->hosting.shown));
    app_set_status(app, "invitation copied: whoever has it can join");
}

static void share(App *app) {
    Collab *c = app->collab;
    if (c->session) {
        app_set_status(app, c->host ? "already sharing this project" : "leave the session first");
        return;
    }
    if (app->no_project) {
        app_set_status(app, "open a folder to share it");
        return;
    }
    char error[200];
    if (!hosting_start(&c->hosting, c->relay[0] ? c->relay : NULL, c->listen_port, error,
                       sizeof error)) {
        app_set_status(app, "cannot share: %s", error);
        return;
    }
    c->hosting_live = true;
    c->host = true;
    c->note[0] = 0;
    c->session = session_new(&(SessionConfig){.host = true,
                                              .invitation = c->hosting.invitation,
                                              .password = getenv("WYE_RELAY_PASSWORD"),
                                              .name = c->name,
                                              .guests_read_only = c->guests_read_only,
                                              .root = app->root,
                                              .ops = {.user = app,
                                                      .open = host_open,
                                                      .release = host_release,
                                                      .save = host_save,
                                                      .dirty = host_dirty,
                                                      .lsp = host_lsp},
                                              .wake = wake,
                                              .wake_user = app});
    c->state_seen = SESSION_CONNECTING;
    c->selected = 0;
    publish_files(app);
    copy_invitation(app);
    if (!app_side_shown(app, SIDE_COLLAB)) app_toggle_side(app, SIDE_COLLAB, FOCUS_COLLAB);
    app->win->focus = FOCUS_EDITOR;
}

static void join_with(App *app, Invitation *inv);

static void join_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    Collab *c = app->collab;
    Invitation inv;
    if (c->session) return;
    if (!invitation_parse(text, &inv)) {
        app_set_status(app, "not an invitation: it starts with wye://");
        return;
    }
    join_with(app, &inv);
}

static void join_with(App *app, Invitation *inv_in) {
    Collab *c = app->collab;
    Invitation inv = *inv_in;
    crypto_wipe(inv_in, sizeof *inv_in);
    c->host = false;
    c->note[0] = 0;
    c->session = session_new(&(SessionConfig){.invitation = inv,
                                              .password = getenv("WYE_RELAY_PASSWORD"),
                                              .name = c->name,
                                              .wake = wake,
                                              .wake_user = app});
    crypto_wipe(&inv, sizeof inv);
    c->state_seen = SESSION_CONNECTING;
    c->files_seen = 0;
    c->selected = 0;
    if (!app_side_shown(app, SIDE_COLLAB)) app_toggle_side(app, SIDE_COLLAB, FOCUS_COLLAB);
    app->win->focus = FOCUS_EDITOR;
    app_set_status(app, "joining");
}

static void join(App *app) {
    if (app->collab->session || app->collab->remote_link) {
        app_set_status(app, "leave the session first");
        return;
    }
    picker_open(app, PICK_INPUT, "Invitation (wye://...)", join_answer);
}

// --- remote projects ----------------------------------------------------------------------

void collab_open_remote(App *app, const char *text) {
    Collab *c = app->collab;
    if (c->session || c->remote_link) {
        app_set_status(app, "leave the shared or remote project first");
        return;
    }
    RemoteTarget t;
    const char *why;
    if (!remote_parse(str_from_cstr(text), &t, &why)) {
        app_set_status(app, "%s", why);
        return;
    }
    const RemoteSettings *rs = &app->settings.remote;
    RemoteConfig rc = {.ssh = rs->ssh,
                       .docker = rs->docker,
                       .host_command = rs->host_command,
                       .servers = rs->servers};
    ArenaMark scratch = scratch_begin(NULL);
    Str logs = str_fmt(scratch.arena, "%.*s/logs", STR_ARG(config_dir(scratch.arena)));
    os_make_dir(str_cstr(scratch.arena, config_dir(scratch.arena)));
    os_make_dir(str_cstr(scratch.arena, logs));
    char *log = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/remote.log", STR_ARG(logs)));
    char error[300];
    c->remote_link = remote_start(&t, &rc, log, &c->remote_inv, error, sizeof error);
    scratch_end(scratch);
    if (!c->remote_link) {
        app_set_status(app, "cannot open the remote project: %s", error);
        return;
    }
    c->remote_target = t;
    remote_label(&t, c->remote_label, sizeof c->remote_label);
    c->remote_joined = false;
    c->note[0] = 0;
    app_set_status(app, "connecting to %s", c->remote_label);
    if (!app_side_shown(app, SIDE_COLLAB)) app_toggle_side(app, SIDE_COLLAB, FOCUS_COLLAB);
    app->win->focus = FOCUS_EDITOR;
}

static void remote_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    ArenaMark scratch = scratch_begin(NULL);
    collab_open_remote(app, str_cstr(scratch.arena, str_trim(text)));
    scratch_end(scratch);
}

static void ask_remote(App *app) {
    if (app->collab->session || app->collab->remote_link) {
        app_set_status(app, "leave the shared or remote project first");
        return;
    }
    picker_open(app, PICK_INPUT,
                "Remote folder: ssh://user@host/path, host:path, docker://name/path",
                remote_answer);
}

// The transport: once the far side is there, join it; when it ends, so does the project.
static void remote_tick(App *app) {
    Collab *c = app->collab;
    if (!c->remote_link) return;
    char why[300];
    RemoteState state = remote_poll(c->remote_link, why, sizeof why);
    if (state == REMOTE_ENDED) {
        snprintf(c->note, sizeof c->note, "%s: %s", c->remote_label, why);
        app_set_status(app, "remote project closed: %s", why);
        stop(app);
        app->dirty = true;
        return;
    }
    if (state == REMOTE_READY && !c->remote_joined) {
        c->remote_joined = true;
        join_with(app, &c->remote_inv);
        app_set_status(app, "logged in to %s", c->remote_label);
    }
}

bool collab_remote_shell(App *app, Arena *arena, Str command, char ***argv) {
    Collab *c = app->collab;
    if (!c || !c->remote_link || !c->session) return false;
    const RemoteSettings *rs = &app->settings.remote;
    RemoteConfig rc = {.ssh = rs->ssh, .docker = rs->docker, .host_command = rs->host_command};
    *argv = remote_shell_argv(arena, &c->remote_target, &rc, command);
    return true;
}

const struct RemoteTarget *collab_remote_target(App *app) {
    Collab *c = app->collab;
    return c && c->remote_link && c->session ? &c->remote_target : NULL;
}

const char *collab_remote_label(App *app) {
    Collab *c = app->collab;
    return c && c->remote_link && c->remote_label[0] ? c->remote_label : NULL;
}

// --- following ----------------------------------------------------------------------------

static const Participant *participant(const Collab *c, u32 replica) {
    const Participant *list;
    u32 n = c->session ? session_participants(c->session, &list) : 0;
    for (u32 i = 0; i < n; i++)
        if (list[i].replica == replica) return &list[i];
    return NULL;
}

// The shared file the active tab shows, as the others name it; "" for none.
static Str my_location(App *app, Arena *arena, Tab **tab) {
    Collab *c = app->collab;
    Tab *t = app_text_tab(app);
    *tab = t;
    if (!t || t->od->multi || t->od->title) return S("");
    if (!c->host)
        return collab_is_remote(t->od) ? str_dup(arena, str_from_cstr(t->od->shared_name)) : S("");
    Str root = str_from_cstr(app->root), path = str_from_cstr(t->od->path ? t->od->path : "");
    if (!str_starts_with(path, root) || path.len <= root.len || path.ptr[root.len] != '/')
        return S("");
    return str_dup(arena, str_sub(path, root.len + 1, path.len));
}

static void unfollow(App *app, const char *why) {
    Collab *c = app->collab;
    if (!c->following) return;
    const Participant *p = participant(c, c->following);
    app_set_status(app, "no longer following %s%s", p ? p->name : "them", why);
    c->unfollowed = c->following;
    c->unfollowed_ns = app->now_ns;
    c->following = 0;
    c->follow_asked[0] = 0;
}

void collab_input(App *app, const Event *ev) {
    Collab *c = app->collab;
    if (!c || !c->following) return;
    if (ev->kind == EV_KEY_DOWN || ev->kind == EV_TEXT || ev->kind == EV_MOUSE_DOWN ||
        ev->kind == EV_SCROLL)
        unfollow(app, "");
}

static void follow_tick(App *app) {
    Collab *c = app->collab;
    if (!c->following) return;
    const Participant *p = participant(c, c->following);
    if (!p || !p->online) {
        unfollow(app, ": they left");
        return;
    }
    if (!p->path[0]) return;
    ArenaMark scratch = scratch_begin(NULL);
    Tab *t;
    Str mine = my_location(app, scratch.arena, &t), theirs = str_from_cstr(p->path);
    if (!str_eq(mine, theirs)) {
        // Go to their file; asked once, then again only after a while.
        bool asked = !strcmp(c->follow_asked, p->path) && app->now_ns < c->follow_retry_ns;
        if (!asked) {
            snprintf(c->follow_asked, sizeof c->follow_asked, "%s", p->path);
            c->follow_retry_ns = app->now_ns + 3000000000ull;
            if (c->host)
                app_open_path(app, p->path);
            else
                open_remote(app, theirs, false, (LspPos){0});
        }
    } else {
        // The same file: go where their cursor is.
        Buffer *buf = t->od->doc->buf;
        u32 n = 0;
        const Selection *sel = buf_selections(buf, p->replica, &n);
        if (n) {
            u32 at =
                buf_anchor_offset(buf, sel[n - 1].reversed ? sel[n - 1].start : sel[n - 1].end);
            SelRange here = editor_primary(t->ed);
            if (here.start != at || here.end != at) {
                editor_set_cursor(t->ed, at);
                app->dirty = true;
            }
        }
    }
    scratch_end(scratch);
}

static void toggle_follow(App *app) {
    Collab *c = app->collab;
    const Participant *p = participant(c, c->selected);
    // The key or click that asked for this has just ended the following.
    bool just_stopped = c->unfollowed == c->selected && c->unfollowed_ns == app->now_ns;
    if (!c->session || !p || p->self) {
        app_set_status(app, "choose somebody in the collab panel to follow");
    } else if (just_stopped) {
    } else if (!p->online) {
        app_set_status(app, "%s is not connected", p->name);
    } else {
        c->following = p->replica;
        c->follow_asked[0] = 0;
        app->win->focus = FOCUS_EDITOR;
        app_set_status(app, "following %s until you do something", p->name);
    }
}

static void toggle_read_only(App *app) {
    Collab *c = app->collab;
    const Participant *p = participant(c, c->selected);
    if (!c->session || !c->host) {
        app_set_status(app, "only the host decides who may edit");
    } else if (!p || p->host) {
        app_set_status(app, "choose a guest in the collab panel");
    } else {
        // Read before the change: the list `p` points into is made again by it.
        bool was = p->read_only;
        char name[sizeof p->name];
        snprintf(name, sizeof name, "%s", p->name);
        session_set_read_only(c->session, p->replica, !was);
        app_set_status(app, was ? "%s may edit" : "%s may only read", name);
    }
}

// --- language servers, for a guest ----------------------------------------------------------

u64 collab_lsp_request(App *app, Tab *t, int kind, u32 offset, char trigger) {
    if (!collab_is_remote(t->od)) return 0;
    return session_lsp_request(app->collab->session, t->od->doc->buf, (SessionLspKind)kind, offset,
                               trigger);
}

void collab_definition(App *app, Tab *t, u32 offset) {
    Collab *c = app->collab;
    c->definition_request = collab_lsp_request(app, t, SLSP_DEFINITION, offset, 0);
    if (!c->definition_request) app_set_status(app, "not connected to the host");
}

u32 collab_diagnostics(const OpenDoc *od, Arena *arena, LspDiagnostic **out) {
    *out = NULL;
    if (!collab_is_remote(od)) return 0;
    const SessionDiagnostic *d;
    const Buffer *buf = od->doc->buf;
    u32 n = session_diagnostics(od->app->collab->session, buf, &d);
    *out = arena_alloc_n(arena, LspDiagnostic, MAX(n, 1));
    for (u32 i = 0; i < n; i++) {
        u32 start = buf_anchor_offset(buf, d[i].start), end = buf_anchor_offset(buf, d[i].end);
        (*out)[i] =
            (LspDiagnostic){start, MAX(start, end), (LspSeverity)d[i].severity, d[i].message};
    }
    return n;
}

static void lsp_answer(App *app, const SessionEvent *ev) {
    Collab *c = app->collab;
    if (ev->lsp == SLSP_HOVER) {
        assist_remote_hover(app, ev->request, ev->ok ? ev->text : S(""));
    } else if (ev->lsp == SLSP_COMPLETION) {
        assist_remote_completion(app, ev->request, ev->items, ev->ok ? ev->count : 0,
                                 ev->incomplete);
    } else if (ev->request == c->definition_request) {
        c->definition_request = 0;
        if (!ev->ok || !ev->count) {
            app_set_status(app, ev->ok ? "no definition found"
                                       : "the host's language server has no answer");
        } else if (!ev->locations[0].in_project) {
            app_set_status(app, "defined outside the shared project");
        } else {
            assist_push_place(app);
            open_remote(app, ev->locations[0].path, true, ev->locations[0].pos);
        }
    }
}

// --- life cycle ---------------------------------------------------------------------------

void collab_init(App *app) {
    Collab *c = calloc(1, sizeof *c);
    ASSERT(c);
    app->collab = c;
}

void collab_shutdown(App *app) {
    Collab *c = app->collab;
    if (!c) return;
    c->closing = true;
    stop(app);
    array_free(&c->held);
    array_free(&c->remote);
    array_free(&c->pending);
    free(c);
    app->collab = NULL;
}

// "collab": { "relay": "host:port", "name": "Ada", "read_only": false, "listen_port": 0 }
void collab_configure(App *app, const JsonValue *settings) {
    Collab *c = app->collab;
    const JsonValue *v = json_get(settings, "collab");
    const char *user = getenv("USER");
    Str relay = json_str(json_get(v, "relay"), S(""));
    Str name = json_str(json_get(v, "name"), str_from_cstr(user && *user ? user : "someone"));
    if (!utf8_valid(name) || !name.len) name = S("someone");
    snprintf(c->relay, sizeof c->relay, "%.*s", (int)MIN(relay.len, sizeof c->relay - 1),
             relay.ptr);
    usize n = MIN(name.len, sizeof c->name - 1);
    while (n && n < name.len && ((u8)name.ptr[n] & 0xc0) == 0x80) n--;
    memcpy(c->name, name.ptr, n);
    c->name[n] = 0;
    const JsonValue *ro = json_get(v, "read_only");
    c->guests_read_only = ro && ro->type == JSON_BOOL && ro->boolean;
    i64 port = json_int(json_get(v, "listen_port"), 0);
    c->listen_port = port > 0 && port < 65536 ? (u16)port : 0;
}

static void publish_one(App *app, Tab *t) {
    Collab *c = app->collab;
    if (t->kind != TAB_TEXT || t->od->multi) return;
    Buffer *buf = t->od->doc->buf;
    bool shared = c->host ? session_shares_buffer(c->session, buf) : collab_is_remote(t->od);
    u32 n = 0;
    // Once per document: from then on the editor publishes by itself.
    if (shared && (buf_selections(buf, session_replica(c->session), &n), n == 0))
        editor_set_publish_selections(t->ed, true);
}

static void announce_people(App *app, Collab *c);

void collab_tick(App *app) {
    Collab *c = app->collab;
    if (c) remote_tick(app);
    if (!c || !c->session) return;
    session_poll(c->session);
    SessionEvent ev;
    while (session_next_event(c->session, &ev)) {
        switch (ev.kind) {
        case SEV_OPENED:
            remote_opened(app, &ev);
            break;
        case SEV_OPEN_FAILED:
            for (usize i = 0; i < c->pending.len; i++) {
                if (c->pending.items[i].request != ev.request) continue;
                app_set_status(app, "cannot open %s: %.*s", c->pending.items[i].path,
                               STR_ARG(ev.message));
                pending_remove(c, i);
                break;
            }
            break;
        case SEV_SAVED:
            if (ev.ok)
                app_set_status(app, "saved %.*s on the host", STR_ARG(ev.path));
            else
                app_set_status(app, "not saved: %.*s", STR_ARG(ev.message));
            break;
        case SEV_GONE:
            if (session_state(c->session) != SESSION_ENDED)
                app_set_status(app, "%.*s is no longer shared; this is a copy", STR_ARG(ev.path));
            break;
        case SEV_LSP:
            lsp_answer(app, &ev);
            break;
        case SEV_DIAGNOSTICS:
            break;
        }
        app->dirty = true;
    }
    SessionState state = session_state(c->session);
    if (state != c->state_seen) {
        if (state == SESSION_ONLINE && c->remote_link)
            app_set_status(app, "opened %s", c->remote_label);
        else if (state == SESSION_ONLINE)
            app_set_status(app, c->host ? "sharing: guests can join" : "joined");
        else if (state == SESSION_OFFLINE)
            app_set_status(app, "connection lost (%s); trying again", session_error(c->session));
        c->state_seen = state;
        app->dirty = true;
    }
    if (state == SESSION_ENDED) {
        snprintf(c->note, sizeof c->note, "%s", session_error(c->session));
        app_set_status(app, "collaboration ended: %s", c->note);
        stop(app);
        return;
    }
    if (session_revision(c->session) != c->revision_seen) {
        c->revision_seen = session_revision(c->session);
        announce_people(app, c);
        app->dirty = true;
    }
    if (c->host) {
        publish_files(app);
    } else if (session_files_revision(c->session) != c->files_seen) {
        c->files_seen = session_files_revision(c->session);
        show_remote_files(app);
    }
    app_each_editor_tab(app, publish_one);
    follow_tick(app);
    ArenaMark scratch = scratch_begin(NULL);
    Tab *t;
    session_set_location(c->session, my_location(app, scratch.arena, &t), c->following);
    scratch_end(scratch);
}

static bool replica_in(const u32 *list, u32 count, u32 replica) {
    for (u32 i = 0; i < count; i++)
        if (list[i] == replica) return true;
    return false;
}

// Somebody who joined or left, for a screen reader.
static void announce_people(App *app, Collab *c) {
    const Participant *people;
    u32 n = session_participants(c->session, &people);
    u32 now[ARRAY_LEN(c->online)], count = 0;
    for (u32 i = 0; i < n && count < ARRAY_LEN(now); i++) {
        if (people[i].self || !people[i].online) continue;
        now[count++] = people[i].replica;
        if (!replica_in(c->online, c->online_count, people[i].replica))
            app_announcef(app, ANNOUNCE_COLLABORATION, "%s joined", people[i].name);
    }
    for (u32 i = 0; i < n; i++)
        if (!people[i].self && !replica_in(now, count, people[i].replica) &&
            replica_in(c->online, c->online_count, people[i].replica))
            app_announcef(app, ANNOUNCE_COLLABORATION, "%s left", people[i].name);
    memcpy(c->online, now, count * sizeof now[0]);
    c->online_count = count;
}

// --- the panel ------------------------------------------------------------------------------

static RectF button(App *app, RectF r, const char *label, bool strong) {
    ui_button(app, r, str_from_cstr(label), strong ? UI_BUTTON_PRIMARY : UI_BUTTON_OUTLINE, 0);
    return r;
}

void collab_panel_draw(App *app, RectF area) {
    Collab *c = app->collab;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    f32 pad = px(app, UI_PANEL_PAD), lh = m.line_height, left = area.x + pad,
        right = area.x + area.w - pad;
    f32 y = area.y + px(app, 4), button_h = lh + px(app, 10);
    c->share_button = c->join_button = c->copy_button = c->leave_button = c->list = (RectF){0};
    gfx_clip(r, &area);
    if (!c->session && c->remote_link) {
        draw_text_styled(r, app->win->ui_fonts, S("Remote project"), left, y + m.baseline,
                         g_theme.text, left, right, FONT_BOLD);
        y += lh;
        char line[400];
        snprintf(line, sizeof line, "connecting to %s", c->remote_label);
        draw_text(r, app->win->ui_fonts, str_from_cstr(line), left, y + m.baseline, g_theme.dim,
                  left, right);
        gfx_clip(r, NULL);
        return;
    }
    if (!c->session) {
        draw_text_styled(r, app->win->ui_fonts, S("Not sharing"), left, y + m.baseline,
                         g_theme.text, left, right, FONT_BOLD);
        y += lh + px(app, 4);
        if (c->note[0]) {
            draw_text(r, app->win->ui_fonts, str_from_cstr(c->note), left, y + m.baseline,
                      g_theme.warn, left, right);
            y += lh + px(app, 4);
        }
        static const char *const lines[] = {"Share this folder with other",
                                            "people, or join a folder",
                                            "somebody shares with you."};
        for (usize i = 0; i < ARRAY_LEN(lines); i++, y += lh)
            draw_text(r, app->win->ui_fonts, str_from_cstr(lines[i]), left, y + m.baseline,
                      g_theme.dim, left, right);
        y += px(app, 8);
        c->share_button =
            button(app, (RectF){left, y, right - left, button_h}, "Share Project", true);
        y += button_h + px(app, 6);
        c->join_button = button(app, (RectF){left, y, right - left, button_h}, "Join…", false);
        gfx_clip(r, NULL);
        return;
    }
    SessionState state = session_state(c->session);
    draw_text_styled(r, app->win->ui_fonts,
                     c->host          ? S("Sharing this project")
                     : c->remote_link ? S("Remote project")
                                      : S("In a shared project"),
                     left, y + m.baseline, g_theme.text, left, right, FONT_BOLD);
    y += lh;
    if (c->remote_link) {
        draw_text(r, app->win->ui_fonts, str_from_cstr(c->remote_label), left, y + m.baseline,
                  g_theme.dim, left, right);
        y += lh;
    }
    char line[240];
    if (state == SESSION_ONLINE)
        snprintf(line, sizeof line, "%s",
                 c->relay[0] && c->host ? "connected, through the relay" : "connected");
    else if (state == SESSION_CONNECTING)
        snprintf(line, sizeof line, "connecting%s%s", session_error(c->session)[0] ? ": " : "",
                 session_error(c->session));
    else
        snprintf(line, sizeof line, "offline, trying again: %s", session_error(c->session));
    draw_text(r, app->win->ui_fonts, str_from_cstr(line), left, y + m.baseline,
              state == SESSION_ONLINE ? g_theme.good : g_theme.warn, left, right);
    y += lh + px(app, 6);
    if (!c->host && session_read_only(c->session)) {
        draw_text(r, app->win->ui_fonts, S("The host lets you read, not edit."), left,
                  y + m.baseline, g_theme.dim, left, right);
        y += lh + px(app, 6);
    }
    if (c->host) {
        // The invitation, broken where the panel ends.
        draw_text(r, app->win->ui_fonts, S("Invitation"), left, y + m.baseline, g_theme.dim, left,
                  right);
        y += lh;
        // In the text's font, which is monospaced: as many characters fit on every line.
        Str inv = str_from_cstr(c->hosting.shown);
        f32 cell = MAX(fontset_metrics(app->win->fonts).space_width, 1);
        usize per_line = (usize)MAX((right - left) / cell, 8);
        for (usize at = 0; at < inv.len; at += per_line, y += lh)
            draw_text(r, app->win->fonts, str_sub(inv, at, at + per_line), left, y + m.baseline,
                      g_theme.text, left, right);
        y += px(app, 4);
        c->copy_button =
            button(app, (RectF){left, y, right - left, button_h}, "Copy Invitation", false);
        y += button_h + px(app, 8);
    }
    draw_text(r, app->win->ui_fonts, S("People"), left, y + m.baseline, g_theme.dim, left, right);
    y += lh + px(app, 2);

    const Participant *people;
    u32 n = session_participants(c->session, &people);
    f32 rh = 2 * lh + px(app, 6);
    c->row_h = rh;
    c->leave_button = (RectF){left, area.y + area.h - button_h - pad, right - left, button_h};
    c->list = (RectF){area.x, y, area.w, MAX(c->leave_button.y - px(app, 6) - y, 0)};
    f64 max = MAX((f64)n * rh - c->list.h, 0);
    c->scroll = CLAMP(c->scroll, 0, max);
    gfx_clip(r, &c->list);
    for (u32 i = 0; i < n; i++) {
        const Participant *p = &people[i];
        f32 top = c->list.y + (f32)i * rh - (f32)floor(c->scroll);
        if (top + rh < c->list.y || top > c->list.y + c->list.h) continue;
        if (p->replica == c->selected)
            gfx_rect(r, (RectF){area.x, top, area.w, rh},
                     app->win->focus == FOCUS_COLLAB ? g_theme.selection : g_theme.line_highlight);
        // The color their cursor has in the text.
        f32 side = px(app, 10);
        Color color = p->online ? theme_remote(p->replica) : g_theme.inlay;
        gfx_rect_styled(r, (RectF){left, top + roundf((lh - side) * 0.5f) + px(app, 2), side, side},
                        p->self ? g_theme.cursor : color, side * 0.5f, 0, color);
        f32 x = left + side + px(app, 8), base = top + px(app, 2) + m.baseline;
        x = draw_text(r, app->win->ui_fonts, str_from_cstr(p->name), x, base,
                      p->online ? g_theme.text : g_theme.dim, left, right);
        char tags[96];
        snprintf(tags, sizeof tags, "%s%s%s%s", p->self ? " (you)" : "", p->host ? "  host" : "",
                 p->read_only ? "  read-only" : "", p->online ? "" : "  away");
        x = draw_text(r, app->win->ui_fonts, str_from_cstr(tags), x, base, g_theme.dim, left,
                      right);
        if (c->following == p->replica)
            draw_text(r, app->win->ui_fonts, S("  following"), x, base, g_theme.accent, left,
                      right);
        const Participant *leader = p->following ? participant(c, p->following) : NULL;
        if (leader)
            snprintf(line, sizeof line, "follows %s", leader->name);
        else
            snprintf(line, sizeof line, "%s", p->path[0] ? p->path : "no shared file");
        draw_text(r, app->win->ui_fonts, str_from_cstr(line), left + side + px(app, 8), base + lh,
                  g_theme.dim, left, right);
    }
    scrollbar_draw(app, c, c->list, c->scroll, max, 0, 0);
    gfx_clip(r, &area);
    button(app, c->leave_button, c->host ? "Stop Sharing" : "Leave", false);
    gfx_clip(r, NULL);
}

static bool row_at(App *app, f32 x, f32 y, u32 *replica) {
    Collab *c = app->collab;
    if (!c->session || !rect_contains(c->list, x, y) || c->row_h <= 0) return false;
    const Participant *people;
    u32 n = session_participants(c->session, &people);
    u32 row = (u32)(((f64)(y - c->list.y) + c->scroll) / c->row_h);
    if (row >= n) return false;
    *replica = people[row].replica;
    return true;
}

void collab_panel_click(App *app, const Event *ev) {
    Collab *c = app->collab;
    f32 x = ev->x, y = ev->y;
    u32 replica;
    if (rect_contains(c->share_button, x, y)) {
        app_run_action(app, "collab-share-project");
    } else if (rect_contains(c->join_button, x, y)) {
        app_run_action(app, "collab-join");
    } else if (rect_contains(c->copy_button, x, y)) {
        app_run_action(app, "collab-copy-invitation");
    } else if (rect_contains(c->leave_button, x, y)) {
        app_run_action(app, "collab-leave");
    } else if (row_at(app, x, y, &replica)) {
        c->selected = replica;
        if (ev->clicks >= 2) toggle_follow(app);
    }
    app->dirty = true;
}

void collab_panel_scroll(App *app, f64 dy) {
    app->collab->scroll += dy;
    app->dirty = true;
}

void collab_panel_context(App *app, const Event *ev) {
    Collab *c = app->collab;
    u32 replica;
    MenuRowDef rows[8];
    usize n = 0;
    if (row_at(app, ev->x, ev->y, &replica)) {
        c->selected = replica;
        app->win->focus = FOCUS_COLLAB;
        const Participant *p = participant(c, replica);
        if (p && !p->self) {
            rows[n++] = (MenuRowDef){c->following == replica ? "Stop Following" : "Follow",
                                     "collab-follow"};
            if (c->host)
                rows[n++] = (MenuRowDef){p->read_only ? "Allow Editing" : "Make Read-Only",
                                         "collab-toggle-read-only"};
            rows[n++] = (MenuRowDef){"-", NULL};
        }
    }
    if (c->session) {
        if (c->host) rows[n++] = (MenuRowDef){"Copy Invitation", "collab-copy-invitation"};
        rows[n++] = (MenuRowDef){c->host ? "Stop Sharing" : "Leave", "collab-leave"};
    } else {
        rows[n++] = (MenuRowDef){"Share Project…", "collab-share-project"};
        rows[n++] = (MenuRowDef){"Join…", "collab-join"};
    }
    menus_open_rows(app, ev->x, ev->y, rows, n);
    app->dirty = true;
}

Editor *collab_editor(App *app) {
    UNUSED(app);
    return NULL;
}

bool collab_enabled(App *app, const char *action) {
    Collab *c = app->collab;
    const Participant *p = c->session ? participant(c, c->selected) : NULL;
    if (!strcmp(action, "collab-share-project"))
        return !c->session && !c->remote_link && !app->no_project;
    if (!strcmp(action, "collab-join") || !strcmp(action, "open-remote-project"))
        return !c->session && !c->remote_link;
    if (!strcmp(action, "collab-leave")) return c->session != NULL || c->remote_link != NULL;
    if (!strcmp(action, "collab-copy-invitation")) return c->session && c->host;
    if (!strcmp(action, "collab-follow")) return c->following || (p && !p->self && p->online);
    if (!strcmp(action, "collab-toggle-read-only")) return c->session && c->host && p && !p->host;
    if (!strcmp(action, "collab-next-person") || !strcmp(action, "collab-previous-person"))
        return c->session != NULL;
    return true;
}

static void select_step(App *app, int delta) {
    Collab *c = app->collab;
    const Participant *people;
    u32 n = c->session ? session_participants(c->session, &people) : 0;
    if (!n) return;
    i64 at = delta > 0 ? -1 : (i64)n;
    for (u32 i = 0; i < n; i++)
        if (people[i].replica == c->selected) at = i;
    at = CLAMP(at + delta, 0, (i64)n - 1);
    c->selected = people[at].replica;
    f64 top = (f64)at * c->row_h;
    if (top < c->scroll) c->scroll = top;
    if (top + c->row_h > c->scroll + c->list.h) c->scroll = top + c->row_h - c->list.h;
    app->dirty = true;
}

void act_collab(App *app, int what, int b) {
    Collab *c = app->collab;
    switch (what) {
    case COLLAB_PANEL:
        app_toggle_side(app, SIDE_COLLAB, FOCUS_COLLAB);
        break;
    case COLLAB_SHARE:
        share(app);
        break;
    case COLLAB_JOIN:
        join(app);
        break;
    case COLLAB_OPEN_REMOTE:
        ask_remote(app);
        break;
    case COLLAB_LEAVE:
        if (!c->session && !c->remote_link) {
            app_set_status(app, "not in a shared project");
        } else {
            app_set_status(app, c->remote_link ? "closed the remote project"
                                : c->host      ? "stopped sharing"
                                               : "left the shared project");
            c->note[0] = 0;
            stop(app);
        }
        break;
    case COLLAB_FOLLOW:
        if (c->following)
            unfollow(app, "");
        else
            toggle_follow(app);
        break;
    case COLLAB_COPY_INVITE:
        copy_invitation(app);
        break;
    case COLLAB_TOGGLE_READ_ONLY:
        toggle_read_only(app);
        break;
    case COLLAB_SELECT:
        select_step(app, b);
        break;
    }
    app->dirty = true;
}
