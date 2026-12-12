#include "workspace/conflict.h"

#include <string.h>

typedef enum Marker { MARK_NONE, MARK_OURS, MARK_BASE, MARK_SEPARATOR, MARK_THEIRS } Marker;

// What a line (without its newline) is, and the label after its marker. A marker is seven
// equal characters at the start of the line, then the end of the line or a space; the
// separator takes nothing after it but blanks. Eight or more are text, as git has them.
static Marker marker_of(Str text, u32 start, u32 end, ConflictSpan *label) {
    Str line = str_sub(text, start, end);
    if (!line.len) return MARK_NONE;
    char c = line.ptr[0];
    usize run = 1; // mutate: ignore (from 0 the first character is compared with itself)
    while (run < line.len && line.ptr[run] == c) run++;
    if (run != 7) return MARK_NONE;
    Marker m = c == '<'   ? MARK_OURS
               : c == '|' ? MARK_BASE
               : c == '=' ? MARK_SEPARATOR
               : c == '>' ? MARK_THEIRS
                          : MARK_NONE;
    if (m == MARK_NONE) return MARK_NONE;
    u32 from = start + 7, to = end;
    while (to > from && // mutate: ignore (at from, the character before is the marker's)
           (text.ptr[to - 1] == '\r' || text.ptr[to - 1] == ' ' || text.ptr[to - 1] == '\t'))
        to--;
    // Blanks are stripped from the end: anything left after a separator is text.
    if (m == MARK_SEPARATOR && from < to) return MARK_NONE;
    if (from < to && text.ptr[from] != ' ' && text.ptr[from] != '\t') return MARK_NONE;
    while (from < to && (text.ptr[from] == ' ' || text.ptr[from] == '\t')) from++;
    *label = (ConflictSpan){from, MAX(from, to)};
    return m;
}

void conflict_parse(Str text, ConflictRegions *out) {
    array_clear(out);
    if (text.len > UINT32_MAX - 1) return; // mutate: ignore (needs a text of 4 GB)
    enum { IDLE, OURS, BASE, THEIRS } state = IDLE;
    ConflictRegion r = {0}; // mutate: ignore (set by the first `<<<<<<<` before any use)
    u32 at = 0, len = (u32)text.len;
    while (at < len) {
        const char *nl = memchr(text.ptr + at, '\n', len - at);
        u32 end = nl ? (u32)(nl - text.ptr) : len, next = nl ? end + 1 : len;
        ConflictSpan label = {0}; // mutate: ignore (read only after a marker sets it)
        Marker m = marker_of(text, at, end, &label);
        if (m == MARK_OURS) {
            // A region opened again before it closed starts over here.
            // whole.end is set when the region closes.
            r = (ConflictRegion){.whole = {at, at}, .ours = {next, next}, .ours_label = label};
            state = OURS;
        } else if (state == OURS && m == MARK_BASE) {
            r.ours.end = at;
            r.has_base = true;
            r.base = (ConflictSpan){next, next};
            r.base_label = label;
            state = BASE;
        } else if ((state == OURS || state == BASE) && m == MARK_SEPARATOR) {
            if (state == OURS)
                r.ours.end = at;
            else
                r.base.end = at;
            r.theirs = (ConflictSpan){next, next};
            state = THEIRS;
        } else if ((state == OURS || state == BASE) && (m == MARK_THEIRS || m == MARK_BASE)) {
            state = IDLE; // out of order: not a region
        } else if (state == THEIRS && m == MARK_THEIRS) {
            r.theirs.end = at;
            r.theirs_label = label;
            r.whole.end = next;
            r.open_end = !nl;
            array_push(out, r);
            state = IDLE;
        }
        at = next;
    }
}

Str conflict_resolve(Str text, const ConflictRegion *r, ConflictChoice choice, Arena *arena) {
    Str ours = str_sub(text, r->ours.start, r->ours.end);
    Str theirs = str_sub(text, r->theirs.start, r->theirs.end);
    Str out;
    switch (choice) {
    case CONFLICT_THEIRS:
        out = theirs;
        break;
    case CONFLICT_BOTH:
        out = str_concat(arena, ours, theirs);
        break;
    case CONFLICT_BASE:
        out = r->has_base ? str_sub(text, r->base.start, r->base.end) : ours;
        break;
    default:
        out = ours;
    }
    if (r->open_end && out.len && out.ptr[out.len - 1] == '\n') out.len--;
    return out;
}

ConflictPart conflict_part_at(const ConflictRegion *r, u32 offset, bool *marker) {
    *marker = false;
    if (offset < r->whole.start || offset >= r->whole.end) return CONFLICT_PART_NONE;
    if (offset < r->ours.start) {
        *marker = true;
        return CONFLICT_PART_OURS;
    }
    if (offset < r->ours.end) return CONFLICT_PART_OURS;
    if (r->has_base && offset < r->base.start) {
        *marker = true;
        return CONFLICT_PART_BASE;
    }
    if (r->has_base && offset < r->base.end) return CONFLICT_PART_BASE;
    if (offset < r->theirs.start || offset >= r->theirs.end) *marker = true;
    return CONFLICT_PART_THEIRS;
}

ConflictMarker conflict_marker_at(const ConflictRegion *r, u32 offset) {
    // Each marker line ends where the lines after it start, and starts where those before end.
    if (offset == r->whole.start) return CONFLICT_MARKER_OURS;
    if (r->has_base && offset == r->ours.end) return CONFLICT_MARKER_BASE;
    if (offset == (r->has_base ? r->base.end : r->ours.end)) return CONFLICT_MARKER_SEPARATOR;
    if (offset == r->theirs.end) return CONFLICT_MARKER_THEIRS;
    return CONFLICT_MARKER_NONE;
}

i32 conflict_index_at(const ConflictRegion *regions, u32 count, u32 offset) {
    u32 lo = 0, hi = count;
    while (lo < hi) {                 // the first region that ends after offset
        u32 mid = lo + (hi - lo) / 2; // mutate: ignore (any point between them will do)
        if (regions[mid].whole.end <= offset)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < count && offset >= regions[lo].whole.start) return (i32)lo;
    // The cursor after a last marker that ends the text.
    if (count && regions[count - 1].open_end && offset == regions[count - 1].whole.end)
        return (i32)(count - 1);
    return -1;
}
