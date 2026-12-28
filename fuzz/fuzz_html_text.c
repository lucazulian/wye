// A web page made into text, on arbitrary bytes: the text and the title are valid UTF-8, the
// text at most HTML_TEXT_MAX bytes with no white space at either end, but the indentation of a
// list item inside a list at the start; the sniffing of HTML never fails.
#include "office/html_text.h"
#include "base/utf8.h"

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str in = str_dup(a, (Str){(const char *)data, size});
    Str title = {0};
    Str out = html_to_text(a, in, &title);
    ASSERT(out.len <= HTML_TEXT_MAX && utf8_valid(out));
    ASSERT(utf8_valid(title) && str_eq(str_trim(title), title));
    // Only the indentation of a list item inside a list is at the start.
    ASSERT(!out.len || out.ptr[0] != '\n');
    ASSERT(!out.len || out.ptr[0] != ' ' || str_starts_with(str_trim(out), S("-")));
    ASSERT(!out.len || (out.ptr[out.len - 1] != ' ' && out.ptr[out.len - 1] != '\n'));
    // Without a title wanted, the same text.
    ASSERT(str_eq(html_to_text(a, in, NULL), out));
    (void)html_is_html(S(""), in);
    (void)html_is_html(str_sub(in, 0, MIN(in.len, 40)), in);
    arena_free(a);
    return 0;
}
