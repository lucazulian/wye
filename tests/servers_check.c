// Gets every language server the way the editor does, starts it on a small
// project with a mistake in it, and waits for the mistake to be reported.
//
//   servers_check FOLDER [language...]
#include "language/lsp.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

typedef struct Sample {
    const char *language, *file, *text;
    const char *extra_file, *extra_text; // what makes the folder a project
} Sample;

static const Sample k_samples[] = {
    {"c", "main.c", "int main(void) { return missing; }\n", NULL, NULL},
    {"rust", "src/main.rs", "fn main() { let x: i32 = ; }\n", "Cargo.toml",
     "[package]\nname = \"sample\"\nversion = \"0.1.0\"\nedition = \"2021\"\n"},
    {"python", "main.py", "print(missing)\n", NULL, NULL},
    {"php", "main.php", "<?php\nmissing();\n", NULL, NULL},
    {"perl", "main.pl", "use strict;\nmy $x = ;\n", NULL, NULL},
    {"typescript", "main.ts", "const a: number = \"text\";\n", NULL, NULL},
    {"bash", "main.sh", "#!/bin/bash\nif true; then\n", NULL, NULL},
    {"elixir", "lib/main.ex", "defmodule Main do\n  def a, do: missing(1)\nend\n", "mix.exs",
     "defmodule Sample.MixProject do\n  use Mix.Project\n  def project, do: [app: :sample, "
     "version: \"0.1.0\"]\nend\n"},
    {"erlang", "src/main.erl", "-module(main).\n-export([a/0]).\na() -> missing(1).\n",
     "rebar.config", "{erl_opts, [debug_info]}.\n"},
    {"lua", "main.lua", "print(missing)\n", NULL, NULL},
    {"lean", "Main.lean", "def x : Nat := \"text\"\n", NULL, NULL},
    {"clojure", "src/main.clj", "(ns main)\n(missing 1)\n", "deps.edn", "{:paths [\"src\"]}\n"},
    {"racket", "main.rkt", "#lang racket/base\n(define (f x) (missing x))\n", NULL, NULL},
    {"nix", "default.nix", "let a = 1; in missing\n", NULL, NULL},
    {"dockerfile", "Dockerfile", "FRM debian\n", NULL, NULL},
    {"css", "main.css", "a { color: ; }\n", NULL, NULL},
    {"json", "main.json", "// note\n{\"$schema\": \"https://example.com/none.json\"}\n", NULL,
     NULL},
    {"jsonc", "main.jsonc", "// note\n{\"a\": }\n", NULL, NULL},
    {"xml", "main.xml", "<?xml version=\"1.0\"?>\n<root>\n  <a></b>\n</root>\n", NULL, NULL},
};

static void message(void *user, Str text) {
    printf("    [message] %.*s\n", STR_ARG(text));
}

static void write_sample(Arena *a, const char *root, const char *rel, const char *text) {
    if (!rel) return;
    char *path = str_cstr(a, str_fmt(a, "%s/%s", root, rel));
    for (char *p = path + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        mkdir(path, 0755);
        *p = '/';
    }
    os_write_file(path, str_from_cstr(text));
}

static bool check(const Sample *s, const char *dir) {
    Arena *a = arena_new(0);
    char *root = str_cstr(a, str_fmt(a, "%s/samples/%s", dir, s->language));
    write_sample(a, root, s->file, s->text);
    write_sample(a, root, s->extra_file, s->extra_text);
    char *logs = str_cstr(a, str_fmt(a, "%s/logs", dir));
    mkdir(logs, 0755);
    LspManager *mgr = lsp_new((LspHost){.message = message}, root, logs, NULL);
    lsp_set_downloads(mgr, dir, true);
    Buffer *buf = buf_new(1, str_from_cstr(s->text));
    LspDoc *doc = lsp_doc_open(mgr, str_from_cstr(s->language),
                               str_cstr(a, str_fmt(a, "%s/%s", root, s->file)), buf);
    u64 start = os_now_ns(), ready = 0;
    char last[256] = "";
    LspDiagnostic *d;
    u32 n = 0;
    // bash-language-server leaves finding problems to shellcheck.
    bool start_only = !strcmp(s->language, "bash");
    while (!n && !(start_only && ready) && os_now_ns() - start < 300000000000ull) {
        lsp_poll(mgr);
        ArenaMark mark = arena_mark(a);
        char now[256];
        snprintf(now, sizeof now, "%.*s", STR_ARG(lsp_doc_status(doc, a)));
        bool percent =
            strstr(now, "0%") == NULL && strchr(now, '%') != NULL; // every tenth is enough
        if (strcmp(now, last) != 0 && !percent) printf("    %s\n", now), fflush(stdout);
        snprintf(last, sizeof last, "%s", now);
        arena_reset_to(mark);
        if (lsp_doc_ready(doc) && !ready) ready = os_now_ns();
        n = lsp_diagnostics(doc, a, &d);
        if (!n) arena_reset_to(mark);
        if (strstr(now, "needs ") || strstr(now, "could not") || strstr(now, "stopped")) break;
        os_sleep_ms(5);
    }
    bool ok = n || (start_only && ready);
    printf("%s %-11s started after %.1f s, problem after %.1f s: %.*s\n", ok ? "ok  " : "FAIL",
           s->language, ready ? (f64)(ready - start) / 1e9 : 0, (f64)(os_now_ns() - start) / 1e9,
           n ? (int)MIN(d[0].message.len, 70) : 0, n ? d[0].message.ptr : "");
    lsp_doc_close(doc);
    lsp_free(mgr);
    buf_free(buf);
    arena_free(a);
    return ok;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    u32 failed = 0;
    for (usize i = 0; i < ARRAY_LEN(k_samples); i++) {
        bool wanted = argc == 2;
        for (int k = 2; k < argc; k++) wanted |= !strcmp(argv[k], k_samples[i].language);
        if (wanted) failed += !check(&k_samples[i], argv[1]);
    }
    return failed ? 1 : 0;
}
