// app/http_client: request files (.http, .rest) sent from the editor. The file format, the
// variables and the formatting of the answer are net/http_file; the request goes through
// net/http on a thread of its own, and the answer shows in a tab of the dock, which the
// keyboard does not move to.
#include "app/app.h"
#include "net/http.h"
#include "net/http_file.h"
#include "platform/os.h"
#include "platform/window.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BODY_FILE_MAX MB(64)
#define RESPONSE_TITLE "Response"

// One request at a time: sending another stops the one on its way.
struct HttpClient {
    HttpCall *call;
    char method[16];
    char *url;
    char label[200]; // the request's name, or its method and URL
    ByteBuf body;
    u64 start_ns, limit;
    bool truncated;
    OpenDoc *response; // the answer's document, while a tab of the dock shows it
    char env[64];      // the environment chosen for this session; "" for the setting's
    bool env_chosen;
};

static struct HttpClient *http_client_of(App *app) {
    if (!app->http_client) {
        app->http_client = calloc(1, sizeof *app->http_client);
        ASSERT(app->http_client);
    }
    return app->http_client;
}

bool http_client_is_request_file(const OpenDoc *od) {
    if (!od || !od->path || od->multi) return false;
    Str p = str_from_cstr(od->path);
    return str_ends_with(p, S(".http")) || str_ends_with(p, S(".rest"));
}

bool http_client_busy(App *app) {
    struct HttpClient *hc = http_client_of(app);
    return hc->call != NULL;
}

static void wake(void *user) {
    platform_wake();
}

static void end_call(App *app) {
    struct HttpClient *hc = http_client_of(app);
    http_free(hc->call);
    hc->call = NULL;
    array_free(&hc->body);
    free(hc->url);
    hc->url = NULL;
}

void http_client_shutdown(App *app) {
    struct HttpClient *hc = http_client_of(app);
    end_call(app);
    hc->response = NULL;
}

static const char *environment(const App *app) {
    const struct HttpClient *hc = app->http_client;
    return hc && hc->env_chosen ? hc->env : app->settings.http_client.environment;
}

// The folder of the request file, where its environment files and bodies are looked for.
static char *folder_of(Arena *arena, const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? str_cstr(arena, (Str){path, (usize)(slash - path)}) : str_cstr(arena, S("."));
}

// http-client.env.json, then http-client.private.env.json, beside the file or at the root of
// the project; the first folder that has either is the one used.
static bool read_env(App *app, Arena *arena, const char *dir, HttpFileVar *vars, u32 *count,
                     Str *error) {
    const char *name = environment(app);
    const char *dirs[2] = {dir, app->no_project ? NULL : app->root};
    static const char *const files[] = {"http-client.env.json", "http-client.private.env.json"};
    for (u32 d = 0; d < 2; d++) {
        if (!dirs[d]) continue;
        bool any = false;
        for (u32 f = 0; f < 2; f++) {
            Str json;
            const char *path = str_cstr(arena, str_fmt(arena, "%s/%s", dirs[d], files[f]));
            if (!os_read_file(arena, path, &json)) continue;
            any = true;
            if (!*name) continue;
            Str why;
            // A private file need not have every environment.
            if (!http_file_env(arena, json, str_from_cstr(name), vars, count, HTTP_FILE_MAX_VARS,
                               &why) &&
                f == 0) {
                *error = str_fmt(arena, "%s: %.*s", files[f], STR_ARG(why));
                return false;
            }
        }
        if (any) return true;
    }
    if (*name) {
        *error = str_fmt(arena, "the environment \"%s\" needs an http-client.env.json", name);
        return false;
    }
    return true;
}

static OpenDoc *response_doc(App *app);

static void show_response(App *app, Str text) {
    struct HttpClient *hc = http_client_of(app);
    OpenDoc *od = response_doc(app);
    u32 at = 0;
    for (usize i = 0; od && i < app->win->dock->tabs.len; i++)
        if (app->win->dock->tabs.items[i]->od == od) at = (u32)i;
    Pane *pane = app->win->active_pane;
    u32 active = pane->active;
    Focus focus = app->win->focus;
    bool in_dock = pane == app->win->dock;
    if (!od) {
        od = app_add_virtual(app, doc_new(1), RESPONSE_TITLE);
        hc->response = od;
        app_dock_tab(app, od);
    } else {
        app->win->dock_visible = true;
        app->win->dock->active = at;
    }
    Buffer *b = od->doc->buf;
    buf_edit(b, 0, buf_len(b), text);
    for (usize i = 0; i < app->win->dock->tabs.len; i++) {
        Tab *t = app->win->dock->tabs.items[i];
        if (t->od == od && t->ed) editor_set_cursor(t->ed, 0);
    }
    // The keyboard stays in the request file.
    if (!in_dock) {
        app_activate(app, pane, active);
        app->win->focus = focus;
    }
    app->dirty = true;
}

static void on_body(void *user, Str bytes) {
    struct HttpClient *hc = user;
    u64 room = hc->limit > hc->body.len ? hc->limit - hc->body.len : 0;
    if (bytes.len > room) hc->truncated = true;
    array_append(&hc->body, (const u8 *)bytes.ptr, MIN(bytes.len, room));
}

static void finish(App *app) {
    struct HttpClient *hc = http_client_of(app);
    ArenaMark scratch = scratch_begin(NULL);
    const char *error = http_error(hc->call);
    int status = http_status(hc->call);
    u64 elapsed = os_now_ns() - hc->start_ns;
    if (error && !status) {
        Str text = str_fmt(scratch.arena, "%s %s\n\nNo answer: %s\n", hc->method, hc->url, error);
        show_response(app, text);
        app_set_status(app, "%s: %s", hc->label, error);
    } else {
        Str body = {(const char *)hc->body.items, hc->body.len};
        Str text = http_file_format_response(scratch.arena, str_from_cstr(hc->method),
                                             str_from_cstr(hc->url), status, http_head(hc->call),
                                             body, elapsed, hc->truncated || error != NULL);
        show_response(app, text);
        app_set_status(app, "%d from %s in %llu ms%s", status, hc->label,
                       (unsigned long long)(elapsed / 1000000), error ? " (cut short)" : "");
    }
    scratch_end(scratch);
    end_call(app);
}

void http_client_tick(App *app) {
    struct HttpClient *hc = http_client_of(app);
    if (!hc->call) return;
    if (http_poll(hc->call, on_body, hc)) return;
    finish(app);
    app->dirty = true;
}

static void send_at_cursor(App *app) {
    struct HttpClient *hc = http_client_of(app);
    Tab *t = app_text_tab(app);
    if (!t || !http_client_is_request_file(t->od)) {
        app_set_status(app, "not a request file: .http or .rest");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Buffer *buf = t->od->doc->buf;
    Str text = rope_to_str(buf_text(buf), a);
    u32 line = rope_offset_to_point(buf_text(buf), sel_head(editor_primary(t->ed))).row;
    HttpFile f = http_file_parse(a, text);
    const HttpFileRequest *r = http_file_request_at(&f, line);
    if (!r) {
        app_set_status(app, f.count ? "the cursor is not in a request" : "no request in this file");
        goto done;
    }
    if (r->error) {
        app_set_status(app, "line %u: %s", r->request_line + 1, r->error);
        goto done;
    }
    HttpFileVar env[HTTP_FILE_MAX_VARS];
    HttpVarSource src = {.env = env};
    Str error = S("");
    const char *dir = folder_of(a, t->od->path);
    if (!read_env(app, a, dir, env, &src.env_count, &error)) {
        app_set_status(app, "%.*s", STR_ARG(error));
        goto done;
    }
    Str url, body = S("");
    HttpHeader headers[HTTP_FILE_MAX_HEADERS];
    bool ok = http_file_expand(a, &f, &src, r->url, &url, &error);
    for (u32 i = 0; ok && i < r->header_count; i++) {
        headers[i].name = r->headers[i].name;
        ok = http_file_expand(a, &f, &src, r->headers[i].value, &headers[i].value, &error);
    }
    if (ok && r->body_file.len) {
        Str rel;
        ok = http_file_expand(a, &f, &src, r->body_file, &rel, &error);
        const char *path = !ok || !rel.len ? NULL
                           : rel.ptr[0] == '/'
                               ? str_cstr(a, rel)
                               : str_cstr(a, str_fmt(a, "%s/%.*s", dir, STR_ARG(rel)));
        if (ok && !path) {
            app_set_status(app, "line %u: `<` names no file", r->request_line + 1);
            goto done;
        }
        if (ok && (os_file_info(path).size > BODY_FILE_MAX || !os_read_file(a, path, &body))) {
            app_set_status(app, "cannot read the body from %s", path);
            goto done;
        }
    } else if (ok) {
        ok = http_file_expand(a, &f, &src, r->body, &body, &error);
    }
    if (!ok) {
        app_set_status(app, "no variable {{%.*s}}: define it with @%.*s = ... or in an environment",
                       STR_ARG(error), STR_ARG(error));
        goto done;
    }
    HttpUrl parsed;
    if (!http_parse_url(url, &parsed)) {
        app_set_status(app, "not a URL: %.*s (http:// or https://)", STR_ARG(url));
        goto done;
    }
    end_call(app);
    const HttpClientSettings *hs = &app->settings.http_client;
    snprintf(hc->method, sizeof hc->method, "%.*s", STR_ARG(r->method));
    hc->url = strndup(url.ptr, url.len);
    if (r->name.len)
        snprintf(hc->label, sizeof hc->label, "%.*s", STR_ARG(r->name));
    else
        snprintf(hc->label, sizeof hc->label, "%s %.*s", hc->method, STR_ARG(url));
    hc->limit = (u64)hs->max_response_mb * MB(1);
    hc->truncated = false;
    hc->start_ns = os_now_ns();
    HttpRequest req = {.method = hc->method,
                       .url = url,
                       .headers = headers,
                       .header_count = r->header_count,
                       .body = body,
                       .body_limit = hc->limit + MB(1),
                       .idle_timeout_ms = hs->timeout_ms};
    hc->call = http_start(&req, wake, app);
    app_set_status(app, "sending %s", hc->label);
done:
    scratch_end(scratch);
}

static void cancel(App *app) {
    struct HttpClient *hc = http_client_of(app);
    if (!hc->call) {
        app_set_status(app, "no request on its way");
        return;
    }
    app_set_status(app, "stopped %s", hc->label);
    end_call(app);
}

static void env_answer(App *app, const PickItem *item, Str text) {
    struct HttpClient *hc = http_client_of(app);
    UNUSED(text);
    snprintf(hc->env, sizeof hc->env, "%s", item->ref ? item->label : "");
    hc->env_chosen = true;
    app_set_status(app,
                   hc->env[0] ? "requests use the environment %s" : "requests use no environment%s",
                   hc->env);
}

static void choose_env(App *app) {
    Tab *t = app_text_tab(app);
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    const char *dirs[2] = {t && http_client_is_request_file(t->od) ? folder_of(a, t->od->path)
                                                                   : NULL,
                           app->no_project ? NULL : app->root};
    Str names[64];
    u32 n = 0;
    for (u32 d = 0; d < 2 && !n; d++) {
        Str json;
        if (dirs[d] &&
            os_read_file(a, str_cstr(a, str_fmt(a, "%s/http-client.env.json", dirs[d])), &json))
            n = http_file_env_names(a, json, names, ARRAY_LEN(names));
    }
    if (!n) {
        app_set_status(app, "no environments: write them in http-client.env.json");
        scratch_end(scratch);
        return;
    }
    Picker *p = &app->win->picker;
    picker_open_list(app, "Environment of HTTP requests", env_answer);
    array_clear(&p->all);
    PickItem none = {.ref = 0};
    snprintf(none.label, sizeof none.label, "No environment");
    array_push(&p->all, none);
    for (u32 i = 0; i < n; i++) {
        PickItem it = {.ref = i + 1};
        snprintf(it.label, sizeof it.label, "%.*s", STR_ARG(names[i]));
        if (!strcmp(it.label, environment(app))) p->preselect = i + 1;
        array_push(&p->all, it);
    }
    p->seen_edits = (usize)-1;
    scratch_end(scratch);
}

// The document is ours only while a tab of the dock shows it under our title.
static OpenDoc *response_doc(App *app) {
    struct HttpClient *hc = http_client_of(app);
    for (usize i = 0; hc->response && i < app->win->dock->tabs.len; i++)
        if (app->win->dock->tabs.items[i]->od == hc->response &&
            app->win->dock->tabs.items[i]->kind == TAB_TEXT && hc->response->title &&
            !strcmp(hc->response->title, RESPONSE_TITLE))
            return hc->response;
    return NULL;
}

Str http_client_state(App *app, Arena *arena) {
    struct HttpClient *hc = http_client_of(app);
    return hc->call ? str_fmt(arena, "sending %s", hc->label) : S("idle");
}

Str http_client_response(App *app, Arena *arena) {
    OpenDoc *od = response_doc(app);
    return od ? rope_to_str(buf_text(od->doc->buf), arena) : S("");
}

bool http_client_enabled(App *app, const char *action) {
    struct HttpClient *hc = http_client_of(app);
    if (!strcmp(action, "http-cancel-request")) return hc->call != NULL;
    if (!strcmp(action, "http-send-request")) {
        Tab *t = app_text_tab(app);
        return t && http_client_is_request_file(t->od);
    }
    return true;
}

void act_http(App *app, int what, int b) {
    UNUSED(b);
    switch (what) {
    case HTTP_SEND:
        send_at_cursor(app);
        break;
    case HTTP_CANCEL:
        cancel(app);
        break;
    case HTTP_ENVIRONMENT:
        choose_env(app);
        break;
    }
    app->dirty = true;
}
