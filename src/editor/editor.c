#include "editor/editor.h"

#include "base/array.h"
#include "base/grapheme.h"
#include "base/map.h"
#include "base/utf8.h"
#include "editor/html_tags.h"

#include <stdlib.h>
#include <string.h>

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
    u32 copy; // which cursor's copy of the snippet
    Anchor start, end;
} Stop;

// A transformation of a stop's text, written again as the stop is left. Its anchors lean
// inwards, so what is typed in a stop right before or after it stays out of it.
typedef struct Mirror {
    u32 number, copy;
    Anchor start, end;
    char *regex, *format, *options; // owned
} Mirror;

typedef enum EditKind { EDIT_OTHER, EDIT_TYPE, EDIT_DELETE } EditKind;

// One step of soft undo: selections to go back to, or (edit) an undo step of the buffer.
typedef struct SoftStep {
    bool edit;
    Sels sels;
    u32 primary;
} SoftStep;
typedef Array(SoftStep) SoftSteps;

// Soft undo keeps at most this many steps, and this many selections in them all.
#define SOFT_MAX_STEPS 512
#define SOFT_MAX_SELECTIONS 100000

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
    bool group;     // between editor_group_begin and editor_group_end: edits join the open step
    EditKind last_kind;
    u64 last_time, last_rev;
    usize ops_before;
    Sels saved; // selections when the current edit began
    u32 saved_primary;

    Search *search;
    SearchHits matches;
    usize matches_rev;
    bool matches_valid;

    SelRange drag_origin;

    Array(Stop) stops; // of the snippet being filled in, in visiting order
    Array(Mirror) mirrors;
    usize stop; // the first one of the group being edited

    Syntax *syntax;
    Ranges grow_stack; // selections to return to when shrinking
    u64 grow_revision; // revision right after the last grow or shrink

    // The column selection, while the selections are still the ones it made.
    DisplayPoint col_tail, col_head;
    u64 col_revision;
    bool col_valid;

    char pairs[8]; // the openers typing closes (editor_set_pairs), NUL-terminated

    // Soft undo: the steps back through selection changes and edits, newest last, and the
    // steps undone that soft redo takes again. `shown` is the selections after the last change.
    SoftSteps soft_undo, soft_redo;
    usize soft_sels; // selections kept in both lists together
    SoftStep shown;
    bool in_edit;     // between begin_edit and end_edit: changes of selection are the edit's
    bool soft_moving; // soft undo or redo is changing the selections itself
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

static char bracket_closer(char c) {
    switch (c) {
    case '(':
        return ')';
    case '[':
        return ']';
    case '{':
        return '}';
    default:
        return 0;
    }
}

static bool is_quote(char c) {
    return c == '"' || c == '\'' || c == '`';
}

// The closer typing `c` writes after it: of a bracket or a quote that pairs here.
static char closer_of(const Editor *ed, char c) {
    if (!c || !strchr(ed->pairs, c)) return 0;
    return is_quote(c) ? c : bracket_closer(c);
}

// Whether typing `c` steps over the same character after the cursor.
static bool closes_pair(const Editor *ed, char c) {
    static const char openers[] = "([{";
    static const char closers[] = ")]}";
    const char *at = c ? strchr(closers, c) : NULL;
    if (at) return strchr(ed->pairs, openers[at - closers]) != NULL;
    return is_quote(c) && strchr(ed->pairs, c);
}

// --- selections ---------------------------------------------------------------

static void sels_copy(Sels *dst, const Sels *src) {
    array_clear(dst);
    array_append(dst, src->items, src->len);
}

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

static void soft_note_selection(Editor *ed);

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
    if (!ed->in_edit && !ed->soft_moving) soft_note_selection(ed);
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
    memcpy(ed->pairs, EDITOR_DEFAULT_PAIRS, sizeof EDITOR_DEFAULT_PAIRS);
    SelState none = {0};
    array_push(&ed->state_list, none); // index 0 means "no state"
    array_push(&ed->sels, make_sel(ed, (SelRange){0, 0, false}, -1));
    sels_copy(&ed->shown.sels, &ed->sels);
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
    search_free(ed->search);
    array_free(&ed->matches);
    array_free(&ed->grow_stack);
    // Leaks are not seen by LeakSanitizer on macOS: the frees below are not mutated.
    editor_snippet_end(ed); // mutate: ignore
    array_free(&ed->stops);
    array_free(&ed->mirrors);                     // mutate: ignore
    for (usize i = 0; i < ed->soft_undo.len; i++) // mutate: ignore
        array_free(&ed->soft_undo.items[i].sels);
    for (usize i = 0; i < ed->soft_redo.len; i++) // mutate: ignore
        array_free(&ed->soft_redo.items[i].sels);
    array_free(&ed->soft_undo);  // mutate: ignore
    array_free(&ed->soft_redo);  // mutate: ignore
    array_free(&ed->shown.sels); // mutate: ignore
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
u32 editor_indent_width(const Editor *ed) {
    return ed->indent_width;
}
bool editor_indent_tabs(const Editor *ed) {
    return ed->use_tabs;
}
void editor_set_pairs(Editor *ed, Str openers) {
    usize n = 0;
    for (usize i = 0; i < openers.len; i++) {
        char c = openers.ptr[i];
        if (!(bracket_closer(c) || is_quote(c)) || memchr(ed->pairs, c, n)) continue;
        // Each opener is kept once, and there are fewer of them than room for.
        ASSERT(n + 1 < sizeof ed->pairs);
        ed->pairs[n++] = c;
    }
    ed->pairs[n] = 0;
}
void editor_set_syntax(Editor *ed, Syntax *syntax) {
    ed->syntax = syntax;
    array_clear(&ed->grow_stack);
}
Syntax *editor_syntax(const Editor *ed) {
    return ed->syntax;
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

void editor_set_selections(Editor *ed, const SelRange *ranges, u32 count, u32 primary) {
    if (!count) return;
    array_clear(&ed->sels);
    for (u32 i = 0; i < count; i++) {
        SelRange r = ranges[i];
        u32 tail = r.reversed ? r.end : r.start, head = r.reversed ? r.start : r.end;
        array_push(&ed->sels, make_sel(ed, range_of(ed, tail, head), -1));
    }
    ed->primary = primary < count ? primary : 0;
    touched(ed);
}

u32 editor_primary_index(const Editor *ed) {
    return ed->primary;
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

static void begin_edit(Editor *ed, EditKind kind) {
    normalize(ed);
    dmap_sync(ed->dm);
    bool typing = kind != EDIT_OTHER && kind == ed->last_kind &&
                  ed->now_ms - ed->last_time < UNDO_GROUP_MS && ed->revision == ed->last_rev;
    // Index 0 is "no state", so open_state is never 0 and `>= 0` would say the same.
    bool open = ed->open_state > 0; // mutate: ignore
    bool merge = open && (typing || ed->group);
    if (!merge) ed->open_state = -1;
    buf_merge_next_transaction(ed->buf, merge);
    sels_copy(&ed->saved, &ed->sels);
    ed->saved_primary = ed->primary;
    ed->ops_before = buf_op_count(ed->buf);
    ed->in_edit = true;
    buf_transaction_begin(ed->buf);
}

static void soft_edit_done(Editor *ed, bool new_step);

static void end_edit(Editor *ed, EditKind kind) {
    buf_transaction_end(ed->buf);
    buf_merge_next_transaction(ed->buf, false);
    bool edited = buf_op_count(ed->buf) > ed->ops_before;
    touched(ed);
    ed->in_edit = false;
    soft_edit_done(ed, edited && ed->open_state <= 0); // mutate: ignore (open_state is never 0)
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

static void soft_forget(Editor *ed);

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
    if (op && !ed->soft_moving) soft_forget(ed);
}

// The undo step being typed into is closed: the next edit starts one.
static void close_step(Editor *ed) {
    ed->open_state = -1; // mutate: ignore (0 is "no state" too)
}

void editor_group_begin(Editor *ed) {
    ed->group = true;
    close_step(ed);
}

void editor_group_end(Editor *ed) {
    ed->group = false;
    close_step(ed);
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
    char closer = closer_of(ed, typed);
    bool is_closer = closes_pair(ed, typed);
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
            // By length, not through a format: text may hold a NUL byte, which ends one.
            Str wrapped =
                str_concat(scratch.arena, str_concat(scratch.arena, (Str){&typed, 1}, inner),
                           (Str){&closer, 1});
            edit_at(ed, i, r.start, r.end, wrapped, 1, (u32)inner.len);
            continue;
        }
        bool room = next < 0 || class_of((u8)next) == CLASS_SPACE || next == ')' || next == ']' ||
                    next == '}';
        if (is_quote(typed)) {
            // A quote after a letter or a digit is an apostrophe, or closes a string.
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
        if (bracket_closer((char)prev) && next == bracket_closer((char)prev))
            all = str_fmt(scratch.arena, "%.*s\n%.*s", STR_ARG(first), STR_ARG(indent));
        edit_at(ed, i, r.start, r.end, all, (u32)first.len, 0);
    }
    scratch_end(scratch);
    end_edit(ed, EDIT_OTHER);
}

void editor_apply(Editor *ed, const Replacement *edits, u32 count) {
    begin_edit(ed, EDIT_OTHER);
    for (u32 i = count; i-- > 0;) buf_edit(ed->buf, edits[i].start, edits[i].end, edits[i].text);
    end_edit(ed, EDIT_OTHER);
}

// --- completion and snippets ----------------------------------------------------

Str editor_text(const Editor *ed, Arena *arena, u32 start, u32 end) {
    return read_range(ed, arena, start, end);
}

u32 editor_word_start(const Editor *ed, u32 offset) {
    while (offset > 0 && class_of((u8)byte_at(ed, offset - 1)) == CLASS_WORD) offset--;
    return offset;
}

bool editor_snippet_active(const Editor *ed) {
    return ed->stops.len > 0;
}

Snippet editor_expand_snippet(Editor *ed, Arena *arena, Str source, const SnippetContext *ctx) {
    SelRange p = editor_primary(ed);
    u32 start;
    Str line = line_at(ed, arena, sel_head(p), &start);
    SnippetContext here = ctx ? *ctx : (SnippetContext){0};
    if (ctx) {
        normalize(ed); // mutate: ignore (already normal)
        here.selected_text = read_range(
            ed, arena, p.start, MIN(p.end, p.start + (u32)MB(1))); // mutate: ignore (from 1 MB on)
        here.current_line = line;
        SelRange w = word_at(ed, sel_head(p));
        if (w.end > w.start &&
            class_of((u8)byte_at(ed, w.start)) == CLASS_WORD) // mutate: ignore (an empty word)
            here.current_word = read_range(ed, arena, w.start, w.end);
        here.line_index = rope_offset_to_point(text(ed), sel_head(p)).row;
        here.cursor_index = ed->primary;
    }
    return snippet_parse(arena, source, str_sub(line, 0, leading_space(line)),
                         indent_unit(ed, arena), ctx ? &here : NULL);
}

static char *dup_text(Str s) {
    char *p = malloc(s.len + 1);
    ASSERT(p);
    memcpy(p, s.ptr, s.len);
    p[s.len] = 0;
    return p;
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

typedef struct PlacedStop {
    Stop stop;
    u32 offset;
} PlacedStop;

// Stop 0, where the cursor ends, comes last.
static int placed_cmp(const void *a_, const void *b_) {
    const PlacedStop *a = a_, *b = b_;
    u32 x = a->stop.number ? a->stop.number : UINT32_MAX;
    u32 y = b->stop.number ? b->stop.number : UINT32_MAX;
    if (x != y) return x < y ? -1 : 1;
    return a->offset < b->offset ? -1 : a->offset > b->offset;
}

void editor_complete(Editor *ed, u32 before, u32 after, const Snippet *sn) {
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    u32 head = sel_head(editor_primary(ed));
    before = MIN(before, head);
    Str typed = read_range(ed, scratch.arena, head - before, head);
    u32 end_stop = (u32)sn->text.len;
    for (u32 i = 0; i < sn->count; i++)
        if (sn->stops[i].number == 0) end_stop = sn->stops[i].start;
    editor_snippet_end(ed);
    bool stops = sn->count && sn->stops[0].number != 0;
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
        edit_at(ed, i, start, end, sn->text, end_stop, 0);
        // Each copy has its own stops; anchors made now follow the edits at the cursors before.
        for (u32 k = 0; stops && k < sn->count; k++) {
            Stop s = {sn->stops[k].number, (u32)i,
                      buf_anchor_at(ed->buf, start + sn->stops[k].start, BIAS_LEFT),
                      buf_anchor_at(ed->buf, start + sn->stops[k].end, BIAS_RIGHT)};
            array_push(&ed->stops, s);
        }
        for (u32 k = 0; stops && k < sn->mirror_count; k++) {
            const SnippetMirror *m = &sn->mirrors[k];
            Mirror mirror = {m->number,
                             (u32)i,
                             buf_anchor_at(ed->buf, start + m->start, BIAS_RIGHT),
                             buf_anchor_at(ed->buf, start + m->end, BIAS_LEFT),
                             dup_text(m->regex),
                             dup_text(m->format),
                             dup_text(m->options)};
            array_push(&ed->mirrors, mirror);
        }
    }
    end_edit(ed, EDIT_OTHER);
    scratch_end(scratch);
    if (!stops) return;
    // In visiting order, a stop's copies together, in the order of the text. One cursor's stops
    // are in that order already, so sorting them too would change nothing.
    if (ed->sels.len > 1) { // mutate: ignore (see above)
        Array(PlacedStop) placed = {0};
        for (usize i = 0; i < ed->stops.len; i++) {
            PlacedStop p = {ed->stops.items[i],
                            buf_anchor_offset(ed->buf, ed->stops.items[i].start)};
            array_push(&placed, p);
        }
        qsort(placed.items, placed.len, sizeof(PlacedStop), placed_cmp);
        for (usize i = 0; i < placed.len; i++) ed->stops.items[i] = placed.items[i].stop;
        array_free(&placed); // mutate: ignore (a leak, which the tests cannot see without LSan)
    }
    ed->stop = 0;
    select_stop(ed);
}

void editor_snippet_end(Editor *ed) {
    array_clear(&ed->stops);
    for (usize i = 0; i < ed->mirrors.len; i++) {
        free(ed->mirrors.items[i].regex);   // mutate: ignore (a leak)
        free(ed->mirrors.items[i].format);  // mutate: ignore (a leak)
        free(ed->mirrors.items[i].options); // mutate: ignore (a leak)
    }
    array_clear(&ed->mirrors);
}

// The mirrors of the stop being left are written again from what was typed in it, as one edit.
static void write_mirrors(Editor *ed, u32 number) {
    bool any = false;
    for (usize i = 0; i < ed->mirrors.len && !any; i++) any = ed->mirrors.items[i].number == number;
    if (!any || number == 0) return;
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    for (usize i = 0; i < ed->mirrors.len; i++) {
        Mirror *m = &ed->mirrors.items[i];
        if (m->number != number) continue;
        Str value = {0};
        for (usize k = 0; k < ed->stops.len; k++) {
            const Stop *st = &ed->stops.items[k];
            if (st->number != number || st->copy != m->copy) continue;
            u32 a = buf_anchor_offset(ed->buf, st->start), b = buf_anchor_offset(ed->buf, st->end);
            value = read_range(ed, scratch.arena, a, MAX(a, b));
            break;
        }
        Str with = snippet_transform(scratch.arena, value, str_from_cstr(m->regex),
                                     str_from_cstr(m->format), str_from_cstr(m->options));
        // An empty mirror right after a stop has its anchors crossed by what was typed there:
        // it is after that text.
        u32 a = buf_anchor_offset(ed->buf, m->start), b = buf_anchor_offset(ed->buf, m->end);
        b = MAX(a, b);
        if (str_eq(read_range(ed, scratch.arena, a, b), with)) continue;
        buf_edit(ed->buf, a, b, with);
        m->start = buf_anchor_at(ed->buf, a, BIAS_RIGHT);
        m->end = buf_anchor_at(ed->buf, a + (u32)with.len, BIAS_LEFT);
    }
    scratch_end(scratch);
    end_edit(ed, EDIT_OTHER);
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
    write_mirrors(ed, number);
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

// Rows touched by the selections, each once, highest first.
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

// --- line commands ---------------------------------------------------------------

typedef struct RowBlock {
    u32 first, last;
} RowBlock;
typedef Array(RowBlock) RowBlocks;

// A row, or the whole closed fold it belongs to: a fold counts as one line.
static RowBlock row_unit(Editor *ed, u32 row) {
    FoldRows f;
    if (dmap_fold_range(ed->dm, row, &f)) return (RowBlock){f.first, f.last};
    return (RowBlock){row, row};
}

// The selections' rows as runs of adjacent lines, from the top.
static void row_blocks(Editor *ed, RowBlocks *out) {
    U32Array rows = {0};
    selected_rows(ed, &rows); // highest first
    for (usize k = rows.len; k-- > 0;) {
        RowBlock u = row_unit(ed, rows.items[k]);
        if (out->len && array_last(out).last + 1 >= u.first)
            array_last(out).last = MAX(array_last(out).last, u.last);
        else
            array_push(out, u);
    }
    array_free(&rows);
}

typedef Array(FoldRows) FoldList;

// Remembers the folds within rows first to last, as they will be once moved by shift.
static void keep_folds(Editor *ed, FoldList *out, u32 first, u32 last, i64 shift) {
    ArenaMark scratch = scratch_begin(NULL);
    usize n;
    FoldRows *f = dmap_folds_in(ed->dm, first, last, scratch.arena, &n);
    for (usize i = 0; i < n; i++)
        array_push(out, ((FoldRows){(u32)(f[i].first + shift), (u32)(f[i].last + shift)}));
    scratch_end(scratch);
}

static int fold_size_cmp(const void *a, const void *b) {
    const FoldRows *x = a, *y = b;
    u32 sx = x->last - x->first, sy = y->last - y->first;
    return sx < sy ? -1 : sx > sy;
}

// Closes the remembered folds again, the inner ones first, since a fold whose first line is
// hidden cannot be made.
static void restore_folds(Editor *ed, FoldList *folds) {
    if (folds->len) qsort(folds->items, folds->len, sizeof(FoldRows), fold_size_cmp);
    for (usize i = 0; i < folds->len; i++)
        dmap_fold(ed->dm, folds->items[i].first, folds->items[i].last);
    array_free(folds);
}

// Where each selection was, as rows and columns, to put it back after lines move.
typedef struct SelPoints {
    TextPoint start, end;
    bool reversed;
    i32 goal;
} SelPoints;

static SelPoints *sel_points(Editor *ed, Arena *arena) {
    SelPoints *p = arena_alloc_n(arena, SelPoints, MAX(ed->sels.len, 1));
    for (usize i = 0; i < ed->sels.len; i++) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        p[i] =
            (SelPoints){rope_offset_to_point(text(ed), r.start),
                        rope_offset_to_point(text(ed), r.end), r.reversed, ed->sels.items[i].goal};
    }
    return p;
}

static void sel_put(Editor *ed, usize i, const SelPoints *p, i64 row_shift) {
    TextPoint s = {(u32)((i64)p->start.row + row_shift), p->start.col};
    TextPoint e = {(u32)((i64)p->end.row + row_shift), p->end.col};
    u32 so = rope_point_to_offset(text(ed), s), eo = rope_point_to_offset(text(ed), e);
    ed->sels.items[i] = make_sel(ed, (SelRange){so, MAX(so, eo), p->reversed}, p->goal);
}

// The block a selection belongs to.
static usize block_of(const RowBlocks *b, TextPoint start) {
    for (usize k = 0; k < b->len; k++)
        if (start.row >= b->items[k].first && start.row <= b->items[k].last) return k;
    return 0;
}

// The last row lines may move to: not the empty line after a final newline.
static u32 last_movable_row(const Editor *ed) {
    u32 last = rope_line_count(text(ed)) - 1;
    if (last > 0 && rope_line_start(text(ed), last) == rope_len(text(ed))) last--;
    return last;
}

void editor_move_lines(Editor *ed, bool down) {
    normalize(ed);
    RowBlocks blocks = {0};
    row_blocks(ed, &blocks);
    bool can = blocks.len > 0;
    if (can && down) can = array_last(&blocks).last < last_movable_row(ed);
    if (can && !down) can = blocks.items[0].first > 0;
    if (!can) {
        array_free(&blocks);
        return;
    }
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    SelPoints *points = sel_points(ed, scratch.arena);
    // The line beside each block, or the whole fold there; a fold ending on the empty line
    // after a final newline stops before it, so that newline stays last.
    RowBlock *others = arena_alloc_n(scratch.arena, RowBlock, blocks.len);
    FoldList folds = {0};
    for (usize k = 0; k < blocks.len; k++) {
        RowBlock b = blocks.items[k], o = row_unit(ed, down ? b.last + 1 : b.first - 1);
        if (down) o.last = MIN(o.last, last_movable_row(ed));
        others[k] = o;
        u32 bn = b.last - b.first + 1, on = o.last - o.first + 1;
        keep_folds(ed, &folds, b.first, b.last, down ? on : -(i64)on);
        keep_folds(ed, &folds, o.first, o.last, down ? -(i64)bn : bn);
    }
    // Replacing the text drops the anchors of the folds in it; they are made again below.
    for (usize k = 0; k < blocks.len; k++) {
        RowBlock b = blocks.items[k], o = others[k];
        dmap_unfold_range(ed->dm, MIN(b.first, o.first), MAX(b.last, o.last));
    }
    // Each block trades places with the lines beside it: the same length, so the other
    // blocks' offsets do not change.
    for (usize k = 0; k < blocks.len; k++) {
        RowBlock b = blocks.items[k], o = others[k];
        u32 bs = rope_line_start(text(ed), b.first), be = rope_line_end(text(ed), b.last);
        u32 os = rope_line_start(text(ed), o.first), oe = rope_line_end(text(ed), o.last);
        Str block = read_range(ed, scratch.arena, bs, be);
        Str line = read_range(ed, scratch.arena, os, oe);
        Str first = str_concat(scratch.arena, down ? line : block, S("\n"));
        Str swapped = str_concat(scratch.arena, first, down ? block : line);
        buf_edit(ed->buf, down ? bs : os, down ? oe : be, swapped);
    }
    restore_folds(ed, &folds);
    for (usize i = 0; i < ed->sels.len; i++) {
        RowBlock o = others[block_of(&blocks, points[i].start)];
        i64 on = o.last - o.first + 1;
        sel_put(ed, i, &points[i], down ? on : -on);
    }
    scratch_end(scratch);
    array_free(&blocks);
    end_edit(ed, EDIT_OTHER);
}

void editor_duplicate_lines(Editor *ed, bool down) {
    normalize(ed);
    RowBlocks blocks = {0};
    row_blocks(ed, &blocks);
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    SelPoints *points = sel_points(ed, scratch.arena);
    // The copies of closed folds are closed too; the originals keep theirs.
    FoldList folds = {0};
    i64 above = 0;
    for (usize k = 0; k < blocks.len; k++) {
        RowBlock b = blocks.items[k];
        u32 n = b.last - b.first + 1;
        keep_folds(ed, &folds, b.first, b.last, above + n);
        above += n;
    }
    // From the bottom, so the blocks above keep their offsets.
    for (usize k = blocks.len; k-- > 0;) {
        RowBlock b = blocks.items[k];
        u32 bs = rope_line_start(text(ed), b.first), be = rope_line_end(text(ed), b.last);
        Str block = read_range(ed, scratch.arena, bs, be);
        buf_edit(ed->buf, be, be, str_concat(scratch.arena, S("\n"), block));
    }
    for (usize i = 0; i < ed->sels.len; i++) {
        usize k = block_of(&blocks, points[i].start);
        i64 shift = 0;
        for (usize j = 0; j < k; j++) shift += blocks.items[j].last - blocks.items[j].first + 1;
        if (down) shift += blocks.items[k].last - blocks.items[k].first + 1;
        sel_put(ed, i, &points[i], shift);
    }
    restore_folds(ed, &folds);
    scratch_end(scratch);
    array_free(&blocks);
    end_edit(ed, EDIT_OTHER);
}

void editor_delete_lines(Editor *ed) {
    normalize(ed);
    RowBlocks blocks = {0};
    row_blocks(ed, &blocks);
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    SelPoints *points = sel_points(ed, scratch.arena);
    u32 last = rope_line_count(text(ed)) - 1;
    for (usize k = 0; k < blocks.len; k++)
        dmap_unfold_range(ed->dm, blocks.items[k].first, blocks.items[k].last);
    for (usize k = blocks.len; k-- > 0;) {
        RowBlock b = blocks.items[k];
        u32 from = rope_line_start(text(ed), b.first), to;
        if (b.last < last) {
            to = rope_line_start(text(ed), b.last + 1); // with the line break after
        } else {
            to = rope_len(text(ed));
            if (b.first > 0) from = rope_line_end(text(ed), b.first - 1); // the one before
        }
        buf_edit(ed->buf, from, to, S(""));
    }
    // Each cursor on the line that took the deleted ones' place, at its column.
    for (usize i = 0; i < ed->sels.len; i++) {
        usize k = block_of(&blocks, points[i].start);
        u32 above = 0;
        for (usize j = 0; j < k; j++) above += blocks.items[j].last - blocks.items[j].first + 1;
        u32 row = blocks.items[k].first - above;
        u32 rows = rope_line_count(text(ed));
        if (row >= rows) row = rows - 1;
        u32 col = points[i].reversed ? points[i].start.col : points[i].end.col;
        u32 at = rope_point_to_offset(text(ed), (TextPoint){row, col});
        ed->sels.items[i] = make_sel(ed, (SelRange){at, at, false}, points[i].goal);
    }
    scratch_end(scratch);
    array_free(&blocks);
    end_edit(ed, EDIT_OTHER);
}

static bool is_blank_byte(int c) {
    return c == ' ' || c == '\t';
}

void editor_join_lines(Editor *ed) {
    normalize(ed);
    begin_edit(ed, EDIT_OTHER);
    u32 last = rope_line_count(text(ed)) - 1;
    u32 done_above = UINT32_MAX; // rows already joined, for selections sharing lines
    for (usize i = ed->sels.len; i-- > 0;) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        u32 first = rope_offset_to_point(text(ed), r.start).row;
        TextPoint e = rope_offset_to_point(text(ed), r.end);
        u32 end_row = e.row > first && e.col == 0 ? e.row - 1 : e.row;
        end_row = MAX(end_row, first + 1);
        end_row = MIN(end_row, MIN(last, done_above == UINT32_MAX ? last : done_above));
        if (end_row <= first) continue;
        u32 join_at = 0;
        // From the bottom, so the rows above keep their offsets.
        for (u32 row = end_row; row-- > first;) {
            u32 le = rope_line_end(text(ed), row), ls = rope_line_start(text(ed), row);
            u32 ns = le + 1, ne = rope_line_end(text(ed), row + 1);
            u32 cut = le, past = ns;
            while (cut > ls && is_blank_byte(byte_at(ed, cut - 1))) cut--;
            while (past < ne && is_blank_byte(byte_at(ed, past))) past++;
            bool space = cut > ls && past < ne;
            buf_edit(ed->buf, cut, past, space ? S(" ") : S(""));
            join_at = cut;
        }
        // A cursor goes to where its line was joined; a selection keeps its text.
        if (r.start == r.end)
            ed->sels.items[i] = make_sel(ed, (SelRange){join_at, join_at, false}, -1);
        done_above = first;
    }
    end_edit(ed, EDIT_OTHER);
}

void editor_insert_line(Editor *ed, bool above) {
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    for (usize i = ed->sels.len; i-- > 0;) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        u32 ls;
        Str line = line_at(ed, scratch.arena, sel_head(r), &ls);
        Str indent = str_sub(line, 0, leading_space(line));
        u32 le = ls + (u32)line.len;
        if (above) {
            Str s = str_fmt(scratch.arena, "%.*s\n", STR_ARG(indent));
            edit_at(ed, i, ls, ls, s, (u32)indent.len, 0);
        } else {
            Str s = str_fmt(scratch.arena, "\n%.*s", STR_ARG(indent));
            edit_at(ed, i, le, le, s, (u32)s.len, 0);
        }
    }
    scratch_end(scratch);
    end_edit(ed, EDIT_OTHER);
}

static bool text_at(const Editor *ed, u32 offset, u32 limit, Str s) {
    if (offset + s.len > limit) return false;
    for (usize i = 0; i < s.len; i++)
        if (byte_at(ed, offset + (u32)i) != (u8)s.ptr[i]) return false;
    return true;
}

static u32 indent_len(const Editor *ed, u32 start, u32 end) {
    u32 n = 0;
    while (start + n < end && (byte_at(ed, start + n) == ' ' || byte_at(ed, start + n) == '\t'))
        n++;
    return n;
}

void editor_toggle_line_comment(Editor *ed, Str marker) {
    if (!marker.len) return;
    normalize(ed);
    U32Array rows = {0};
    selected_rows(ed, &rows); // from the last line up, so offsets above stay right
    bool all_commented = true, any_text = false;
    u32 min_indent = UINT32_MAX;
    for (usize k = 0; k < rows.len; k++) {
        u32 start = rope_line_start(text(ed), rows.items[k]);
        u32 end = rope_line_end(text(ed), rows.items[k]);
        u32 ind = indent_len(ed, start, end);
        if (start + ind == end) continue; // blank
        any_text = true;
        min_indent = MIN(min_indent, ind);
        if (!text_at(ed, start + ind, end, marker)) all_commented = false;
    }
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    Str with_space = str_fmt(scratch.arena, "%.*s ", STR_ARG(marker));
    for (usize k = 0; k < rows.len; k++) {
        u32 start = rope_line_start(text(ed), rows.items[k]);
        u32 end = rope_line_end(text(ed), rows.items[k]);
        u32 ind = indent_len(ed, start, end);
        bool blank = start + ind == end;
        if (any_text && all_commented) {
            if (blank) continue;
            u32 at = start + ind, n = (u32)marker.len;
            if (byte_at(ed, at + n) == ' ' && at + n < end) n++;
            buf_edit(ed->buf, at, at + n, S(""));
        } else if (!blank) {
            buf_edit(ed->buf, start + min_indent, start + min_indent, with_space);
        } else if (!any_text) {
            buf_edit(ed->buf, end, end, with_space);
        }
    }
    scratch_end(scratch);
    array_free(&rows);
    end_edit(ed, EDIT_OTHER);
}

void editor_toggle_block_comment(Editor *ed, Str open, Str close) {
    if (!open.len || !close.len) return;
    normalize(ed);
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    Str open_sp = str_fmt(scratch.arena, "%.*s ", STR_ARG(open));
    Str close_sp = str_fmt(scratch.arena, " %.*s", STR_ARG(close));
    for (usize i = ed->sels.len; i-- > 0;) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        u32 s = r.start, e = r.end;
        if (s == e) { // the line's text, without its indentation and trailing blanks
            u32 row = rope_offset_to_point(text(ed), s).row;
            u32 ls = rope_line_start(text(ed), row), le = rope_line_end(text(ed), row);
            s = ls + indent_len(ed, ls, le);
            e = le;
            while (e > s && (byte_at(ed, e - 1) == ' ' || byte_at(ed, e - 1) == '\t')) e--;
        }
        // Already wrapped: take the markers away, with the space inside each.
        if (e - s >= open.len + close.len && text_at(ed, s, e, open) &&
            text_at(ed, e - (u32)close.len, e, close)) {
            u32 ce = e, cs = e - (u32)close.len;
            if (cs > s + open.len && byte_at(ed, cs - 1) == ' ') cs--;
            buf_edit(ed->buf, cs, ce, S(""));
            u32 oe = s + (u32)open.len;
            if (oe < cs && byte_at(ed, oe) == ' ') oe++;
            buf_edit(ed->buf, s, oe, S(""));
            continue;
        }
        if (s == e) { // a blank line: an empty comment, the cursor inside
            Str both = str_fmt(scratch.arena, "%.*s  %.*s", STR_ARG(open), STR_ARG(close));
            edit_at(ed, i, s, e, both, (u32)open.len + 1, 0);
            continue;
        }
        buf_edit(ed->buf, e, e, close_sp);
        buf_edit(ed->buf, s, s, open_sp);
    }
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
                if (prev > 0 && closer_of(ed, (char)prev) && next == closer_of(ed, (char)prev)) {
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

static void compute_matches(Editor *ed) {
    array_clear(&ed->matches);
    ed->matches_valid = true;
    ed->matches_rev = buf_text_edit_count(ed->buf);
    if (!ed->search) return;
    ArenaMark scratch = scratch_begin(NULL);
    search_all(ed->search, rope_to_str(text(ed), scratch.arena), FIND_MAX_MATCHES, &ed->matches);
    scratch_end(scratch);
}

static void ensure_matches(Editor *ed) {
    if (!ed->matches_valid || ed->matches_rev != buf_text_edit_count(ed->buf)) compute_matches(ed);
}

bool editor_find_set(Editor *ed, Str query, u32 flags, const char **error) {
    const char *why = NULL;
    Search *search = search_new(query, flags, &why);
    if (why) {
        if (error) *error = why;
        return false;
    }
    search_free(ed->search);
    ed->search = search;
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
        out[n++] = (SelRange){ed->matches.items[i].start, ed->matches.items[i].end, false};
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
    i32 current = all ? 0 : editor_find_current(ed);
    if (current < 0) {
        editor_find_next(ed, false);
        return 0;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str before = rope_to_str(text(ed), scratch.arena);
    if (!all) {
        editor_insert(ed, search_expand(ed->search, before, ed->matches.items[current], replacement,
                                        scratch.arena));
        scratch_end(scratch);
        editor_find_next(ed, false);
        return 1;
    }
    SearchHits copy = {0};
    array_append(&copy, ed->matches.items, ed->matches.len);
    begin_edit(ed, EDIT_OTHER);
    u32 count = 0;
    for (usize i = copy.len; i-- > 0;) {
        SearchHit h = copy.items[i];
        Str with = search_expand(ed->search, before, h, replacement, scratch.arena);
        count += buf_edit(ed->buf, h.start, h.end, with) != NULL;
    }
    end_edit(ed, EDIT_OTHER);
    array_free(&copy);
    scratch_end(scratch);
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

// --- many selections ---------------------------------------------------------------

static bool word_edge(const Editor *ed, u32 offset) {
    int c = byte_at(ed, offset);
    return c < 0 || class_of((u8)c) != CLASS_WORD;
}

// Replaces the selections with ranges (sorted, not overlapping); primary is the index of the
// one that becomes primary.
static void set_selections(Editor *ed, const SelRange *r, u32 n, u32 primary, i32 goal) {
    array_clear(&ed->sels);
    for (u32 i = 0; i < n; i++) array_push(&ed->sels, make_sel(ed, r[i], goal));
    ed->primary = MIN(primary, n - 1);
    touched(ed);
}

u32 editor_select_all_occurrences(Editor *ed) {
    normalize(ed);
    SelRange p = editor_primary(ed);
    bool whole = false;
    if (p.start == p.end) {
        p = word_at(ed, p.start);
        if (p.end == p.start || class_of((u8)byte_at(ed, p.start)) != CLASS_WORD) return 0;
        whole = true;
    }
    if (p.end - p.start > 4096) return 0;
    ArenaMark scratch = scratch_begin(NULL);
    Str needle = read_range(ed, scratch.arena, p.start, p.end);
    Str all = read_range(ed, scratch.arena, 0, rope_len(text(ed)));
    SelRange *found = arena_alloc_n(scratch.arena, SelRange, EDITOR_MAX_SELECTIONS);
    u32 n = 0, primary = 0;
    for (usize from = 0; n < EDITOR_MAX_SELECTIONS && from + needle.len <= all.len;) {
        usize at = str_find(str_sub(all, from, all.len), needle);
        if (at == STR_NPOS) break;
        u32 start = (u32)(from + at), end = start + (u32)needle.len;
        from = end;
        if (whole && !((start == 0 || word_edge(ed, start - 1)) && word_edge(ed, end))) continue;
        if (start == p.start) primary = n;
        found[n++] = (SelRange){start, end, p.reversed};
    }
    if (n) set_selections(ed, found, n, primary, -1);
    scratch_end(scratch);
    return n;
}

u32 editor_find_select_all(Editor *ed) {
    u32 count = MIN(editor_find_count(ed), EDITOR_MAX_SELECTIONS);
    if (count == 0) return 0;
    SelRange *found = malloc(count * sizeof *found);
    ASSERT(found);
    u32 n = editor_find_in_range(ed, 0, rope_len(text(ed)), found, count);
    // The primary is the first match from where the primary cursor was.
    u32 head = sel_head(editor_primary(ed)), primary = 0;
    while (primary + 1 < n && found[primary].end <= head) primary++;
    if (n) set_selections(ed, found, n, primary, -1);
    free(found);
    return n;
}

// Width of a display row in columns.
static u32 row_width(Editor *ed, u32 row) {
    u32 end = dmap_point_to_offset(ed->dm, (DisplayPoint){row, UINT32_MAX / 2});
    return dmap_offset_to_point(ed->dm, end, BIAS_LEFT).col;
}

void editor_select_columns(Editor *ed, DisplayPoint tail, DisplayPoint head) {
    dmap_sync(ed->dm);
    u32 rows = dmap_row_count(ed->dm);
    tail.row = MIN(tail.row, rows - 1);
    head.row = MIN(head.row, rows - 1);
    u32 r0 = MIN(tail.row, head.row), r1 = MAX(tail.row, head.row);
    u32 c0 = MIN(tail.col, head.col), c1 = MAX(tail.col, head.col);
    bool reversed = head.col < tail.col;
    SelRange *r = malloc((r1 - r0 + 1) * sizeof *r);
    ASSERT(r);
    u32 n = 0, primary = 0;
    for (u32 row = r0; row <= r1; row++) {
        if (row_width(ed, row) < c0 && c1 > c0) continue; // ends before the rectangle
        u32 so = dmap_point_to_offset(ed->dm, (DisplayPoint){row, c0});
        u32 eo = dmap_point_to_offset(ed->dm, (DisplayPoint){row, c1});
        if (row == head.row || n == 0) primary = n;
        r[n++] = (SelRange){so, MAX(so, eo), reversed};
    }
    if (n == 0) {
        u32 at = dmap_point_to_offset(ed->dm, head);
        r[n++] = (SelRange){at, at, false};
    }
    set_selections(ed, r, n, primary, (i32)head.col);
    free(r);
    ed->col_tail = tail;
    ed->col_head = head;
    ed->col_revision = ed->revision;
    ed->col_valid = true;
}

void editor_extend_columns(Editor *ed, Motion motion) {
    dmap_sync(ed->dm);
    normalize(ed);
    if (!ed->col_valid || ed->col_revision != ed->revision) {
        SelRange p = editor_primary(ed);
        u32 tail = p.reversed ? p.end : p.start;
        ed->col_tail = dmap_offset_to_point(ed->dm, tail, BIAS_RIGHT);
        ed->col_head = dmap_offset_to_point(ed->dm, sel_head(p), BIAS_RIGHT);
        i32 goal = ed->sels.items[ed->primary].goal;
        if (goal >= 0 && p.start == p.end) ed->col_tail.col = ed->col_head.col = (u32)goal;
    }
    DisplayPoint h = ed->col_head;
    u32 rows = dmap_row_count(ed->dm), width = row_width(ed, h.row);
    if (motion == MOVE_UP && h.row > 0) {
        h.row--;
    } else if (motion == MOVE_DOWN && h.row + 1 < rows) {
        h.row++;
    } else if (motion == MOVE_LEFT && h.col > 0) {
        // Back to the start of the cluster before (a tab or a wide character is one step).
        if (h.col - 1 >= width) {
            h.col--;
        } else {
            u32 o = dmap_point_to_offset(ed->dm, (DisplayPoint){h.row, h.col - 1});
            h.col = dmap_offset_to_point(ed->dm, o, BIAS_LEFT).col;
        }
    } else if (motion == MOVE_RIGHT && h.col < UINT32_MAX / 4) {
        u32 at = dmap_point_to_offset(ed->dm, h);
        u32 col = h.col;
        // Past the cluster under the column, or one column further past the end of the row.
        for (u32 o = at + 1; h.col < width && o <= rope_len(text(ed)); o++) {
            DisplayPoint q = dmap_offset_to_point(ed->dm, o, BIAS_LEFT);
            if (q.row != h.row || q.col > h.col) {
                col = q.row == h.row ? q.col : width;
                break;
            }
        }
        h.col = col > h.col ? col : h.col + 1;
    }
    editor_select_columns(ed, ed->col_tail, h);
}

// --- transforms ---------------------------------------------------------------------

void editor_change_case(Editor *ed, TextCase c) {
    normalize(ed);
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    u32 floor = UINT32_MAX; // start of the range changed last, below which the next one ends
    for (usize i = ed->sels.len; i-- > 0;) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        bool cursor = r.start == r.end;
        SelRange w = cursor ? word_at(ed, r.start) : r;
        if (w.end > floor || w.end == w.start) continue; // two cursors in one word
        Str old = read_range(ed, scratch.arena, w.start, w.end);
        Str s = text_change_case(scratch.arena, old, c);
        floor = w.start;
        if (str_eq(s, old)) continue;
        buf_edit(ed->buf, w.start, w.end, s);
        u32 len = (u32)s.len;
        // The word's bytes may have changed length: keep the cursor on a character.
        u32 at = rope_clip(text(ed), w.start + MIN(r.start - w.start, len), false);
        SelRange now =
            cursor ? (SelRange){at, at, false} : (SelRange){w.start, w.start + len, r.reversed};
        ed->sels.items[i] = make_sel(ed, now, -1);
    }
    scratch_end(scratch);
    end_edit(ed, EDIT_OTHER);
}

void editor_order_lines(Editor *ed, LineOrder order) {
    normalize(ed);
    RowBlocks blocks = {0};
    row_blocks(ed, &blocks);
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    SelPoints *points = sel_points(ed, scratch.arena);
    // From the bottom, so the blocks above keep their offsets; the selections of each block
    // are put on it right after its edit, which does not move the blocks above.
    for (usize k = blocks.len; k-- > 0;) {
        RowBlock b = blocks.items[k];
        if (b.first == b.last) continue;
        u32 bs = rope_line_start(text(ed), b.first), be = rope_line_end(text(ed), b.last);
        Str old = read_range(ed, scratch.arena, bs, be);
        Str s = text_order_lines(scratch.arena, old, order);
        dmap_unfold_range(ed->dm, b.first, b.last);
        if (!str_eq(s, old)) buf_edit(ed->buf, bs, be, s);
        for (usize i = 0; i < ed->sels.len; i++)
            if (block_of(&blocks, points[i].start) == k)
                ed->sels.items[i] = make_sel(ed, (SelRange){bs, bs + (u32)s.len, false}, -1);
    }
    scratch_end(scratch);
    array_free(&blocks);
    end_edit(ed, EDIT_OTHER);
}

bool editor_trim_trailing_whitespace(Editor *ed, bool whole, bool keep_breaks) {
    U32Array rows = {0};
    if (whole) {
        for (u32 row = rope_line_count(text(ed)); row-- > 0;) array_push(&rows, row);
    } else {
        normalize(ed);
        selected_rows(ed, &rows); // highest first
    }
    bool changed = false;
    begin_edit(ed, EDIT_OTHER);
    for (usize k = 0; k < rows.len; k++) {
        u32 ls = rope_line_start(text(ed), rows.items[k]);
        u32 le = rope_line_end(text(ed), rows.items[k]);
        if (le > ls && byte_at(ed, le - 1) == '\r') le--; // the CR of a CRLF line stays
        u32 cut = le;
        bool spaces_only = true;
        while (cut > ls) {
            int c = byte_at(ed, cut - 1);
            if (c != ' ' && c != '\t') break;
            spaces_only &= c == ' ';
            cut--;
        }
        if (cut == le) continue;
        if (keep_breaks && spaces_only && le - cut >= 2 && cut > ls) continue;
        buf_edit(ed->buf, cut, le, S(""));
        changed = true;
    }
    end_edit(ed, EDIT_OTHER);
    array_free(&rows);
    return changed;
}

bool editor_ensure_final_newline(Editor *ed) {
    u32 len = rope_len(text(ed));
    if (len == 0 || byte_at(ed, len - 1) == '\n') return false;
    begin_edit(ed, EDIT_OTHER);
    buf_edit(ed->buf, len, len, S("\n"));
    end_edit(ed, EDIT_OTHER);
    return true;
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

#define QUOTE_LINE_MAX KB(64) // a longer line is not searched for the other quote

// Whether the quote at line[i] is one: not escaped by a backslash, and for an apostrophe, not
// between two letters as in "don't".
static bool quote_counts(Str line, usize i) {
    usize slashes = 0;
    while (slashes < i && line.ptr[i - 1 - slashes] == '\\') slashes++;
    if (slashes % 2) return false;
    if (line.ptr[i] != '\'' || i == 0 || i + 1 >= line.len) return true;
    return !(class_of((u8)line.ptr[i - 1]) == CLASS_WORD &&
             class_of((u8)line.ptr[i + 1]) == CLASS_WORD);
}

// Without a syntax tree, quotes pair in turn along their line: the first with the second, the
// third with the fourth.
static bool quote_pair_in_line(const Editor *ed, u32 at, u32 *open, u32 *close) {
    ArenaMark scratch = scratch_begin(NULL);
    u32 ls;
    Str line = line_at(ed, scratch.arena, at, &ls);
    char q = line.ptr[at - ls];
    bool found = false;
    if (line.len <= QUOTE_LINE_MAX) {
        u32 first = UINT32_MAX;
        for (usize i = 0; i < line.len && !found; i++) {
            if (line.ptr[i] != q || !quote_counts(line, i)) continue;
            if (first == UINT32_MAX) {
                first = ls + (u32)i;
                continue;
            }
            u32 second = ls + (u32)i;
            found = first == at || second == at;
            *open = first;
            *close = second;
            first = UINT32_MAX;
            if (second >= at) break;
        }
    }
    scratch_end(scratch);
    return found;
}

static bool matching_quote(Editor *ed, u32 at, u32 *open, u32 *close) {
    // With a syntax tree, a quote pairs with the other end of its string; one in a comment or
    // inside another string is not a quote.
    if (ed->syntax) {
        syntax_update(ed->syntax);
        BracketResult res = syntax_quote_pair(ed->syntax, at, open, close);
        if (res != BRACKET_UNKNOWN) return res == BRACKET_FOUND;
    }
    return quote_pair_in_line(ed, at, open, close);
}

bool editor_matching_bracket(Editor *ed, u32 *open, u32 *close) {
    static const char pairs[] = "()[]{}";
    u32 head = sel_head(editor_primary(ed));
    // The bracket after the cursor wins over the one before it.
    for (int side = 0; side < 2; side++) {
        if (side == 1 && head == 0) break;
        u32 at = side == 0 ? head : head - 1;
        int c = byte_at(ed, at);
        if (c > 0 && is_quote((char)c) && matching_quote(ed, at, open, close)) return true;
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

// --- soft undo -----------------------------------------------------------------------------

static void soft_clear(Editor *ed, SoftSteps *list) {
    for (usize i = 0; i < list->len; i++) {
        ed->soft_sels -= list->items[i].sels.len;
        array_free(&list->items[i].sels);
    }
    array_clear(list);
}

static void soft_remember_shown(Editor *ed) {
    sels_copy(&ed->shown.sels, &ed->sels);
    ed->shown.primary = ed->primary;
}

// Forgets every step: after an undo or a redo that was not soft, the steps no longer match
// the text.
static void soft_forget(Editor *ed) {
    soft_clear(ed, &ed->soft_undo);
    soft_clear(ed, &ed->soft_redo);
    soft_remember_shown(ed);
}

static void soft_push(Editor *ed, SoftSteps *list, bool edit, const Sels *sels, u32 primary) {
    SoftStep step = {.edit = edit, .primary = primary};
    if (sels) sels_copy(&step.sels, sels);
    array_push(list, step);
    ed->soft_sels += step.sels.len;
    // The oldest steps go first when there are too many.
    while (list->len > 1 && (list->len > SOFT_MAX_STEPS || ed->soft_sels > SOFT_MAX_SELECTIONS)) {
        ed->soft_sels -= list->items[0].sels.len;
        array_free(&list->items[0].sels);
        memmove(list->items, list->items + 1, (list->len - 1) * sizeof *list->items);
        list->len--;
    }
}

static bool same_selections(const Editor *ed, const Sels *a, u32 a_primary) {
    if (a->len != ed->sels.len || a_primary != ed->primary) return false;
    for (usize i = 0; i < a->len; i++) {
        SelRange x = resolve(ed, &a->items[i]), y = resolve(ed, &ed->sels.items[i]);
        if (x.start != y.start || x.end != y.end || x.reversed != y.reversed) return false;
    }
    return true;
}

// The selections changed by themselves (a move, a click): soft undo can go back to the ones
// before.
static void soft_note_selection(Editor *ed) {
    if (same_selections(ed, &ed->shown.sels, ed->shown.primary)) return;
    if (ed->shown.sels.len) {
        soft_push(ed, &ed->soft_undo, false, &ed->shown.sels, ed->shown.primary);
        soft_clear(ed, &ed->soft_redo);
    }
    soft_remember_shown(ed);
}

static void soft_edit_done(Editor *ed, bool new_step) {
    if (!new_step) {
        // Typing that joins the step being typed, or nothing changed but the selections
        // (a closer stepped over).
        if (buf_op_count(ed->buf) > ed->ops_before)
            soft_remember_shown(ed);
        else
            soft_note_selection(ed);
        return;
    }
    soft_push(ed, &ed->soft_undo, true, NULL, 0);
    soft_clear(ed, &ed->soft_redo);
    soft_remember_shown(ed);
}

static void soft_step(Editor *ed, bool redo) {
    SoftSteps *from = redo ? &ed->soft_redo : &ed->soft_undo;
    SoftSteps *to = redo ? &ed->soft_undo : &ed->soft_redo;
    if (!from->len) {
        // Nothing soft left: an undo or a redo like any other.
        if (redo)
            editor_redo(ed);
        else
            editor_undo(ed);
        return;
    }
    SoftStep step = array_pop(from);
    ed->soft_sels -= step.sels.len;
    ed->soft_moving = true;
    if (step.edit) {
        if (redo)
            editor_redo(ed);
        else
            editor_undo(ed);
        soft_push(ed, to, true, NULL, 0);
    } else {
        soft_push(ed, to, false, &ed->sels, ed->primary);
        sels_copy(&ed->sels, &step.sels);
        ed->primary = step.primary < ed->sels.len ? step.primary : 0;
        touched(ed);
    }
    array_free(&step.sels);
    soft_remember_shown(ed);
    ed->soft_moving = false;
}

void editor_soft_undo(Editor *ed) {
    soft_step(ed, false);
}

void editor_soft_redo(Editor *ed) {
    soft_step(ed, true);
}

// --- expanding the selection ---------------------------------------------------------------

void editor_expand_to_line(Editor *ed) {
    normalize(ed);
    const Rope *rope = text(ed);
    u32 len = rope_len(rope);
    for (usize i = 0; i < ed->sels.len; i++) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        u32 start = rope_line_start(rope, rope_offset_to_point(rope, r.start).row);
        TextPoint e = rope_offset_to_point(rope, r.end);
        // A selection that ends at the start of a line has that line's break, not the line.
        u32 end = r.end > r.start && e.col == 0 ? r.end : MIN(rope_line_end(rope, e.row) + 1, len);
        // Whole lines already: one more.
        if (start == r.start && end == r.end && end < len)
            end = MIN(rope_line_end(rope, rope_offset_to_point(rope, end).row) + 1, len);
        ed->sels.items[i] = make_sel(ed, (SelRange){start, end, false}, -1);
    }
    touched(ed);
}

// The innermost brackets around [start, end) that are not [start, end) themselves: the offsets
// of the opener and of its closer. Brackets of the other kinds in between must balance; with a
// syntax tree, brackets inside strings and comments do not count.
static bool enclosing_brackets(Editor *ed, u32 start, u32 end, u32 *open, u32 *close) {
    static const char openers[] = "([{", closers[] = ")]}";
    const Rope *rope = text(ed);
    char stack[256];
    u32 depth = 0, scanned = 0;
    char block[4096];
    if (ed->syntax) syntax_update(ed->syntax);
    for (u32 pos = start; pos > 0 && scanned < BRACKET_SCAN_MAX;) {
        u32 from = pos > sizeof block ? pos - (u32)sizeof block : 0;
        u32 n = rope_read(rope, from, pos, block);
        for (u32 i = n; i-- > 0;) {
            char c = block[i];
            const char *cl = strchr(closers, c), *op = strchr(openers, c);
            if (!c || (!cl && !op)) continue;
            u32 at = from + i, o = 0, e = 0;
            if (ed->syntax && syntax_bracket_pair(ed->syntax, at, &o, &e) == BRACKET_NONE)
                continue; // in a string or a comment
            if (cl) {
                if (depth == sizeof stack) return false;
                stack[depth++] = c;
                continue;
            }
            char want = closers[op - openers];
            if (depth > 0) {
                if (stack[depth - 1] != want) return false; // brackets that do not balance
                depth--;
                continue;
            }
            u32 partner;
            if (ed->syntax && syntax_bracket_pair(ed->syntax, at, &o, &e) == BRACKET_FOUND &&
                o == at)
                partner = e;
            else if (!scan_bracket(ed, at, c, want, true, &partner))
                return false;
            if (partner < end) continue; // closes inside the selection
            *open = at;
            *close = partner;
            return true;
        }
        pos = from;
        scanned += n;
    }
    return false;
}

bool editor_expand_to_brackets(Editor *ed) {
    normalize(ed);
    bool any = false;
    for (usize i = 0; i < ed->sels.len; i++) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        u32 open, close;
        if (!enclosing_brackets(ed, r.start, r.end, &open, &close)) continue;
        // The inside of the brackets; the brackets too when that is what is selected.
        SelRange grown = {open + 1, close, false};
        if (grown.start == r.start && grown.end == r.end)
            grown = (SelRange){open, close + 1, false};
        ed->sels.items[i] = make_sel(ed, grown, -1);
        any = true;
    }
    if (any) touched(ed);
    return any;
}

bool editor_expand_to_indentation(Editor *ed) {
    normalize(ed);
    const Rope *rope = text(ed);
    u32 rows = rope_line_count(rope), len = rope_len(rope);
    ArenaMark scratch = scratch_begin(NULL);
    bool any = false;
    for (usize i = 0; i < ed->sels.len; i++) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        u32 first = rope_offset_to_point(rope, r.start).row;
        TextPoint e = rope_offset_to_point(rope, r.end);
        u32 last = r.end > r.start && e.col == 0 && e.row > first ? e.row - 1 : e.row;
        // The smallest indentation of the lines selected that are not blank.
        i32 level = -1;
        for (u32 row = first; row <= last; row++) {
            i32 ind = indent_of(ed, row, scratch.arena);
            if (ind >= 0 && (level < 0 || ind < level)) level = ind;
        }
        if (level < 0) continue;
        for (int pass = 0; pass < 2; pass++) {
            u32 a = first, b = last;
            while (a > 0) {
                i32 ind = indent_of(ed, a - 1, scratch.arena);
                if (ind >= 0 && ind < level) break;
                a--;
            }
            while (b + 1 < rows) {
                i32 ind = indent_of(ed, b + 1, scratch.arena);
                if (ind >= 0 && ind < level) break;
                b++;
            }
            while (a < b && indent_of(ed, a, scratch.arena) < 0) a++; // blank lines at the edges
            while (b > a && indent_of(ed, b, scratch.arena) < 0) b--;
            u32 start = rope_line_start(rope, a), end = MIN(rope_line_end(rope, b) + 1, len);
            if (start != r.start || end != r.end || pass == 1) {
                if (start != r.start || end != r.end) {
                    ed->sels.items[i] = make_sel(ed, (SelRange){start, end, false}, -1);
                    any = true;
                }
                break;
            }
            // The block is selected already: the level of the lines around it.
            i32 outer = -1;
            if (a > 0) outer = indent_of(ed, a - 1, scratch.arena);
            if (b + 1 < rows) outer = MAX(outer, indent_of(ed, b + 1, scratch.arena));
            if (outer < 0) break;
            level = outer;
        }
    }
    scratch_end(scratch);
    if (any) touched(ed);
    return any;
}

bool editor_expand_to_tag(Editor *ed, bool jsx, bool xml) {
    normalize(ed);
    ArenaMark scratch = scratch_begin(NULL);
    Str all = rope_to_str(text(ed), scratch.arena);
    bool any = false;
    for (usize i = 0; i < ed->sels.len; i++) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        HtmlElement el;
        if (!html_enclosing_element(all, r.start, r.end, jsx, xml, &el)) continue;
        bool within = el.open_end <= r.start && r.end <= el.close_start;
        bool content = r.start == el.open_end && r.end == el.close_start;
        SelRange grown = within && !content ? (SelRange){el.open_end, el.close_start, false}
                                            : (SelRange){el.open_start, el.close_end, false};
        ed->sels.items[i] = make_sel(ed, grown, -1);
        any = true;
    }
    scratch_end(scratch);
    if (any) touched(ed);
    return any;
}

// --- occurrences ---------------------------------------------------------------------------

void editor_skip_occurrence(Editor *ed) {
    normalize(ed);
    SelRange p = editor_primary(ed);
    if (p.start == p.end) {
        editor_select_next_occurrence(ed); // selects the word first
        return;
    }
    u32 before = (u32)ed->sels.len;
    editor_select_next_occurrence(ed);
    if (ed->sels.len == before) return; // no other occurrence
    // The occurrence that was primary goes; the one just added is the primary now.
    SelRange next = editor_primary(ed);
    Ranges r = {0};
    u32 primary = 0;
    for (usize i = 0; i < ed->sels.len; i++) {
        SelRange s = resolve(ed, &ed->sels.items[i]);
        if (s.start == p.start && s.end == p.end) continue;
        if (s.start == next.start && s.end == next.end) primary = (u32)r.len;
        array_push(&r, s);
    }
    set_ranges(ed, r.items, (u32)r.len, primary);
    array_free(&r);
}

// --- transpose -----------------------------------------------------------------------------

// Swaps the characters on either side of each cursor and moves past them; at the end of a line,
// the two before it. A cursor at the start of a line, or on a line shorter than two
// characters, changes nothing.
static void transpose_characters(Editor *ed) {
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    u32 floor = UINT32_MAX;
    for (usize i = ed->sels.len; i-- > 0;) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        u32 ls;
        Str line = line_at(ed, scratch.arena, r.start, &ls);
        usize col = r.start - ls;
        if (col == 0 || line.len == 0) continue;
        if (col >= line.len) col = (usize)grapheme_prev(line, line.len); // at the end of a line
        if (col == 0) continue;
        usize a = (usize)grapheme_prev(line, col), b = (usize)grapheme_next(line, col);
        if (ls + b > floor) continue; // two cursors on one pair
        Str left = str_sub(line, a, col), right = str_sub(line, col, b);
        Str swapped = str_concat(scratch.arena, right, left);
        buf_edit(ed->buf, ls + (u32)a, ls + (u32)b, swapped);
        ed->sels.items[i] = make_sel(ed, (SelRange){ls + (u32)b, ls + (u32)b, false}, -1);
        floor = ls + (u32)a;
    }
    scratch_end(scratch);
    end_edit(ed, EDIT_OTHER);
}

// Each selection takes the text of the one before it; the first takes the last one's.
static void rotate_selections(Editor *ed) {
    begin_edit(ed, EDIT_OTHER);
    ArenaMark scratch = scratch_begin(NULL);
    usize n = ed->sels.len;
    Str *texts = arena_alloc_n(scratch.arena, Str, n);
    SelRange *ranges = arena_alloc_n(scratch.arena, SelRange, n);
    for (usize i = 0; i < n; i++) {
        ranges[i] = resolve(ed, &ed->sels.items[i]);
        texts[i] = read_range(ed, scratch.arena, ranges[i].start, ranges[i].end);
    }
    for (usize i = n; i-- > 0;) {
        Str with = texts[(i + n - 1) % n];
        edit_at(ed, i, ranges[i].start, ranges[i].end, with, 0, (u32)with.len);
    }
    scratch_end(scratch);
    end_edit(ed, EDIT_OTHER);
}

bool editor_transpose(Editor *ed) {
    normalize(ed);
    u32 empty = 0;
    for (usize i = 0; i < ed->sels.len; i++) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        empty += r.start == r.end;
    }
    if (empty == ed->sels.len) {
        transpose_characters(ed);
        return true;
    }
    if (empty > 0 || ed->sels.len < 2) return false;
    rotate_selections(ed);
    return true;
}

// --- wrapping paragraphs -------------------------------------------------------------------

static bool blank_row(const Editor *ed, u32 row, Arena *arena) {
    return indent_of(ed, row, arena) < 0;
}

void editor_wrap_paragraphs(Editor *ed, WrapOptions options) {
    normalize(ed);
    const Rope *rope = text(ed);
    u32 rows = rope_line_count(rope);
    ArenaMark scratch = scratch_begin(NULL);
    // Rows to wrap, as blocks from the bottom up: a cursor's paragraph (the lines around it
    // that are not blank), a selection's lines.
    RowBlocks blocks = {0};
    for (usize i = ed->sels.len; i-- > 0;) {
        SelRange r = resolve(ed, &ed->sels.items[i]);
        u32 first = rope_offset_to_point(rope, r.start).row;
        TextPoint e = rope_offset_to_point(rope, r.end);
        u32 last = r.end > r.start && e.col == 0 && e.row > first ? e.row - 1 : e.row;
        if (r.start == r.end) {
            if (blank_row(ed, first, scratch.arena)) continue;
            while (first > 0 && !blank_row(ed, first - 1, scratch.arena)) first--;
            while (last + 1 < rows && !blank_row(ed, last + 1, scratch.arena)) last++;
        }
        if (blocks.len && array_last(&blocks).first <= last) { // overlaps the block below
            array_last(&blocks).first = MIN(array_last(&blocks).first, first);
            continue;
        }
        RowBlock b = {first, last};
        array_push(&blocks, b);
    }
    begin_edit(ed, EDIT_OTHER);
    for (usize k = 0; k < blocks.len; k++) {
        RowBlock b = blocks.items[k];
        u32 bs = rope_line_start(text(ed), b.first), be = rope_line_end(text(ed), b.last);
        Str old = read_range(ed, scratch.arena, bs, be);
        Str wrapped = text_wrap_paragraphs(scratch.arena, old, options);
        if (str_eq(wrapped, old)) continue;
        dmap_unfold_range(ed->dm, b.first, b.last);
        buf_edit(ed->buf, bs, be, wrapped);
        // The selections in the block end up at its end.
        u32 end = bs + (u32)wrapped.len;
        for (usize i = 0; i < ed->sels.len; i++) {
            SelRange r = resolve(ed, &ed->sels.items[i]);
            if (r.start >= bs && r.start <= end)
                ed->sels.items[i] = make_sel(ed, (SelRange){end, end, false}, -1);
        }
    }
    array_free(&blocks);
    scratch_end(scratch);
    end_edit(ed, EDIT_OTHER);
}
