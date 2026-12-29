// A scripted browser for the tests: it speaks the DevTools Protocol on descriptors 3 and 4, as
// a browser started with --remote-debugging-pipe does, and plays the site described by the
// JSON file named by WYE_FAKE_BROWSER_SCENARIO (tests/data/browser/NAME.json):
//
//   { "screencast": true,              pictures are sent as pages change (else only when asked)
//     "refuse": true,                  the first request is refused: not a browser to drive
//     "pages": { "http://shop.test/": {
//         "title": "Shop", "text": "words in the page", "height": 2400,
//         "ip": "10.0.0.7",            the address it answers from
//         "status": 404,
//         "redirect": "http://shop.test/b",
//         "requests": ["http://cdn.test/a.js"],      what it asks for while it loads
//         "console": [{"type": "error", "text": "boom"}],
//         "eval": {"1+1": 2},          what a script gives, by its text
//         "timer": {"ms": 200, "do": ACTION},
//         "nodes": [ {"id": 1, "role": "button", "name": "Buy", "click": ACTION,
//                     "value": "", "password": true, "autocomplete": "cc-number",
//                     "options": ["A", "B"], "file": true, "submit": ACTION,
//                     "hidden": true, "checked": false, "level": 1, "url": "/x",
//                     "children": [...]} ] } } }
//
// ACTION is one of {"goto": URL}, {"dialog": {"type": "confirm", "message": "Sure?",
// "accept": ACTION}}, {"download": {"name": "a.pdf", "size": 1200}}, {"popup": URL},
// {"chooser": true}, {"console": "text"}, {"check": ID}, {"close": true}, {"exit": true}.
//
// A node's place in the page is its order: 20 points from the left, 40 points apart, 200 by 30.
#include "base/arena.h"
#include "base/array.h"
#include "base/base64.h"
#include "base/json.h"
#include "base/str.h"
#include "platform/os.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { TARGETS = 16, HISTORY = 32, NODES = 512 };

typedef struct Node {
    const JsonValue *v;
    int id, parent, order; // order: among the nodes that have a place
    char value[256];
    bool checked, has_checked;
} Node;

typedef struct Target {
    bool used, attached, running, fetch, casting;
    char id[32], session[32];
    char url[1024];
    const JsonValue *page;
    int doc; // documents shown: backend ids are doc * 1000 + a node's id
    Node nodes[NODES];
    int node_count, focus;
    char history[HISTORY][1024];
    int history_len, history_at;
    f64 scroll_y;
    // A navigation under way: paused at its document or at one of its requests.
    bool navigating, history_move;
    u32 navigate_id; // the Page.navigate to answer; 0: a page's own navigation
    u32 input_id;    // the key or click that began a navigation, answered when it ends
    char pending_url[1024];
    int pending_request; // -1: the document; else the index in "requests"
    char paused[32];
    bool dialog;
    const JsonValue *dialog_accept;
    u64 timer_ns;
    const JsonValue *timer_do;
    int cast_session;
} Target;

static Arena *g_arena;
static const JsonValue *g_scenario;
static Target g_targets[TARGETS];
static int g_next_target, g_next_request, g_next_download;
static char g_download_dir[1024];
static bool g_discover, g_auto;
static ByteBuf g_out;

// --- sending -----------------------------------------------------------------------------------

static void flush(void) {
    usize at = 0;
    while (at < g_out.len) {
        ssize_t n = write(4, g_out.items + at, g_out.len - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) exit(0);
        at += (usize)n;
    }
    array_clear(&g_out);
}

static JsonWriter begin(const char *session) {
    JsonWriter w = json_writer(&g_out);
    json_begin_object(&w);
    if (session && session[0]) {
        json_key(&w, "sessionId");
        json_write_str(&w, str_from_cstr(session));
    }
    return w;
}

static void end(JsonWriter *w) {
    json_end_object(w);
    array_push(&g_out, 0);
    flush();
}

static JsonWriter event(const char *session, const char *method) {
    JsonWriter w = begin(session);
    json_key(&w, "method");
    json_write_str(&w, str_from_cstr(method));
    json_key(&w, "params");
    json_begin_object(&w);
    return w;
}

static void event_end(JsonWriter *w) {
    json_end_object(w);
    end(w);
}

static JsonWriter answer(const char *session, u32 id) {
    JsonWriter w = begin(session);
    json_key(&w, "id");
    json_write_int(&w, id);
    json_key(&w, "result");
    json_begin_object(&w);
    return w;
}

static void answer_empty(const char *session, u32 id) {
    JsonWriter w = answer(session, id);
    event_end(&w);
}

static void answer_error(const char *session, u32 id, const char *message) {
    JsonWriter w = begin(session);
    json_key(&w, "id");
    json_write_int(&w, id);
    json_key(&w, "error");
    json_begin_object(&w);
    json_key(&w, "code");
    json_write_int(&w, -32000);
    json_key(&w, "message");
    json_write_str(&w, str_from_cstr(message));
    json_end_object(&w);
    end(&w);
}

static void kv(JsonWriter *w, const char *key, const char *value) {
    json_key(w, key);
    json_write_str(w, str_from_cstr(value));
}

// --- a picture ---------------------------------------------------------------------------------

static u32 crc32_of(const u8 *data, usize len, u32 crc) {
    crc = ~crc;
    for (usize i = 0; i < len; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

static void be32(ByteBuf *b, u32 v) {
    u8 bytes[4] = {(u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v};
    array_append(b, bytes, 4);
}

static void chunk(ByteBuf *png, const char *type, const u8 *data, usize len) {
    be32(png, (u32)len);
    usize from = png->len;
    array_append(png, (const u8 *)type, 4);
    if (len) array_append(png, data, len);
    be32(png, crc32_of(png->items + from, png->len - from, 0));
}

// A PNG of the size asked for: one bit a pixel, striped, stored without compression.
static Str picture(Arena *arena, u32 width, u32 height) {
    width = CLAMP(width, 1, 4000), height = CLAMP(height, 1, 16000);
    ByteBuf png = {0}, raw = {0}, z = {0};
    array_append(&png, (const u8 *)"\x89PNG\r\n\x1a\n", 8);
    u8 head[13] = {(u8)(width >> 24),
                   (u8)(width >> 16),
                   (u8)(width >> 8),
                   (u8)width,
                   (u8)(height >> 24),
                   (u8)(height >> 16),
                   (u8)(height >> 8),
                   (u8)height,
                   1,
                   0,
                   0,
                   0,
                   0};
    chunk(&png, "IHDR", head, 13);
    usize row = (width + 7) / 8;
    for (u32 y = 0; y < height; y++) {
        array_push(&raw, 0);
        for (usize x = 0; x < row; x++) array_push(&raw, (u8)(y / 8 % 2 ? 0xFF : 0xF0));
    }
    array_push(&z, 0x78);
    array_push(&z, 0x01);
    u32 a = 1, b = 0;
    for (usize i = 0; i < raw.len; i++) {
        a = (a + raw.items[i]) % 65521;
        b = (b + a) % 65521;
    }
    for (usize at = 0; at < raw.len || at == 0;) {
        usize n = MIN(raw.len - at, (usize)65535);
        u8 block[5] = {(u8)(at + n >= raw.len), (u8)n, (u8)(n >> 8), (u8)~n, (u8)(~n >> 8)};
        array_append(&z, block, 5);
        array_append(&z, raw.items + at, n);
        at += n;
        if (!n) break;
    }
    be32(&z, b << 16 | a);
    chunk(&png, "IDAT", z.items, z.len);
    chunk(&png, "IEND", NULL, 0);
    Str out = base64_encode(arena, (Str){(const char *)png.items, png.len});
    array_free(&png);
    array_free(&raw);
    array_free(&z);
    return out;
}

// --- pages -------------------------------------------------------------------------------------

static Target *by_session(Str session) {
    for (int i = 0; i < TARGETS; i++)
        if (g_targets[i].used && str_eq(str_from_cstr(g_targets[i].session), session))
            return &g_targets[i];
    return NULL;
}

static Target *by_id(Str id) {
    for (int i = 0; i < TARGETS; i++)
        if (g_targets[i].used && str_eq(str_from_cstr(g_targets[i].id), id)) return &g_targets[i];
    return NULL;
}

static const JsonValue *page_at(const char *url) {
    return json_get(json_get(g_scenario, "pages"), url);
}

static void add_nodes(Target *t, const JsonValue *list, int parent, int *order) {
    for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count; i++) {
        if (t->node_count == NODES) return;
        const JsonValue *v = list->items[i];
        int index = t->node_count++;
        Node *n = &t->nodes[index];
        *n = (Node){.v = v, .id = (int)json_int(json_get(v, "id"), 900 + index), .parent = parent};
        n->order = json_bool(json_get(v, "hidden"), false) ? -1 : (*order)++;
        snprintf(n->value, sizeof n->value, "%.*s", STR_ARG(json_str(json_get(v, "value"), S(""))));
        const JsonValue *checked = json_get(v, "checked");
        n->has_checked = checked != NULL;
        n->checked = json_bool(checked, false);
        add_nodes(t, json_get(v, "children"), index, order);
    }
}

static void show_document(Target *t, const char *url) {
    snprintf(t->url, sizeof t->url, "%s", url);
    t->page = page_at(url);
    t->doc++;
    t->node_count = 0;
    t->focus = -1;
    t->scroll_y = 0;
    t->dialog = false;
    int order = 0;
    add_nodes(t, json_get(t->page, "nodes"), -1, &order);
    const JsonValue *timer = json_get(t->page, "timer");
    t->timer_do = json_get(timer, "do");
    t->timer_ns = timer ? os_now_ns() + (u64)json_int(json_get(timer, "ms"), 0) * 1000000 : 0;
}

static Node *node_by_backend(Target *t, i64 backend) {
    for (int i = 0; i < t->node_count; i++)
        if (t->doc * 1000 + t->nodes[i].id == backend) return &t->nodes[i];
    return NULL;
}

static void target_info(JsonWriter *w, const Target *t) {
    json_key(w, "targetInfo");
    json_begin_object(w);
    kv(w, "targetId", t->id);
    kv(w, "type", "page");
    json_key(w, "title");
    json_write_str(w, json_str(json_get(t->page, "title"), str_from_cstr(t->url)));
    kv(w, "url", t->url);
    json_key(w, "attached");
    json_write_bool(w, t->attached);
    json_key(w, "canAccessOpener");
    json_write_bool(w, false);
    json_end_object(w);
}

static void attach(Target *t) {
    if (t->attached || !g_auto) return;
    t->attached = true;
    JsonWriter w = event("", "Target.attachedToTarget");
    kv(&w, "sessionId", t->session);
    target_info(&w, t);
    json_key(&w, "waitingForDebugger");
    json_write_bool(&w, true);
    event_end(&w);
}

static Target *new_target(const char *url) {
    for (int i = 0; i < TARGETS; i++) {
        Target *t = &g_targets[i];
        if (t->used) continue;
        *t = (Target){.used = true, .pending_request = -1};
        snprintf(t->id, sizeof t->id, "T%d", ++g_next_target);
        snprintf(t->session, sizeof t->session, "S%d", g_next_target);
        show_document(t, url);
        snprintf(t->history[0], sizeof t->history[0], "%s", url);
        t->history_len = 1;
        if (g_discover) {
            JsonWriter w = event("", "Target.targetCreated");
            target_info(&w, t);
            event_end(&w);
        }
        attach(t);
        return t;
    }
    return NULL;
}

static void close_target(Target *t) {
    JsonWriter w = event("", "Target.detachedFromTarget");
    kv(&w, "sessionId", t->session);
    kv(&w, "targetId", t->id);
    event_end(&w);
    w = event("", "Target.targetDestroyed");
    kv(&w, "targetId", t->id);
    event_end(&w);
    t->used = false;
}

static void send_frame(Target *t) {
    if (!t->casting) return;
    ArenaMark scratch = scratch_begin(NULL);
    JsonWriter w = event(t->session, "Page.screencastFrame");
    json_key(&w, "data");
    json_write_str(&w, picture(scratch.arena, 320, 200));
    json_key(&w, "metadata");
    json_begin_object(&w);
    json_end_object(&w);
    json_key(&w, "sessionId");
    json_write_int(&w, ++t->cast_session);
    event_end(&w);
    scratch_end(scratch);
}

// --- navigation ------------------------------------------------------------------------------

static void pause_request(Target *t, const char *url, const char *type) {
    snprintf(t->paused, sizeof t->paused, "R%d", ++g_next_request);
    JsonWriter w = event(t->session, "Fetch.requestPaused");
    kv(&w, "requestId", t->paused);
    json_key(&w, "request");
    json_begin_object(&w);
    kv(&w, "url", url);
    kv(&w, "method", "GET");
    json_end_object(&w);
    kv(&w, "frameId", t->id);
    kv(&w, "resourceType", type);
    event_end(&w);
}

static void navigate_step(Target *t);

static void navigate_begin(Target *t, const char *url, u32 id, bool history_move) {
    t->navigating = true;
    t->navigate_id = id;
    t->history_move = history_move;
    t->pending_request = -1;
    snprintf(t->pending_url, sizeof t->pending_url, "%s", url);
    // What is not on the web asks for nothing.
    if (!strncmp(url, "about:", 6) || !t->fetch) {
        navigate_step(t);
        return;
    }
    pause_request(t, url, "Document");
}

// A key or a click is answered after what it did, so that whoever waits for the answer has
// seen all of it: when it began a navigation, which waits for its requests to be let through,
// after that navigation.
static void input_answer(Target *t, u32 id) {
    if (t->navigating && !t->input_id)
        t->input_id = id;
    else
        answer_empty(t->session, id);
}

static void input_navigated(Target *t) {
    if (t->input_id) answer_empty(t->session, t->input_id);
    t->input_id = 0;
}

static void navigate_fail(Target *t, const char *error) {
    t->navigating = false;
    input_navigated(t);
    if (t->navigate_id) {
        JsonWriter w = answer(t->session, t->navigate_id);
        kv(&w, "frameId", t->id);
        kv(&w, "errorText", error);
        event_end(&w);
    }
    t->navigate_id = 0;
}

static void console_event(Target *t, const char *type, Str text) {
    JsonWriter w = event(t->session, "Runtime.consoleAPICalled");
    kv(&w, "type", type);
    json_key(&w, "args");
    json_begin_array(&w);
    json_begin_object(&w);
    kv(&w, "type", "string");
    json_key(&w, "value");
    json_write_str(&w, text);
    json_end_object(&w);
    json_end_array(&w);
    event_end(&w);
}

// The paused request was let through: the next thing the navigation does.
static void navigate_step(Target *t) {
    const JsonValue *page = page_at(t->pending_url);
    if (t->pending_request < 0) {
        Str redirect = json_str(json_get(page, "redirect"), S(""));
        if (redirect.len && t->fetch) {
            snprintf(t->pending_url, sizeof t->pending_url, "%.*s", STR_ARG(redirect));
            pause_request(t, t->pending_url, "Document");
            return;
        }
        if (!page && strncmp(t->pending_url, "about:", 6)) {
            navigate_fail(t, "net::ERR_NAME_NOT_RESOLVED");
            return;
        }
        // The document: the page is this one from here on.
        if (!t->history_move) {
            t->history_at = MIN(t->history_at + 1, HISTORY - 1);
            snprintf(t->history[t->history_at], sizeof t->history[0], "%s", t->pending_url);
            t->history_len = t->history_at + 1;
        }
        JsonWriter w = event(t->session, "Page.frameStartedLoading");
        kv(&w, "frameId", t->id);
        event_end(&w);
        show_document(t, t->pending_url);
        char loaded[24];
        snprintf(loaded, sizeof loaded, "N%d", ++g_next_request);
        w = event(t->session, "Network.requestWillBeSent");
        kv(&w, "requestId", loaded);
        json_key(&w, "request");
        json_begin_object(&w);
        kv(&w, "url", t->url);
        json_end_object(&w);
        event_end(&w);
        w = event(t->session, "Network.responseReceived");
        kv(&w, "requestId", loaded);
        kv(&w, "type", "Document");
        kv(&w, "frameId", t->id);
        json_key(&w, "response");
        json_begin_object(&w);
        kv(&w, "url", t->url);
        json_key(&w, "status");
        json_write_int(&w, json_int(json_get(page, "status"), 200));
        json_key(&w, "remoteIPAddress");
        json_write_str(&w, json_str(json_get(page, "ip"), S("93.184.216.34")));
        json_end_object(&w);
        event_end(&w);
        w = event(t->session, "Page.frameNavigated");
        json_key(&w, "frame");
        json_begin_object(&w);
        kv(&w, "id", t->id);
        kv(&w, "url", t->url);
        json_end_object(&w);
        kv(&w, "type", "Navigation");
        event_end(&w);
        if (t->navigate_id) {
            w = answer(t->session, t->navigate_id);
            kv(&w, "frameId", t->id);
            kv(&w, "loaderId", "L1");
            event_end(&w);
            t->navigate_id = 0;
        }
        if (g_discover) {
            w = event("", "Target.targetInfoChanged");
            target_info(&w, t);
            event_end(&w);
        }
    }
    // Then what the page asks for, one request at a time.
    const JsonValue *requests = json_get(t->page, "requests");
    t->pending_request++;
    if (t->fetch && requests && requests->type == JSON_ARRAY &&
        (u32)t->pending_request < requests->item_count) {
        Str url = json_str(requests->items[t->pending_request], S(""));
        pause_request(t, str_cstr(g_arena, url), "Script");
        return;
    }
    t->navigating = false;
    const JsonValue *console = json_get(t->page, "console");
    for (u32 i = 0; console && console->type == JSON_ARRAY && i < console->item_count; i++)
        console_event(t, str_cstr(g_arena, json_str(json_get(console->items[i], "type"), S("log"))),
                      json_str(json_get(console->items[i], "text"), S("")));
    // A page that says it never finishes loading fires no load event.
    if (!json_bool(json_get(t->page, "never_loads"), false)) {
        JsonWriter w = event(t->session, "Page.loadEventFired");
        json_key(&w, "timestamp");
        json_write_int(&w, 1);
        event_end(&w);
        w = event(t->session, "Page.frameStoppedLoading");
        kv(&w, "frameId", t->id);
        event_end(&w);
    }
    send_frame(t);
    input_navigated(t);
}

static void request_answered(Target *t, bool go) {
    if (!t->navigating || !t->paused[0]) return;
    t->paused[0] = 0;
    if (t->pending_request < 0) {
        if (go)
            navigate_step(t);
        else
            navigate_fail(t, "net::ERR_BLOCKED_BY_CLIENT");
        return;
    }
    if (!go) {
        JsonWriter w = event(t->session, "Network.loadingFailed");
        char refused[24];
        snprintf(refused, sizeof refused, "N%d", ++g_next_request);
        kv(&w, "requestId", refused);
        kv(&w, "errorText", "net::ERR_BLOCKED_BY_CLIENT");
        event_end(&w);
    }
    navigate_step(t);
}

// --- what a page does --------------------------------------------------------------------------

static void act(Target *t, const JsonValue *action) {
    if (!action || action->type != JSON_OBJECT) return;
    const JsonValue *v;
    if ((v = json_get(action, "console"))) console_event(t, "log", json_str(v, S("")));
    if ((v = json_get(action, "check"))) {
        for (int i = 0; i < t->node_count; i++)
            if (t->nodes[i].id == json_int(v, -1)) t->nodes[i].checked = !t->nodes[i].checked;
    }
    if (json_get(action, "chooser")) {
        JsonWriter w = event(t->session, "Page.fileChooserOpened");
        kv(&w, "frameId", t->id);
        kv(&w, "mode", "selectSingle");
        event_end(&w);
    }
    if ((v = json_get(action, "dialog"))) {
        t->dialog = true;
        t->dialog_accept = json_get(v, "accept");
        JsonWriter w = event(t->session, "Page.javascriptDialogOpening");
        kv(&w, "url", t->url);
        kv(&w, "frameId", t->id);
        json_key(&w, "message");
        json_write_str(&w, json_str(json_get(v, "message"), S("")));
        json_key(&w, "type");
        json_write_str(&w, json_str(json_get(v, "type"), S("alert")));
        json_key(&w, "hasBrowserHandler");
        json_write_bool(&w, false);
        event_end(&w);
    }
    if ((v = json_get(action, "download"))) {
        char guid[40], path[1200];
        snprintf(guid, sizeof guid, "d0wn-%d", ++g_next_download);
        i64 size = json_int(json_get(v, "size"), 10);
        JsonWriter w = event("", "Browser.downloadWillBegin");
        kv(&w, "frameId", t->id);
        kv(&w, "guid", guid);
        json_key(&w, "url");
        json_write_str(&w, json_str(json_get(v, "url"), str_from_cstr(t->url)));
        json_key(&w, "suggestedFilename");
        json_write_str(&w, json_str(json_get(v, "name"), S("file.bin")));
        event_end(&w);
        bool large = size > 100 * 1024 * 1024;
        if (!large && g_download_dir[0]) {
            snprintf(path, sizeof path, "%s/%s", g_download_dir, guid);
            char *bytes = calloc(1, (usize)size + 1);
            memset(bytes, 'd', (usize)size);
            os_write_file(path, (Str){bytes, (usize)size});
            free(bytes);
        }
        w = event("", "Browser.downloadProgress");
        kv(&w, "guid", guid);
        json_key(&w, "totalBytes");
        json_write_int(&w, size);
        json_key(&w, "receivedBytes");
        json_write_int(&w, large ? 1024 : size);
        kv(&w, "state", large ? "inProgress" : "completed");
        event_end(&w);
    }
    if ((v = json_get(action, "popup"))) {
        Target *opened = new_target("about:blank");
        if (opened) navigate_begin(opened, str_cstr(g_arena, json_str(v, S(""))), 0, false);
    }
    if ((v = json_get(action, "goto")))
        navigate_begin(t, str_cstr(g_arena, json_str(v, S(""))), 0, false);
    if (json_get(action, "close")) close_target(t);
    if (json_get(action, "exit")) exit(0);
    send_frame(t);
}

// --- the tree --------------------------------------------------------------------------------

static void ax_value(JsonWriter *w, const char *key, const char *type, Str value) {
    json_key(w, key);
    json_begin_object(w);
    kv(w, "type", type);
    json_key(w, "value");
    json_write_str(w, value);
    json_end_object(w);
}

static void ax_property(JsonWriter *w, const char *name, const JsonValue *value) {
    json_begin_object(w);
    kv(w, "name", name);
    json_key(w, "value");
    json_begin_object(w);
    kv(w, "type", "token");
    json_key(w, "value");
    json_write_value(w, value);
    json_end_object(w);
    json_end_object(w);
}

static void ax_tree(Target *t, u32 id) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    JsonWriter w = answer(t->session, id);
    json_key(&w, "nodes");
    json_begin_array(&w);
    json_begin_object(&w);
    kv(&w, "nodeId", "root");
    json_key(&w, "ignored");
    json_write_bool(&w, false);
    ax_value(&w, "role", "internalRole", S("RootWebArea"));
    ax_value(&w, "name", "computedString", json_str(json_get(t->page, "title"), S("")));
    json_key(&w, "childIds");
    json_begin_array(&w);
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].parent < 0) json_write_str(&w, str_fmt(a, "n%d", i));
    json_end_array(&w);
    json_key(&w, "backendDOMNodeId");
    json_write_int(&w, t->doc * 1000);
    json_end_object(&w);
    for (int i = 0; i < t->node_count; i++) {
        const Node *n = &t->nodes[i];
        Str role = json_str(json_get(n->v, "role"), S("generic"));
        if (str_eq(role, S("text"))) role = S("StaticText");
        json_begin_object(&w);
        json_key(&w, "nodeId");
        json_write_str(&w, str_fmt(a, "n%d", i));
        json_key(&w, "ignored");
        json_write_bool(&w, json_bool(json_get(n->v, "ignored"), false));
        ax_value(&w, "role", "role", role);
        ax_value(&w, "name", "computedString", json_str(json_get(n->v, "name"), S("")));
        if (json_get(n->v, "value") || n->value[0]) {
            // As a browser does, a password is given as dots: never as what it is.
            bool password = json_bool(json_get(n->v, "password"), false);
            ax_value(&w, "value", "string",
                     password && !json_bool(json_get(n->v, "leaks"), false)
                         ? S("\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2")
                         : str_from_cstr(n->value));
        }
        json_key(&w, "properties");
        json_begin_array(&w);
        static const char *const k_copied[] = {"level",    "url",      "disabled",
                                               "expanded", "required", "selected"};
        for (usize k = 0; k < ARRAY_LEN(k_copied); k++)
            if (json_get(n->v, k_copied[k]))
                ax_property(&w, k_copied[k], json_get(n->v, k_copied[k]));
        if (n->has_checked) {
            JsonValue state = {.type = JSON_STRING, .string = n->checked ? S("true") : S("false")};
            ax_property(&w, "checked", &state);
        }
        if (t->focus == i) {
            JsonValue yes = {.type = JSON_BOOL, .boolean = true};
            ax_property(&w, "focused", &yes);
        }
        json_end_array(&w);
        kv(&w, "parentId", n->parent < 0 ? "root" : str_cstr(a, str_fmt(a, "n%d", n->parent)));
        json_key(&w, "childIds");
        json_begin_array(&w);
        for (int k = 0; k < t->node_count; k++)
            if (t->nodes[k].parent == i) json_write_str(&w, str_fmt(a, "n%d", k));
        json_end_array(&w);
        json_key(&w, "backendDOMNodeId");
        json_write_int(&w, t->doc * 1000 + n->id);
        json_end_object(&w);
    }
    json_end_array(&w);
    event_end(&w);
    scratch_end(scratch);
}

static void dom_document(Target *t, u32 id) {
    JsonWriter w = answer(t->session, id);
    json_key(&w, "root");
    json_begin_object(&w);
    kv(&w, "nodeName", "#document");
    json_key(&w, "backendNodeId");
    json_write_int(&w, t->doc * 1000);
    json_key(&w, "children");
    json_begin_array(&w);
    for (int i = 0; i < t->node_count; i++) {
        const Node *n = &t->nodes[i];
        bool password = json_bool(json_get(n->v, "password"), false);
        Str autocomplete = json_str(json_get(n->v, "autocomplete"), S(""));
        if (!password && !autocomplete.len) continue;
        json_begin_object(&w);
        kv(&w, "nodeName", "INPUT");
        json_key(&w, "backendNodeId");
        json_write_int(&w, t->doc * 1000 + n->id);
        json_key(&w, "attributes");
        json_begin_array(&w);
        if (password) {
            json_write_str(&w, S("type"));
            json_write_str(&w, S("password"));
        }
        if (autocomplete.len) {
            json_write_str(&w, S("autocomplete"));
            json_write_str(&w, autocomplete);
        }
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    event_end(&w);
}

static Node *node_at(Target *t, f64 x, f64 y) {
    for (int i = 0; i < t->node_count; i++) {
        Node *n = &t->nodes[i];
        f64 top = 40.0 * n->order - t->scroll_y;
        if (n->order >= 0 && x >= 20 && x <= 220 && y >= top && y <= top + 30) return n;
    }
    return NULL;
}

// --- requests ----------------------------------------------------------------------------------

static bool page_has_text(Target *t, Str text) {
    if (str_find(json_str(json_get(t->page, "text"), S("")), text) != STR_NPOS) return true;
    for (int i = 0; i < t->node_count; i++)
        if (str_find(json_str(json_get(t->nodes[i].v, "name"), S("")), text) != STR_NPOS)
            return true;
    return false;
}

static void evaluate(Target *t, u32 id, Str expression) {
    static const char k_includes[] = "(document.body?document.body.innerText:'').includes(";
    JsonWriter w = answer(t->session, id);
    const JsonValue *value = NULL;
    const JsonValue *known = json_get(t->page, "eval");
    for (u32 i = 0; known && known->type == JSON_OBJECT && i < known->member_count; i++)
        if (str_eq(known->members[i].key, expression)) value = known->members[i].value;
    if (str_starts_with(expression, S(k_includes))) {
        Str quoted = str_sub(expression, strlen(k_includes), expression.len - 1);
        const JsonValue *text = json_parse(g_arena, str_dup(g_arena, quoted), NULL);
        json_key(&w, "result");
        json_begin_object(&w);
        kv(&w, "type", "boolean");
        json_key(&w, "value");
        json_write_bool(&w, text && page_has_text(t, json_str(text, S("\x01"))));
        json_end_object(&w);
    } else if (value) {
        json_key(&w, "result");
        json_begin_object(&w);
        kv(&w, "type", "object");
        json_key(&w, "value");
        json_write_value(&w, value);
        json_end_object(&w);
    } else if (str_eq(expression, S("undefined"))) {
        json_key(&w, "result");
        json_begin_object(&w);
        kv(&w, "type", "undefined");
        json_end_object(&w);
    } else {
        json_key(&w, "result");
        json_begin_object(&w);
        kv(&w, "type", "object");
        json_end_object(&w);
        json_key(&w, "exceptionDetails");
        json_begin_object(&w);
        kv(&w, "text", "Uncaught");
        json_key(&w, "exception");
        json_begin_object(&w);
        kv(&w, "description", "ReferenceError: that is not defined in this page");
        json_end_object(&w);
        json_end_object(&w);
    }
    event_end(&w);
}

static void call_function(Target *t, u32 id, const JsonValue *params) {
    Str object = json_str(json_get(params, "objectId"), S(""));
    Str function = json_str(json_get(params, "functionDeclaration"), S(""));
    Node *n = str_starts_with(object, S("obj-")) ? node_by_backend(t, atoll(object.ptr + 4)) : NULL;
    const char *said = "no";
    if (n && str_find(function, S("this.options")) != STR_NPOS) {
        Str wanted = json_str(json_get(json_get(params, "arguments")->items[0], "value"), S(""));
        const JsonValue *options = json_get(n->v, "options");
        Str all = S("none:");
        if (options) said = NULL;
        for (u32 i = 0; options && options->type == JSON_ARRAY && i < options->item_count; i++) {
            Str option = json_str(options->items[i], S(""));
            all = str_fmt(g_arena, "%.*s%s%.*s", STR_ARG(all), i ? " | " : "", STR_ARG(option));
            if (!str_eq(option, wanted)) continue;
            snprintf(n->value, sizeof n->value, "%.*s", STR_ARG(option));
            said = "ok";
        }
        if (!said) said = str_cstr(g_arena, all);
    } else if (n) {
        Str role = json_str(json_get(n->v, "role"), S(""));
        bool field = str_eq(role, S("textbox")) || str_eq(role, S("searchbox"));
        if (field) {
            said = "ok";
            t->focus = (int)(n - t->nodes);
            n->value[0] = 0; // what is typed next replaces what was selected
        }
    }
    JsonWriter w = answer(t->session, id);
    json_key(&w, "result");
    json_begin_object(&w);
    kv(&w, "type", "string");
    kv(&w, "value", said);
    json_end_object(&w);
    event_end(&w);
}

static void on_page_request(Target *t, u32 id, Str method, const JsonValue *params) {
    const char *s = t->session;
    i64 backend = json_int(json_get(params, "backendNodeId"), -1);
    Node *n = backend >= 0 ? node_by_backend(t, backend) : NULL;
    // A page with a dialog open answers nothing but the dialog's own answer.
    if (t->dialog && !str_eq(method, S("Page.handleJavaScriptDialog")) &&
        (str_starts_with(method, S("Runtime.")) || str_starts_with(method, S("Input.")) ||
         str_starts_with(method, S("DOM.")) || str_starts_with(method, S("Accessibility."))))
        return;
    if (str_eq(method, S("Fetch.enable"))) {
        t->fetch = true;
        answer_empty(s, id);
    } else if (str_eq(method, S("Fetch.continueRequest")) ||
               str_eq(method, S("Fetch.failRequest"))) {
        bool known =
            str_eq(json_str(json_get(params, "requestId"), S("")), str_from_cstr(t->paused));
        if (!known) {
            answer_error(s, id, "Invalid InterceptionId.");
            return;
        }
        answer_empty(s, id);
        request_answered(t, str_eq(method, S("Fetch.continueRequest")));
    } else if (str_eq(method, S("Runtime.runIfWaitingForDebugger"))) {
        t->running = true;
        answer_empty(s, id);
    } else if (str_eq(method, S("Page.getFrameTree"))) {
        JsonWriter w = answer(s, id);
        json_key(&w, "frameTree");
        json_begin_object(&w);
        json_key(&w, "frame");
        json_begin_object(&w);
        kv(&w, "id", t->id);
        kv(&w, "url", t->url);
        json_end_object(&w);
        json_end_object(&w);
        event_end(&w);
    } else if (str_eq(method, S("Page.navigate"))) {
        navigate_begin(t, str_cstr(g_arena, json_str(json_get(params, "url"), S(""))), id, false);
    } else if (str_eq(method, S("Page.stopLoading"))) {
        answer_empty(s, id);
    } else if (str_eq(method, S("Page.getNavigationHistory"))) {
        JsonWriter w = answer(s, id);
        json_key(&w, "currentIndex");
        json_write_int(&w, t->history_at);
        json_key(&w, "entries");
        json_begin_array(&w);
        for (int i = 0; i < t->history_len; i++) {
            json_begin_object(&w);
            json_key(&w, "id");
            json_write_int(&w, i + 1);
            kv(&w, "url", t->history[i]);
            json_end_object(&w);
        }
        json_end_array(&w);
        event_end(&w);
    } else if (str_eq(method, S("Page.navigateToHistoryEntry"))) {
        i64 entry = json_int(json_get(params, "entryId"), 0);
        if (entry < 1 || entry > t->history_len) {
            answer_error(s, id, "No entry with passed id");
            return;
        }
        answer_empty(s, id);
        t->history_at = (int)entry - 1;
        navigate_begin(t, t->history[entry - 1], 0, true);
    } else if (str_eq(method, S("Page.startScreencast"))) {
        t->casting = json_bool(json_get(g_scenario, "screencast"), false);
        answer_empty(s, id);
        send_frame(t);
    } else if (str_eq(method, S("Page.stopScreencast"))) {
        t->casting = false;
        answer_empty(s, id);
    } else if (str_eq(method, S("Page.captureScreenshot"))) {
        const JsonValue *clip = json_get(params, "clip");
        f64 scale = json_num(json_get(clip, "scale"), 1);
        ArenaMark scratch = scratch_begin(NULL);
        JsonWriter w = answer(s, id);
        json_key(&w, "data");
        json_write_str(&w,
                       picture(scratch.arena, (u32)(json_num(json_get(clip, "width"), 320) * scale),
                               (u32)(json_num(json_get(clip, "height"), 200) * scale)));
        event_end(&w);
        scratch_end(scratch);
    } else if (str_eq(method, S("Page.getLayoutMetrics"))) {
        JsonWriter w = answer(s, id);
        json_key(&w, "cssVisualViewport");
        json_begin_object(&w);
        json_key(&w, "pageX");
        json_write_int(&w, 0);
        json_key(&w, "pageY");
        json_write_num(&w, t->scroll_y);
        json_end_object(&w);
        json_key(&w, "cssContentSize");
        json_begin_object(&w);
        json_key(&w, "width");
        json_write_int(&w, json_int(json_get(t->page, "width"), 1280));
        json_key(&w, "height");
        json_write_int(&w, json_int(json_get(t->page, "height"), 800));
        json_end_object(&w);
        event_end(&w);
    } else if (str_eq(method, S("Page.handleJavaScriptDialog"))) {
        if (!t->dialog) {
            answer_error(s, id, "No dialog is showing");
            return;
        }
        bool accept = json_bool(json_get(params, "accept"), false);
        t->dialog = false;
        answer_empty(s, id);
        JsonWriter w = event(s, "Page.javascriptDialogClosed");
        kv(&w, "frameId", t->id);
        json_key(&w, "result");
        json_write_bool(&w, accept);
        kv(&w, "userInput", "");
        event_end(&w);
        if (accept) act(t, t->dialog_accept);
    } else if (str_eq(method, S("Accessibility.getFullAXTree"))) {
        ax_tree(t, id);
    } else if (str_eq(method, S("DOM.getDocument"))) {
        if (json_bool(json_get(t->page, "no_document"), false))
            answer_error(s, id, "Document is not available");
        else
            dom_document(t, id);
    } else if (str_eq(method, S("DOM.scrollIntoViewIfNeeded")) || str_eq(method, S("DOM.focus"))) {
        if (!n) {
            answer_error(s, id, "No node with given id found");
            return;
        }
        if (str_eq(method, S("DOM.focus"))) t->focus = (int)(n - t->nodes);
        if (n->order >= 0 && 40.0 * n->order - t->scroll_y > 760)
            t->scroll_y = 40.0 * n->order - 400;
        answer_empty(s, id);
    } else if (str_eq(method, S("DOM.getContentQuads"))) {
        if (!n) {
            answer_error(s, id, "No node with given id found");
            return;
        }
        JsonWriter w = answer(s, id);
        json_key(&w, "quads");
        json_begin_array(&w);
        if (n->order >= 0) {
            f64 top = 40.0 * n->order - t->scroll_y;
            f64 quad[8] = {20, top, 220, top, 220, top + 30, 20, top + 30};
            json_begin_array(&w);
            for (int i = 0; i < 8; i++) json_write_num(&w, quad[i]);
            json_end_array(&w);
        }
        json_end_array(&w);
        event_end(&w);
    } else if (str_eq(method, S("DOM.resolveNode"))) {
        if (!n) {
            answer_error(s, id, "No node with given id found");
            return;
        }
        char object[32];
        snprintf(object, sizeof object, "obj-%lld", (long long)backend);
        JsonWriter w = answer(s, id);
        json_key(&w, "object");
        json_begin_object(&w);
        kv(&w, "type", "object");
        kv(&w, "objectId", object);
        json_end_object(&w);
        event_end(&w);
    } else if (str_eq(method, S("DOM.setFileInputFiles"))) {
        if (!n || !json_bool(json_get(n->v, "file"), false)) {
            answer_error(s, id,
                         n ? "Node is not a file input element" : "No node with given id found");
            return;
        }
        Str path = json_str(json_get(params, "files")->items[0], S(""));
        usize slash = path.len;
        while (slash && path.ptr[slash - 1] != '/') slash--;
        FileInfo info = os_file_info(str_cstr(g_arena, path));
        snprintf(n->value, sizeof n->value, "%.*s (%llu bytes)", (int)(path.len - slash),
                 path.ptr + slash, (unsigned long long)info.size);
        answer_empty(s, id);
    } else if (str_eq(method, S("Runtime.callFunctionOn"))) {
        call_function(t, id, params);
    } else if (str_eq(method, S("Runtime.evaluate"))) {
        evaluate(t, id, json_str(json_get(params, "expression"), S("")));
    } else if (str_eq(method, S("Input.insertText"))) {
        Str text = json_str(json_get(params, "text"), S(""));
        if (t->focus >= 0) {
            Node *f = &t->nodes[t->focus];
            usize have = strlen(f->value);
            snprintf(f->value + have, sizeof f->value - have, "%.*s", STR_ARG(text));
        }
        answer_empty(s, id);
        send_frame(t);
    } else if (str_eq(method, S("Input.dispatchKeyEvent"))) {
        Str type = json_str(json_get(params, "type"), S("")),
            key = json_str(json_get(params, "key"), S(""));
        bool down = !str_eq(type, S("keyUp"));
        Node *f = t->focus >= 0 ? &t->nodes[t->focus] : NULL;
        if (down && f && str_eq(key, S("Backspace"))) f->value[0] = 0;
        if (down && f && str_eq(key, S("Enter"))) act(t, json_get(f->v, "submit"));
        if (down) {
            // A page can be asked which keys reached it.
            const JsonValue *keys = json_get(t->page, "on_key");
            act(t, json_get(keys, str_cstr(g_arena, key)));
        }
        input_answer(t, id);
    } else if (str_eq(method, S("Input.dispatchMouseEvent"))) {
        Str type = json_str(json_get(params, "type"), S(""));
        f64 x = json_num(json_get(params, "x"), 0), y = json_num(json_get(params, "y"), 0);
        if (str_eq(type, S("mouseWheel"))) {
            t->scroll_y = MAX(0, t->scroll_y + json_num(json_get(params, "deltaY"), 0));
            send_frame(t);
        } else if (str_eq(type, S("mouseReleased"))) {
            Node *hit = node_at(t, x, y);
            i64 clicks = json_int(json_get(params, "clickCount"), 1);
            if (hit && clicks == 2 && json_get(hit->v, "double")) {
                act(t, json_get(hit->v, "double"));
            } else if (hit && clicks == 1) {
                Str role = json_str(json_get(hit->v, "role"), S(""));
                if (str_eq(role, S("textbox")) || str_eq(role, S("searchbox")))
                    t->focus = (int)(hit - t->nodes);
                if (hit->has_checked && !json_get(hit->v, "click")) hit->checked = !hit->checked;
                act(t, json_get(hit->v, "click"));
            }
        }
        input_answer(t, id);
    } else {
        // Page.enable, Runtime.enable, Network.enable, the emulation, the acks and the rest.
        answer_empty(s, id);
    }
}

static void on_browser_request(u32 id, Str method, const JsonValue *params) {
    if (json_bool(json_get(g_scenario, "refuse"), false)) {
        answer_error("", id, "'Target.setAutoAttach' wasn't found");
        return;
    }
    if (str_eq(method, S("Target.setDiscoverTargets"))) {
        g_discover = true;
        answer_empty("", id);
    } else if (str_eq(method, S("Target.setAutoAttach"))) {
        g_auto = true;
        answer_empty("", id);
        for (int i = 0; i < TARGETS; i++)
            if (g_targets[i].used) attach(&g_targets[i]);
    } else if (str_eq(method, S("Browser.setDownloadBehavior"))) {
        snprintf(g_download_dir, sizeof g_download_dir, "%.*s",
                 STR_ARG(json_str(json_get(params, "downloadPath"), S(""))));
        answer_empty("", id);
    } else if (str_eq(method, S("Browser.cancelDownload"))) {
        answer_empty("", id);
        JsonWriter w = event("", "Browser.downloadProgress");
        json_key(&w, "guid");
        json_write_str(&w, json_str(json_get(params, "guid"), S("")));
        json_key(&w, "totalBytes");
        json_write_int(&w, 0);
        json_key(&w, "receivedBytes");
        json_write_int(&w, 0);
        kv(&w, "state", "canceled");
        event_end(&w);
    } else if (str_eq(method, S("Target.createTarget"))) {
        Target *t = new_target("about:blank");
        if (!t) {
            answer_error("", id, "Too many targets");
            return;
        }
        JsonWriter w = answer("", id);
        kv(&w, "targetId", t->id);
        event_end(&w);
    } else if (str_eq(method, S("Target.closeTarget"))) {
        Target *t = by_id(json_str(json_get(params, "targetId"), S("")));
        if (!t) {
            answer_error("", id, "No target with given id found");
            return;
        }
        JsonWriter w = answer("", id);
        json_key(&w, "success");
        json_write_bool(&w, true);
        event_end(&w);
        close_target(t);
    } else if (str_eq(method, S("Browser.close"))) {
        answer_empty("", id);
        exit(0);
    } else {
        answer_empty("", id);
    }
}

static void on_message(Str text) {
    arena_clear(g_arena);
    const JsonValue *m = json_parse(g_arena, str_dup(g_arena, text), NULL);
    if (!m || m->type != JSON_OBJECT) return;
    u32 id = (u32)json_int(json_get(m, "id"), 0);
    Str method = json_str(json_get(m, "method"), S(""));
    Str session = json_str(json_get(m, "sessionId"), S(""));
    const JsonValue *params = json_get(m, "params");
    if (!session.len) {
        on_browser_request(id, method, params);
        return;
    }
    Target *t = by_session(session);
    if (!t) {
        answer_error(str_cstr(g_arena, session), id, "Session with given id not found.");
        return;
    }
    on_page_request(t, id, method, params);
}

int main(int argc, char **argv) {
    bool pipe = false;
    for (int i = 1; i < argc; i++) {
        pipe |= !strcmp(argv[i], "--remote-debugging-pipe");
        // What Wye must never ask of a browser.
        if (!strcmp(argv[i], "--no-sandbox")) return 3;
    }
    const char *scenario = getenv("WYE_FAKE_BROWSER_SCENARIO");
    Arena *keep = arena_new(0);
    Str json = S("{}");
    if (!pipe || (scenario && scenario[0] && !os_read_file(keep, scenario, &json))) {
        fprintf(stderr, "fake_browser: needs --remote-debugging-pipe and a scenario that reads\n");
        return 2;
    }
    g_scenario = json_parse(keep, json, NULL);
    if (!g_scenario) return 2;
    g_arena = arena_new(0);
    // As a browser is started with one page.
    new_target("about:blank");
    ByteBuf in = {0};
    for (;;) {
        struct pollfd fd = {.fd = 3, .events = POLLIN};
        int ready = poll(&fd, 1, 20);
        if (ready < 0 && errno != EINTR) return 0;
        if (ready > 0) {
            u8 bytes[65536];
            ssize_t n = read(3, bytes, sizeof bytes);
            if (n == 0 || (n < 0 && errno != EINTR)) return 0;
            if (n > 0) array_append(&in, bytes, (usize)n);
            for (;;) {
                u8 *nul = in.len ? memchr(in.items, 0, in.len) : NULL;
                if (!nul) break;
                usize len = (usize)(nul - in.items);
                Str text = str_dup(keep, (Str){(const char *)in.items, len});
                memmove(in.items, nul + 1, in.len - len - 1);
                in.len -= len + 1;
                on_message(text);
            }
        }
        u64 now = os_now_ns();
        for (int i = 0; i < TARGETS; i++) {
            Target *t = &g_targets[i];
            if (!t->used || !t->timer_ns || now < t->timer_ns) continue;
            t->timer_ns = 0;
            arena_clear(g_arena);
            act(t, t->timer_do);
        }
    }
}
