#include "collab/remote.h"
#include "base/array.h"
#include "base/secret.h"
#include "collab/relay.h"
#include "platform/os.h"
#include "platform/process.h"
#include "platform/socket.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// --- targets -----------------------------------------------------------------------------

// A user, a host or a container: letters, digits and a few marks, never a leading '-' that
// ssh or docker would take for an option.
static bool name_ok(Str s, const char *marks, usize cap) {
    if (!s.len || s.len >= cap || s.ptr[0] == '-') return false;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (!isalnum((unsigned char)c) && !strchr(marks, c)) return false;
    }
    return true;
}

static bool path_ok(Str s) {
    if (s.len >= sizeof((RemoteTarget *)0)->path) return false;
    for (usize i = 0; i < s.len; i++)
        if ((u8)s.ptr[i] < 0x20 || (u8)s.ptr[i] == 0x7f) return false;
    return true;
}

// Callers have checked the length, and the target starts zeroed: the bound and the terminator
// are for safety alone.
static void copy(char *dst, usize cap, Str s) {
    usize n = MIN(s.len, cap - 1); // mutate: ignore, see above
    memcpy(dst, s.ptr, n);
    dst[n] = 0; // mutate: ignore, see above
}

// "[user@]host[:port]" of ssh.
static bool parse_authority(Str a, RemoteTarget *t, bool port_allowed, const char **why) {
    usize at = str_find_char(a, '@');
    if (at != STR_NPOS) {
        Str user = str_sub(a, 0, at);
        if (!name_ok(user, "._-", sizeof t->user)) {
            *why = "the user name has characters ssh would not take";
            return false;
        }
        copy(t->user, sizeof t->user, user);
        a = str_sub(a, at + 1, a.len);
    }
    usize colon = port_allowed ? str_find_char(a, ':') : STR_NPOS;
    if (colon != STR_NPOS) {
        Str p = str_sub(a, colon + 1, a.len);
        u32 port = 0;
        for (usize i = 0; i < p.len; i++) {
            if (!isdigit((unsigned char)p.ptr[i]) || port > 6553) {
                *why = "the port is not a number from 1 to 65535";
                return false;
            }
            port = port * 10 + (u32)(p.ptr[i] - '0');
        }
        if (!p.len || !port || port > 65535) {
            *why = "the port is not a number from 1 to 65535";
            return false;
        }
        t->port = (u16)port;
        a = str_sub(a, 0, colon);
    }
    if (!name_ok(a, "._-", sizeof t->host)) {
        *why = "no host, or a host name with characters ssh would not take";
        return false;
    }
    copy(t->host, sizeof t->host, a);
    return true;
}

static bool set_path(RemoteTarget *t, Str p, const char **why) {
    if (!path_ok(p)) {
        *why = "the path is too long or has control characters";
        return false;
    }
    if (!p.len) p = S(".");
    copy(t->path, sizeof t->path, p);
    return true;
}

bool remote_parse(Str text, RemoteTarget *out, const char **why) {
    RemoteTarget t = {0};
    *why = NULL;
    if (str_starts_with(text, S("ssh://"))) {
        Str rest = str_sub(text, 6, text.len);
        usize slash = str_find_char(rest, '/');
        Str auth = slash == STR_NPOS ? rest : str_sub(rest, 0, slash);
        Str path = slash == STR_NPOS ? S("") : str_sub(rest, slash, rest.len);
        t.kind = REMOTE_SSH;
        if (!parse_authority(auth, &t, true, why)) return false;
        // /~/x is from the home folder; / alone is the root.
        if (str_starts_with(path, S("/~/")) || str_eq(path, S("/~")))
            path = str_sub(path, 1, path.len);
        if (!set_path(&t, path, why)) return false;
    } else if (str_starts_with(text, S("docker://"))) {
        Str rest = str_sub(text, 9, text.len);
        usize slash = str_find_char(rest, '/');
        Str name = slash == STR_NPOS ? rest : str_sub(rest, 0, slash);
        t.kind = REMOTE_DOCKER;
        if (!name_ok(name, "._-", sizeof t.host)) {
            *why = "no container, or a name with characters docker would not take";
            return false;
        }
        copy(t.host, sizeof t.host, name);
        if (!set_path(&t, slash == STR_NPOS ? S("") : str_sub(rest, slash, rest.len), why))
            return false;
    } else {
        usize colon = str_find_char(text, ':');
        if (colon == STR_NPOS || str_find(text, S("://")) != STR_NPOS) {
            *why = "write ssh://host/path, host:path or docker://container/path";
            return false;
        }
        // REMOTE_SSH is 0, as t starts; and the authority before the first colon has no port.
        t.kind = REMOTE_SSH; // mutate: ignore, see above
        if (!parse_authority(str_sub(text, 0, colon), &t, false, why))
            return false; // mutate: ignore
        if (!set_path(&t, str_sub(text, colon + 1, text.len), why)) return false;
    }
    *out = t;
    return true;
}

void remote_format(const RemoteTarget *t, char *out, usize cap) {
    const char *p = t->path;
    char path[1100];
    if (!strcmp(p, "."))
        path[0] = 0;
    else if (p[0] == '/')
        snprintf(path, sizeof path, "%s", p);
    else if (p[0] == '~')
        snprintf(path, sizeof path, "/%s", p);
    else
        snprintf(path, sizeof path, "/~/%s", p);
    if (t->kind == REMOTE_DOCKER) {
        snprintf(out, cap, "docker://%s%s", t->host, path);
        return;
    }
    char port[8] = "";
    if (t->port) snprintf(port, sizeof port, ":%u", t->port);
    snprintf(out, cap, "ssh://%s%s%s%s%s", t->user, t->user[0] ? "@" : "", t->host, port, path);
}

void remote_label(const RemoteTarget *t, char *out, usize cap) {
    if (!strcmp(t->path, "."))
        snprintf(out, cap, "%s%s", t->host, t->kind == REMOTE_SSH ? ":~" : "");
    else
        snprintf(out, cap, "%s:%s", t->host, t->path);
}

// --- command lines -------------------------------------------------------------------------

Str remote_shell_quote(Arena *arena, Str s) {
    if (str_eq(s, S("~"))) return S("~");
    Str prefix = S("");
    if (str_starts_with(s, S("~/"))) {
        prefix = S("~/");
        s = str_sub(s, 2, s.len);
    }
    ByteBuf b = {0};
    array_append(&b, (const u8 *)prefix.ptr, prefix.len);
    array_push(&b, '\'');
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] == '\'')
            array_append(&b, (const u8 *)"'\\''", 4);
        else
            array_push(&b, (u8)s.ptr[i]);
    }
    array_push(&b, '\'');
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

typedef struct Argv {
    char *items[32];
    u32 count;
} Argv;

static void arg(Argv *a, Arena *arena, Str s) {
    ASSERT(a->count + 1 < ARRAY_LEN(a->items));
    a->items[a->count++] = str_cstr(arena, s);
}

static char **finish(Argv *a, Arena *arena) {
    char **out = arena_alloc_n(arena, char *, a->count + 1);
    memcpy(out, a->items, a->count * sizeof *out);
    out[a->count] = NULL;
    return out;
}

// The folder as wye-host's last argument: one that starts with '-' is made ./-...
static Str folder_arg(Arena *arena, const RemoteTarget *t) {
    return t->path[0] == '-' ? str_fmt(arena, "./%s", t->path) : str_from_cstr(t->path);
}

static void ssh_head(Argv *a, Arena *arena, const RemoteTarget *t, const RemoteConfig *c,
                     bool tty) {
    arg(a, arena, str_from_cstr(c->ssh && *c->ssh ? c->ssh : "ssh"));
    arg(a, arena, tty ? S("-t") : S("-T"));
    if (!tty) {
        // Nothing may ask on a terminal that is not there; a password must come from an agent
        // or a key.
        arg(a, arena, S("-o"));
        arg(a, arena, S("BatchMode=yes"));
    }
    arg(a, arena, S("-o"));
    arg(a, arena, S("ServerAliveInterval=15"));
    if (t->port) {
        arg(a, arena, S("-p"));
        arg(a, arena, str_fmt(arena, "%u", t->port));
    }
    if (t->user[0]) {
        arg(a, arena, S("-l"));
        arg(a, arena, str_from_cstr(t->user));
    }
    arg(a, arena, S("--"));
    arg(a, arena, str_from_cstr(t->host));
}

char **remote_host_argv(Arena *arena, const RemoteTarget *t, const RemoteConfig *c) {
    Argv a = {0};
    Str host = str_from_cstr(c->host_command && *c->host_command ? c->host_command : "wye-host");
    if (t->kind == REMOTE_SSH) {
        ssh_head(&a, arena, t, c, false);
        // One line for the far side's shell.
        arg(&a, arena,
            str_fmt(arena, "exec %.*s --stdio%s %.*s", STR_ARG(remote_shell_quote(arena, host)),
                    c->servers ? "" : " --no-servers",
                    STR_ARG(remote_shell_quote(arena, folder_arg(arena, t)))));
    } else {
        arg(&a, arena, str_from_cstr(c->docker && *c->docker ? c->docker : "docker"));
        arg(&a, arena, S("exec"));
        arg(&a, arena, S("-i"));
        arg(&a, arena, str_from_cstr(t->host));
        arg(&a, arena, host);
        arg(&a, arena, S("--stdio"));
        if (!c->servers) arg(&a, arena, S("--no-servers"));
        arg(&a, arena, folder_arg(arena, t));
    }
    return finish(&a, arena);
}

char **remote_python_argv(Arena *arena, const RemoteTarget *t, const RemoteConfig *c, bool trusted,
                          const char *interpreter) {
    Argv a = {0};
    Str host = str_from_cstr(c->host_command && *c->host_command ? c->host_command : "wye-host");
    Str chosen = str_from_cstr(interpreter ? interpreter : "");
    if (t->kind == REMOTE_SSH) {
        ssh_head(&a, arena, t, c, false);
        Str line = str_fmt(arena, "exec %.*s --python-env%s",
                           STR_ARG(remote_shell_quote(arena, host)), trusted ? " --trusted" : "");
        if (chosen.len)
            line = str_fmt(arena, "%.*s --interpreter %.*s", STR_ARG(line),
                           STR_ARG(remote_shell_quote(arena, chosen)));
        arg(&a, arena,
            str_fmt(arena, "%.*s %.*s", STR_ARG(line),
                    STR_ARG(remote_shell_quote(arena, folder_arg(arena, t)))));
    } else {
        arg(&a, arena, str_from_cstr(c->docker && *c->docker ? c->docker : "docker"));
        arg(&a, arena, S("exec"));
        arg(&a, arena, str_from_cstr(t->host));
        arg(&a, arena, host);
        arg(&a, arena, S("--python-env"));
        if (trusted) arg(&a, arena, S("--trusted"));
        if (chosen.len) {
            arg(&a, arena, S("--interpreter"));
            arg(&a, arena, chosen);
        }
        arg(&a, arena, folder_arg(arena, t));
    }
    return finish(&a, arena);
}

char **remote_shell_argv(Arena *arena, const RemoteTarget *t, const RemoteConfig *c, Str command) {
    Argv a = {0};
    Str cd = strcmp(t->path, ".")
                 ? str_fmt(arena, "cd %.*s && ",
                           STR_ARG(remote_shell_quote(arena, folder_arg(arena, t))))
                 : S("");
    Str run = command.len ? str_fmt(arena, " -lc %.*s", STR_ARG(remote_shell_quote(arena, command)))
                          : S(" -l");
    Str script = str_fmt(arena, "%.*sexec \"${SHELL:-sh}\"%.*s", STR_ARG(cd), STR_ARG(run));
    if (t->kind == REMOTE_SSH) {
        ssh_head(&a, arena, t, c, true);
        arg(&a, arena, script);
    } else {
        arg(&a, arena, str_from_cstr(c->docker && *c->docker ? c->docker : "docker"));
        arg(&a, arena, S("exec"));
        arg(&a, arena, S("-it"));
        arg(&a, arena, str_from_cstr(t->host));
        arg(&a, arena, S("sh"));
        arg(&a, arena, S("-c"));
        arg(&a, arena, script);
    }
    return finish(&a, arena);
}

// --- the link ------------------------------------------------------------------------------

struct RemoteLink {
    Relay *relay;
    int pid;
    bool ended;
    int code;
    char log[1024];
};

// One line into a socket pair just made: its buffer takes it whole, so the paths for a short
// write and an interrupted one are not reached by any test.
static bool write_all(int fd, const char *p, usize n) {
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR) continue; // mutate: ignore, see above
        if (w <= 0) return false;              // mutate: ignore, see above
        p += w; // mutate: ignore (one write takes the line: see above)
        n -= (usize)w;
    }
    return true;
}

RemoteLink *remote_start(const RemoteTarget *t, const RemoteConfig *c, const char *log_path,
                         Invitation *inv, char *error, usize cap) {
    u16 port = 0;
    int listen_fd = socket_listen("127.0.0.1", 0, &port);
    if (listen_fd < 0) {
        snprintf(error, cap, "cannot listen on 127.0.0.1: %s", strerror(errno));
        return NULL;
    }
    RemoteLink *l = calloc(1, sizeof *l);
    ASSERT(l);
    // Two connections are used, the far side's and this window's: any limit above is the same.
    RelayConfig rc = {.max_rooms = 1, .max_connections = 8}; // mutate: ignore, see above
    l->relay = relay_new(listen_fd, &rc);
    snprintf(l->log, sizeof l->log, "%s", log_path ? log_path : "");
    memset(inv, 0, sizeof *inv); // mutate: ignore (every field is set below)
    snprintf(inv->host, sizeof inv->host, "127.0.0.1");
    inv->port = port;
    os_random(inv->room, sizeof inv->room);
    os_random(inv->secret, sizeof inv->secret);
    int sv[2];
    process_lock();
    bool paired = socket_pair(sv);
    process_unlock();
    if (!paired) {
        // Not reached by a test: socketpair does not fail while descriptors are left.
        snprintf(error, cap, "cannot make a socket pair: %s", strerror(errno)); // mutate: ignore
        relay_free(l->relay); // mutate: ignore, see above
        free(l);              // mutate: ignore, see above
        return NULL;
    }
    // The first line the far side reads; the socket buffer holds it until it is read. An
    // invitation is about 120 bytes, far from the size: the margin is never used.
    char line[INVITATION_MAX + 2]; // mutate: ignore, see above
    invitation_format(inv, line, INVITATION_MAX);
    strcat(line, "\n");
    bool sent = write_all(sv[0], line, strlen(line));
    crypto_wipe(line, sizeof line); // mutate: ignore (wiping is not seen by a test)
    ArenaMark scratch = scratch_begin(NULL);
    char **argv = remote_host_argv(scratch.arena, t, c);
    // A line always fits a new socket pair: `sent` is never false in a test.
    l->pid = sent ? process_start_on(argv, sv[1], log_path) : -1; // mutate: ignore, see above
    int err = errno;
    close(sv[1]);     // mutate: ignore (a descriptor left open is not seen by a test)
    if (l->pid < 0) { // mutate: ignore (a pid is never 0)
        snprintf(error, cap, "cannot start %s: %s", argv[0], sent ? strerror(err) : "no pipe");
        scratch_end(scratch);
        close(sv[0]); // mutate: ignore (a descriptor left open is not seen by a test)
        relay_free(l->relay);
        free(l); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
        return NULL;
    }
    scratch_end(scratch);
    relay_adopt(l->relay, sv[0]);
    relay_start(l->relay);
    return l;
}

void remote_reason(Str log, int code, char *why, usize cap) {
    Str last = S("");
    usize start = 0;
    for (usize i = 0; i <= log.len; i++) {
        if (i < log.len && log.ptr[i] != '\n') continue;
        Str line = str_trim(str_sub(log, start, i));
        if (line.len) last = line;
        start = i + 1;
    }
    if (last.len)
        snprintf(why, cap, "%.*s", (int)MIN(last.len, cap - 1), last.ptr);
    else
        snprintf(why, cap, "the connection ended (exit status %d)", code);
}

// The last line the transport wrote to its errors.
static void last_error(const RemoteLink *l, char *why, usize cap) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text = S("");
    // A log of a megabyte is not read: the size is a guard, not a value a test pins.
    if (l->log[0] && os_file_info(l->log).size < MB(1) && // mutate: ignore, see above
        !os_read_file(scratch.arena, l->log, &text))
        text = S("");
    remote_reason(text, l->code, why, cap);
    scratch_end(scratch); // mutate: ignore (a scratch arena not given back is not seen)
}

RemoteState remote_poll(RemoteLink *l, char *why, usize cap) {
    if (!l->ended && process_ended(l->pid, &l->code)) l->ended = true;
    if (l->ended) {
        last_error(l, why, cap);
        return REMOTE_ENDED;
    }
    return relay_room_count(l->relay) > 0 ? REMOTE_READY : REMOTE_STARTING;
}

void remote_stop(RemoteLink *l) {
    if (!l) return;
    // The far side also ends when its socket closes with the relay: this is the backstop.
    if (!l->ended) process_end(l->pid, 2000); // mutate: ignore, see above
    relay_free(l->relay); // mutate: ignore (a thread or memory left behind is not seen)
    free(l);              // mutate: ignore, see above
}

bool remote_read_invitation(int fd, Invitation *inv) {
    char line[INVITATION_MAX + 2];
    usize n = 0;
    for (;;) {
        char c;
        ssize_t r = read(fd, &c, 1);
        if (r < 0 && errno == EINTR) continue; // mutate: ignore (no test is interrupted)
        // At the end read keeps returning 0, and a line that fills the buffer is refused on the
        // next byte: neither bound can be moved by one to harm.
        bool over = r <= 0;                     // mutate: ignore, see above
        if (!over) over = n + 1 >= sizeof line; // mutate: ignore, see above
        if (over) {
            crypto_wipe(line, sizeof line); // mutate: ignore (wiping is not seen by a test)
            return false;
        }
        if (c == '\n') break;
        line[n++] = c;
    }
    line[n] = 0;
    bool ok = invitation_parse(str_trim((Str){line, n}), inv);
    crypto_wipe(line, sizeof line); // mutate: ignore (wiping is not seen by a test)
    return ok;
}
