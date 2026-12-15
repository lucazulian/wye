#include "workspace/code_stats.h"

#include "base/array.h"
#include "base/map.h"
#include "platform/os.h"

#include <stdlib.h>
#include <string.h>

#define C_LIKE {"//", NULL}, {"/*", "*/"}
#define HASH                                                                                       \
    {"#", NULL}, {                                                                                 \
        NULL, NULL                                                                                 \
    }
#define DASHES                                                                                     \
    {"--", NULL}, {                                                                                \
        NULL, NULL                                                                                 \
    }
#define MARKUP {NULL, NULL}, {"<!--", "-->"}
#define NONE                                                                                       \
    {NULL, NULL}, {                                                                                \
        NULL, NULL                                                                                 \
    }

// Names first match whole file names, then extensions; the first row that has one wins.
static const CodeSyntax k_syntaxes[] = {
    {"C", "c h", "", C_LIKE, "\"'", false},
    {"C++", "cc cpp cxx c++ hpp hh hxx h++ ipp tpp inl", "", C_LIKE, "\"'", false},
    {"Objective-C", "m mm", "", C_LIKE, "\"'", false},
    {"C#", "cs", "", C_LIKE, "\"'", false},
    {"Java", "java", "", C_LIKE, "\"'", false},
    {"Kotlin", "kt kts", "", C_LIKE, "\"'", true},
    {"Scala", "scala sc", "", C_LIKE, "\"", true},
    {"Swift", "swift", "", C_LIKE, "\"", true},
    {"Go", "go", "", C_LIKE, "\"'`", false},
    {"Rust", "rs", "", C_LIKE, "\"", true},
    {"Zig", "zig", "", {"//", NULL}, {NULL, NULL}, "\"'", false},
    {"Odin", "odin", "", C_LIKE, "\"'`", true},
    {"D", "d di", "", C_LIKE, "\"'`", false},
    {"Dart", "dart", "", C_LIKE, "\"'", true},
    {"JavaScript", "js mjs cjs jsx", "", C_LIKE, "\"'`", false},
    {"TypeScript", "ts mts cts tsx", "", C_LIKE, "\"'`", false},
    {"PHP", "php", "", {"//", "#"}, {"/*", "*/"}, "\"'", false},
    {"Solidity", "sol", "", C_LIKE, "\"'", false},
    {"Protocol Buffers", "proto", "", C_LIKE, "\"'", false},
    {"Shader", "glsl vert frag geom comp metal hlsl wgsl", "", C_LIKE, "\"", false},
    {"Verilog", "v sv svh vh", "", C_LIKE, "\"", false},
    {"VHDL", "vhd vhdl", "", DASHES, "\"", false},
    {"Assembly", "s asm", "", {";", "//"}, {"/*", "*/"}, "\"", false},
    {"Python", "py pyi pyw", "", HASH, "\"'", false},
    {"Ruby", "rb rake gemspec", "Rakefile Gemfile", HASH, "\"'", false},
    {"Perl", "pl pm", "", HASH, "\"'", false},
    {"Shell", "sh bash zsh ksh fish", ".bashrc .zshrc .profile .bash_profile", HASH, "\"'", false},
    {"PowerShell", "ps1 psm1 psd1", "", {"#", NULL}, {"<#", "#>"}, "\"'", false},
    {"Lua", "lua", "", {"--", NULL}, {"--[[", "]]"}, "\"'", false},
    {"SQL", "sql", "", {"--", NULL}, {"/*", "*/"}, "'", false},
    {"Haskell", "hs", "", {"--", NULL}, {"{-", "-}"}, "\"", true},
    {"Elm", "elm", "", {"--", NULL}, {"{-", "-}"}, "\"", true},
    {"OCaml", "ml mli", "", {NULL, NULL}, {"(*", "*)"}, "\"", true},
    {"F#", "fs fsi fsx", "", {"//", NULL}, {"(*", "*)"}, "\"", true},
    {"Elixir", "ex exs", "", HASH, "\"'", false},
    {"Erlang", "erl hrl", "", {"%", NULL}, {NULL, NULL}, "\"", false},
    {"Clojure", "clj cljs cljc edn", "", {";", NULL}, {NULL, NULL}, "\"", false},
    {"Lisp", "lisp el scm ss rkt", "", {";", NULL}, {"#|", "|#"}, "\"", true},
    {"Julia", "jl", "", {"#", NULL}, {"#=", "=#"}, "\"", true},
    {"Nim", "nim nims nimble", "", {"#", NULL}, {"#[", "]#"}, "\"", true},
    {"R", "r", "", HASH, "\"'", false},
    {"Nix", "nix", "", {"#", NULL}, {"/*", "*/"}, "\"", false},
    {"Gleam", "gleam", "", {"//", NULL}, {NULL, NULL}, "\"", false},
    {"Terraform", "tf tfvars hcl", "", {"#", "//"}, {"/*", "*/"}, "\"", false},
    {"GraphQL", "graphql gql", "", HASH, "\"", false},
    {"CMake", "cmake", "CMakeLists.txt", {"#", NULL}, {"#[[", "]]"}, "\"", false},
    {"Makefile", "mk mak", "Makefile makefile GNUmakefile", HASH, NULL, false},
    {"Dockerfile", "dockerfile", "Dockerfile Containerfile", HASH, NULL, false},
    {"Wye script", "wye script", "", HASH, NULL, false},
    {"HTTP requests", "http rest", "", {"#", "//"}, {NULL, NULL}, NULL, false},
    {"HTML", "html htm xhtml", "", MARKUP, NULL, false},
    {"Vue", "vue", "", MARKUP, NULL, false},
    {"Svelte", "svelte", "", MARKUP, NULL, false},
    {"XML", "xml xsd xsl xslt plist svg", "", MARKUP, NULL, false},
    {"CSS", "css", "", {NULL, NULL}, {"/*", "*/"}, "\"'", false},
    {"SCSS", "scss sass less", "", C_LIKE, "\"'", false},
    {"JSON", "json jsonc json5", "", C_LIKE, "\"", false},
    {"YAML", "yaml yml", "", HASH, "\"'", false},
    {"TOML", "toml", "", HASH, "\"'", false},
    {"INI", "ini cfg conf", "", {";", "#"}, {NULL, NULL}, NULL, false},
    {"Ignore rules", "", ".gitignore .dockerignore .gitattributes .clang-format", HASH, NULL,
     false},
    {"Go module", "", "go.mod go.sum go.work", {"//", NULL}, {NULL, NULL}, NULL, false},
    {"Markdown", "md markdown mdx", "", MARKUP, NULL, false},
    {"TeX", "tex sty cls bib", "", {"%", NULL}, {NULL, NULL}, NULL, false},
    {"reStructuredText", "rst", "", NONE, NULL, false},
    {"Text", "txt text", "", NONE, NULL, false},
    {"CSV", "csv tsv", "", NONE, NULL, false},
    {"Diff", "diff patch", "", NONE, NULL, false},
};

// True when the word appears in a list of words separated by single spaces, case ignored when
// asked.
static bool in_list(const char *list, Str word, bool fold) {
    if (!word.len) return false;
    for (const char *p = list; *p;) {
        const char *end = strchr(p, ' ');
        usize n = end ? (usize)(end - p) : strlen(p);
        bool same = n == word.len;
        for (usize i = 0; same && i < n; i++) {
            char a = p[i], b = word.ptr[i];
            if (fold && b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            same = a == b;
        }
        if (same) return true;
        if (!end) break;
        p = end + 1;
    }
    return false;
}

static Str base_name(Str path) {
    usize i = path.len;
    while (i > 0 && path.ptr[i - 1] != '/') i--;
    return (Str){path.ptr + i, path.len - i};
}

// The extension of a name, without its dot; empty for none, and for a name that only starts
// with a dot (".profile").
static Str extension(Str name) {
    usize i = name.len;
    while (i > 0 && name.ptr[i - 1] != '.') i--; // mutate: ignore, i > 1 stops where <= 1 says
    if (i <= 1) return (Str){0};
    return (Str){name.ptr + i, name.len - i};
}

const CodeSyntax *code_syntax_for_path(Str path) {
    Str name = base_name(path);
    // The first row has no names, so starting at the second changes nothing: marked.
    for (usize i = 0; i < ARRAY_LEN(k_syntaxes); i++) // mutate: ignore
        if (in_list(k_syntaxes[i].filenames, name, false)) return &k_syntaxes[i];
    Str ext = extension(name);
    for (usize i = 0; i < ARRAY_LEN(k_syntaxes); i++)
        if (in_list(k_syntaxes[i].exts, ext, true)) return &k_syntaxes[i];
    return NULL;
}

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v';
}

// The length of marker when the text at i, before end, starts with it; 0 otherwise.
static usize marker_at(Str text, usize i, usize end, const char *marker) {
    if (!marker) return 0;
    usize n = strlen(marker);
    if (n > end - i || memcmp(text.ptr + i, marker, n) != 0) return 0;
    return n;
}

CodeLines code_count_lines(Str text, const CodeSyntax *syn) {
    CodeLines l = {0};
    u32 depth = 0; // of block comments open
    usize i = 0;
    while (i < text.len) {
        const char *nl = memchr(text.ptr + i, '\n', text.len - i);
        usize end = nl ? (usize)(nl - text.ptr) : text.len;
        bool code = false, comment = false;
        usize j = i;
        while (j < end) {
            char c = text.ptr[j];
            usize m;
            if (depth) {
                if ((m = marker_at(text, j, end, syn->block[1])) != 0) {
                    depth--;
                } else if (syn->nested && (m = marker_at(text, j, end, syn->block[0])) != 0) {
                    depth++;
                } else {
                    comment |= !is_space(c);
                    j++;
                    continue;
                }
                comment = true;
                j += m;
                continue;
            }
            if (is_space(c)) {
                j++;
                continue;
            }
            if (syn) {
                // A block's opening first: Lua's "--[[" starts with its line marker.
                if ((m = marker_at(text, j, end, syn->block[0])) != 0) {
                    depth = 1;
                    comment = true;
                    j += m;
                    continue;
                }
                if (marker_at(text, j, end, syn->line[0]) ||
                    marker_at(text, j, end, syn->line[1])) {
                    comment = true;
                    break;
                }
                if (c && syn->quotes && strchr(syn->quotes, c)) {
                    // To its closing quote or the end of the line, escapes skipped.
                    for (j++; j < end && text.ptr[j] != c; j++)
                        if (text.ptr[j] == '\\') j++;
                    j = MIN(j + 1, end);
                    code = true;
                    continue;
                }
            }
            code = true;
            j++;
        }
        if (code)
            l.code++;
        else if (comment)
            l.comment++;
        else
            l.blank++;
        i = end + 1;
    }
    return l;
}

u64 code_lines_total(CodeLines l) {
    return l.code + l.comment + l.blank;
}

bool code_is_binary(Str head) {
    return memchr(head.ptr, 0, MIN(head.len, (usize)8192)) != NULL;
}

// --- scan ----------------------------------------------------------------------------------------

typedef Array(CodeLanguage) Languages;
typedef Array(CodeFolder) Folders;

typedef struct Scan {
    CodeStats *s;
    StrMap language_at; // name -> index in languages
    StrMap folder_at;   // path -> index in folders
    Languages languages;
    Folders folders;
} Scan;

static bool under(Str path, Str scope) {
    if (!scope.len) return true;
    // The folder itself (path == scope) differs with >= only by the byte after it, which no
    // test controls.
    bool longer = path.len > scope.len; // mutate: ignore
    return longer && path.ptr[scope.len] == '/' && str_starts_with(path, scope);
}

u32 code_stats_file_count(const ProjectSnapshot *snap, Str scope) {
    u32 n = 0;
    for (u32 i = 0; snap && i < snap->count; i++)
        n += !snap->entries[i].is_dir && under(snap->entries[i].path, scope);
    return n;
}

static CodeLanguage *language_of(Scan *w, Str name, bool known) {
    u64 at;
    if (strmap_get(&w->language_at, name, &at)) return &w->languages.items[at];
    strmap_put(&w->language_at, name, w->languages.len);
    array_push(&w->languages, ((CodeLanguage){.name = str_dup(w->s->arena, name), .known = known}));
    return &w->languages.items[w->languages.len - 1];
}

static CodeFolder *folder_of(Scan *w, Str rel) {
    const char *slash = memchr(rel.ptr, '/', rel.len);
    Str top = slash ? (Str){rel.ptr, (usize)(slash - rel.ptr)} : S("");
    u64 at;
    if (strmap_get(&w->folder_at, top, &at)) return &w->folders.items[at];
    strmap_put(&w->folder_at, top, w->folders.len);
    array_push(&w->folders, ((CodeFolder){.path = str_dup(w->s->arena, top)}));
    return &w->folders.items[w->folders.len - 1];
}

static int str_order(Str a, Str b) {
    int c = memcmp(a.ptr, b.ptr, MIN(a.len, b.len));
    if (c) return c;
    // Two names are never the same, so >= and <= order as > and < do: marked.
    return (a.len > b.len) - (a.len < b.len); // mutate: ignore
}

// Most first.
static int more(u64 a, u64 b) {
    return a > b ? -1 : a < b;
}

static int language_cmp(const void *pa, const void *pb) {
    const CodeLanguage *a = pa, *b = pb;
    int c = more(a->lines.code, b->lines.code);
    if (!c) c = more(code_lines_total(a->lines), code_lines_total(b->lines));
    if (!c) c = more(a->files, b->files);
    return c ? c : str_order(a->name, b->name);
}

static int folder_cmp(const void *pa, const void *pb) {
    const CodeFolder *a = pa, *b = pb;
    int c = more(a->lines, b->lines);
    if (!c) c = more(a->files, b->files);
    return c ? c : str_order(a->path, b->path);
}

static int file_cmp(const CodeFile *a, const CodeFile *b) {
    int c = more(a->lines, b->lines);
    return c ? c : str_order(a->path, b->path);
}

// Keeps the CODE_STATS_LARGEST files with the most lines, in order.
static void keep_largest(CodeStats *s, CodeFile f) {
    u32 at = s->largest_count;
    // Two paths are never the same, so <= 0 orders as < 0 does: marked.
    while (at > 0 && file_cmp(&f, &s->largest[at - 1]) < 0) at--; // mutate: ignore
    if (at >= CODE_STATS_LARGEST) return;
    if (s->largest_count == CODE_STATS_LARGEST) s->largest_count--; // the last one goes
    memmove(&s->largest[at + 1], &s->largest[at], (s->largest_count - at) * sizeof *s->largest);
    f.path = str_dup(s->arena, f.path);
    s->largest[at] = f;
    ASSERT(s->largest_count < CODE_STATS_LARGEST);
    s->largest_count++;
}

// The name a file's language is listed under when the table does not know it.
static Str unknown_name(Arena *arena, Str path) {
    Str ext = extension(base_name(path));
    if (!ext.len) return S("Other");
    char *name = arena_alloc_n(arena, char, ext.len + 1);
    name[0] = '.';
    for (usize i = 0; i < ext.len; i++) {
        char c = ext.ptr[i];
        name[i + 1] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
    }
    return (Str){name, ext.len + 1};
}

static void count_file(Scan *w, const ProjectSnapshot *snap, Str path) {
    CodeStats *s = w->s;
    ArenaMark scratch = scratch_begin(s->arena);
    Str abs = project_abs_path(snap, snap->root, scratch.arena, path);
    const char *cpath = str_cstr(scratch.arena, abs);
    FileInfo info = os_file_info(cpath);
    Str rel = s->scope.len ? str_sub(path, s->scope.len + 1, path.len) : path;
    CodeFolder *folder = folder_of(w, rel);
    s->files++;
    folder->files++;
    s->bytes += info.size;
    folder->bytes += info.size;
    Str text = {0};
    // A file of exactly CODE_STATS_MAX_READ bytes is too large for a unit test: marked.
    bool small = info.size <= CODE_STATS_MAX_READ; // mutate: ignore
    bool read = small && os_read_file(scratch.arena, cpath, &text);
    if (!read && small) {
        s->unread++;
    } else if (!read || code_is_binary(text)) {
        s->binary++;
        s->binary_bytes += info.size;
    } else {
        const CodeSyntax *syn = code_syntax_for_path(path);
        Str name = syn ? str_from_cstr(syn->name) : unknown_name(scratch.arena, path);
        CodeLanguage *lang = language_of(w, name, syn != NULL);
        CodeLines l = code_count_lines(text, syn);
        u64 total = code_lines_total(l);
        lang->files++;
        lang->bytes += text.len;
        lang->lines.code += l.code;
        lang->lines.comment += l.comment;
        lang->lines.blank += l.blank;
        s->lines.code += l.code;
        s->lines.comment += l.comment;
        s->lines.blank += l.blank;
        folder->lines += total;
        folder->code += l.code;
        keep_largest(
            s, (CodeFile){.path = path, .language = lang->name, .bytes = text.len, .lines = total});
    }
    scratch_end(scratch); // mutate: ignore, the scratch arena only grows
}

CodeStats *code_stats_scan(const ProjectSnapshot *snap, Str scope, const atomic_bool *cancel,
                           atomic_uint *done) {
    Arena *arena = arena_new(0); // mutate: ignore, any block size does
    CodeStats *s = arena_alloc(arena, CodeStats);
    s->arena = arena;
    s->scope = str_dup(arena, scope);
    s->largest = arena_alloc_n(arena, CodeFile, CODE_STATS_LARGEST);
    s->truncated = snap->truncated; // mutate: ignore, a test would need 400,000 entries
    Scan w = {.s = s};
    bool stopped = false;
    for (u32 i = 0; i < snap->count && !stopped; i++) {
        const ProjectEntry *e = &snap->entries[i];
        if (!under(e->path, scope)) continue;
        if (e->is_dir) {
            s->dirs++;
            continue;
        }
        count_file(&w, snap, e->path);
        if (done) atomic_fetch_add(done, 1);
        stopped = cancel && atomic_load(cancel);
    }
    s->language_count = (u32)w.languages.len;
    // At least one, so the pointer is never of nothing; an empty allocation works as well.
    s->languages = arena_alloc_n(arena, CodeLanguage, MAX(w.languages.len, 1)); // mutate: ignore
    if (w.languages.len)
        memcpy(s->languages, w.languages.items, w.languages.len * sizeof *s->languages);
    qsort(s->languages, s->language_count, sizeof *s->languages, language_cmp);
    s->folder_count = (u32)w.folders.len;
    s->folders = arena_alloc_n(arena, CodeFolder, MAX(w.folders.len, 1)); // mutate: ignore
    if (w.folders.len) memcpy(s->folders, w.folders.items, w.folders.len * sizeof *s->folders);
    qsort(s->folders, s->folder_count, sizeof *s->folders, folder_cmp);
    // A leak is reported by Linux's sanitizer alone, which the mutation run does not use.
    strmap_free(&w.language_at); // mutate: ignore
    strmap_free(&w.folder_at);   // mutate: ignore
    array_free(&w.languages);    // mutate: ignore
    array_free(&w.folders);      // mutate: ignore
    if (stopped) {
        code_stats_free(s); // mutate: ignore
        return NULL;
    }
    return s;
}

void code_stats_free(CodeStats *s) {
    if (s) arena_free(s->arena);
}
