// nftw needs this on Linux.
#if !defined(__APPLE__) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#include "language/install.h"

#include "base/array.h"
#include "base/sha256.h"
#include "platform/os.h"
#include "platform/process.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define UPDATE_EVERY_S (7 * 24 * 3600)
#define MIN_AGE_S (3 * 24 * 3600) // nothing published more recently is used
#define KEEP_VERSIONS 2           // another Wye may still be running the older one
#define NODE_MIN 22

#if OS_MACOS
#define OS_CLANGD "mac"
#define OS_ELP "macos"
#define OS_TRIPLE "apple-darwin"
#define OS_NODE "darwin"
#define OS_LEMMINX "osx"
#else
#define OS_CLANGD "linux"
#define OS_ELP "linux"
#define OS_TRIPLE "unknown-linux-gnu"
#define OS_NODE "linux"
#define OS_LEMMINX "linux"
#endif
#if defined(__aarch64__) || defined(__arm64__)
#define ARCH "aarch64"
#define ARCH_NODE "arm64"
#define ARCH_CLOJURE "aarch64"
#define ARCH_GO "arm64"
#define ARCH_LEMMINX "aarch_64"
#else
#define ARCH "x86_64"
#define ARCH_NODE "x64"
#define ARCH_CLOJURE "amd64"
#define ARCH_GO "amd64"
#define ARCH_LEMMINX "x86_64"
#endif

typedef enum Source {
    FROM_GITHUB,
    FROM_NPM,
    FROM_TOOLCHAIN, // comes with the language's own tools: only looked for
} Source;

// Claude Agent, the ACP adapter of Claude Code: one archive per system, named
// exactly, so that the musl builds are never taken for the usual ones.
#if OS_MACOS
#define CLAUDE_ACP_ASSET "claude-agent-acp-darwin-" ARCH_NODE ".zip"
#else
#define CLAUDE_ACP_ASSET "claude-agent-acp-linux-" ARCH_NODE ".tar.gz"
#endif

typedef struct Recipe {
    const char *name;    // what Wye calls it, and the folder it is kept in
    const char *program; // looked up in PATH
    const char *args;    // words
    // Words that make it print its version and leave: a program that cannot
    // is not used. NULL for those that have no such thing.
    const char *check;
    Source source;
    // GitHub: repository and asset name. "{otp}" is the installed Erlang's
    // major version. prefix NULL: nothing published for this platform.
    const char *repo, *prefix, *suffix;
    // npm: the package.
    const char *package;
    const char *entry; // the program inside the download, "{version}" replaced
    const char *needs; // a program it cannot work without, and how to call it
    const char *needs_name;
    const char *how; // toolchain: how to get it
} Recipe;

static const Recipe k_recipes[] = {
    {.name = "claude-agent-acp",
     .program = "claude-agent-acp",
     .args = "",
     .repo = "agentclientprotocol/claude-agent-acp",
     .prefix = CLAUDE_ACP_ASSET,
     .suffix = "",
     .entry = "claude-agent-acp"},
    {.name = "clangd",
     .program = "clangd",
     .args = "--log=error",
     .check = "--version",
     .repo = "clangd/clangd",
#if !OS_MACOS && defined(__aarch64__)
     .prefix = NULL,
#else
     .prefix = "clangd-" OS_CLANGD "-",
#endif
     .suffix = ".zip",
     .entry = "clangd_{version}/bin/clangd"},
    {.name = "rust-analyzer",
     .program = "rust-analyzer",
     .args = "",
     .check = "--version",
     .repo = "rust-lang/rust-analyzer",
     .prefix = "rust-analyzer-" ARCH "-" OS_TRIPLE,
     .suffix = ".gz",
     .entry = "rust-analyzer"},
    // Elixir's official server: one program per system, not compressed. It
    // builds the project with the Elixir found in PATH.
    {.name = "expert",
     .program = "expert",
     .args = "--stdio",
     .check = "--version",
     .repo = "expert-lsp/expert",
     .prefix = "expert_" OS_NODE "_" ARCH_GO,
     .suffix = "",
     .entry = "expert",
     .needs = "elixir",
     .needs_name = "Elixir"},
    {.name = "elp",
     .program = "elp",
     .args = "server",
     .check = "version",
     .repo = "WhatsApp/erlang-language-platform",
     .prefix = "elp-" OS_ELP "-" ARCH "-" OS_TRIPLE "-otp-{otp}",
     .suffix = ".tar.gz",
     .entry = "elp",
     .needs = "erl",
     .needs_name = "Erlang"},
    {.name = "neocmakelsp",
     .program = "neocmakelsp",
     .args = "stdio",
     .check = "--version",
     .repo = "neocmakelsp/neocmakelsp",
#if OS_MACOS
     .prefix = "neocmakelsp-universal-apple-darwin",
#else
     .prefix = "neocmakelsp-" ARCH "-unknown-linux-gnu",
#endif
     .suffix = ".tar.gz",
     .entry = "neocmakelsp"},
    {.name = "texlab",
     .program = "texlab",
     .args = "",
     .check = "--version",
     .repo = "latex-lsp/texlab",
     .prefix = "texlab-" ARCH "-" OS_ELP,
     .suffix = ".tar.gz",
     .entry = "texlab"},
    {.name = "lua-language-server",
     .program = "lua-language-server",
     .args = "",
     .check = "--version",
     .repo = "LuaLS/lua-language-server",
     .prefix = "lua-language-server-",
     .suffix = "-" OS_NODE "-" ARCH_NODE ".tar.gz",
     .entry = "bin/lua-language-server"},
    {.name = "clojure-lsp",
     .program = "clojure-lsp",
     .args = "",
     .check = "--version",
     .repo = "clojure-lsp/clojure-lsp",
     .prefix = "clojure-lsp-native-" OS_ELP "-" ARCH_CLOJURE,
     .suffix = ".zip",
     .entry = "clojure-lsp"},
    // LemMinX, Red Hat's XML server, built as one native program per
    // system and attached to that extension's releases. It has no --version.
    {.name = "lemminx",
     .program = "lemminx",
     .args = "",
     .repo = "redhat-developer/vscode-xml",
     .prefix = "lemminx-" OS_LEMMINX "-" ARCH_LEMMINX,
     .suffix = ".zip",
     .entry = "lemminx-" OS_LEMMINX "-" ARCH_LEMMINX},
    // Each must match the compiler in use, so the language's own tools install it.
    {.name = "haskell-language-server",
     .program = "haskell-language-server-wrapper",
     .args = "--lsp",
     .source = FROM_TOOLCHAIN,
     .how = "install it with \"ghcup install hls\""},
    {.name = "ocamllsp",
     .program = "ocamllsp",
     .args = "",
     .source = FROM_TOOLCHAIN,
     .how = "install it with \"opam install ocaml-lsp-server\""},
    {.name = "lean",
     .program = "lake",
     .args = "serve",
     .source = FROM_TOOLCHAIN,
     .how = "install Lean with elan"},
    {.name = "gleam",
     .program = "gleam",
     .args = "lsp",
     .check = "--version",
     .source = FROM_TOOLCHAIN,
     .how = "install Gleam"},
    {.name = "r-languageserver",
     .program = "R",
     .args = "--no-echo -e languageserver::run()",
     .check = "--no-echo -e library(languageserver)",
     .source = FROM_TOOLCHAIN,
     .how = "in R, run install.packages(\"languageserver\")"},
    // Fails when the package is not installed, and prints where it is otherwise.
    {.name = "racket-langserver",
     .program = "racket",
     .args = "-l racket-langserver",
     .check = "-e (collection-file-path\"main.rkt\"\"racket-langserver\")",
     .source = FROM_TOOLCHAIN,
     .how = "install Racket, then run \"raco pkg install racket-langserver\""},
    {.name = "roc_language_server",
     .program = "roc_language_server",
     .args = "",
     .source = FROM_TOOLCHAIN,
     .how = "install Roc: its language server comes with it"},
    {.name = "ruby-lsp",
     .program = "ruby-lsp",
     .args = "",
     .check = "--version",
     .source = FROM_TOOLCHAIN,
     .how = "install it with \"gem install ruby-lsp\""},
    {.name = "asm-lsp",
     .program = "asm-lsp",
     .args = "",
     .check = "--version",
     .source = FROM_TOOLCHAIN,
     .how = "install it with \"cargo install asm-lsp\""},
    {.name = "fsautocomplete",
     .program = "fsautocomplete",
     .args = "",
     .check = "--version",
     .source = FROM_TOOLCHAIN,
     .how = "install it with \"dotnet tool install --global fsautocomplete\""},
    {.name = "csharp-ls",
     .program = "csharp-ls",
     .args = "",
     .check = "--version",
     .source = FROM_TOOLCHAIN,
     .how = "install it with \"dotnet tool install --global csharp-ls\""},
    {.name = "nimlangserver",
     .program = "nimlangserver",
     .args = "",
     .source = FROM_TOOLCHAIN,
     .how = "install it with \"nimble install nimlangserver\""},
    {.name = "ada_language_server",
     .program = "ada_language_server",
     .args = "",
     .source = FROM_TOOLCHAIN,
     .how = "install the Ada Language Server, with Alire or from its releases"},
    {.name = "jdtls",
     .program = "jdtls",
     .args = "",
     .source = FROM_TOOLCHAIN,
     .how = "install Eclipse JDT Language Server, as \"jdtls\" (\"brew install jdtls\")"},
    // JetBrains' server; without --stdio it listens on a TCP port instead.
    {.name = "kotlin-lsp",
     .program = "kotlin-lsp",
     .args = "--stdio",
     .source = FROM_TOOLCHAIN,
     .how = "install it with \"brew install JetBrains/utils/kotlin-lsp\""},
    {.name = "sourcekit-lsp",
     .program = "sourcekit-lsp",
     .args = "",
     .source = FROM_TOOLCHAIN,
     .how = "install Swift (Xcode on macOS), which comes with sourcekit-lsp"},
    {.name = "metals",
     .program = "metals",
     .args = "",
     .source = FROM_TOOLCHAIN,
     .how = "install it with Coursier: \"cs install metals\""},
    {.name = "openscad-lsp",
     .program = "openscad-lsp",
     .args = "--stdio",
     .source = FROM_TOOLCHAIN,
     .how = "install it with \"cargo install openscad-lsp\""},
    {.name = "terraform-ls",
     .program = "terraform-ls",
     .args = "serve",
     .check = "--version",
     .source = FROM_TOOLCHAIN,
     .how = "install it with \"brew install hashicorp/tap/terraform-ls\""},
    {.name = "nil",
     .program = "nil",
     .args = "",
     .check = "--version",
     .source = FROM_TOOLCHAIN,
     .how = "install it with \"nix profile install nixpkgs#nil\""},
    {.name = "zls",
     .program = "zls",
     .args = "",
     .check = "--version",
     .source = FROM_TOOLCHAIN,
     .how = "install zls, in the version of your Zig"},
    {.name = "gopls",
     .program = "gopls",
     .args = "",
     .check = "version",
     .source = FROM_TOOLCHAIN,
     .how = "install it with \"go install golang.org/x/tools/gopls@latest\""},
    {.name = "pyright",
     .program = "pyright-langserver",
     .args = "--stdio",
     .source = FROM_NPM,
     .package = "pyright",
     .entry = "node_modules/pyright/langserver.index.js"},
    // TypeScript 7 is a native program with its own language server.
    {.name = "typescript",
     .program = NULL,
     .args = "--lsp --stdio",
     .source = FROM_NPM,
     .package = "typescript@>=7",
     .entry = "node_modules/typescript/lib/tsc.js"},
    // Intelephense is free to use, not open source; its premium features want a licence key.
    {.name = "intelephense",
     .program = "intelephense",
     .args = "--stdio",
     .source = FROM_NPM,
     .package = "intelephense",
     .entry = "node_modules/intelephense/lib/intelephense.js"},
    {.name = "perlnavigator",
     .program = "perlnavigator",
     .args = "--stdio",
     .source = FROM_NPM,
     .package = "perlnavigator-server",
     .entry = "node_modules/perlnavigator-server/out/server.js",
     .needs = "perl",
     .needs_name = "Perl"},
    {.name = "elm-language-server",
     .program = "elm-language-server",
     .args = "--stdio",
     .source = FROM_NPM,
     .package = "@elm-tooling/elm-language-server",
     .entry = "node_modules/@elm-tooling/elm-language-server/out/node/index.js"},
    {.name = "graphql-lsp",
     .program = "graphql-lsp",
     .args = "server -m stream",
     .source = FROM_NPM,
     .package = "graphql-language-service-cli",
     .entry = "node_modules/graphql-language-service-cli/bin/graphql.js"},
    {.name = "bash-language-server",
     .program = "bash-language-server",
     .args = "start",
     .source = FROM_NPM,
     .package = "bash-language-server",
     .entry = "node_modules/bash-language-server/out/cli.js"},
    {.name = "awk-language-server",
     .program = "awk-language-server",
     .source = FROM_NPM,
     .package = "awk-language-server",
     .entry = "node_modules/awk-language-server/out/cli.js",
     .args = ""},
    {.name = "dockerfile-language-server",
     .program = "docker-langserver",
     .args = "--stdio",
     .source = FROM_NPM,
     .package = "dockerfile-language-server-nodejs",
     .entry = "node_modules/dockerfile-language-server-nodejs/bin/docker-langserver"},
    {.name = "css-language-server",
     .program = "vscode-css-language-server",
     .args = "--stdio",
     .source = FROM_NPM,
     .package = "vscode-langservers-extracted",
     .entry = "node_modules/vscode-langservers-extracted/bin/vscode-css-language-server"},
    {.name = "html-language-server",
     .program = "vscode-html-language-server",
     .args = "--stdio",
     .source = FROM_NPM,
     .package = "vscode-langservers-extracted",
     .entry = "node_modules/vscode-langservers-extracted/bin/vscode-html-language-server"},
    {.name = "json-language-server",
     .program = "vscode-json-language-server",
     .args = "--stdio",
     .source = FROM_NPM,
     .package = "vscode-langservers-extracted",
     .entry = "node_modules/vscode-langservers-extracted/bin/vscode-json-language-server"},
};

typedef Array(char *) Args;

struct Installer {
    const Recipe *recipe;
    char *data_dir, *log_dir; // NULL for none
    bool allow_download;
    void (*wake)(void *);
    void *user;
    pthread_t thread;
    atomic_bool cancel;
    pthread_mutex_t mutex; // guards what follows
    InstallState state;
    char progress[256];
    Args command; // set before the state becomes ready, then left alone
};

static const Recipe *find_recipe(const char *name) {
    for (usize i = 0; i < ARRAY_LEN(k_recipes); i++)
        if (!strcmp(k_recipes[i].name, name)) return &k_recipes[i];
    return NULL;
}

bool install_knows(const char *server) {
    return find_recipe(server) != NULL;
}

static void report(Installer *in, InstallState state, const char *fmt, ...) WYE_PRINTF(3, 4);
static void report(Installer *in, InstallState state, const char *fmt, ...) {
    pthread_mutex_lock(&in->mutex);
    // Once a command is ready, an update in the background reports nothing.
    bool changed = in->state == INSTALL_WORKING;
    if (changed) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(in->progress, sizeof in->progress, fmt, ap);
        va_end(ap);
        in->state = state;
    }
    pthread_mutex_unlock(&in->mutex);
    if (changed && in->wake) in->wake(in->user);
}

// --- running programs -----------------------------------------------------------

// Runs a program to its end and collects what it prints. False when it fails,
// takes longer than timeout_s, or the installer is cancelled. `watch` is a
// file being written: its size against `total` is the progress shown.
static bool run(Installer *in, Arena *arena, char *const argv[], const char *cwd, u32 timeout_s,
                const char *watch, u64 total, Str *out) {
    char *log =
        in->log_dir
            ? str_cstr(arena, str_fmt(arena, "%s/install-%s.log", in->log_dir, in->recipe->name))
            : NULL;
    Process *p = process_start(argv, cwd, log, NULL, NULL);
    if (!p) return false;
    ByteBuf text = {0};
    u64 deadline = os_now_ns() + timeout_s * 1000000000ull;
    bool ended = false;
    int shown = -1;
    while (!ended && !atomic_load(&in->cancel) && os_now_ns() < deadline) {
        ended = !channel_receive(process_channel(p), &text);
        if (text.len > MB(64)) break;
        if (watch && total) {
            int percent = (int)MIN(os_file_info(watch).size * 100 / total, 100);
            if (percent != shown) report(in, INSTALL_WORKING, "downloading %d%%", percent);
            shown = percent;
        }
        if (!ended) os_sleep_ms(watch ? 100 : 10);
    }
    int code = process_stop(p, ended ? 2000 : 0);
    if (out) *out = str_dup(arena, (Str){(const char *)text.items, text.len});
    array_free(&text);
    return ended && code == 0;
}

static char **split(Arena *arena, const char *first, const char *second, const char *words) {
    char **argv = arena_alloc_n(arena, char *, strlen(words) + 4);
    u32 n = 0;
    argv[n++] = (char *)first;
    if (second) argv[n++] = (char *)second;
    Str rest = str_from_cstr(words);
    while (rest.len) {
        usize space = MIN(str_find_char(rest, ' '), rest.len);
        argv[n++] = str_cstr(arena, str_sub(rest, 0, space));
        rest = str_sub(rest, space + 1, rest.len);
    }
    return argv;
}

// --- files ------------------------------------------------------------------------

static int remove_entry(const char *path, const struct stat *st, int type, struct FTW *ftw) {
    UNUSED(st), UNUSED(type), UNUSED(ftw);
    return remove(path);
}

// Only ever called with folders this module made, below <data_dir>/servers.
static void remove_tree(const Installer *in, const char *path) {
    ASSERT(in->data_dir && str_starts_with(str_from_cstr(path), str_from_cstr(in->data_dir)) &&
           strstr(path, "/servers/") && !strstr(path, "/../"));
    nftw(path, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
}

static void make_dirs(const char *path) {
    char buf[4096];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        mkdir(buf, 0755);
        *p = '/';
    }
    mkdir(buf, 0755);
}

static bool check_digest(const char *path, Str expected) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    Sha256 s;
    sha256_init(&s);
    static _Thread_local u8 buf[65536];
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) sha256_update(&s, buf, (usize)n);
    close(fd);
    char hex[65];
    sha256_finish(&s, hex);
    return n == 0 && str_eq(str_from_cstr(hex), expected);
}

static Str cutoff_date(Arena *arena) {
    time_t t = time(NULL) - MIN_AGE_S;
    struct tm tm;
    gmtime_r(&t, &tm);
    char buf[32];
    strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return str_dup(arena, str_from_cstr(buf));
}

// --- downloading --------------------------------------------------------------------

static bool fetch(Installer *in, Arena *arena, const char *url, const char *to, u64 total,
                  Str *out) {
    char *argv[] = {"curl",          "-fsSL",  "--proto",           "=https",
                    "--proto-redir", "=https", "--connect-timeout", "15",
                    "--retry",       "2",      (char *)url,         to ? "-o" : NULL,
                    (char *)to,      NULL};
    return run(in, arena, argv, NULL, to ? 1800 : 60, to, total, out);
}

static bool unpack(Installer *in, Arena *arena, const char *file, const char *dir,
                   const char *entry) {
    Str name = str_from_cstr(file);
    if (str_ends_with(name, S(".zip"))) {
        char *unzip[] = {"unzip", "-q", "-o", (char *)file, "-d", (char *)dir, NULL};
        char *bsdtar[] = {"bsdtar", "-xf", (char *)file, "-C", (char *)dir, NULL};
        if (run(in, arena, unzip, NULL, 300, NULL, 0, NULL) ||
            run(in, arena, bsdtar, NULL, 300, NULL, 0, NULL))
            return true;
        if (!process_find(arena, "unzip") && !process_find(arena, "bsdtar"))
            report(in, INSTALL_FAILED, "install \"unzip\" to unpack it");
        return false;
    }
    if (str_ends_with(name, S(".tar.gz"))) {
        char *tar[] = {"tar", "-xzf", (char *)file, "-C", (char *)dir, NULL};
        return run(in, arena, tar, NULL, 300, NULL, 0, NULL);
    }
    char *program = str_cstr(arena, str_fmt(arena, "%s/%s", dir, entry));
    // A single program as it is.
    if (!str_ends_with(name, S(".gz"))) return rename(file, program) == 0;
    // A single compressed program: gzip removes the suffix.
    char *gunzip[] = {"gzip", "-d", (char *)file, NULL};
    char *plain = str_cstr(arena, str_sub(name, 0, name.len - 3));
    return run(in, arena, gunzip, NULL, 300, NULL, 0, NULL) && rename(plain, program) == 0;
}

bool install_pick_release(const JsonValue *releases, Str before, Arena *arena, const char *prefix,
                          const char *suffix, ReleaseAsset *out) {
    for (u32 i = 0; releases && releases->type == JSON_ARRAY && i < releases->item_count; i++) {
        const JsonValue *r = releases->items[i], *assets = json_get(r, "assets");
        Str date = json_str(json_get(r, "published_at"), S("~"));
        if (json_bool(json_get(r, "draft"), true) || json_bool(json_get(r, "prerelease"), true) ||
            str_cmp(date, before) > 0)
            continue;
        *out = (ReleaseAsset){.version = json_str(json_get(r, "tag_name"), S(""))};
        for (u32 k = 0; assets && assets->type == JSON_ARRAY && k < assets->item_count; k++) {
            const JsonValue *a = assets->items[k];
            Str name = json_str(json_get(a, "name"), S(""));
            Str digest = json_str(json_get(a, "digest"), S(""));
            if (!str_starts_with(name, str_from_cstr(prefix)) ||
                !str_ends_with(name, str_from_cstr(suffix)) ||
                !str_starts_with(digest, S("sha256:")) || digest.len != 71 ||
                (out->name.len && str_cmp(name, out->name) < 0))
                continue;
            out->name = name;
            out->sha256 = str_sub(digest, 7, digest.len);
            out->url = json_str(json_get(a, "browser_download_url"), S(""));
            out->size = (u64)MAX(json_int(json_get(a, "size"), 0), 0);
        }
        // The tag names a folder: nothing that could lead out of it.
        bool plain = out->version.len && out->version.len < 100 && out->version.ptr[0] != '.';
        for (usize c = 0; c < out->version.len; c++) plain &= out->version.ptr[c] != '/';
        if (plain && out->name.len && str_find_char(out->name, '/') == STR_NPOS &&
            str_starts_with(out->url, S("https://")))
            return true;
    }
    UNUSED(arena);
    return false;
}

// The major version of the installed Erlang, for the build of ELP that fits.
static Str erlang_version(Installer *in, Arena *arena) {
    char *argv[] = {"erl", "-noshell", "-eval",
                    "io:put_chars(erlang:system_info(otp_release)),halt().", NULL};
    Str out = S("");
    run(in, arena, argv, in->data_dir, 20, NULL, 0, &out);
    out = str_trim(out);
    for (usize i = 0; i < out.len; i++)
        if (out.ptr[i] < '0' || out.ptr[i] > '9') return S("");
    return out;
}

// --- node -----------------------------------------------------------------------------

typedef struct Node {
    char *node; // the program itself, not a version manager's shim
    char *npm;  // npm-cli.js to run with it, or NULL to run "npm" from PATH
} Node;

// A Node.js recent enough: the person's own, or one downloaded for Wye.
static bool find_node(Installer *in, Arena *arena, Node *out) {
    // A shim answers differently in every folder; ask it, outside of any
    // project, for the program behind it.
    char *ask[] = {"node", "-p", "process.versions.node+' '+process.execPath", NULL};
    Str reply = S("");
    if (run(in, arena, ask, in->data_dir, 20, NULL, 0, &reply) && process_find(arena, "npm")) {
        reply = str_trim(reply);
        usize space = MIN(str_find_char(reply, ' '), reply.len);
        u32 major = 0;
        str_to_u32(str_sub(reply, 0, str_find_char(reply, '.')), &major);
        if (major >= NODE_MIN && space < reply.len) {
            *out = (Node){str_cstr(arena, str_sub(reply, space + 1, reply.len)), NULL};
            return true;
        }
    }
    char *base = str_cstr(arena, str_fmt(arena, "%s/servers/node", in->data_dir));
    Str current = S("");
    char *marker = str_cstr(arena, str_fmt(arena, "%s/current", base));
    if (os_read_file(arena, marker, &current)) current = str_trim(current);
    if (!current.len) {
        if (!in->allow_download) return false;
        report(in, INSTALL_WORKING, "getting Node.js");
        make_dirs(base);
        Str index;
        if (!fetch(in, arena, "https://nodejs.org/dist/index.json", NULL, 0, &index)) return false;
        const JsonValue *list = json_parse(arena, index, NULL);
        Str before = str_sub(cutoff_date(arena), 0, 10), version = S("");
        for (u32 i = 0; list && i < list->item_count && !version.len; i++) {
            const JsonValue *lts = json_get(list->items[i], "lts");
            if (lts && lts->type == JSON_STRING &&
                str_cmp(json_str(json_get(list->items[i], "date"), S("~")), before) <= 0)
                version = json_str(json_get(list->items[i], "version"), S(""));
        }
        if (!version.len || str_find_char(version, '/') != STR_NPOS) return false;
        Str name = str_fmt(arena, "node-%.*s-" OS_NODE "-" ARCH_NODE, STR_ARG(version));
        char *dist =
            str_cstr(arena, str_fmt(arena, "https://nodejs.org/dist/%.*s", STR_ARG(version)));
        Str sums, line = str_fmt(arena, "  %.*s.tar.gz\n", STR_ARG(name));
        if (!fetch(in, arena, str_cstr(arena, str_fmt(arena, "%s/SHASUMS256.txt", dist)), NULL, 0,
                   &sums))
            return false;
        usize at = str_find(sums, line);
        if (at == STR_NPOS || at < 64) return false;
        char *tmp = str_cstr(arena, str_fmt(arena, "%s/.tmp-%d", base, (int)getpid()));
        char *file = str_cstr(arena, str_fmt(arena, "%s/node.tar.gz", tmp));
        mkdir(tmp, 0755);
        char *url = str_cstr(arena, str_fmt(arena, "%s/%.*s.tar.gz", dist, STR_ARG(name)));
        char *made = str_cstr(arena, str_fmt(arena, "%s/%.*s", tmp, STR_ARG(name)));
        char *final = str_cstr(arena, str_fmt(arena, "%s/%.*s", base, STR_ARG(name)));
        bool ok =
            fetch(in, arena, url, file, 60000000, NULL) &&
            check_digest(file, str_sub(sums, at - 64, at)) && unpack(in, arena, file, tmp, NULL) &&
            (rename(made, final) == 0 || os_file_info(final).exists) && os_write_file(marker, name);
        remove_tree(in, tmp);
        if (!ok) return false;
        current = name;
    }
    out->node = str_cstr(arena, str_fmt(arena, "%s/%.*s/bin/node", base, STR_ARG(current)));
    out->npm = str_cstr(arena, str_fmt(arena, "%s/%.*s/lib/node_modules/npm/bin/npm-cli.js", base,
                                       STR_ARG(current)));
    return os_file_info(out->node).exists;
}

// One at a time: several servers may need the same download.
static bool get_node(Installer *in, Arena *arena, Node *out) {
    static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mutex);
    bool ok = find_node(in, arena, out);
    pthread_mutex_unlock(&mutex);
    return ok;
}

// --- downloaded versions ----------------------------------------------------------------
// <data_dir>/servers/<name>/<version>/wye.json holds the command to run, and is
// written last: a folder without it is an interrupted download.

typedef struct VersionDir {
    char *path;
    i64 time;
} VersionDir;

static int newest_first(const void *a, const void *b) {
    i64 x = ((const VersionDir *)a)->time, y = ((const VersionDir *)b)->time;
    return x > y ? -1 : x < y;
}

static char *server_dir(Installer *in, Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%s/servers/%s", in->data_dir, in->recipe->name));
}

// The command of the newest version; with `clean`, the oldest ones are removed.
static char **installed(Installer *in, Arena *arena, bool clean) {
    char *base = server_dir(in, arena), **argv = NULL;
    DIR *d = opendir(base);
    if (!d) return NULL;
    Array(VersionDir) dirs = {0};
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        if (e->d_name[0] == '.') continue;
        VersionDir v = {str_cstr(arena, str_fmt(arena, "%s/%s", base, e->d_name)), 0};
        FileInfo info = os_file_info(str_cstr(arena, str_fmt(arena, "%s/wye.json", v.path)));
        v.time = info.mtime_ns;
        if (info.exists) array_push(&dirs, v);
    }
    closedir(d);
    if (dirs.len) qsort(dirs.items, dirs.len, sizeof(VersionDir), newest_first);
    for (usize i = 0; i < dirs.len; i++) {
        if (clean && i >= KEEP_VERSIONS) remove_tree(in, dirs.items[i].path);
        Str json;
        if (argv ||
            !os_read_file(arena, str_cstr(arena, str_fmt(arena, "%s/wye.json", dirs.items[i].path)),
                          &json))
            continue;
        const JsonValue *v = json_parse(arena, json, NULL);
        u32 n = v && v->type == JSON_ARRAY ? v->item_count : 0;
        char **words = arena_alloc_n(arena, char *, n + 1);
        for (u32 k = 0; k < n; k++) words[k] = str_cstr(arena, json_str(v->items[k], S("")));
        // The Node.js it was installed with may be gone by now.
        if (n && os_file_info(words[0]).exists &&
            (n < 2 || words[1][0] != '/' || os_file_info(words[1]).exists))
            argv = words;
    }
    array_free(&dirs);
    return argv;
}

// Moves a finished download to its version's folder and records its command.
static bool adopt(Installer *in, Arena *arena, const char *tmp, Str version, const char *node) {
    const Recipe *r = in->recipe;
    char *dir = str_cstr(arena, str_fmt(arena, "%s/%.*s", server_dir(in, arena), STR_ARG(version)));
    Str entry = str_from_cstr(r->entry);
    usize hole = str_find(entry, S("{version}"));
    if (hole != STR_NPOS)
        entry = str_fmt(arena, "%.*s%.*s%.*s", (int)hole, entry.ptr, STR_ARG(version),
                        STR_ARG(str_sub(entry, hole + 9, entry.len)));
    char *program = str_cstr(arena, str_fmt(arena, "%s/%.*s", tmp, STR_ARG(entry)));
    if (!os_file_info(program).exists) return false;
    if (!node) chmod(program, 0755);
    // It has to run here before it replaces anything.
    if (r->check && !run(in, arena, split(arena, program, NULL, r->check), tmp, 30, NULL, 0, NULL))
        return false;
    if (os_file_info(dir).exists) remove_tree(in, dir); // an interrupted attempt
    if (rename(tmp, dir) != 0) return false;
    program = str_cstr(arena, str_fmt(arena, "%s/%.*s", dir, STR_ARG(entry)));
    char **argv =
        node ? split(arena, node, program, r->args) : split(arena, program, NULL, r->args);
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_array(&w);
    for (; *argv; argv++) json_write_str(&w, str_from_cstr(*argv));
    json_end_array(&w);
    bool ok = os_write_file(str_cstr(arena, str_fmt(arena, "%s/wye.json", dir)),
                            (Str){(const char *)out.items, out.len});
    array_free(&out);
    return ok;
}

// Present, and still able to run.
static bool have_version(Installer *in, Arena *arena, Str version) {
    return installed(in, arena, false) &&
           os_file_info(str_cstr(arena, str_fmt(arena, "%s/%.*s/wye.json", server_dir(in, arena),
                                                STR_ARG(version))))
               .exists;
}

static bool download_github(Installer *in, Arena *arena, const char *tmp) {
    const Recipe *r = in->recipe;
    if (!r->prefix) {
        report(in, INSTALL_FAILED,
               "no download for this system; install it with your package manager");
        return false;
    }
    Str prefix = str_from_cstr(r->prefix), list;
    usize hole = str_find(prefix, S("{otp}"));
    if (hole != STR_NPOS)
        prefix = str_concat(arena, str_sub(prefix, 0, hole), erlang_version(in, arena));
    char *url = str_cstr(
        arena, str_fmt(arena, "https://api.github.com/repos/%s/releases?per_page=15", r->repo));
    if (!fetch(in, arena, url, NULL, 0, &list)) {
        report(in, INSTALL_FAILED, "cannot reach github.com");
        return false;
    }
    ReleaseAsset a;
    if (!install_pick_release(json_parse(arena, list, NULL), cutoff_date(arena), arena,
                              str_cstr(arena, prefix), r->suffix, &a)) {
        report(in, INSTALL_FAILED, "no suitable release found");
        return false;
    }
    if (have_version(in, arena, a.version)) return true;
    char *file = str_cstr(arena, str_fmt(arena, "%s/%.*s", tmp, STR_ARG(a.name)));
    if (!fetch(in, arena, str_cstr(arena, a.url), file, a.size, NULL)) {
        report(in, INSTALL_FAILED, "download failed");
        return false;
    }
    if (!check_digest(file, a.sha256)) {
        report(in, INSTALL_FAILED, "the download does not match its checksum; not used");
        return false;
    }
    report(in, INSTALL_WORKING, "unpacking");
    if (!unpack(in, arena, file, tmp, r->entry)) return false;
    os_remove_file(file);
    return adopt(in, arena, tmp, a.version, NULL);
}

Str install_npm_name(Str package) {
    // A version follows an '@' after the first character; a scope's '@' is the first.
    if (!package.len) return package;
    usize at = str_find_char(str_sub(package, 1, package.len), '@');
    return at == STR_NPOS ? package : str_sub(package, 0, at + 1);
}

static bool download_npm(Installer *in, Arena *arena, const char *tmp) {
    const Recipe *r = in->recipe;
    Node node;
    if (!get_node(in, arena, &node)) {
        report(in, INSTALL_FAILED, "needs Node.js %d or later", NODE_MIN);
        return false;
    }
    report(in, INSTALL_WORKING, "installing");
    // --before keeps every dependency, too, to versions of a certain age.
    char *before = str_cstr(arena, str_fmt(arena, "--before=%.*s", STR_ARG(cutoff_date(arena))));
    char *argv[14];
    u32 n = 0;
    if (node.npm) argv[n++] = node.node;
    argv[n++] = node.npm ? node.npm : "npm";
    char *rest[] = {
        "install", "--ignore-scripts", "--no-audit", "--no-fund",        "--no-package-lock",
        before,    "--prefix",         (char *)tmp,  (char *)r->package, NULL};
    memcpy(argv + n, rest, sizeof rest);
    if (!run(in, arena, argv, tmp, 600, NULL, 0, NULL)) {
        report(in, INSTALL_FAILED, "npm could not install it");
        return false;
    }
    Str name = install_npm_name(str_from_cstr(r->package)), json;
    if (!os_read_file(arena,
                      str_cstr(arena, str_fmt(arena, "%s/node_modules/%.*s/package.json", tmp,
                                              STR_ARG(name))),
                      &json))
        return false;
    Str version = json_str(json_get(json_parse(arena, json, NULL), "version"), S(""));
    if (!version.len || str_find_char(version, '/') != STR_NPOS) return false;
    return have_version(in, arena, version) || adopt(in, arena, tmp, version, node.node);
}

static bool download(Installer *in, Arena *arena) {
    char *tmp = str_cstr(arena, str_fmt(arena, "%s/.tmp-%d", server_dir(in, arena), (int)getpid()));
    make_dirs(tmp);
    bool ok = in->recipe->source == FROM_NPM ? download_npm(in, arena, tmp)
                                             : download_github(in, arena, tmp);
    if (os_file_info(tmp).exists) remove_tree(in, tmp);
    return ok;
}

// --- the thread -----------------------------------------------------------------------

static void ready(Installer *in, char **argv) {
    for (; *argv; argv++) array_push(&in->command, strdup(*argv));
    array_push(&in->command, NULL);
    report(in, INSTALL_READY, "%s", "");
}

// A copy the person installed. It must work: rustup, for one, puts a
// rust-analyzer in PATH that only says it is not installed.
static bool in_path(Installer *in, Arena *arena) {
    const Recipe *r = in->recipe;
    if (getenv("WYE_IGNORE_INSTALLED_SERVERS") && r->source != FROM_TOOLCHAIN)
        return false; // to check the downloads
    char *program = r->program ? process_find(arena, r->program) : NULL;
    if (!program) return false;
    // On macOS without the developer tools, the programs in /usr/bin are stubs that
    // open a dialog asking to install them.
    if (OS_MACOS && str_starts_with(str_from_cstr(program), S("/usr/bin/"))) {
        char *select[] = {"/usr/bin/xcode-select", "-p", NULL};
        if (!run(in, arena, select, NULL, 10, NULL, 0, NULL)) return false;
    }
    if (r->check && !run(in, arena, split(arena, program, NULL, r->check), NULL, 20, NULL, 0, NULL))
        return false;
    ready(in, split(arena, program, NULL, r->args));
    return true;
}

static void *install_thread(void *arg) {
    Installer *in = arg;
    const Recipe *r = in->recipe;
    Arena *arena = arena_new(0);
    if (r->needs && !process_find(arena, r->needs)) {
        report(in, INSTALL_FAILED, "needs %s", r->needs_name);
    } else if (in_path(in, arena)) {
        // Ready.
    } else if (r->source == FROM_TOOLCHAIN) {
        report(in, INSTALL_FAILED, "%s", r->how);
    } else {
        char **argv = in->data_dir ? installed(in, arena, true) : NULL;
        if (argv) ready(in, argv);
        if (in->data_dir && in->allow_download) {
            char *base = server_dir(in, arena);
            char *stamp = str_cstr(arena, str_fmt(arena, "%s/.checked", base));
            FileInfo checked = os_file_info(stamp);
            bool due =
                !checked.exists || (i64)time(NULL) - checked.mtime_ns / 1000000000 > UPDATE_EVERY_S;
            if (!argv || due) {
                report(in, INSTALL_WORKING, "looking for a download");
                make_dirs(base);
                if (download(in, arena)) os_write_file(stamp, S(""));
                if (!argv && (argv = installed(in, arena, false)) != NULL) ready(in, argv);
            }
        }
        // Does nothing when it is ready, or already failed for a better reason.
        report(in, INSTALL_FAILED, "%s",
               in->allow_download ? "could not be installed" : "not installed");
    }
    arena_free(arena);
    scratch_release();
    return NULL;
}

Installer *install_start(const char *server, const char *data_dir, const char *log_dir,
                         bool allow_download, void (*wake)(void *), void *user) {
    const Recipe *r = find_recipe(server);
    ASSERT(r);
    Installer *in = calloc(1, sizeof *in);
    ASSERT(in);
    in->recipe = r;
    in->data_dir = data_dir ? strdup(data_dir) : NULL;
    in->log_dir = log_dir ? strdup(log_dir) : NULL;
    in->allow_download = allow_download && data_dir;
    in->wake = wake;
    in->user = user;
    if (data_dir) make_dirs(data_dir);
    snprintf(in->progress, sizeof in->progress, "starting");
    pthread_mutex_init(&in->mutex, NULL);
    ASSERT(pthread_create(&in->thread, NULL, install_thread, in) == 0);
    return in;
}

InstallState install_poll(Installer *in, char *progress, usize cap) {
    pthread_mutex_lock(&in->mutex);
    InstallState state = in->state;
    snprintf(progress, cap, "%s", in->progress);
    pthread_mutex_unlock(&in->mutex);
    return state;
}

char *const *install_command(const Installer *in) {
    return in->command.items;
}

void install_free(Installer *in) {
    if (!in) return;
    atomic_store(&in->cancel, true);
    pthread_join(in->thread, NULL);
    for (usize i = 0; i < in->command.len; i++) free(in->command.items[i]);
    array_free(&in->command);
    pthread_mutex_destroy(&in->mutex);
    free(in->data_dir);
    free(in->log_dir);
    free(in);
}
