// Emmet abbreviations on arbitrary bytes, in each syntax:
//  - the abbreviation before the cursor is a suffix of the line;
//  - an expansion, of it or of the whole input, is bounded, ends with $0 and reads back through
//    the snippet engine with its stops inside the text.
// The bytes are also read through the alphabet of abbreviations, so random input reaches them.
#include "base/arena.h"
#include "editor/emmet.h"
#include "language/snippet.h"

static void check_expansion(Arena *a, Str abbrev, EmmetSyntax syntax) {
    Str out = {0};
    if (!emmet_expand(a, abbrev, syntax, &out)) {
        ASSERT(out.ptr == NULL);
        return;
    }
    ASSERT(out.len <= KB(64) && str_ends_with(out, S("$0")));
    Snippet sn = snippet_parse(a, out, S("  "), S("    "), NULL);
    ASSERT(sn.count >= 1 && sn.stops[sn.count - 1].number == 0);
    for (u32 k = 0; k < sn.count; k++)
        ASSERT(sn.stops[k].start <= sn.stops[k].end && sn.stops[k].end <= sn.text.len);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str in = str_dup(a, (Str){(const char *)data, size});
    for (int s = EMMET_HTML; s <= EMMET_CSS; s++) {
        EmmetSyntax syntax = (EmmetSyntax)s;
        Str abbrev = emmet_abbreviation_before(in, syntax);
        ASSERT(abbrev.len <= in.len && abbrev.ptr == in.ptr + in.len - abbrev.len);
        if (abbrev.len) check_expansion(a, abbrev, syntax);
        check_expansion(a, in, syntax);
    }
    static const char k_alphabet[] = "div.#>+^*()[]{}$@-1203 =\"'pulia!:\\mc";
    char *mapped = arena_push(a, size + 1, 1);
    for (usize i = 0; i < size; i++) mapped[i] = k_alphabet[data[i] % (sizeof k_alphabet - 1)];
    Str abbrev = {mapped, size};
    for (int s = EMMET_HTML; s <= EMMET_CSS; s++) {
        check_expansion(a, abbrev, (EmmetSyntax)s);
        Str tail = emmet_abbreviation_before(abbrev, (EmmetSyntax)s);
        ASSERT(tail.ptr + tail.len == abbrev.ptr + abbrev.len);
        if (tail.len) check_expansion(a, tail, (EmmetSyntax)s);
    }
    arena_free(a);
    return 0;
}
