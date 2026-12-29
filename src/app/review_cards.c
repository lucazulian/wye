// The cards of a review (review.h): the excerpts of each file that differs, with the rows
// around them that are not text of a file (a header, unchanged lines folded away, comments,
// the space of a step), built from the files and their hunks, and built again when what is
// shown changes.
#include "app/review.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// --- building the cards ---------------------------------------------------------------------

typedef struct Builder {
    Review *rv;
    MultiBuffer *m;
    MultiBuffer *left; // the older side of the split layout, else NULL
    f32 wrap_w;        // for comments
    u32 step;
    const u8 *include; // per change of the file, for a step of the guide; NULL: all
    bool filtered;     // include is the bar's filter, not a step
} Builder;

static void push_part(Builder *b, u32 file, i32 hunk, u32 row) {
    PartInfo p = {file, hunk, row, b->step};
    array_push(&b->rv->parts, p);
}

static Buffer *space_buffer(Review *rv) {
    return rv->blank;
}

// Blank rows, each described by one Row. In the split layout the older side gets as many,
// so that the two stay level.
static void add_rows(Builder *b, const Row *rows, u32 n) {
    Review *rv = b->rv;
    u32 first = (u32)rv->rows.len;
    for (u32 i = 0; i < n; i++) {
        Row r = rows[i];
        r.index = i;
        r.count = n;
        if (r.step == 0 && b->step != UINT32_MAX) r.step = b->step;
        array_push(&rv->rows, r);
    }
    multi_add_space(b->m, space_buffer(rv), NULL, n, GAP_JOINED);
    push_part(b, n ? rows[0].file : UINT32_MAX, -1, first);
    if (b->left && n && rows[0].kind != ROW_PAD)
        multi_add_space(b->left, space_buffer(rv), NULL, n, GAP_JOINED);
}

// Rows of the newer side that stand beside lines only the older side has.
static void add_pads(Builder *b, u32 file, i32 hunk, u32 n) {
    if (!n) return;
    Row *rows = calloc(n, sizeof *rows);
    ASSERT(rows);
    for (u32 i = 0; i < n; i++) rows[i] = (Row){.kind = ROW_PAD, .file = file, .step = UINT32_MAX};
    add_rows(b, rows, n);
    free(rows);
    // They stand for lines of a change: the next change stops on them too.
    b->rv->parts.items[b->rv->parts.len - 1].hunk = hunk;
}

Row review_row_of(u8 kind, u32 file) {
    return (Row){.kind = kind, .file = file, .step = UINT32_MAX};
}

Str review_wrap_next(FontSet *fonts, Str *text, f32 width) {
    // Up to the first newline, then as many words as fit.
    usize nl = str_find_char(*text, '\n');
    Str para = str_sub(*text, 0, nl == STR_NPOS ? text->len : nl);
    usize cut = para.len;
    if (text_width(fonts, para) > width) {
        usize best = 0;
        for (usize i = 0; i < para.len; i++) {
            if (para.ptr[i] != ' ') continue;
            if (text_width(fonts, str_sub(para, 0, i)) > width) break;
            best = i;
        }
        if (best) {
            cut = best;
        } else {
            // One long word: as many characters as fit.
            cut = 0;
            while (cut < para.len) {
                usize next = cut + 1;
                while (next < para.len && !utf8_is_boundary((u8)para.ptr[next])) next++;
                if (cut && text_width(fonts, str_sub(para, 0, next)) > width) break;
                cut = next;
            }
        }
    }
    Str line = str_sub(*text, 0, cut);
    usize skip = cut;
    if (skip < text->len && (text->ptr[skip] == ' ' || text->ptr[skip] == '\n')) skip++;
    *text = str_sub(*text, skip, text->len);
    return line;
}

static void add_wrapped(Builder *b, Rows *out, Row proto, Str text, f32 width) {
    App *app = b->rv->app;
    text = str_trim(text);
    if (!text.len) {
        proto.text = S("");
        array_push(out, proto);
        return;
    }
    for (u32 guard = 0; text.len && guard < 400; guard++) {
        proto.text = str_dup(b->rv->rows_arena, review_wrap_next(app->win->ui_fonts, &text, width));
        array_push(out, proto);
    }
}

static void add_composer(Builder *b, u32 file) {
    Review *rv = b->rv;
    Row rows[16];
    u32 n = MIN(rv->c_rows, (u32)ARRAY_LEN(rows));
    for (u32 i = 0; i < n; i++) rows[i] = review_row_of(ROW_COMPOSER, file);
    rv->c_part = (u32)rv->parts.len;
    add_rows(b, rows, n);
}

// A comment and its replies, or the line saying resolved ones are there.
static void add_threads(Builder *b, u32 file, const u64 *ids, u32 n) {
    Review *rv = b->rv;
    App *app = rv->app;
    Rows rows = {0};
    u32 resolved = 0;
    u64 first_resolved = 0;
    char names[200] = "";
    for (u32 i = 0; i < n; i++) {
        RvProposal *pr = review_proposal_of(rv, ids[i]);
        if (pr) {
            // A comment the agent proposes, with what can be done with it.
            RvMark *pm = review_mark_of(rv, ids[i]);
            if (pm) pm->placed = true;
            Row author = review_row_of(ROW_THREAD, file);
            author.sub = LINE_AUTHOR;
            author.id = ids[i];
            author.text = S("Agent");
            author.right = str_fmt(rv->rows_arena, "Proposal %u%s", pr->number,
                                   pr->rewritten ? ", rewritten" : "");
            array_push(&rows, author);
            Row text = review_row_of(ROW_THREAD, file);
            text.sub = LINE_TEXT;
            text.id = ids[i];
            add_wrapped(b, &rows, text, str_from_cstr(pr->text), b->wrap_w);
            Row pad = review_row_of(ROW_THREAD, file);
            pad.sub = LINE_PAD;
            pad.id = ids[i];
            array_push(&rows, pad);
            add_rows(b, rows.items, (u32)rows.len);
            array_clear(&rows);
            continue;
        }
        ReviewComment *c = review_find_comment(&rv->store, ids[i]);
        RvMark *mk = review_mark_of(rv, ids[i]);
        if (!c || !mk) continue;
        mk->placed = true;
        if (c->resolved && !review_resolved_open(rv, c->id)) {
            if (!resolved++) first_resolved = c->id;
            Str who = c->author.len ? c->author : S("someone");
            if (!strstr(names, str_cstr(rv->rows_arena, who)) && strlen(names) < 120)
                snprintf(names + strlen(names), sizeof names - strlen(names), "%s%.*s",
                         names[0] ? " and " : "", STR_ARG(who));
            continue;
        }
        f32 width = b->wrap_w;
        char when[32];
        review_ago(c->time, when, sizeof when);
        Row author = review_row_of(ROW_THREAD, file);
        author.sub = LINE_AUTHOR;
        author.id = c->id;
        author.text = str_dup(rv->rows_arena, c->author.len ? c->author : S("You"));
        author.right = str_dup(rv->rows_arena, str_from_cstr(when));
        array_push(&rows, author);
        Row text = review_row_of(ROW_THREAD, file);
        text.sub = LINE_TEXT;
        text.id = c->id;
        add_wrapped(b, &rows, text, c->text, width);
        for (u32 k = 0; k < c->reply_count; k++) {
            review_ago(c->replies[k].time, when, sizeof when);
            Row ra = review_row_of(ROW_THREAD, file);
            ra.sub = LINE_REPLY_AUTHOR;
            ra.id = c->id;
            ra.text =
                str_dup(rv->rows_arena, c->replies[k].author.len ? c->replies[k].author : S("You"));
            ra.right = str_dup(rv->rows_arena, str_from_cstr(when));
            array_push(&rows, ra);
            Row rt = review_row_of(ROW_THREAD, file);
            rt.sub = LINE_REPLY_TEXT;
            rt.id = c->id;
            add_wrapped(b, &rows, rt, c->replies[k].text, width - px(app, 24));
        }
        Row pad = review_row_of(ROW_THREAD, file);
        pad.sub = LINE_PAD;
        pad.id = c->id;
        array_push(&rows, pad);
        if (rows.len) {
            add_rows(b, rows.items, (u32)rows.len);
            array_clear(&rows);
        }
        if (rv->composing && rv->c_reply == c->id) add_composer(b, file);
    }
    if (resolved) {
        Row r = review_row_of(ROW_RESOLVED, file);
        r.id = first_resolved;
        r.a = resolved;
        r.text = str_fmt(rv->rows_arena, "%u resolved comment%s from %s", resolved,
                         resolved == 1 ? "" : "s", names);
        add_rows(b, &r, 1);
    }
    array_free(&rows);
}

// Comments whose last line is `row` of a document of the file, in the order they were made.
static u32 comments_at(Review *rv, u32 file, const OpenDoc *od, u32 row, u64 *out, u32 cap) {
    u32 n = 0;
    if (!review_settings(rv->app)->comments) return 0;
    for (usize i = 0; i < rv->marks.len && n < cap; i++) {
        RvMark *m = &rv->marks.items[i];
        if (m->file == file && m->od == od && !m->placed && review_mark_row(m, true) == row)
            out[n++] = m->id;
    }
    return n;
}

static bool composer_at(Review *rv, u32 file, const OpenDoc *od, u32 row) {
    if (!rv->composing || rv->c_reply || rv->c_file != file || rv->c_od != od) return false;
    const Buffer *b = od->doc->buf;
    return rope_offset_to_point(buf_text(b), buf_anchor_offset(b, rv->c_end)).row == row;
}

// How far the older side's rows are from the newer side's at a row of the newer side that
// did not change: what the changes above it added and removed.
i64 review_old_shift(const RvFile *f, u32 new_row) {
    i64 shift = 0;
    for (usize h = 0; h < f->hunks.len; h++) {
        const RvHunk *x = &f->hunks.items[h];
        if (x->new_start + x->new_count > new_row) break;
        shift = ((i64)x->old_start + x->old_count) - ((i64)x->new_start + x->new_count);
    }
    return shift;
}

// The split layout's older side for unchanged rows [r0, r1) of the newer side: the same lines
// as the old revision has them, with its own numbers. Blank where it has none.
static void left_context(Builder *b, u32 file, u32 r0, u32 r1) {
    Review *rv = b->rv;
    const RvFile *f = &rv->files.items[file];
    u32 n = r1 - r0, have = 0;
    if (f->before) {
        i64 o0 = (i64)r0 + review_old_shift(f, r0);
        u32 rows = review_content_rows(f->before->doc->buf);
        if (o0 >= 0 && o0 < rows) {
            have = MIN(n, rows - (u32)o0);
            multi_add(b->left, f->before->doc->buf, f->before, (u32)o0, (u32)o0 + have - 1,
                      GAP_JOINED, EXCERPT_TEXT);
        }
    }
    if (have < n) multi_add_space(b->left, space_buffer(rv), NULL, n - have, GAP_JOINED);
}

// Rows [r0, r1) of a document, cut where comments hang below a line.
static void add_lines(Builder *b, u32 file, OpenDoc *od, u32 r0, u32 r1, ExcerptKind kind,
                      i32 hunk) {
    Review *rv = b->rv;
    while (r0 < r1) {
        u32 cut = r1;
        for (u32 r = r0; r < r1; r++) {
            u64 ids[1];
            if (comments_at(rv, file, od, r, ids, 1) || composer_at(rv, file, od, r)) {
                cut = r + 1;
                break;
            }
        }
        multi_add(b->m, od->doc->buf, od, r0, cut - 1, GAP_JOINED, kind);
        push_part(b, file, hunk, UINT32_MAX);
        if (b->left) left_context(b, file, r0, cut);
        u64 ids[32];
        u32 n = comments_at(rv, file, od, cut - 1, ids, ARRAY_LEN(ids));
        if (n) add_threads(b, file, ids, n);
        if (composer_at(rv, file, od, cut - 1)) add_composer(b, file);
        r0 = cut;
    }
}

// What hangs below a line: its comments, and the comment being written on it.
static void add_hanging(Builder *b, u32 file, OpenDoc *od, u32 row) {
    Review *rv = b->rv;
    u64 ids[32];
    u32 n = comments_at(rv, file, od, row, ids, ARRAY_LEN(ids));
    if (n) add_threads(b, file, ids, n);
    if (composer_at(rv, file, od, row)) add_composer(b, file);
}

// A change in the split layout: its old lines at the left and its new ones at the right, the
// first beside the first; the side with fewer lines is blank beside the rest. Cut where
// comments hang below a line of either side.
static void add_pair(Builder *b, u32 fi, u32 h) {
    Review *rv = b->rv;
    RvFile *f = &rv->files.items[fi];
    const RvHunk *x = &f->hunks.items[h];
    u32 oc = f->before ? x->old_count : 0, nc = f->after ? x->new_count : 0, n = MAX(oc, nc);
    for (u32 i = 0; i < n;) {
        u32 cut = n;
        for (u32 k = i; k < n; k++) {
            u64 id[1];
            bool hang = false;
            if (k < oc)
                hang |= comments_at(rv, fi, f->before, x->old_start + k, id, 1) ||
                        composer_at(rv, fi, f->before, x->old_start + k);
            if (k < nc)
                hang |= comments_at(rv, fi, f->after, x->new_start + k, id, 1) ||
                        composer_at(rv, fi, f->after, x->new_start + k);
            if (hang) {
                cut = k + 1;
                break;
            }
        }
        u32 lo = MIN(cut, oc), ro = MIN(cut, nc);
        if (lo > i)
            multi_add(b->left, f->before->doc->buf, f->before, x->old_start + i,
                      x->old_start + lo - 1, GAP_JOINED, EXCERPT_DELETED);
        if (cut > MAX(i, lo))
            multi_add_space(b->left, space_buffer(rv), NULL, cut - MAX(i, lo), GAP_JOINED);
        if (ro > i) {
            multi_add(b->m, f->after->doc->buf, f->after, x->new_start + i, x->new_start + ro - 1,
                      GAP_JOINED, EXCERPT_ADDED);
            push_part(b, fi, (i32)h, UINT32_MAX);
        }
        add_pads(b, fi, (i32)h, cut - MAX(i, ro));
        if (cut <= oc) add_hanging(b, fi, f->before, x->old_start + cut - 1);
        if (cut <= nc) add_hanging(b, fi, f->after, x->new_start + cut - 1);
        i = cut;
    }
}

typedef struct Span {
    u32 a, b;
} Span;
typedef Array(Span) Spans;

static int span_cmp(const void *x, const void *y) {
    const Span *a = x, *b = y;
    return a->a < b->a ? -1 : a->a > b->a;
}

static void spans_add(Spans *s, u32 a, u32 b) {
    if (b > a) array_push(s, ((Span){a, b}));
}

static void spans_merge(Spans *s) {
    if (!s->len) return;
    qsort(s->items, s->len, sizeof *s->items, span_cmp);
    usize k = 0;
    for (usize i = 1; i < s->len; i++) {
        if (s->items[i].a <= s->items[k].b)
            s->items[k].b = MAX(s->items[k].b, s->items[i].b);
        else
            s->items[++k] = s->items[i];
    }
    s->len = k + 1;
}

// Takes [a, b) out of every span.
static void spans_cut(Spans *s, u32 a, u32 b) {
    if (b <= a) return;
    Spans out = {0};
    for (usize i = 0; i < s->len; i++) {
        Span x = s->items[i];
        if (x.b <= a || x.a >= b) {
            array_push(&out, x);
            continue;
        }
        spans_add(&out, x.a, a);
        spans_add(&out, b, x.b);
    }
    array_free(s);
    *s = out;
}

static void add_note(Builder *b, u32 file, const char *text) {
    Row r = review_row_of(ROW_NOTE, file);
    r.text = str_dup(b->rv->rows_arena, str_from_cstr(text));
    add_rows(b, &r, 1);
}

static void add_expander(Builder *b, u32 file, u8 sub, u32 a, u32 z, bool blocked) {
    Row r = review_row_of(ROW_EXPAND, file);
    r.sub = sub;
    r.a = a;
    r.b = z;
    r.blocked = blocked;
    add_rows(b, &r, 1);
}

// The header of the changes [h0, h1) of a file, which are shown with the rows [first, end) of
// the newer side around them: "@@ -12,7 +12,9 @@", as a patch names them, and the mark of
// those changes. It also stands for the unchanged rows [a, z) hidden above it, which it
// unfolds as an expander does.
static void add_hunk_row(Builder *b, u32 file, u8 sub, u32 a, u32 z, bool blocked, u32 h0, u32 h1,
                         u32 first, u32 end) {
    const RvFile *f = &b->rv->files.items[file];
    Row r = review_row_of(ROW_HUNK, file);
    r.sub = sub;
    r.a = a;
    r.b = z;
    r.blocked = blocked;
    r.h0 = h0;
    r.h1 = h1;
    u32 added = 0, removed = 0;
    for (u32 h = h0; h < h1; h++) {
        added += f->hunks.items[h].new_count;
        removed += f->hunks.items[h].old_count;
    }
    u32 new_count = end - first, old_count = new_count - added + removed;
    i64 old_first = (i64)first + review_old_shift(f, first);
    r.text = str_fmt(b->rv->rows_arena, "@@ -%lld,%u +%u,%u @@",
                     (long long)(old_count ? old_first + 1 : old_first), old_count,
                     new_count ? first + 1 : first, new_count);
    add_rows(b, &r, 1);
}

// Whether change h of a file is shown in the span [a, z) of its newer side; `more` says that
// another span follows.
static bool hunk_in_span(const Builder *b, const RvFile *f, usize h, u32 a, u32 z, bool more) {
    const RvHunk *x = &f->hunks.items[h];
    if ((b->include && !b->include[h]) || x->new_start < a || x->new_start > z) return false;
    return !(x->new_start == z && (x->new_count || more));
}

// Comments that found no line shown: at the end of their file.
static void add_left_over(Builder *b, u32 file) {
    Review *rv = b->rv;
    u64 ids[64];
    u32 n = 0;
    for (usize i = 0; i < rv->marks.len && n < ARRAY_LEN(ids); i++) {
        RvMark *m = &rv->marks.items[i];
        if (m->file == file && !m->placed && m->id < PROPOSAL_MARK) ids[n++] = m->id;
    }
    // With changes filtered out, a comment not shown may be on one of them.
    if (b->filtered && b->include) return;
    if (n && review_settings(rv->app)->comments && b->step == UINT32_MAX) {
        add_note(b, file, "Comments on lines this review no longer shows:");
        add_threads(b, file, ids, n);
    }
}

static void add_file(Builder *b, u32 fi) {
    Review *rv = b->rv;
    RvFile *f = &rv->files.items[fi];
    Row head[2] = {review_row_of(ROW_GAP, fi), review_row_of(ROW_FILE, fi)};
    array_push(&rv->cards, (u32)rv->parts.len);
    add_rows(b, head, 2);
    if (f->fold) return;
    if (f->binary) {
        add_note(b, fi, "A binary file: its content is not shown.");
        return;
    }
    if (f->too_big) {
        add_note(b, fi, "Over 4 MB, or not readable: not shown.");
        return;
    }
    if (!f->hunks.len) {
        add_note(b, fi,
                 f->f.status == 'R'   ? "Renamed, with nothing changed inside."
                 : f->f.status == 'C' ? "Copied, with nothing changed inside."
                                      : "Nothing changed in the text (its mode, perhaps).");
        add_left_over(b, fi);
        return;
    }
    u32 ctx = review_settings(rv->app)->context;
    u32 rows = f->after ? review_content_rows(f->after->doc->buf) : 0;
    if (!f->after || !rows) {
        // Deleted, or emptied: the old lines are all there is.
        for (usize h = 0; h < f->hunks.len; h++) {
            RvHunk *x = &f->hunks.items[h];
            if (b->include && !b->include[h]) continue;
            add_hunk_row(b, fi, 0, 0, 0, false, (u32)h, (u32)h + 1, 0, 0);
            if (b->left)
                add_pair(b, fi, (u32)h);
            else if (f->before && x->old_count)
                add_lines(b, fi, f->before, x->old_start, x->old_start + x->old_count,
                          EXCERPT_DELETED, (i32)h);
        }
        add_left_over(b, fi);
        return;
    }
    Spans shown = {0};
    for (usize h = 0; h < f->hunks.len; h++) {
        RvHunk *x = &f->hunks.items[h];
        if (b->include && !b->include[h]) continue;
        u32 a = x->new_start > ctx ? x->new_start - ctx : 0;
        spans_add(&shown, a, MIN(x->new_start + x->new_count + ctx, rows));
        if (!x->new_count && x->new_start >= rows) spans_add(&shown, a, rows);
    }
    if (rv->full && !b->include) spans_add(&shown, 0, rows);
    if (!b->include || b->filtered) {
        for (usize i = 0; i + 1 < f->reveal.len; i += 2)
            spans_add(&shown, MIN(f->reveal.items[i], rows), MIN(f->reveal.items[i + 1], rows));
        // The lines of the comments on the newer side, wherever they are.
        for (usize i = 0; i < rv->marks.len && review_settings(rv->app)->comments; i++) {
            RvMark *m = &rv->marks.items[i];
            if (m->file != fi || m->od != f->after) continue;
            spans_add(&shown, MIN(review_mark_row(m, false), rows),
                      MIN(review_mark_row(m, true) + 1, rows));
        }
        if (rv->composing && !rv->c_reply && rv->c_file == fi && rv->c_od == f->after) {
            const Buffer *ab = f->after->doc->buf;
            u32 r = rope_offset_to_point(buf_text(ab), buf_anchor_offset(ab, rv->c_end)).row;
            spans_add(&shown, MIN(r, rows), MIN(r + 1, rows));
        }
    }
    spans_merge(&shown);
    bool blocked_any = false;
    if (b->include) {
        // Lines of changes that belong to other steps are not shown as if unchanged.
        for (usize h = 0; h < f->hunks.len; h++) {
            RvHunk *x = &f->hunks.items[h];
            if (b->include[h]) continue;
            spans_cut(&shown, x->new_start, x->new_start + MAX(x->new_count, 1));
            blocked_any = true;
        }
    }
    u32 prev = 0;
    for (usize s = 0; s < shown.len; s++) {
        Span sp = shown.items[s];
        bool above = false, above_blocked = false;
        if (sp.a > prev) {
            bool blocked = false;
            for (usize h = 0; blocked_any && h < f->hunks.len; h++) {
                RvHunk *x = &f->hunks.items[h];
                blocked |= !b->include[h] && x->new_start < sp.a &&
                           x->new_start + MAX(x->new_count, 1) > prev;
            }
            above = true;
            above_blocked = blocked;
        }
        // The changes of this span have one header, which also unfolds what is hidden above.
        u32 h0 = UINT32_MAX, h1 = 0;
        for (usize h = 0; h < f->hunks.len; h++) {
            if (!hunk_in_span(b, f, h, sp.a, sp.b, s + 1 < shown.len)) continue;
            h0 = MIN(h0, (u32)h);
            h1 = (u32)h + 1;
        }
        if (h1)
            add_hunk_row(b, fi, s == 0 ? 0 : 1, above ? prev : sp.a, sp.a, above_blocked, h0, h1,
                         sp.a, sp.b);
        else if (above)
            add_expander(b, fi, s == 0 ? 0 : 1, prev, sp.a, above_blocked);
        u32 r = sp.a;
        for (usize h = 0; h < f->hunks.len; h++) {
            RvHunk *x = &f->hunks.items[h];
            if (!hunk_in_span(b, f, h, sp.a, sp.b, s + 1 < shown.len)) continue;
            if (x->new_start > r) add_lines(b, fi, f->after, r, x->new_start, EXCERPT_TEXT, -1);
            if (b->left) {
                add_pair(b, fi, (u32)h);
            } else {
                if (x->old_count && f->before)
                    add_lines(b, fi, f->before, x->old_start, x->old_start + x->old_count,
                              EXCERPT_DELETED, (i32)h);
                if (x->new_count)
                    add_lines(b, fi, f->after, x->new_start, x->new_start + x->new_count,
                              EXCERPT_ADDED, (i32)h);
            }
            r = MAX(r, x->new_start + x->new_count);
        }
        if (sp.b > r) add_lines(b, fi, f->after, r, sp.b, EXCERPT_TEXT, -1);
        prev = sp.b;
    }
    if (prev < rows && shown.len) add_expander(b, fi, 2, prev, rows, false);
    array_free(&shown);
    add_left_over(b, fi);
}

bool review_find_key(Review *rv, const char *key, HunkRef *out) {
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        for (usize h = 0; h < f->hunks.len; h++) {
            if (memcmp(f->hunks.items[h].key, key, 32)) continue;
            *out = (HunkRef){(u32)i, (u32)h};
            return true;
        }
    }
    return false;
}

// Rows the text of a step takes in the column beside it, in rows of the view.
static u32 step_rows(Review *rv, u32 s, f32 width, f32 line_h) {
    App *app = rv->app;
    FontMetrics um = fontset_metrics(app->win->ui_fonts);
    if (s >= rv->guide.step_count || line_h <= 0) return 2;
    const ReviewStep *st = &rv->guide.steps[s];
    u32 lines = 3; // title, the counter, a blank
    Str body = st->body;
    for (u32 guard = 0; body.len && guard < 200; guard++, lines++)
        review_wrap_next(app->win->ui_fonts, &body, width);
    // The files of the step.
    u32 files = 0;
    u32 last = UINT32_MAX;
    for (u32 k = 0; k < st->hunk_count; k++) {
        HunkRef h;
        if (review_find_key(rv, st->hunks[k], &h) && h.file != last) files++, last = h.file;
    }
    f32 px_h = (f32)(lines + 1) * (um.line_height + px(app, 4)) +
               (f32)files * (um.line_height + px(app, 8)) + px(app, 40);
    return (u32)ceilf(px_h / line_h);
}

static void build_guide(Builder *b) {
    Review *rv = b->rv;
    Tab *t = review_tab_of(rv->app, rv);
    f32 line_h = t ? t->view.line_h : 0;
    f32 width = rv->side.w - px(rv->app, 40);
    for (u32 s = 0; s < rv->guide.step_count; s++) {
        const ReviewStep *st = &rv->guide.steps[s];
        b->step = s;
        StepPlace place = {(u32)rv->parts.len, 0};
        Row head = review_row_of(ROW_STEP, UINT32_MAX);
        head.step = s;
        Row both[2] = {head, head};
        add_rows(b, both, s ? 2 : 1);
        // Its files, each with only its own changes.
        for (usize fi = 0; fi < rv->files.len; fi++) {
            RvFile *f = &rv->files.items[fi];
            u8 *include = arena_push_zero(rv->rows_arena, f->hunks.len + 1, 1);
            bool any = false;
            for (u32 k = 0; k < st->hunk_count; k++) {
                HunkRef h;
                if (review_find_key(rv, st->hunks[k], &h) && h.file == fi)
                    include[h.hunk] = 1, any = true;
                if (!f->hunks.len && !memcmp(st->hunks[k], f->key, 32)) any = true;
            }
            if (!any) continue;
            b->include = include;
            add_file(b, (u32)fi);
            b->include = NULL;
        }
        // Room for the text beside it.
        u32 have = 0;
        for (usize p = place.first_part; p < rv->parts.len; p++) {
            Excerpt ex = multi_excerpt(b->m, (u32)p);
            have += 1 + (ex.end > ex.start ? (u32)(ex.end - ex.start) / 40 : 0);
        }
        u32 need = step_rows(rv, s, width, line_h);
        u32 rows_now = 0;
        if (rv->parts.len > place.first_part) {
            Excerpt a = multi_excerpt(b->m, place.first_part);
            Excerpt z = multi_excerpt(b->m, (u32)rv->parts.len - 1);
            const Rope *mr = buf_text(multi_buffer(b->m));
            rows_now =
                rope_offset_to_point(mr, z.end).row - rope_offset_to_point(mr, a.start).row + 1;
        }
        UNUSED(have);
        if (rows_now < need) {
            Row fill[64];
            u32 n = MIN(need - rows_now, (u32)ARRAY_LEN(fill));
            for (u32 i = 0; i < n; i++) fill[i] = head;
            add_rows(b, fill, n);
        }
        place.last_part = (u32)rv->parts.len - 1;
        array_push(&rv->steps, place);
    }
    b->step = UINT32_MAX;
}

// Whether the two sides are shown side by side: asked for, in the Diff, in a tab wide enough
// for two columns of text.
bool review_split_wanted(const Review *rv) {
    return rv->split && rv->mode == MODE_DIFF && rv->view_area.w >= px(rv->app, SPLIT_MIN_PT);
}

bool review_left_gap_row(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                         f32 y);
u32 review_left_words(void *user, EditorView *view, u32 row_start, u32 row_end, u32 *starts,
                      u32 *ends, u32 cap);

// The older side's own excerpts and view, made the first time the split layout is shown.
static void left_make(Review *rv) {
    if (rv->l_od) return;
    Document *doc = doc_new(1);
    buf_free(doc->buf);
    MultiBuffer *m = multi_new();
    doc->buf = multi_buffer(m);
    rv->l_od = app_add_virtual(rv->app, doc, "Review (older side)");
    rv->l_od->multi = m;
    multi_hold(rv->od, rv->l_od);
    rv->l_ed = editor_new(doc->buf);
    eview_init(rv->app, &rv->l_view, rv->l_ed);
    rv->l_view.od = rv->l_od;
    rv->l_view.focused = false;
    rv->l_view.scrollbar_alpha = 0;
    rv->l_hooks =
        (ViewHooks){.user = rv, .gap_row = review_left_gap_row, .words = review_left_words};
    rv->l_view.hooks = &rv->l_hooks;
}

void review_rebuild(Review *rv) {
    App *app = rv->app;
    Tab *t = review_tab_of(app, rv);
    MultiBuffer *m = rv->od->multi;
    if (!m) return;
    rv->build_due = false;
    bool split = review_split_wanted(rv);
    if (split) left_make(rv);
    if (t && split != rv->split_on) {
        // The sides line up only when no line takes two rows.
        if (split) rv->wrap_was = t->view.wrap;
        t->view.wrap = split ? false : rv->wrap_was;
    }
    rv->split_on = split;
    if (rv->l_od) multi_clear(rv->l_od->multi);
    // Come back to the same line of the same file.
    u32 at = 0;
    OpenDoc *was = t ? multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at) : NULL;
    Buffer *was_buf = was ? was->doc->buf : NULL;
    // A cursor on a file's header, or on a row of it that is not a line, comes back to that file.
    i32 was_card =
        t && !was_buf && rv->built ? review_card_at(rv, sel_head(editor_primary(t->ed))) : -1;
    f64 scroll = t ? t->view.target_y : 0;
    if (rv->composing && rv->c_ed) {
        u32 lines = rope_line_count(buf_text(rv->c_buf));
        rv->c_rows = CLAMP(lines, 3, 12) + 2;
    }
    multi_clear(m);
    array_clear(&rv->rows);
    array_clear(&rv->parts);
    array_clear(&rv->cards);
    array_clear(&rv->steps);
    array_clear(&rv->list); // listed again: the filter may show other files
    if (rv->rows_arena) arena_free(rv->rows_arena);
    rv->rows_arena = arena_new(0);
    for (usize i = 0; i < rv->marks.len; i++) rv->marks.items[i].placed = false;
    rv->c_part = UINT32_MAX;
    f32 view_w = rv->view_area.w > 0 ? rv->view_area.w : px(app, 800);
    f32 gutter = t ? t->view.text_x - t->view.area.x : px(app, 60);
    Builder b = {.rv = rv,
                 .m = m,
                 .left = split ? rv->l_od->multi : NULL,
                 .wrap_w = MIN(view_w - gutter - px(app, 80), px(app, CARD_MAX_PT) - px(app, 60)),
                 .step = UINT32_MAX};
    rv->built_width = view_w;
    if (!rv->listed) {
        add_note(&b, UINT32_MAX, rv->listing ? "Listing what changed…" : "");
    } else if (rv->error[0]) {
        add_note(&b, UINT32_MAX, rv->error);
    } else if (!rv->files.len) {
        char text[320];
        snprintf(text, sizeof text, "Nothing changed against %s.", rv->sides.label);
        add_note(&b, UINT32_MAX, text);
    } else if (rv->mode == MODE_GUIDE && rv->guide.step_count) {
        build_guide(&b);
    } else {
        // Only what the bar's filter asks for: the changes not read yet, those read, or all.
        u32 shown = 0;
        for (usize fi = 0; fi < rv->files.len; fi++) {
            RvFile *f = &rv->files.items[fi];
            if (!review_file_shown(rv, f)) continue;
            u8 *include = arena_push_zero(rv->rows_arena, f->hunks.len + 1, 1);
            bool all = true;
            for (usize h = 0; h < f->hunks.len; h++) {
                include[h] = review_key_shown(rv, f->hunks.items[h].key);
                all &= include[h] != 0;
            }
            b.filtered = true;
            b.include = all ? NULL : include;
            add_file(&b, (u32)fi);
            b.include = NULL;
            b.filtered = false;
            shown++;
        }
        if (!shown)
            add_note(&b, UINT32_MAX,
                     rv->filter == FILTER_UNREVIEWED ? "All changes reviewed."
                     : rv->filter == FILTER_REVIEWED
                         ? "Nothing reviewed yet. Mark as reviewed, on a change, or Reviewed, on "
                           "a file, puts it here."
                         : "No changes.");
    }
    Row end[2] = {review_row_of(ROW_GAP, UINT32_MAX), review_row_of(ROW_GAP, UINT32_MAX)};
    add_rows(&b, end, 2);
    // Revisions shown are not checked out: they take no edit.
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        if (f->before) multi_protect(m, f->before->doc->buf);
        if (f->after && !f->live) multi_protect(m, f->after->doc->buf);
        if (f->after && f->live && f->after->missing) multi_protect(m, f->after->doc->buf);
    }
    multi_protect(m, rv->blank);
    if (split) {
        MultiBuffer *left = rv->l_od->multi;
        for (usize i = 0; i < rv->files.len; i++) {
            RvFile *f = &rv->files.items[i];
            if (!f->before) continue;
            multi_hold(rv->l_od, f->before);
            multi_protect(left, f->before->doc->buf);
        }
        multi_protect(left, rv->blank);
        editor_set_cursor(rv->l_ed, 0);
        rv->l_view.seen_revision = editor_revision(rv->l_ed);
    }
    if (t) {
        u32 back;
        // The view stays where it was: moving the cursor back must not scroll to it.
        bool stay = true;
        if (was_buf && multi_from_source(m, was_buf, at, &back)) {
            editor_set_cursor(t->ed, back);
        } else if (was_card >= 0 && (usize)was_card < rv->cards.len) {
            editor_set_cursor(t->ed, review_card_caret(rv, (u32)was_card));
        } else if (rv->cards.len) {
            editor_set_cursor(t->ed, review_card_caret(rv, 0));
            stay = rv->built;
        } else {
            editor_set_cursor(t->ed, 0);
            stay = rv->built;
        }
        if (stay) {
            t->view.target_y = t->view.scroll_y = scroll;
            t->view.seen_revision = editor_revision(t->ed);
        }
        rv->built = true;
    }
    app->dirty = true;
}
