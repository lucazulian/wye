// EditorConfig files and globs on arbitrary bytes, as any project may hold: the input is split
// at its first NUL into a file's text and a path. Applying never fails, leaves every field in
// its range, and applying twice changes nothing more; the text's first line is also a glob,
// matched against the path and against itself.
#include "base/arena.h"
#include "workspace/editorconfig.h"

static bool same(const EditorConfig *x, const EditorConfig *y) {
    return x->indent_style == y->indent_style && x->indent_size == y->indent_size &&
           x->indent_size_is_tab == y->indent_size_is_tab && x->tab_width == y->tab_width &&
           x->end_of_line == y->end_of_line && x->charset == y->charset &&
           x->trim_trailing_whitespace == y->trim_trailing_whitespace &&
           x->insert_final_newline == y->insert_final_newline &&
           x->max_line_length == y->max_line_length;
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str all = str_dup(a, (Str){(const char *)data, size});
    usize nul = str_find_char(all, '\0');
    Str text = nul == STR_NPOS ? all : str_sub(all, 0, nul);
    Str path = nul == STR_NPOS ? S("a/b.c") : str_sub(all, nul + 1, all.len);

    EditorConfig ec;
    editorconfig_init(&ec);
    editorconfig_apply(&ec, text, path);
    ASSERT(ec.indent_style >= -1 && ec.indent_style <= 1);
    ASSERT(ec.indent_size <= EDITORCONFIG_MAX_NUMBER && ec.tab_width <= EDITORCONFIG_MAX_NUMBER);
    ASSERT(ec.max_line_length <= EDITORCONFIG_MAX_NUMBER);
    ASSERT(ec.end_of_line <= EC_EOL_CR && ec.charset <= EC_CHARSET_UTF16LE);
    ASSERT(ec.trim_trailing_whitespace >= -1 && ec.trim_trailing_whitespace <= 1);
    ASSERT(ec.insert_final_newline >= -1 && ec.insert_final_newline <= 1);
    ASSERT(!ec.indent_size_is_tab || ec.indent_size == 0);
    EditorConfig again = ec;
    editorconfig_apply(&again, text, path);
    ASSERT(same(&again, &ec));
    editorconfig_defaults(&ec);

    usize nl = str_find_char(text, '\n');
    Str pattern = nl == STR_NPOS ? text : str_sub(text, 0, nl);
    (void)editorconfig_glob(pattern, path);
    (void)editorconfig_glob(pattern, pattern);

    // Random bytes rarely make braces and brackets: the same bytes over the glob's own
    // characters, as a pattern and as a path. A pattern always matches itself once every
    // special character in it is escaped.
    static const char k_glob[] = "{},.*?[]!-\\/ab1-";
    char *g = arena_push(a, all.len + 1, 1);
    char *esc = arena_push(a, all.len * 2 + 1, 1);
    usize esc_len = 0;
    for (usize i = 0; i < all.len; i++) {
        g[i] = k_glob[(u8)all.ptr[i] % (sizeof k_glob - 1)];
        if (g[i] != '/' && g[i] != 'a' && g[i] != 'b' && g[i] != '1') esc[esc_len++] = '\\';
        esc[esc_len++] = g[i];
    }
    Str gp = {g, all.len};
    usize half = all.len / 2;
    (void)editorconfig_glob(str_sub(gp, 0, half), str_sub(gp, half, gp.len));
    Str escaped = {esc, esc_len};
    if (escaped.len <= EDITORCONFIG_MAX_SECTION && gp.len && gp.ptr[0] != '/')
        ASSERT(editorconfig_glob(escaped, gp));
    arena_free(a);
    return 0;
}
