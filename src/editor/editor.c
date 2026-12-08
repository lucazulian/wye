#include "editor/editor.h"

#include "base/array.h"
#include "base/grapheme.h"
#include "base/map.h"
#include "base/regex.h"
#include "base/utf8.h"

#include <stdlib.h>

typedef struct Sel {
    Anchor start, end;
    bool reversed;
    i32 goal; // column kept while moving up and down, -1 when unset
} Sel;

typedef Array(Sel) Sels;
typedef Array(SelRange) Ranges;

// Selections before and after one undo step, restored on undo and redo.
typedef struct SelState {
    Sels before, after;
    u32 primary_before, primary_after;
} SelState;

// A snippet's tab stop. The anchors lean outwards, so typing fills it.
typedef struct Stop {
    u32 number;
    Anchor start, end;
} Stop;

typedef enum EditKind { EDIT_OTHER, EDIT_TYPE, EDIT_DELETE } EditKind;

#define FIND_MAX_MATCHES 200000
#define UNDO_GROUP_MS 1000

struct Editor {
    Buffer *buf;
    DisplayMap *dm;
    Sels sels;
    u32 primary;
    u64 revision;
    u64 now_ms;
    u32 indent_width;
    bool use_tabs;
    u32 page_rows;
    bool publish;

    Map states; // first edit of a transaction -> index into state_list
    Array(SelState) state_list;
    i64 open_state; // state of the transaction being typed into, or -1
    EditKind last_kind;
    u64 last_time, last_rev;
    usize ops_before;
    Sels saved; // selections when the current edit began
    u32 saved_primary;

    char *query;
    u32 query_len;
    u32 find_flags;
    Regex *regex;
    Ranges matches;
    usize matches_rev;
    bool matches_valid;

    SelRange drag_origin;

    Array(Stop) stops; // of the snippet being filled in, in visiting order
    usize stop;        // the first one of the group being edited

    Syntax *syntax;
    Ranges grow_stack; // selections to return to when shrinking
    u64 grow_revision; // revision right after the last grow or shrink
};

// --- small text helpers -------------------------------------------------------

static const Rope *text(const Editor *ed) {
    return buf_text(ed->buf);
}

static int byte_at(const Editor *ed, u32 offset) {
    if (offset >= rope_len(text(ed))) return -1;
    char c;
    rope_read(text(ed), offset, offset + 1, &c);
    return (u8)c;
}

static Str read_range(const Editor *ed, Arena *arena, u32 start, u32 end) {
    char *p = arena_push(arena, (usize)(end - start) + 1, 1);
    u32 n = rope_read(text(ed), start, end, p);
    p[n] = 0;
    return (Str){p, n};
}

// Text of the line containing offset; *line_start gets its first offset.
static Str line_at(const Editor *ed, Arena *arena, u32 offset, u32 *line_start) {
    u32 row = rope_offset_to_point(text(ed), offset).row;
    u32 start = rope_line_start(text(ed), row);
    u32 end = rope_line_end(text(ed), row);
    *line_start = start;
    return read_range(ed, arena, start, end);
}

typedef enum CharClass { CLASS_SPACE, CLASS_WORD, CLASS_PUNCT } CharClass;

static CharClass class_of(u8 c) {
    if (c == ' ' || c == '\t' || c == '\n') return CLASS_SPACE;
    if (c >= 0x80 || c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
        (c >= 'A' && c <= 'Z'))
        return CLASS_WORD;
    return CLASS_PUNCT;
}

static u32 leading_space(Str line) {
    u32 i = 0;
    while (i < line.len && (line.ptr[i] == ' ' || line.ptr[i] == '\t')) i++;
    return i;
}

static char closer_of(char c) {
    switch (c) {
    case '(':
        return ')';
    case '[':
        return ']';
    case '{':
        return '}';
    case '"':
        return '"';
    default:
        return 0;
    }
}

// --- selections ---------------------------------------------------------------

static Sel make_sel(const Editor *ed, SelRange r, i32 goal) {
    Sel s;
    if (r.start == r.end) {
        s.start = s.end = buf_anchor_at(ed->buf, r.start, BIAS_LEFT);
    } else {
        // Biased inwards, so text typed at either edge stays outside.
        s.start = buf_anchor_at(ed->buf, r.start, BIAS_RIGHT);
        s.end = buf_anchor_at(ed->buf, r.end, BIAS_LEFT);
    }
    s.reversed = r.reversed && r.start != r.end;
    s.goal = goal;
    return s;
}

static SelRange resolve(const Editor *ed, const Sel *s) {
    SelRange r = {buf_anchor_offset(ed->buf, s->start), buf_anchor_offset(ed->buf, s->end),
                  s->reversed};
    if (r.end < r.start) r.end = r.start;
    return r;
}

static void publish(Editor *ed) {
    if (!ed->publish) return;
    Selection *out = malloc(MAX(ed->sels.len, 1) * sizeof(Selection));
    ASSERT(out);
    for (usize i = 0; i < ed->sels.len; i++)
        out[i] =
            (Selection){ed->sels.items[i].start, ed->sels.items[i].end, ed->sels.items[i].reversed};
    buf_set_selections(ed->buf, out, (u32)ed->sels.len);
    free(out);
}

// Sorts and merges overlapping selections; keeps track of the primary.
static void normalize(Editor *ed) {
    usize n = ed->sels.len;
    if (n <= 1) {
        ed->primary = 0;
        return;
    }
    Ranges r = {0};
    Array(u32) order = {0};
    for (usize i = 0; i < n; i++) {
        array_push(&r, resolve(ed, &ed->sels.items[i]));
        array_push(&order, (u32)i);
    }
    for (usize i = 1; i < n; i++) { // insertion sort: almost always sorted already
        u32 o = order.items[i];
        usize j = i;
        while (j > 0 && r.items[order.items[j - 1]].start > r.items[o].start) {
            order.items[j] = order.items[j - 1];
            j--;
        }
        order.items[j] = o;
    }
    Sels out = {0};
    Ranges merged = {0};
    u32 primary = 0;
    for (usize k = 0; k < n; k++) {
        u32 i = order.items[k];
        SelRange cur = r.items[i];
        bool overlaps =
            merged.len > 0 &&
            (cur.start < array_last(&merged).end ||
             (cur.start == array_last(&merged).end &&
              (cur.start == cur.end || array_last(&merged).start == array_last(&merged).end)));
        if (overlaps) {
            SelRange *last = &array_last(&merged);
            if (cur.end > last->end || i == ed->primary) {
                last->end = MAX(last->end, cur.end);
                array_last(&out) = make_sel(ed, *last, -1);
            }
        } else {
            array_push(&merged, cur);
            array_push(&out, ed->sels.items[i]);
        }
        if (i == ed->primary) primary = (u32)out.len - 1;
    }
    array_free(&ed->sels);
    ed->sels = out;
    ed->primary = primary;
    array_free(&r);
    array_free(&order);
    array_free(&merged);
}

// Called after every change of selections or text.
static void touched(Editor *ed) {
    normalize(ed);
    dmap_sync(ed->dm);
    // A cursor must never sit inside folded text.
    for (usize i = 0; i < ed->sels.len; i++) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        u32 row = rope_offset_to_point(text(ed), sel_head(r)).row;
        if (dmap_is_hidden(ed->dm, row)) dmap_unfold(ed->dm, row);
    }
    ed->revision++;
    publish(ed);
}

static void set_ranges(Editor *ed, const SelRange *r, u32 n, u32 primary) {
    array_clear(&ed->sels);
    for (u32 i = 0; i < n; i++) array_push(&ed->sels, make_sel(ed, r[i], -1));
    ed->primary = primary < n ? primary : 0;
    touched(ed);
}

static u32 clamp_offset(const Editor *ed, u32 offset) {
    return rope_clip(text(ed), MIN(offset, rope_len(text(ed))), false);
}

static SelRange range_of(const Editor *ed, u32 tail, u32 head) {
    tail = clamp_offset(ed, tail);
    head = clamp_offset(ed, head);
    return (SelRange){MIN(tail, head), MAX(tail, head), head < tail};
}

Editor *editor_new(Buffer *buf) {
    Editor *ed = calloc(1, sizeof *ed);
    ASSERT(ed);
    ed->buf = buf;
    ed->dm = dmap_new(buf);
    ed->indent_width = 4;
    ed->page_rows = 20;
    ed->open_state = -1;
    SelState none = {0};
    array_push(&ed->state_list, none); // index 0 means "no state"
    array_push(&ed->sels, make_sel(ed, (SelRange){0, 0, false}, -1));
    return ed;
}

void editor_free(Editor *ed) {
    if (!ed) return;
    dmap_free(ed->dm);
    array_free(&ed->sels);
    array_free(&ed->saved);
    for (usize i = 0; i < ed->state_list.len; i++) {
        array_free(&ed->state_list.items[i].before);
        array_free(&ed->state_list.items[i].after);
    }
    array_free(&ed->state_list);
    map_free(&ed->states);
    free(ed->query);
    regex_free(ed->regex);
    array_free(&ed->matches);
    array_free(&ed->grow_stack);
    array_free(&ed->stops);
    free(ed);
}

Buffer *editor_buffer(const Editor *ed) {
    return ed->buf;
}
DisplayMap *editor_display(Editor *ed) {
    dmap_sync(ed->dm);
    return ed->dm;
}
u64 editor_revision(const Editor *ed) {
    return ed->revision + buf_text_edit_count(ed->buf);
}
void editor_set_time(Editor *ed, u64 now_ms) {
    ed->now_ms = now_ms;
}
void editor_set_indent(Editor *ed, u32 width, bool use_tabs) {
    ed->indent_width = CLAMP(width, 1, 16);
    ed->use_tabs = use_tabs;
}
void editor_set_syntax(Editor *ed, Syntax *syntax) {
    ed->syntax = syntax;
    array_clear(&ed->grow_stack);
}
void editor_set_page_rows(Editor *ed, u32 rows) {
    ed->page_rows = MAX(rows, 1);
}
void editor_set_publish_selections(Editor *ed, bool on) {
    ed->publish = on;
    publish(ed);
}

u32 editor_sel_count(const Editor *ed) {
    return (u32)ed->sels.len;
}
SelRange editor_sel(const Editor *ed, u32 index) {
    return resolve(ed, &ed->sels.items[index]);
}
SelRange editor_primary(const Editor *ed) {
    return resolve(ed, &ed->sels.items[ed->primary]);
}

void editor_set_cursor(Editor *ed, u32 offset) {
    SelRange r = range_of(ed, offset, offset);
    set_ranges(ed, &r, 1, 0);
}

void editor_select(Editor *ed, u32 tail, u32 head) {
    SelRange r = range_of(ed, tail, head);
    set_ranges(ed, &r, 1, 0);
}

void editor_add_selection(Editor *ed, u32 tail, u32 head) {
    array_push(&ed->sels, make_sel(ed, range_of(ed, tail, head), -1));
    ed->primary = (u32)ed->sels.len - 1;
    touched(ed);
}

void editor_extend_to(Editor *ed, u32 head) {
    SelRange p = editor_primary(ed);
    ed->sels.items[ed->primary] = make_sel(ed, range_of(ed, sel_tail(p), head), -1);
    touched(ed);
}

void editor_select_all(Editor *ed) {
    editor_select(ed, 0, rope_len(text(ed)));
}

// The run of same-class characters around an offset.
static SelRange word_at(const Editor *ed, u32 offset) {
    ArenaMark scratch = scratch_begin(NULL);
    u32 ls;
    Str line = line_at(ed, scratch.arena, clamp_offset(ed, offset), &ls);
    u32 i = MIN(offset - ls, (u32)line.len);
    SelRange r = {ls + i, ls + i, false};
    if (line.len > 0) {
        if (i == line.len) i--;
        // Prefer the word just before the offset to the space after it.
        if (i > 0 && class_of((u8)line.ptr[i]) == CLASS_SPACE &&
            class_of((u8)line.ptr[i - 1]) != CLASS_SPACE)
            i--;
        CharClass cls = class_of((u8)line.ptr[i]);
        u32 a = i, b = i;
        while (a > 0 && class_of((u8)line.ptr[a - 1]) == cls) a--;
        while (b < line.len && class_of((u8)line.ptr[b]) == cls) b++;
        r = (SelRange){ls + a, ls + b, false};
    }
    scratch_end(scratch);
    return r;
}

static SelRange line_range_at(const Editor *ed, u32 offset) {
    u32 row = rope_offset_to_point(text(ed), clamp_offset(ed, offset)).row;
    u32 start = rope_line_start(text(ed), row);
    u32 end = MIN(rope_line_end(text(ed), row) + 1, rope_len(text(ed)));
    return (SelRange){start, end, false};
}

void editor_select_word_at(Editor *ed, u32 offset, bool add) {
    SelRange r = word_at(ed, offset);
    ed->drag_origin = r;
    if (add)
        editor_add_selection(ed, r.start, r.end);
    else
        editor_select(ed, r.start, r.end);
}

void editor_select_line_at(Editor *ed, u32 offset, bool add) {
    SelRange r = line_range_at(ed, offset);
    ed->drag_origin = r;
    if (add)
        editor_add_selection(ed, r.start, r.end);
    else
        editor_select(ed, r.start, r.end);
}

static void extend_from_origin(Editor *ed, SelRange unit) {
    SelRange o = ed->drag_origin;
    SelRange r = unit.start < o.start ? (SelRange){unit.start, o.end, true}
                                      : (SelRange){o.start, MAX(unit.end, o.end), false};
    ed->sels.items[ed->primary] = make_sel(ed, r, -1);
    touched(ed);
}

void editor_extend_by_word(Editor *ed, u32 offset) {
    extend_from_origin(ed, word_at(ed, offset));
}

void editor_extend_by_line(Editor *ed, u32 offset) {
    extend_from_origin(ed, line_range_at(ed, offset));
}

void editor_collapse(Editor *ed) {
    SelRange p = editor_primary(ed);
    if (ed->sels.len == 1) p.start = p.end = sel_head(p);
    p.reversed = p.reversed && p.start != p.end;
    set_ranges(ed, &p, 1, 0);
}

// --- movement -----------------------------------------------------------------

static u32 move_target(Editor *ed, u32 head, Motion m, i32 *goal) {
    const Rope *rope = text(ed);
    u32 len = rope_len(rope);
    if (m == MOVE_DOC_START) return 0;
    if (m == MOVE_DOC_END) return len;
    if (m == MOVE_UP || m == MOVE_DOWN || m == MOVE_PAGE_UP || m == MOVE_PAGE_DOWN) {
        DisplayPoint p = dmap_offset_to_point(ed->dm, head, BIAS_RIGHT);
        if (*goal < 0) *goal = (i32)p.col;
        u32 step = (m == MOVE_UP || m == MOVE_DOWN) ? 1 : ed->page_rows;
        u32 rows = dmap_row_count(ed->dm);
        if (m == MOVE_UP || m == MOVE_PAGE_UP) {
            if (p.row == 0) return 0;
            p.row = p.row > step ? p.row - step : 0;
        } else {
            if (p.row + 1 >= rows) return len;
            p.row = MIN(p.row + step, rows - 1);
        }
        p.col = (u32)*goal;
        return dmap_point_to_offset(ed->dm, p);
    }
    ArenaMark scratch = scratch_begin(NULL);
    u32 ls;
    Str line = line_at(ed, scratch.arena, head, &ls);
    u32 i = head - ls;
    u32 target = head;
    switch (m) {
    case MOVE_LEFT:
        if (i == 0)
            target = head > 0 ? head - 1 : 0;
        else
            target = ls + (u32)grapheme_prev(line, i);
        break;
    case MOVE_RIGHT:
        if (i >= line.len)
            target = MIN(head + 1, len);
        else
            target = ls + (u32)grapheme_next(line, i);
        break;
    case MOVE_WORD_LEFT:
        if (i == 0) {
            target = head > 0 ? head - 1 : 0;
        } else {
            while (i > 0 && class_of((u8)line.ptr[i - 1]) == CLASS_SPACE) i--;
            if (i > 0) {
                CharClass cls = class_of((u8)line.ptr[i - 1]);
                while (i > 0 && class_of((u8)line.ptr[i - 1]) == cls) i--;
            }
            target = ls + i;
        }
        break;
    case MOVE_WORD_RIGHT:
        if (i >= line.len) {
            target = MIN(head + 1, len);
        } else {
            while (i < line.len && class_of((u8)line.ptr[i]) == CLASS_SPACE) i++;
            if (i < line.len) {
                CharClass cls = class_of((u8)line.ptr[i]);
                while (i < line.len && class_of((u8)line.ptr[i]) == cls) i++;
            }
            target = ls + i;
        }
        break;
    case MOVE_LINE_START: {
        u32 first = leading_space(line);
        target = ls + (i == first ? 0 : first);
        break;
    }
    case MOVE_LINE_END:
        target = ls + (u32)line.len;
        break;
    default:
        break;
    }
    scratch_end(scratch);
    return target;
}

void editor_move(Editor *ed, Motion motion, bool extend) {
    dmap_sync(ed->dm);
    bool vertical = motion == MOVE_UP || motion == MOVE_DOWN || motion == MOVE_PAGE_UP ||
                    motion == MOVE_PAGE_DOWN;
    for (usize i = 0; i < ed->sels.len; i++) {
        Sel *s = &ed->sels.items[i];
        SelRange r = resolve(ed, s);
        i32 goal = vertical ? s->goal : -1;
        u32 head = sel_head(r);
        u32 target;
        if (!extend && r.start != r.end && (motion == MOVE_LEFT || motion == MOVE_RIGHT)) {
            // Arrow keys leave a selection at its matching edge.
            target = motion == MOVE_LEFT ? r.start : r.end;
        } else {
            target = move_target(ed, head, motion, &goal);
        }
        SelRange nr = extend ? range_of(ed, sel_tail(r), target) : range_of(ed, target, target);
        *s = make_sel(ed, nr, goal);
    }
    touched(ed);
}

void editor_add_cursor_vertical(Editor *ed, int direction) {
    dmap_sync(ed->dm);
    normalize(ed);
    u32 edge = direction < 0 ? 0 : (u32)ed->sels.len - 1;
    SelRange r = resolve(ed, &ed->sels.items[edge]);
    DisplayPoint p = dmap_offset_to_point(ed->dm, sel_head(r), BIAS_RIGHT);
    i32 goal = ed->sels.items[edge].goal >= 0 ? ed->sels.items[edge].goal : (i32)p.col;
    if (direction < 0 && p.row == 0) return;
    if (direction > 0 && p.row + 1 >= dmap_row_count(ed->dm)) return;
    p.row = direction < 0 ? p.row - 1 : p.row + 1;
    p.col = (u32)goal;
    u32 offset = dmap_point_to_offset(ed->dm, p);
    ed->sels.items[edge].goal = goal;
    array_push(&ed->sels, make_sel(ed, (SelRange){offset, offset, false}, goal));
    ed->primary = (u32)ed->sels.len - 1;
    touched(ed);
}

// --- undo-aware editing --------------------------------------------------------

static void sels_copy(Sels *dst, const Sels *src) {
    array_clear(dst);
    array_append(dst, src->items, src->len);
}

static void begin_edit(Editor *ed, EditKind kind) {
    normalize(ed);
    dmap_sync(ed->dm);
    bool merge = kind != EDIT_OTHER && kind == ed->last_kind && ed->open_state > 0 &&
                 ed->now_ms - ed->last_time < UNDO_GROUP_MS && ed->revision == ed->last_rev;
    if (!merge) ed->open_state = -1;
    buf_merge_next_transaction(ed->buf, merge);
    sels_copy(&ed->saved, &ed->sels);
    ed->saved_primary = ed->primary;
    ed->ops_before = buf_op_count(ed->buf);
    buf_transaction_begin(ed->buf);
}

static void end_edit(Editor *ed, EditKind kind) {
    buf_transaction_end(ed->buf);
    buf_merge_next_transaction(ed->buf, false);
    bool edited = buf_op_count(ed->buf) > ed->ops_before;
    touched(ed);
    if (!edited) return;
    if (ed->open_state <= 0) {
        // A new undo step: remember the selections it started from, keyed by
        // its first edit so undo can find them.
        SelState st = {0};
        sels_copy(&st.before, &ed->saved);
        st.primary_before = ed->saved_primary;
        array_push(&ed->state_list, st);
        ed->open_state = (i64)ed->state_list.len - 1;
        map_put(&ed->states, opid_key(buf_op(ed->buf, ed->ops_before)->id), (u64)ed->open_state);
    }
    SelState *st = &ed->state_list.items[ed->open_state];
    sels_copy(&st->after, &ed->sels);
    st->primary_after = ed->primary;
    ed->last_kind = kind;
    ed->last_time = ed->now_ms;
    ed->last_rev = ed->revision;
}

// Replaces [start, end) and leaves selection i at start + caret, sel_len long.
static void edit_at(Editor *ed, usize i, u32 start, u32 end, Str s, u32 caret, u32 sel_len) {
    buf_edit(ed->buf, start, end, s);
    ed->sels.items[i] = make_sel(ed, (SelRange){start + caret, start + caret + sel_len, false}, -1);
}

static void restore(Editor *ed, const Operation *op, bool redo) {
    ed->open_state = -1;
    ed->last_kind = EDIT_OTHER;
    u64 idx;
    if (op && op->count_len && map_get(&ed->states, opid_key(op->counts[0].edit), &idx)) {
        const SelState *st = &ed->state_list.items[idx];
        const Sels *src = redo ? &st->after : &st->before;
        if (src->len) {
            sels_copy(&ed->sels, src);
            ed->primary = redo ? st->primary_after : st->primary_before;
            if (ed->primary >= ed->sels.len) ed->primary = 0;
        }
    }
    touched(ed);
}

void editor_undo(Editor *ed) {
    restore(ed, buf_undo(ed->buf), false);
}

void editor_redo(Editor *ed) {
    restore(ed, buf_redo(ed->buf), true);
}

void editor_insert(Editor *ed, Str s) {
    begin_edit(ed, EDIT_OTHER);
    for (usize i = ed->sels.len; i-- > 0;) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        edit_at(ed, i, r.start, r.end, s, (u32)s.len, 0);
    }
    end_edit(ed, EDIT_OTHER);
}

void editor_type(Editor *ed, Str s) {
    char typed = s.len == 1 ? s.ptr[0] : 0;
    char closer = closer_of(typed);
    bool is_closer = typed == ')' || typed == ']' || typed == '}' || typed == '"';
    begin_edit(ed, EDIT_TYPE);
    ArenaMark scratch = scratch_begin(NULL);
    for (usize i = ed->sels.len; i-- > 0;) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        int next = byte_at(ed, r.end);
        if (r.start == r.end && is_closer && next == typed) {
            // Typing a closer that is already there steps over it.
            ed->sels.items[i] = make_sel(ed, (SelRange){r.start + 1, r.start + 1, false}, -1);
            continue;
        }
        if (closer && r.start != r.end) {
            // Wrap the selection in the pair and keep it selected.
            Str inner = read_range(ed, scratch.arena, r.start, r.end);
            Str wrapped = str_fmt(scratch.arena, "%c%.*s%c", typed, STR_ARG(inner), closer);
            edit_at(ed, i, r.start, r.end, wrapped, 1, (u32)inner.len);
            continue;
        }
        bool room = next < 0 || class_of((u8)next) == CLASS_SPACE || next == ')' || next == ']' ||
                    next == '}';
        if (typed == '"') {
            int prev = r.start > 0 ? byte_at(ed, r.start - 1) : -1;
            if (prev >= 0 && class_of((u8)prev) == CLASS_WORD) room = false;
        }
        if (closer && room) {
            char pair[2] = {typed, closer};
            edit_at(ed, i, r.start, r.end, (Str){pair, 2}, 1, 0);
            continue;
        }
        edit_at(ed, i, r.start, r.end, s, (u32)s.len, 0);
    }
    scratch_end(scratch);
    end_edit(ed, EDIT_TYPE);
}

static Str indent_unit(const Editor *ed, Arena *arena) {
    if (ed->use_tabs) return S("\t");
    char *p = arena_push(arena, ed->indent_width, 1);
    memset(p, ' ', ed->indent_width);
    return (Str){p, ed->indent_width};
}

void editor_newline(Editor *ed) {
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    Str unit = indent_unit(ed, scratch.arena);
    for (usize i = ed->sels.len; i-- > 0;) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        u32 ls;
        Str line = line_at(ed, scratch.arena, r.start, &ls);
        // Keep the line's indentation (only the part before the cursor).
        Str indent = str_sub(line, 0, MIN(leading_space(line), r.start - ls));
        int prev = r.start > ls ? (u8)line.ptr[r.start - ls - 1] : -1;
        int next = byte_at(ed, r.end);
        bool opens = prev == '{' || prev == '[' || prev == '(' || prev == ':';
        // The syntax tree knows better: one level deeper than the line where
        // the innermost block around the cursor begins.
        u32 parent_row;
        if (ed->syntax && r.start == r.end) {
            syntax_update(ed->syntax);
            if (syntax_indent_parent(ed->syntax, r.start, &parent_row)) {
                u32 ps = rope_line_start(text(ed), parent_row);
                Str pline = read_range(ed, scratch.arena, ps,
                                       MIN(rope_line_end(text(ed), parent_row), ps + 512));
                indent = str_sub(pline, 0, leading_space(pline));
                opens = true;
            }
        }
        Str first = str_fmt(scratch.arena, "\n%.*s%.*s", STR_ARG(indent), opens ? (int)unit.len : 0,
                            unit.ptr);
        Str all = first;
        // Between a pair: open a block and put the closer on its own line.
        if (prev > 0 && prev != ':' && closer_of((char)prev) && next == closer_of((char)prev))
            all = str_fmt(scratch.arena, "%.*s\n%.*s", STR_ARG(first), STR_ARG(indent));
        edit_at(ed, i, r.start, r.end, all, (u32)first.len, 0);
    }
    scratch_end(scratch);
    end_edit(ed, EDIT_OTHER);
}

// Rows touched by the selections, each once, highest first.
void editor_apply(Editor *ed, const Replacement *edits, u32 count) {
    begin_edit(ed, EDIT_OTHER);
    for (u32 i = count; i-- > 0;) buf_edit(ed->buf, edits[i].start, edits[i].end, edits[i].text);
    end_edit(ed, EDIT_OTHER);
}

// --- completion and snippets ----------------------------------------------------

u32 editor_word_start(const Editor *ed, u32 offset) {
    while (offset > 0 && class_of((u8)byte_at(ed, offset - 1)) == CLASS_WORD) offset--;
    return offset;
}

Snippet editor_expand_snippet(Editor *ed, Arena *arena, Str source) {
    u32 start;
    Str line = line_at(ed, arena, sel_head(editor_primary(ed)), &start);
    return snippet_parse(arena, source, str_sub(line, 0, leading_space(line)),
                         indent_unit(ed, arena));
}

// Selects every range of the group the current stop belongs to.
static void select_stop(Editor *ed) {
    u32 number = ed->stops.items[ed->stop].number;
    Ranges r = {0};
    for (usize i = ed->stop; i < ed->stops.len && ed->stops.items[i].number == number; i++) {
        SelRange s = {buf_anchor_offset(ed->buf, ed->stops.items[i].start),
                      buf_anchor_offset(ed->buf, ed->stops.items[i].end), false};
        s.end = MAX(s.end, s.start);
        array_push(&r, s);
    }
    set_ranges(ed, r.items, (u32)r.len, 0);
    array_free(&r);
    if (number == 0) editor_snippet_end(ed); // the last stop: nothing left to visit
}

void editor_complete(Editor *ed, u32 before, u32 after, const Snippet *sn) {
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    u32 head = sel_head(editor_primary(ed));
    before = MIN(before, head);
    Str typed = read_range(ed, scratch.arena, head - before, head);
    bool single = ed->sels.len == 1;
    u32 end_stop = (u32)sn->text.len;
    for (u32 i = 0; i < sn->count; i++)
        if (sn->stops[i].number == 0) end_stop = sn->stops[i].start;
    u32 base = 0;
    for (usize i = ed->sels.len; i-- > 0;) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        u32 start = r.start, end = r.end;
        if (i == ed->primary) {
            start = MIN(start, head - before);
            end = MIN(MAX(end, head) + after, rope_len(text(ed)));
        } else if (start == end && start >= before &&
                   str_eq(read_range(ed, scratch.arena, start - before, start), typed)) {
            start -= before;
        }
        base = start;
        edit_at(ed, i, start, end, sn->text, end_stop, 0);
    }
    end_edit(ed, EDIT_OTHER);
    scratch_end(scratch);
    editor_snippet_end(ed);
    if (!single || !sn->count || sn->stops[0].number == 0) return;
    for (u32 i = 0; i < sn->count; i++) {
        Stop s = {sn->stops[i].number, buf_anchor_at(ed->buf, base + sn->stops[i].start, BIAS_LEFT),
                  buf_anchor_at(ed->buf, base + sn->stops[i].end, BIAS_RIGHT)};
        array_push(&ed->stops, s);
    }
    ed->stop = 0;
    select_stop(ed);
}

void editor_snippet_end(Editor *ed) {
    array_clear(&ed->stops);
}

bool editor_snippet_next(Editor *ed, bool backward) {
    if (!ed->stops.len) return false;
    // Leaving the snippet with the cursor abandons it.
    u32 head = sel_head(editor_primary(ed)), lo = UINT32_MAX, hi = 0;
    for (usize i = 0; i < ed->stops.len; i++) {
        lo = MIN(lo, buf_anchor_offset(ed->buf, ed->stops.items[i].start));
        hi = MAX(hi, buf_anchor_offset(ed->buf, ed->stops.items[i].end));
    }
    if (head < lo || head > hi) {
        editor_snippet_end(ed);
        return false;
    }
    u32 number = ed->stops.items[ed->stop].number;
    usize i = ed->stop;
    if (backward) {
        if (i == 0) return true;
        number = ed->stops.items[--i].number;
        while (i > 0 && ed->stops.items[i - 1].number == number) i--;
    } else {
        while (i < ed->stops.len && ed->stops.items[i].number == number) i++;
        if (i == ed->stops.len) {
            editor_snippet_end(ed);
            return false;
        }
    }
    ed->stop = i;
    select_stop(ed);
    return true;
}

static void selected_rows(Editor *ed, U32Array *rows) {
    for (usize i = ed->sels.len; i-- > 0;) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        u32 a = rope_offset_to_point(text(ed), r.start).row;
        TextPoint e = rope_offset_to_point(text(ed), r.end);
        u32 b = e.row;
        // A selection ending at column 0 does not include that line.
        if (b > a && e.col == 0) b--;
        for (u32 row = b + 1; row-- > a;)
            if (rows->len == 0 || array_last(rows) > row) array_push(rows, row);
    }
}

void editor_indent_lines(Editor *ed, bool outdent) {
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    Str unit = indent_unit(ed, scratch.arena);
    U32Array rows = {0};
    selected_rows(ed, &rows);
    for (usize k = 0; k < rows.len; k++) {
        u32 start = rope_line_start(text(ed), rows.items[k]);
        u32 end = rope_line_end(text(ed), rows.items[k]);
        if (!outdent) {
            if (end > start) buf_edit(ed->buf, start, start, unit);
            continue;
        }
        u32 n = 0;
        if (byte_at(ed, start) == '\t')
            n = 1;
        else
            while (n < ed->indent_width && start + n < end && byte_at(ed, start + n) == ' ') n++;
        if (n) buf_edit(ed->buf, start, start + n, S(""));
    }
    array_free(&rows);
    scratch_end(scratch);
    end_edit(ed, EDIT_OTHER);
}

void editor_tab(Editor *ed) {
    normalize(ed);
    for (usize i = 0; i < ed->sels.len; i++) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        if (rope_offset_to_point(text(ed), r.start).row !=
            rope_offset_to_point(text(ed), r.end).row) {
            editor_indent_lines(ed, false);
            return;
        }
    }
    begin_edit(ed, EDIT_OTHER);
    for (usize i = ed->sels.len; i-- > 0;) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        if (ed->use_tabs) {
            edit_at(ed, i, r.start, r.end, S("\t"), 1, 0);
        } else {
            char spaces[16];
            u32 col = rope_offset_to_point(text(ed), r.start).col;
            u32 n = ed->indent_width - col % ed->indent_width;
            memset(spaces, ' ', n);
            edit_at(ed, i, r.start, r.end, (Str){spaces, n}, n, 0);
        }
    }
    end_edit(ed, EDIT_OTHER);
}

void editor_delete(Editor *ed, Motion motion) {
    begin_edit(ed, EDIT_DELETE);
    ArenaMark scratch = scratch_begin(NULL);
    for (usize i = ed->sels.len; i-- > 0;) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        u32 start = r.start, end = r.end;
        if (start == end) {
            i32 goal = -1;
            u32 target = move_target(ed, start, motion, &goal);
            start = MIN(start, target);
            end = MAX(end, target);
            if (motion == MOVE_LEFT && end > start) {
                int prev = byte_at(ed, end - 1), next = byte_at(ed, end);
                u32 ls;
                Str line = line_at(ed, scratch.arena, end, &ls);
                u32 col = end - ls;
                if (prev > 0 && closer_of((char)prev) && next == closer_of((char)prev)) {
                    end++; // an empty pair goes away together
                } else if (prev == ' ' && col > 0 && leading_space(line) >= col) {
                    // In the indentation, backspace goes back one indent stop.
                    u32 n = (col - 1) % ed->indent_width + 1;
                    while (n > 1 && line.ptr[col - n] != ' ') n--;
                    start = end - n;
                }
            }
        }
        if (end > start) edit_at(ed, i, start, end, S(""), 0, 0);
    }
    scratch_end(scratch);
    end_edit(ed, EDIT_DELETE);
}

Str editor_copy(Editor *ed, Arena *arena, bool cut) {
    normalize(ed);
    bool any = false;
    for (usize i = 0; i < ed->sels.len; i++) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        any |= r.start != r.end;
    }
    ByteBuf out = {0};
    Ranges ranges = {0};
    ArenaMark scratch = scratch_begin(arena);
    for (usize i = 0; i < ed->sels.len; i++) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        if (!any) r = line_range_at(ed, r.start); // no selection: the whole line
        if (ranges.len && array_last(&ranges).end >= r.end) continue;
        array_push(&ranges, r);
        Str part = read_range(ed, scratch.arena, r.start, r.end);
        if (any && out.len) array_push(&out, (u8)'\n');
        array_append(&out, (const u8 *)part.ptr, part.len);
    }
    scratch_end(scratch);
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    if (cut) {
        begin_edit(ed, EDIT_OTHER);
        for (usize k = ranges.len; k-- > 0;)
            buf_edit(ed->buf, ranges.items[k].start, ranges.items[k].end, S(""));
        end_edit(ed, EDIT_OTHER);
    }
    array_free(&ranges);
    return result;
}

void editor_paste(Editor *ed, Str s) {
    normalize(ed);
    // As many lines as cursors: one line each.
    usize lines = 1;
    for (usize i = 0; i < s.len; i++) lines += s.ptr[i] == '\n';
    if (ed->sels.len > 1 && lines == ed->sels.len) {
        begin_edit(ed, EDIT_OTHER);
        Str rest = s;
        Array(Str) parts = {0};
        for (;;) {
            usize nl = str_find_char(rest, '\n');
            array_push(&parts, str_sub(rest, 0, nl == STR_NPOS ? rest.len : nl));
            if (nl == STR_NPOS) break;
            rest = str_sub(rest, nl + 1, rest.len);
        }
        for (usize i = ed->sels.len; i-- > 0;) {
            SelRange r = resolve(ed, &ed->sels.items[i]);
            edit_at(ed, i, r.start, r.end, parts.items[i], (u32)parts.items[i].len, 0);
        }
        array_free(&parts);
        end_edit(ed, EDIT_OTHER);
        return;
    }
    editor_insert(ed, s);
}

// --- find ---------------------------------------------------------------------

static u8 fold(u8 c) {
    return (c >= 'A' && c <= 'Z') ? (u8)(c + 32) : c;
}

static bool word_boundaries(Str t, usize start, usize end) {
    bool left = start == 0 || class_of((u8)t.ptr[start - 1]) != CLASS_WORD;
    bool right = end >= t.len || class_of((u8)t.ptr[end]) != CLASS_WORD;
    return left && right;
}

static void compute_matches(Editor *ed) {
    array_clear(&ed->matches);
    ed->matches_valid = true;
    ed->matches_rev = buf_text_edit_count(ed->buf);
    if (ed->query_len == 0) return;
    u32 len = rope_len(text(ed));
    char *buf = malloc((usize)len + 1);
    ASSERT(buf);
    rope_read(text(ed), 0, len, buf);
    Str t = {buf, len};
    bool icase = !(ed->find_flags & FIND_CASE);
    bool word = (ed->find_flags & FIND_WORD) != 0;
    if (ed->regex) {
        usize from = 0;
        RegexMatch m;
        while (from <= t.len && ed->matches.len < FIND_MAX_MATCHES &&
               regex_search(ed->regex, t, from, &m, 1)) {
            if (m.end > m.start && (!word || word_boundaries(t, m.start, m.end))) {
                SelRange r = {(u32)m.start, (u32)m.end, false};
                array_push(&ed->matches, r);
            }
            // Always move forward, by a whole code point after an empty match.
            from = m.end > m.start ? m.end : m.end + 1;
            while (from < t.len && !utf8_is_boundary((u8)t.ptr[from])) from++;
        }
    } else {
        const char *q = ed->query;
        usize n = ed->query_len;
        u8 q0 = icase ? fold((u8)q[0]) : (u8)q[0];
        for (usize i = 0; i + n <= t.len && ed->matches.len < FIND_MAX_MATCHES;) {
            u8 c = icase ? fold((u8)t.ptr[i]) : (u8)t.ptr[i];
            bool hit = c == q0;
            for (usize k = 1; hit && k < n; k++) {
                u8 a = (u8)t.ptr[i + k], b = (u8)q[k];
                hit = icase ? fold(a) == fold(b) : a == b;
            }
            if (hit && (!word || word_boundaries(t, i, i + n))) {
                SelRange r = {(u32)i, (u32)(i + n), false};
                array_push(&ed->matches, r);
                i += n;
            } else {
                i++;
            }
        }
    }
    free(buf);
}

static void ensure_matches(Editor *ed) {
    if (!ed->matches_valid || ed->matches_rev != buf_text_edit_count(ed->buf)) compute_matches(ed);
}

bool editor_find_set(Editor *ed, Str query, u32 flags, const char **error) {
    Regex *re = NULL;
    if ((flags & FIND_REGEX) && query.len) {
        re = regex_compile(query, (flags & FIND_CASE) ? 0 : REGEX_ICASE, error);
        if (!re) return false;
    }
    regex_free(ed->regex);
    ed->regex = re;
    free(ed->query);
    ed->query = malloc(query.len + 1);
    ASSERT(ed->query);
    if (query.len) memcpy(ed->query, query.ptr, query.len);
    ed->query_len = (u32)query.len;
    ed->find_flags = flags;
    ed->matches_valid = false;
    ed->revision++;
    return true;
}

u32 editor_find_count(Editor *ed) {
    ensure_matches(ed);
    return (u32)ed->matches.len;
}

// Index of the first match that ends after offset.
static u32 match_lower_bound(const Editor *ed, u32 offset) {
    u32 lo = 0, hi = (u32)ed->matches.len;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (ed->matches.items[mid].end <= offset)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

u32 editor_find_in_range(Editor *ed, u32 start, u32 end, SelRange *out, u32 max) {
    ensure_matches(ed);
    u32 n = 0;
    for (u32 i = match_lower_bound(ed, start); i < ed->matches.len && n < max; i++) {
        if (ed->matches.items[i].start >= end) break;
        out[n++] = ed->matches.items[i];
    }
    return n;
}

i32 editor_find_current(Editor *ed) {
    ensure_matches(ed);
    SelRange p = editor_primary(ed);
    u32 i = match_lower_bound(ed, p.start);
    if (i < ed->matches.len && ed->matches.items[i].start == p.start &&
        ed->matches.items[i].end == p.end)
        return (i32)i;
    return -1;
}

bool editor_find_next(Editor *ed, bool backward) {
    ensure_matches(ed);
    u32 n = (u32)ed->matches.len;
    if (n == 0) return false;
    SelRange p = editor_primary(ed);
    i32 current = editor_find_current(ed);
    u32 idx;
    if (current >= 0) {
        idx = backward ? ((u32)current + n - 1) % n : ((u32)current + 1) % n;
    } else if (backward) {
        u32 i = match_lower_bound(ed, p.start); // first match ending after the cursor
        idx = i == 0 ? n - 1 : i - 1;
    } else {
        idx = 0;
        while (idx < n && ed->matches.items[idx].start < p.start) idx++;
        if (idx == n) idx = 0;
    }
    editor_select(ed, ed->matches.items[idx].start, ed->matches.items[idx].end);
    return true;
}

u32 editor_replace(Editor *ed, Str replacement, bool all) {
    ensure_matches(ed);
    if (ed->matches.len == 0) return 0;
    if (!all) {
        i32 current = editor_find_current(ed);
        if (current < 0) {
            editor_find_next(ed, false);
            return 0;
        }
        editor_insert(ed, replacement);
        editor_find_next(ed, false);
        return 1;
    }
    u32 count = (u32)ed->matches.len;
    Ranges copy = {0};
    array_append(&copy, ed->matches.items, ed->matches.len);
    begin_edit(ed, EDIT_OTHER);
    for (usize i = copy.len; i-- > 0;)
        buf_edit(ed->buf, copy.items[i].start, copy.items[i].end, replacement);
    end_edit(ed, EDIT_OTHER);
    array_free(&copy);
    return count;
}

void editor_select_larger_node(Editor *ed) {
    if (!ed->syntax) return;
    normalize(ed);
    syntax_update(ed->syntax);
    SelRange p = editor_primary(ed);
    u32 s, e;
    if (!syntax_enclosing(ed->syntax, p.start, p.end, &s, &e)) return;
    // Any other change of selection in between forgets the way back.
    if (ed->grow_revision != ed->revision) array_clear(&ed->grow_stack);
    array_push(&ed->grow_stack, p);
    SelRange grown = {s, e, false};
    set_ranges(ed, &grown, 1, 0);
    ed->grow_revision = ed->revision;
}

void editor_select_smaller_node(Editor *ed) {
    if (ed->grow_stack.len == 0 || ed->grow_revision != ed->revision) {
        array_clear(&ed->grow_stack);
        return;
    }
    SelRange back = array_pop(&ed->grow_stack);
    set_ranges(ed, &back, 1, 0);
    ed->grow_revision = ed->revision;
}

void editor_select_next_occurrence(Editor *ed) {
    normalize(ed);
    SelRange p = editor_primary(ed);
    if (p.start == p.end) {
        SelRange w = word_at(ed, p.start);
        if (w.end > w.start) {
            ed->sels.items[ed->primary] = make_sel(ed, w, -1);
            touched(ed);
        }
        return;
    }
    if (p.end - p.start > 4096) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str needle = read_range(ed, scratch.arena, p.start, p.end);
    u32 len = rope_len(text(ed));
    Str all = read_range(ed, scratch.arena, 0, len);
    // Search forward from the primary, wrapping, skipping what is selected.
    usize from = p.end;
    for (int pass = 0; pass < 2; pass++) {
        usize limit = pass == 0 ? all.len : p.start;
        while (from + needle.len <= limit) {
            usize at = str_find(str_sub(all, from, limit), needle);
            if (at == STR_NPOS) break;
            u32 start = (u32)(from + at), end = start + (u32)needle.len;
            bool taken = false;
            for (usize i = 0; i < ed->sels.len; i++) {
                SelRange r = resolve(ed, &ed->sels.items[i]);
                taken |= r.start == start && r.end == end;
            }
            if (!taken) {
                scratch_end(scratch);
                editor_add_selection(ed, start, end);
                return;
            }
            from = end;
        }
        from = 0;
    }
    scratch_end(scratch);
}

// --- brackets and folds ---------------------------------------------------------

#define BRACKET_SCAN_MAX MB(1)

static bool scan_bracket(const Editor *ed, u32 at, char open, char close, bool forward,
                         u32 *found) {
    const Rope *rope = text(ed);
    u32 len = rope_len(rope);
    char block[4096];
    int depth = 0;
    u32 scanned = 0;
    if (forward) {
        for (u32 pos = at; pos < len && scanned < BRACKET_SCAN_MAX;) {
            u32 n = rope_read(rope, pos, MIN(len, pos + (u32)sizeof block), block);
            for (u32 i = 0; i < n; i++) {
                if (block[i] == open)
                    depth++;
                else if (block[i] == close && --depth == 0) {
                    *found = pos + i;
                    return true;
                }
            }
            pos += n;
            scanned += n;
        }
    } else {
        for (u32 pos = at + 1; pos > 0 && scanned < BRACKET_SCAN_MAX;) {
            u32 from = pos > sizeof block ? pos - (u32)sizeof block : 0;
            u32 n = rope_read(rope, from, pos, block);
            for (u32 i = n; i-- > 0;) {
                if (block[i] == close)
                    depth++;
                else if (block[i] == open && --depth == 0) {
                    *found = from + i;
                    return true;
                }
            }
            pos = from;
            scanned += n;
        }
    }
    return false;
}

bool editor_matching_bracket(Editor *ed, u32 *open, u32 *close) {
    static const char pairs[] = "()[]{}";
    u32 head = sel_head(editor_primary(ed));
    // The bracket after the cursor wins over the one before it.
    for (int side = 0; side < 2; side++) {
        if (side == 1 && head == 0) break;
        u32 at = side == 0 ? head : head - 1;
        int c = byte_at(ed, at);
        for (int k = 0; k < 6 && c > 0; k++) {
            if (c != pairs[k]) continue;
            // With a syntax tree, a bracket inside a string or a comment is
            // not a bracket, and the partner is the one the grammar pairs it
            // with. Without one (or where the tree has errors), count brackets
            // in the text.
            if (ed->syntax) {
                syntax_update(ed->syntax);
                BracketResult res = syntax_bracket_pair(ed->syntax, at, open, close);
                if (res == BRACKET_FOUND) return true;
                if (res == BRACKET_NONE) break;
            }
            bool is_open = k % 2 == 0;
            char o = pairs[k & ~1], cl = pairs[k | 1];
            u32 other;
            if (!scan_bracket(ed, at, o, cl, is_open, &other)) return false;
            *open = is_open ? at : other;
            *close = is_open ? other : at;
            return true;
        }
    }
    return false;
}

void editor_jump_to_bracket(Editor *ed) {
    u32 open, close;
    if (!editor_matching_bracket(ed, &open, &close)) return;
    u32 head = sel_head(editor_primary(ed));
    editor_set_cursor(ed, (head == open || head == open + 1) ? close : open);
}

// Indentation in columns, or -1 for a blank line.
static i32 indent_of(const Editor *ed, u32 row, Arena *arena) {
    u32 start = rope_line_start(text(ed), row);
    u32 end = MIN(rope_line_end(text(ed), row), start + 512);
    Str line = read_range(ed, arena, start, end);
    i32 col = 0;
    for (usize i = 0; i < line.len; i++) {
        if (line.ptr[i] == ' ')
            col++;
        else if (line.ptr[i] == '\t')
            col += (i32)ed->indent_width;
        else
            return col;
    }
    return -1;
}

void editor_toggle_fold(Editor *ed) {
    dmap_sync(ed->dm);
    u32 row = rope_offset_to_point(text(ed), sel_head(editor_primary(ed))).row;
    if (dmap_is_fold_start(ed->dm, row)) {
        dmap_unfold(ed->dm, row);
        ed->revision++;
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    i32 base = indent_of(ed, row, scratch.arena);
    u32 rows = rope_line_count(text(ed));
    u32 last = row;
    u32 syntax_end;
    if (ed->syntax) syntax_update(ed->syntax);
    if (ed->syntax && syntax_fold_at(ed->syntax, row, &syntax_end)) {
        last = syntax_end;
    } else if (base >= 0) {
        for (u32 r = row + 1; r < rows; r++) {
            ArenaMark m = arena_mark(scratch.arena);
            i32 ind = indent_of(ed, r, scratch.arena);
            arena_reset_to(m);
            if (ind < 0) continue; // blank lines belong to the block if it goes on
            if (ind <= base) break;
            last = r;
        }
    }
    scratch_end(scratch);
    if (last > row) {
        // Keep the cursors out of what is about to be hidden.
        u32 line_end = rope_line_end(text(ed), row);
        for (usize i = 0; i < ed->sels.len; i++) {
            SelRange r = resolve(ed, &ed->sels.items[i]);
            u32 r_row = rope_offset_to_point(text(ed), sel_head(r)).row;
            if (r_row > row && r_row <= last)
                ed->sels.items[i] = make_sel(ed, (SelRange){line_end, line_end, false}, -1);
        }
        dmap_fold(ed->dm, row, last);
        touched(ed);
    }
}
