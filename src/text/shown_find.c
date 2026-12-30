#include "text/shown_find.h"

// A row's text in the line it is part of: `skip` bytes of the row are left out, and the rest
// begins at `begin` in the line.
typedef struct Piece {
    u32 begin, skip, len;
} Piece;

u32 shown_find(const Search *s, const ShownRow *rows, usize count, u32 max, ShownSpans *out) {
    ByteBuf line = {0};
    Array(Piece) pieces = {0};
    SearchHits hits = {0};
    u32 found = 0;
    for (usize first = 0; first < count && found < max;) {
        usize end = first + 1;
        while (end < count && rows[end].join != MDC_NEW_LINE) end++;
        array_clear(&line);
        array_clear(&pieces);
        array_clear(&hits);
        for (usize r = first; r < end; r++) {
            const ShownRow *row = &rows[r];
            u32 skip = r == first ? 0 : (u32)MIN((usize)row->pad, row->text.len);
            if (r > first && row->join == MDC_AFTER_SPACE) array_push(&line, ' ');
            Piece piece = {(u32)line.len, skip, (u32)row->text.len - skip};
            array_push(&pieces, piece);
            array_append(&line, (const u8 *)row->text.ptr + skip, piece.len);
        }
        search_all(s, (Str){(const char *)line.items, line.len}, max - found, &hits);
        for (usize h = 0; h < hits.len; h++) {
            SearchHit hit = hits.items[h];
            bool any = false;
            for (usize k = 0; k < pieces.len; k++) {
                Piece piece = pieces.items[k];
                u32 lo = MAX(hit.start, piece.begin), hi = MIN(hit.end, piece.begin + piece.len);
                if (hi <= lo) continue;
                ShownSpan span = {found, (u32)(first + k), piece.skip + lo - piece.begin,
                                  piece.skip + hi - piece.begin};
                array_push(out, span);
                any = true;
            }
            // A match that is all in the space two rows are joined by is on no row.
            found += any;
        }
        first = end;
    }
    array_free(&line);   // mutate: ignore (a leak, which no test on macOS sees)
    array_free(&pieces); // mutate: ignore (the same)
    array_free(&hits);   // mutate: ignore (the same)
    return found;
}
