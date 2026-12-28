// make browser: browser/browser against a real browser of the Chromium family, on the pages of
// tests/data/browser/site served on this machine. Not part of CI: it needs a browser
// installed. What the scripted browser of the tests can only imitate is checked here: the
// pipe, the tree of a real page, a protected field, the rules on a real redirect and on a
// page's own requests, a script, a picture and the screencast.
//   browser_check SITE_DIR [PROGRAM]
//   browser_check --find                      the browser that would be run, on one line
//   browser_check --serve SITE_DIR PORT_FILE  only the pages, until killed (for a picture)
#include "base/array.h"
#include "browser/browser.h"
#include "net/http_serve.h"
#include "platform/os.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct Check {
    Browser *b;
    Arena *arena;
    HttpServer *server;
    const char *site_dir;
    char own[64];   // "127.0.0.1:PORT": the site that is allowed
    char other[64]; // "localhost:PORT": the same server under a name the rules refuse
    u32 asked;
    u32 failures;
} Check;

#define EXPECT(c, cond, ...)                                                                       \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (c)->failures++;                                                                       \
            fprintf(stderr, "browser_check: " __VA_ARGS__);                                        \
            fputc('\n', stderr);                                                                   \
        }                                                                                          \
    } while (0)

static SiteVerdict verdict(void *user, Arena *arena, const SiteUrl *u, Str *why) {
    Check *c = user;
    Str site = site_url_site(arena, u);
    if (str_eq(site, str_from_cstr(c->own))) return SITE_ALLOWED;
    *why = str_fmt(arena, "the rules refuse %.*s", STR_ARG(site));
    return SITE_DENIED;
}

// The files of the site, and one address that redirects to the other name.
static void serve(Check *c) {
    ArenaMark scratch = scratch_begin(NULL);
    HttpServeRequest *reqs;
    u32 n = http_serve_poll(c->server, scratch.arena, &reqs);
    for (u32 i = 0; i < n; i++) {
        Str path = reqs[i].path, body;
        if (str_eq(path, S("/away"))) {
            HttpHeader to = {S("Location"), str_fmt(scratch.arena, "http://%s/", c->other)};
            http_serve_respond(c->server, reqs[i].client, 302, "text/plain", &to, 1, S("away"));
            continue;
        }
        if (str_eq(path, S("/"))) path = S("/index.html");
        bool plain = path.len > 1 && str_find(path, S("..")) == STR_NPOS &&
                     str_find_char(str_sub(path, 1, path.len), '/') == STR_NPOS;
        char *file =
            str_cstr(scratch.arena, str_fmt(scratch.arena, "%s%.*s", c->site_dir, STR_ARG(path)));
        if (!plain || !os_read_file(scratch.arena, file, &body)) {
            http_serve_respond(c->server, reqs[i].client, 404, "text/plain", NULL, 0,
                               S("not here"));
            continue;
        }
        // The page names the other site by its port.
        Str port = str_from_cstr(strchr(c->own, ':') + 1);
        for (usize at; (at = str_find(body, S("@PORT@"))) != STR_NPOS;)
            body = str_fmt(scratch.arena, "%.*s%.*s%.*s", STR_ARG(str_sub(body, 0, at)),
                           STR_ARG(port), STR_ARG(str_sub(body, at + 6, body.len)));
        http_serve_respond(c->server, reqs[i].client, 200, "text/html; charset=utf-8", NULL, 0,
                           body);
    }
    scratch_end(scratch);
}

static BrowserResult run(Check *c, BrowserCall call) {
    BrowserOp *op = browser_start(c->b, &call);
    u64 start = os_now_ns();
    BrowserQuestion q;
    while (browser_op_poll(op) && os_now_ns() - start < 60000000000ull) {
        serve(c);
        if (browser_op_asking(op, &q)) {
            c->asked++;
            browser_op_answer(op, true);
        }
        os_sleep_ms(1);
    }
    BrowserResult r;
    browser_op_result(op, &r);
    BrowserResult kept = {r.failed, str_dup(c->arena, r.text), str_dup(c->arena, r.url),
                          str_dup(c->arena, r.png), str_dup(c->arena, r.small)};
    browser_op_free(op);
    return kept;
}

static bool has(Str text, const char *part) {
    return str_find(text, str_from_cstr(part)) != STR_NPOS;
}

static const char *ref_of(Check *c, Str text, const char *line) {
    usize at = str_find(text, str_from_cstr(line));
    if (at == STR_NPOS) return "e0";
    Str rest = str_sub(text, at, text.len);
    usize open = str_find(rest, S("[e")), end = str_find(rest, S("]"));
    if (open == STR_NPOS || end == STR_NPOS || end < open) return "e0";
    return str_cstr(c->arena, str_sub(rest, open + 1, end));
}

static void remove_tree(const char *path) {
    DIR *d = opendir(path);
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child[2048];
        struct stat st;
        snprintf(child, sizeof child, "%s/%s", path, e->d_name);
        if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode))
            remove_tree(child);
        else
            unlink(child);
    }
    if (d) closedir(d);
    rmdir(path);
}

int main(int argc, char **argv) {
    char program[1024], why[300] = "", dir[] = "/tmp/wye-browser-check-XXXXXX";
    if (argc == 2 && !strcmp(argv[1], "--find")) {
        if (!browser_find("", program, sizeof program, why, sizeof why)) {
            fprintf(stderr, "browser_check: %s\n", why);
            return 1;
        }
        printf("%s\n", program);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "--serve")) {
        Check pages = {.site_dir = argv[2], .server = http_serve_start(0, NULL, NULL)};
        FILE *f = pages.server ? fopen(argv[3], "w") : NULL;
        if (!f) return 1;
        snprintf(pages.own, sizeof pages.own, "127.0.0.1:%u", http_serve_port(pages.server));
        snprintf(pages.other, sizeof pages.other, "localhost:%u", http_serve_port(pages.server));
        fprintf(f, "%u\n", http_serve_port(pages.server));
        fclose(f);
        for (;;) {
            serve(&pages);
            os_sleep_ms(5);
        }
    }
    if (argc < 2 || argv[1][0] == '-') {
        fprintf(stderr,
                "usage: browser_check SITE_DIR [PROGRAM] | --find | --serve SITE_DIR PORT_FILE\n");
        return 2;
    }
    Check c = {.arena = arena_new(0), .site_dir = argv[1]};
    if (!browser_find(argc > 2 ? argv[2] : "", program, sizeof program, why, sizeof why)) {
        fprintf(stderr, "browser_check: %s\n", why);
        return 1;
    }
    printf("browser: %s\n", program);
    c.server = http_serve_start(0, NULL, NULL);
    if (!c.server || !mkdtemp(dir)) {
        fprintf(stderr, "browser_check: no server on this machine, or no folder\n");
        return 1;
    }
    snprintf(c.own, sizeof c.own, "127.0.0.1:%u", http_serve_port(c.server));
    snprintf(c.other, sizeof c.other, "localhost:%u", http_serve_port(c.server));
    BrowserOptions o = {.program = program,
                        .data_dir = dir,
                        .width = 1280,
                        .height = 800,
                        .host = {.user = &c, .verdict = verdict}};
    c.b = browser_new(&o);
    browser_watch(c.b, true);

    // A page, as its tree.
    char url[200];
    snprintf(url, sizeof url, "http://%s/", c.own);
    BrowserResult r = run(&c, (BrowserCall){.kind = BROWSER_OPEN, .url = str_from_cstr(url)});
    EXPECT(&c, !r.failed, "the page did not open: %.*s", STR_ARG(r.text));
    r = run(&c, (BrowserCall){.kind = BROWSER_SNAPSHOT});
    EXPECT(&c, !r.failed && has(r.text, "heading \"Wye check\"") && has(r.text, "link \"Sign in\""),
           "the snapshot is not the page's: %.*s", STR_ARG(r.text));
    printf("%.*s\n", STR_ARG(r.text));

    BrowserResult said = run(&c, (BrowserCall){.kind = BROWSER_CONSOLE});
    EXPECT(&c, has(said.text, "check ready"), "the console has no line of the page: %.*s",
           STR_ARG(said.text));

    // The screencast: a picture of the page as large as the page.
    u64 serial = 0;
    const u8 *pixels = NULL;
    u32 w = 0, h = 0;
    for (u64 start = os_now_ns();
         !browser_frame(c.b, &serial, &pixels, &w, &h) && os_now_ns() - start < 10000000000ull;) {
        browser_poll(c.b);
        serve(&c);
        os_sleep_ms(5);
    }
    EXPECT(&c, pixels && w >= 320 && h >= 240, "no frame of the screencast came (%ux%u)", w, h);
    printf("screencast: %ux%u\n", w, h);

    // A click that changes the page, waited for by its text.
    r = run(&c, (BrowserCall){.kind = BROWSER_CLICK,
                              .ref = str_from_cstr(ref_of(&c, r.text, "button \"More\""))});
    EXPECT(&c, !r.failed, "the button was not clicked: %.*s", STR_ARG(r.text));
    r = run(&c, (BrowserCall){.kind = BROWSER_WAIT, .text = S("Loaded later")});
    EXPECT(&c, !r.failed, "the text the click brings never came: %.*s", STR_ARG(r.text));

    // A script is asked about, once for the site.
    r = run(&c, (BrowserCall){.kind = BROWSER_EVALUATE, .script = S("6 * 7")});
    EXPECT(&c, !r.failed && has(r.text, "42") && c.asked == 1, "the script: %.*s (asked %u)",
           STR_ARG(r.text), c.asked);

    // A picture.
    r = run(&c, (BrowserCall){.kind = BROWSER_SCREENSHOT});
    EXPECT(&c, !r.failed && r.png.len > 8 && !memcmp(r.png.ptr, "\x89PNG", 4),
           "the picture is not a PNG: %.*s", STR_ARG(r.text));

    // The link, then a form: what a protected field holds is never in a snapshot.
    r = run(&c, (BrowserCall){.kind = BROWSER_SNAPSHOT});
    r = run(&c, (BrowserCall){.kind = BROWSER_CLICK,
                              .ref = str_from_cstr(ref_of(&c, r.text, "link \"Sign in\""))});
    EXPECT(&c, !r.failed && has(r.text, "/login.html"), "the link was not followed: %.*s",
           STR_ARG(r.text));
    r = run(&c, (BrowserCall){.kind = BROWSER_SNAPSHOT});
    EXPECT(&c, has(r.text, "textbox \"Email\"") && has(r.text, "\"Password\""),
           "the form is not in the snapshot: %.*s", STR_ARG(r.text));
    EXPECT(&c, !has(r.text, "hunter2-preset"), "the snapshot shows what a password field holds");
    const char *email = ref_of(&c, r.text, "textbox \"Email\"");
    const char *password = ref_of(&c, r.text, "\"Password\"");
    run(&c, (BrowserCall){.kind = BROWSER_TYPE,
                          .ref = str_from_cstr(email),
                          .text = S("someone@example.invalid")});
    BrowserResult typed = run(&c, (BrowserCall){.kind = BROWSER_TYPE,
                                                .ref = str_from_cstr(password),
                                                .text = S("typed-secret-9"),
                                                .submit = true});
    EXPECT(&c, !typed.failed && !has(typed.text, "typed-secret-9"), "typing the password: %.*s",
           STR_ARG(typed.text));
    EXPECT(&c, has(typed.text, "/welcome.html"), "the form was not sent: %.*s",
           STR_ARG(typed.text));
    r = run(&c, (BrowserCall){.kind = BROWSER_BACK});
    r = run(&c, (BrowserCall){.kind = BROWSER_SNAPSHOT});
    EXPECT(&c, has(r.text, "someone@example.invalid"),
           "a field's text is not in the snapshot: %.*s", STR_ARG(r.text));
    EXPECT(&c, !has(r.text, "typed-secret-9") && !has(r.text, "hunter2-preset"),
           "the snapshot shows a password");
    printf("%.*s\n", STR_ARG(r.text));

    // What a page asks of another site is refused, and said in the console.
    snprintf(url, sizeof url, "http://%s/requests.html", c.own);
    r = run(&c, (BrowserCall){.kind = BROWSER_OPEN, .url = str_from_cstr(url)});
    EXPECT(&c, !r.failed, "the page that asks another site did not open: %.*s", STR_ARG(r.text));
    said = run(&c, (BrowserCall){.kind = BROWSER_CONSOLE});
    EXPECT(&c, has(said.text, "requests ready"), "the console has no line of the page: %.*s",
           STR_ARG(said.text));
    EXPECT(&c, has(said.text, "blocked by the rules") && has(said.text, c.other),
           "a request to a refused site was not blocked: %.*s", STR_ARG(said.text));

    // A redirect to a site the rules refuse is not followed.
    snprintf(url, sizeof url, "http://%s/away", c.own);
    r = run(&c, (BrowserCall){.kind = BROWSER_OPEN, .url = str_from_cstr(url)});
    EXPECT(&c, r.failed && has(r.text, "the rules refuse") && has(r.text, c.other),
           "a redirect to a refused site: %.*s", STR_ARG(r.text));
    BrowserPageInfo info = {0};
    for (u32 i = 0; i < browser_page_count(c.b); i++) {
        browser_page_info(c.b, i, &info);
        EXPECT(&c, !strstr(info.url, "localhost"), "a page is at the refused site: %s", info.url);
    }

    EXPECT(&c, !browser_failure(c.b)[0], "the browser failed: %s", browser_failure(c.b));
    browser_free(c.b);
    http_serve_stop(c.server);
    remove_tree(dir);
    arena_free(c.arena);
    if (c.failures) {
        fprintf(stderr, "browser_check: %u check(s) failed\n", c.failures);
        return 1;
    }
    printf("browser_check: ok\n");
    return 0;
}
