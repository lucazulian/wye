// The commands of the example extension. Rebuild example.wasm with build.sh.
#include "../wye.h"

static int is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// Uppercase: the selections, or the whole text when nothing is selected.
// Only a-z change, so the length in bytes stays the same.
WYE_COMMAND(uppercase) {
    uint32_t len, changed = 0;
    char *text = wye_text(&len);
    if (!text) return;
    uint32_t count = wye_selection_count();
    int whole = 1;
    for (uint32_t i = 0; i < count; i++)
        if (wye_selection_end(i) > wye_selection_start(i)) whole = 0;
    for (uint32_t i = 0; i < (whole ? 1u : count); i++) {
        uint32_t start = whole ? 0 : wye_selection_start(i), end = whole ? len : wye_selection_end(i);
        if (end > len || start >= end) continue;
        for (uint32_t k = start; k < end; k++)
            if (text[k] >= 'a' && text[k] <= 'z') text[k] = (char)(text[k] - 32);
        changed += wye_replace(start, end, text + start, end - start);
    }
    if (!changed) wye_say("Uppercase: nothing to change");
}

static int line_less(const char *a, uint32_t alen, const char *b, uint32_t blen) {
    uint32_t n = alen < blen ? alen : blen;
    for (uint32_t i = 0; i < n; i++)
        if (a[i] != b[i]) return (unsigned char)a[i] < (unsigned char)b[i];
    return alen < blen;
}

// Sort Lines: the lines the primary selection touches, or all of them.
WYE_COMMAND(sort_lines) {
    uint32_t len;
    char *text = wye_text(&len);
    if (!text || !len) return;
    uint32_t start = 0, end = len;
    if (wye_selection_count() && wye_selection_end(0) > wye_selection_start(0)) {
        start = wye_selection_start(0), end = wye_selection_end(0);
        while (start > 0 && text[start - 1] != '\n') start--;
        // A selection that ends at the start of a line does not take that line.
        if (end > start && text[end - 1] == '\n') end--;
        while (end < len && text[end] != '\n') end++;
    } else if (text[len - 1] == '\n') {
        end--; // the last line break stays where it is
    }
    uint32_t lines = 1;
    for (uint32_t i = start; i < end; i++) lines += text[i] == '\n';
    uint32_t *at = wye_alloc(lines * 4), *size = wye_alloc(lines * 4);
    uint32_t *order = wye_alloc(lines * 4), *spare = wye_alloc(lines * 4);
    char *out = wye_alloc(end - start + 1);
    if (!at || !size || !order || !spare || !out) {
        wye_say("Sort Lines: not enough memory");
        return;
    }
    uint32_t n = 0, from = start;
    for (uint32_t i = start; i <= end; i++) {
        if (i < end && text[i] != '\n') continue;
        at[n] = from, size[n] = i - from, order[n] = n, n++;
        from = i + 1;
    }
    // A merge sort from the bottom up: equal lines keep their order.
    for (uint32_t width = 1; width < n; width *= 2) {
        for (uint32_t lo = 0; lo < n; lo += 2 * width) {
            uint32_t mid = lo + width < n ? lo + width : n, hi = lo + 2 * width < n ? lo + 2 * width : n;
            uint32_t a = lo, b = mid, k = lo;
            while (a < mid && b < hi) {
                uint32_t x = order[a], y = order[b];
                if (line_less(text + at[y], size[y], text + at[x], size[x]))
                    spare[k++] = y, b++;
                else
                    spare[k++] = x, a++;
            }
            while (a < mid) spare[k++] = order[a++];
            while (b < hi) spare[k++] = order[b++];
        }
        uint32_t *swap = order;
        order = spare, spare = swap;
    }
    uint32_t o = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t line = order[i];
        for (uint32_t k = 0; k < size[line]; k++) out[o++] = text[at[line] + k];
        if (i + 1 < n) out[o++] = '\n';
    }
    wye_replace(start, end, out, o);
}

static uint32_t put_number(char *to, uint32_t value) {
    char digits[10];
    uint32_t n = 0, o = 0;
    do digits[n++] = (char)('0' + value % 10);
    while (value /= 10);
    while (n) to[o++] = digits[--n];
    return o;
}

static uint32_t put_text(char *to, const char *text) {
    uint32_t n = wye_strlen(text);
    for (uint32_t i = 0; i < n; i++) to[i] = text[i];
    return n;
}

// Count Words: changes nothing, tells the status bar.
WYE_COMMAND(count_words) {
    uint32_t len, words = 0, lines = 0;
    char *text = wye_text(&len);
    if (!text) return;
    for (uint32_t i = 0; i < len; i++) {
        if (!is_space(text[i]) && (i == 0 || is_space(text[i - 1]))) words++;
        if (text[i] == '\n') lines++;
    }
    if (len && text[len - 1] != '\n') lines++;
    char line[64];
    uint32_t o = put_number(line, words);
    o += put_text(line + o, words == 1 ? " word, " : " words, ");
    o += put_number(line + o, lines);
    o += put_text(line + o, lines == 1 ? " line" : " lines");
    wye_message(line, o);
}
