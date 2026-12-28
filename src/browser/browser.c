#include "browser/browser.h"

#include "base/array.h"
#include "base/base64.h"
#include "base/json.h"
#include "base/keys.h"
#include "base/png.h"
#include "base/utf8.h"
#include "browser/capture.h"
#include "browser/cdp.h"
#include "browser/snapshot.h"
#include "net/spawn.h"
#include "platform/channel.h"
#include "platform/os.h"
#include "platform/process.h"

#include <dirent.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    SETTLE_MS = 150,        // after an action, before what changed is looked at
    ACTION_LOAD_MS = 10000, // a load an action started is waited for this long
    START_MS = 20000,       // the browser has this long to answer its first request
    RECENT_REQUESTS = 128,
    AUX_MAX = 64,
    SETUPS = 96,
};

// Browsers running in this process, whoever owns them: the bound is the machine's memory.
static atomic_int g_running;

typedef struct Page {
    u32 serial;
    char target[80], session[80], frame[80];
    char url[2048], title[256];
    bool ready;      // its session is set up: calls may use it
    bool loading;    // a load of its main frame is under way
    bool load_fired; // and has fired its load event
    u32 documents;   // main-frame documents it has shown
    u32 setup_left;
    SnapshotRefs refs;
    bool dialog;
    char dialog_type[16], dialog_message[600];
    bool chooser;      // it asked for a file
    char blocked[500]; // why its last main-frame navigation was refused
    bool casting;
} Page;

// A session that is not a page's own: a frame of another site, a worker.
typedef struct Aux {
    char session[80];
    u32 page; // the page it belongs to, or 0
} Aux;

typedef enum SetupWhat { SETUP_STEP, SETUP_FRAME_TREE, SETUP_SHOT } SetupWhat;

typedef struct Setup {
    u32 id, page;
    u8 what;
} Setup;

typedef enum DownloadState {
    DOWNLOAD_NONE,
    DOWNLOAD_ASKED,
    DOWNLOAD_ALLOWED,
    DOWNLOAD_SAVED,
    DOWNLOAD_DECLINED,
    DOWNLOAD_TOO_LARGE,
    DOWNLOAD_FAILED,
    DOWNLOAD_UNASKED, // a page started it when no call was under way
} DownloadState;

typedef struct Download {
    u32 serial;
    u8 state;
    char guid[80], name[256], url[1024];
    u64 received, total;
} Download;

typedef void (*Then)(Browser *b, BrowserOp *op, const CdpMessage *m);
typedef void (*Tick)(Browser *b, BrowserOp *op);

struct BrowserOp {
    Browser *b;
    BrowserOp *next;
    Arena *arena;
    BrowserCall call;
    bool started, done, failed;
    Str text, url, png, small;
    u32 page;  // the serial of the page it works on
    u32 await; // the request whose answer it waits for
    Then then;
    Then after;    // where a step shared by several kinds goes on
    bool tolerant; // `then` is given a refusal too
    u64 at_ns;     // when `tick` is next due
    Tick tick;
    u64 deadline_ns;
    bool asking;
    BrowserQuestion question;
    char request[80], request_session[80]; // the paused request a question about a site holds
    char target[80];                       // the page a call asked the browser to make
    // What the page was like when the call began, to say what changed.
    char url_before[2048];
    u32 documents_before, pages_before, download_before;
    bool chooser_before;
    // Each kind's own.
    u32 node;
    f64 x, y, w, h;
    u32 presses;
    Str note; // what the action did, said before what changed
    const u32 *secret;
    u32 secret_count;
    f64 scale;
};

struct Browser {
    BrowserOptions o;
    char program[1024], data_dir[1024];
    pid_t pid;
    Cdp *cdp;
    Channel *stdio; // its stdin and stdout, read so that it never blocks on them
    bool running, ready, counted;
    u32 start_id;
    u64 started_ns, used_ns;
    char failure[300];
    Page pages[BROWSER_PAGES_MAX];
    u32 page_count, next_serial;
    u32 current; // serial; 0 for none
    Aux aux[AUX_MAX];
    u32 aux_count;
    Setup setups[SETUPS];
    u32 setup_at;
    BrowserOp *ops; // the one under way first
    Arena *scratch;
    ByteBuf params, drain;
    // Console messages, errors and failed requests since they were last read.
    char *console[BROWSER_CONSOLE_MAX];
    u32 console_start, console_count, console_lost;
    struct {
        char id[48], url[300];
    } recent[RECENT_REQUESTS];
    u32 recent_at;
    Download download;
    Array(Str) evaluated; // sites a script was allowed on, in `sites`
    Arena *sites;
    bool watched, taken_over;
    BrowserCapture *capture; // a recording the page's pictures go to; not owned
    u8 *frame;
    u32 frame_w, frame_h;
    u64 frame_serial, cast_frames, changes;
    f32 pointer_x, pointer_y;
    u64 pointer_ns;
    bool pointer;
    u32 held_buttons;
    u32 input_await; // the last thing the person did to the page, until the browser has taken it
};

// --- small things ----------------------------------------------------------------------------

static void copy(char *to, usize cap, Str from) {
    usize n = MIN(from.len, cap - 1);
    n = utf8_valid_prefix((Str){from.ptr, n});
    memcpy(to, from.ptr, n);
    to[n] = 0;
}

// Text a page gave, made one line of valid UTF-8 within `max` bytes.
static Str one_line(Arena *arena, Str s, usize max) {
    s = utf8_sanitize(arena, str_sub(s, 0, MIN(s.len, 4 * max)));
    char *out = arena_alloc_n(arena, char, s.len + 1);
    usize len = 0;
    for (usize i = 0; i < s.len; i++) {
        char c = (u8)s.ptr[i] < 0x20 || s.ptr[i] == 0x7f ? ' ' : s.ptr[i];
        if (c == ' ' && (!len || out[len - 1] == ' ')) continue;
        out[len++] = c;
    }
    while (len && out[len - 1] == ' ') len--;
    Str cut = {out, MIN(len, max)};
    cut.len = utf8_valid_prefix(cut);
    return cut;
}

static Page *page_by_serial(Browser *b, u32 serial) {
    for (u32 i = 0; serial && i < b->page_count; i++)
        if (b->pages[i].serial == serial) return &b->pages[i];
    return NULL;
}

static Page *page_by_session(Browser *b, Str session) {
    for (u32 i = 0; session.len && i < b->page_count; i++)
        if (str_eq(str_from_cstr(b->pages[i].session), session)) return &b->pages[i];
    return NULL;
}

static Page *page_by_target(Browser *b, Str target) {
    for (u32 i = 0; target.len && i < b->page_count; i++)
        if (str_eq(str_from_cstr(b->pages[i].target), target)) return &b->pages[i];
    return NULL;
}

// The page a session belongs to: its own, or the one a frame or a worker of it is in.
static Page *page_of(Browser *b, Str session) {
    Page *p = page_by_session(b, session);
    for (u32 i = 0; !p && session.len && i < b->aux_count; i++)
        if (str_eq(str_from_cstr(b->aux[i].session), session))
            return page_by_serial(b, b->aux[i].page);
    return p;
}

static Page *current(Browser *b) {
    return page_by_serial(b, b->current);
}

static void wake(Browser *b) {
    if (b->o.host.wake) b->o.host.wake(b->o.host.user);
}

static void woken(void *user) {
    wake(user);
}

static JsonWriter params_begin(Browser *b) {
    array_clear(&b->params);
    JsonWriter w = json_writer(&b->params);
    json_begin_object(&w);
    return w;
}

static Str params_end(Browser *b, JsonWriter *w) {
    json_end_object(w);
    return (Str){(const char *)b->params.items, b->params.len};
}

static void put_str(JsonWriter *w, const char *key, Str value) {
    json_key(w, key);
    json_write_str(w, value);
}

static void put_int(JsonWriter *w, const char *key, i64 value) {
    json_key(w, key);
    json_write_int(w, value);
}

static void put_num(JsonWriter *w, const char *key, f64 value) {
    json_key(w, key);
    json_write_num(w, value);
}

static void put_bool(JsonWriter *w, const char *key, bool value) {
    json_key(w, key);
    json_write_bool(w, value);
}

// A request whose answer nobody waits for.
static u32 send(Browser *b, const char *session, const char *method, Str params) {
    return b->cdp ? cdp_send(b->cdp, str_from_cstr(session), method, params) : 0;
}

static void console_add(Browser *b, const char *fmt, ...) WYE_PRINTF(2, 3);
static void console_add(Browser *b, const char *fmt, ...) {
    char line[700];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
    ArenaMark scratch = scratch_begin(NULL);
    Str clean = one_line(scratch.arena, str_from_cstr(line), 600);
    char *kept = malloc(clean.len + 1);
    ASSERT(kept);
    memcpy(kept, clean.ptr, clean.len);
    kept[clean.len] = 0;
    scratch_end(scratch);
    if (b->console_count == BROWSER_CONSOLE_MAX) {
        // The oldest goes; that some were lost is said.
        free(b->console[b->console_start]);
        b->console_start = (b->console_start + 1) % BROWSER_CONSOLE_MAX;
        b->console_count--;
        b->console_lost++;
    }
    b->console[(b->console_start + b->console_count++) % BROWSER_CONSOLE_MAX] = kept;
}

static void console_clear(Browser *b) {
    for (u32 i = 0; i < b->console_count; i++)
        free(b->console[(b->console_start + i) % BROWSER_CONSOLE_MAX]);
    b->console_start = b->console_count = b->console_lost = 0;
}

// --- keys ------------------------------------------------------------------------------------

static u32 load_ms(const Browser *b) {
    return b->o.load_ms ? b->o.load_ms : BROWSER_LOAD_MS;
}

// A key as a keymap writes it ("cmd-shift-p", "enter"), and as models tend to: "Enter",
// "Ctrl+A". A capital letter alone stays one: it is the letter with Shift.
bool browser_parse_key(Str written, u32 *key, u32 *mods) {
    char lowered[64];
    written = str_trim(written);
    *key = *mods = 0;
    if (written.len >= sizeof lowered) return false;
    for (usize i = 0; i < written.len; i++) {
        char c = written.ptr[i];
        bool last = i + 1 == written.len;
        bool alone = last && (i == 0 || written.ptr[i - 1] == '-' || written.ptr[i - 1] == '+');
        if (c == '+' && i > 0 && !last) c = '-';
        if (c >= 'A' && c <= 'Z' && !alone) c = (char)(c + 32);
        lowered[i] = c;
    }
    static const struct {
        const char *name;
        u32 mod;
    } k_mods[] = {{"cmd", MOD_SUPER},  {"super", MOD_SUPER},  {"meta", MOD_SUPER},
                  {"ctrl", MOD_CTRL},  {"control", MOD_CTRL}, {"alt", MOD_ALT},
                  {"option", MOD_ALT}, {"shift", MOD_SHIFT}};
    Str text = {lowered, written.len};
    while (text.len) {
        // The last part is the key, and "-" is a key too: "ctrl--".
        usize dash = str_find_char(text, '-');
        if (dash == STR_NPOS || dash == 0 || dash + 1 == text.len) break;
        Str part = str_sub(text, 0, dash);
        u32 mod = 0;
        for (usize i = 0; i < ARRAY_LEN(k_mods); i++)
            if (str_eq(part, str_from_cstr(k_mods[i].name))) mod = k_mods[i].mod;
        if (!mod) break;
        *mods |= mod;
        text = str_sub(text, dash + 1, text.len);
    }
    if (text.len == 1 && text.ptr[0] >= 'A' && text.ptr[0] <= 'Z') {
        *mods |= MOD_SHIFT;
        *key = (u32)(text.ptr[0] + 32);
        return true;
    }
    *key = key_from_name(text);
    return *key != KEY_UNKNOWN;
}

typedef struct KeyNames {
    const char *key, *code;
    int vk;
    const char *text;
} KeyNames;

// What the protocol calls a key. False for one it has no name for.
static bool key_names(u32 key, u32 mods, KeyNames *out, char *storage) {
    static const struct {
        u32 key;
        KeyNames names;
    } k_named[] = {
        {KEY_ENTER, {"Enter", "Enter", 13, "\r"}},
        {KEY_TAB, {"Tab", "Tab", 9, NULL}},
        {KEY_ESCAPE, {"Escape", "Escape", 27, NULL}},
        {KEY_BACKSPACE, {"Backspace", "Backspace", 8, NULL}},
        {KEY_DELETE, {"Delete", "Delete", 46, NULL}},
        {KEY_LEFT, {"ArrowLeft", "ArrowLeft", 37, NULL}},
        {KEY_UP, {"ArrowUp", "ArrowUp", 38, NULL}},
        {KEY_RIGHT, {"ArrowRight", "ArrowRight", 39, NULL}},
        {KEY_DOWN, {"ArrowDown", "ArrowDown", 40, NULL}},
        {KEY_PAGE_UP, {"PageUp", "PageUp", 33, NULL}},
        {KEY_PAGE_DOWN, {"PageDown", "PageDown", 34, NULL}},
        {KEY_HOME, {"Home", "Home", 36, NULL}},
        {KEY_END, {"End", "End", 35, NULL}},
        {' ', {" ", "Space", 32, " "}},
    };
    for (usize i = 0; i < ARRAY_LEN(k_named); i++) {
        if (k_named[i].key != key) continue;
        *out = k_named[i].names;
        return true;
    }
    if (key >= KEY_F1 && key <= KEY_F12) {
        snprintf(storage, 16, "F%u", key - KEY_F1 + 1);
        *out = (KeyNames){storage, storage, 112 + (int)(key - KEY_F1), NULL};
        return true;
    }
    if (key <= 0x20 || key >= 0x7f) return false;
    char c = (char)key;
    bool letter = c >= 'a' && c <= 'z', digit = c >= '0' && c <= '9';
    storage[0] = letter && (mods & MOD_SHIFT) ? (char)(c - 32) : c;
    storage[1] = 0;
    if (letter)
        snprintf(storage + 2, 14, "Key%c", c - 32);
    else if (digit)
        snprintf(storage + 2, 14, "Digit%c", c);
    else
        storage[2] = 0;
    // A key held with Ctrl, Alt or Cmd types nothing.
    bool types = !(mods & (MOD_CTRL | MOD_ALT | MOD_SUPER));
    *out = (KeyNames){storage, storage + 2,
                      letter  ? c - 32
                      : digit ? c
                              : 0,
                      types ? storage : NULL};
    return true;
}

static int cdp_mods(u32 mods) {
    return (mods & MOD_ALT ? 1 : 0) | (mods & MOD_CTRL ? 2 : 0) | (mods & MOD_SUPER ? 4 : 0) |
           (mods & MOD_SHIFT ? 8 : 0);
}

// Input.dispatchKeyEvent's params for a key going down or up.
static Str key_params(Browser *b, u32 key, u32 mods, bool down) {
    // What the system would do with the key, which a made-up key press does not do by itself.
    static const struct {
        char key;
        const char *command;
    } k_commands[] = {
        {'a', "selectAll"}, {'c', "copy"}, {'v', "paste"}, {'x', "cut"}, {'z', "undo"}};
    char storage[32];
    KeyNames names;
    JsonWriter w = params_begin(b);
    if (!key_names(key, mods, &names, storage)) return params_end(b, &w);
    put_str(&w, "type", down ? (names.text ? S("keyDown") : S("rawKeyDown")) : S("keyUp"));
    put_int(&w, "modifiers", cdp_mods(mods));
    put_str(&w, "key", str_from_cstr(names.key));
    if (names.code[0]) put_str(&w, "code", str_from_cstr(names.code));
    if (names.vk) put_int(&w, "windowsVirtualKeyCode", names.vk);
    if (down && names.text) put_str(&w, "text", str_from_cstr(names.text));
    if (down && (mods & (MOD_SUPER | MOD_CTRL)) && !(mods & MOD_ALT)) {
        for (usize i = 0; i < ARRAY_LEN(k_commands); i++) {
            if ((u32)k_commands[i].key != key) continue;
            json_key(&w, "commands");
            json_begin_array(&w);
            json_write_str(
                &w,
                str_from_cstr(key == 'z' && (mods & MOD_SHIFT) ? "redo" : k_commands[i].command));
            json_end_array(&w);
        }
    }
    return params_end(b, &w);
}

// --- finding the program ---------------------------------------------------------------------

bool browser_find(const char *program, char *path, usize cap, char *why, usize why_cap) {
    static const char *const k_names[] = {
        "google-chrome",  "google-chrome-stable", "chromium", "chromium-browser",
        "microsoft-edge", "brave-browser",        "chrome"};
    static const char *const k_places[] = {
        "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
        "/Applications/Chromium.app/Contents/MacOS/Chromium",
        "/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge",
        "/Applications/Brave Browser.app/Contents/MacOS/Brave Browser",
        "/usr/bin/google-chrome",
        "/usr/bin/chromium",
        "/usr/bin/chromium-browser",
        "/snap/bin/chromium",
        "/opt/google/chrome/chrome",
    };
    ArenaMark scratch = scratch_begin(NULL);
    const char *found = NULL;
    if (why_cap) why[0] = 0;
    if (program && program[0]) {
        found = process_find(scratch.arena, program);
        if (!found)
            snprintf(why, why_cap, "ai.browser.program names %s, which is not a program here",
                     program);
    } else {
        for (usize i = 0; !found && i < ARRAY_LEN(k_names); i++)
            found = process_find(scratch.arena, k_names[i]);
        for (usize i = 0; !found && i < ARRAY_LEN(k_places); i++) {
            FileInfo info = os_file_info(k_places[i]);
            if (info.exists && !info.is_dir && access(k_places[i], X_OK) == 0) found = k_places[i];
        }
        if (!found)
            snprintf(why, why_cap,
                     "no browser of the Chromium family was found: install Chrome, Chromium, "
                     "Edge or Brave, or name one in ai.browser.program");
    }
    bool ok = found && strlen(found) < cap;
    if (ok) snprintf(path, cap, "%s", found);
    scratch_end(scratch);
    return ok;
}

// --- the process -----------------------------------------------------------------------------

static void remove_tree(const char *path, u32 depth) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    // A link is removed, never followed: what it names is not the thread's.
    if (!S_ISDIR(st.st_mode) || depth > 64) {
        unlink(path);
        return;
    }
    DIR *d = opendir(path);
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        char child[2048];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if ((usize)snprintf(child, sizeof child, "%s/%s", path, e->d_name) >= sizeof child)
            continue;
        remove_tree(child, depth + 1);
    }
    if (d) closedir(d);
    rmdir(path);
}

void browser_data_remove(const char *data_dir) {
    if (data_dir && data_dir[0] == '/' && data_dir[1]) remove_tree(data_dir, 0);
}

Browser *browser_new(const BrowserOptions *o) {
    Browser *b = calloc(1, sizeof *b);
    ASSERT(b);
    b->o = *o;
    snprintf(b->program, sizeof b->program, "%s", o->program ? o->program : "");
    snprintf(b->data_dir, sizeof b->data_dir, "%s", o->data_dir ? o->data_dir : "");
    b->o.program = b->program;
    b->o.data_dir = b->data_dir;
    b->o.width = CLAMP(o->width ? o->width : 1280, 320, 3840);
    b->o.height = CLAMP(o->height ? o->height : 800, 240, 2160);
    b->scratch = arena_new(0);
    b->sites = arena_new(0);
    b->used_ns = os_now_ns();
    return b;
}

void browser_set_viewport(Browser *b, u32 width, u32 height) {
    b->o.width = CLAMP(width, 320, 3840);
    b->o.height = CLAMP(height, 240, 2160);
}

static void page_drop(Browser *b, Page *p) {
    snapshot_refs_free(&p->refs);
    if (b->current == p->serial) b->current = 0;
    usize at = (usize)(p - b->pages);
    memmove(p, p + 1, (b->page_count - at - 1) * sizeof *p);
    b->page_count--;
    // The page before it is the one to go on with.
    if (!b->current && b->page_count) b->current = b->pages[at ? at - 1 : 0].serial;
    b->changes++;
}

static void op_fail(BrowserOp *op, const char *fmt, ...) WYE_PRINTF(2, 3);

// The program is gone: by itself, or because it was stopped.
static void ended(Browser *b, const char *why) {
    if (b->cdp) cdp_close(b->cdp);
    b->cdp = NULL;
    if (b->stdio) channel_close(b->stdio, 0);
    b->stdio = NULL;
    if (b->pid > 0) ai_reap(b->pid, why ? 0 : 300);
    b->pid = 0;
    if (b->counted) atomic_fetch_sub(&g_running, 1);
    b->counted = b->running = b->ready = false;
    while (b->page_count) page_drop(b, &b->pages[b->page_count - 1]);
    b->aux_count = 0;
    b->current = 0;
    b->taken_over = false;
    b->download = (Download){.serial = b->download.serial};
    free(b->frame);
    b->frame = NULL;
    b->frame_serial++;
    b->cast_frames = 0;
    b->pointer = false;
    b->changes++;
    snprintf(b->failure, sizeof b->failure, "%s", why ? why : "");
    for (BrowserOp *op = b->ops; why && op; op = op->next)
        if (op->started && !op->done) op_fail(op, "%s", why);
}

void browser_stop(Browser *b) {
    if (b->cdp) send(b, "", "Browser.close", S(""));
    ended(b, NULL);
}

static bool start(Browser *b) {
    if (b->running) return true;
    b->failure[0] = 0;
    if (!b->program[0] || !b->data_dir[0]) {
        snprintf(b->failure, sizeof b->failure, "no browser is configured");
        return false;
    }
    if (atomic_fetch_add(&g_running, 1) >= BROWSER_PROCESS_MAX) {
        atomic_fetch_sub(&g_running, 1);
        snprintf(b->failure, sizeof b->failure,
                 "%d browsers are already running in other threads: close one of them first",
                 BROWSER_PROCESS_MAX);
        return false;
    }
    b->counted = true;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    char *profile = str_cstr(a, str_fmt(a, "%s/profile", b->data_dir));
    char *downloads = str_cstr(a, str_fmt(a, "%s/downloads", b->data_dir));
    // Every folder on the way, each made in turn.
    for (char *p = b->data_dir + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        os_make_dir(b->data_dir);
        *p = '/';
    }
    os_make_dir(b->data_dir);
    os_make_dir(profile);
    os_make_dir(downloads);
    // The browser's own sandbox stays on: --no-sandbox is never among these. No window, a
    // profile of its own, nothing asked of the system's keychain, and none of the requests a
    // browser makes on its own account.
    char *argv[] = {
        b->program,
        "--remote-debugging-pipe",
        "--headless=new",
        str_cstr(a, str_fmt(a, "--user-data-dir=%s", profile)),
        str_cstr(a, str_fmt(a, "--window-size=%u,%u", b->o.width, b->o.height)),
        "--no-first-run",
        "--no-default-browser-check",
        "--disable-background-networking",
        "--disable-component-update",
        "--disable-sync",
        "--disable-default-apps",
        "--no-pings",
        "--password-store=basic",
        "--use-mock-keychain",
        "about:blank",
        NULL,
    };
    AiSpawn spec = {.argv = argv,
                    .log = str_cstr(a, str_fmt(a, "%s/browser.log", b->data_dir)),
                    .extra_input = true,
                    .extra_output = true};
    AiChild child;
    bool ok = ai_spawn(&spec, &child);
    if (ok) {
        b->pid = child.pid;
        b->cdp = cdp_open(child.extra_out_fd, child.extra_fd, woken, b);
        b->stdio = channel_open(child.out_fd, child.in_fd, NULL, NULL);
        ok = b->cdp != NULL;
    }
    scratch_end(scratch);
    if (!ok) {
        ended(b, NULL);
        snprintf(b->failure, sizeof b->failure, "%s could not be started", b->program);
        return false;
    }
    b->running = true;
    b->started_ns = os_now_ns();
    JsonWriter w = params_begin(b);
    put_bool(&w, "discover", true);
    send(b, "", "Target.setDiscoverTargets", params_end(b, &w));
    w = params_begin(b);
    put_str(&w, "behavior", S("allowAndName"));
    char path[1100];
    snprintf(path, sizeof path, "%s/downloads", b->data_dir);
    put_str(&w, "downloadPath", str_from_cstr(path));
    put_bool(&w, "eventsEnabled", true);
    send(b, "", "Browser.setDownloadBehavior", params_end(b, &w));
    // New pages wait for this side before they ask for anything, so that no request of
    // theirs goes out unseen.
    w = params_begin(b);
    put_bool(&w, "autoAttach", true);
    put_bool(&w, "waitForDebuggerOnStart", true);
    put_bool(&w, "flatten", true);
    b->start_id = send(b, "", "Target.setAutoAttach", params_end(b, &w));
    b->changes++;
    return true;
}

void browser_free(Browser *b) {
    if (!b) return;
    browser_stop(b);
    // Calls still held are let go of the browser: they fail when asked.
    for (BrowserOp *op = b->ops; op; op = op->next) {
        op->b = NULL;
        op->done = op->failed = true;
    }
    console_clear(b);
    array_free(&b->params);
    array_free(&b->drain);
    array_free(&b->evaluated);
    arena_free(b->scratch);
    arena_free(b->sites);
    free(b);
}

bool browser_running(const Browser *b) {
    return b->running;
}

bool browser_busy(const Browser *b) {
    return b->ops != NULL;
}

bool browser_settling(const Browser *b) {
    if (!b->cdp || !b->taken_over) return false;
    for (u32 i = 0; i < b->page_count; i++)
        if (b->pages[i].loading && !b->pages[i].load_fired && !b->pages[i].dialog) return true;
    return b->input_await != 0;
}

u64 browser_idle_ms(const Browser *b) {
    return b->ops ? 0 : (os_now_ns() - b->used_ns) / 1000000;
}

const char *browser_failure(const Browser *b) {
    return b->failure;
}

// --- sessions and pages ----------------------------------------------------------------------

static void setup_note(Browser *b, u32 id, u32 page, SetupWhat what) {
    if (!id) return;
    b->setups[b->setup_at++ % SETUPS] = (Setup){id, page, (u8)what};
}

static void cast(Browser *b, Page *p, bool on) {
    if (!p || p->casting == on || !p->ready) return;
    p->casting = on;
    if (!on) {
        send(b, p->session, "Page.stopScreencast", S(""));
        return;
    }
    JsonWriter w = params_begin(b);
    put_str(&w, "format", S("png"));
    put_int(&w, "maxWidth", b->o.width);
    put_int(&w, "maxHeight", b->o.height);
    put_int(&w, "everyNthFrame", 1);
    send(b, p->session, "Page.startScreencast", params_end(b, &w));
}

// A picture of the page asked for once, for a browser that sends none as the page changes.
static void shot_for_view(Browser *b) {
    Page *p = current(b);
    if (!p || !p->ready || !b->watched || b->cast_frames || p->dialog) return;
    JsonWriter w = params_begin(b);
    put_str(&w, "format", S("png"));
    setup_note(b, send(b, p->session, "Page.captureScreenshot", params_end(b, &w)), p->serial,
               SETUP_SHOT);
}

static void set_current(Browser *b, u32 serial) {
    if (b->current == serial) return;
    cast(b, current(b), false);
    b->current = serial;
    b->pointer = false;
    b->cast_frames = 0;
    if (b->watched || b->capture) cast(b, current(b), true);
    b->changes++;
}

// What every session is told before its target may go on: its requests are paused here.
static void session_begin(Browser *b, const char *session, bool page_session) {
    JsonWriter w = params_begin(b);
    json_key(&w, "patterns");
    json_begin_array(&w);
    json_begin_object(&w);
    put_str(&w, "urlPattern", S("*"));
    json_end_object(&w);
    json_end_array(&w);
    send(b, session, "Fetch.enable", params_end(b, &w));
    if (!page_session) return;
    w = params_begin(b);
    put_bool(&w, "autoAttach", true);
    put_bool(&w, "waitForDebuggerOnStart", true);
    put_bool(&w, "flatten", true);
    send(b, session, "Target.setAutoAttach", params_end(b, &w));
}

static void page_setup(Browser *b, Page *p) {
    static const char *const k_enable[] = {"Page.enable", "Runtime.enable", "Network.enable"};
    session_begin(b, p->session, true);
    for (usize i = 0; i < ARRAY_LEN(k_enable); i++) send(b, p->session, k_enable[i], S(""));
    JsonWriter w = params_begin(b);
    put_int(&w, "width", b->o.width);
    put_int(&w, "height", b->o.height);
    put_int(&w, "deviceScaleFactor", 1);
    put_bool(&w, "mobile", false);
    send(b, p->session, "Emulation.setDeviceMetricsOverride", params_end(b, &w));
    w = params_begin(b);
    put_bool(&w, "enabled", true);
    send(b, p->session, "Page.setInterceptFileChooserDialog", params_end(b, &w));
    p->setup_left = 2;
    setup_note(b, send(b, p->session, "Page.getFrameTree", S("")), p->serial, SETUP_FRAME_TREE);
    setup_note(b, send(b, p->session, "Runtime.runIfWaitingForDebugger", S("")), p->serial,
               SETUP_STEP);
}

static void close_target(Browser *b, Str target) {
    JsonWriter w = params_begin(b);
    put_str(&w, "targetId", target);
    send(b, "", "Target.closeTarget", params_end(b, &w));
}

static void on_attached(Browser *b, const CdpMessage *m) {
    Str session = json_str(json_get(m->params, "sessionId"), S(""));
    const JsonValue *info = json_get(m->params, "targetInfo");
    Str type = json_str(json_get(info, "type"), S(""));
    Str target = json_str(json_get(info, "targetId"), S(""));
    if (!session.len || session.len >= sizeof b->pages[0].session || target.len >= 80) return;
    char name[80];
    copy(name, sizeof name, session);
    // A page reached through the browser's own session; anything reached through a page's is
    // part of that page.
    Page *parent = page_of(b, m->session);
    if (!str_eq(type, S("page")) || parent) {
        if (b->aux_count == AUX_MAX) {
            // More frames and workers than are followed: this one does not run.
            JsonWriter w = params_begin(b);
            put_str(&w, "sessionId", session);
            send(b, "", "Target.detachFromTarget", params_end(b, &w));
            if (!parent) close_target(b, target);
            return;
        }
        Aux *x = &b->aux[b->aux_count++];
        copy(x->session, sizeof x->session, session);
        x->page = parent ? parent->serial : 0;
        session_begin(b, name, false);
        send(b, name, "Runtime.runIfWaitingForDebugger", S(""));
        return;
    }
    if (page_by_target(b, target)) return;
    if (b->page_count == BROWSER_PAGES_MAX) {
        console_add(b, "a page was not opened: a thread has at most %d pages", BROWSER_PAGES_MAX);
        close_target(b, target);
        return;
    }
    Page *p = &b->pages[b->page_count++];
    *p = (Page){.serial = ++b->next_serial};
    copy(p->target, sizeof p->target, target);
    copy(p->session, sizeof p->session, session);
    copy(p->url, sizeof p->url, json_str(json_get(info, "url"), S("")));
    copy(p->title, sizeof p->title, json_str(json_get(info, "title"), S("")));
    page_setup(b, p);
    // A page opened by another (a link in a new tab, a pop-up) is where things go on.
    set_current(b, p->serial);
    b->changes++;
}

static void on_detached(Browser *b, Str session) {
    for (u32 i = 0; i < b->aux_count; i++) {
        if (!str_eq(str_from_cstr(b->aux[i].session), session)) continue;
        b->aux[i] = b->aux[--b->aux_count];
        return;
    }
    Page *p = page_by_session(b, session);
    if (!p) return;
    u32 serial = p->serial;
    for (u32 i = 0; i < b->aux_count;) {
        if (b->aux[i].page == serial)
            b->aux[i] = b->aux[--b->aux_count];
        else
            i++;
    }
    bool was_current = b->current == serial;
    page_drop(b, p);
    if (was_current && (b->watched || b->capture)) {
        b->cast_frames = 0;
        cast(b, current(b), true);
    }
}

static void main_document(Browser *b, Page *p, Str url) {
    copy(p->url, sizeof p->url, url);
    p->documents++;
    snapshot_refs_reset(&p->refs);
    p->dialog = p->chooser = false;
    b->changes++;
}

// --- requests: the rules ---------------------------------------------------------------------

static void request_go(Browser *b, Str session, Str request) {
    JsonWriter w = params_begin(b);
    put_str(&w, "requestId", request);
    char name[80];
    copy(name, sizeof name, session);
    send(b, name, "Fetch.continueRequest", params_end(b, &w));
}

static void request_fail(Browser *b, Str session, Str request) {
    JsonWriter w = params_begin(b);
    put_str(&w, "requestId", request);
    put_str(&w, "errorReason", S("BlockedByClient"));
    char name[80];
    copy(name, sizeof name, session);
    send(b, name, "Fetch.failRequest", params_end(b, &w));
}

static BrowserOp *under_way(Browser *b) {
    return b->ops && b->ops->started && !b->ops->done ? b->ops : NULL;
}

static void on_request(Browser *b, const CdpMessage *m) {
    Arena *a = b->scratch;
    Str request = json_str(json_get(m->params, "requestId"), S(""));
    Str url = json_str(json_path(m->params, "request.url"), S(""));
    Str type = json_str(json_get(m->params, "resourceType"), S(""));
    Str frame = json_str(json_get(m->params, "frameId"), S(""));
    Page *p = page_of(b, m->session);
    bool own = p && page_by_session(b, m->session) == p;
    // A navigation of the page itself, not of a frame in it nor a picture or a script.
    bool navigation = own && str_eq(type, S("Document")) &&
                      (!p->frame[0] || str_eq(frame, str_from_cstr(p->frame)));
    if (!request.len || request.len >= 80 || m->session.len >= 80) return;
    SiteUrl *u = arena_alloc(a, SiteUrl);
    const char *bad = NULL;
    if (!site_url_parse(url, u, &bad)) {
        // What is not on the web at all (data:, blob:) reaches nothing; as a page to go to it
        // is refused like every address that is not http:// or https://.
        bool local = str_starts_with(url, S("data:")) || str_starts_with(url, S("blob:")) ||
                     str_starts_with(url, S("about:"));
        if (local && !navigation) {
            request_go(b, m->session, request);
            return;
        }
        if (navigation)
            snprintf(p->blocked, sizeof p->blocked,
                     "only http:// and https:// addresses are reached");
        request_fail(b, m->session, request);
        return;
    }
    Str why = S("");
    Str site = site_url_site(a, u);
    SiteVerdict v = b->o.host.verdict ? b->o.host.verdict(b->o.host.user, a, u, &why) : SITE_ASK;
    if (v == SITE_DENIED) {
        if (navigation) copy(p->blocked, sizeof p->blocked, why);
        console_add(b, "blocked by the rules: a request to %.*s", STR_ARG(site));
        request_fail(b, m->session, request);
        return;
    }
    if (v == SITE_ALLOWED || !navigation) {
        if (navigation) p->blocked[0] = 0;
        request_go(b, m->session, request);
        return;
    }
    // The person is at the page: where they take it is their yes.
    if (b->taken_over) {
        if (b->o.host.allow) b->o.host.allow(b->o.host.user, site);
        p->blocked[0] = 0;
        request_go(b, m->session, request);
        return;
    }
    BrowserOp *op = under_way(b);
    if (!op || op->asking || op->page != p->serial) {
        // Nobody to ask on whose behalf: a page does not go to a new site by itself.
        snprintf(p->blocked, sizeof p->blocked,
                 "the page tried to go to %.*s, a site nobody allowed, while no call was "
                 "there to ask for it",
                 STR_ARG(site));
        console_add(b, "blocked: %s", p->blocked);
        request_fail(b, m->session, request);
        return;
    }
    op->asking = true;
    op->question = (BrowserQuestion){.kind = BROWSER_ASK_SITE};
    copy(op->question.site, sizeof op->question.site, site);
    copy(op->question.url, sizeof op->question.url, site_url_print(a, u));
    copy(op->request, sizeof op->request, request);
    copy(op->request_session, sizeof op->request_session, m->session);
}

// --- calls: the machinery --------------------------------------------------------------------

static void op_over(BrowserOp *op, bool failed, Str text) {
    Browser *b = op->b;
    if (op->done) return;
    op->done = true;
    op->failed = failed;
    op->text = str_dup(op->arena, text);
    op->await = 0;
    op->tick = NULL;
    Page *p = b ? page_by_serial(b, op->page) : NULL;
    if (p) op->url = str_dup(op->arena, str_from_cstr(p->url));
    if (!b) return;
    // A request it held for a question goes nowhere.
    if (op->asking && op->request[0])
        request_fail(b, str_from_cstr(op->request_session), str_from_cstr(op->request));
    op->asking = false;
    for (BrowserOp **at = &b->ops; *at; at = &(*at)->next) {
        if (*at != op) continue;
        *at = op->next;
        break;
    }
    op->next = NULL;
    b->used_ns = os_now_ns();
    b->changes++;
    shot_for_view(b);
}

static void op_fail(BrowserOp *op, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    char *text = arena_alloc_n(op->arena, char, 2048);
    vsnprintf(text, 2048, fmt, args);
    va_end(args);
    op_over(op, true, str_from_cstr(text));
}

static void op_finish(BrowserOp *op, Str text) {
    op_over(op, false, text);
}

// Sends a request on the call's page (or to the browser itself) and goes on at `then` when
// the answer comes.
static void call_on(Browser *b, BrowserOp *op, const char *session, const char *method, Str params,
                    Then then) {
    op->await = send(b, session, method, params);
    op->then = then;
    op->at_ns = os_now_ns();
    op->tick = NULL;
    if (!op->await) op_fail(op, "the browser is not running");
}

static void call(Browser *b, BrowserOp *op, const char *method, Str params, Then then) {
    Page *p = page_by_serial(b, op->page);
    if (!p) {
        op_fail(op, "the page was closed");
        return;
    }
    call_on(b, op, p->session, method, params, then);
}

static void later(BrowserOp *op, u32 ms, Tick tick) {
    op->tick = tick;
    op->at_ns = os_now_ns() + (u64)ms * 1000000;
}

static Str node_params(Browser *b, u32 node) {
    JsonWriter w = params_begin(b);
    put_int(&w, "backendNodeId", node);
    return params_end(b, &w);
}

// What a refusal of the browser means for a model.
static void refused(BrowserOp *op, Str error) {
    static const char *const k_gone[] = {"No node with given id", "Node is detached",
                                         "Could not compute content quads", "Could not find node",
                                         "does not have a layout object"};
    for (usize i = 0; i < ARRAY_LEN(k_gone); i++) {
        if (str_find(error, str_from_cstr(k_gone[i])) == STR_NPOS) continue;
        op_fail(op, "that element is no longer in the page: take a new snapshot");
        return;
    }
    Str line = one_line(op->arena, error, 200);
    op_fail(op, "the browser refused: %.*s", STR_ARG(line));
}

// The page a call works on, without a dialog in the way. NULL after failing the call.
static Page *op_page(Browser *b, BrowserOp *op, bool dialog_ok) {
    Page *p = page_by_serial(b, op->page);
    if (!p) {
        op_fail(op, "there is no page yet: browser_open goes to one");
        return NULL;
    }
    if (p->dialog && !dialog_ok) {
        op_fail(op, "a dialog of the page is open and nothing else can be done until it is "
                    "answered: browser_press with enter accepts it, with escape dismisses it");
        return NULL;
    }
    return p;
}

static bool op_node(BrowserOp *op, Page *p) {
    if (snapshot_ref_node(&p->refs, op->call.ref, &op->node)) return true;
    Str ref = one_line(op->arena, op->call.ref, 40);
    op_fail(op,
            "%.*s is not a reference of the page as it is now: take a new snapshot and use "
            "one of its references",
            STR_ARG(ref));
    return false;
}

// Text for the person's question or the model: the page's site, or what stands for it.
static Str page_site(Arena *arena, const Page *p) {
    SiteUrl *u = arena_alloc(arena, SiteUrl);
    const char *bad;
    if (site_url_parse(str_from_cstr(p->url), u, &bad)) return site_url_site(arena, u);
    return S("a page that is on no site");
}

// --- what changed ----------------------------------------------------------------------------

static Str download_line(Browser *b, Arena *a) {
    const Download *d = &b->download;
    Str name = one_line(a, str_from_cstr(d->name), 120);
    switch (d->state) {
    case DOWNLOAD_SAVED:
        return str_fmt(a,
                       "A download was saved: %s/downloads/%u-%.*s (%llu bytes). It is outside "
                       "the project: your file tools do not read it unless the person moves it.",
                       b->data_dir, d->serial, STR_ARG(name), (unsigned long long)d->received);
    case DOWNLOAD_ALLOWED:
        return str_fmt(a, "A download is under way: %.*s, %llu bytes so far.", STR_ARG(name),
                       (unsigned long long)d->received);
    case DOWNLOAD_DECLINED:
        return str_fmt(a, "The page wanted to save %.*s; the person declined.", STR_ARG(name));
    case DOWNLOAD_TOO_LARGE:
        return str_fmt(a, "The download of %.*s was stopped: it is larger than 100 MB.",
                       STR_ARG(name));
    case DOWNLOAD_FAILED:
        return str_fmt(a, "The download of %.*s did not finish.", STR_ARG(name));
    default:
        return S("");
    }
}

// Ends an action with what it did and what changed in the page.
static void report(Browser *b, BrowserOp *op) {
    Arena *a = op->arena;
    Page *p = page_by_serial(b, op->page);
    Str out = op->note;
    u32 said = 0;
#define SAY(...)                                                                                   \
    (out = str_fmt(a, "%.*s%s%.*s", STR_ARG(out), out.len ? "\n" : "",                             \
                   STR_ARG(str_fmt(a, __VA_ARGS__))),                                              \
     said++)
    if (!p) {
        SAY("The page closed.");
    } else {
        if (strcmp(p->url, op->url_before)) {
            Str title = one_line(a, str_from_cstr(p->title), 200);
            SAY("The page is now at %s (\"%.*s\").", p->url, STR_ARG(title));
        } else if (p->documents != op->documents_before) {
            SAY("The page loaded again.");
        }
        if (p->blocked[0]) SAY("A navigation was refused: %s", p->blocked);
        if (p->dialog) {
            Str message = one_line(a, str_from_cstr(p->dialog_message), 500);
            SAY("A dialog opened (%s): \"%.*s\". Nothing else can be done until it is answered: "
                "browser_press with enter accepts it, with escape dismisses it.",
                p->dialog_type, STR_ARG(message));
        }
        if (p->chooser && !op->chooser_before)
            SAY("The page asks for a file: give it one with browser_upload and the reference of "
                "its file field.");
    }
    if (b->download.serial != op->download_before) {
        Str line = download_line(b, a);
        if (line.len) SAY("%.*s", STR_ARG(line));
    }
    Page *now = current(b);
    if (b->page_count > op->pages_before && now && now != p)
        SAY("A new page opened and is the current one now: %s", now->url);
    if (!said)
        SAY("Nothing else changed that can be told from here: take a snapshot to see the page.");
#undef SAY
    // Where things go on is the page there is now.
    if (now) op->page = now->serial;
    op_finish(op, out);
}

static void settle_tick(Browser *b, BrowserOp *op) {
    Page *p = page_by_serial(b, op->page);
    u64 now = os_now_ns();
    bool loading = p && p->loading && !p->load_fired && !p->dialog;
    bool saving =
        b->download.serial != op->download_before && b->download.state == DOWNLOAD_ALLOWED;
    if ((loading || saving) && now < op->deadline_ns) {
        later(op, 30, settle_tick);
        return;
    }
    report(b, op);
}

// After an action: a moment for the page to react, a load it started waited for, then what
// changed.
static void settle(Browser *b, BrowserOp *op, const CdpMessage *m) {
    UNUSED(b);
    UNUSED(m);
    op->deadline_ns = os_now_ns() + (u64)ACTION_LOAD_MS * 1000000;
    later(op, SETTLE_MS, settle_tick);
}

// --- shared steps ----------------------------------------------------------------------------

static void located(Browser *b, BrowserOp *op, const CdpMessage *m) {
    const JsonValue *quads = json_get(m->result, "quads");
    const JsonValue *quad =
        quads && quads->type == JSON_ARRAY && quads->item_count ? quads->items[0] : NULL;
    if (!quad || quad->type != JSON_ARRAY || quad->item_count != 8) {
        op_fail(op, "that element is not shown in the page: nothing of it can be pointed at");
        return;
    }
    f64 x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
    for (u32 i = 0; i < 8; i += 2) {
        f64 x = json_num(quad->items[i], 0), y = json_num(quad->items[i + 1], 0);
        x0 = MIN(x0, x), x1 = MAX(x1, x), y0 = MIN(y0, y), y1 = MAX(y1, y);
    }
    // Numbers a page chose: kept within what a page can be.
    op->x = CLAMP(x0, -1e6, 1e6), op->y = CLAMP(y0, -1e6, 1e6);
    op->w = CLAMP(x1 - x0, 0, 1e6), op->h = CLAMP(y1 - y0, 0, 1e6);
    op->after(b, op, NULL);
}

static void locate_scrolled(Browser *b, BrowserOp *op, const CdpMessage *m) {
    UNUSED(m);
    call(b, op, "DOM.getContentQuads", node_params(b, op->node), located);
}

// Brings the call's element into view and finds where it is (x, y, w, h, in the page's own
// points from the top left of what is shown), then goes on at `after`.
static void locate(Browser *b, BrowserOp *op, Then after) {
    op->after = after;
    call(b, op, "DOM.scrollIntoViewIfNeeded", node_params(b, op->node), locate_scrolled);
}

static void snapshot_tree(Browser *b, BrowserOp *op, const CdpMessage *m) {
    Page *p = page_by_serial(b, op->page);
    if (!p) {
        op_fail(op, "the page was closed");
        return;
    }
    const JsonValue *nodes = json_get(m->result, "nodes");
    // The page's title as the tree has it: what the browser says of a page comes later.
    const JsonValue *root =
        nodes && nodes->type == JSON_ARRAY && nodes->item_count ? nodes->items[0] : NULL;
    Str title = json_str(json_path(root, "name.value"), S(""));
    if (title.len) copy(p->title, sizeof p->title, one_line(b->scratch, title, 250));
    SnapshotOptions o = {.title = str_from_cstr(p->title),
                         .url = str_from_cstr(p->url),
                         .root =
                             op->call.kind == BROWSER_SNAPSHOT && op->call.ref.len ? op->node : 0,
                         .protected = op->secret,
                         .protected_count = op->secret_count};
    Str text;
    const char *why;
    if (!snapshot_text(op->arena, nodes, &o, &p->refs, &text, &why)) {
        op_fail(op, "%s", why);
        return;
    }
    op->note =
        op->note.len ? str_fmt(op->arena, "%.*s\n%.*s", STR_ARG(op->note), STR_ARG(text)) : text;
    op_finish(op, op->note);
}

static void snapshot_document(Browser *b, BrowserOp *op, const CdpMessage *m) {
    // Without the document nothing says which fields are protected: no value is shown then
    // that could be one.
    op->tolerant = false;
    if (m->failed) {
        refused(op, m->error);
        return;
    }
    u32 *nodes;
    op->secret_count = snapshot_protected(op->arena, json_get(m->result, "root"), &nodes);
    op->secret = nodes;
    call(b, op, "Accessibility.getFullAXTree", S(""), snapshot_tree);
}

// Ends the call with the page as text, after whatever its note says.
static void take_snapshot(Browser *b, BrowserOp *op) {
    JsonWriter w = params_begin(b);
    put_int(&w, "depth", -1);
    put_bool(&w, "pierce", true);
    op->tolerant = true;
    call(b, op, "DOM.getDocument", params_end(b, &w), snapshot_document);
}

static void load_tick(Browser *b, BrowserOp *op) {
    Page *p = page_by_serial(b, op->page);
    if (!p) {
        op_fail(op, "the page was closed");
        return;
    }
    if (p->blocked[0]) {
        op_fail(op, "%s", p->blocked);
        return;
    }
    if (p->dialog) {
        report(b, op);
        return;
    }
    if (!p->load_fired && os_now_ns() < op->deadline_ns) {
        later(op, 20, load_tick);
        return;
    }
    if (!p->load_fired)
        op->note = str_fmt(op->arena,
                           "The page was still loading after %.3g seconds: this is how far it got.",
                           load_ms(b) / 1000.0);
    take_snapshot(b, op);
}

// --- each kind -------------------------------------------------------------------------------

static void open_navigated(Browser *b, BrowserOp *op, const CdpMessage *m) {
    Page *p = page_by_serial(b, op->page);
    op->tolerant = false;
    if (!p) {
        op_fail(op, "the page was closed");
        return;
    }
    Str error = m->failed ? m->error : json_str(json_get(m->result, "errorText"), S(""));
    if (error.len) {
        Str line = one_line(op->arena, error, 200);
        Str url = one_line(op->arena, op->call.url, 300);
        if (p->blocked[0])
            op_fail(op, "%s", p->blocked);
        else
            op_fail(op, "%.*s could not be opened: %.*s", STR_ARG(url), STR_ARG(line));
        return;
    }
    op->deadline_ns = os_now_ns() + (u64)load_ms(b) * 1000000;
    later(op, 0, load_tick);
}

static void open_navigate(Browser *b, BrowserOp *op) {
    Page *p = page_by_serial(b, op->page);
    if (!p) {
        op_fail(op, "the page was closed");
        return;
    }
    p->loading = true;
    p->load_fired = false;
    p->blocked[0] = 0;
    JsonWriter w = params_begin(b);
    put_str(&w, "url", op->call.url);
    op->tolerant = true;
    call(b, op, "Page.navigate", params_end(b, &w), open_navigated);
}

static void open_page_tick(Browser *b, BrowserOp *op) {
    Page *p = page_by_target(b, str_from_cstr(op->target));
    op->page = p ? p->serial : 0;
    if (p && p->ready) {
        set_current(b, p->serial);
        open_navigate(b, op);
    } else if (os_now_ns() > op->deadline_ns) {
        op_fail(op, "the browser did not open a page");
    } else {
        later(op, 10, open_page_tick);
    }
}

static void open_created(Browser *b, BrowserOp *op, const CdpMessage *m) {
    UNUSED(b);
    // The page is known once the browser says it is attached, which may be before or after
    // this answer: it is waited for by its target.
    copy(op->target, sizeof op->target, json_str(json_get(m->result, "targetId"), S("")));
    op->page = 0;
    op->deadline_ns = os_now_ns() + (u64)START_MS * 1000000;
    later(op, 0, open_page_tick);
}

static void open_start_tick(Browser *b, BrowserOp *op) {
    if (!b->ready) {
        if (os_now_ns() - b->started_ns > (u64)START_MS * 1000000) {
            ended(b, "the browser did not answer after it was started");
            return;
        }
        later(op, 10, open_start_tick);
        return;
    }
    Page *p = current(b);
    if (!op->call.new_page && p) {
        if (!p->ready) {
            later(op, 10, open_start_tick);
            return;
        }
        op->page = p->serial;
        op->documents_before = p->documents;
        open_navigate(b, op);
        return;
    }
    // The first page of a browser just started comes by itself: it is waited for a moment.
    if (!op->call.new_page && os_now_ns() - b->started_ns < 1500ull * 1000000) {
        later(op, 10, open_start_tick);
        return;
    }
    if (b->page_count == BROWSER_PAGES_MAX) {
        op_fail(op, "a thread has at most %d pages: close one with browser_pages first",
                BROWSER_PAGES_MAX);
        return;
    }
    JsonWriter w = params_begin(b);
    put_str(&w, "url", S("about:blank"));
    call_on(b, op, "", "Target.createTarget", params_end(b, &w), open_created);
}

static void begin_open(Browser *b, BrowserOp *op) {
    Arena *a = op->arena;
    SiteUrl *u = arena_alloc(a, SiteUrl);
    const char *bad = NULL;
    if (!site_url_parse(str_trim(op->call.url), u, &bad)) {
        op_fail(op, "%s", bad);
        return;
    }
    // Refused before a browser is started for it; whether it is asked about is decided
    // where every request is, when the page goes there.
    Str why = S("");
    if (b->o.host.verdict && b->o.host.verdict(b->o.host.user, a, u, &why) == SITE_DENIED) {
        op_fail(op, "%.*s", STR_ARG(why));
        return;
    }
    op->call.url = site_url_print(a, u);
    if (!start(b)) {
        op_fail(op, "%s", b->failure);
        return;
    }
    later(op, 0, open_start_tick);
}

static void pointer_at(Browser *b, f64 x, f64 y) {
    b->pointer_x = (f32)x, b->pointer_y = (f32)y;
    b->pointer_ns = os_now_ns();
    b->pointer = true;
    b->changes++;
}

static Str mouse_params(Browser *b, const char *type, f64 x, f64 y, const char *button, int buttons,
                        int clicks, u32 mods) {
    JsonWriter w = params_begin(b);
    put_str(&w, "type", str_from_cstr(type));
    put_num(&w, "x", x);
    put_num(&w, "y", y);
    put_str(&w, "button", str_from_cstr(button));
    put_int(&w, "buttons", buttons);
    put_int(&w, "clickCount", clicks);
    put_int(&w, "modifiers", cdp_mods(mods));
    return params_end(b, &w);
}

static void click_released(Browser *b, BrowserOp *op, const CdpMessage *m) {
    Page *p = page_by_serial(b, op->page);
    f64 x = op->x + op->w / 2, y = op->y + op->h / 2;
    if (op->call.twice && ++op->presses < 2 && p) {
        send(b, p->session, "Input.dispatchMouseEvent",
             mouse_params(b, "mousePressed", x, y, "left", 1, 2, 0));
        call(b, op, "Input.dispatchMouseEvent",
             mouse_params(b, "mouseReleased", x, y, "left", 0, 2, 0), click_released);
        return;
    }
    settle(b, op, m);
}

static void click_located(Browser *b, BrowserOp *op, const CdpMessage *m) {
    UNUSED(m);
    Page *p = page_by_serial(b, op->page);
    if (!p) {
        op_fail(op, "the page was closed");
        return;
    }
    if (op->w <= 0 || op->h <= 0) {
        op_fail(op, "that element has no size in the page: nothing of it can be clicked");
        return;
    }
    // What was done is noted before the browser says it took it: a click that opens a dialog
    // is answered only once the dialog is.
    Str ref = one_line(op->arena, op->call.ref, 20);
    op->note =
        str_fmt(op->arena, "%s %.*s.", op->call.twice ? "Double-clicked" : "Clicked", STR_ARG(ref));
    // The middle of it, with the events a mouse makes: moved there, pressed, let go.
    f64 x = op->x + op->w / 2, y = op->y + op->h / 2;
    pointer_at(b, x, y);
    send(b, p->session, "Input.dispatchMouseEvent",
         mouse_params(b, "mouseMoved", x, y, "none", 0, 0, 0));
    send(b, p->session, "Input.dispatchMouseEvent",
         mouse_params(b, "mousePressed", x, y, "left", 1, 1, 0));
    call(b, op, "Input.dispatchMouseEvent", mouse_params(b, "mouseReleased", x, y, "left", 0, 1, 0),
         click_released);
}

// Selects what a field holds, so that what is typed next replaces it. "no" for what takes no
// text.
#define SELECT_ALL_JS                                                                              \
    "function(){try{if(this.isContentEditable){const r=document.createRange();"                    \
    "r.selectNodeContents(this);const s=getSelection();s.removeAllRanges();s.addRange(r);"         \
    "return 'ok';}if((this.tagName==='INPUT'||this.tagName==='TEXTAREA')&&!this.readOnly&&"        \
    "!this.disabled){this.select();return 'ok';}}catch(e){}return 'no';}"

// Chooses the option of a list that has this value, label or text.
#define CHOOSE_JS                                                                                  \
    "function(v){if(this.tagName!=='SELECT')return 'no';for(const o of this.options){"             \
    "if(o.value===v||o.label===v||o.text.trim()===v){if(o.disabled)return 'off';"                  \
    "this.value=o.value;this.dispatchEvent(new Event('input',{bubbles:true}));"                    \
    "this.dispatchEvent(new Event('change',{bubbles:true}));return 'ok';}}"                        \
    "return 'none:'+Array.from(this.options).slice(0,40).map(o=>o.label).join(' | ');}"

static void type_inserted(Browser *b, BrowserOp *op, const CdpMessage *m) {
    Page *p = page_by_serial(b, op->page);
    Str ref = one_line(op->arena, op->call.ref, 20);
    bool enter = op->call.submit && p;
    // What was typed is not said back: it may be what a protected field holds.
    op->note =
        str_fmt(op->arena, "Typed %zu byte%s into %.*s%s.", op->call.text.len,
                op->call.text.len == 1 ? "" : "s", STR_ARG(ref), enter ? " and pressed Enter" : "");
    if (!enter) {
        settle(b, op, m);
        return;
    }
    send(b, p->session, "Input.dispatchKeyEvent", key_params(b, KEY_ENTER, 0, true));
    call(b, op, "Input.dispatchKeyEvent", key_params(b, KEY_ENTER, 0, false), settle);
}

static void type_selected(Browser *b, BrowserOp *op, const CdpMessage *m) {
    Page *p = page_by_serial(b, op->page);
    if (!p || !str_eq(json_str(json_path(m->result, "result.value"), S("")), S("ok"))) {
        op_fail(op, "that element is not a field that takes text");
        return;
    }
    if (!op->call.text.len) {
        // Nothing to put in its place: what is selected is deleted.
        send(b, p->session, "Input.dispatchKeyEvent", key_params(b, KEY_BACKSPACE, 0, true));
        call(b, op, "Input.dispatchKeyEvent", key_params(b, KEY_BACKSPACE, 0, false),
             type_inserted);
        return;
    }
    JsonWriter w = params_begin(b);
    put_str(&w, "text", op->call.text);
    call(b, op, "Input.insertText", params_end(b, &w), type_inserted);
}

static void on_object(Browser *b, BrowserOp *op, const CdpMessage *m) {
    Str object = json_str(json_path(m->result, "object.objectId"), S(""));
    if (!object.len) {
        op_fail(op, "that element is no longer in the page: take a new snapshot");
        return;
    }
    bool choose = op->call.kind == BROWSER_SELECT;
    JsonWriter w = params_begin(b);
    put_str(&w, "objectId", object);
    put_str(&w, "functionDeclaration", choose ? S(CHOOSE_JS) : S(SELECT_ALL_JS));
    put_bool(&w, "returnByValue", true);
    if (choose) {
        json_key(&w, "arguments");
        json_begin_array(&w);
        json_begin_object(&w);
        put_str(&w, "value", op->call.value);
        json_end_object(&w);
        json_end_array(&w);
    }
    call(b, op, "Runtime.callFunctionOn", params_end(b, &w), op->after);
}

static void type_focused(Browser *b, BrowserOp *op, const CdpMessage *m) {
    UNUSED(m);
    op->after = type_selected;
    call(b, op, "DOM.resolveNode", node_params(b, op->node), on_object);
}

static void select_chosen(Browser *b, BrowserOp *op, const CdpMessage *m) {
    Str said = json_str(json_path(m->result, "result.value"), S(""));
    Str ref = one_line(op->arena, op->call.ref, 20);
    Str value = one_line(op->arena, op->call.value, 200);
    if (str_eq(said, S("ok"))) {
        op->note = str_fmt(op->arena, "Chose \"%.*s\" in %.*s.", STR_ARG(value), STR_ARG(ref));
        settle(b, op, m);
    } else if (str_eq(said, S("off"))) {
        op_fail(op, "the option \"%.*s\" of %.*s cannot be chosen: it is disabled", STR_ARG(value),
                STR_ARG(ref));
    } else if (str_starts_with(said, S("none:"))) {
        Str options = one_line(op->arena, str_sub(said, 5, said.len), 1500);
        op_fail(op, "%.*s has no option \"%.*s\". It has: %.*s", STR_ARG(ref), STR_ARG(value),
                STR_ARG(options));
    } else {
        op_fail(op, "%.*s is not a list of options", STR_ARG(ref));
    }
}

static void dialog_answered(Browser *b, BrowserOp *op, const CdpMessage *m) {
    Page *p = page_by_serial(b, op->page);
    if (p) p->dialog = false;
    op->note = str_fmt(op->arena, "%s the dialog.", op->presses ? "Accepted" : "Dismissed");
    settle(b, op, m);
}

static void begin_press(Browser *b, BrowserOp *op) {
    Page *p = op_page(b, op, true);
    u32 key, mods;
    if (!p) return;
    if (!browser_parse_key(op->call.key, &key, &mods)) {
        op_fail(op, "key has to be a key as a keymap writes it, such as enter, escape, tab, "
                    "down, a, or cmd-a");
        return;
    }
    if (p->dialog) {
        if (mods || (key != KEY_ENTER && key != KEY_ESCAPE)) {
            op_fail(op, "a dialog of the page is open: enter accepts it, escape dismisses it, "
                        "and no other key reaches the page until then");
            return;
        }
        op->presses = key == KEY_ENTER;
        JsonWriter w = params_begin(b);
        put_bool(&w, "accept", key == KEY_ENTER);
        call(b, op, "Page.handleJavaScriptDialog", params_end(b, &w), dialog_answered);
        return;
    }
    char storage[32];
    KeyNames names;
    if (!key_names(key, mods, &names, storage)) {
        op_fail(op, "that key cannot be pressed in a page");
        return;
    }
    Str pressed = one_line(op->arena, op->call.key, 40);
    op->note = str_fmt(op->arena, "Pressed %.*s.", STR_ARG(pressed));
    send(b, p->session, "Input.dispatchKeyEvent", key_params(b, key, mods, true));
    call(b, op, "Input.dispatchKeyEvent", key_params(b, key, mods, false), settle);
}

static void scroll_done(Browser *b, BrowserOp *op, const CdpMessage *m) {
    UNUSED(b);
    UNUSED(m);
    Str ref = one_line(op->arena, op->call.ref, 20);
    op_finish(op, str_fmt(op->arena, "Scrolled %.*s into view.", STR_ARG(ref)));
}

static void wheel_tick(Browser *b, BrowserOp *op) {
    UNUSED(b);
    op_finish(op, str_fmt(op->arena, "Scrolled the page by %lld points.", (long long)op->call.dy));
}

static void wheel_done(Browser *b, BrowserOp *op, const CdpMessage *m) {
    UNUSED(b);
    UNUSED(m);
    later(op, 200, wheel_tick);
}

static void back_went(Browser *b, BrowserOp *op, const CdpMessage *m) {
    UNUSED(b);
    UNUSED(m);
    op->deadline_ns = os_now_ns() + (u64)load_ms(b) * 1000000;
    later(op, 0, load_tick);
}

static void back_history(Browser *b, BrowserOp *op, const CdpMessage *m) {
    Page *p = page_by_serial(b, op->page);
    i64 index = json_int(json_get(m->result, "currentIndex"), 0);
    const JsonValue *entries = json_get(m->result, "entries");
    if (!p || !entries || entries->type != JSON_ARRAY || index <= 0 ||
        index > entries->item_count) {
        op_fail(op, "there is no page to go back to");
        return;
    }
    const JsonValue *entry = entries->items[index - 1];
    Str url = json_str(json_get(entry, "url"), S(""));
    // A page kept whole in memory comes back without asking for anything, so the rules are
    // looked at here: only where the thread may already go.
    SiteUrl *u = arena_alloc(op->arena, SiteUrl);
    const char *bad;
    Str why = S("");
    if (site_url_parse(url, u, &bad) &&
        (!b->o.host.verdict ||
         b->o.host.verdict(b->o.host.user, op->arena, u, &why) != SITE_ALLOWED)) {
        Str site = site_url_site(op->arena, u);
        op_fail(op,
                "going back leads to %.*s, which the thread may not reach without asking: "
                "use browser_open for it",
                STR_ARG(site));
        return;
    }
    p->loading = true;
    p->load_fired = false;
    p->blocked[0] = 0;
    JsonWriter w = params_begin(b);
    put_int(&w, "entryId", json_int(json_get(entry, "id"), 0));
    call(b, op, "Page.navigateToHistoryEntry", params_end(b, &w), back_went);
}

static void wait_ask(Browser *b, BrowserOp *op);

static void wait_checked(Browser *b, BrowserOp *op, const CdpMessage *m) {
    UNUSED(b);
    op->tolerant = false;
    const JsonValue *value = m->failed ? NULL : json_path(m->result, "result.value");
    if (value && value->type == JSON_BOOL && value->boolean) {
        op_finish(op, S("The text is in the page."));
    } else if (os_now_ns() > op->deadline_ns) {
        op_fail(op, "the text did not come into the page in %lld ms",
                (long long)(op->call.ms > 0 ? op->call.ms : BROWSER_WAIT_MS));
    } else {
        later(op, 200, wait_ask);
    }
}

static void wait_ask(Browser *b, BrowserOp *op) {
    // The text goes in as a JSON string, which is a string of a script too.
    ByteBuf quoted = {0};
    JsonWriter q = json_writer(&quoted);
    json_write_str(&q, op->call.text);
    Str expression = str_fmt(op->arena, "(document.body?document.body.innerText:'').includes(%.*s)",
                             (int)quoted.len, (const char *)quoted.items);
    array_free(&quoted);
    JsonWriter w = params_begin(b);
    put_str(&w, "expression", expression);
    put_bool(&w, "returnByValue", true);
    op->tolerant = true;
    call(b, op, "Runtime.evaluate", params_end(b, &w), wait_checked);
}

static void wait_tick(Browser *b, BrowserOp *op) {
    UNUSED(b);
    op_finish(op, str_fmt(op->arena, "Waited %lld ms.", (long long)op->call.ms));
}

static Str shot_params(Browser *b, BrowserOp *op, f64 scale) {
    JsonWriter w = params_begin(b);
    put_str(&w, "format", S("png"));
    put_bool(&w, "captureBeyondViewport", op->call.full_page);
    json_key(&w, "clip");
    json_begin_object(&w);
    put_num(&w, "x", op->x);
    put_num(&w, "y", op->y);
    put_num(&w, "width", op->w);
    put_num(&w, "height", op->h);
    put_num(&w, "scale", scale);
    json_end_object(&w);
    return params_end(b, &w);
}

static bool shot_bytes(BrowserOp *op, const CdpMessage *m, Str *png, u32 *w, u32 *h) {
    Str data = json_str(json_get(m->result, "data"), S(""));
    return base64_decode(op->arena, data, png) && capture_png_size(*png, w, h);
}

static void shot_end(BrowserOp *op, u32 w, u32 h, u32 sw, u32 sh) {
    Str text = str_fmt(op->arena, "A picture of %s, %u by %u pixels.",
                       op->call.ref.len     ? "the element"
                       : op->call.full_page ? "the whole page"
                                            : "the page as it shows",
                       w, h);
    if (op->small.len)
        text = str_fmt(op->arena, "%.*s It is given here at %u by %u; the whole of it is kept.",
                       STR_ARG(text), sw, sh);
    op_finish(op, text);
}

static void shot_small(Browser *b, BrowserOp *op, const CdpMessage *m) {
    UNUSED(b);
    u32 w, h, sw = 0, sh = 0;
    capture_png_size(op->png, &w, &h);
    if (!shot_bytes(op, m, &op->small, &sw, &sh)) op->small = S("");
    shot_end(op, w, h, sw, sh);
}

static void shot_taken(Browser *b, BrowserOp *op, const CdpMessage *m) {
    u32 w, h;
    if (!shot_bytes(op, m, &op->png, &w, &h)) {
        op_fail(op, "the browser gave no picture");
        return;
    }
    u32 side = MAX(w, h);
    if (side <= BROWSER_SHOT_SIDE) {
        shot_end(op, w, h, 0, 0);
        return;
    }
    // Once more, smaller, for a model: the first is kept as it is.
    call(b, op, "Page.captureScreenshot", shot_params(b, op, (f64)BROWSER_SHOT_SIDE / side),
         shot_small);
}

static void shot_measured(Browser *b, BrowserOp *op, const CdpMessage *m) {
    f64 page_x = json_num(json_path(m->result, "cssVisualViewport.pageX"), 0);
    f64 page_y = json_num(json_path(m->result, "cssVisualViewport.pageY"), 0);
    if (op->call.ref.len) {
        // What locate found is from the corner of what shows; a picture is cut from the page.
        op->x += page_x, op->y += page_y;
    } else if (op->call.full_page) {
        op->x = op->y = 0;
        op->w = json_num(json_path(m->result, "cssContentSize.width"), b->o.width);
        op->h = json_num(json_path(m->result, "cssContentSize.height"), b->o.height);
    } else {
        op->x = page_x, op->y = page_y;
        op->w = b->o.width, op->h = b->o.height;
    }
    op->x = CLAMP(op->x, 0, 1e6), op->y = CLAMP(op->y, 0, 1e6);
    op->w = CLAMP(op->w, 1, 16000), op->h = CLAMP(op->h, 1, 16000);
    call(b, op, "Page.captureScreenshot", shot_params(b, op, 1), shot_taken);
}

static void shot_located(Browser *b, BrowserOp *op, const CdpMessage *m) {
    UNUSED(m);
    call(b, op, "Page.getLayoutMetrics", S(""), shot_measured);
}

static void begin_console(Browser *b, BrowserOp *op) {
    Arena *a = op->arena;
    Str out = S("");
    if (b->console_lost)
        out =
            str_fmt(a, "(%u earlier message%s lost: only the last %d are kept)\n", b->console_lost,
                    b->console_lost == 1 ? " was" : "s were", BROWSER_CONSOLE_MAX);
    for (u32 i = 0; i < b->console_count; i++)
        out = str_fmt(a, "%.*s%s\n", STR_ARG(out),
                      b->console[(b->console_start + i) % BROWSER_CONSOLE_MAX]);
    if (!b->console_count)
        out = S("Nothing since the last time: no message, no error, no failed request.\n");
    console_clear(b);
    op_finish(op, str_sub(out, 0, out.len - 1));
}

static void evaluate_done(Browser *b, BrowserOp *op, const CdpMessage *m) {
    UNUSED(b);
    Arena *a = op->arena;
    const JsonValue *thrown = json_get(m->result, "exceptionDetails");
    if (thrown) {
        Str what = json_str(json_path(thrown, "exception.description"),
                            json_str(json_get(thrown, "text"), S("")));
        Str line = one_line(a, what, 1000);
        op_fail(op, "the script threw: %.*s", STR_ARG(line));
        return;
    }
    const JsonValue *result = json_get(m->result, "result");
    const JsonValue *value = json_get(result, "value");
    Str text;
    if (value) {
        ByteBuf out = {0};
        JsonWriter w = json_writer(&out);
        json_write_value(&w, value);
        text = str_dup(a, (Str){(const char *)out.items, out.len});
        array_free(&out);
    } else {
        // What has no JSON: undefined, a function, a number that is not one.
        text = json_str(json_get(result, "unserializableValue"),
                        json_str(json_get(result, "description"),
                                 json_str(json_get(result, "type"), S("undefined"))));
        text = utf8_sanitize(a, str_sub(text, 0, MIN(text.len, (usize)BROWSER_EVALUATE_MAX + 8)));
    }
    if (text.len > BROWSER_EVALUATE_MAX) {
        Str cut = {text.ptr, utf8_valid_prefix((Str){text.ptr, BROWSER_EVALUATE_MAX})};
        text = str_fmt(a, "%.*s\n... the value is cut here: it is %zu bytes, and %d are given.",
                       STR_ARG(cut), text.len, (int)BROWSER_EVALUATE_MAX);
    }
    op_finish(op, text);
}

static void evaluate_run(Browser *b, BrowserOp *op) {
    JsonWriter w = params_begin(b);
    put_str(&w, "expression", op->call.script);
    put_bool(&w, "returnByValue", true);
    put_bool(&w, "awaitPromise", true);
    put_int(&w, "timeout", 10000);
    call(b, op, "Runtime.evaluate", params_end(b, &w), evaluate_done);
}

static void upload_done(Browser *b, BrowserOp *op, const CdpMessage *m) {
    Page *p = page_by_serial(b, op->page);
    if (p) p->chooser = false;
    usize slash = op->call.path.len;
    while (slash && op->call.path.ptr[slash - 1] != '/') slash--;
    Str name = one_line(op->arena, str_sub(op->call.path, slash, op->call.path.len), 200);
    Str ref = one_line(op->arena, op->call.ref, 20);
    op->note = str_fmt(op->arena, "Gave the file %.*s to %.*s.", STR_ARG(name), STR_ARG(ref));
    op->chooser_before = false;
    settle(b, op, m);
}

static void upload_run(Browser *b, BrowserOp *op) {
    JsonWriter w = params_begin(b);
    json_key(&w, "files");
    json_begin_array(&w);
    json_write_str(&w, op->call.path);
    json_end_array(&w);
    put_int(&w, "backendNodeId", op->node);
    call(b, op, "DOM.setFileInputFiles", params_end(b, &w), upload_done);
}

static Str pages_text(Browser *b, Arena *a) {
    Str out = S("");
    for (u32 i = 0; i < b->page_count; i++) {
        const Page *p = &b->pages[i];
        Str title = one_line(a, str_from_cstr(p->title), 200);
        out = str_fmt(a, "%.*s%s%u. \"%.*s\" %s%s", STR_ARG(out), i ? "\n" : "", i + 1,
                      STR_ARG(title), p->url, p->serial == b->current ? " (the current page)" : "");
    }
    return b->page_count ? out : S("No page is open: browser_open goes to one.");
}

static void pages_tick(Browser *b, BrowserOp *op) {
    Page *p = current(b);
    op->page = p ? p->serial : 0;
    op_finish(op, str_fmt(op->arena, "Closed page %lld.\n%.*s", (long long)op->call.close,
                          STR_ARG(pages_text(b, op->arena))));
}

static void pages_closed(Browser *b, BrowserOp *op, const CdpMessage *m) {
    UNUSED(b);
    UNUSED(m);
    // The browser says the page is gone a moment after it says it closed it.
    later(op, 100, pages_tick);
}

static void ask(BrowserOp *op, BrowserAsk kind, Str site, Str url, Str detail) {
    op->asking = true;
    op->request[0] = 0;
    op->question = (BrowserQuestion){.kind = (u8)kind};
    copy(op->question.site, sizeof op->question.site, site);
    copy(op->question.url, sizeof op->question.url, url);
    copy(op->question.detail, sizeof op->question.detail, detail);
}

static void op_begin(Browser *b, BrowserOp *op) {
    op->started = true;
    Page *p = current(b);
    FileInfo info;
    op->page = p ? p->serial : 0;
    op->pages_before = b->page_count;
    op->download_before = b->download.serial;
    if (p) {
        snprintf(op->url_before, sizeof op->url_before, "%s", p->url);
        op->documents_before = p->documents;
        op->chooser_before = p->chooser;
    }
    const BrowserCall *c = &op->call;
    switch (c->kind) {
    case BROWSER_OPEN:
        begin_open(b, op);
        break;
    case BROWSER_SNAPSHOT:
        if (!(p = op_page(b, op, false))) break;
        if (c->ref.len && !op_node(op, p)) break;
        take_snapshot(b, op);
        break;
    case BROWSER_CLICK:
        if (!(p = op_page(b, op, false)) || !op_node(op, p)) break;
        locate(b, op, click_located);
        break;
    case BROWSER_TYPE:
        if (!(p = op_page(b, op, false)) || !op_node(op, p)) break;
        if (c->text.len > BROWSER_TEXT_MAX || !utf8_valid(c->text)) {
            op_fail(op, "text has to be text, at most %d bytes", (int)BROWSER_TEXT_MAX);
            break;
        }
        call(b, op, "DOM.focus", node_params(b, op->node), type_focused);
        break;
    case BROWSER_PRESS:
        begin_press(b, op);
        break;
    case BROWSER_SELECT:
        if (!(p = op_page(b, op, false)) || !op_node(op, p)) break;
        op->after = select_chosen;
        call(b, op, "DOM.resolveNode", node_params(b, op->node), on_object);
        break;
    case BROWSER_SCROLL:
        if (!(p = op_page(b, op, false))) break;
        if (c->ref.len) {
            if (op_node(op, p))
                call(b, op, "DOM.scrollIntoViewIfNeeded", node_params(b, op->node), scroll_done);
        } else if (c->dy) {
            JsonWriter w = params_begin(b);
            put_str(&w, "type", S("mouseWheel"));
            put_num(&w, "x", b->o.width / 2.0);
            put_num(&w, "y", b->o.height / 2.0);
            put_num(&w, "deltaX", 0);
            put_num(&w, "deltaY", (f64)CLAMP(c->dy, -100000, 100000));
            call(b, op, "Input.dispatchMouseEvent", params_end(b, &w), wheel_done);
        } else {
            op_fail(op, "give ref, the element to bring into view, or dy, how many points to "
                        "scroll the page by");
        }
        break;
    case BROWSER_BACK:
        if (!(p = op_page(b, op, false))) break;
        call(b, op, "Page.getNavigationHistory", S(""), back_history);
        break;
    case BROWSER_WAIT:
        if (c->ms < 0 || c->ms > BROWSER_WAIT_MS) {
            op_fail(op, "ms is a time from 0 to %d", BROWSER_WAIT_MS);
        } else if (c->text.len) {
            if (!(p = op_page(b, op, false))) break;
            i64 ms = c->ms > 0 ? MIN(c->ms, BROWSER_WAIT_MS) : BROWSER_WAIT_MS;
            op->deadline_ns = os_now_ns() + (u64)ms * 1000000;
            wait_ask(b, op);
        } else if (c->ms > 0) {
            op->call.ms = MIN(c->ms, BROWSER_WAIT_MS);
            later(op, (u32)op->call.ms, wait_tick);
        } else {
            op_fail(op, "give text, to wait until it is in the page, or ms, a time to wait");
        }
        break;
    case BROWSER_SCREENSHOT:
        // A page with a dialog open draws nothing new and answers no measure.
        if (!(p = op_page(b, op, false))) break;
        if (c->ref.len) {
            if (op_node(op, p)) locate(b, op, shot_located);
        } else {
            call(b, op, "Page.getLayoutMetrics", S(""), shot_measured);
        }
        break;
    case BROWSER_CONSOLE:
        begin_console(b, op);
        break;
    case BROWSER_EVALUATE: {
        if (!(p = op_page(b, op, false))) break;
        if (!c->script.len || c->script.len > BROWSER_SCRIPT_MAX || !utf8_valid(c->script)) {
            op_fail(op, "script has to be JavaScript, at most %d bytes", (int)BROWSER_SCRIPT_MAX);
            break;
        }
        Str site = page_site(op->arena, p);
        bool known = false;
        for (usize i = 0; i < b->evaluated.len; i++) known |= str_eq(b->evaluated.items[i], site);
        if (known)
            evaluate_run(b, op);
        else
            ask(op, BROWSER_ASK_EVALUATE, site, str_from_cstr(p->url),
                one_line(op->arena, c->script, 900));
        break;
    }
    case BROWSER_UPLOAD:
        if (!(p = op_page(b, op, false)) || !op_node(op, p)) break;
        info = c->path.len && c->path.ptr[0] == '/' ? os_file_info(str_cstr(op->arena, c->path))
                                                    : (FileInfo){0};
        if (!info.exists || info.is_dir) {
            op_fail(op, "path has to be a file that exists");
            break;
        }
        // Asked every time: a file of the project leaves the machine.
        ask(op, BROWSER_ASK_UPLOAD, page_site(op->arena, p), str_from_cstr(p->url), c->path);
        break;
    case BROWSER_PAGES:
        if (c->close <= 0) {
            op_finish(op, pages_text(b, op->arena));
        } else if (c->close > b->page_count) {
            op_fail(op, "there is no page %lld: %u %s open", (long long)c->close, b->page_count,
                    b->page_count == 1 ? "is" : "are");
        } else {
            JsonWriter w = params_begin(b);
            put_str(&w, "targetId", str_from_cstr(b->pages[c->close - 1].target));
            call_on(b, op, "", "Target.closeTarget", params_end(b, &w), pages_closed);
        }
        break;
    case BROWSER_KIND_COUNT:
        op_fail(op, "no such call");
        break;
    }
}

// --- what the browser says -------------------------------------------------------------------

static void on_console(Browser *b, const CdpMessage *m) {
    Arena *a = b->scratch;
    Str type = one_line(a, json_str(json_get(m->params, "type"), S("log")), 20);
    const JsonValue *args = json_get(m->params, "args");
    Str text = S("");
    for (u32 i = 0; args && args->type == JSON_ARRAY && i < args->item_count && text.len < 600;
         i++) {
        const JsonValue *value = json_get(args->items[i], "value");
        Str part = json_str(json_get(args->items[i], "description"), S(""));
        if (value && value->type == JSON_STRING) part = value->string;
        if (value && value->type == JSON_NUMBER) part = str_fmt(a, "%g", value->number);
        if (value && value->type == JSON_BOOL) part = value->boolean ? S("true") : S("false");
        text = str_fmt(a, "%.*s%s%.*s", STR_ARG(text), i ? " " : "", (int)MIN(part.len, 600),
                       part.ptr);
    }
    console_add(b, "%.*s: %.*s", STR_ARG(type), STR_ARG(text));
}

static void on_exception(Browser *b, const CdpMessage *m) {
    const JsonValue *details = json_get(m->params, "exceptionDetails");
    Str what = json_str(json_path(details, "exception.description"),
                        json_str(json_get(details, "text"), S("")));
    console_add(b, "uncaught: %.*s", (int)MIN(what.len, 500), what.ptr);
}

static const char *recent_url(Browser *b, Str id) {
    for (u32 i = 0; i < RECENT_REQUESTS; i++)
        if (b->recent[i].id[0] && str_eq(str_from_cstr(b->recent[i].id), id))
            return b->recent[i].url;
    return "a request";
}

// A page that answered from an address inside the network under a name of the Internet is
// not read: the name was made to point there.
static void check_address(Browser *b, Page *p, const JsonValue *response) {
    Arena *a = b->scratch;
    SiteUrl *u = arena_alloc(a, SiteUrl), *at = arena_alloc(a, SiteUrl);
    const char *bad;
    Str address = json_str(json_get(response, "remoteIPAddress"), S(""));
    if (!address.len || !site_url_parse(json_str(json_get(response, "url"), S("")), u, &bad))
        return;
    if (u->ip || site_url_host(u) != SITE_HOST_PUBLIC) return;
    bool bracketed = address.ptr[0] == '[' || str_find_char(address, ':') == STR_NPOS;
    Str as_url = str_fmt(a, bracketed ? "http://%.*s/" : "http://[%.*s]/", STR_ARG(address));
    if (!site_url_parse(as_url, at, &bad) || !at->ip) return;
    if (site_address_kind(at->address, at->ipv6) == SITE_HOST_PUBLIC) return;
    snprintf(p->blocked, sizeof p->blocked, "%s is at an address that is not reached", u->host);
    console_add(b, "blocked: %s", p->blocked);
    send(b, p->session, "Page.stopLoading", S(""));
    JsonWriter w = params_begin(b);
    put_str(&w, "url", S("about:blank"));
    send(b, p->session, "Page.navigate", params_end(b, &w));
}

static void on_network(Browser *b, Page *p, bool own, const CdpMessage *m) {
    Str id = json_str(json_get(m->params, "requestId"), S(""));
    if (str_eq(m->method, S("Network.requestWillBeSent"))) {
        u32 at = b->recent_at++ % RECENT_REQUESTS;
        copy(b->recent[at].id, sizeof b->recent[at].id, id);
        copy(b->recent[at].url, sizeof b->recent[at].url,
             one_line(b->scratch, json_str(json_path(m->params, "request.url"), S("")), 280));
    } else if (str_eq(m->method, S("Network.loadingFailed"))) {
        Str error = json_str(json_get(m->params, "errorText"), S(""));
        // What the rules refused is said where it was refused; what was given up is no failure.
        if (json_bool(json_get(m->params, "canceled"), false) ||
            str_find(error, S("BLOCKED_BY_CLIENT")) != STR_NPOS)
            return;
        console_add(b, "failed request: %s (%.*s)", recent_url(b, id), (int)MIN(error.len, 100),
                    error.ptr);
    } else if (str_eq(m->method, S("Network.responseReceived"))) {
        const JsonValue *response = json_get(m->params, "response");
        i64 status = json_int(json_get(response, "status"), 0);
        if (status >= 400)
            console_add(b, "failed request: %s (%lld)", recent_url(b, id), (long long)status);
        if (own && str_eq(json_str(json_get(m->params, "type"), S("")), S("Document")) &&
            str_eq(json_str(json_get(m->params, "frameId"), S("")), str_from_cstr(p->frame)))
            check_address(b, p, response);
    }
}

static void download_cancel(Browser *b) {
    JsonWriter w = params_begin(b);
    put_str(&w, "guid", str_from_cstr(b->download.guid));
    send(b, "", "Browser.cancelDownload", params_end(b, &w));
}

static void download_path(Browser *b, char *out, usize cap, bool named) {
    if (!named) {
        snprintf(out, cap, "%s/downloads/%s", b->data_dir, b->download.guid);
        return;
    }
    snprintf(out, cap, "%s/downloads/%u-%s", b->data_dir, b->download.serial, b->download.name);
}

// The file is given its name once the person said yes and the browser finished it.
static void download_keep(Browser *b) {
    char from[1400], to[1400];
    download_path(b, from, sizeof from, false);
    download_path(b, to, sizeof to, true);
    b->download.state = rename(from, to) == 0 ? DOWNLOAD_SAVED : DOWNLOAD_FAILED;
}

static void download_drop(Browser *b, DownloadState state) {
    char path[1400];
    download_path(b, path, sizeof path, false);
    download_cancel(b);
    os_remove_file(path);
    b->download.state = (u8)state;
}

static void on_download(Browser *b, const CdpMessage *m) {
    Arena *a = b->scratch;
    Download *d = &b->download;
    Str guid = json_str(json_get(m->params, "guid"), S(""));
    if (str_eq(m->method, S("Browser.downloadWillBegin"))) {
        // The guid names the file the browser writes: nothing but what a guid is made of.
        bool plain = guid.len > 0 && guid.len < sizeof d->guid;
        for (usize i = 0; i < guid.len; i++) {
            char c = guid.ptr[i];
            plain = plain && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                              (c >= '0' && c <= '9') || c == '-');
        }
        if (!plain) return;
        if (d->state == DOWNLOAD_ASKED || d->state == DOWNLOAD_ALLOWED)
            download_drop(b, DOWNLOAD_FAILED);
        *d = (Download){.serial = d->serial + 1};
        copy(d->guid, sizeof d->guid, guid);
        copy(d->url, sizeof d->url, json_str(json_get(m->params, "url"), S("")));
        // A name of the page's choosing: made one that is a file's and nothing else.
        Str name = one_line(a, json_str(json_get(m->params, "suggestedFilename"), S("")), 120);
        char *safe = str_cstr(a, name.len ? name : S("download"));
        for (char *c = safe; *c; c++)
            if (*c == '/' || *c == '\\' || *c == ':' || (c == safe && *c == '.')) *c = '_';
        snprintf(d->name, sizeof d->name, "%s", safe);
        BrowserOp *op = under_way(b);
        if (!op || op->asking || b->taken_over) {
            // Nobody to ask on whose behalf.
            download_drop(b, DOWNLOAD_UNASKED);
            console_add(b,
                        "blocked: the page tried to save %s while no call was there to ask for it",
                        d->name);
            return;
        }
        d->state = DOWNLOAD_ASKED;
        SiteUrl *u = arena_alloc(a, SiteUrl);
        const char *bad;
        Str site =
            site_url_parse(str_from_cstr(d->url), u, &bad) ? site_url_site(a, u) : S("the page");
        ask(op, BROWSER_ASK_DOWNLOAD, site, str_from_cstr(d->url), str_from_cstr(d->name));
        return;
    }
    if (!str_eq(guid, str_from_cstr(d->guid)) || !d->guid[0]) return;
    f64 received = json_num(json_get(m->params, "receivedBytes"), 0);
    f64 total = json_num(json_get(m->params, "totalBytes"), 0);
    d->received = received > 0 ? (u64)received : 0;
    d->total = total > 0 ? (u64)total : 0;
    Str state = json_str(json_get(m->params, "state"), S(""));
    bool live = d->state == DOWNLOAD_ASKED || d->state == DOWNLOAD_ALLOWED;
    if (live && (d->received > BROWSER_DOWNLOAD_MAX || d->total > BROWSER_DOWNLOAD_MAX)) {
        BrowserOp *op = under_way(b);
        if (op && op->asking && op->question.kind == BROWSER_ASK_DOWNLOAD) op->asking = false;
        download_drop(b, DOWNLOAD_TOO_LARGE);
    } else if (str_eq(state, S("completed"))) {
        // Finished before the person answered: it waits for the answer where it is.
        if (d->state == DOWNLOAD_ALLOWED) download_keep(b);
        if (d->state == DOWNLOAD_ASKED) d->total = d->received;
    } else if (str_eq(state, S("canceled")) && live) {
        BrowserOp *op = under_way(b);
        if (op && op->asking && op->question.kind == BROWSER_ASK_DOWNLOAD) op->asking = false;
        d->state = DOWNLOAD_FAILED;
    }
}

static void show_picture(Browser *b, Str base64) {
    Str png;
    int w = 0, h = 0;
    if (!base64_decode(b->scratch, base64, &png)) return;
    u8 *pixels = png_decode(png, &w, &h);
    if (!pixels) return;
    free(b->frame);
    b->frame = pixels;
    b->frame_w = (u32)w, b->frame_h = (u32)h;
    b->frame_serial++;
    if (b->capture) capture_frame(b->capture, pixels, b->frame_w, b->frame_h, os_now_ns());
}

static void on_page_event(Browser *b, Page *p, const CdpMessage *m) {
    Str method = m->method;
    const JsonValue *params = m->params;
    Str frame = json_str(json_get(params, "frameId"), S(""));
    bool main_frame = str_eq(frame, str_from_cstr(p->frame));
    if (str_eq(method, S("Page.frameNavigated"))) {
        const JsonValue *f = json_get(params, "frame");
        if (json_get(f, "parentId")) return;
        copy(p->frame, sizeof p->frame, json_str(json_get(f, "id"), S("")));
        Str url = str_fmt(b->scratch, "%.*s%.*s", STR_ARG(json_str(json_get(f, "url"), S(""))),
                          STR_ARG(json_str(json_get(f, "urlFragment"), S(""))));
        main_document(b, p, url);
        // A page kept whole in memory comes back with no load to wait for.
        if (str_eq(json_str(json_get(params, "type"), S("")), S("BackForwardCacheRestore")))
            p->load_fired = true;
    } else if (str_eq(method, S("Page.navigatedWithinDocument"))) {
        if (!main_frame) return;
        copy(p->url, sizeof p->url, json_str(json_get(params, "url"), S("")));
        b->changes++;
    } else if (str_eq(method, S("Page.frameStartedLoading"))) {
        if (main_frame) p->loading = true, p->load_fired = false, b->changes++;
    } else if (str_eq(method, S("Page.loadEventFired"))) {
        p->load_fired = true;
    } else if (str_eq(method, S("Page.frameStoppedLoading"))) {
        if (main_frame) p->loading = false, p->load_fired = true, b->changes++;
    } else if (str_eq(method, S("Page.javascriptDialogOpening"))) {
        p->dialog = true;
        copy(p->dialog_type, sizeof p->dialog_type,
             one_line(b->scratch, json_str(json_get(params, "type"), S("alert")), 12));
        copy(p->dialog_message, sizeof p->dialog_message,
             json_str(json_get(params, "message"), S("")));
        b->changes++;
        // The page answers nothing more until the dialog is answered: a call that waits on
        // it ends here, saying so.
        BrowserOp *op = under_way(b);
        if (op && op->page == p->serial && !op->asking) report(b, op);
    } else if (str_eq(method, S("Page.javascriptDialogClosed"))) {
        p->dialog = false;
        b->changes++;
    } else if (str_eq(method, S("Page.fileChooserOpened"))) {
        p->chooser = true;
    } else if (str_eq(method, S("Page.screencastFrame"))) {
        JsonWriter w = params_begin(b);
        put_int(&w, "sessionId", json_int(json_get(params, "sessionId"), 0));
        send(b, p->session, "Page.screencastFrameAck", params_end(b, &w));
        if (p->serial != b->current) return;
        b->cast_frames++;
        show_picture(b, json_str(json_get(params, "data"), S("")));
    }
}

static void on_event(Browser *b, const CdpMessage *m) {
    Str method = m->method;
    if (str_eq(method, S("Target.attachedToTarget"))) {
        on_attached(b, m);
    } else if (str_eq(method, S("Target.detachedFromTarget"))) {
        on_detached(b, json_str(json_get(m->params, "sessionId"), S("")));
    } else if (str_eq(method, S("Target.targetDestroyed"))) {
        Page *p = page_by_target(b, json_str(json_get(m->params, "targetId"), S("")));
        if (p) on_detached(b, str_from_cstr(p->session));
    } else if (str_eq(method, S("Target.targetInfoChanged"))) {
        const JsonValue *info = json_get(m->params, "targetInfo");
        Page *p = page_by_target(b, json_str(json_get(info, "targetId"), S("")));
        if (!p) return;
        copy(p->title, sizeof p->title,
             one_line(b->scratch, json_str(json_get(info, "title"), S("")), 250));
        b->changes++;
    } else if (str_eq(method, S("Target.targetCrashed"))) {
        Page *p = page_by_target(b, json_str(json_get(m->params, "targetId"), S("")));
        if (p) console_add(b, "the page at %s crashed", p->url);
    } else if (str_eq(method, S("Fetch.requestPaused"))) {
        on_request(b, m);
    } else if (str_starts_with(method, S("Browser.download"))) {
        on_download(b, m);
    } else {
        Page *p = page_of(b, m->session);
        if (!p) return;
        bool own = page_by_session(b, m->session) == p;
        if (str_eq(method, S("Runtime.consoleAPICalled")))
            on_console(b, m);
        else if (str_eq(method, S("Runtime.exceptionThrown")))
            on_exception(b, m);
        else if (str_starts_with(method, S("Network.")))
            on_network(b, p, own, m);
        else if (own && str_starts_with(method, S("Page.")))
            on_page_event(b, p, m);
    }
}

static void on_answer(Browser *b, const CdpMessage *m) {
    if (m->id == b->start_id) {
        b->start_id = 0;
        if (m->failed)
            ended(b, "the browser does not let itself be driven: it is not of the Chromium family, "
                     "or it is too old");
        else
            b->ready = true;
        return;
    }
    BrowserOp *op = under_way(b);
    if (m->id == b->input_await) b->input_await = 0;
    if (op && op->await == m->id) {
        op->await = 0;
        if (m->failed && !op->tolerant)
            refused(op, m->error);
        else
            op->then(b, op, m);
        return;
    }
    for (u32 i = 0; i < SETUPS; i++) {
        Setup *s = &b->setups[i];
        if (s->id != m->id) continue;
        Page *p = page_by_serial(b, s->page);
        s->id = 0;
        if (!p) return;
        if (s->what == SETUP_SHOT) {
            if (!m->failed && p->serial == b->current && !b->cast_frames)
                show_picture(b, json_str(json_get(m->result, "data"), S("")));
            return;
        }
        if (s->what == SETUP_FRAME_TREE && !m->failed) {
            const JsonValue *f = json_path(m->result, "frameTree.frame");
            copy(p->frame, sizeof p->frame, json_str(json_get(f, "id"), S("")));
            copy(p->url, sizeof p->url, json_str(json_get(f, "url"), S("")));
        }
        if (p->setup_left && !--p->setup_left) {
            p->ready = true;
            if ((b->watched || b->capture) && p->serial == b->current) cast(b, p, true);
            b->changes++;
        }
        return;
    }
}

// A question about a site is settled without the person when a rule, or an answer given
// elsewhere, now says what it would.
static void recheck(Browser *b, BrowserOp *op) {
    if (op->question.kind != BROWSER_ASK_SITE || !b->o.host.verdict) return;
    SiteUrl *u = arena_alloc(b->scratch, SiteUrl);
    const char *bad;
    Str why = S("");
    if (!site_url_parse(str_from_cstr(op->question.url), u, &bad)) return;
    SiteVerdict v = b->o.host.verdict(b->o.host.user, b->scratch, u, &why);
    if (v == SITE_ASK) return;
    Page *p = page_by_serial(b, op->page);
    op->asking = false;
    if (v == SITE_ALLOWED) {
        request_go(b, str_from_cstr(op->request_session), str_from_cstr(op->request));
    } else {
        if (p) copy(p->blocked, sizeof p->blocked, why);
        request_fail(b, str_from_cstr(op->request_session), str_from_cstr(op->request));
    }
    op->request[0] = 0;
    op->at_ns = os_now_ns();
}

void browser_poll(Browser *b) {
    if (b->stdio) {
        array_clear(&b->drain);
        channel_receive(b->stdio, &b->drain);
    }
    CdpMessage m;
    while (b->cdp && cdp_next(b->cdp, b->scratch, &m)) {
        if (m.event)
            on_event(b, &m);
        else
            on_answer(b, &m);
        arena_clear(b->scratch);
    }
    if (b->running && b->cdp && cdp_closed(b->cdp)) ended(b, "the browser ended by itself");
    arena_clear(b->scratch);
    // While the person is at the page the calls wait.
    BrowserOp *op = b->ops;
    if (!op || b->taken_over) return;
    u64 now = os_now_ns();
    if (!op->started) {
        op_begin(b, op);
    } else if (op->asking) {
        recheck(b, op);
    } else if (op->tick && now >= op->at_ns) {
        Tick tick = op->tick;
        op->tick = NULL;
        tick(b, op);
    } else if (op->await && now - op->at_ns > 60ull * 1000000000) {
        // Not while a navigation waits on the person's answer: that was `asking`.
        op_fail(op, "the browser did not answer");
    }
    arena_clear(b->scratch);
}

// --- calls: what the owner sees --------------------------------------------------------------

bool browser_kind_reads(BrowserKind kind) {
    return kind == BROWSER_OPEN || kind == BROWSER_SNAPSHOT || kind == BROWSER_SCROLL ||
           kind == BROWSER_BACK || kind == BROWSER_WAIT || kind == BROWSER_SCREENSHOT ||
           kind == BROWSER_CONSOLE || kind == BROWSER_PAGES;
}

BrowserOp *browser_start(Browser *b, const BrowserCall *call) {
    BrowserOp *op = calloc(1, sizeof *op);
    ASSERT(op);
    op->b = b;
    op->arena = arena_new(0);
    op->call = *call;
    Str *texts[] = {&op->call.url,   &op->call.ref,    &op->call.text, &op->call.key,
                    &op->call.value, &op->call.script, &op->call.path};
    for (usize i = 0; i < ARRAY_LEN(texts); i++) *texts[i] = str_dup(op->arena, *texts[i]);
    // A reference is given as the snapshot writes it, "[e12]", or bare.
    Str *ref = &op->call.ref;
    *ref = str_trim(*ref);
    if (ref->len >= 2 && ref->ptr[0] == '[' && ref->ptr[ref->len - 1] == ']')
        *ref = str_sub(*ref, 1, ref->len - 1);
    BrowserOp **at = &b->ops;
    while (*at) at = &(*at)->next;
    *at = op;
    return op;
}

bool browser_op_poll(BrowserOp *op) {
    if (!op->done && op->b) browser_poll(op->b);
    return !op->done;
}

bool browser_op_asking(BrowserOp *op, BrowserQuestion *out) {
    if (op->done || !op->asking) return false;
    if (out) *out = op->question;
    return true;
}

void browser_op_answer(BrowserOp *op, bool yes) {
    Browser *b = op->b;
    if (op->done || !op->asking || !b) return;
    op->asking = false;
    // What waited for the answer starts now: the page gets its moment to react again, and the
    // time the person took is not the page's.
    u64 now = os_now_ns();
    op->at_ns = op->tick ? now + (u64)SETTLE_MS * 1000000 : now;
    if (op->deadline_ns) op->deadline_ns = now + (u64)load_ms(b) * 1000000;
    Page *p = page_by_serial(b, op->page);
    Str site = str_from_cstr(op->question.site);
    switch ((BrowserAsk)op->question.kind) {
    case BROWSER_ASK_SITE:
        if (yes) {
            if (b->o.host.allow) b->o.host.allow(b->o.host.user, site);
            request_go(b, str_from_cstr(op->request_session), str_from_cstr(op->request));
        } else {
            if (p)
                snprintf(p->blocked, sizeof p->blocked,
                         "The person declined to let you reach %s. Do not try it again; ask them, "
                         "or go on without it.",
                         op->question.site);
            request_fail(b, str_from_cstr(op->request_session), str_from_cstr(op->request));
        }
        op->request[0] = 0;
        break;
    case BROWSER_ASK_EVALUATE:
        if (!yes) {
            op_fail(op,
                    "The person declined to let you run a script on %s. Do not try it again; "
                    "ask them, or go on without it.",
                    op->question.site);
        } else {
            array_push(&b->evaluated, str_dup(b->sites, site));
            evaluate_run(b, op);
        }
        break;
    case BROWSER_ASK_UPLOAD:
        if (!yes)
            op_fail(op,
                    "The person declined to give that file to %s. Do not try it again; ask "
                    "them, or go on without it.",
                    op->question.site);
        else
            upload_run(b, op);
        break;
    case BROWSER_ASK_DOWNLOAD:
        if (b->download.state != DOWNLOAD_ASKED) break;
        if (!yes) {
            download_drop(b, DOWNLOAD_DECLINED);
        } else {
            b->download.state = DOWNLOAD_ALLOWED;
            // It may have finished while the person was asked.
            if (b->download.total && b->download.received >= b->download.total) download_keep(b);
        }
        break;
    }
}

void browser_op_result(BrowserOp *op, BrowserResult *out) {
    *out = (BrowserResult){op->failed, op->text, op->url, op->png, op->small};
    if (!op->b && !op->text.len) out->text = S("the browser was closed"), out->failed = true;
}

void browser_op_free(BrowserOp *op) {
    if (!op) return;
    if (!op->done && op->b) op_fail(op, "given up");
    arena_free(op->arena);
    free(op);
}

// --- for who shows the browser ---------------------------------------------------------------

u32 browser_page_count(const Browser *b) {
    return b->page_count;
}

bool browser_page_info(const Browser *b, u32 index, BrowserPageInfo *out) {
    if (index >= b->page_count) return false;
    const Page *p = &b->pages[index];
    *out = (BrowserPageInfo){.current = p->serial == b->current,
                             .loading = p->loading && !p->load_fired,
                             .dialog = p->dialog};
    snprintf(out->title, sizeof out->title, "%s", p->title);
    snprintf(out->url, sizeof out->url, "%s", p->url);
    return true;
}

void browser_watch(Browser *b, bool on) {
    if (b->watched == on) return;
    b->watched = on;
    cast(b, current(b), on || b->capture);
    if (on) shot_for_view(b);
}

void browser_record(Browser *b, BrowserCapture *capture) {
    b->capture = capture;
    cast(b, current(b), b->watched || capture);
    // What the page looks like now is the recording's first picture.
    if (capture && b->frame) capture_frame(capture, b->frame, b->frame_w, b->frame_h, os_now_ns());
}

bool browser_frame(const Browser *b, u64 *serial, const u8 **pixels, u32 *width, u32 *height) {
    *serial = b->frame_serial;
    *pixels = b->frame;
    *width = b->frame_w, *height = b->frame_h;
    return b->frame != NULL;
}

bool browser_pointer(const Browser *b, f32 *x, f32 *y, u64 *ago_ms) {
    if (!b->pointer) return false;
    *x = b->pointer_x, *y = b->pointer_y;
    *ago_ms = (os_now_ns() - b->pointer_ns) / 1000000;
    return true;
}

u64 browser_changes(const Browser *b) {
    return b->changes + b->frame_serial;
}

void browser_take_over(Browser *b, bool on) {
    if (b->taken_over == on || (on && !current(b))) return;
    b->taken_over = on;
    b->held_buttons = 0;
    b->used_ns = os_now_ns();
    b->changes++;
    // What the page became under the person's hands is not what a call under way began with.
    BrowserOp *op = b->ops;
    if (!on && op && op->started && !op->done && op->tick) op->at_ns = os_now_ns();
}

bool browser_taken_over(const Browser *b) {
    return b->taken_over;
}

void browser_mouse(Browser *b, BrowserMouse what, f32 x, f32 y, u32 clicks, u32 mods) {
    Page *p = current(b);
    if (!b->taken_over || !p) return;
    b->used_ns = os_now_ns();
    if (what == BROWSER_MOUSE_DOWN) b->held_buttons = 1;
    if (what == BROWSER_MOUSE_UP) b->held_buttons = 0;
    const char *type = what == BROWSER_MOUSE_MOVE   ? "mouseMoved"
                       : what == BROWSER_MOUSE_DOWN ? "mousePressed"
                                                    : "mouseReleased";
    const char *button = what == BROWSER_MOUSE_MOVE && !b->held_buttons ? "none" : "left";
    b->input_await =
        send(b, p->session, "Input.dispatchMouseEvent",
             mouse_params(b, type, x, y, button, (int)b->held_buttons, (int)MIN(clicks, 3), mods));
}

void browser_wheel(Browser *b, f32 x, f32 y, f32 dx, f32 dy) {
    Page *p = current(b);
    if (!b->taken_over || !p) return;
    b->used_ns = os_now_ns();
    JsonWriter w = params_begin(b);
    put_str(&w, "type", S("mouseWheel"));
    put_num(&w, "x", x);
    put_num(&w, "y", y);
    put_num(&w, "deltaX", dx);
    put_num(&w, "deltaY", dy);
    b->input_await = send(b, p->session, "Input.dispatchMouseEvent", params_end(b, &w));
}

void browser_key(Browser *b, u32 key, u32 mods, bool down) {
    Page *p = current(b);
    char storage[32];
    KeyNames names;
    if (!b->taken_over || !p || !key_names(key, mods, &names, storage)) return;
    b->used_ns = os_now_ns();
    if (p->dialog) {
        // A dialog is answered by the two keys that answer one.
        if (!down || (key != KEY_ENTER && key != KEY_ESCAPE)) return;
        JsonWriter w = params_begin(b);
        put_bool(&w, "accept", key == KEY_ENTER);
        send(b, p->session, "Page.handleJavaScriptDialog", params_end(b, &w));
        return;
    }
    b->input_await = send(b, p->session, "Input.dispatchKeyEvent", key_params(b, key, mods, down));
}

void browser_text(Browser *b, Str text) {
    Page *p = current(b);
    if (!b->taken_over || !p || p->dialog || !text.len || !utf8_valid(text)) return;
    b->used_ns = os_now_ns();
    JsonWriter w = params_begin(b);
    put_str(&w, "text", text);
    b->input_await = send(b, p->session, "Input.insertText", params_end(b, &w));
}
