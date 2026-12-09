// Line diff on arbitrary bytes split in two: applying the hunks to the old
// lines must give exactly the new lines, with as few edits as possible.
#include "base/array.h"
#include "text/diff.h"

#include <stdlib.h>

typedef Array(Str) Lines;

static void split(Str text, Lines *out) {
    usize start = 0;
    for (usize i = 0; i < text.len; i++) {
        if (text.ptr[i] != '\n') continue;
        array_push(out, str_sub(text, start, i));
        start = i + 1;
    }
    if (start < text.len) array_push(out, str_sub(text, start, text.len));
}

// Length of the longest common subsequence, the slow and obvious way.
static usize lcs(const Lines *a, const Lines *b) {
    usize *row = calloc(b->len + 1, sizeof *row);
    ASSERT(row);
    for (usize i = 0; i < a->len; i++) {
        usize diag = 0;
        for (usize j = 0; j < b->len; j++) {
            usize up = row[j + 1];
            row[j + 1] = str_eq(a->items[i], b->items[j]) ? diag + 1 : MAX(up, row[j]);
            diag = up;
        }
    }
    usize len = row[b->len];
    free(row);
    return len;
}

static void check(Str old_text, Str new_text) {
    DiffHunks hunks = {0};
    diff_lines(old_text, new_text, &hunks);
    Lines a = {0}, b = {0};
    split(old_text, &a);
    split(new_text, &b);

    usize i = 0, j = 0, edits = 0;
    for (usize h = 0; h < hunks.len; h++) {
        DiffHunk hunk = hunks.items[h];
        ASSERT(hunk.old_count + hunk.new_count > 0);
        ASSERT(hunk.old_start >= i && hunk.new_start >= j);
        ASSERT((usize)hunk.old_start + hunk.old_count <= a.len);
        ASSERT((usize)hunk.new_start + hunk.new_count <= b.len);
        // The same number of unchanged lines precedes the hunk on both sides,
        // and at least one separates it from the previous hunk.
        ASSERT(hunk.old_start - i == hunk.new_start - j);
        ASSERT(h == 0 || hunk.old_start > i);
        for (; i < hunk.old_start; i++, j++) ASSERT(str_eq(a.items[i], b.items[j]));
        i += hunk.old_count;
        j += hunk.new_count;
        edits += hunk.old_count + hunk.new_count;
    }
    ASSERT(a.len - i == b.len - j);
    for (; i < a.len; i++, j++) ASSERT(str_eq(a.items[i], b.items[j]));

    // Inputs this small are far below the cut-off, so the diff is minimal.
    // The reference is quadratic: skip it on the biggest inputs.
    if (a.len * b.len <= 60000) ASSERT(edits == a.len + b.len - 2 * lcs(&a, &b));
    ASSERT((edits == 0) == (hunks.len == 0));

    array_free(&a);
    array_free(&b);
    array_free(&hunks);
}

// Word spans are in order, apart, inside their line and never empty.
static void check_spans(Str line, const DiffSpans *s) {
    u32 end = 0;
    for (usize i = 0; i < s->len; i++) {
        ASSERT(s->items[i].start < s->items[i].end && s->items[i].end <= line.len);
        ASSERT(i == 0 || s->items[i].start > end);
        end = s->items[i].end;
    }
}

static void check_words(Str a, Str b) {
    DiffSpans x = {0}, y = {0};
    if (diff_words(a, b, &x, &y)) {
        check_spans(a, &x);
        check_spans(b, &y);
        ASSERT(!str_eq(a, b) || (x.len == 0 && y.len == 0));
    } else {
        ASSERT(x.len == 0 && y.len == 0);
    }
    array_free(&x);
    array_free(&y);
    DiffHunks h = {0};
    diff_lines_ignoring_space(a, b, &h);
    array_free(&h);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (size < 2) return 0;
    // The first two bytes pick the split point and the alphabet.
    u8 where = data[0], alphabet = data[1];
    data += 2, size -= 2;
    usize cut = size * where / 255;
    Str old_text = {(const char *)data, cut};
    Str new_text = {(const char *)data + cut, size - cut};
    check(old_text, new_text);
    check(old_text, old_text);
    check_words(old_text, new_text);
    check_words(old_text, old_text);

    // Random bytes rarely contain equal lines, so also diff the input folded
    // onto a few characters, where lines are short and repeat a lot.
    static const char *const ALPHABETS[] = {"\na", "\n\nab", "\naab", "\nabcdefg", "\n\n\nabab\r"};
    const char *letters = ALPHABETS[alphabet % ARRAY_LEN(ALPHABETS)];
    usize letter_count = strlen(letters);
    char *folded = malloc(size + 1);
    ASSERT(folded);
    for (usize i = 0; i < size; i++) folded[i] = letters[data[i] % letter_count];
    check((Str){folded, cut}, (Str){folded + cut, size - cut});
    check_words((Str){folded, cut}, (Str){folded + cut, size - cut});
    free(folded);
    return 0;
}
