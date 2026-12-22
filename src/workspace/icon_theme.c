#include "workspace/icon_theme.h"

#include "base/json.h"
#include "base/svg.h"
#include "platform/os.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

enum {
    MAX_RULES = 4096,               // file_stems and file_suffixes, each
    MAX_DRAWINGS = 1024,            // file_icons
    MAX_FOLDERS = 256,              // named_directory_icons
    MAX_WORD = 64,                  // a name, a suffix or a kind
    MAX_TOTAL_SVG = 4 * 1024 * 1024 // every drawing of a theme together
};

typedef struct IconRule {
    Str word; // lowercase
    Str kind;
} IconRule;

typedef struct IconDrawing {
    Str kind, svg;
} IconDrawing;

typedef struct IconFolder {
    Str name; // lowercase
    Str collapsed, expanded;
} IconFolder;

struct IconTheme {
    Arena *arena;
    IconRule *stems, *suffixes;
    IconDrawing *drawings;
    IconFolder *folders;
    u32 stem_count, suffix_count, drawing_count, folder_count;
};

typedef struct Builtin {
    const char *kind;
    const char *words; // whole names, or suffixes, separated by spaces
} Builtin;

// Whole names, and what comes before the first "." or "-".
static const Builtin k_names[] = {
    {"docker", "dockerfile containerfile docker-compose.yml docker-compose.yaml compose.yml "
               "compose.yaml .dockerignore"},
    {"git", ".gitignore .gitattributes .gitmodules .gitkeep .mailmap"},
    {"cmake", "cmakelists.txt cmakepresets.json"},
    {"build", "makefile gnumakefile justfile rakefile meson.build build.ninja build.bazel"},
    {"lock", "cargo.lock mix.lock yarn.lock gemfile.lock poetry.lock composer.lock flake.lock "
             "package-lock.json pnpm-lock.yaml rebar.lock go.sum uv.lock bun.lock"},
    {"npm", "package.json .npmrc .npmignore"},
    {"typescript", "tsconfig.json"},
    {"eslint", ".eslintrc .eslintrc.json .eslintrc.js eslint.config.js eslint.config.mjs "
               "eslint.config.ts .eslintignore"},
    {"prettier", ".prettierrc .prettierrc.json .prettierignore prettier.config.js"},
    {"vite", "vite.config.js vite.config.ts"},
    {"deno", "deno.json deno.jsonc"},
    {"bun", "bun.lockb bunfig.toml"},
    {"go", "go.mod go.work"},
    {"ruby", "gemfile guardfile vagrantfile podfile brewfile .irbrc .pryrc"},
    {"erlang", "rebar.config"},
    {"lean", "lean-toolchain"},
    {"ocaml", "dune dune-project"},
    {"haskell", "cabal.project stack.yaml"},
    {"terminal", ".bashrc .zshrc .profile .bash_profile .zprofile .zshenv"},
    {"settings", ".editorconfig .clang-format .clang-tidy .clangd .env .tool-versions caddyfile "
                 ".formatter.exs .credo.exs .python-version .nvmrc .node-version"},
    {"text", "license licence copying readme changelog authors notice"},
};

static const Builtin k_suffixes[] = {
    {"c", "c h"},
    {"cplusplus", "cc cpp cxx c++ hpp hh hxx h++ cppm ixx ccm cxxm c++m mpp ipp tpp txx inl ino"},
    {"rust", "rs"},
    {"javascript", "js mjs cjs"},
    {"typescript", "ts mts cts"},
    {"react", "jsx tsx"},
    {"python", "py pyi pyw"},
    {"jupyter", "ipynb"},
    {"elixir", "ex exs eex heex leex livemd"},
    {"erlang", "erl hrl escript"},
    {"gleam", "gleam"},
    {"terminal", "sh bash zsh fish ps1 bat cmd"},
    {"json", "json jsonc json5 jsonl ndjson"},
    {"yaml", "yml yaml"},
    {"toml", "toml"},
    {"markdown", "md markdown mdx"},
    {"html5", "html htm xhtml"},
    {"css", "css"},
    {"sass", "scss sass less"},
    {"vuedotjs", "vue"},
    {"svelte", "svelte"},
    {"astro", "astro"},
    {"coffeescript", "coffee"},
    {"go", "go"},
    {"ruby", "rb erb gemspec rake ru podspec"},
    {"php", "php"},
    {"swift", "swift"},
    {"kotlin", "kt kts"},
    {"openjdk", "java jar class"},
    {"gradle", "gradle"},
    {"scala", "scala sc sbt"},
    {"clojure", "clj cljs cljc cljd edn bb"},
    {"racket", "rkt rktl rktd scrbl"},
    {"dart", "dart"},
    {"lua", "lua luau rockspec"},
    {"zig", "zig zon"},
    {"nim", "nim"},
    {"haskell", "hs lhs hsc cabal"},
    {"ocaml", "ml mli opam"},
    {"fsharp", "fs fsx fsi"},
    {"dotnet", "cs csproj sln fsproj vb"},
    {"elm", "elm"},
    {"r", "r rmd"},
    {"julia", "jl"},
    {"perl", "pl pm t pod psgi"},
    {"nixos", "nix"},
    {"terraform", "tf tfvars hcl nomad"},
    {"graphql", "graphql graphqls gql"},
    {"webassembly", "wasm wat"},
    {"latex", "tex bib sty cls ltx dtx"},
    {"cmake", "cmake"},
    {"build", "mk ninja"},
    {"settings", "ini cfg conf config env properties plist editorconfig caddyfile"},
    {"lock", "lock pem key crt cer p12 gpg asc"},
    {"image", "png jpg jpeg gif webp bmp tif tiff ico icns heic avif svg psd"},
    {"audio", "mp3 wav flac ogg m4a aac opus"},
    {"video", "mp4 mov mkv webm avi m4v"},
    {"font", "ttf otf ttc woff woff2"},
    {"archive", "zip tar gz tgz bz2 xz zst 7z rar dmg iso"},
    {"database", "sql psql pgsql db sqlite sqlite3"},
    {"table", "csv tsv xls xlsx xlsm ods parquet"},
    {"lean", "lean"},
    {"docker", "dockerfile"},
    {"code", "roc xml dtd ent scm m mm s asm proto vim el lisp lsp cl asd ss sls sld sps fnl hy "
             "lfe sexp v vhd glsl frag vert wgsl scad pio"},
    {"text", "txt log rst adoc org pdf doc docx rtf po pot"},
};

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

// `word` against a lowercase one, ignoring the case of `word`.
static bool same_word(Str word, Str lowercase) {
    if (word.len != lowercase.len) return false;
    for (usize i = 0; i < word.len; i++)
        if (lower(word.ptr[i]) != lowercase.ptr[i]) return false;
    return true;
}

static bool has_word(const char *words, Str word) {
    for (Str rest = str_from_cstr(words); rest.len;) {
        usize n = MIN(str_find_char(rest, ' '), rest.len);
        if (same_word(word, str_sub(rest, 0, n))) return true;
        rest = str_sub(rest, n + 1, rest.len);
    }
    return false;
}

static Str builtin(const Builtin *table, usize count, Str word) {
    for (usize i = 0; i < count; i++)
        if (has_word(table[i].words, word)) return str_from_cstr(table[i].kind);
    return S("");
}

static Str rule(const IconRule *rules, u32 count, Str word) {
    for (u32 i = 0; i < count; i++)
        if (same_word(word, rules[i].word)) return rules[i].kind;
    return S("");
}

// The theme's rule first, then Wye's.
static Str by_name(const IconTheme *t, Str word) {
    Str kind = t ? rule(t->stems, t->stem_count, word) : S("");
    return kind.len ? kind : builtin(k_names, ARRAY_LEN(k_names), word);
}

static Str by_suffix(const IconTheme *t, Str word) {
    Str kind = t ? rule(t->suffixes, t->suffix_count, word) : S("");
    return kind.len ? kind : builtin(k_suffixes, ARRAY_LEN(k_suffixes), word);
}

static Str file_kind(const IconTheme *t, Str name) {
    Str kind = by_name(t, name);
    for (usize i = 0; !kind.len && i < name.len; i++)
        if (name.ptr[i] == '.') kind = by_suffix(t, str_sub(name, i + 1, name.len));
    // "README.it", "LICENSE-MIT", "Dockerfile.dev": what comes before counts.
    usize stem = 0;
    while (stem < name.len && name.ptr[stem] != '.' && name.ptr[stem] != '-') stem++;
    if (!kind.len && stem && stem < name.len) kind = by_name(t, str_sub(name, 0, stem));
    if (kind.len) return kind;
    return name.len && name.ptr[0] == '.' ? S("settings") : S("file");
}

Str icon_theme_svg(const IconTheme *t, Str kind) {
    for (u32 i = 0; t && i < t->drawing_count; i++)
        if (str_eq(t->drawings[i].kind, kind)) return t->drawings[i].svg;
    return S("");
}

IconPick icon_theme_pick(const IconTheme *t, Str name, bool is_dir, bool open) {
    if (!is_dir) {
        Str kind = file_kind(t, name);
        return (IconPick){kind, icon_theme_svg(t, kind)};
    }
    Str kind = open ? S("folder_open") : S("folder");
    for (u32 i = 0; t && i < t->folder_count; i++) {
        const IconFolder *f = &t->folders[i];
        Str svg = open ? f->expanded : f->collapsed;
        if (svg.len && same_word(name, f->name)) return (IconPick){kind, svg};
    }
    return (IconPick){kind, icon_theme_svg(t, kind)};
}

bool icon_theme_name_ok(Str name) {
    if (!name.len || name.len > 48 || name.ptr[0] == '.') return false;
    for (usize i = 0; i < name.len; i++) {
        char c = name.ptr[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == ' ' || c == '-' || c == '_' || c == '.';
        if (!ok) return false;
    }
    return true;
}

// --- loading ------------------------------------------------------------------------

typedef struct Loader {
    IconTheme *t;
    const char *dir;     // as given
    char root[PATH_MAX]; // the same, resolved
    Arena *error_arena;
    Str *error;
    bool failed; // the file itself is wrong
    u64 svg_bytes;
} Loader;

static void complain(Loader *l, Str why) {
    if (l->error && !l->error->len) *l->error = why;
}

// A word of a rule or a kind: printable, no spaces at the ends, not too long.
static bool word_ok(Str w) {
    if (!w.len || w.len > MAX_WORD || w.ptr[0] == ' ' || w.ptr[w.len - 1] == ' ') return false;
    for (usize i = 0; i < w.len; i++)
        if ((u8)w.ptr[i] < 0x20 || w.ptr[i] == 0x7F || w.ptr[i] == '/') return false;
    return true;
}

static Str lowered(Arena *arena, Str w) {
    char *out = arena_alloc_n(arena, char, w.len + 1);
    for (usize i = 0; i < w.len; i++) out[i] = lower(w.ptr[i]);
    return (Str){out, w.len};
}

// Inside the theme's folder: relative, no "..", and, once links are followed,
// still under it.
static Str read_drawing(Loader *l, Str path) {
    while (str_starts_with(path, S("./"))) path = str_sub(path, 2, path.len);
    bool ok = path.len && path.len <= 200 && path.ptr[0] != '/';
    for (usize i = 0, start = 0; ok && i <= path.len; i++) {
        if (i < path.len) {
            u8 c = (u8)path.ptr[i];
            if (c < 0x20 || c == 0x7F || c == '\\') ok = false;
            if (c != '/') continue;
        }
        Str part = str_sub(path, start, i);
        if (!part.len || str_eq(part, S(".")) || str_eq(part, S(".."))) ok = false;
        start = i + 1;
    }
    if (!ok) {
        complain(l, str_fmt(l->error_arena, "%.*s: the path must stay inside the theme's folder",
                            (int)MIN(path.len, 80), path.ptr));
        return S("");
    }
    ArenaMark scratch = scratch_begin(l->error_arena);
    Str result = S("");
    char *full = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%.*s", l->dir, STR_ARG(path)));
    char resolved[PATH_MAX];
    usize root_len = strlen(l->root);
    FileInfo info = os_file_info(full);
    Str svg, why = {0};
    if (!l->root[0] || !realpath(full, resolved) || strncmp(resolved, l->root, root_len) != 0 ||
        resolved[root_len] != '/') {
        complain(l,
                 str_fmt(l->error_arena, "%.*s: not found in the theme's folder", STR_ARG(path)));
    } else if (!info.exists || info.is_dir || info.size > SVG_MAX_BYTES ||
               l->svg_bytes + info.size > MAX_TOTAL_SVG) {
        complain(l, str_fmt(l->error_arena, "%.*s: not a file of at most 32 KB", STR_ARG(path)));
    } else if (!os_read_file(scratch.arena, resolved, &svg)) {
        complain(l, str_fmt(l->error_arena, "%.*s: cannot be read", STR_ARG(path)));
    } else if (!svg_check(svg, scratch.arena, &why)) {
        complain(l, str_fmt(l->error_arena, "%.*s %.*s", STR_ARG(path), STR_ARG(why)));
    } else {
        l->svg_bytes += svg.len;
        result = str_dup(l->t->arena, svg);
    }
    scratch_end(scratch);
    return result;
}

static const JsonValue *object(Loader *l, const JsonValue *root, const char *key) {
    const JsonValue *v = json_get(root, key);
    if (v && v->type != JSON_OBJECT) {
        complain(l, str_fmt(l->error_arena, "\"%s\" must be an object", key));
        l->failed = true;
        return NULL;
    }
    return v;
}

static IconRule *read_rules(Loader *l, const JsonValue *root, const char *key, u32 *count) {
    const JsonValue *v = object(l, root, key);
    if (!v) return NULL;
    IconRule *rules = arena_alloc_n(l->t->arena, IconRule, MIN(v->member_count, MAX_RULES) + 1);
    for (u32 i = 0; i < v->member_count && !l->failed; i++) {
        Str word = v->members[i].key;
        const JsonValue *kind = v->members[i].value;
        if (i >= MAX_RULES) {
            complain(l, str_fmt(l->error_arena, "\"%s\" has more than %d rules", key, MAX_RULES));
            l->failed = true;
        } else if (!word_ok(word) || kind->type != JSON_STRING || !word_ok(kind->string)) {
            complain(l, str_fmt(l->error_arena, "\"%s\": \"%.*s\" needs a kind, a short name", key,
                                (int)MIN(word.len, 40), word.ptr));
            l->failed = true;
        } else {
            rules[(*count)++] =
                (IconRule){lowered(l->t->arena, word), str_dup(l->t->arena, kind->string)};
        }
    }
    return rules;
}

// "path" in an object (file_icons), or the value itself (directory icons).
static Str drawing_of(Loader *l, const JsonValue *v, Str what) {
    if (v && v->type == JSON_OBJECT) v = json_get(v, "path");
    if (!v || v->type != JSON_STRING) {
        complain(l, str_fmt(l->error_arena, "%.*s needs the path of an SVG file", STR_ARG(what)));
        l->failed = true;
        return S("");
    }
    return read_drawing(l, v->string);
}

static void add_drawing(Loader *l, Str kind, Str svg) {
    if (!svg.len || l->t->drawing_count >= MAX_DRAWINGS) return;
    for (u32 i = 0; i < l->t->drawing_count; i++)
        if (str_eq(l->t->drawings[i].kind, kind)) {
            l->t->drawings[i].svg = svg;
            return;
        }
    l->t->drawings[l->t->drawing_count++] = (IconDrawing){str_dup(l->t->arena, kind), svg};
}

IconTheme *icon_theme_load(Str json, const char *dir, Arena *arena, Str *error) {
    if (error) *error = (Str){0};
    Arena *own = arena_new(0);
    IconTheme *t = arena_alloc(own, IconTheme);
    t->arena = own;
    Loader l = {.t = t, .dir = dir, .error_arena = arena, .error = error};
    if (!realpath(dir, l.root)) l.root[0] = 0;
    ArenaMark scratch = scratch_begin(arena);
    Str why = {0};
    const JsonValue *root = json_parse(scratch.arena, json, &why);
    if (!root || root->type != JSON_OBJECT) {
        complain(&l,
                 root ? S("an icon theme is a JSON object") : str_fmt(arena, "%.*s", STR_ARG(why)));
        l.failed = true;
        goto done;
    }
    t->stems = read_rules(&l, root, "file_stems", &t->stem_count);
    t->suffixes = read_rules(&l, root, "file_suffixes", &t->suffix_count);
    const JsonValue *icons = object(&l, root, "file_icons");
    const JsonValue *dirs = object(&l, root, "directory_icons");
    const JsonValue *named = object(&l, root, "named_directory_icons");
    if (l.failed) goto done;
    t->drawings = arena_alloc_n(own, IconDrawing, MAX_DRAWINGS);
    for (u32 i = 0; icons && i < icons->member_count && !l.failed; i++) {
        Str kind = icons->members[i].key;
        if (i >= MAX_DRAWINGS || !word_ok(kind)) {
            complain(&l, str_fmt(arena,
                                 "\"file_icons\": more than %d, or a kind that is not a "
                                 "short name",
                                 MAX_DRAWINGS));
            l.failed = true;
            break;
        }
        add_drawing(&l, kind, drawing_of(&l, icons->members[i].value, kind));
    }
    if (dirs && !l.failed) {
        const JsonValue *collapsed = json_get(dirs, "collapsed"),
                        *expanded = json_get(dirs, "expanded");
        if (collapsed) add_drawing(&l, S("folder"), drawing_of(&l, collapsed, S("collapsed")));
        if (expanded) add_drawing(&l, S("folder_open"), drawing_of(&l, expanded, S("expanded")));
    }
    if (named && !l.failed) {
        t->folders = arena_alloc_n(own, IconFolder, MIN(named->member_count, MAX_FOLDERS) + 1);
        for (u32 i = 0; i < named->member_count && !l.failed; i++) {
            Str name = named->members[i].key;
            const JsonValue *v = named->members[i].value;
            if (i >= MAX_FOLDERS || !word_ok(name) || v->type != JSON_OBJECT) {
                complain(&l, str_fmt(arena,
                                     "\"named_directory_icons\": \"%.*s\" needs "
                                     "\"collapsed\" and \"expanded\"",
                                     (int)MIN(name.len, 40), name.ptr));
                l.failed = true;
                break;
            }
            IconFolder f = {lowered(own, name), S(""), S("")};
            if (json_get(v, "collapsed"))
                f.collapsed = drawing_of(&l, json_get(v, "collapsed"), name);
            if (json_get(v, "expanded")) f.expanded = drawing_of(&l, json_get(v, "expanded"), name);
            if (f.collapsed.len || f.expanded.len) t->folders[t->folder_count++] = f;
        }
    }
done:
    scratch_end(scratch);
    if (l.failed) {
        arena_free(own);
        return NULL;
    }
    return t;
}

void icon_theme_free(IconTheme *t) {
    if (t) arena_free(t->arena);
}
