// Spell checking on arbitrary bytes: a dictionary read from any file, as a list or as a
// Hunspell .dic with any .aff, the words of any text (prose and names), inside the text and in
// order, and suggestions that are known words.
#include "base/arena.h"
#include "workspace/spell.h"

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str in = str_dup(a, (Str){(const char *)data, size});
    SpellDict *d = spell_new();
    // The first byte chooses; the rest is the .aff, the .dic and the text, a third each.
    u8 how = in.len ? (u8)in.ptr[0] : 0;
    Str rest = str_sub(in, in.len ? 1 : 0, in.len);
    usize third = rest.len / 3;
    spell_set_english_endings(d, how & 1);
    if (how & 2)
        spell_add_hunspell(d, str_sub(rest, third, 2 * third), str_sub(rest, 0, third));
    else
        spell_add_list(d, str_sub(rest, 0, 2 * third));
    Str text = str_sub(rest, 2 * third, rest.len);
    for (int names = 0; names < 2; names++) {
        SpellWord w[256];
        u32 n = spell_words(text, names, w, 256);
        for (u32 i = 0; i < n; i++) {
            ASSERT(w[i].start < w[i].end && w[i].end <= text.len);
            ASSERT(i == 0 || w[i - 1].end <= w[i].start);
            Str word = str_sub(text, w[i].start, w[i].end);
            if (spell_known(d, word) || i > 8) continue;
            Str s[4];
            u32 m = spell_suggest(d, word, a, s, 4);
            for (u32 k = 0; k < m; k++) ASSERT(s[k].len && spell_known(d, s[k]));
        }
    }
    spell_free(d);
    arena_free(a);
    return 0;
}
