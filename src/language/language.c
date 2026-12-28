#include "language/internal.h"

#include "base/json.h"
#include "platform/os.h"

#include <dirent.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

struct LanguageRegistry {
    Array(Language *) langs;
    Array(Language *) retired; // taken out, but trees may still use them
    u32 query_errors;
    pthread_mutex_t mutex; // guards the first-use compilation of queries
};

// --- queries ------------------------------------------------------------------

static const struct {
    const char *prefix;
    SyntaxStyle style;
} k_capture_styles[] = {
    {"keyword", SYN_keyword},
    // Older nvim-treesitter names, still used by the queries of SQL, Scala, Kotlin and others.
    {"storageclass", SYN_keyword},
    {"type.qualifier", SYN_keyword},
    {"parameter", SYN_variable},
    {"include", SYN_keyword},
    {"conditional", SYN_keyword},
    {"repeat", SYN_keyword},
    {"exception", SYN_keyword},
    {"string.escape", SYN_escape},
    {"string.special.key", SYN_property},
    {"string.special.symbol", SYN_constant}, // atoms
    {"string", SYN_string},
    {"character", SYN_string},
    {"escape", SYN_escape},
    {"comment", SYN_comment},
    {"number", SYN_number},
    {"float", SYN_number},
    {"boolean", SYN_constant},
    {"module", SYN_type},
    {"namespace", SYN_type},
    {"function", SYN_function},
    {"method", SYN_function},
    {"constructor", SYN_type},
    {"type", SYN_type},
    {"constant.numeric", SYN_number},
    {"constant", SYN_constant},
    {"variable.builtin", SYN_constant},
    {"variable.parameter", SYN_variable},
    {"variable", SYN_variable},
    {"property", SYN_property},
    {"field", SYN_property},
    {"operator", SYN_operator},
    {"punctuation.special", SYN_operator},
    {"punctuation", SYN_punctuation},
    {"delimiter", SYN_punctuation},
    {"label", SYN_label},
    {"tag", SYN_tag},
    {"attribute", SYN_attribute},
    {"text.title", SYN_title},
    {"text.emphasis", SYN_emphasis},
    {"text.strong", SYN_strong},
    {"text.uri", SYN_link},
    {"text.reference", SYN_link},
    {"text.literal", SYN_literal},
    // Lines a diff adds and removes, in the theme's colors for git.
    {"diff.plus", SYN_inserted},
    {"inserted", SYN_inserted},
    {"diff.minus", SYN_deleted},
    {"deleted", SYN_deleted},
    {"embedded", SYN_none},
    {"none", SYN_none},
};

// Names without a color, such as @spell or the @_helpers of predicates, leave
// what other captures painted.
static u8 style_for_capture(Str name) {
    // The longest prefix that ends at a dot (or at the end of the name) wins.
    u8 best = STYLE_IGNORED;
    usize best_len = 0;
    for (usize i = 0; i < ARRAY_LEN(k_capture_styles); i++) {
        Str prefix = str_from_cstr(k_capture_styles[i].prefix);
        if (!str_starts_with(name, prefix)) continue;
        if (name.len > prefix.len && name.ptr[prefix.len] != '.') continue;
        if (prefix.len > best_len) best = (u8)k_capture_styles[i].style, best_len = prefix.len;
    }
    return best;
}

static u32 capture_id(const TSQuery *q, const char *name) {
    u32 count = ts_query_capture_count(q);
    for (u32 i = 0; i < count; i++) {
        u32 len;
        const char *n = ts_query_capture_name_for_id(q, i, &len);
        if (len == strlen(name) && !memcmp(n, name, len)) return i;
    }
    return UINT32_MAX;
}

static void query_free(Query *query) {
    for (u32 i = 0; i < query->pattern_count; i++) {
        for (u32 k = 0; k < query->patterns[i].pred_count; k++) {
            regex_free(query->patterns[i].preds[k].regex);
            free(query->patterns[i].preds[k].strings);
        }
        free(query->patterns[i].preds);
    }
    free(query->patterns);
    free(query->capture_style);
    if (query->q) ts_query_delete(query->q);
    *query = (Query){0};
}

// A small signed integer, as #offset! takes: -99..99.
static bool small_int(Str s, i32 *out) {
    bool minus = s.len && s.ptr[0] == '-';
    Str digits = str_sub(s, minus, s.len);
    if (!digits.len || digits.len > 2) return false;
    i32 v = 0;
    for (usize i = 0; i < digits.len; i++) {
        if (digits.ptr[i] < '0' || digits.ptr[i] > '9') return false;
        v = v * 10 + (digits.ptr[i] - '0');
    }
    *out = minus ? -v : v;
    return true;
}

// Compiles a query and its predicates. Leaves query->q NULL on error.
static bool query_compile(const Language *lang, Query *query, Str source, const char *what) {
    *query = (Query){0};
    if (source.len == 0 || !lang->ts) return true;
    u32 error_offset;
    TSQueryError error;
    TSQuery *q = ts_query_new(lang->ts, source.ptr, (u32)source.len, &error_offset, &error);
    if (!q) {
        fprintf(stderr, "wye: %s query of %s: error %d at byte %u\n", what, lang->name, (int)error,
                error_offset);
        return false;
    }
    query->q = q;
    query->pattern_count = ts_query_pattern_count(q);
    query->patterns = calloc(MAX(query->pattern_count, 1), sizeof(PatternInfo));
    u32 captures = ts_query_capture_count(q);
    query->capture_style = calloc(MAX(captures, 1), 1);
    ASSERT(query->patterns && query->capture_style);
    for (u32 i = 0; i < captures; i++) {
        u32 len;
        const char *name = ts_query_capture_name_for_id(q, i, &len);
        query->capture_style[i] = style_for_capture((Str){name, len});
    }
    query->cap_fold = capture_id(q, "fold");
    query->cap_indent = capture_id(q, "indent");
    query->cap_item = capture_id(q, "item");
    query->cap_name = capture_id(q, "name");
    query->cap_parent = capture_id(q, "parent");
    query->cap_cell = capture_id(q, "cell");
    query->cap_content = capture_id(q, "injection.content");
    query->cap_language = capture_id(q, "injection.language");

    for (u32 p = 0; p < query->pattern_count; p++) {
        PatternInfo *info = &query->patterns[p];
        info->offset_capture = UINT32_MAX;
        u32 step_count;
        const TSQueryPredicateStep *steps = ts_query_predicates_for_pattern(q, p, &step_count);
        Array(Pred) preds = {0};
        for (u32 s = 0; s < step_count;) {
            // A predicate is: name, arguments..., Done.
            u32 end = s;
            while (end < step_count && steps[end].type != TSQueryPredicateStepTypeDone) end++;
            u32 argc = end - s;
            if (argc >= 1 && steps[s].type == TSQueryPredicateStepTypeString) {
                u32 len;
                const char *n = ts_query_string_value_for_id(q, steps[s].value_id, &len);
                Str name = {n, len};
#define ARG_STR(i) (steps[s + (i)].type == TSQueryPredicateStepTypeString)
#define ARG_CAP(i) (steps[s + (i)].type == TSQueryPredicateStepTypeCapture)
                Str values[32];
                u32 nvalues = 0;
                for (u32 a = 2; a < argc && nvalues < 32; a++) {
                    if (!ARG_STR(a)) continue;
                    u32 vl;
                    const char *v = ts_query_string_value_for_id(q, steps[s + a].value_id, &vl);
                    values[nvalues++] = (Str){v, vl};
                }
                // tree-sitter gives the name without its leading '#'.
                bool negate = str_starts_with(name, S("not-"));
                Str base = negate ? str_sub(name, 4, name.len) : name;
                Pred pred = {0};
                bool ok = false;
                if (argc >= 3 && ARG_CAP(1)) {
                    pred.capture = steps[s + 1].value_id;
                    if (str_eq(base, S("eq?"))) {
                        pred.kind = negate ? PRED_NOT_EQ : PRED_EQ;
                        if (ARG_CAP(2))
                            pred.with_capture = true, pred.other = steps[s + 2].value_id;
                        ok = true;
                    } else if (str_eq(base, S("match?")) && nvalues >= 1) {
                        pred.kind = negate ? PRED_NOT_MATCH : PRED_MATCH;
                        pred.regex = regex_compile(values[0], 0, NULL);
                        ok = pred.regex != NULL;
                    } else if (str_eq(base, S("any-of?"))) {
                        pred.kind = negate ? PRED_NOT_ANY_OF : PRED_ANY_OF;
                        ok = true;
                    } else if (str_eq(base, S("defined?")) && nvalues == 1) {
                        pred.kind = negate ? PRED_NOT_DEFINED : PRED_DEFINED;
                        ok = true;
                    }
                    if (ok && !pred.with_capture && pred.kind != PRED_MATCH &&
                        pred.kind != PRED_NOT_MATCH) {
                        pred.strings = malloc(MAX(nvalues, 1) * sizeof(Str));
                        ASSERT(pred.strings);
                        memcpy(pred.strings, values, nvalues * sizeof(Str));
                        pred.string_count = nvalues;
                    }
                    if (ok) array_push(&preds, pred);
                }
                // (#set! injection.language "name")
                if (str_eq(name, S("set!")) && argc == 3 && ARG_STR(1) && ARG_STR(2)) {
                    u32 kl, vl;
                    const char *k = ts_query_string_value_for_id(q, steps[s + 1].value_id, &kl);
                    const char *v = ts_query_string_value_for_id(q, steps[s + 2].value_id, &vl);
                    if (str_eq((Str){k, kl}, S("injection.language")))
                        info->injection_language = (Str){v, vl};
                    if (str_eq((Str){k, kl}, S("run.command"))) info->run_command = (Str){v, vl};
                    if (str_eq((Str){k, kl}, S("run.results"))) info->run_results = (Str){v, vl};
                    if (str_eq((Str){k, kl}, S("run.coverage"))) info->run_coverage = (Str){v, vl};
                    if (str_eq((Str){k, kl}, S("debug.config"))) info->debug_config = (Str){v, vl};
                }
                // (#offset! @capture start_row start_col end_row end_col), columns only.
                if (str_eq(name, S("offset!")) && argc == 6 && ARG_CAP(1) && ARG_STR(2) &&
                    ARG_STR(3) && ARG_STR(4) && ARG_STR(5)) {
                    i32 d[4];
                    bool numbers = true;
                    for (u32 k = 0; k < 4; k++) {
                        u32 vl;
                        const char *v =
                            ts_query_string_value_for_id(q, steps[s + 2 + k].value_id, &vl);
                        numbers &= small_int((Str){v, vl}, &d[k]);
                    }
                    if (numbers && d[0] == 0 && d[2] == 0) {
                        info->offset_capture = steps[s + 1].value_id;
                        info->offset_start = d[1];
                        info->offset_end = d[3];
                    }
                }
                if (str_eq(name, S("set!")) && argc == 2 && ARG_STR(1)) {
                    u32 kl;
                    const char *k = ts_query_string_value_for_id(q, steps[s + 1].value_id, &kl);
                    if (str_eq((Str){k, kl}, S("injection.combined")))
                        info->injection_combined = true;
                }
#undef ARG_STR
#undef ARG_CAP
            }
            s = end + 1;
        }
        info->preds = preds.items;
        info->pred_count = (u32)preds.len;
    }
    return true;
}

// --- registry -----------------------------------------------------------------

static char *dup_str(Str s) {
    char *p = malloc(s.len + 1);
    ASSERT(p);
    if (s.len) memcpy(p, s.ptr, s.len);
    p[s.len] = 0;
    return p;
}

static Language *language_new(Str name) {
    Language *lang = calloc(1, sizeof *lang);
    ASSERT(lang);
    snprintf(lang->name, sizeof lang->name, "%.*s", STR_ARG(name));
    lang->settings.use_tabs = -1;
    lang->builtin = -1;
    lang->ready = true;
    return lang;
}

static void language_free(Language *lang) {
    query_free(&lang->highlights);
    query_free(&lang->injections);
    query_free(&lang->folds);
    query_free(&lang->indents);
    query_free(&lang->outline);
    query_free(&lang->runnables);
    query_free(&lang->cells);
    query_free(&lang->locals);
    for (usize i = 0; i < lang->extensions.len; i++) free(lang->extensions.items[i]);
    for (usize i = 0; i < lang->filenames.len; i++) free(lang->filenames.items[i]);
    array_free(&lang->extensions);
    array_free(&lang->filenames);
    if (lang->library) dlclose(lang->library);
    free(lang);
}

// The grammars compiled into the executable and their queries, which CMake
// embeds from third_party/ and queries/ (see cmake/embed.cmake).
// clang-format off
#define GRAMMAR(name) const TSLanguage *tree_sitter_##name(void);
GRAMMAR(c)
GRAMMAR(cpp)
GRAMMAR(rust)
GRAMMAR(javascript)
GRAMMAR(typescript)
GRAMMAR(python)
GRAMMAR(bash)
GRAMMAR(json)
GRAMMAR(yaml)
GRAMMAR(toml)
GRAMMAR(sql)
GRAMMAR(markdown)
GRAMMAR(markdown_inline)
GRAMMAR(elixir)
GRAMMAR(erlang)
GRAMMAR(lua)
GRAMMAR(haskell)
GRAMMAR(ocaml)
GRAMMAR(ocaml_interface)
GRAMMAR(lean)
GRAMMAR(clojure)
GRAMMAR(gleam)
GRAMMAR(r)
GRAMMAR(roc)
GRAMMAR(ruby)
GRAMMAR(zig)
GRAMMAR(go)
GRAMMAR(gomod)
GRAMMAR(dockerfile)
GRAMMAR(caddyfile)
GRAMMAR(make)
GRAMMAR(css)
GRAMMAR(tsx)
GRAMMAR(scss)
GRAMMAR(less)
GRAMMAR(html)
GRAMMAR(cmake)
GRAMMAR(awk)
GRAMMAR(latex)
GRAMMAR(query)
GRAMMAR(racket)
GRAMMAR(asm)
GRAMMAR(commonlisp)
GRAMMAR(elisp)
GRAMMAR(scheme)
GRAMMAR(php)
GRAMMAR(objc)
GRAMMAR(fsharp)
GRAMMAR(fsharp_signature)
GRAMMAR(julia)
GRAMMAR(nim)
GRAMMAR(elm)
GRAMMAR(proto)
GRAMMAR(ada)
GRAMMAR(ini)
GRAMMAR(po)
GRAMMAR(diff)
GRAMMAR(gitcommit)
GRAMMAR(csv)
GRAMMAR(tsv)
GRAMMAR(java)
GRAMMAR(kotlin)
GRAMMAR(c_sharp)
GRAMMAR(swift)
GRAMMAR(prolog)
GRAMMAR(perl)
GRAMMAR(scala)
GRAMMAR(graphql)
GRAMMAR(hcl)
GRAMMAR(openscad)
GRAMMAR(pio)
GRAMMAR(ifc)
GRAMMAR(nix)
GRAMMAR(xml)
GRAMMAR(dtd)
#undef GRAMMAR
#define Q(lang, kind) extern const char k_query_##lang##_##kind[];
#define QUERIES(lang) Q(lang, highlights) Q(lang, folds) Q(lang, indents) Q(lang, outline)
QUERIES(c)
QUERIES(cpp)
QUERIES(rust)
QUERIES(javascript)
QUERIES(typescript)
QUERIES(python)
QUERIES(bash)
QUERIES(json)
QUERIES(yaml)
QUERIES(toml)
QUERIES(elixir)
QUERIES(erlang)
QUERIES(lua)
QUERIES(haskell)
QUERIES(ocaml)
Q(ocaml_interface, outline)
QUERIES(lean)
QUERIES(clojure)
QUERIES(gleam)
QUERIES(r)
QUERIES(roc)
QUERIES(ruby)
QUERIES(zig)
QUERIES(go)
QUERIES(gomod)
QUERIES(dockerfile)
QUERIES(caddyfile)
QUERIES(sql)
Q(sql_upstream, highlights)
Q(dockerfile, injections)
QUERIES(makefile)
Q(makefile, injections)
QUERIES(cmake)
QUERIES(awk)
QUERIES(css)
QUERIES(scss)
QUERIES(less)
QUERIES(html)
Q(html, injections)
Q(jsx, highlights)
Q(tsx, folds)
Q(tsx, indents)
Q(tsx, outline)
QUERIES(latex)
QUERIES(query)
QUERIES(racket)
QUERIES(asm)
QUERIES(commonlisp)
QUERIES(elisp)
QUERIES(lisp)
QUERIES(php)
Q(php, injections)
Q(php_upstream, highlights)
Q(ini_upstream, highlights)
Q(objc, highlights)
Q(objc, outline)
Q(fsharp, highlights)
Q(fsharp, folds)
Q(fsharp, indents)
Q(fsharp, outline)
Q(fsharp_signature, highlights)
Q(fsharp_signature, folds)
Q(fsharp_signature, indents)
Q(fsharp_signature, outline)
Q(julia, highlights)
Q(julia, folds)
Q(julia, indents)
Q(julia, outline)
Q(nim, highlights)
Q(nim, folds)
Q(nim, indents)
Q(nim, outline)
Q(elm, highlights)
Q(elm, folds)
Q(elm, indents)
Q(elm, outline)
Q(proto, highlights)
Q(proto, folds)
Q(proto, indents)
Q(proto, outline)
Q(ada, highlights)
Q(ada, folds)
Q(ada, indents)
Q(ada, outline)
Q(ini, highlights)
Q(ini, folds)
Q(ini, outline)
Q(po, highlights)
Q(diff, highlights)
Q(diff, folds)
Q(diff, outline)
Q(gitcommit, highlights)
Q(gitcommit, injections)
Q(csv, highlights)
Q(tsv, highlights)
Q(java, highlights)
Q(java, folds)
Q(java, indents)
Q(java, outline)
Q(kotlin, highlights)
Q(kotlin, folds)
Q(kotlin, indents)
Q(kotlin, outline)
Q(csharp, highlights)
Q(csharp, folds)
Q(csharp, indents)
Q(csharp, outline)
Q(swift, highlights)
Q(swift, folds)
Q(swift, indents)
Q(swift, outline)
Q(prolog, highlights)
Q(prolog, folds)
Q(prolog, indents)
Q(prolog, outline)
QUERIES(perl)
QUERIES(scala)
QUERIES(graphql)
QUERIES(hcl)
Q(terraform, highlights)
Q(arduino, highlights)
QUERIES(openscad)
Q(stl, highlights)
Q(stl, outline)
Q(step, highlights)
Q(step, folds)
Q(step, outline)
Q(pio, highlights)
Q(pio, injections)
Q(pio, folds)
Q(pio, outline)
QUERIES(nix)
QUERIES(xml)
QUERIES(dtd)
Q(latex, injections)
Q(elixir, injections)
Q(cpp, injections)
Q(rust, injections)
Q(javascript, injections)
Q(markdown, highlights)
Q(markdown, injections)
Q(markdown, folds)
Q(markdown, outline)
Q(markdown_inline, highlights)
#undef QUERIES
#undef Q
// clang-format on

typedef struct Builtin {
    const char *name;
    const TSLanguage *(*grammar)(void);
    const char *extensions; // space separated
    const char *filenames;
    // Some highlight queries build on another language's: C++ on C,
    // TypeScript on JavaScript; and Wye's few patterns for SQL on upstream's.
    // The base comes first, so the language's own patterns win.
    const char *highlights_base, *highlights;
    const char *injections, *folds, *indents, *outline;
    LanguageSettings settings;
} Builtin;

#define STD(lang) k_query_##lang##_folds, k_query_##lang##_indents, k_query_##lang##_outline

// What can be run from the gutter, for the languages that say.
extern const char k_query_makefile_runnables[];
extern const char k_query_latex_runnables[];
extern const char k_query_python_runnables[];
extern const char k_query_rust_runnables[];
extern const char k_query_go_runnables[];
extern const char k_query_javascript_runnables[];
extern const char k_query_python_cells[];
static const char *builtin_cells(const char *name) {
    return !strcmp(name, "python") ? k_query_python_cells : "";
}

static const char *builtin_runnables(const char *name) {
    if (!strcmp(name, "makefile")) return k_query_makefile_runnables;
    if (!strcmp(name, "latex")) return k_query_latex_runnables;
    if (!strcmp(name, "python")) return k_query_python_runnables;
    if (!strcmp(name, "rust")) return k_query_rust_runnables;
    if (!strcmp(name, "go")) return k_query_go_runnables;
    if (!strcmp(name, "javascript") || !strcmp(name, "typescript") || !strcmp(name, "tsx"))
        return k_query_javascript_runnables;
    return "";
}
// The names a file defines, for the languages whose colors depend on them.
extern const char k_query_racket_locals[];
static const char *builtin_locals(const char *name) {
    return !strcmp(name, "racket") ? k_query_racket_locals : "";
}
// Highlight patterns after the language's own: JSX's, for the grammars that have its nodes.
static const char *builtin_highlights_more(const char *name) {
    if (!strcmp(name, "arduino")) return k_query_arduino_highlights;
    return !strcmp(name, "javascript") || !strcmp(name, "tsx") ? k_query_jsx_highlights : "";
}
#define UNSET {.use_tabs = -1}

static const Builtin k_builtin[] = {
    {"c", tree_sitter_c, "c h inc", "", "", k_query_c_highlights, "", STD(c), UNSET},
    {"cpp", tree_sitter_cpp,
     "cc cpp cxx c++ hpp hh hxx h++ cppm ixx ccm cxxm c++m mpp ipp tpp txx inl", "",
     k_query_c_highlights, k_query_cpp_highlights, k_query_cpp_injections, STD(cpp), UNSET},
    // A sketch is C++ that the Arduino tools complete with the core's header and prototypes;
    // C++'s colors, with Arduino's over them (builtin_highlights_more).
    {"arduino",
     tree_sitter_cpp,
     "ino",
     "",
     k_query_c_highlights,
     k_query_cpp_highlights,
     k_query_cpp_injections,
     STD(cpp),
     {.indent_width = 2, .use_tabs = 0}},
    {"rust",
     tree_sitter_rust,
     "rs",
     "",
     "",
     k_query_rust_highlights,
     k_query_rust_injections,
     STD(rust),
     {.indent_width = 4, .use_tabs = 0}},
    {"javascript",
     tree_sitter_javascript,
     "js mjs cjs jsx",
     "",
     "",
     k_query_javascript_highlights,
     k_query_javascript_injections,
     STD(javascript),
     {.indent_width = 2, .use_tabs = 0}},
    {"typescript",
     tree_sitter_typescript,
     "ts mts cts",
     "",
     k_query_javascript_highlights,
     k_query_typescript_highlights,
     k_query_javascript_injections,
     STD(typescript),
     {.indent_width = 2, .use_tabs = 0}},
    // TypeScript with JSX: its own grammar, TypeScript's queries and JSX's colors.
    {"tsx",
     tree_sitter_tsx,
     "tsx",
     "",
     k_query_javascript_highlights,
     k_query_typescript_highlights,
     k_query_javascript_injections,
     STD(tsx),
     {.indent_width = 2, .use_tabs = 0}},
    {"python",
     tree_sitter_python,
     "py pyi",
     "",
     "",
     k_query_python_highlights,
     "",
     STD(python),
     {.indent_width = 4, .use_tabs = 0}},
    {"bash", tree_sitter_bash, "sh bash zsh", ".bashrc .bash_profile .zshrc .profile", "",
     k_query_bash_highlights, "", STD(bash), UNSET},
    {"json", tree_sitter_json, "json", "", "", k_query_json_highlights, "", STD(json), UNSET},
    // JSON with comments. The same grammar, but its language server allows them.
    {"jsonc", tree_sitter_json, "jsonc code-workspace",
     "jsconfig.json devcontainer.json .eslintrc.json .swcrc", "", k_query_json_highlights, "",
     STD(json), UNSET},
    // JSON Lines: one value per line. JSON's grammar reads a sequence of values; no language
    // server, since JSON's would flag every value after the first.
    {"jsonl", tree_sitter_json, "jsonl ndjson", "", "", k_query_json_highlights, "", STD(json),
     UNSET},
    {"yaml",
     tree_sitter_yaml,
     "yml yaml",
     "",
     "",
     k_query_yaml_highlights,
     "",
     STD(yaml),
     {.indent_width = 2, .use_tabs = 0}},
    {"toml", tree_sitter_toml, "toml", "Cargo.lock uv.lock poetry.lock pdm.lock", "",
     k_query_toml_highlights, "", STD(toml), UNSET},
    {"elixir",
     tree_sitter_elixir,
     "ex exs",
     "mix.lock",
     "",
     k_query_elixir_highlights,
     k_query_elixir_injections,
     STD(elixir),
     {.indent_width = 2, .use_tabs = 0}},
    {"erlang",
     tree_sitter_erlang,
     "erl hrl escript",
     "",
     "",
     k_query_erlang_highlights,
     "",
     STD(erlang),
     {.indent_width = 4, .use_tabs = 0}},
    {"lua",
     tree_sitter_lua,
     "lua rockspec luau",
     ".luacheckrc",
     "",
     k_query_lua_highlights,
     "",
     STD(lua),
     {.indent_width = 4, .use_tabs = 0}},
    {"haskell",
     tree_sitter_haskell,
     "hs lhs hsc",
     "",
     "",
     k_query_haskell_highlights,
     "",
     STD(haskell),
     {.indent_width = 2, .use_tabs = 0}},
    {"ocaml",
     tree_sitter_ocaml,
     "ml",
     ".ocamlinit",
     "",
     k_query_ocaml_highlights,
     "",
     STD(ocaml),
     {.indent_width = 2, .use_tabs = 0}},
    {"ocaml_interface",
     tree_sitter_ocaml_interface,
     "mli",
     "",
     "",
     k_query_ocaml_highlights,
     "",
     k_query_ocaml_folds,
     k_query_ocaml_indents,
     k_query_ocaml_interface_outline,
     {.indent_width = 2, .use_tabs = 0}},
    {"lean",
     tree_sitter_lean,
     "lean",
     "",
     "",
     k_query_lean_highlights,
     "",
     STD(lean),
     {.indent_width = 2, .use_tabs = 0}},
    {"latex", tree_sitter_latex, "tex sty cls ltx dtx", "", "", k_query_latex_highlights,
     k_query_latex_injections, STD(latex), UNSET},
    // .psql and .pgsql are PostgreSQL scripts, one of the dialects the grammar reads.
    {"sql", tree_sitter_sql, "sql psql pgsql", "", k_query_sql_upstream_highlights,
     k_query_sql_highlights, "", STD(sql), UNSET},
    // .livemd is a Livebook notebook: Markdown whose code cells are Elixir blocks.
    {"markdown", tree_sitter_markdown, "md markdown livemd", "", "", k_query_markdown_highlights,
     k_query_markdown_injections, k_query_markdown_folds, "", k_query_markdown_outline, UNSET},
    {"markdown_inline", tree_sitter_markdown_inline, "", "", "", k_query_markdown_inline_highlights,
     "", "", "", "", UNSET},
    {"clojure",
     tree_sitter_clojure,
     "clj cljs cljc cljd edn bb",
     "",
     "",
     k_query_clojure_highlights,
     "",
     STD(clojure),
     {.indent_width = 2, .use_tabs = 0}},
    {"gleam",
     tree_sitter_gleam,
     "gleam",
     "",
     "",
     k_query_gleam_highlights,
     "",
     STD(gleam),
     {.indent_width = 2, .use_tabs = 0}},
    {"r",
     tree_sitter_r,
     "r R",
     ".Rprofile",
     "",
     k_query_r_highlights,
     "",
     STD(r),
     {.indent_width = 2, .use_tabs = 0}},
    {"roc",
     tree_sitter_roc,
     "roc",
     "",
     "",
     k_query_roc_highlights,
     "",
     STD(roc),
     {.indent_width = 4, .use_tabs = 0}},
    {"ruby",
     tree_sitter_ruby,
     "rb rake gemspec ru podspec",
     "Gemfile Rakefile Guardfile Vagrantfile Podfile Brewfile .irbrc .pryrc",
     "",
     k_query_ruby_highlights,
     "",
     STD(ruby),
     {.indent_width = 2, .use_tabs = 0}},
    {"zig",
     tree_sitter_zig,
     "zig zon",
     "",
     "",
     k_query_zig_highlights,
     "",
     STD(zig),
     {.indent_width = 4, .use_tabs = 0}},
    {"go", tree_sitter_go, "go", "", "", k_query_go_highlights, "", STD(go), {.use_tabs = 1}},
    {"gomod",
     tree_sitter_gomod,
     "",
     "go.mod",
     "",
     k_query_gomod_highlights,
     "",
     STD(gomod),
     {.use_tabs = 1}},
    {"dockerfile", tree_sitter_dockerfile, "dockerfile docker", "Dockerfile Containerfile", "",
     k_query_dockerfile_highlights, k_query_dockerfile_injections, STD(dockerfile), UNSET},
    // Caddy's own formatter indents with tabs.
    {"caddyfile",
     tree_sitter_caddyfile,
     "caddyfile caddy",
     "Caddyfile",
     "",
     k_query_caddyfile_highlights,
     "",
     STD(caddyfile),
     {.use_tabs = 1}},
    {"css",
     tree_sitter_css,
     "css",
     "",
     "",
     k_query_css_highlights,
     "",
     STD(css),
     {.indent_width = 2, .use_tabs = 0}},
    // SCSS's and Less's highlight queries add to CSS's, as their grammars extend it.
    {"scss",
     tree_sitter_scss,
     "scss",
     "",
     k_query_css_highlights,
     k_query_scss_highlights,
     "",
     STD(scss),
     {.indent_width = 2, .use_tabs = 0}},
    {"less",
     tree_sitter_less,
     "less",
     "",
     k_query_css_highlights,
     k_query_less_highlights,
     "",
     STD(less),
     {.indent_width = 2, .use_tabs = 0}},
    {"html",
     tree_sitter_html,
     "html htm xhtml",
     "",
     "",
     k_query_html_highlights,
     k_query_html_injections,
     STD(html),
     {.indent_width = 2, .use_tabs = 0}},
    {"cmake",
     tree_sitter_cmake,
     "cmake",
     "CMakeLists.txt",
     "",
     k_query_cmake_highlights,
     "",
     STD(cmake),
     {.indent_width = 2, .use_tabs = 0}},
    {"awk",
     tree_sitter_awk,
     "awk gawk mawk nawk",
     "",
     "",
     k_query_awk_highlights,
     "",
     STD(awk),
     {.indent_width = 4, .use_tabs = 0}},
    // Tree-sitter's queries, the .scm files of grammars and of Wye itself.
    {"query",
     tree_sitter_query,
     "scm",
     "",
     "",
     k_query_query_highlights,
     "",
     STD(query),
     {.indent_width = 2, .use_tabs = 0}},
    {"racket",
     tree_sitter_racket,
     "rkt rktl rktd scrbl",
     "",
     "",
     k_query_racket_highlights,
     "",
     STD(racket),
     {.indent_width = 2, .use_tabs = 0}},
    // One loose grammar for the assemblers of several architectures; the comment Toggle Comment
    // writes is GNU as's, which `.s` and `.S` files use.
    {"asm", tree_sitter_asm, "s S asm", "", "", k_query_asm_highlights, "", STD(asm), UNSET},
    {"commonlisp",
     tree_sitter_commonlisp,
     "lisp lsp cl asd",
     ".sbclrc",
     "",
     k_query_commonlisp_highlights,
     "",
     STD(commonlisp),
     {.indent_width = 2, .use_tabs = 0}},
    {"elisp",
     tree_sitter_elisp,
     "el",
     ".emacs _emacs Cask Eask",
     "",
     k_query_elisp_highlights,
     "",
     STD(elisp),
     {.indent_width = 2, .use_tabs = 0}},
    // The Lisp family's dialects without a grammar of their own, read as Scheme reads them.
    {"lisp",
     tree_sitter_scheme,
     "ss sls sld sps fnl hy lfe arc sexp",
     "",
     "",
     k_query_lisp_highlights,
     "",
     STD(lisp),
     {.indent_width = 2, .use_tabs = 0}},
    // PHP inside HTML: the text around <?php ... ?> is injected as HTML.
    {"php",
     tree_sitter_php,
     "php phtml php3 php4 php5 php7 phps",
     "",
     k_query_php_upstream_highlights,
     k_query_php_highlights,
     k_query_php_injections,
     STD(php),
     {.indent_width = 4, .use_tabs = 0}},
    // KEY=value files, read as the shell would read them.
    {"dotenv", tree_sitter_bash, "env", ".env", "", k_query_bash_highlights, "", STD(bash), UNSET},
    {"objc", tree_sitter_objc, "m mm", "", k_query_c_highlights, k_query_objc_highlights, "",
     k_query_c_folds, k_query_c_indents, k_query_objc_outline, UNSET},
    {"fsharp",
     tree_sitter_fsharp,
     "fs fsx",
     "",
     "",
     k_query_fsharp_highlights,
     "",
     k_query_fsharp_folds,
     k_query_fsharp_indents,
     k_query_fsharp_outline,
     {.indent_width = 4, .use_tabs = 0}},
    // Signature files have a grammar of their own, which upstream's highlights do not fit.
    {"fsharp_signature",
     tree_sitter_fsharp_signature,
     "fsi",
     "",
     "",
     k_query_fsharp_signature_highlights,
     "",
     STD(fsharp_signature),
     {.indent_width = 4, .use_tabs = 0}},
    {"julia",
     tree_sitter_julia,
     "jl",
     "",
     "",
     k_query_julia_highlights,
     "",
     k_query_julia_folds,
     k_query_julia_indents,
     k_query_julia_outline,
     {.indent_width = 4, .use_tabs = 0}},
    {"nim",
     tree_sitter_nim,
     "nim nims nimble",
     "",
     "",
     k_query_nim_highlights,
     "",
     k_query_nim_folds,
     k_query_nim_indents,
     k_query_nim_outline,
     {.indent_width = 2, .use_tabs = 0}},
    {"elm",
     tree_sitter_elm,
     "elm",
     "",
     "",
     k_query_elm_highlights,
     "",
     k_query_elm_folds,
     k_query_elm_indents,
     k_query_elm_outline,
     {.indent_width = 4, .use_tabs = 0}},
    {"proto",
     tree_sitter_proto,
     "proto",
     "",
     "",
     k_query_proto_highlights,
     "",
     k_query_proto_folds,
     k_query_proto_indents,
     k_query_proto_outline,
     {.indent_width = 2, .use_tabs = 0}},
    {"ada",
     tree_sitter_ada,
     "adb ads ada",
     "",
     "",
     k_query_ada_highlights,
     "",
     k_query_ada_folds,
     k_query_ada_indents,
     k_query_ada_outline,
     {.indent_width = 3, .use_tabs = 0}},
    {"ini", tree_sitter_ini, "ini cfg",
     ".editorconfig .gitconfig .gitmodules .npmrc .flake8 .pylintrc .coveragerc",
     k_query_ini_upstream_highlights, k_query_ini_highlights, "", k_query_ini_folds, "",
     k_query_ini_outline, UNSET},
    // Gettext's translations: a template (.pot) and the catalog of each language (.po).
    {"po", tree_sitter_po, "po pot", "", "", k_query_po_highlights, "", "", "", "", UNSET},
    {"diff", tree_sitter_diff, "diff patch", "", "", k_query_diff_highlights, "",
     k_query_diff_folds, "", k_query_diff_outline, UNSET},
    {"gitcommit", tree_sitter_gitcommit, "", "COMMIT_EDITMSG MERGE_MSG TAG_EDITMSG SQUASH_MSG", "",
     k_query_gitcommit_highlights, k_query_gitcommit_injections, "", "", "", UNSET},
    {"csv", tree_sitter_csv, "csv", "", "", k_query_csv_highlights, "", "", "", "", UNSET},
    {"tsv", tree_sitter_tsv, "tsv", "", "", k_query_tsv_highlights, "", "", "", "", UNSET},
    {"java",
     tree_sitter_java,
     "java",
     "",
     "",
     k_query_java_highlights,
     "",
     k_query_java_folds,
     k_query_java_indents,
     k_query_java_outline,
     {.indent_width = 4, .use_tabs = 0}},
    {"kotlin",
     tree_sitter_kotlin,
     "kt kts",
     "",
     "",
     k_query_kotlin_highlights,
     "",
     k_query_kotlin_folds,
     k_query_kotlin_indents,
     k_query_kotlin_outline,
     {.indent_width = 4, .use_tabs = 0}},
    {"csharp",
     tree_sitter_c_sharp,
     "cs csx",
     "",
     "",
     k_query_csharp_highlights,
     "",
     k_query_csharp_folds,
     k_query_csharp_indents,
     k_query_csharp_outline,
     {.indent_width = 4, .use_tabs = 0}},
    {"swift",
     tree_sitter_swift,
     "swift",
     "",
     "",
     k_query_swift_highlights,
     "",
     k_query_swift_folds,
     k_query_swift_indents,
     k_query_swift_outline,
     {.indent_width = 4, .use_tabs = 0}},
    {"prolog",
     tree_sitter_prolog,
     "pro prolog",
     "",
     "",
     k_query_prolog_highlights,
     "",
     k_query_prolog_folds,
     k_query_prolog_indents,
     k_query_prolog_outline,
     {.indent_width = 4, .use_tabs = 0}},
    // `.pl` is Perl's: far more files with that name are Perl than Prolog.
    {"perl",
     tree_sitter_perl,
     "pl pm t pod psgi PL",
     "cpanfile",
     "",
     k_query_perl_highlights,
     "",
     STD(perl),
     {.indent_width = 4, .use_tabs = 0}},
    {"scala",
     tree_sitter_scala,
     "scala sc sbt",
     "",
     "",
     k_query_scala_highlights,
     "",
     k_query_scala_folds,
     k_query_scala_indents,
     k_query_scala_outline,
     {.indent_width = 2, .use_tabs = 0}},
    {"graphql",
     tree_sitter_graphql,
     "graphql graphqls gql",
     "",
     "",
     k_query_graphql_highlights,
     "",
     k_query_graphql_folds,
     k_query_graphql_indents,
     k_query_graphql_outline,
     {.indent_width = 2, .use_tabs = 0}},
    {"hcl",
     tree_sitter_hcl,
     "hcl nomad",
     ".terraformrc terraform.rc",
     "",
     k_query_hcl_highlights,
     "",
     k_query_hcl_folds,
     k_query_hcl_indents,
     k_query_hcl_outline,
     {.indent_width = 2, .use_tabs = 0}},
    {"openscad",
     tree_sitter_openscad,
     "scad",
     "",
     "",
     k_query_openscad_highlights,
     "",
     k_query_openscad_folds,
     k_query_openscad_indents,
     k_query_openscad_outline,
     {.indent_width = 4, .use_tabs = 0}},
    // The PIO assembly of the Raspberry Pi Pico, with the C or Python of "% c-sdk {" blocks.
    {"pio",
     tree_sitter_pio,
     "pio",
     "",
     "",
     k_query_pio_highlights,
     k_query_pio_injections,
     k_query_pio_folds,
     "",
     k_query_pio_outline,
     {.indent_width = 4, .use_tabs = 0}},
    // ASCII STL, a line per command to Bash's grammar: "facet normal 0 0 1", "vertex 1 2 3".
    {"stl", tree_sitter_bash, "stl", "", "", k_query_stl_highlights, "", "", "",
     k_query_stl_outline, UNSET},
    // A file of ISO 10303-21, which STEP models and IFC buildings are both written in: the
    // grammar is the one made for IFC.
    {"step", tree_sitter_ifc, "step stp p21 ifc", "", "", k_query_step_highlights, "",
     k_query_step_folds, "", k_query_step_outline, UNSET},
    // Terraform's files are HCL; its own colors go over HCL's.
    {"terraform",
     tree_sitter_hcl,
     "tf tfvars",
     "",
     k_query_hcl_highlights,
     k_query_terraform_highlights,
     "",
     k_query_hcl_folds,
     k_query_hcl_indents,
     k_query_hcl_outline,
     {.indent_width = 2, .use_tabs = 0}},
    {"nix",
     tree_sitter_nix,
     "nix",
     "",
     "",
     k_query_nix_highlights,
     "",
     STD(nix),
     {.indent_width = 2, .use_tabs = 0}},
    {"xml",
     tree_sitter_xml,
     "xml xsd xsl xslt svg plist rss atom xaml axaml csproj fsproj vbproj vcxproj proj shproj "
     "projitems sqlproj props targets slnx nuspec pubxml runsettings ruleset resx wsdl xib "
     "storyboard",
     // Maven's project, and .NET's configuration files: not every *.config is XML.
     "pom.xml app.config App.config web.config Web.config nuget.config NuGet.config NuGet.Config "
     "packages.config",
     "",
     k_query_xml_highlights,
     "",
     STD(xml),
     {.indent_width = 2, .use_tabs = 0}},
    // Document type definitions on their own; XML's grammar reads one inside <!DOCTYPE>.
    {"dtd",
     tree_sitter_dtd,
     "dtd ent",
     "",
     "",
     k_query_dtd_highlights,
     "",
     STD(dtd),
     {.indent_width = 2, .use_tabs = 0}},
    // make requires tabs.
    {"makefile",
     tree_sitter_make,
     "mk make",
     "Makefile makefile GNUmakefile",
     "",
     k_query_makefile_highlights,
     k_query_makefile_injections,
     STD(makefile),
     {.tab_width = 8, .indent_width = 8, .use_tabs = 1}},
};

static void add_words(Words *out, const char *words) {
    Str rest = str_from_cstr(words);
    while (rest.len) {
        usize sp = str_find_char(rest, ' ');
        Str word = str_sub(rest, 0, sp == STR_NPOS ? rest.len : sp);
        if (word.len) array_push(out, dup_str(word));
        rest = sp == STR_NPOS ? (Str){0} : str_sub(rest, sp + 1, rest.len);
    }
}

// Compiles a built-in language's queries the first time it is asked for:
// doing all of them at start-up would cost a noticeable fraction of a second.
// May be called from a parse job (for an injected language), hence the lock.
static void language_prepare(const LanguageRegistry *reg_, const Language *lang_) {
    LanguageRegistry *reg = (LanguageRegistry *)reg_;
    Language *lang = (Language *)lang_;
    if (!lang) return;
    pthread_mutex_lock(&reg->mutex);
    if (!lang->ready) {
        const Builtin *b = &k_builtin[lang->builtin];
        // Base, own and further highlights are one query, in that order.
        const char *more = builtin_highlights_more(b->name);
        usize base_len = strlen(b->highlights_base), own_len = strlen(b->highlights),
              more_len = strlen(more);
        char *joined = malloc(base_len + own_len + more_len + 3);
        ASSERT(joined);
        memcpy(joined, b->highlights_base, base_len);
        joined[base_len] = '\n';
        memcpy(joined + base_len + 1, b->highlights, own_len);
        joined[base_len + 1 + own_len] = '\n';
        memcpy(joined + base_len + own_len + 2, more, more_len + 1);
        bool ok = query_compile(lang, &lang->highlights,
                                (Str){joined, base_len + own_len + more_len + 2}, "highlights");
        free(joined);
        ok &= query_compile(lang, &lang->injections, str_from_cstr(b->injections), "injections");
        ok &= query_compile(lang, &lang->folds, str_from_cstr(b->folds), "folds");
        ok &= query_compile(lang, &lang->indents, str_from_cstr(b->indents), "indents");
        ok &= query_compile(lang, &lang->outline, str_from_cstr(b->outline), "outline");
        ok &= query_compile(lang, &lang->runnables, str_from_cstr(builtin_runnables(b->name)),
                            "runnables");
        ok &= query_compile(lang, &lang->cells, str_from_cstr(builtin_cells(b->name)), "cells");
        ok &= query_compile(lang, &lang->locals, str_from_cstr(builtin_locals(b->name)), "locals");
        reg->query_errors += !ok;
        lang->ready = true;
    }
    pthread_mutex_unlock(&reg->mutex);
}

// What Toggle Comment uses for each built-in language: the line comment, then
// the block comment's two halves.
static const struct {
    const char *name, *line, *open, *close;
} k_comments[] = {
    {"c", "//", "/*", "*/"},
    {"cpp", "//", "/*", "*/"},
    {"arduino", "//", "/*", "*/"},
    {"rust", "//", "/*", "*/"},
    {"javascript", "//", "/*", "*/"},
    {"typescript", "//", "/*", "*/"},
    {"tsx", "//", "/*", "*/"},
    {"scss", "//", "/*", "*/"},
    {"less", "//", "/*", "*/"},
    {"html", "", "<!--", "-->"},
    {"xml", "", "<!--", "-->"},
    {"dtd", "", "<!--", "-->"},
    {"go", "//", "/*", "*/"},
    {"jsonc", "//", "/*", "*/"},
    {"css", "", "/*", "*/"},
    {"zig", "//", "", ""},
    {"gleam", "//", "", ""},
    {"gomod", "//", "", ""},
    {"python", "#", "", ""},
    {"bash", "#", "", ""},
    {"yaml", "#", "", ""},
    {"toml", "#", "", ""},
    {"elixir", "#", "", ""},
    {"r", "#", "", ""},
    {"roc", "#", "", ""},
    {"ruby", "#", "", ""},
    {"nix", "#", "/*", "*/"},
    {"dockerfile", "#", "", ""},
    {"caddyfile", "#", "", ""},
    {"awk", "#", "", ""},
    {"makefile", "#", "", ""},
    {"cmake", "#", "#[[", "]]"},
    {"erlang", "%", "", ""},
    {"clojure", ";", "", ""},
    {"query", ";", "", ""},
    {"racket", ";", "#|", "|#"},
    {"asm", "#", "/*", "*/"},
    {"commonlisp", ";", "#|", "|#"},
    {"elisp", ";", "", ""},
    {"lisp", ";", "#|", "|#"},
    {"php", "//", "/*", "*/"},
    {"objc", "//", "/*", "*/"},
    {"fsharp", "//", "(*", "*)"},
    {"fsharp_signature", "//", "(*", "*)"},
    {"julia", "#", "#=", "=#"},
    {"nim", "#", "#[", "]#"},
    {"elm", "--", "{-", "-}"},
    {"proto", "//", "/*", "*/"},
    {"ada", "--", "", ""},
    {"ini", ";", "", ""},
    {"po", "#", "", ""},
    {"gitcommit", "#", "", ""},
    {"java", "//", "/*", "*/"},
    {"kotlin", "//", "/*", "*/"},
    {"csharp", "//", "/*", "*/"},
    {"swift", "//", "/*", "*/"},
    {"prolog", "%", "/*", "*/"},
    {"perl", "#", "", ""},
    {"scala", "//", "/*", "*/"},
    {"graphql", "#", "", ""},
    {"hcl", "#", "/*", "*/"},
    {"terraform", "#", "/*", "*/"},
    {"openscad", "//", "/*", "*/"},
    {"pio", ";", "/*", "*/"},
    {"step", "", "/*", "*/"},
    {"dotenv", "#", "", ""},
    {"lua", "--", "--[[", "]]"},
    {"haskell", "--", "{-", "-}"},
    {"lean", "--", "/-", "-/"},
    {"ocaml", "", "(*", "*)"},
    {"ocaml_interface", "", "(*", "*)"},
    {"markdown", "", "<!--", "-->"},
    {"latex", "%", "", ""},
    {"sql", "--", "/*", "*/"},
};

static void set_comments(LanguageSettings *s, const char *line, const char *open,
                         const char *close) {
    snprintf(s->line_comment, sizeof s->line_comment, "%s", line);
    snprintf(s->block_comment[0], sizeof s->block_comment[0], "%s", open);
    snprintf(s->block_comment[1], sizeof s->block_comment[1], "%s", close);
}

static bool marker_ok(Str s) {
    if (!s.len || s.len >= 8) return false;
    for (usize i = 0; i < s.len; i++)
        if (s.ptr[i] == '\n' || s.ptr[i] == '\r') return false;
    return true;
}

void language_read_comments(LanguageSettings *s, const JsonValue *object) {
    Str line = json_str(json_get(object, "line_comment"), S(""));
    if (marker_ok(line)) snprintf(s->line_comment, sizeof s->line_comment, "%.*s", STR_ARG(line));
    const JsonValue *block = json_get(object, "block_comment");
    Str open = json_str(json_at(block, 0), S("")), close = json_str(json_at(block, 1), S(""));
    if (marker_ok(open) && marker_ok(close)) {
        snprintf(s->block_comment[0], sizeof s->block_comment[0], "%.*s", STR_ARG(open));
        snprintf(s->block_comment[1], sizeof s->block_comment[1], "%.*s", STR_ARG(close));
    }
}

LanguageRegistry *registry_new(bool builtin) {
    LanguageRegistry *reg = calloc(1, sizeof *reg);
    ASSERT(reg);
    pthread_mutex_init(&reg->mutex, NULL);
    for (usize i = 0; builtin && i < ARRAY_LEN(k_builtin); i++) {
        const Builtin *b = &k_builtin[i];
        Language *lang = language_new(str_from_cstr(b->name));
        lang->ts = b->grammar ? b->grammar() : NULL;
        lang->settings = b->settings;
        for (usize k = 0; k < ARRAY_LEN(k_comments); k++)
            if (!strcmp(k_comments[k].name, b->name))
                set_comments(&lang->settings, k_comments[k].line, k_comments[k].open,
                             k_comments[k].close);
        lang->defaults = lang->settings;
        add_words(&lang->extensions, b->extensions);
        add_words(&lang->filenames, b->filenames);
        lang->builtin = (int)i;
        lang->ready = false;
        array_push(&reg->langs, lang);
    }
    return reg;
}

void registry_free(LanguageRegistry *reg) {
    if (!reg) return;
    for (usize i = 0; i < reg->langs.len; i++) language_free(reg->langs.items[i]);
    for (usize i = 0; i < reg->retired.len; i++) language_free(reg->retired.items[i]);
    array_free(&reg->langs);
    array_free(&reg->retired);
    pthread_mutex_destroy(&reg->mutex);
    free(reg);
}

static Language *find_mut(const LanguageRegistry *reg, Str name) {
    for (usize i = 0; i < reg->langs.len; i++)
        if (str_eq(str_from_cstr(reg->langs.items[i]->name), name)) return reg->langs.items[i];
    return NULL;
}

// Languages come and go at run time (extensions) while background parses
// look them up: the list is read and changed under the mutex.
static void list_lock(const LanguageRegistry *reg) {
    pthread_mutex_lock(&((LanguageRegistry *)reg)->mutex);
}
static void list_unlock(const LanguageRegistry *reg) {
    pthread_mutex_unlock(&((LanguageRegistry *)reg)->mutex);
}

// Languages whose quotes are not the usual " and '.
static const struct {
    const char *name, *pairs;
} k_pairs[] = {
    {"markdown", "([{\"'`"}, {"javascript", "([{\"'`"}, {"typescript", "([{\"'`"},
    {"tsx", "([{\"'`"},      {"bash", "([{\"'`"},       {"go", "([{\"'`"},
    {"kotlin", "([{\"'`"},   {"scala", "([{\"'`"},      {"sql", "([{\"'`"},
    {"r", "([{\"'`"},        {"perl", "([{\"'`"},       {"ruby", "([{\"'`"},
    {"php", "([{\"'`"},      {"julia", "([{\"'`"},      {"nim", "([{\"'`"},
    {"haskell", "([{\"`"},   {"fsharp", "([{\"`"},      {"fsharp_signature", "([{\"`"},
    {"rust", "([{\""},       {"ocaml", "([{\""},        {"ocaml_interface", "([{\""},
    {"clojure", "([{\""},    {"racket", "([{\""},       {"commonlisp", "([{\""},
    {"elisp", "([{\""},      {"lisp", "([{\""},         {"latex", "([{"},
};

Str language_pairs(const Language *lang) {
    for (usize i = 0; lang && i < ARRAY_LEN(k_pairs); i++)
        if (!strcmp(lang->name, k_pairs[i].name)) return str_from_cstr(k_pairs[i].pairs);
    return S("([{\"'");
}

const Language *registry_find(const LanguageRegistry *reg, Str name) {
    list_lock(reg);
    const Language *lang = find_mut(reg, name);
    list_unlock(reg);
    language_prepare(reg, lang);
    return lang;
}

// Settings files of editors and of TypeScript, which may have comments.
static bool allows_comments(Str path, Str file) {
    static const char *const folders[] = {".wye/", ".vscode/", ".config/wye/"};
    for (usize i = 0; i < ARRAY_LEN(folders); i++) {
        Str f = str_from_cstr(folders[i]);
        usize at = str_find(path, f);
        if (at != STR_NPOS && (at == 0 || path.ptr[at - 1] == '/')) return true;
    }
    return str_starts_with(file, S("tsconfig."));
}

static char ascii_lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool eq_nocase(Str a, Str b) {
    if (a.len != b.len) return false;
    for (usize i = 0; i < a.len; i++)
        if (ascii_lower(a.ptr[i]) != ascii_lower(b.ptr[i])) return false;
    return true;
}

static bool name_matches(Str a, const char *b, bool nocase) {
    return nocase ? eq_nocase(a, str_from_cstr(b)) : str_eq(a, str_from_cstr(b));
}

// The language that claims the file's name or its extension; later registrations win, so a
// loaded grammar can replace a built-in one.
static const Language *by_name(const LanguageRegistry *reg, Str file, Str ext, bool nocase) {
    for (usize i = reg->langs.len; i-- > 0;) {
        const Language *lang = reg->langs.items[i];
        bool match = false;
        for (usize k = 0; k < lang->filenames.len; k++)
            match |= name_matches(file, lang->filenames.items[k], nocase);
        for (usize k = 0; ext.len && k < lang->extensions.len; k++)
            match |= name_matches(ext, lang->extensions.items[k], nocase);
        if (match) return lang;
    }
    return NULL;
}

// The language that claims `known` as a whole file name.
static const Language *by_file_name(const LanguageRegistry *reg, Str known, bool nocase) {
    for (usize i = reg->langs.len; i-- > 0;) {
        const Language *lang = reg->langs.items[i];
        for (usize k = 0; k < lang->filenames.len; k++)
            if (name_matches(known, lang->filenames.items[k], nocase)) return lang;
    }
    return NULL;
}

static const Language *for_path(const LanguageRegistry *reg, Str path) {
    usize slash = STR_NPOS, dot = STR_NPOS;
    for (usize i = 0; i < path.len; i++) {
        if (path.ptr[i] == '/')
            slash = i, dot = STR_NPOS;
        else if (path.ptr[i] == '.')
            dot = i;
    }
    Str file = slash == STR_NPOS ? path : str_sub(path, slash + 1, path.len);
    Str ext = dot == STR_NPOS ? (Str){0} : str_sub(path, dot + 1, path.len);
    // Case counts first, so that ".C" (C++) and ".c" (C), ".R" and ".r" can differ.
    const Language *lang = by_name(reg, file, ext, false);
    if (!lang) lang = by_name(reg, file, ext, true);
    if (lang) {
        if (!strcmp(lang->name, "json") && allows_comments(path, file))
            lang = find_mut(reg, S("jsonc")) ? find_mut(reg, S("jsonc")) : lang;
        return lang;
    }
    // "Dockerfile.dev", "Makefile.am": a known name with something added. For a name that
    // starts with a dot, the known name ends at the next one: ".env.local", ".bashrc.bak".
    usize first = str_find_char(file, '.');
    if (first == 0) {
        usize next = str_find_char(str_sub(file, 1, file.len), '.');
        first = next == STR_NPOS ? STR_NPOS : next + 1;
    }
    if (first == STR_NPOS) return NULL;
    Str known = str_sub(file, 0, first);
    lang = by_file_name(reg, known, false);
    return lang ? lang : by_file_name(reg, known, true);
}

const Language *registry_for_path(const LanguageRegistry *reg, Str path) {
    list_lock(reg);
    const Language *lang = for_path(reg, path);
    list_unlock(reg);
    language_prepare(reg, lang);
    return lang;
}

// --- by content ---------------------------------------------------------------------------

// Interpreters of "#!" lines and the names editors give modes, to Wye's language names. A name
// not listed is tried as a language name, then as an extension.
static const struct {
    const char *name, *language;
} k_content_names[] = {
    {"pypy", "python"},
    {"python", "python"},
    {"node", "javascript"},
    {"nodejs", "javascript"},
    {"bun", "javascript"},
    {"js", "javascript"},
    {"deno", "typescript"},
    {"ts-node", "typescript"},
    {"tsx", "typescript"},
    {"sh", "bash"},
    {"bash", "bash"},
    {"zsh", "bash"},
    {"ksh", "bash"},
    {"dash", "bash"},
    {"ash", "bash"},
    {"mksh", "bash"},
    {"shell-script", "bash"},
    {"ruby", "ruby"},
    {"jruby", "ruby"},
    {"perl", "perl"},
    {"cperl", "perl"},
    {"php", "php"},
    {"lua", "lua"},
    {"luajit", "lua"},
    {"rscript", "r"},
    {"julia", "julia"},
    {"elixir", "elixir"},
    {"escript", "erlang"},
    {"racket", "racket"},
    {"sbcl", "commonlisp"},
    {"clisp", "commonlisp"},
    {"ecl", "commonlisp"},
    {"lisp", "commonlisp"},
    {"guile", "lisp"},
    {"csi", "lisp"},
    {"gosh", "lisp"},
    {"scheme", "lisp"},
    {"emacs", "elisp"},
    {"emacs-lisp", "elisp"},
    {"awk", "awk"},
    {"gawk", "awk"},
    {"mawk", "awk"},
    {"nawk", "awk"},
    {"make", "makefile"},
    {"gmake", "makefile"},
    {"makefile-gmake", "makefile"},
    {"makefile-bsdmake", "makefile"},
    {"ocaml", "ocaml"},
    {"tuareg", "ocaml"},
    {"runhaskell", "haskell"},
    {"runghc", "haskell"},
    {"scala", "scala"},
    {"kotlin", "kotlin"},
    {"swift", "swift"},
    {"bb", "clojure"},
    {"clojure", "clojure"},
    {"dotnet-script", "csharp"},
    {"c++", "cpp"},
    {"cs", "csharp"},
    {"objc", "objc"},
    {"objective-c", "objc"},
    {"tex", "latex"},
    {"plain-tex", "latex"},
    {"conf", "ini"},
    {"dosini", "ini"},
    {"yml", "yaml"},
    {"md", "markdown"},
    {"gfm", "markdown"},
    {"dockerfile", "dockerfile"},
    {"terraform", "terraform"},
    {"nix", "nix"},
    {"fish", "bash"},
    {"prolog", "prolog"},
    {"swipl", "prolog"},
};

static const Language *by_content_name(const LanguageRegistry *reg, Str name) {
    // No language has a name this long; an empty one finds nothing either.
    char lower[48];
    if (!name.len || name.len >= sizeof lower) return NULL; // mutate: ignore (see above)
    for (usize i = 0; i < name.len; i++) lower[i] = ascii_lower(name.ptr[i]);
    Str key = {lower, name.len};
    for (usize i = 0; i < ARRAY_LEN(k_content_names); i++)
        if (str_eq(key, str_from_cstr(k_content_names[i].name)))
            return find_mut(reg, str_from_cstr(k_content_names[i].language));
    const Language *lang = find_mut(reg, key);
    if (lang) return lang;
    char path[64];
    int n = snprintf(path, sizeof path, "x.%.*s", STR_ARG(key));
    return for_path(reg, (Str){path, (usize)n});
}

static bool space_byte(char c) {
    return c == ' ' || c == '\t';
}

static Str next_word(Str *s) {
    usize i = 0;
    while (i < s->len && space_byte(s->ptr[i])) i++;
    usize start = i;
    while (i < s->len && !space_byte(s->ptr[i])) i++;
    Str word = str_sub(*s, start, i);
    *s = str_sub(*s, i, s->len);
    return word;
}

static Str first_line(Str s) {
    usize nl = str_find_char(s, '\n');
    Str line = nl == STR_NPOS ? s : str_sub(s, 0, nl);
    if (line.len && line.ptr[line.len - 1] == '\r') line.len--;
    return line;
}

// "#!/usr/bin/env -S python3.12 -u": the interpreter's name without a version, "python".
static Str shebang_interpreter(Str line) {
    Str rest = str_sub(line, 2, line.len);
    Str word = next_word(&rest);
    usize slash = word.len;
    while (slash > 0 && word.ptr[slash - 1] != '/') slash--;
    Str name = str_sub(word, slash, word.len);
    if (str_eq(name, S("env"))) {
        // env's options, and the variables it sets, come before the program.
        for (name = next_word(&rest); name.len; name = next_word(&rest)) {
            if (str_eq(name, S("-u")) || str_eq(name, S("-C")))
                next_word(&rest);
            else if (name.ptr[0] != '-' && str_find_char(name, '=') == STR_NPOS)
                break;
        }
    }
    while (name.len && ((name.ptr[name.len - 1] >= '0' && name.ptr[name.len - 1] <= '9') ||
                        name.ptr[name.len - 1] == '.'))
        name.len--;
    return name;
}

// "-*- mode: ruby; coding: utf-8 -*-" or "-*- ruby -*-": the mode, "ruby".
static Str emacs_mode(Str line) {
    usize open = str_find(line, S("-*-"));
    if (open == STR_NPOS) return (Str){0};
    Str inner = str_sub(line, open + 3, line.len);
    usize close = str_find(inner, S("-*-"));
    if (close == STR_NPOS) return (Str){0};
    inner = str_trim(str_sub(inner, 0, close));
    if (str_find_char(inner, ':') == STR_NPOS) return inner;
    while (inner.len) {
        usize semi = str_find_char(inner, ';');
        Str var = str_trim(str_sub(inner, 0, semi == STR_NPOS ? inner.len : semi));
        inner = semi == STR_NPOS ? (Str){0} : str_sub(inner, semi + 1, inner.len);
        usize colon = str_find_char(var, ':');
        if (colon != STR_NPOS && eq_nocase(str_trim(str_sub(var, 0, colon)), S("mode")))
            return str_trim(str_sub(var, colon + 1, var.len));
    }
    return (Str){0};
}

// "vim: set ft=sh ts=4:", "vi: filetype=python", "ex: syntax=c": the file type, "sh".
static Str vim_filetype(Str line) {
    static const char *const starts[] = {"vim:", "vi:", "ex:"};
    for (usize k = 0; k < ARRAY_LEN(starts); k++) {
        Str tag = str_from_cstr(starts[k]);
        usize at = str_find(line, tag);
        // The tag starts the line or follows a blank: "// vim: ...".
        if (at == STR_NPOS || (at > 0 && !space_byte(line.ptr[at - 1]))) continue;
        Str rest = str_sub(line, at + tag.len, line.len);
        for (Str w = next_word(&rest); w.len; w = next_word(&rest)) {
            static const char *const keys[] = {"ft=", "filetype=", "syntax=", "syn="};
            for (usize i = 0; i < ARRAY_LEN(keys); i++) {
                Str key = str_from_cstr(keys[i]);
                if (!str_starts_with(w, key)) continue;
                Str value = str_sub(w, key.len, w.len);
                usize end = 0;
                while (end < value.len && value.ptr[end] != ':' && value.ptr[end] != ',') end++;
                return str_sub(value, 0, end);
            }
        }
    }
    return (Str){0};
}

static bool starts_nocase(Str s, Str prefix) {
    return s.len >= prefix.len && eq_nocase(str_sub(s, 0, prefix.len), prefix);
}

// A first line that only one kind of file starts with.
static const Language *by_first_line(const LanguageRegistry *reg, Str line) {
    static const struct {
        const char *start, *language;
    } starts[] = {
        {"<?php", "php"},
        {"<?xml", "xml"},
        {"<!doctype html", "html"},
        {"<html", "html"},
        {"<svg", "xml"},
        {"%yaml", "yaml"},
        {"diff --git ", "diff"},
        {"\\documentclass", "latex"},
        {"<!doctype", "xml"},
    };
    for (usize i = 0; i < ARRAY_LEN(starts); i++)
        if (starts_nocase(line, str_from_cstr(starts[i].start)))
            return find_mut(reg, str_from_cstr(starts[i].language));
    // A patch mailed by git: "From 1f2e3d... Mon Sep 17 00:00:00 2001".
    if (str_starts_with(line, S("From ")) && str_ends_with(line, S(" 2001")))
        return find_mut(reg, S("diff"));
    return NULL;
}

static const Language *for_content(const LanguageRegistry *reg, Str head, Str tail) {
    head = str_sub(head, 0, MIN(head.len, (usize)LANGUAGE_CONTENT_BYTES));
    tail = str_sub(tail, tail.len - MIN(tail.len, (usize)LANGUAGE_CONTENT_BYTES), tail.len);
    if (str_starts_with(head, S("\xEF\xBB\xBF"))) head = str_sub(head, 3, head.len);
    Str line = first_line(head);
    const Language *lang = NULL;
    bool shebang = str_starts_with(line, S("#!"));
    if (shebang) lang = by_content_name(reg, shebang_interpreter(line));
    if (lang) return lang;
    // An Emacs mode line is on the first line, or on the second after a "#!".
    Str second = str_sub(head, MIN(head.len, line.len + 1), head.len);
    Str mode = emacs_mode(shebang ? first_line(second) : line);
    if (mode.len) lang = by_content_name(reg, mode);
    if (lang) return lang;
    // A Vim modeline is in the first or the last five lines.
    Str rest = head;
    for (int i = 0; i < 5 && rest.len && !lang; i++) {
        usize nl = str_find_char(rest, '\n');
        Str ft = vim_filetype(first_line(rest));
        if (ft.len) lang = by_content_name(reg, ft);
        rest = nl == STR_NPOS ? (Str){0} : str_sub(rest, nl + 1, rest.len);
    }
    usize end = tail.len;
    while (end && (tail.ptr[end - 1] == '\n' || tail.ptr[end - 1] == '\r')) end--;
    for (int i = 0; i < 5 && end && !lang; i++) {
        usize start = end;
        while (start && tail.ptr[start - 1] != '\n') start--;
        Str ft = vim_filetype(str_sub(tail, start, end));
        if (ft.len) lang = by_content_name(reg, ft);
        if (!start) break; // the tail's first line
        end = start - 1;
    }
    if (lang) return lang;
    return by_first_line(reg, line);
}

const Language *registry_for_content(const LanguageRegistry *reg, Str head, Str tail) {
    list_lock(reg); // mutate: ignore (a lock no single-threaded test can miss)
    const Language *lang = for_content(reg, head, tail);
    list_unlock(reg);
    language_prepare(reg, lang);
    return lang;
}

void registry_reset_options(LanguageRegistry *reg) {
    for (usize i = 0; i < reg->langs.len; i++)
        reg->langs.items[i]->settings = reg->langs.items[i]->defaults;
}

bool registry_set_option(LanguageRegistry *reg, Str language, Str key, i64 value) {
    Language *lang = find_mut(reg, language);
    if (!lang) {
        // Settings for a language without a grammar still apply by name.
        lang = language_new(language);
        lang->defaults = lang->settings;
        array_push(&lang->extensions, dup_str(language));
        pthread_mutex_lock(&reg->mutex);
        array_push(&reg->langs, lang);
        pthread_mutex_unlock(&reg->mutex);
    }
    if (str_eq(key, S("tab_width")))
        lang->settings.tab_width = (u32)CLAMP(value, 1, 16);
    else if (str_eq(key, S("indent_width")))
        lang->settings.indent_width = (u32)CLAMP(value, 1, 16);
    else if (str_eq(key, S("use_tabs")))
        lang->settings.use_tabs = value ? 1 : 0;
    else if (str_eq(key, S("format_on_save")))
        lang->settings.format_on_save = value ? 1 : -1;
    else
        return false;
    return true;
}

u32 registry_query_errors(const LanguageRegistry *reg) {
    for (usize i = 0; i < reg->langs.len; i++) language_prepare(reg, reg->langs.items[i]);
    return reg->query_errors;
}

u32 registry_count(const LanguageRegistry *reg) {
    return (u32)reg->langs.len;
}
const Language *registry_at(const LanguageRegistry *reg, u32 index) {
    return reg->langs.items[index];
}
Str language_name(const Language *lang) {
    return str_from_cstr(lang->name);
}
LanguageSettings language_settings(const Language *lang) {
    return lang->settings;
}
LanguageSettings language_default_settings(const Language *lang) {
    return lang->defaults;
}
bool language_has_grammar(const Language *lang) {
    return lang->ts != NULL;
}

// --- grammars loaded at run time ----------------------------------------------

static Str read_query(Arena *arena, const char *dir, const char *name) {
    Str text = {0};
    if (dir) os_read_file(arena, str_cstr(arena, str_fmt(arena, "%s/%s.scm", dir, name)), &text);
    return text;
}

const Language *registry_add(LanguageRegistry *reg, const LanguageSpec *spec, Arena *arena,
                             Str *error) {
    Str unused;
    if (!error) error = &unused;
    *error = (Str){0};
    if (!spec->name.len || spec->name.len >= 32) {
        *error = S("missing \"name\"");
        return NULL;
    }
    void *handle = NULL;
    const TSLanguage *ts = NULL;
    if (spec->library) {
        handle = dlopen(spec->library, RTLD_NOW | RTLD_LOCAL);
        if (!handle) {
            *error = str_fmt(arena, "cannot load grammar %s: %s", spec->library, dlerror());
            return NULL;
        }
        char *symbol = str_cstr(
            arena, spec->symbol.len ? spec->symbol
                                    : str_fmt(arena, "tree_sitter_%.*s", STR_ARG(spec->name)));
        const TSLanguage *(*entry)(void) = (const TSLanguage *(*)(void))dlsym(handle, symbol);
        ts = entry ? entry() : NULL;
        u32 abi = ts ? ts_language_abi_version(ts) : 0;
        if (!ts || abi < TREE_SITTER_MIN_COMPATIBLE_LANGUAGE_VERSION ||
            abi > TREE_SITTER_LANGUAGE_VERSION) {
            *error = str_fmt(arena, "grammar %s: %s", spec->library,
                             ts ? "incompatible tree-sitter ABI version" : "entry point not found");
            dlclose(handle);
            return NULL;
        }
    }
    Language *lang = language_new(spec->name);
    lang->ts = ts;
    lang->library = handle;
    lang->settings = spec->settings;
    lang->defaults = lang->settings;
    for (u32 i = 0; i < spec->extension_count; i++)
        array_push(&lang->extensions, dup_str(spec->extensions[i]));
    for (u32 i = 0; i < spec->filename_count; i++)
        array_push(&lang->filenames, dup_str(spec->filenames[i]));
    const char *q = spec->queries_dir;
    query_compile(lang, &lang->highlights, read_query(arena, q, "highlights"), "highlights");
    query_compile(lang, &lang->injections, read_query(arena, q, "injections"), "injections");
    query_compile(lang, &lang->folds, read_query(arena, q, "folds"), "folds");
    query_compile(lang, &lang->indents, read_query(arena, q, "indents"), "indents");
    query_compile(lang, &lang->outline, read_query(arena, q, "outline"), "outline");
    query_compile(lang, &lang->runnables, read_query(arena, q, "runnables"), "runnables");
    query_compile(lang, &lang->cells, read_query(arena, q, "cells"), "cells");
    query_compile(lang, &lang->locals, read_query(arena, q, "locals"), "locals");
    pthread_mutex_lock(&reg->mutex);
    array_push(&reg->langs, lang);
    pthread_mutex_unlock(&reg->mutex);
    return lang;
}

void registry_retire(LanguageRegistry *reg, const Language *lang) {
    pthread_mutex_lock(&reg->mutex);
    for (usize i = 0; i < reg->langs.len; i++) {
        if (reg->langs.items[i] != lang || lang->builtin >= 0) continue;
        array_push(&reg->retired, reg->langs.items[i]);
        array_remove(&reg->langs, i);
        break;
    }
    pthread_mutex_unlock(&reg->mutex);
}

static bool load_one(LanguageRegistry *reg, const char *dir, Arena *arena) {
    Str json;
    if (!os_read_file(arena, str_cstr(arena, str_fmt(arena, "%s/language.json", dir)), &json))
        return false;
    Str error = {0};
    JsonValue *root = json_parse(arena, json, &error);
    Str name = json_str(json_get(root, "name"), S(""));
    if (!root || !name.len || name.len >= 32) {
        fprintf(stderr, "wye: %s/language.json: %.*s\n", dir,
                STR_ARG(root ? S("missing \"name\"") : error));
        return false;
    }
    Str lib = json_str(json_get(root, "library"),
                       str_fmt(arena, "%.*s" OS_LIBRARY_SUFFIX, STR_ARG(name)));
    LanguageSpec spec = {.name = name};
    spec.library = str_cstr(arena, str_fmt(arena, "%s/%.*s", dir, STR_ARG(lib)));
    spec.queries_dir = str_cstr(arena, str_fmt(arena, "%s/queries", dir));
    spec.settings.use_tabs = -1;
    // 0 is "not said"; anything else within what the settings allow.
    i64 tab_width = json_int(json_get(root, "tab_width"), 0);
    i64 indent_width = json_int(json_get(root, "indent_width"), 0);
    spec.settings.tab_width = tab_width ? (u32)CLAMP(tab_width, 1, 16) : 0;
    spec.settings.indent_width = indent_width ? (u32)CLAMP(indent_width, 1, 16) : 0;
    const JsonValue *tabs = json_get(root, "use_tabs");
    if (tabs && tabs->type == JSON_BOOL) spec.settings.use_tabs = tabs->boolean ? 1 : 0;
    language_read_comments(&spec.settings, root);
    const JsonValue *exts = json_get(root, "extensions"), *files = json_get(root, "filenames");
    u32 ext_count = exts ? exts->item_count : 0, file_count = files ? files->item_count : 0;
    Str *words = arena_alloc_n(arena, Str, ext_count + file_count + 1);
    for (u32 i = 0; i < ext_count; i++) words[i] = json_str(exts->items[i], S(""));
    for (u32 i = 0; i < file_count; i++) words[ext_count + i] = json_str(files->items[i], S(""));
    spec.extensions = words;
    spec.extension_count = ext_count;
    spec.filenames = words + ext_count;
    spec.filename_count = file_count;
    if (!registry_add(reg, &spec, arena, &error)) {
        fprintf(stderr, "wye: %.*s\n", STR_ARG(error));
        return false;
    }
    return true;
}

u32 registry_load_dir(LanguageRegistry *reg, const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    u32 loaded = 0;
    Arena *arena = arena_new(0);
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        if (e->d_name[0] == '.') continue;
        char *sub = str_cstr(arena, str_fmt(arena, "%s/%s", dir, e->d_name));
        if (os_file_info(sub).is_dir && load_one(reg, sub, arena)) loaded++;
    }
    closedir(d);
    arena_free(arena);
    return loaded;
}
