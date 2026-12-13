// The three-way merge on arbitrary bytes cut in three, as they are or spelled as short lines
// that repeat: the chunks cover each text once and in order and are what their kind says, a
// side merged with the base is that side, and the conflicts written with markers are read back
// by the conflict parser, each resolving to what the merge gives for the same choice.
#include "base/arena.h"
#include "base/array.h"
#include "text/merge3.h"
#include "workspace/conflict.h"

#include <string.h>

static bool same_lines(const Merge3 *m, Merge3Side a, Merge3Range x, Merge3Side b, Merge3Range y) {
    if (x.count != y.count) return false;
    for (u32 i = 0; i < x.count; i++) {
        Str p = merge3_lines(m, a, (Merge3Range){x.start + i, 1});
        Str q = merge3_lines(m, b, (Merge3Range){y.start + i, 1});
        if (str_ends_with(p, S("\n"))) p.len--;
        if (str_ends_with(q, S("\n"))) q.len--;
        if (!str_eq(p, q)) return false;
    }
    return true;
}

static Str without_last_newline(Str s) {
    if (str_ends_with(s, S("\n"))) s.len--;
    return s;
}

static void check(Str base, Str ours, Str theirs, bool markers_possible, Arena *a) {
    Merge3 m;
    ASSERT(merge3(base, ours, theirs, a, &m));
    u32 next[3] = {0}, conflicts = 0;
    for (u32 i = 0; i < m.chunk_count; i++) {
        const Merge3Chunk *c = &m.chunks[i];
        Merge3Range b = c->side[MERGE3_BASE], o = c->side[MERGE3_OURS], t = c->side[MERGE3_THEIRS];
        for (int s = 0; s < 3; s++) {
            ASSERT(c->side[s].start == next[s]);
            next[s] += c->side[s].count;
        }
        ASSERT(b.count + o.count + t.count > 0);
        bool ours_same = same_lines(&m, MERGE3_BASE, b, MERGE3_OURS, o);
        bool theirs_same = same_lines(&m, MERGE3_BASE, b, MERGE3_THEIRS, t);
        switch (c->kind) {
        case MERGE3_UNCHANGED:
            ASSERT(ours_same && theirs_same);
            ASSERT(i == 0 || m.chunks[i - 1].kind != MERGE3_UNCHANGED);
            break;
        case MERGE3_CHANGED_OURS:
            ASSERT(!ours_same && theirs_same);
            break;
        case MERGE3_CHANGED_THEIRS:
            ASSERT(ours_same && !theirs_same);
            break;
        case MERGE3_CHANGED_SAME:
            ASSERT(!ours_same && same_lines(&m, MERGE3_OURS, o, MERGE3_THEIRS, t));
            break;
        default:
            ASSERT(c->kind == MERGE3_CONFLICT);
            conflicts++;
        }
    }
    for (int s = 0; s < 3; s++) ASSERT(next[s] == m.line_count[s]);
    ASSERT(conflicts == m.conflict_count);

    Merge3Labels labels = {S("ours"), S("base"), S("theirs")};
    Str marked = merge3_result(&m, NULL, 0, &labels, a);
    if (!markers_possible) {
        ConflictRegions regions = {0};
        conflict_parse(marked, &regions);
        ASSERT(regions.len == conflicts);
        Merge3Choice *choices = arena_alloc_n(a, Merge3Choice, conflicts + 1);
        static const ConflictChoice k_same[] = {CONFLICT_OURS, CONFLICT_THEIRS, CONFLICT_BOTH,
                                                CONFLICT_BASE};
        for (u32 k = 0; k < ARRAY_LEN(k_same); k++) {
            for (u32 i = 0; i < conflicts; i++) choices[i] = (Merge3Choice)(MERGE3_TAKE_OURS + k);
            ByteBuf by_hand = {0};
            u32 at = 0;
            for (usize i = 0; i < regions.len; i++) {
                const ConflictRegion *r = &regions.items[i];
                Str with = conflict_resolve(marked, r, k_same[k], a);
                array_append(&by_hand, marked.ptr + at, r->whole.start - at);
                array_append(&by_hand, with.ptr, with.len);
                at = r->whole.end;
            }
            array_append(&by_hand, marked.ptr + at, marked.len - at);
            Str direct = merge3_result(&m, choices, conflicts, &labels, a);
            // Only the newline that ends the text can differ: markers always have theirs.
            ASSERT(str_eq(without_last_newline(direct),
                          without_last_newline((Str){(const char *)by_hand.items, by_hand.len})));
            array_free(&by_hand);
        }
        array_free(&regions);
    }

    Merge3 one;
    ASSERT(merge3(base, ours, base, a, &one) && !one.conflict_count);
    ASSERT(str_eq(merge3_result(&one, NULL, 0, NULL, a), ours));
    ASSERT(merge3(base, base, theirs, a, &one) && !one.conflict_count);
    ASSERT(str_eq(merge3_result(&one, NULL, 0, NULL, a), theirs));
    ASSERT(merge3(base, theirs, theirs, a, &one) && !one.conflict_count);
    ASSERT(str_eq(merge3_result(&one, NULL, 0, NULL, a), theirs));
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (size < 3) return 0;
    Arena *a = arena_new(0);
    // Short texts: more of them in the time given, and the checks are quadratic.
    usize n = MIN(size - 3, (usize)1024);
    const u8 *bytes = data + 3;
    usize cut1 = data[1] * n / 255, cut2 = cut1 + data[2] * (n - cut1) / 255;
    if (data[0] & 1) {
        Str in = {(const char *)bytes, n};
        check(str_sub(in, 0, cut1), str_sub(in, cut1, cut2), str_sub(in, cut2, n), true, a);
    } else {
        // A few lines that come back often, so that the three texts have much in common; one
        // without its newline, one empty, one with a carriage return.
        static const char *const k_lines[] = {"a\n", "b\n", "c\n", "d\n",   "\n",
                                              "e",   "f\n", "g\n", "h\r\n", "a\n"};
        ByteBuf text[3] = {{0}, {0}, {0}};
        for (usize i = 0; i < n; i++) {
            const char *line = k_lines[bytes[i] % ARRAY_LEN(k_lines)];
            array_append(&text[(i >= cut1) + (i >= cut2)], line, strlen(line));
        }
        Str t[3];
        for (int s = 0; s < 3; s++) t[s] = (Str){(const char *)text[s].items, text[s].len};
        check(t[0], t[1], t[2], false, a);
        for (int s = 0; s < 3; s++) array_free(&text[s]);
    }
    arena_free(a);
    return 0;
}
