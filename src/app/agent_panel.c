// The agent panel drawn, and the pointer, keys and text it takes: the conversation, its
// selection, the field and its attachments, the bar of threads (agent.h).
#include "app/agent.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

// --- selecting and copying the conversation ----------------------------------------------------

// The row's text as the agent_transcript has it now: the rows may be older than its
// last change, so their own pointers are not followed.
static Str row_text(Agent *a, const Row *row) {
    const Transcript *t = agent_transcript(a);
    if (row->rich) return row->text; // the panel's own, as old as the rows
    if (!t || row->note >= t->notes.len) return S("");
    const Note *n = &t->notes.items[row->note];
    Str all = {(const char *)n->text.items, n->text.len};
    usize start = MIN((usize)row->offset, all.len);
    return str_sub(all, start, MIN(start + row->text.len, all.len));
}

// The byte of a row nearest to dx points from its left edge, as the row is drawn.
static u32 offset_in_row(App *app, Str text, f32 dx) {
    ArenaMark scratch = scratch_begin(NULL);
    char *line = str_cstr(scratch.arena, text);
    for (char *c = line; *c; c++)
        if (*c == '\t') *c = ' ';
    usize at = 0;
    f32 before = 0;
    while (at < text.len) {
        u32 cp;
        bool valid;
        u32 n = MAX(utf8_decode((const u8 *)line + at, text.len - at, &cp, &valid), 1);
        f32 after = text_width(app->win->fonts, (Str){line, at + n});
        if (dx < (before + after) * 0.5f) break;
        at += n;
        before = after;
    }
    scratch_end(scratch);
    return (u32)at;
}

// The code block on screen under (x, y), by its place in the last frame; -1 for none.
static int code_block_at(const Agent *a, f32 x, f32 y) {
    for (u32 i = 0; i < a->code_blocks_shown; i++)
        if (rect_contains(a->code_blocks[i].rect, x, y)) return (int)i;
    return -1;
}

static f32 flat_width(App *app, const char *label, bool dropdown);

// Whether a row is the mark of a change that can still be taken back: Undo is beside it.
static bool change_undoable(Agent *a, const Row *row) {
    const Transcript *t = agent_transcript(a);
    return row->change && row->first && t && (usize)row->note + 1 == t->notes.len;
}

// Where the text of a change's mark starts: it stands in the middle of the conversation's
// width, with Undo after it while it can be taken back.
static f32 change_left(App *app, const Row *row, f32 *width) {
    Agent *a = app->agent;
    f32 w = text_width(app->win->fonts, row_text(a, row));
    if (change_undoable(a, row)) w += px(app, 6) + flat_width(app, "Undo", false);
    f32 room = a->list.x + a->list.w - (a->rows_x - a->list.x) - a->rows_x;
    if (width) *width = w;
    return a->rows_x + roundf(MAX((room - w) * 0.5f, 0));
}

// The place in the conversation under (x, y). With `near`, a point off the text
// gives the closest place, as a drag wants; without, false.
static bool point_at(App *app, f32 x, f32 y, bool near, TranscriptPoint *out) {
    Agent *a = app->agent;
    if (!a->rows.len || a->row_h <= 0 || (!near && !rect_contains(a->list, x, y))) return false;
    i64 i = (i64)floor(((f64)(y - a->list.y) + floor(a->scroll)) / a->row_h);
    i64 count = (i64)a->rows.len;
    if (i < 0 || i >= count) {
        if (!near) return false;
        x = i < 0 ? -1e9f : 1e9f;
        i = i < 0 ? 0 : count - 1;
    }
    const Row *row = &a->rows.items[i];
    if (row->note == NO_NOTE) {
        if (!near) return false;
        // A blank line or "Working...": the end of the note before, or the start of the next.
        for (i64 k = i; k-- > 0;) {
            const Row *r = &a->rows.items[k];
            if (r->note == NO_NOTE) continue;
            *out = (TranscriptPoint){r->note, r->offset + (u32)row_text(a, r).len};
            return true;
        }
        for (i64 k = i + 1; k < count; k++) {
            const Row *r = &a->rows.items[k];
            if (r->note == NO_NOTE) continue;
            *out = (TranscriptPoint){r->note, r->offset};
            return true;
        }
        return false;
    }
    f32 left = row->change ? change_left(app, row, NULL)
                           : a->rows_x + (row->kind == NOTE_TOOL   ? a->rows_indent
                                          : row->kind == NOTE_USER ? a->user_indent
                                                                   : 0);
    *out =
        (TranscriptPoint){row->note, row->offset + offset_in_row(app, row_text(a, row), x - left)};
    return true;
}

static bool is_word_byte(u8 c) {
    return c >= 0x80 || c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z');
}

// The row of a note that holds a place of it; NULL when none does.
static const Row *row_of_point(const Agent *a, TranscriptPoint p) {
    const Row *found = NULL;
    for (usize i = 0; i < a->rows.len; i++) {
        const Row *r = &a->rows.items[i];
        if (r->note != p.note || r->offset > p.offset) continue;
        if (p.offset <= r->offset + r->text.len) return r;
        found = r;
    }
    return found;
}

// Where a link of the conversation leads: a page, or a file of the project.
static void follow_link(App *app, const char *href) {
    Str h = str_from_cstr(href);
    if (str_starts_with(h, S("wye-plan:"))) {
        agent_plan_link(app, str_sub(h, 9, h.len));
        return;
    }
    if (str_starts_with(h, S("wye-proposal:"))) {
        if (app->agent->meta.review[0])
            review_agent_link(app, app->agent->meta.review, app->agent->meta.id, h);
        return;
    }
    if (str_starts_with(h, S("file://"))) {
        h = str_sub(h, 7, h.len);
    } else if (str_find(h, S("://")) != STR_NPOS || str_starts_with(h, S("mailto:"))) {
        window_open_url(app->win->window, href);
        return;
    }
    h = str_sub(h, 0, MIN(str_find_char(h, '#'), h.len));
    if (!h.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *path =
        h.ptr[0] == '/'
            ? str_cstr(scratch.arena, h)
            : str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%.*s", app->root, STR_ARG(h)));
    FileInfo info = os_file_info(path);
    if (info.exists && !info.is_dir)
        app_open_path(app, path);
    else
        app_set_status(app, "%.*s does not exist", STR_ARG(h));
    scratch_end(scratch);
}

static void list_press(App *app, const Event *ev) {
    Agent *a = app->agent;
    TranscriptPoint p;
    const Transcript *t = agent_transcript(a);
    a->link[0] = 0;
    // The rows are from the last frame: an answer may have been taken back since.
    if (!t || !point_at(app, ev->x, ev->y, false, &p) || p.note >= t->notes.len) {
        a->selected = false;
        return;
    }
    a->selecting = true;
    if ((ev->mods & MOD_SHIFT) && a->selected && a->sel_of == agent_transcript(a)) {
        a->sel_head = p;
        return;
    }
    a->sel_of = agent_transcript(a);
    a->sel_anchor = a->sel_head = p;
    a->selected = true;
    // The rows are the panel's text: places are in what they show.
    const Row *row = row_of_point(a, p);
    if (!row) return;
    Str text = row->text;
    u32 at = MIN(p.offset - row->offset, (u32)text.len);
    if (ev->clicks == 1) {
        // A link is followed if the button comes up where it went down.
        for (u32 k = 0; k < row->run_count; k++) {
            const MdCellRun *run = &row->runs[k];
            if ((run->flags & MDC_LINK) && at >= run->from && at < run->to && run->href.len)
                snprintf(a->link, sizeof a->link, "%.*s", STR_ARG(run->href));
        }
    } else if (ev->clicks == 2) {
        // The word under the pointer.
        u32 from = at, to = at;
        while (from > 0 && is_word_byte((u8)text.ptr[from - 1])) from--;
        while (to < text.len && is_word_byte((u8)text.ptr[to])) to++;
        a->sel_anchor.offset = row->offset + from;
        a->sel_head.offset = row->offset + to;
        a->selecting = false;
    } else {
        // The whole message, or call.
        u32 end = 0;
        for (usize i = 0; i < a->rows.len; i++)
            if (a->rows.items[i].note == p.note)
                end = a->rows.items[i].offset + (u32)a->rows.items[i].text.len;
        a->sel_anchor.offset = 0;
        a->sel_head.offset = end;
        a->selecting = false;
    }
}

bool agent_panel_drag(App *app, f32 x, f32 y) {
    Agent *a = app->agent;
    if (!a) return false;
    if (a->tab_pressed) {
        f32 dx = x - a->tab_x0, dy = y - a->tab_y0;
        if (!a->tab_moving && dx * dx + dy * dy < px(app, 6) * px(app, 6)) return false;
        a->tab_moving = true;
        a->tab_x = x;
        a->tab_y = y;
        return true;
    }
    if (!a->selecting) return false;
    // Past the edge of the list it scrolls, a line per move.
    if (y < a->list.y) {
        a->scroll -= a->row_h;
        a->follow = false;
    } else if (y > a->list.y + a->list.h) {
        a->scroll += a->row_h;
    }
    TranscriptPoint p;
    if (point_at(app, x, y, true, &p)) a->sel_head = p;
    return true;
}

void agent_panel_release(App *app) {
    Agent *a = app->agent;
    if (!a) return;
    u32 before;
    if (agent_tab_drop_before(a, a->tab_x, a->tab_y, &before))
        agent_slot_move(app, a->current, before > a->current ? before - 1 : before);
    if (a->tab_moving) app->dirty = true;
    a->tab_pressed = a->tab_moving = false;
    if (!a->selecting) return;
    a->selecting = false;
    if (a->sel_anchor.note == a->sel_head.note && a->sel_anchor.offset == a->sel_head.offset) {
        a->selected = false;
        if (a->link[0]) follow_link(app, a->link);
    }
    a->link[0] = 0;
}

static void copy_text(App *app, Str text, const char *what) {
    if (!text.len) {
        app_set_status(app, "nothing to copy");
    } else if (!clipboard_set(text)) {
        app_set_status(app, "the clipboard did not take it");
    } else {
        u32 lines = 1;
        for (usize i = 0; i < text.len; i++) lines += text.ptr[i] == '\n';
        app_set_status(app, "copied %s (%u line%s)", what, lines, lines == 1 ? "" : "s");
    }
}

// What the rows show between two places, as the copy of a page would give it:
// wrapped lines whole again, notes apart as transcript_text puts them.
static Str shown_text(const Agent *a, const Transcript *t, Arena *arena, TranscriptPoint lo,
                      TranscriptPoint hi) {
    if (hi.note < lo.note || (hi.note == lo.note && hi.offset < lo.offset)) {
        TranscriptPoint swap = lo;
        lo = hi;
        hi = swap;
    }
    ByteBuf out = {0};
    u32 last_note = NO_NOTE;
    for (usize i = 0; i < a->rows.len; i++) {
        const Row *r = &a->rows.items[i];
        if (r->note == NO_NOTE || r->note < lo.note || r->note > hi.note) continue;
        u32 start = r->offset, end = r->offset + (u32)r->text.len;
        u32 s0 = r->note == lo.note ? MAX(lo.offset, start) : start;
        u32 s1 = r->note == hi.note ? MIN(hi.offset, end) : end;
        if (s0 > end || s1 < s0 || (r->note == hi.note && hi.offset < start)) continue;
        if (last_note != NO_NOTE && last_note != r->note) {
            bool tools = r->note < t->notes.len && last_note < t->notes.len &&
                         t->notes.items[r->note].kind == NOTE_TOOL &&
                         t->notes.items[last_note].kind == NOTE_TOOL;
            usize gap = tools ? 1 : 2;
            array_append(&out, (const u8 *)"\n\n", gap);
        } else if (last_note == r->note) {
            if (r->join == MDC_NEW_LINE) array_push(&out, '\n');
            if (r->join == MDC_AFTER_SPACE) array_push(&out, ' ');
        }
        // The indentation of a wrapped line is not part of it.
        if (last_note == r->note && r->join != MDC_NEW_LINE) s0 = MAX(s0, start + r->pad);
        if (s1 > s0) array_append(&out, (const u8 *)r->text.ptr + (s0 - start), s1 - s0);
        last_note = r->note;
    }
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return result;
}

// Copies what is selected of the conversation; false when nothing is.
static bool copy_selection(App *app) {
    Agent *a = app->agent;
    const Transcript *t = agent_transcript(a);
    if (!a->selected || !t || t != a->sel_of) return false;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = shown_text(a, t, scratch.arena, a->sel_anchor, a->sel_head);
    if (text.len) copy_text(app, text, "the selection");
    scratch_end(scratch);
    return text.len > 0;
}

// The message the context menu was opened on, or else the agent's last answer: NO_NOTE when
// the thread has neither.
static u32 menu_message(Agent *a) {
    const Transcript *t = agent_transcript(a);
    u32 note = a->menu_note ? a->menu_note - 1 : NO_NOTE;
    a->menu_note = 0;
    for (usize i = t ? t->notes.len : 0; note == NO_NOTE && i-- > 0;)
        if (t->notes.items[i].kind == NOTE_ASSISTANT) note = (u32)i;
    return t && note < t->notes.len ? note : NO_NOTE;
}

static void copy_message(App *app) {
    Agent *a = app->agent;
    const Transcript *t = agent_transcript(a);
    u32 note = menu_message(a);
    if (note == NO_NOTE) {
        app_set_status(app, "no message to copy");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    copy_text(app,
              transcript_text(t, scratch.arena, (TranscriptPoint){note, 0},
                              (TranscriptPoint){note, UINT32_MAX}),
              "the message");
    scratch_end(scratch);
}

// The code of a block, without its fences: block `which` on screen (from 1) as its button
// asks; else the one the context menu was opened on; else the last block of the agent's last
// answer.
static void copy_code(App *app, int which) {
    Agent *a = app->agent;
    u32 on_screen = which > 0 ? (u32)which : a->menu_code;
    bool from_button = which > 0;
    a->menu_code = 0;
    if (on_screen && on_screen <= a->code_blocks_shown) {
        Str code = a->code_blocks[on_screen - 1].code;
        copy_text(app, code, "the code block");
        if (from_button) {
            a->code_copied_ns = app->now_ns;
            a->code_copied = code.ptr;
        }
        app->dirty = true;
        return;
    }
    const Transcript *t = agent_transcript(a);
    ArenaMark scratch = scratch_begin(NULL);
    Str found = {0};
    for (usize i = t ? t->notes.len : 0; i-- > 0;) {
        if (t->notes.items[i].kind != NOTE_ASSISTANT) continue;
        MdBlocks blocks = {0};
        const ByteBuf *said = &t->notes.items[i].text;
        markdown_parse(scratch.arena, (Str){(const char *)said->items, said->len}, &blocks);
        for (usize k = blocks.len; !found.ptr && k-- > 0;)
            if (blocks.items[k].kind == MD_CODE_BLOCK) found = blocks.items[k].code;
        array_free(&blocks);
        break; // the last answer only
    }
    if (found.ptr)
        copy_text(app, found, "the code block");
    else
        app_set_status(app, "the agent's last answer has no code block");
    scratch_end(scratch);
}

static void copy_thread(App *app) {
    const Transcript *t = agent_transcript(app->agent);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = t ? transcript_markdown(t, scratch.arena) : S("");
    if (!text.len)
        app_set_status(app, "the thread is empty");
    else
        copy_text(app, text, "the thread");
    scratch_end(scratch);
}

// --- finding text in the conversation ----------------------------------------------------------

// Where a match begins in the conversation: the note, and the place in what its rows show.
static TranscriptPoint match_place(const Agent *a, u32 match) {
    for (usize i = 0; i < a->find_spans.len; i++) {
        const ShownSpan *s = &a->find_spans.items[i];
        if (s->match == match && s->row < a->rows.len)
            return (TranscriptPoint){a->rows.items[s->row].note,
                                     a->rows.items[s->row].offset + s->start};
    }
    return (TranscriptPoint){0, 0};
}

static bool point_before(TranscriptPoint a, TranscriptPoint b) {
    return a.note < b.note || (a.note == b.note && a.offset < b.offset);
}

// Looks for a->find in the rows as they are now. The match chosen is the last one after a
// new search, and otherwise the one that begins where the chosen one did, or the next one
// after that place: an answer still arriving moves nothing.
static void find_again(Agent *a) {
    a->find_stale = false;
    array_clear(&a->find_spans);
    a->find_count = 0;
    a->find_hit = -1;
    if (!a->find) return;
    // What a note shows is searched line by line; the rows that show none of the
    // conversation's text (blank rows, marks of time, pictures, cards) are lines with nothing.
    Array(ShownRow) rows = {0};
    for (usize i = 0; i < a->rows.len; i++) {
        const Row *row = &a->rows.items[i];
        bool text = row->note != NO_NOTE && !row->blank && !row->image && !row->card;
        bool goes_on = text && row->rich && i > 0 && a->rows.items[i - 1].note == row->note;
        ShownRow shown = {text ? row_text(a, row) : S(""), row->pad,
                          goes_on ? row->join : (u8)MDC_NEW_LINE};
        array_push(&rows, shown);
    }
    a->find_count = shown_find(a->find, rows.items, rows.len, FIND_MAX, &a->find_spans);
    array_free(&rows);
    if (!a->find_count) return;
    a->find_hit = (i32)a->find_count - 1;
    if (!a->find_newest) {
        a->find_hit = 0;
        while ((u32)a->find_hit + 1 < a->find_count &&
               point_before(match_place(a, (u32)a->find_hit), a->find_at))
            a->find_hit++;
    }
    a->find_newest = false;
    a->find_at = match_place(a, (u32)a->find_hit);
}

// Once a frame, when the rows are laid out: the matches brought up to date, then the steps
// asked for since the last frame.
static void find_update(Agent *a) {
    if (a->find_stale) find_again(a);
    if (a->find_step && a->find_count) {
        // A match is always chosen while there are some: the steps count from it.
        i64 n = a->find_count;
        a->find_hit = (i32)(((a->find_hit + a->find_step) % n + n) % n);
        a->find_at = match_place(a, (u32)a->find_hit);
        a->find_show = true;
    }
    a->find_step = 0;
}

void agent_find(App *app, Str query, u32 flags, bool jump, const char **error) {
    Agent *a = app->agent;
    search_free(a->find);
    a->find = search_new(query, flags, error);
    a->find_stale = true;
    a->find_newest |= jump;
    a->find_show |= jump;
    a->find_step = 0;
    app->dirty = true;
}

bool agent_find_step(App *app, bool backward) {
    Agent *a = app->agent;
    if (!a->find_count) return false;
    a->find_step += backward ? -1 : 1;
    app->dirty = true;
    return true;
}

u32 agent_find_count(App *app) {
    return app->agent->find_count;
}

i32 agent_find_current(App *app) {
    return app->agent->find_hit;
}

RectF agent_find_area(App *app) {
    return app->agent->find_area;
}

Str agent_selected_text(App *app, Arena *arena) {
    Agent *a = app->agent;
    const Transcript *t = agent_transcript(a);
    if (!a->selected || !t || t != a->sel_of) return S("");
    return shown_text(a, t, arena, a->sel_anchor, a->sel_head);
}

void agent_show_note(App *app, u32 note) {
    app->agent->show_note = note + 1;
    app->dirty = true;
}

// Scrolls to what was asked for since the last frame: a note, at the top of the list with the
// row above it; the match chosen, in the middle when it is not in view. `max` is the furthest
// the list scrolls.
static void show_asked(Agent *a, f32 lh, f64 max) {
    i64 top = -1;
    for (usize i = 0; a->show_note && i < a->rows.len && top < 0; i++)
        if (!a->rows.items[i].blank && a->rows.items[i].note == a->show_note - 1)
            top = i ? (i64)i - 1 : 0;
    a->show_note = 0;
    for (usize i = 0; a->find_show && a->find_hit >= 0 && i < a->find_spans.len; i++) {
        const ShownSpan *s = &a->find_spans.items[i];
        if (s->match != (u32)a->find_hit) continue;
        f64 y = (f64)s->row * lh, shown_from = top >= 0 ? (f64)top * lh : floor(a->scroll);
        bool in_view = y >= shown_from && y + lh <= shown_from + a->list.h;
        if (!in_view) top = MAX((i64)s->row - (i64)(a->list.h / lh / 2), 0);
        break;
    }
    a->find_show = false;
    if (top < 0) return;
    a->scroll = CLAMP((f64)top * lh, 0, max);
    a->follow = false; // drawing turns it on again at the end
}

// --- pinned messages ------------------------------------------------------------------------

// `asked` is 1 + the note whose pin was pressed; 0 for the message the menu was opened on.
static void pin_message(App *app, u32 asked) {
    Agent *a = app->agent;
    Transcript *t = agent_transcript(a);
    u32 note = asked ? asked - 1 : menu_message(a);
    if (note == NO_NOTE || !t || note >= t->notes.len) {
        app_set_status(app, "no message to pin");
        return;
    }
    bool on = !t->notes.items[note].pinned;
    if (!transcript_pin(t, note, on)) {
        app_set_status(app, "only a message of yours or an answer can be pinned");
        return;
    }
    app_set_status(app, on ? "pinned the message" : "unpinned the message");
}

// The first line of a text that has words, as a list shows it.
static void first_words(Str text, char *out, usize cap) {
    Str line = S("");
    while (text.len && !line.len) {
        usize nl = str_find_char(text, '\n');
        line = str_trim(str_sub(text, 0, nl == STR_NPOS ? text.len : nl));
        text = nl == STR_NPOS ? S("") : str_sub(text, nl + 1, text.len);
    }
    usize len = MIN(line.len, MIN(cap - 4, 120));
    while (len < line.len && len > 0 && !utf8_is_boundary((u8)line.ptr[len])) len--;
    snprintf(out, cap, "%.*s%s", (int)len, line.ptr, len < line.len ? "\xe2\x80\xa6" : "");
}

static void pin_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    app_show_side(app, SIDE_AGENT);
    app->win->focus = FOCUS_AGENT;
    agent_show_note(app, item->ref);
}

// The pinned messages of the thread shown, from the first: choosing one goes to it.
static void pins_list_open(App *app) {
    Agent *a = app->agent;
    const Transcript *t = agent_transcript(a);
    array_clear(&app->win->picker.all);
    for (usize i = 0; t && i < t->notes.len; i++) {
        const Note *n = &t->notes.items[i];
        if (!n->pinned) continue;
        PickItem item = {.ref = (u32)i};
        first_words((Str){(const char *)n->text.items, n->text.len}, item.label, sizeof item.label);
        snprintf(item.detail, sizeof item.detail, "%s", n->kind == NOTE_USER ? "You" : "Agent");
        if (n->at > 0) agent_full_time(n->at, item.sub, sizeof item.sub);
        array_push(&app->win->picker.all, item);
    }
    if (!app->win->picker.all.len) {
        app_set_status(app, "no message of this thread is pinned");
        return;
    }
    picker_open_list(app, "Go to a pinned message...", pin_chosen);
    app->win->picker.two_lines = true;
}

// The pin of a message, on the row above it: lit on one that is pinned, and offered unlit on
// the one under the pointer (`pointed`), to be pressed. A message may be in view while that
// row is not: only the pins in view are remembered.
static void pin_draw(App *app, f32 x, f32 y, f32 side, const Note *n, u32 note, bool pointed) {
    Agent *a = app->agent;
    RectF at = {x, y, side, side};
    if (!note_is_message(n) || y + side <= a->list.y || y >= a->list.y + a->list.h) return;
    f32 mx = app->assist.mouse_x, my = app->assist.mouse_y;
    bool on_it = rect_contains(a->list, mx, my) && rect_contains(at, mx, my);
    if (!n->pinned && !pointed && !on_it) return;
    // A little smaller than the row, and low in it: the frame of a message above reaches in.
    f32 air = px(app, 4);
    Color color = n->pinned ? g_theme.accent : on_it ? g_theme.text : g_theme.dim;
    ui_icon_draw(app, UI_PIN, (RectF){x, y + air, side - air, side - air}, color);
    if (!n->pinned) {
        a->pin_button = at;
        a->pin_note = note;
        return;
    }
    if (a->pins_shown == PINS_SHOWN) return;
    // From the top down, whatever the order they are drawn in.
    u32 k = a->pins_shown++;
    for (; k > 0 && a->pins[k - 1].y > y; k--) {
        a->pins[k] = a->pins[k - 1];
        a->pin_notes[k] = a->pin_notes[k - 1];
    }
    a->pins[k] = at;
    a->pin_notes[k] = note;
}

// The pin at (x, y), lit or offered: 1 + its note, or 0.
static u32 pin_at(const Agent *a, f32 x, f32 y) {
    if (!rect_contains(a->list, x, y)) return 0;
    for (u32 i = 0; i < a->pins_shown; i++)
        if (rect_contains(a->pins[i], x, y)) return a->pin_notes[i] + 1;
    return rect_contains(a->pin_button, x, y) ? a->pin_note + 1 : 0;
}

// 950, 12.3k, 1.2M
static void count_text(char *out, usize cap, u64 n) {
    if (n < 1000)
        snprintf(out, cap, "%llu", (unsigned long long)n);
    else if (n < 1000000)
        snprintf(out, cap, "%.*fk", n < 10000 ? 1 : 0, (f64)n / 1e3);
    else
        snprintf(out, cap, "%.1fM", (f64)n / 1e6);
}

// The rules file Wye Agent quotes for a thread working in `root`, or "": named again after a
// scan of the project, and at most every two seconds otherwise, as the file may come and go.
const char *agent_rules_shown(App *app, const char *root) {
    Agent *a = app->agent;
    if (!a->project_rules || app->no_project) return "";
    if (strcmp(root, a->rules_root) != 0 || a->rules_project != (void *)app->project ||
        !a->rules_ns || app->now_ns - a->rules_ns > 2000000000ull) {
        const char *name = rules_find(root);
        snprintf(a->rules_file, sizeof a->rules_file, "%s", name ? name : "");
        snprintf(a->rules_root, sizeof a->rules_root, "%s", root);
        a->rules_project = (void *)app->project;
        a->rules_ns = MAX(app->now_ns, 1);
    }
    return a->rules_file;
}

// The tokens of the thread and the speed of the answers, or "" while there are none.
void agent_usage_text(const Agent *a, char *out, usize cap) {
    AiUsage u = {0};
    out[0] = 0;
    if (a->chosen >= 0 && a->acp)
        acp_stats(a->acp, &u);
    else if (a->chosen < 0 && a->thread)
        ai_agent_stats(a->thread, &u);
    else
        return;
    char n[32];
    usize len = 0;
#define PUT(...) len += (usize)snprintf(out + len, len < cap ? cap - len : 0, __VA_ARGS__)
    if (u.input || u.cache_read || u.cache_write) {
        count_text(n, sizeof n, u.input + u.cache_read + u.cache_write);
        PUT("in %s", n);
        if (u.cache_read) {
            count_text(n, sizeof n, u.cache_read);
            PUT(" (%s cached)", n);
        }
    }
    if (u.output) {
        count_text(n, sizeof n, u.output);
        PUT("%sout %s%s", len ? " \xc2\xb7 " : "", u.output_estimated ? "~" : "", n);
    }
    if (u.rate > 0) PUT("%s%s%.0f tok/s", len ? " \xc2\xb7 " : "", u.estimated ? "~" : "", u.rate);
    if (u.context && u.window) {
        char w[32];
        count_text(n, sizeof n, u.context);
        count_text(w, sizeof w, u.window);
        PUT("%sctx %s/%s", len ? " \xc2\xb7 " : "", n, w);
    }
    if (u.cost > 0)
        PUT("%s%s%.2f", len ? " \xc2\xb7 " : "",
            !strcmp(u.currency, "USD") || !u.currency[0] ? "$" : u.currency, u.cost);
#undef PUT
    if (len >= cap) out[cap - 1] = 0;
}

static void button(App *app, RectF box, const char *label, bool strong) {
    ui_button(app, box, str_from_cstr(label), strong ? UI_BUTTON_PRIMARY : UI_BUTTON_OUTLINE, 0);
}

// An option of two choices, On and Off: which one is "on", or -1 when it is another kind.
int agent_toggle_on(const AcpOption *o) {
    if (o->choices.count != 2) return -1;
    const char *a0 = o->choices.items[0].name, *a1 = o->choices.items[1].name;
    if (!strcasecmp(a0, "on") && !strcasecmp(a1, "off")) return 0;
    if (!strcasecmp(a0, "off") && !strcasecmp(a1, "on")) return 1;
    return -1;
}

// The on/off controls that show as an icon instead of their name: Wye's own Follow, and the
// options of agents whose id or name holds one of these words. The others keep their name.
static const struct {
    const char *word;
    UiIcon icon;
} k_toggle_icons[] = {
    {"follow", UI_FOLLOW},    // a sight: the editors keep the agent in view
    {"fast", UI_BOLT},        // a bolt: quicker answers
    {"ultracode", UI_AGENTS}, // one agent over several: work handed out to many
};

static bool holds_word(const char *text, const char *word) {
    usize n = strlen(word);
    for (; *text; text++)
        if (!strncasecmp(text, word, n)) return true;
    return false;
}

// The icon of an on/off control, by its id and name; -1 when it has none.
int agent_toggle_icon(const char *id, const char *name) {
    for (usize i = 0; i < ARRAY_LEN(k_toggle_icons); i++)
        if (holds_word(id, k_toggle_icons[i].word) || holds_word(name, k_toggle_icons[i].word))
            return (int)k_toggle_icons[i].icon;
    return -1;
}

static f32 icon_button_width(App *app) {
    return file_icon_width(app) + px(app, 8);
}

// An on/off control drawn as its icon: in the accent color on a light fill while it is on.
static void icon_button(App *app, RectF box, UiIcon icon, bool on) {
    Renderer *r = app->win->renderer;
    if (on)
        gfx_rect_styled(r, box, color_alpha(g_theme.accent, 0.16f), px(app, UI_RADIUS), 0,
                        g_theme.accent);
    else if (rect_contains(box, app->assist.mouse_x, app->assist.mouse_y))
        gfx_rect_styled(r, box, g_theme.line_highlight, px(app, UI_RADIUS), 0,
                        g_theme.line_highlight);
    ui_icon_draw(app, icon, box, on ? g_theme.accent : g_theme.dim);
}

static f32 flat_width(App *app, const char *label, bool dropdown) {
    return ui_button_width(app, str_from_cstr(label), dropdown ? UI_DROPDOWN : 0);
}

// A control without a frame: its text in a color, a light fill under the mouse.
// One that opens a menu ends with a V.
static void flat_button(App *app, RectF box, const char *label, Color color, bool dropdown) {
    ui_button_ink(app, box, str_from_cstr(label), color, dropdown ? UI_DROPDOWN : 0);
}

// The height of the text in the field, above its row of controls.
// What goes behind a row laid out from Markdown: the band of a code block,
// the box of code in a line. Drawn before the selection, which lies over it.
static void rich_back(App *app, const Row *row, Str line, f32 x, f32 ry, f32 right) {
    Renderer *r = app->win->renderer;
    f32 lh = app->agent->row_h;
    // The current line's color is too close to the panel's in some themes.
    Color code_back = color_alpha(g_theme.text, 0.07f);
    if (row->md_kind == MDC_CODE) {
        f32 bx = x + text_width(app->win->fonts, str_sub(line, 0, MIN(row->pad, line.len)));
        Color band = row->diff > 0   ? color_alpha(g_theme.good, 0.12f)
                     : row->diff < 0 ? color_alpha(g_theme.bad, 0.12f)
                                     : code_back;
        gfx_rect(r, (RectF){bx - px(app, 4), ry, right - bx + px(app, 4), lh}, band);
        return;
    }
    for (u32 k = 0; k < row->run_count; k++) {
        const MdCellRun *run = &row->runs[k];
        if (!(run->flags & MD_CODE) || run->to > line.len || run->from >= run->to) continue;
        f32 x0 = x + text_width(app->win->fonts, str_sub(line, 0, run->from));
        f32 x1 = x + text_width(app->win->fonts, str_sub(line, 0, run->to));
        gfx_rect_styled(
            r, (RectF){x0 - px(app, 2), ry + px(app, 1), x1 - x0 + px(app, 4), lh - px(app, 2)},
            code_back, px(app, UI_RADIUS_MARK), 0, code_back);
    }
}

// The text of a row laid out from Markdown, in its styles: code in the colors
// of its language, a diff's lines in those of what they do, links underlined.
static void rich_text(App *app, const Row *row, Str line, f32 x, f32 ry, f32 clip_left, f32 right,
                      Color color, u32 style) {
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->fonts);
    f32 base = ry + m.baseline, hair = ui_hair(app);
    if (row->md_kind == MDC_CODE) {
        usize pad = MIN(row->pad, line.len);
        for (usize at = pad; at < line.len;) {
            u8 st = row->styles ? row->styles[at - pad] : 0;
            usize end = at + 1;
            while (end < line.len && (row->styles ? row->styles[end - pad] : 0) == st) end++;
            Color c = row->diff > 0   ? g_theme.good
                      : row->diff < 0 ? g_theme.bad
                      : st            ? theme_syntax(st)
                                      : g_theme.text;
            f32 xs = x + text_width(app->win->fonts, str_sub(line, 0, at));
            draw_text_styled(r, app->win->fonts, str_sub(line, at, end), xs, base, c, clip_left,
                             right, st && !row->diff ? theme_font_style(st) : 0);
            at = end;
        }
        return;
    }
    usize at = 0;
    for (u32 k = 0; at < line.len;) {
        const MdCellRun *run = k < row->run_count ? &row->runs[k] : NULL;
        usize end = line.len;
        u8 flags = 0;
        if (run && run->from <= at) {
            end = MIN(MAX((usize)run->to, at), line.len);
            flags = run->flags;
            k++;
            if (end == at) continue;
        } else if (run) {
            end = MIN((usize)run->from, line.len);
        }
        Str part = str_sub(line, at, end);
        f32 xs = x + text_width(app->win->fonts, str_sub(line, 0, at));
        Color c = flags & MDC_LINK ? g_theme.accent : flags & MDC_DIM ? g_theme.dim : color;
        u32 fs = style | (flags & MD_BOLD ? FONT_BOLD : 0) | (flags & MD_ITALIC ? FONT_ITALIC : 0);
        f32 after = draw_text_styled(r, app->win->fonts, part, xs, base, c, clip_left, right, fs);
        if (flags & MDC_LINK) gfx_rect(r, (RectF){xs, base + px(app, 2), after - xs, hair}, c);
        if (flags & MD_STRIKE)
            gfx_rect(r, (RectF){xs, base - roundf(m.baseline * 0.3f), after - xs, hair}, c);
        at = end;
    }
}

// One row of a picture: the part of it that falls on the row.
static void rich_image(App *app, const Row *row, f32 x, f32 ry) {
    Agent *a = app->agent;
    const Image *im = image_get(app, row->image);
    if (!im || im->state != IMAGE_READY) return;
    RectF band = {a->list.x, MAX(ry, a->list.y), a->list.w, 0};
    band.h = MIN(ry + a->row_h, a->list.y + a->list.h) - band.y;
    if (band.h <= 0) return;
    gfx_clip(app->win->renderer, &band);
    RectF whole = {x, ry - (f32)row->image_row * a->row_h, row->image_w, row->image_h};
    gfx_image(app->win->renderer, im->texture, whole);
    // Each of its rows draws a part of it: one entry for the picture.
    u32 k = a->pictures_shown;
    if (k && a->pictures[k - 1].path == row->image && a->pictures[k - 1].rect.y == whole.y) return;
    if (k < PICTURES_SHOWN) {
        a->pictures[k].rect = whole;
        a->pictures[k].path = row->image;
        a->pictures_shown++;
    }
}

// One row of the card of an attached file: the part of it that falls on the row. The card
// is a tile with the file's icon, then its name and, under it, its type and size or its lines.
static void rich_card(App *app, const Row *row, f32 x, f32 ry, f32 right) {
    Agent *a = app->agent;
    Renderer *r = app->win->renderer;
    const FileCard *card = row->card;
    RectF band = {a->list.x, MAX(ry, a->list.y), a->list.w, 0};
    band.h = MIN(ry + a->row_h, a->list.y + a->list.h) - band.y;
    if (band.h <= 0) return;
    f32 top = ry - (f32)row->card_row * a->row_h, gap = px(app, 4);
    RectF whole = {x, top + gap, MIN(px(app, 260), right - x - px(app, 12)),
                   CARD_ROWS * a->row_h - 2 * gap};
    if (whole.w < whole.h * 2) return;
    gfx_clip(r, &band);
    bool hot = rect_contains(whole, app->assist.mouse_x, app->assist.mouse_y);
    ui_card(app, whole, color_alpha(g_theme.text, hot ? 0.07f : 0.04f),
            hot ? color_alpha(g_theme.accent, 0.6f) : g_theme.panel_border);
    f32 inset = px(app, 6), tile_size = whole.h - 2 * inset;
    RectF tile = {whole.x + inset, whole.y + inset, tile_size, tile_size};
    gfx_rect_styled(r, tile, color_alpha(g_theme.text, 0.06f), px(app, UI_RADIUS), 0, (Color){0});
    f32 icon = roundf(tile_size * 0.6f);
    file_icon_draw_px(app, card->name, tile.x + roundf((tile.w - icon) * 0.5f),
                      tile.y + roundf((tile.h - icon) * 0.5f), icon, g_theme.text);
    FontMetrics um = fontset_metrics(app->win->ui_fonts);
    f32 tx = tile.x + tile.w + px(app, 10), tr = whole.x + whole.w - px(app, 10);
    f32 lines_h = 2 * um.line_height + px(app, 2);
    f32 ty = whole.y + roundf((whole.h - lines_h) * 0.5f);
    ArenaMark scratch = scratch_begin(NULL);
    Str name = text_fit(scratch.arena, app->win->ui_fonts, card->name, tr - tx);
    Str detail = text_fit(scratch.arena, app->win->ui_fonts, card->detail, tr - tx);
    draw_text(r, app->win->ui_fonts, name, tx, ty + um.baseline, g_theme.text, tx, tr);
    draw_text(r, app->win->ui_fonts, detail, tx, ty + um.line_height + px(app, 2) + um.baseline,
              g_theme.dim, tx, tr);
    scratch_end(scratch);
    // Each of its rows draws a part of it: one entry for the card.
    u32 k = a->cards_shown;
    if (k && a->cards[k - 1].card == card) return;
    if (k < CARDS_SHOWN) {
        a->cards[k].rect = whole;
        a->cards[k].card = card;
        a->cards_shown++;
    }
}

// The card of an attached file under a point, or -1.
static int card_at(const Agent *a, f32 x, f32 y) {
    if (!rect_contains(a->list, x, y)) return -1;
    for (u32 i = 0; i < a->cards_shown; i++)
        if (rect_contains(a->cards[i].rect, x, y)) return (int)i;
    return -1;
}

static void recording_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    const char *name = strrchr(a->recording, '/') ? strrchr(a->recording, '/') + 1 : a->recording;
    if (item->ref == 0) {
        window_open_file(app->win->window, a->recording);
    } else if (item->ref == 1) {
        window_reveal(app->win->window, a->recording);
    } else if (item->ref == 2) {
        if (platform_trash(a->recording))
            app_set_status(app, "%s was moved to the Trash", name);
        else
            app_set_status(app, "%s could not be moved to the Trash", name);
        a->rows_of = NULL; // its card goes with it
        app->dirty = true;
    }
}

// Opens the file of a card, its lines selected when it is of lines. A video is the system's
// player's to show: the person chooses between that, its folder and the Trash.
static void open_card(App *app, int which) {
    Agent *a = app->agent;
    if (which < 0 || (u32)which >= a->cards_shown) return;
    // The card is the rows', which opening a tab may lay out again.
    const FileCard *card = a->cards[which].card;
    if (str_ends_with(card->name, S(".mp4"))) {
        static const char *const choices[] = {"Open in the System's Player",
                                              "Reveal in File Manager", "Move to Trash", "Cancel"};
        char title[300];
        snprintf(title, sizeof title, "The recording %.*s", (int)MIN(card->name.len, 200),
                 card->name.ptr);
        snprintf(a->recording, sizeof a->recording, "%s", card->path);
        app_ask(app, title, choices, 4, recording_answer);
        return;
    }
    char *path = strdup(card->path);
    ASSERT(path);
    u32 first = card->first, last = card->last;
    Tab *t = app_open_path(app, path);
    if (!t) {
        app_set_status(app, "cannot open %s", path);
    } else {
        app->win->focus = FOCUS_EDITOR;
        if (first && t->kind == TAB_TEXT) {
            // The lines as they are numbered now: the file may have changed since.
            const Rope *text = buf_text(editor_buffer(t->ed));
            u32 rows = rope_offset_to_point(text, rope_len(text)).row + 1;
            first = MIN(first, rows);
            last = CLAMP(last, first, rows);
            editor_select(t->ed, rope_line_end(text, last - 1), rope_line_start(text, first - 1));
        }
        app->dirty = true;
    }
    free(path);
}

// The picture of the conversation under a point, or -1.
static int picture_at(const Agent *a, f32 x, f32 y) {
    if (!rect_contains(a->list, x, y)) return -1;
    for (u32 i = 0; i < a->pictures_shown; i++)
        if (rect_contains(a->pictures[i].rect, x, y)) return (int)i;
    return -1;
}

// Opens a picture of the conversation in a tab, where it can be zoomed: the one the context
// menu was opened on, or the `which`-th on screen, else the last one of the conversation.
static void open_picture(App *app, int which) {
    Agent *a = app->agent;
    const char *path = NULL;
    if (which > 0 && (u32)which <= a->pictures_shown) path = a->pictures[which - 1].path;
    if (!path && a->menu_picture[0]) path = a->menu_picture;
    for (usize i = a->rows.len; !path && i-- > 0;)
        if (a->rows.items[i].image) path = a->rows.items[i].image;
    if (!path) {
        app_set_status(app, "the conversation shows no picture");
        return;
    }
    // The path is the rows', which opening a tab may lay out again.
    char *copy = strdup(path);
    ASSERT(copy);
    a->menu_picture[0] = 0;
    if (!app_open_path(app, copy)) app_set_status(app, "cannot open %s", copy);
    free(copy);
}

static f32 field_height(App *app, RectF area) {
    return roundf(MIN(px(app, 58), area.h * 0.25f));
}

static f32 a_box_left(RectF area, f32 pad, App *app) {
    return area.x + pad + px(app, 4);
}

void agent_panel_draw(App *app, RectF area) {
    Agent *a = app->agent;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->fonts);
    f32 pad = px(app, UI_PANEL_PAD), lh = m.line_height, bh = lh + px(app, 8), gap = px(app, 6);
    bool is_busy = agent_busy(a);
    // The small box that names what is under the pointer, drawn last, over everything: over a
    // control under the message box, or under a thread's tab.
    char tip[1400] = "";
    RectF tip_at = {0};
    bool tip_below = false;

    // The threads as tabs, as the dock's terminals: the one shown lit, a ring
    // that turns on those at work, a still ? on those agent_waiting for an answer.
    // + at the right for another, Stop beside it while this one works.
    FontMetrics um = fontset_metrics(app->win->ui_fonts);
    f32 head_h = bh + px(app, 4), small_h = lh + px(app, 6), hair = ui_hair(app);
    gfx_rect(r, (RectF){area.x, area.y, area.w, head_h}, g_theme.tab_inactive);
    // Two buttons at the right, narrow enough that, with the least width of a tab, three
    // threads keep their tabs in a panel of the default width.
    f32 plus = px(app, 24);
    a->top_button = (RectF){area.x + area.w - plus, area.y, plus, head_h};
    {
        bool hover = rect_contains(a->top_button, app->assist.mouse_x, app->assist.mouse_y);
        if (hover)
            gfx_rect_styled(r,
                            (RectF){a->top_button.x + px(app, 3), area.y + px(app, 4),
                                    plus - px(app, 6), head_h - px(app, 8)},
                            g_theme.line_highlight, px(app, UI_RADIUS), 0, g_theme.line_highlight);
        f32 len = px(app, 10), thick = MAX(1, roundf(px(app, 1.5f)));
        f32 cx = roundf(a->top_button.x + plus * 0.5f), cy = roundf(area.y + head_h * 0.5f);
        Color c = hover ? g_theme.text : g_theme.dim;
        gfx_rect(r, (RectF){cx - len * 0.5f, cy - thick * 0.5f, len, thick}, c);
        gfx_rect(r, (RectF){cx - thick * 0.5f, cy - len * 0.5f, thick, len}, c);
    }
    // Left of it, the lens that opens the find bar on the conversation; lit while it is open.
    a->find_button = (RectF){a->top_button.x - plus, area.y, plus, head_h};
    {
        RectF in = {a->find_button.x + px(app, 3), area.y + px(app, 4), plus - px(app, 6),
                    head_h - px(app, 8)};
        bool hover = rect_contains(a->find_button, app->assist.mouse_x, app->assist.mouse_y);
        bool open = app->win->find.open && app->win->find.agent;
        if (hover)
            gfx_rect_styled(r, in, g_theme.line_highlight, px(app, UI_RADIUS), 0,
                            g_theme.line_highlight);
        ui_icon_draw(app, UI_SEARCH, in,
                     open    ? g_theme.accent
                     : hover ? g_theme.text
                             : g_theme.dim);
        app_hint(app, a->find_button, "agent-find");
    }
    f32 right_edge = a->find_button.x;
    RectF room = {area.x, area.y, right_edge - area.x, head_h};
    a->strip = room;
    gfx_clip(r, &room);
    f32 tx = area.x, close_w = px(app, 18), tpad = px(app, 10);
    f32 base = area.y + roundf((head_h - um.line_height) * 0.5f) + um.baseline;
    // As wide as its title, but all of them fit: they narrow as there are more,
    // down to a least width. Past that the strip starts late enough for the
    // thread shown to be in it.
    f32 fair = MAX(floorf(room.w / (f32)a->slots.len), px(app, 60));
    a->first_tab = 0;
    f32 used = 0;
    for (u32 k = a->current + 1; k-- > 0;) {
        used += agent_tab_width(app, k, fair, tpad, close_w);
        if (used > room.w && k < a->current) break;
        a->first_tab = k;
    }
    array_clear(&a->slot_tabs);
    for (u32 k = a->first_tab; k < a->slots.len; k++) {
        char label[120];
        agent_tab_label(a, k, label, sizeof label);
        Slot s = agent_slot_at(a, k);
        f32 w = agent_tab_width(app, k, fair, tpad, close_w);
        RectF b = {tx, area.y, w, head_h};
        array_push(&a->slot_tabs, b);
        // Its title in full and where it works, under the pointer.
        if (ui_hot(app, b) && !a->tab_moving) {
            char title[96];
            agent_slot_title(&s, title, sizeof title);
            int n = snprintf(tip, sizeof tip, "%s \xc2\xb7 ", title);
            if (n > 0 && (usize)n < sizeof tip)
                agent_where_text(app, &s.meta, tip + n, sizeof tip - (usize)n);
            tip_at = b;
            tip_below = true;
        }
        bool now = k == a->current;
        if (now) {
            gfx_rect(r, b, g_theme.tab_active);
            if (app->win->focus == FOCUS_AGENT)
                gfx_rect(r, (RectF){b.x, b.y, b.w, MAX(2, px(app, 2))}, g_theme.accent);
        }
        AgentActivity doing = agent_slot_activity(&s);
        Color c = doing == AGENT_ASKING ? g_theme.warn : now ? g_theme.text : g_theme.dim;
        f32 text_r = b.x + b.w - close_w - px(app, 4);
        gfx_clip(r, &(RectF){b.x, b.y, MIN(text_r, room.x + room.w) - b.x, b.h});
        f32 mark_w = agent_tab_mark_width(app, a, k), mark_cx = b.x + tpad + px(app, 6),
            mark_cy = area.y + head_h * 0.5f;
        if (doing == AGENT_ASKING)
            agent_draw_asking(app, mark_cx, mark_cy, px(app, 13),
                              now ? g_theme.tab_active : g_theme.tab_inactive);
        else if (doing == AGENT_WORKING)
            agent_draw_spinner(app, mark_cx, mark_cy, px(app, 5), g_theme.accent);
        else if (agent_slot_state(&s) == THREAD_DONE || agent_slot_state(&s) == THREAD_FAILED)
            agent_draw_unseen(app, mark_cx, mark_cy, px(app, 7),
                              agent_slot_state(&s) == THREAD_FAILED ? g_theme.bad : g_theme.accent);
        draw_text(r, app->win->ui_fonts, str_from_cstr(label), b.x + tpad + mark_w, base, c, b.x,
                  text_r);
        gfx_clip(r, &room);
        // The cross that closes it.
        f32 cx = roundf(b.x + b.w - close_w * 0.5f - px(app, 4)),
            cy = roundf(area.y + head_h * 0.5f);
        // A square behind it under the pointer, as on an editor's tab.
        f32 side = MIN(close_w, head_h - px(app, 8));
        RectF shut = {roundf(cx - side * 0.5f), roundf(cy - side * 0.5f), side, side};
        bool over_shut = ui_hot(app, shut);
        if (over_shut)
            gfx_rect_styled(r, shut, color_alpha(g_theme.dim, 0.2f), px(app, UI_RADIUS), 0,
                            g_theme.dim);
        draw_cross(r, cx, cy, px(app, 3.5f), hair, over_shut ? g_theme.text : g_theme.dim);
        gfx_rect(r, (RectF){b.x + b.w - hair, b.y, hair, b.h}, g_theme.gutter_line);
        tx += w;
        if (tx > room.x + room.w) break;
    }
    gfx_clip(r, NULL);
    gfx_rect(r, (RectF){area.x, area.y + head_h - hair, area.w, hair}, g_theme.gutter_line);
    // Where the tab dragged would go, when that is another place.
    u32 drop_before;
    if (agent_tab_drop_before(a, a->tab_x, a->tab_y, &drop_before) && drop_before != a->current &&
        drop_before != a->current + 1) {
        u32 i = drop_before - a->first_tab;
        f32 at = i < a->slot_tabs.len ? a->slot_tabs.items[i].x
                                      : a->slot_tabs.items[i - 1].x + a->slot_tabs.items[i - 1].w;
        gfx_rect(r, (RectF){at - px(app, 1), area.y, MAX(2, px(app, 2)), head_h}, g_theme.accent);
    }
    const char *busy_installing = agent_installing(a);

    // Bottom: one frame with the field and, under the text, a row of
    // controls without frames: the agent's other choices at the left, its mode
    // and the model at the right. They go onto more rows when they do not fit.
    u32 option_count = 0;
    const AcpOption *opts = a->chosen >= 0 && a->acp ? acp_options(a->acp, &option_count) : NULL;
    const AcpModels *models = a->chosen >= 0 && a->acp ? acp_models(a->acp) : NULL;
    option_count = MIN(option_count, ACP_MAX_OPTIONS);
    a->option_shown = 0;
    a->model_button = (RectF){0};
    char labels[ACP_MAX_OPTIONS + 8][200];
    f32 widths[ACP_MAX_OPTIONS + 8], xs[ACP_MAX_OPTIONS + 8];
    u32 rowof[ACP_MAX_OPTIONS + 8];
    bool right[ACP_MAX_OPTIONS + 8];
    int icons[ACP_MAX_OPTIONS + 8]; // a UiIcon for an on/off control that has one, else -1
    u32 count = 0;
    for (; count < option_count; count++) {
        const AcpOption *o = &opts[count];
        const char *now = o->choices.current >= 0 ? o->choices.items[o->choices.current].name : "?";
        right[count] = !strcmp(o->category, "mode");
        icons[count] = agent_toggle_on(o) >= 0 ? agent_toggle_icon(o->id, o->name) : -1;
        // A toggle shows its name alone, lit when it is on.
        if (right[count])
            snprintf(labels[count], sizeof labels[count], "%s", now);
        else if (agent_toggle_on(o) >= 0)
            snprintf(labels[count], sizeof labels[count], "%s", o->name);
        else
            snprintf(labels[count], sizeof labels[count], "%s: %s", o->name, now);
    }
    // The model: the agent's, or Wye's own.
    const char *model = NULL;
    if (models && models->current >= 0 && (u32)models->current < models->count)
        model = models->items[models->current].name;
    else if (a->chosen < 0)
        model = a->config.model[0] ? a->config.model : "Select a model";
    u32 model_index = count;
    if (model) {
        snprintf(labels[count], sizeof labels[count], "%s", model);
        right[count++] = true;
    }
    // Where the thread works: the branch, lit in a worktree, and the folder in its tip.
    char where_branch[160];
    const char *where_folder;
    WhereKind where =
        agent_thread_where(app, &a->meta, where_branch, sizeof where_branch, &where_folder);
    u32 where_index = UINT32_MAX;
    a->where_button = (RectF){0};
    a->where_label[0] = 0;
    if (where_branch[0] || where != WHERE_PROJECT) {
        where_index = count;
        snprintf(labels[count], sizeof labels[count], "%s",
                 where_branch[0] ? where_branch : "worktree");
        snprintf(a->where_label, sizeof a->where_label, "%s", labels[count]);
        right[count++] = true;
    }
    // Wye's own permission mode for the thread: what its agent may run.
    u32 mode_index = count;
    snprintf(labels[count], sizeof labels[count], "%s", agent_mode_label(app, &a->meta));
    right[count++] = true;
    a->mode_button = (RectF){0};
    // A file to agent_send with the message, with @.
    u32 attach_index = count;
    snprintf(labels[count], sizeof labels[count], "@");
    right[count++] = false;
    a->attach_button = (RectF){0};
    // Follow: the editors go where the agent works. Lit while they do.
    u32 follow_index = count;
    snprintf(labels[count], sizeof labels[count], "Follow");
    icons[count] = agent_toggle_icon("follow", "Follow");
    right[count++] = false;
    a->follow_button = (RectF){0};
    // What is talked to: Claude Agent, another agent, or Wye's own models.
    u32 chooser_index = count;
    snprintf(labels[count], sizeof labels[count], "%s%s%s",
             a->chosen < 0 ? "Wye Agent" : agent_name(a), busy_installing ? " \xc2\xb7 " : "",
             busy_installing ? busy_installing : "");
    right[count++] = false;
    a->chooser = (RectF){0};
    // A thread about a review asks for a review, or for the change explained, in one click.
    u32 review_index = UINT32_MAX, explain_index = UINT32_MAX;
    a->ask_review = a->ask_explain = (RectF){0};
    if (a->meta.review[0]) {
        review_index = count;
        snprintf(labels[count], sizeof labels[count], "Review");
        right[count++] = false;
        explain_index = count;
        snprintf(labels[count], sizeof labels[count], "Explain");
        right[count++] = false;
    }
    f32 inner_l = a_box_left(area, pad, app);
    f32 avail = MAX(area.w - 2 * pad - px(app, 8), px(app, 20)), sep = px(app, 2);
    // The left ones first, then the right ones; each row as full as it can be, and
    // the right ones pushed to the end of their row.
    u32 order[ACP_MAX_OPTIONS + 8], n = 0, rows = 1;
    order[n++] = attach_index;
    order[n++] = chooser_index;
    if (review_index != UINT32_MAX) order[n++] = review_index;
    if (explain_index != UINT32_MAX) order[n++] = explain_index;
    for (u32 i = 0; i < count; i++)
        if (!right[i] && i != attach_index && i != chooser_index && i != review_index &&
            i != explain_index)
            order[n++] = i;
    for (u32 i = 0; i < count; i++)
        if (right[i]) order[n++] = i;
    f32 lx = 0;
    for (u32 k = 0; k < count; k++) {
        u32 i = order[k];
        bool menu = (right[i] && i != where_index) || i == chooser_index;
        bool icon = i < option_count || i == follow_index ? icons[i] >= 0 : false;
        widths[i] = icon ? icon_button_width(app) : MIN(flat_width(app, labels[i], menu), avail);
        if (lx > 0 && lx + widths[i] > avail) {
            rows++;
            lx = 0;
        }
        xs[i] = lx;
        rowof[i] = rows - 1;
        lx += widths[i] + sep;
    }
    for (u32 row = 0; row < rows; row++) {
        f32 end = 0, shift;
        for (u32 i = 0; i < count; i++)
            if (rowof[i] == row) end = MAX(end, xs[i] + widths[i]);
        shift = avail - end;
        for (u32 i = 0; i < count; i++)
            if (rowof[i] == row && right[i]) xs[i] += shift;
    }
    f32 bar_h = count ? rows * small_h : 0;
    f32 text_h = field_height(app, area);
    // What goes with the message, as chips over the text: the file's name and a
    // cross that takes it out. They go onto more rows when they do not fit.
    f32 chip_h = small_h, chip_gap = px(app, 4), cross = px(app, 16);
    f32 chips_h = 0, cx0 = 0;
    u32 chip_rows = 0;
    for (usize i = 0; i < a->attached.len; i++) {
        Attachment *at = &a->attached.items[i];
        const char *slash = strrchr(at->name, '/');
        f32 icon_w = app->settings.file_icons ? file_icon_width(app) : 0;
        f32 w = MIN(
            px(app, 8) + icon_w +
                ceilf(text_width(app->win->ui_fonts, str_from_cstr(slash ? slash + 1 : at->name))) +
                px(app, 4) + cross,
            avail);
        if (!chip_rows || (cx0 > 0 && cx0 + w > avail)) {
            chip_rows++;
            cx0 = 0;
        }
        at->chip = (RectF){cx0, (f32)(chip_rows - 1) * (chip_h + chip_gap), w, chip_h};
        cx0 += w + chip_gap;
    }
    if (chip_rows) chips_h = chip_rows * (chip_h + chip_gap) + px(app, 2);
    f32 box_h = chips_h + text_h + bar_h + px(app, 6);
    a->box = (RectF){area.x + pad, area.y + area.h - pad - box_h, area.w - 2 * pad, box_h};
    gfx_rect_styled(r, a->box, g_theme.background, px(app, UI_RADIUS_CARD), ui_hair(app),
                    app->win->focus == FOCUS_AGENT || a->drop_lit ? g_theme.accent
                                                                  : g_theme.panel_border);
    gfx_clip(r, &a->box);
    for (usize i = 0; i < a->attached.len; i++) {
        Attachment *at = &a->attached.items[i];
        at->chip.x += inner_l;
        at->chip.y += a->box.y + px(app, 6);
        RectF c = at->chip;
        at->close = (RectF){c.x + c.w - cross, c.y, cross, c.h};
        gfx_rect_styled(r, c, color_alpha(g_theme.accent, 0.14f), px(app, UI_RADIUS), ui_hair(app),
                        color_alpha(g_theme.accent, 0.5f));
        const char *slash = strrchr(at->name, '/');
        // The file's icon, as in the tree: an image looks like one.
        f32 icon_w = app->settings.file_icons
                         ? file_icon_draw(app, str_from_cstr(at->name), false, false,
                                          c.x + px(app, 6), c.y, c.h, g_theme.text)
                         : 0;
        draw_text(r, app->win->ui_fonts, str_from_cstr(slash ? slash + 1 : at->name),
                  c.x + px(app, 8) + icon_w,
                  c.y + roundf((c.h - um.line_height) * 0.5f) + um.baseline, g_theme.text, c.x,
                  at->close.x);
        bool hot = rect_contains(at->close, app->assist.mouse_x, app->assist.mouse_y);
        f32 mx = roundf(at->close.x + cross * 0.5f - px(app, 2)), my = roundf(c.y + c.h * 0.5f);
        f32 d = px(app, 3);
        for (int k = -3; k <= 3; k++) {
            f32 o = d * (f32)k / 3.0f;
            Color col = hot ? g_theme.text : g_theme.dim;
            gfx_rect(r, (RectF){roundf(mx + o), roundf(my + o), hair, hair}, col);
            gfx_rect(r, (RectF){roundf(mx + o), roundf(my - o), hair, hair}, col);
        }
    }
    gfx_clip(r, NULL);
    f32 bar_y = a->box.y + chips_h + text_h + px(app, 2);
    gfx_clip(r, &a->box);
    for (u32 i = 0; i < count; i++) {
        RectF b = {inner_l + xs[i], bar_y + rowof[i] * small_h, widths[i], small_h};
        if (model && i == model_index) {
            a->model_button = b;
            flat_button(app, b, labels[i], g_theme.text, true);
        } else if (i == where_index) {
            a->where_button = b;
            flat_button(app, b, labels[i], where == WHERE_PROJECT ? g_theme.dim : g_theme.accent,
                        false);
            if (rect_contains(b, app->assist.mouse_x, app->assist.mouse_y)) {
                tip_at = b;
                agent_where_text(app, &a->meta, tip, sizeof tip);
            }
        } else if (i == mode_index) {
            a->mode_button = b;
            flat_button(app, b, labels[i],
                        agent_thread_mode(app, &a->meta) == TOOL_MODE_PLAN ? g_theme.accent
                                                                           : g_theme.dim,
                        true);
        } else if (i == attach_index) {
            a->attach_button = b;
            flat_button(app, b, labels[i], g_theme.dim, false);
        } else if (i == follow_index) {
            a->follow_button = b;
            icon_button(app, b, (UiIcon)icons[i], a->following);
            if (rect_contains(b, app->assist.mouse_x, app->assist.mouse_y)) {
                tip_at = b;
                snprintf(tip, sizeof tip, "Follow the agent: %s", a->following ? "on" : "off");
            }
        } else if (i == chooser_index) {
            a->chooser = b;
            flat_button(app, b, labels[i], g_theme.text, true);
        } else if (i == review_index || i == explain_index) {
            *(i == review_index ? &a->ask_review : &a->ask_explain) = b;
            flat_button(app, b, labels[i], g_theme.accent, false);
        } else {
            a->option_buttons[i] = b;
            bool lit = agent_toggle_on(&opts[i]) >= 0 &&
                       opts[i].choices.current == agent_toggle_on(&opts[i]);
            if (icons[i] >= 0) {
                icon_button(app, b, (UiIcon)icons[i], lit);
                if (rect_contains(b, app->assist.mouse_x, app->assist.mouse_y)) {
                    tip_at = b;
                    snprintf(tip, sizeof tip, "%s: %s", opts[i].name, lit ? "on" : "off");
                }
            } else {
                flat_button(app, b, labels[i], lit ? g_theme.accent : g_theme.dim, right[i]);
            }
        }
    }
    gfx_clip(r, NULL);
    a->option_shown = option_count;
    app_hint(app, a->model_button, "agent-choose-model");
    app_hint(app, a->mode_button, "agent-permission-mode");
    app_hint(app, a->where_button, "agent-open-worktree");
    app_hint(app, a->attach_button, "agent-add-file");
    app_hint(app, a->follow_button, "agent-follow");
    app_hint(app, a->ask_review, "review-agent-review");
    app_hint(app, a->ask_explain, "review-agent-explain");
    app_hint(app, a->stop_button, "agent-stop");
    app_hint(app, a->send_button, "agent-send");

    // Over the frame: the tokens, what goes with the message, the changes to review.
    f32 y = a->box.y - gap;
    char usage[200];
    agent_usage_text(a, usage, sizeof usage);
    if (usage[0]) {
        y -= lh;
        f32 w = text_width(app->win->ui_fonts, str_from_cstr(usage));
        draw_text(r, app->win->ui_fonts, str_from_cstr(usage),
                  MAX(area.x + area.w - pad - w, area.x + pad),
                  ui_text_base(app->win->ui_fonts, y, lh), g_theme.dim, area.x,
                  area.x + area.w - pad);
        y -= gap;
    }
    // Over it, the project's rules file that Wye Agent follows, the person's own default rules,
    // and the profile when it is not the one that offers every tool.
    const char *rules =
        a->chosen < 0 ? agent_rules_shown(app, a->meta.root[0] ? a->meta.root : app->root) : "";
    u32 own = a->chosen < 0 ? agent_default_rule_count(app) : 0;
    const char *profile = a->chosen < 0 ? agent_profile_label(app) : "";
    if (rules[0] || own || profile[0]) {
        y -= lh;
        char label[200], mine[48] = "", part[96] = "";
        if (own) snprintf(mine, sizeof mine, "%s%u of yours", rules[0] ? " + " : "", own);
        if (rules[0] || own) snprintf(part, sizeof part, "Rules: %s%s", rules, mine);
        snprintf(label, sizeof label, "%s%s%s", part, part[0] && profile[0] ? " \xc2\xb7 " : "",
                 profile);
        draw_text(r, app->win->ui_fonts, str_from_cstr(label), area.x + pad,
                  ui_text_base(app->win->ui_fonts, y, lh), g_theme.dim, area.x,
                  area.x + area.w - pad);
        y -= gap;
    }
    // A message being edited says so over the field, as the queue does.
    {
        u32 note;
        if (agent_editing_note(a, &note)) {
            y -= lh;
            draw_text(r, app->win->ui_fonts,
                      S("Editing \xc2\xb7 Enter resends \xc2\xb7 Esc cancels"), area.x + pad,
                      ui_text_base(app->win->ui_fonts, y, lh), g_theme.accent, area.x,
                      area.x + area.w - pad);
            y -= gap;
        }
    }
    // The messages agent_waiting for the turn to end, the first to go at the top.
    a->queue_shown = 0;
    const MessageQueue *queue = agent_waiting(a);
    if (queue && queue->items.len) {
        u32 total = (u32)queue->items.len, shown = MIN(total, QUEUE_SHOWN);
        f32 side = small_h, left = area.x + pad, width = area.w - 2 * pad;
        y -= shown * small_h;
        for (u32 i = 0; i < shown; i++) {
            const Queued *q = &queue->items.items[i];
            RectF row = {left, y + (f32)i * small_h, width, small_h};
            a->queue_rows[i] = row;
            a->queue_close[i] = (RectF){row.x + row.w - side, row.y, side, side};
            a->queue_now[i] = (RectF){row.x + row.w - 2 * side, row.y, side, side};
            bool over = rect_contains(row, app->assist.mouse_x, app->assist.mouse_y);
            gfx_rect_styled(r, row, over ? g_theme.line_highlight : g_theme.background,
                            px(app, UI_RADIUS), 0, g_theme.background);
            // Its first line; what does not fit is cut by the buttons.
            Str text = q->shown.len ? q->shown : S("(images)");
            usize len = 0;
            while (len < text.len && text.ptr[len] != '\n') len++;
            char label[16];
            snprintf(label, sizeof label, "%u", i + 1);
            f32 ty = row.y + roundf((small_h - um.line_height) * 0.5f) + um.baseline;
            draw_text(r, app->win->ui_fonts, str_from_cstr(label), row.x + px(app, 6), ty,
                      g_theme.dim, row.x, row.x + px(app, 24));
            draw_text(r, app->win->ui_fonts, str_sub(text, 0, len), row.x + px(app, 24), ty,
                      g_theme.text, row.x, a->queue_now[i].x - px(app, 4));
            // An arrow pointing up sends it now, a cross takes it out.
            bool hot_now = rect_contains(a->queue_now[i], app->assist.mouse_x, app->assist.mouse_y);
            bool hot_close =
                rect_contains(a->queue_close[i], app->assist.mouse_x, app->assist.mouse_y);
            f32 d = px(app, 3), my = roundf(row.y + small_h * 0.5f);
            f32 ax = roundf(a->queue_now[i].x + side * 0.5f);
            f32 mx = roundf(a->queue_close[i].x + side * 0.5f);
            Color now_color = hot_now ? g_theme.accent : g_theme.dim;
            Color close_color = hot_close ? g_theme.text : g_theme.dim;
            gfx_rect(r, (RectF){ax, my - d, hair, 2 * d + hair}, now_color);
            for (int k = -3; k <= 3; k++) {
                f32 o = d * (f32)k / 3.0f;
                gfx_rect(r, (RectF){roundf(ax + o), roundf(my - d + fabsf(o)), hair, hair},
                         now_color);
                gfx_rect(r, (RectF){roundf(mx + o), roundf(my + o), hair, hair}, close_color);
                gfx_rect(r, (RectF){roundf(mx + o), roundf(my - o), hair, hair}, close_color);
            }
        }
        a->queue_shown = shown;
        y -= lh;
        // Short: the panel is often narrow. Held is the state that needs saying.
        char label[160];
        char more[40] = "";
        if (total > shown) snprintf(more, sizeof more, " (%u shown)", shown);
        snprintf(label, sizeof label, "Queued: %u%s%s", total, more,
                 queue->held ? " \xc2\xb7 held, Enter sends" : "");
        draw_text(r, app->win->ui_fonts, str_from_cstr(label), area.x + pad,
                  ui_text_base(app->win->ui_fonts, y, lh), queue->held ? g_theme.warn : g_theme.dim,
                  area.x, area.x + area.w - pad);
        y -= gap;
    }
    a->review = a->accept_all = a->reject_all = (RectF){0};
    if (a->changes.len) {
        f32 w = roundf((area.w - 2 * pad - gap) / 2);
        y -= bh;
        a->accept_all = (RectF){area.x + pad, y, w, bh};
        a->reject_all = (RectF){area.x + pad + w + gap, y, w, bh};
        y -= bh + gap;
        a->review = (RectF){area.x + pad, y, area.w - 2 * pad, bh};
        button(app, a->review, "Review Changes", true);
        button(app, a->accept_all, "Accept All", false);
        button(app, a->reject_all, "Reject All", false);
        y -= lh + px(app, 2);
        u32 deleted = 0, agent_renamed = 0;
        for (usize i = 0; i < a->changes.len; i++) {
            deleted += a->changes.items[i].deleting;
            agent_renamed += a->changes.items[i].to != NULL;
        }
        // Short: the panel is often narrow.
        char label[120], gone[24] = "", moved[24] = "";
        if (deleted) snprintf(gone, sizeof gone, ", %u deleted", deleted);
        if (agent_renamed) snprintf(moved, sizeof moved, ", %u renamed", agent_renamed);
        if (deleted || agent_renamed)
            snprintf(label, sizeof label, "Proposed: %u file%s%s%s", (u32)a->changes.len,
                     a->changes.len == 1 ? "" : "s", gone, moved);
        else
            snprintf(label, sizeof label, "Proposed changes in %u file%s", (u32)a->changes.len,
                     a->changes.len == 1 ? "" : "s");
        draw_text(r, app->win->ui_fonts, str_from_cstr(label), area.x + pad,
                  ui_text_base(app->win->ui_fonts, y, lh), g_theme.warn, area.x,
                  area.x + area.w - pad);
        y -= gap;
    }
    f32 list_top = area.y + head_h + gap;
    // The find bar, while it is on the conversation, stands above it and hides none of it.
    a->find_area = (RectF){0};
    if (app->win->find.open && app->win->find.agent) {
        a->find_area =
            (RectF){area.x + pad, list_top, area.w - 2 * pad, app_find_bar_height(app, false)};
        list_top += a->find_area.h + gap;
    }
    a->list = (RectF){area.x, list_top, area.w, MAX(y - list_top, 0)};

    // The conversation.
    u32 cols = (u32)MAX((a->list.w - 2 * pad) / MAX(m.space_width, 1), 8);
    agent_layout_rows(app, cols);
    f64 max = MAX((f64)a->rows.len * lh + px(app, 4) - a->list.h, 0);
    if (a->follow || a->scroll >= max) {
        a->scroll = max;
        a->follow = true;
    }
    a->scroll = CLAMP(a->scroll, 0, max);
    find_update(a);
    show_asked(a, lh, max);
    a->rows_x = area.x + pad;
    a->rows_indent = m.space_width * 3;
    a->user_indent = px(app, 4);
    a->row_h = lh;
    u32 edited = 0;
    bool editing = agent_editing_note(a, &edited);
    bool editable = a->chosen < 0 && a->thread;
    if (a->selected && a->sel_of != agent_transcript(a)) a->selected = a->selecting = false;
    TranscriptPoint lo = a->sel_anchor, hi = a->sel_head;
    if (hi.note < lo.note || (hi.note == lo.note && hi.offset < lo.offset)) {
        lo = a->sel_head;
        hi = a->sel_anchor;
    }
    gfx_clip(r, &a->list);
    ArenaMark scratch = scratch_begin(NULL);
    // The person's messages in frames of the editor's color; the
    // agent's answers stay on the panel. A frame lights up under the pointer
    // when its message can be edited, and stays lit while it is.
    a->boxes_shown = 0;
    a->stamps_shown = 0;
    a->code_blocks_shown = 0;
    a->pictures_shown = 0;
    a->cards_shown = 0;
    a->pins_shown = 0;
    a->find_rect = (RectF){0};
    a->edit_button = (RectF){0};
    a->undo_button = (RectF){0};
    a->pin_button = (RectF){0};
    f32 mx = app->assist.mouse_x, my = app->assist.mouse_y;
    const Transcript *talk = agent_transcript(a);
    TranscriptPoint pointed;
    u32 pointed_note = point_at(app, mx, my, false, &pointed) ? pointed.note : NO_NOTE;
    for (usize i = 0; i < a->rows.len; i++) {
        const Row *row = &a->rows.items[i];
        if (row->kind != NOTE_USER || !row->first || row->blank) continue;
        usize last = i;
        while (last + 1 < a->rows.len && a->rows.items[last + 1].note == row->note) last++;
        f32 vpad = roundf(MIN(px(app, 6), lh * 0.4f));
        f32 top = a->list.y + (f32)i * lh - (f32)floor(a->scroll) - vpad;
        f32 bottom = a->list.y + (f32)(last + 1) * lh - (f32)floor(a->scroll) + vpad;
        i = last;
        if (bottom < a->list.y || top > a->list.y + a->list.h) continue;
        RectF frame = {area.x + pad - px(app, 6), top, area.w - 2 * pad + px(app, 12),
                       bottom - top};
        bool over = rect_contains(a->list, mx, my) && rect_contains(frame, mx, my);
        bool this_edited = editing && row->note == edited;
        Color border = this_edited                    ? g_theme.accent
                       : over && editable && !editing ? color_alpha(g_theme.accent, 0.6f)
                                                      : g_theme.panel_border;
        gfx_rect_styled(r, frame, g_theme.background, px(app, UI_RADIUS_CARD),
                        this_edited ? MAX(2, px(app, 2)) : hair, border);
        // When it was sent, on the blank row above the frame, at its left; after it, the
        // message's pin.
        const Note *sent_note =
            talk && row->note < talk->notes.len ? &talk->notes.items[row->note] : NULL;
        i64 sent = sent_note ? sent_note->at : 0;
        f32 pin_x = frame.x + px(app, 6);
        if (sent > 0 && a->stamps_shown < STAMPS_SHOWN) {
            u32 k = a->stamps_shown;
            char *label = a->stamp_text[k];
            agent_clock_text(sent, false, label, sizeof a->stamp_text[k]);
            f32 w = text_width(app->win->ui_fonts, str_from_cstr(label));
            RectF at = {frame.x + px(app, 6), frame.y - lh, w, lh};
            if (rect_contains(a->list, mx, my) && rect_contains(at, mx, my)) {
                agent_full_time(sent, label, sizeof a->stamp_text[k]);
                at.w = text_width(app->win->ui_fonts, str_from_cstr(label));
            }
            draw_text(r, app->win->ui_fonts, str_from_cstr(label), at.x,
                      at.y + roundf((lh - um.line_height) * 0.5f) + um.baseline, g_theme.dim,
                      area.x, area.x + area.w);
            a->stamps[a->stamps_shown++] = at;
            pin_x = at.x + at.w + px(app, 6);
        }
        if (sent_note) pin_draw(app, pin_x, frame.y - lh, lh, sent_note, row->note, over);
        if (a->boxes_shown < BOXES_SHOWN) {
            a->boxes[a->boxes_shown] = frame;
            a->box_notes[a->boxes_shown++] = row->note;
        }
        if (over && editable && !this_edited) {
            // Over the top edge at the right: the controls of a message.
            const char *label = "Edit";
            f32 bw = flat_width(app, label, false), bh2 = lh;
            RectF b = {frame.x + frame.w - bw - px(app, 8), MAX(frame.y - bh2 * 0.5f, a->list.y),
                       bw, bh2};
            gfx_rect_styled(r, b, g_theme.background, px(app, UI_RADIUS), hair,
                            g_theme.panel_border);
            flat_button(app, b, label, g_theme.text, false);
            a->edit_button = b;
            a->edit_note = row->note;
        }
    }
    usize span = 0; // the first part of a match not above the row being drawn
    for (usize i = 0; i < a->rows.len; i++) {
        const Row *row = &a->rows.items[i];
        f32 ry = a->list.y + (f32)i * lh - (f32)floor(a->scroll);
        if (row->blank || ry + lh < a->list.y || ry > a->list.y + a->list.h) continue;
        // An answer has its pin on the blank row above it, at the left.
        if (row->first && row->kind == NOTE_ASSISTANT && talk && row->note < talk->notes.len)
            pin_draw(app, area.x + pad, ry - lh, lh, &talk->notes.items[row->note], row->note,
                     row->note == pointed_note);
        // The Edit button sits on the frame's first row.
        if (a->edit_button.w > 0 && ry < a->edit_button.y + a->edit_button.h &&
            ry + lh > a->edit_button.y && row->note == a->edit_note) {
            RectF left = {a->list.x, a->list.y, a->edit_button.x - a->list.x, a->list.h};
            gfx_clip(r, &left);
        }
        f32 x = area.x + pad;
        Color color = g_theme.text;
        u32 style = 0;
        i32 stamp = -1; // a mark of time: what it says, in a->stamp_text
        switch (row->kind) {
        case NOTE_USER:
            x += a->user_indent;
            break;
        case NOTE_THOUGHT:
            color = g_theme.dim;
            style = FONT_ITALIC;
            break;
        case NOTE_TOOL: {
            if (row->first) {
                UiIcon icon = row->status == NOTE_FAILED ? UI_ERROR
                              : row->status == NOTE_DONE ? UI_CHECK
                                                         : UI_BOLT;
                Color c = row->status == NOTE_FAILED ? g_theme.bad
                          : row->status == NOTE_DONE ? g_theme.good
                                                     : g_theme.warn;
                ui_icon_draw(app, icon, (RectF){x, ry, lh, lh}, c);
            }
            x += m.space_width * 3;
            color = g_theme.dim;
            break;
        }
        case NOTE_ERROR:
            color = g_theme.bad;
            break;
        case NOTE_INFO:
        case ROW_HINT:
            color = g_theme.dim;
            if (row->change) {
                // Between two rules, as a break in the conversation.
                f32 w = 0, air = px(app, 10), cy = roundf(ry + lh * 0.5f);
                f32 from = x, to = area.x + area.w - pad;
                x = change_left(app, row, &w);
                if (x - air > from)
                    gfx_rect(r, (RectF){from, cy, x - air - from, hair}, g_theme.panel_border);
                if (to > x + w + air)
                    gfx_rect(r, (RectF){x + w + air, cy, to - x - w - air, hair},
                             g_theme.panel_border);
                if (change_undoable(a, row)) {
                    f32 bw = flat_width(app, "Undo", false);
                    a->undo_button = (RectF){x + w - bw, ry, bw, lh};
                    flat_button(app, a->undo_button, "Undo", g_theme.accent, false);
                }
            }
            break;
        case ROW_DAY:
        case ROW_TURN: {
            // A day or a pause between two rules, in the middle; the end of a turn at the
            // right. Under the pointer, either says all of the date.
            u32 k = a->stamps_shown;
            if (k >= STAMPS_SHOWN) break;
            char *label = a->stamp_text[k];
            snprintf(label, sizeof a->stamp_text[k], "%.*s", STR_ARG(row->text));
            f32 w = text_width(app->win->fonts, str_from_cstr(label));
            f32 to = area.x + area.w - pad;
            RectF at = row->kind == ROW_DAY ? (RectF){roundf(x + (to - x - w) * 0.5f), ry, w, lh}
                                            : (RectF){to - w, ry, w, lh};
            if (rect_contains(a->list, mx, my) && rect_contains(at, mx, my)) {
                char full[80];
                agent_full_time(row->when, full, sizeof full);
                if (row->kind == ROW_TURN) {
                    char length[32];
                    when_length(row->when - row->since, length, sizeof length);
                    snprintf(label, sizeof a->stamp_text[k], "%s \xc2\xb7 %s", full, length);
                } else {
                    snprintf(label, sizeof a->stamp_text[k], "%s", full);
                }
                f32 wide = text_width(app->win->fonts, str_from_cstr(label));
                at.x = row->kind == ROW_DAY ? roundf(x + (to - x - wide) * 0.5f) : to - wide;
                at.w = wide;
            }
            if (row->kind == ROW_DAY) {
                f32 air = px(app, 10), cy = roundf(ry + lh * 0.5f);
                if (at.x - air > x)
                    gfx_rect(r, (RectF){x, cy, at.x - air - x, hair}, g_theme.panel_border);
                if (to > at.x + at.w + air)
                    gfx_rect(r, (RectF){at.x + at.w + air, cy, to - at.x - at.w - air, hair},
                             g_theme.panel_border);
            }
            stamp = (i32)k;
            a->stamps[a->stamps_shown++] = at;
            x = at.x;
            color = g_theme.dim;
            break;
        }
        case ROW_BUSY: {
            // The same marks as the thread's tab, and what is awaited.
            Slot now = agent_live(a);
            f32 cy = ry + lh * 0.5f;
            if (agent_slot_activity(&now) == AGENT_ASKING) {
                agent_draw_asking(app, x + lh * 0.5f, cy, px(app, 13), g_theme.background);
                color = g_theme.warn;
            } else {
                agent_draw_spinner(app, x + lh * 0.5f, cy, px(app, 5), g_theme.accent);
                color = g_theme.dim;
            }
            x += lh + px(app, 4);
            break;
        }
        default:
            break;
        }
        // While a message is edited, what would go with it is in the background.
        if (editing && row->note != NO_NOTE && row->note > edited) color = g_theme.dim;
        // Tabs have no width of their own here.
        Str shown = row->text;
        if (stamp >= 0) shown = str_from_cstr(a->stamp_text[stamp]);
        if (row->kind == ROW_BUSY) {
            Slot now = agent_live(a);
            shown = agent_slot_activity(&now) == AGENT_ASKING ? S("Waiting for your answer")
                                                              : S("Working");
        }
        char *line = str_cstr(scratch.arena, shown);
        for (char *c = line; *c; c++)
            if (*c == '\t') *c = ' ';
        f32 row_right = area.x + area.w - px(app, 4);
        if (row->image) {
            rich_image(app, row, x, ry);
            gfx_clip(r, &a->list);
            continue;
        }
        if (row->card) {
            rich_card(app, row, x, ry, row_right);
            gfx_clip(r, &a->list);
            continue;
        }
        if (row->rich) rich_back(app, row, (Str){line, shown.len}, x, ry, row_right);
        // The code blocks on screen: rows of one block share its text.
        if (row->rich && row->md_kind == MDC_CODE && row->code.ptr) {
            u32 *shown_blocks = &a->code_blocks_shown, k = *shown_blocks;
            if (k && a->code_blocks[k - 1].code.ptr == row->code.ptr) {
                a->code_blocks[k - 1].rect.h = ry + lh - a->code_blocks[k - 1].rect.y;
            } else if (k < CODE_BLOCKS_SHOWN) {
                f32 bx = x - px(app, 4);
                a->code_blocks[k].rect = (RectF){bx, ry, row_right - bx, lh};
                a->code_blocks[k].code = row->code;
                (*shown_blocks)++;
            }
        }
        if (a->selected && row->note != NO_NOTE && row->note >= lo.note && row->note <= hi.note) {
            u32 start = row->offset, end = row->offset + (u32)row->text.len;
            u32 s0 = row->note == lo.note ? MAX(lo.offset, start) : start;
            u32 s1 = row->note == hi.note ? MIN(hi.offset, end) : end;
            // A selection that goes on past the row takes its line break too: a little more.
            bool more = hi.note > row->note || hi.offset > end;
            if (s0 <= end && s1 >= s0 && (s1 > s0 || more)) {
                f32 xa = x + text_width(app->win->fonts, (Str){line, s0 - start});
                f32 xb = x + text_width(app->win->fonts, (Str){line, s1 - start}) +
                         (more ? m.space_width : 0);
                gfx_rect(r, (RectF){xa, ry, xb - xa, lh}, g_theme.selection);
            }
        }
        // The matches of the find bar, the one chosen in its own color.
        while (span < a->find_spans.len && a->find_spans.items[span].row < i) span++;
        for (usize k = span; k < a->find_spans.len && a->find_spans.items[k].row == i; k++) {
            ShownSpan s = a->find_spans.items[k];
            bool chosen = (i32)s.match == a->find_hit;
            f32 xa = x + text_width(app->win->fonts, (Str){line, MIN(s.start, shown.len)});
            f32 xb = x + text_width(app->win->fonts, (Str){line, MIN(s.end, shown.len)});
            RectF mark = {xa, ry, xb - xa, lh};
            gfx_rect(r, mark, chosen ? g_theme.find_current : g_theme.find_match);
            if (chosen && a->find_rect.w <= 0 && ry >= a->list.y &&
                ry + lh <= a->list.y + a->list.h)
                a->find_rect = mark;
        }
        if (row->rich)
            rich_text(app, row, (Str){line, shown.len}, x, ry, area.x, row_right, color, style);
        else
            draw_text_styled(r, app->win->fonts, str_from_cstr(line), x, ry + m.baseline, color,
                             area.x, row_right, style);
        gfx_clip(r, &a->list);
    }
    // A note of the agent's under the pointer says when it began, at the right of its first
    // row; a call that ended also how long it took.
    i32 timed = agent_timed_row_at(a, mx, my);
    if (timed >= 0 && a->stamps_shown < STAMPS_SHOWN) {
        const Note *said = &agent_transcript(a)->notes.items[a->rows.items[timed].note];
        u32 sk = a->stamps_shown;
        char *label = a->stamp_text[sk];
        agent_clock_text(said->at, true, label, sizeof a->stamp_text[sk]);
        if (said->kind == NOTE_TOOL && said->status != NOTE_RUNNING && said->until > said->at) {
            char length[32];
            when_length(said->until - said->at, length, sizeof length);
            usize len = strlen(label);
            snprintf(label + len, sizeof a->stamp_text[sk] - len, " \xc2\xb7 %s", length);
        }
        f32 w = text_width(app->win->fonts, str_from_cstr(label)), air = px(app, 8);
        f32 ry = a->list.y + (f32)timed * lh - (f32)floor(a->scroll);
        RectF at = {area.x + area.w - pad - w, ry, w, lh};
        gfx_rect(r, (RectF){at.x - air, ry, w + air + pad, lh}, g_theme.sidebar);
        draw_text(r, app->win->fonts, str_from_cstr(label), at.x, ry + m.baseline, g_theme.dim,
                  area.x, area.x + area.w);
        a->stamps[a->stamps_shown++] = at;
    }
    // The Copy button of the code block under the pointer, at its top right, over its text.
    a->code_copy = (RectF){0};
    a->code_copy_block = -1;
    int under = code_block_at(a, mx, my);
    if (under >= 0 && rect_contains(a->list, mx, my)) {
        RectF block = a->code_blocks[under].rect;
        bool copied = a->code_copied == a->code_blocks[under].code.ptr &&
                      app->now_ns < a->code_copied_ns + COPIED_NS;
        const char *label = copied ? "Copied" : "Copy";
        f32 bw = flat_width(app, label, false), top = MAX(block.y, a->list.y);
        a->code_copy = (RectF){block.x + block.w - bw - px(app, 4), top + px(app, 1), bw, lh};
        a->code_copy_block = under;
        gfx_rect_styled(r, a->code_copy, g_theme.panel, px(app, UI_RADIUS), ui_hair(app),
                        g_theme.panel_border);
        flat_button(app, a->code_copy, label, copied ? g_theme.good : g_theme.text, false);
        app_hint(app, a->code_copy, "agent-copy-code");
    }
    scrollbar_draw(app, a, a->list, a->scroll, max, 0, 0);
    scratch_end(scratch);
    gfx_clip(r, NULL);

    bool typing = app->win->focus == FOCUS_AGENT;
    RectF inner = {a->box.x + px(app, 2), a->box.y + chips_h + px(app, 4), a->box.w - px(app, 4),
                   field_height(app, area) - px(app, 4)};
    // A round button stands in the message box, at the end of its first line: Send, with an
    // arrow, while the agent is idle, and Stop, with a square, while it works. The text makes
    // room for it.
    f32 round_side = roundf(MIN(lh + px(app, 4), inner.h));
    RectF round_button = {inner.x + inner.w - round_side - px(app, 6),
                          inner.y + roundf((lh - round_side) * 0.5f) + px(app, 1), round_side,
                          round_side};
    inner.w -= round_side + px(app, 10);
    a->stop_button = is_busy ? round_button : (RectF){0};
    a->send_button = is_busy ? (RectF){0} : round_button;
    eview_update(&a->input_view, 1, m, inner, app->win->scale, app->now_ns);
    a->input_view.focused = typing;
    eview_draw(&a->input_view, r, app->win->fonts, app->win->scale, app->now_ns);
    if (is_busy) {
        RectF b = a->stop_button;
        bool hot = rect_contains(b, app->assist.mouse_x, app->assist.mouse_y);
        gfx_rect_styled(r, b, color_alpha(g_theme.bad, hot ? 0.38f : 0.2f), b.w * 0.5f,
                        ui_hair(app), color_alpha(g_theme.bad, hot ? 1.0f : 0.7f));
        f32 sq = roundf(b.w * 0.36f);
        RectF square = {roundf(b.x + (b.w - sq) * 0.5f), roundf(b.y + (b.h - sq) * 0.5f), sq, sq};
        gfx_rect_styled(r, square, g_theme.bad, px(app, UI_RADIUS_MARK), 0, g_theme.bad);
    } else {
        // Send: in the accent color once there is something to agent_send, dim until then.
        RectF b = a->send_button;
        bool ready = agent_enabled(app, "agent-send");
        bool hot = ready && rect_contains(b, app->assist.mouse_x, app->assist.mouse_y);
        Color c = ready ? g_theme.accent : g_theme.dim;
        gfx_rect_styled(r, b,
                        color_alpha(c, hot     ? 0.38f
                                       : ready ? 0.2f
                                               : 0.08f),
                        b.w * 0.5f, ui_hair(app),
                        color_alpha(c, hot     ? 1.0f
                                       : ready ? 0.7f
                                               : 0.35f));
        // An arrow pointing up: a stem under a head two strokes wide.
        f32 thick = MAX(1, roundf(px(app, 1.5f))), d = roundf(b.w * 0.2f);
        f32 cx = roundf(b.x + b.w * 0.5f), top = roundf(b.y + b.h * 0.5f - d - thick * 0.5f);
        gfx_rect(r, (RectF){cx - thick * 0.5f, top, thick, 2 * d + thick}, c);
        for (int i = -4; i <= 4; i++) {
            f32 o = d * (f32)i / 4.0f;
            gfx_rect(
                r, (RectF){roundf(cx + o - thick * 0.5f), roundf(top + fabsf(o)), thick, thick}, c);
        }
    }
    if (!buf_len(a->input_buf)) {
        gfx_clip(r, &inner);
        draw_text(r, app->win->ui_fonts, S("Message the agent \xe2\x80\x94 Enter sends"),
                  inner.x + px(app, 10), ui_text_base(app->win->ui_fonts, inner.y, m.line_height),
                  g_theme.dim, inner.x, inner.x + inner.w);
        gfx_clip(r, NULL);
    }
    // A file on its way here, from the tree or from another application.
    if (a->drop_lit) {
        RectF lit = {area.x + px(app, 3), area.y + head_h + px(app, 3), area.w - px(app, 6),
                     area.h - head_h - px(app, 6)};
        gfx_rect_styled(r, lit, color_alpha(g_theme.accent, 0.10f), px(app, UI_RADIUS_CARD),
                        MAX(2, px(app, 2)), g_theme.accent);
        Str hint = S("Drop to add to the message");
        f32 w = text_width(app->win->ui_fonts, hint);
        draw_text(r, app->win->ui_fonts, hint, MAX(lit.x + (lit.w - w) * 0.5f, lit.x + pad),
                  roundf(lit.y + lit.h * 0.4f) + um.baseline, g_theme.accent, lit.x,
                  lit.x + lit.w - pad);
    }
    // The title of a tab dragged follows the pointer.
    if (a->tab_moving) {
        char label[120];
        agent_tab_label(a, a->current, label, sizeof label);
        Str name = str_from_cstr(label);
        f32 w = ceilf(text_width(app->win->ui_fonts, name)) + 2 * px(app, UI_PAD);
        RectF box = {a->tab_x + px(app, 10), a->tab_y + px(app, 10), w,
                     um.line_height + px(app, 8)};
        Color bg = g_theme.tab_active;
        bg.a = 1;
        gfx_rect_styled(r, box, bg, px(app, UI_RADIUS), ui_hair(app), g_theme.popup_border);
        draw_text(r, app->win->ui_fonts, name, box.x + px(app, UI_PAD),
                  box.y + px(app, 4) + um.baseline, g_theme.tab_active_text, box.x, box.x + box.w);
    }
    // An icon says its name and its state, the branch where the thread works and a tab where
    // its thread works, in a small box above the control or under the tab.
    snprintf(a->tip_shown, sizeof a->tip_shown, "%s", tip);
    if (tip[0]) {
        Str text = str_from_cstr(tip);
        f32 w = MIN(ceilf(text_width(app->win->ui_fonts, text)) + px(app, 12),
                    MAX(area.w - px(app, 8), px(app, 20))),
            h = um.line_height + px(app, 6);
        f32 x = CLAMP(tip_at.x, area.x + px(app, 4), MAX(area.x + area.w - w - px(app, 4), area.x));
        f32 top = tip_below ? tip_at.y + tip_at.h + px(app, 4) : tip_at.y - h - px(app, 4);
        RectF box = {roundf(x), roundf(top), w, h};
        gfx_rect_styled(r, box, g_theme.panel, px(app, UI_RADIUS), ui_hair(app),
                        g_theme.panel_border);
        draw_text(r, app->win->ui_fonts, text, box.x + px(app, 6), box.y + px(app, 3) + um.baseline,
                  g_theme.text, box.x, box.x + box.w - px(app, 6));
    }
}

// Lights the panel up while a file is dragged over it.
void agent_drop_hover(App *app, bool over) {
    Agent *a = app->agent;
    if (!a || a->drop_lit == over) return;
    a->drop_lit = over;
    app->dirty = true;
}

static int chip_at(const Agent *a, f32 x, f32 y) {
    for (usize i = 0; i < a->attached.len; i++)
        if (rect_contains(a->attached.items[i].chip, x, y)) return (int)i;
    return -1;
}

// Shows what an attachment is of: its file, with its lines selected.
static void open_attachment(App *app, const Attachment *at) {
    FileInfo info = at->path ? os_file_info(at->path) : (FileInfo){0};
    if (!at->path) {
        app_set_status(app, "%s is not part of a file", at->name);
        return;
    }
    Tab *t = info.exists && !info.is_dir ? app_open_path(app, at->path) : NULL;
    if (!t) {
        app_set_status(app, "%s is not there any more", at->path);
        return;
    }
    app->win->focus = FOCUS_EDITOR;
    if (!at->first || t->kind != TAB_TEXT) return;
    // The lines as they are numbered now: the file may have changed since.
    const Rope *text = buf_text(editor_buffer(t->ed));
    u32 rows = rope_offset_to_point(text, rope_len(text)).row + 1;
    u32 first = MIN(at->first, rows), last = CLAMP(at->last, first, rows);
    editor_select(t->ed, rope_line_end(text, last - 1), rope_line_start(text, first - 1));
    app->dirty = true;
}

static int chip_close_at(const Agent *a, f32 x, f32 y) {
    for (usize i = 0; i < a->attached.len; i++)
        if (rect_contains(a->attached.items[i].close, x, y)) return (int)i;
    return -1;
}

// The control of a agent_waiting message under the pointer: 0 nothing, 1 the row
// (edit), 2 agent_send now, 3 take out; *index is the message.
static int queue_at(const Agent *a, f32 x, f32 y, u32 *index) {
    for (u32 i = 0; i < a->queue_shown; i++) {
        if (!rect_contains(a->queue_rows[i], x, y)) continue;
        *index = i;
        return rect_contains(a->queue_close[i], x, y) ? 3
               : rect_contains(a->queue_now[i], x, y) ? 2
                                                      : 1;
    }
    return 0;
}

static int option_at(const Agent *a, f32 x, f32 y) {
    for (u32 i = 0; i < a->option_shown; i++)
        if (rect_contains(a->option_buttons[i], x, y)) return (int)i;
    return -1;
}

// Whether the pointer went onto another of the controls without frames.
bool agent_panel_hover(App *app, f32 x, f32 y) {
    Agent *a = app->agent;
    if (!a) return false;
    u32 queued = 0;
    int part = queue_at(a, x, y, &queued);
    int box = -1, stamp = -1;
    for (u32 i = 0; i < a->boxes_shown && rect_contains(a->list, x, y); i++)
        if (rect_contains(a->boxes[i], x, y)) box = (int)i;
    for (u32 i = 0; i < a->stamps_shown && rect_contains(a->list, x, y); i++)
        if (rect_contains(a->stamps[i], x, y)) stamp = (int)i;
    i32 timed = agent_timed_row_at(a, x, y);
    // The message pointed at is offered its pin.
    TranscriptPoint pointed;
    int now = rect_contains(a->chooser, x, y)         ? 100
              : rect_contains(a->top_button, x, y)    ? 101
              : rect_contains(a->find_button, x, y)   ? 110
              : pin_at(a, x, y)                       ? 1000000 + (int)pin_at(a, x, y)
              : rect_contains(a->model_button, x, y)  ? 102
              : rect_contains(a->mode_button, x, y)   ? 103
              : rect_contains(a->where_button, x, y)  ? 109
              : rect_contains(a->edit_button, x, y)   ? 103
              : rect_contains(a->undo_button, x, y)   ? 104
              : rect_contains(a->follow_button, x, y) ? 105
              : rect_contains(a->stop_button, x, y)   ? 106
              : rect_contains(a->send_button, x, y)   ? 107
              : part                                  ? 300 + (int)queued * 4 + part
              : chip_close_at(a, x, y) >= 0           ? 200 + chip_close_at(a, x, y)
              : rect_contains(a->code_copy, x, y)     ? 108
              : code_block_at(a, x, y) >= 0           ? 2000 + code_block_at(a, x, y)
              : picture_at(a, x, y) >= 0              ? 3000 + picture_at(a, x, y)
              : card_at(a, x, y) >= 0                 ? 5000 + card_at(a, x, y)
              : stamp >= 0                            ? 4000 + stamp
              : box >= 0                              ? 1000 + box
              : timed >= 0                            ? 10000 + timed
              : point_at(app, x, y, false, &pointed)  ? 2000000 + (int)pointed.note
                                                      : option_at(a, x, y);
    bool changed = now != a->hovered;
    a->hovered = now;
    return changed;
}

void agent_panel_click(App *app, const Event *ev) {
    Agent *a = app->agent;
    f32 x = ev->x, y = ev->y;
    app->win->focus = FOCUS_AGENT;
    int tab = -1;
    for (u32 k = 0; k < a->slot_tabs.len; k++)
        if (rect_contains(a->slot_tabs.items[k], x, y)) tab = (int)(a->first_tab + k);
    u32 queued = 0;
    int part = queue_at(a, x, y, &queued);
    if (part) {
        act_agent(app,
                  part == 3   ? AGENT_QUEUE_REMOVE
                  : part == 2 ? AGENT_QUEUE_SEND_NOW
                              : AGENT_QUEUE_EDIT,
                  (int)queued + 1);
    } else if (tab >= 0) {
        RectF b = a->slot_tabs.items[(u32)tab - a->first_tab];
        if (x > b.x + b.w - px(app, 24) || ev->button == 2) {
            agent_slot_close(app, (u32)tab);
        } else {
            agent_slot_switch(app, (u32)tab);
            if (ev->clicks == 2) act_agent(app, AGENT_RENAME_THREAD, 0);
            // It may be on its way to another place of the strip: see agent_panel_drag.
            if (ev->button == 1 && ev->clicks == 1) {
                a->tab_pressed = true;
                a->tab_x0 = x;
                a->tab_y0 = y;
            }
        }
    } else if (rect_contains(a->top_button, x, y)) {
        act_agent(app, AGENT_NEW_THREAD, 0);
    } else if (rect_contains(a->find_button, x, y)) {
        act_agent(app, AGENT_FIND, 0);
    } else if (ev->button == 1 && pin_at(a, x, y)) {
        act_agent(app, AGENT_PIN_MESSAGE, (int)pin_at(a, x, y));
    } else if (ev->button == 1 && rect_contains(a->code_copy, x, y) && a->code_copy_block >= 0) {
        act_agent(app, AGENT_COPY_CODE, a->code_copy_block + 1);
    } else if (ev->button == 1 && picture_at(a, x, y) >= 0) {
        act_agent(app, AGENT_OPEN_IMAGE, picture_at(a, x, y) + 1);
    } else if (ev->button == 1 && card_at(a, x, y) >= 0) {
        open_card(app, card_at(a, x, y));
    } else if (rect_contains(a->stop_button, x, y)) {
        act_agent(app, AGENT_STOP, 0);
    } else if (rect_contains(a->send_button, x, y)) {
        if (agent_enabled(app, "agent-send")) act_agent(app, AGENT_SEND, 0);
    } else if (chip_close_at(a, x, y) >= 0) {
        act_agent(app, AGENT_REMOVE_ATTACHMENT, chip_close_at(a, x, y) + 1);
    } else if (chip_at(a, x, y) >= 0) {
        act_agent(app, AGENT_OPEN_ATTACHMENT, chip_at(a, x, y) + 1);
    } else if (rect_contains(a->attach_button, x, y)) {
        app_run_action(app, "agent-add-file");
    } else if (rect_contains(a->follow_button, x, y)) {
        act_agent(app, AGENT_FOLLOW, 0);
    } else if (rect_contains(a->ask_review, x, y)) {
        app_run_action(app, "review-agent-review");
    } else if (rect_contains(a->ask_explain, x, y)) {
        app_run_action(app, "review-agent-explain");
    } else if (rect_contains(a->chooser, x, y)) {
        agent_choose_what(app, CHOOSE_AGENT);
    } else if (rect_contains(a->model_button, x, y)) {
        agent_choose_what(app, CHOOSE_MODEL);
    } else if (rect_contains(a->mode_button, x, y)) {
        act_agent(app, AGENT_PERMISSION_MODE, 0);
    } else if (rect_contains(a->where_button, x, y)) {
        act_agent(app, AGENT_OPEN_WORKTREE, 0);
    } else if (option_at(a, x, y) >= 0) {
        act_agent(app, AGENT_OPTIONS, option_at(a, x, y) + 1);
    } else if (ev->button == 1 && rect_contains(a->edit_button, x, y)) {
        act_agent(app, AGENT_EDIT_MESSAGE, (int)a->edit_note + 1);
    } else if (ev->button == 1 && rect_contains(a->list, x, y) &&
               rect_contains(a->undo_button, x, y)) {
        act_agent(app, AGENT_UNDO_CHANGE, 0);
    } else if (rect_contains(a->review, x, y)) {
        agent_review_open(app);
    } else if (rect_contains(a->accept_all, x, y)) {
        agent_resolve_all(app, true);
    } else if (rect_contains(a->reject_all, x, y)) {
        agent_resolve_all(app, false);
    } else if (ev->button == 1 && rect_contains(a->list, x, y)) {
        list_press(app, ev);
    } else if (rect_contains(a->box, x, y)) {
        a->selected = false;
        eview_mouse_down(&a->input_view, x, y, ev->clicks, false, false);
        eview_mouse_up(&a->input_view);
    }
    app->dirty = true;
}

void agent_panel_scroll(App *app, f64 dy) {
    Agent *a = app->agent;
    a->scroll += dy;
    a->follow = false; // drawing turns it on again at the end
}

void agent_panel_context(App *app, const Event *ev) {
    Agent *a = app->agent;
    TranscriptPoint p;
    a->menu_note = point_at(app, ev->x, ev->y, false, &p) ? p.note + 1 : 0;
    a->menu_code = (u32)(code_block_at(a, ev->x, ev->y) + 1);
    int picture = picture_at(a, ev->x, ev->y);
    snprintf(a->menu_picture, sizeof a->menu_picture, "%s",
             picture >= 0 ? a->pictures[picture].path : "");
    static const MenuRowDef rows[] = {
        {"Copy", "agent-copy"},
        {"Copy Message", "agent-copy-message"},
        {"Copy Code Block", "agent-copy-code"},
        {"Open Image", "agent-open-image"},
        {"Copy Thread", "agent-copy-thread"},
        {"Compact Thread", "agent-compact-thread"},
        {"Pin or Unpin Message", "agent-pin-message"},
        {"Pinned Messages...", "agent-pinned-messages"},
        {"Find in Thread...", "agent-find"},
        {"Search Threads...", "agent-search-threads"},
        {"Edit Message", "agent-edit-message"},
        {"Cancel Editing", "agent-edit-cancel"},
        {"Restore Checkpoint", "agent-restore-checkpoint"},
        {"-", ""},
        {"New Thread", "agent-new-thread"},
        {"New Thread in Worktree...", "agent-new-worktree-thread"},
        {"Review Thread's Branch", "agent-review-worktree"},
        {"Take Thread's Work...", "agent-take-work"},
        {"Next Thread", "agent-next-thread"},
        {"Move Thread Left", "agent-move-thread-left"},
        {"Move Thread Right", "agent-move-thread-right"},
        {"Threads...", "agent-threads"},
        {"Next Thread Needing You", "agent-next-attention"},
        {"Rename Thread...", "agent-rename-thread"},
        {"Close Thread", "agent-close-thread"},
        {"Delete Thread...", "agent-delete-thread"},
        {"Stop", "agent-stop"},
        {"Choose Model or Agent...", "agent-choose-model"},
        {"Agent Options...", "agent-options"},
        {"Sign In to Agent...", "agent-sign-in"},
        {"Remove Last Attachment", "agent-remove-attachment"},
        {"Paste as Text", "agent-paste-as-text"},
        {"Go to Last Attachment", "agent-open-attachment"},
        {"Permission Mode...", "agent-permission-mode"},
        {"Profile...", "agent-profile"},
        {"Mention...", "agent-mention"},
        {"Slash Command...", "agent-slash-command"},
        {"Rules Library...", "agent-rules-library"},
        {"Plan Mode On/Off", "agent-toggle-plan-mode"},
        {"Comment on Plan...", "agent-plan-comment"},
        {"Proceed with Plan", "agent-plan-proceed"},
        {"Open Plan", "agent-plan-open"},
        {"Follow Agent On/Off", "agent-follow"},
        {"Undo Agent Change", "agent-undo-change"},
        {"-", ""},
        {"Send Next Queued Message Now", "agent-queue-send-now"},
        {"Edit Last Queued Message", "agent-queue-edit"},
        {"Remove Last Queued Message", "agent-queue-remove"},
        {"Clear Queue", "agent-queue-clear"},
        {"-", ""},
        {"Review Changes", "agent-review-changes"},
        {"Accept All Changes", "agent-accept-all"},
        {"Reject All Changes", "agent-reject-all"},
        {"-", ""},
        {"Inline Completions On/Off", "toggle-inline-completions"},
    };
    menus_open_rows(app, ev->x, ev->y, rows, ARRAY_LEN(rows));
}

// A control of the panel by name, for tests (query.c): "stop", "send", "follow", "copy",
// "code-N", "pin-N" (a lit pin), "pin" (the one offered under the pointer), "find" (the lens),
// "match" (the find bar's chosen match).
// The marks of time on screen from the top down, and from the left on one row: their
// indexes in a->stamps.
void agent_stamps_in_order(const Agent *a, u32 order[STAMPS_SHOWN]) {
    for (u32 i = 0; i < a->stamps_shown; i++) {
        u32 k = i;
        RectF r = a->stamps[i];
        for (; k > 0; k--) {
            RectF q = a->stamps[order[k - 1]];
            if (q.y < r.y || (q.y == r.y && q.x <= r.x)) break;
            order[k] = order[k - 1];
        }
        order[k] = i;
    }
}

bool agent_target(App *app, Str name, RectF *out) {
    Agent *a = app->agent;
    // "link:HREF": the first link to HREF on screen, as a plan's card has them.
    if (str_starts_with(name, S("link:"))) {
        Str href = str_sub(name, 5, name.len);
        *out = (RectF){0};
        for (usize i = 0; i < a->rows.len && !out->w; i++) {
            const Row *row = &a->rows.items[i];
            f32 y = a->list.y + (f32)i * a->row_h - (f32)floor(a->scroll);
            if (y < a->list.y || y + a->row_h > a->list.y + a->list.h) continue;
            for (u32 k = 0; k < row->run_count; k++) {
                const MdCellRun *run = &row->runs[k];
                if (!(run->flags & MDC_LINK) || !str_eq(run->href, href)) continue;
                Str text = row_text(a, row);
                f32 left = a->rows_x + (row->kind == NOTE_TOOL   ? a->rows_indent
                                        : row->kind == NOTE_USER ? a->user_indent
                                                                 : 0);
                f32 x0 = text_width(app->win->fonts, str_sub(text, 0, MIN(run->from, text.len)));
                f32 x1 = text_width(app->win->fonts, str_sub(text, 0, MIN(run->to, text.len)));
                *out = (RectF){left + x0, y, MAX(x1 - x0, 1), a->row_h};
                break;
            }
        }
        return out->w > 0;
    }
    // "code-N": the N-th code block on screen; "copy": the Copy button over the one pointed at.
    if (str_starts_with(name, S("code-"))) {
        u32 n = 0;
        for (usize i = 5; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        *out = n >= 1 && n <= a->code_blocks_shown ? a->code_blocks[n - 1].rect : (RectF){0};
        return out->w > 0;
    }
    // "image-N": the N-th picture on screen.
    if (str_starts_with(name, S("image-"))) {
        u32 n = 0;
        for (usize i = 6; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        *out = n >= 1 && n <= a->pictures_shown ? a->pictures[n - 1].rect : (RectF){0};
        // Its part in the list, so a click lands on what is seen.
        f32 top = MAX(out->y, a->list.y), bottom = MIN(out->y + out->h, a->list.y + a->list.h);
        out->y = top;
        out->h = MAX(bottom - top, 0);
        return out->w > 0 && out->h > 0;
    }
    // "card-N": the N-th card of an attached file on screen.
    if (str_starts_with(name, S("card-"))) {
        u32 n = 0;
        for (usize i = 5; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        *out = n >= 1 && n <= a->cards_shown ? a->cards[n - 1].rect : (RectF){0};
        f32 top = MAX(out->y, a->list.y), bottom = MIN(out->y + out->h, a->list.y + a->list.h);
        out->y = top;
        out->h = MAX(bottom - top, 0);
        return out->w > 0 && out->h > 0;
    }
    // "note-N": the first row of the N-th note of the conversation, when it is on screen.
    if (str_starts_with(name, S("note-"))) {
        u32 n = 0;
        for (usize i = 5; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        *out = (RectF){0};
        for (usize i = 0; n && i < a->rows.len; i++) {
            if (a->rows.items[i].blank || a->rows.items[i].note != n - 1) continue;
            f32 y = a->list.y + (f32)i * a->row_h - (f32)floor(a->scroll);
            if (y >= a->list.y && y + a->row_h <= a->list.y + a->list.h)
                *out = (RectF){a->rows_x, y, a->list.x + a->list.w - a->rows_x, a->row_h};
            break;
        }
        return out->w > 0;
    }
    // "time-N": the N-th mark of time on screen, from the top.
    if (str_starts_with(name, S("time-"))) {
        u32 n = 0, order[STAMPS_SHOWN];
        for (usize i = 5; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        agent_stamps_in_order(a, order);
        *out = n >= 1 && n <= a->stamps_shown ? a->stamps[order[n - 1]] : (RectF){0};
        return out->w > 0;
    }
    // "thread-N": the tab of the N-th thread, when it is drawn.
    if (str_starts_with(name, S("thread-"))) {
        u32 n = 0;
        for (usize i = 7; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        *out = n > a->first_tab && n - 1 - a->first_tab < a->slot_tabs.len
                   ? a->slot_tabs.items[n - 1 - a->first_tab]
                   : (RectF){0};
        return out->w > 0;
    }
    // "queued-N": the text of the N-th agent_waiting message, left of its two buttons.
    if (str_starts_with(name, S("queued-"))) {
        u32 n = 0;
        for (usize i = 7; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        *out = (RectF){0};
        if (n >= 1 && n <= a->queue_shown) {
            *out = a->queue_rows[n - 1];
            out->w = a->queue_now[n - 1].x - out->x;
        }
        return out->w > 0;
    }
    // "pin-N": the mark of the N-th pinned message on screen, from the top.
    if (str_starts_with(name, S("pin-"))) {
        u32 n = 0;
        for (usize i = 4; i < name.len && name.ptr[i] >= '0' && name.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(name.ptr[i] - '0');
        *out = n >= 1 && n <= a->pins_shown ? a->pins[n - 1] : (RectF){0};
        // Its part in the list, as for a picture.
        f32 top = MAX(out->y, a->list.y), bottom = MIN(out->y + out->h, a->list.y + a->list.h);
        out->y = top;
        out->h = MAX(bottom - top, 0);
        return out->w > 0 && out->h > 0;
    }
    *out = str_eq(name, S("stop"))     ? a->stop_button
           : str_eq(name, S("match"))  ? a->find_rect
           : str_eq(name, S("copy"))   ? a->code_copy
           : str_eq(name, S("pin"))    ? a->pin_button
           : str_eq(name, S("find"))   ? a->find_button
           : str_eq(name, S("send"))   ? a->send_button
           : str_eq(name, S("follow")) ? a->follow_button
           : str_eq(name, S("where"))  ? a->where_button
                                       : (RectF){0};
    return out->w > 0;
}

Editor *agent_editor(App *app) {
    return app->agent->input;
}

bool agent_enabled(App *app, const char *action) {
    Agent *a = app->agent;
    if (!strcmp(action, "agent-move-thread-left")) return a->current > 0;
    if (!strcmp(action, "agent-move-thread-right")) return a->current + 1 < a->slots.len;
    if (!strcmp(action, "agent-plan-open")) return a->meta.plan.text && a->chosen < 0;
    if (!strcmp(action, "agent-plan-revise"))
        return agent_plan_open_now(app, agent_busy(a)) && a->meta.plan.comments.len > 0;
    if (!strcmp(action, "agent-plan-proceed-in-threads"))
        return agent_plan_open_now(app, agent_busy(a)) && agent_delegation_offered(app, &a->meta);
    if (!strncmp(action, "agent-plan-", 11)) return agent_plan_open_now(app, agent_busy(a));
    if (!strcmp(action, "agent-send"))
        return buf_len(a->input_buf) > 0 || a->attached.len > 0 ||
               (agent_waiting_count(a) > 0 && !agent_busy(a));
    if (!strncmp(action, "agent-queue-", 12)) return agent_waiting_count(a) > 0;
    if (!strcmp(action, "agent-copy")) {
        SelRange sel = editor_primary(a->input);
        return (a->selected && a->sel_of == agent_transcript(a)) || sel.start != sel.end;
    }
    if (!strcmp(action, "agent-open-image")) {
        if (a->menu_picture[0]) return true;
        for (usize i = 0; i < a->rows.len; i++)
            if (a->rows.items[i].image) return true;
        return false;
    }
    if (!strcmp(action, "agent-copy-code")) {
        const Transcript *t = agent_transcript(a);
        bool any = a->menu_code != 0;
        for (usize i = t ? t->notes.len : 0; !any && i-- > 0;) {
            if (t->notes.items[i].kind != NOTE_ASSISTANT) continue;
            const ByteBuf *said = &t->notes.items[i].text;
            Str text = {(const char *)said->items, said->len};
            any = str_find(text, S("```")) != STR_NPOS || str_find(text, S("~~~")) != STR_NPOS;
            break;
        }
        return any;
    }
    if (!strcmp(action, "agent-copy-message") || !strcmp(action, "agent-copy-thread") ||
        !strcmp(action, "agent-find"))
        return agent_transcript(a) && agent_transcript(a)->notes.len > 0;
    if (!strcmp(action, "agent-pin-message") || !strcmp(action, "agent-pinned-messages")) {
        // A message to pin: the one the menu was opened on, or else an answer; and one pinned.
        const Transcript *t = agent_transcript(a);
        bool pins = !strcmp(action, "agent-pinned-messages");
        if (!pins && t && a->menu_note && a->menu_note <= t->notes.len)
            return note_is_message(&t->notes.items[a->menu_note - 1]);
        for (usize i = 0; t && i < t->notes.len; i++)
            if (pins ? t->notes.items[i].pinned : t->notes.items[i].kind == NOTE_ASSISTANT)
                return true;
        return false;
    }
    if (!strcmp(action, "agent-edit-message")) {
        const Transcript *t = agent_transcript(a);
        bool any = false;
        for (usize i = 0; t && i < t->notes.len && !any; i++)
            any = t->notes.items[i].kind == NOTE_USER;
        return any && a->chosen < 0;
    }
    if (!strcmp(action, "agent-edit-cancel")) {
        u32 note;
        return agent_editing_note(a, &note);
    }
    if (!strcmp(action, "agent-stop")) return agent_busy(a);
    if (!strcmp(action, "agent-compact-thread"))
        return a->chosen < 0 && a->thread && ai_agent_can_compact(a->thread);
    if (!strcmp(action, "agent-sign-in"))
        return a->chosen >= 0 && a->acp && acp_auth_count(a->acp) > 0;
    if (!strcmp(action, "agent-undo-change")) {
        Str what, before;
        return agent_transcript(a) && transcript_last_change(agent_transcript(a), &what, &before);
    }
    if (!strcmp(action, "agent-next-attention")) {
        for (u32 k = 0; k < a->slots.len; k++) {
            Slot s = agent_slot_at(a, k);
            if (k != a->current && thread_state_wants_person(agent_slot_state(&s))) return true;
        }
        return false;
    }
    if (!strcmp(action, "agent-open-worktree")) return a->meta.root[0] != 0;
    if (!strcmp(action, "agent-review-worktree") || !strcmp(action, "agent-take-work"))
        return a->meta.worktree[0] != 0 && !a->meta.making;
    if (!strcmp(action, "agent-trust-folder")) return !app->no_project && !a->trusted;
    if (!strcmp(action, "agent-new-worktree-thread")) return !app->no_project;
    if (!strcmp(action, "agent-delete-thread")) {
        const Transcript *t = agent_transcript(a);
        return a->threads_dir && ((t && t->notes.len) || a->meta.saved);
    }
    if (!strcmp(action, "agent-add-selection")) return app_text_tab(app) != NULL;
    if (!strcmp(action, "agent-review-changes") || !strcmp(action, "agent-accept-all") ||
        !strcmp(action, "agent-reject-all") || !strcmp(action, "agent-accept-change") ||
        !strcmp(action, "agent-reject-change"))
        return a->changes.len > 0;
    if (!strcmp(action, "accept-inline-completion") || !strcmp(action, "dismiss-inline-completion"))
        return a->ghost.text != NULL;
    return true;
}

void act_agent(App *app, int what, int b) {
    Agent *a = app->agent;
    switch (what) {
    case AGENT_PANEL:
        app_toggle_side(app, SIDE_AGENT, FOCUS_AGENT);
        break;
    case AGENT_NEW_THREAD:
        // Another tab, as for the terminals; the thread shown goes on in the background.
        agent_slot_new(app);
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
        app_set_status(app, a->changes.len ? "a new thread; the proposed changes stay to review"
                                           : "a new thread");
        break;
    case AGENT_CLOSE_THREAD:
        agent_slot_close(app, a->current);
        break;
    case AGENT_NEXT_THREAD:
        agent_slot_switch(app, (a->current + 1) % a->slots.len);
        break;
    case AGENT_MOVE_THREAD_LEFT:
        if (a->current > 0) agent_slot_move(app, a->current, a->current - 1);
        break;
    case AGENT_MOVE_THREAD_RIGHT:
        agent_slot_move(app, a->current, a->current + 1);
        break;
    case AGENT_RENAME_THREAD:
        app_show_side(app, SIDE_AGENT);
        agent_slot_rename(app);
        break;
    case AGENT_THREADS:
        agent_threads_list_open(app);
        break;
    case AGENT_NEW_WORKTREE_THREAD:
        if (app->no_project) {
            app_set_status(app, "open a project first: a worktree is made from its repository");
            break;
        }
        picker_open(app, PICK_INPUT, "Name of the thread (its branch: wye/NAME-...)",
                    agent_worktree_named);
        break;
    case AGENT_OPEN_WORKTREE:
        agent_open_worktree_window(app);
        break;
    case AGENT_REVIEW_WORKTREE:
        agent_work_start(app, WORK_REVIEW);
        break;
    case AGENT_TAKE_WORK:
        agent_work_choose(app);
        break;
    case AGENT_PERMISSION_MODE:
        agent_mode_choose(app);
        break;
    case AGENT_UNDO_CHANGE:
        agent_undo_change(app);
        break;
    case AGENT_PLAN_PROCEED:
        agent_plan_verdict(app, PLAN_VERDICT_PROCEED);
        break;
    case AGENT_PLAN_PROCEED_IN_THREADS:
        agent_plan_verdict(app, PLAN_VERDICT_DELEGATE);
        break;
    case AGENT_PLAN_REVISE:
        agent_plan_verdict(app, PLAN_VERDICT_REVISE);
        break;
    case AGENT_PLAN_COMMENT:
        agent_plan_comment_choose(app);
        break;
    case AGENT_PLAN_OPEN:
        agent_plan_open(app);
        break;
    case AGENT_TOGGLE_PLAN_MODE: {
        ToolMode now = agent_thread_mode(app, &a->meta);
        ToolMode to =
            now == TOOL_MODE_PLAN
                ? (ToolMode)(a->default_mode == TOOL_MODE_PLAN ? TOOL_MODE_ASK : a->default_mode)
                : TOOL_MODE_PLAN;
        agent_mode_set(app, to);
        break;
    }
    case AGENT_TRUST_FOLDER:
        agent_trust_ask(app);
        break;
    case AGENT_NEXT_ATTENTION:
        if (!agent_next_attention(app)) app_set_status(app, "no thread is waiting for you");
        break;
    case AGENT_DELETE_THREAD: {
        static const char *const choices[] = {"Delete", "Keep"};
        char title[160], name[96];
        Slot s = agent_live(a);
        agent_slot_title(&s, name, sizeof name);
        snprintf(title, sizeof title, "Delete the thread \"%s\"? Its conversation is lost.", name);
        snprintf(app->win->asked.thread, sizeof app->win->asked.thread, "%s", a->meta.id);
        app_ask(app, title, choices, 2, agent_delete_answered);
        break;
    }
    case AGENT_SEND:
        agent_send(app);
        break;
    case AGENT_STOP:
        agent_stop(app);
        break;
    case AGENT_QUEUE_SEND_NOW:
        agent_queue_send_now(app, b);
        break;
    case AGENT_QUEUE_EDIT:
        agent_queue_edit(app, b);
        break;
    case AGENT_QUEUE_REMOVE:
        agent_queue_take_out(app, b);
        break;
    case AGENT_QUEUE_CLEAR:
        agent_queue_empty(app);
        break;
    case AGENT_COPY:
        // The conversation's selection, or else the field's.
        if (!copy_selection(app)) app_run_action(app, "copy");
        break;
    case AGENT_COPY_MESSAGE:
        copy_message(app);
        break;
    case AGENT_COPY_CODE:
        copy_code(app, b);
        break;
    case AGENT_OPEN_IMAGE:
        open_picture(app, b);
        break;
    case AGENT_COPY_THREAD:
        copy_thread(app);
        break;
    case AGENT_COMPACT_THREAD:
        agent_compact(app);
        break;
    case AGENT_FIND:
        app_show_side(app, SIDE_AGENT);
        app_find_in_agent(app, S(""));
        break;
    case AGENT_PIN_MESSAGE:
        pin_message(app, (u32)b);
        break;
    case AGENT_PINNED_MESSAGES:
        pins_list_open(app);
        break;
    case AGENT_SEARCH_THREADS:
        agent_search_threads_open(app);
        break;
    case AGENT_EDIT_MESSAGE:
        agent_edit_message(app, b);
        break;
    case AGENT_EDIT_CANCEL:
        agent_edit_cancel(app);
        break;
    case AGENT_ADD_SELECTION:
        agent_add_selection(app);
        break;
    case AGENT_FOLLOW:
        agent_follow_set(app, !a->following);
        break;
    case AGENT_REVIEW:
        agent_review_open(app);
        break;
    case AGENT_ACCEPT_HUNK:
    case AGENT_REJECT_HUNK:
        agent_resolve_here(app, what == AGENT_ACCEPT_HUNK);
        break;
    case AGENT_ACCEPT_ALL:
    case AGENT_REJECT_ALL:
        agent_resolve_all(app, what == AGENT_ACCEPT_ALL);
        break;
    case AGENT_ACCEPT_COMPLETION:
        agent_ghost_accept(app);
        break;
    case AGENT_DISMISS_COMPLETION:
        agent_ghost_drop(app);
        break;
    case AGENT_TOGGLE_COMPLETIONS:
        a->completions = !a->completions;
        if (!a->completions) {
            agent_ghost_cancel(&a->ghost);
            agent_ghost_drop(app);
        }
        app_set_status(
            app, "inline completions %s%s", a->completions ? "on" : "off",
            a->completions && !agent_completions_usable(a) ? ", but no model can be asked" : "");
        break;
    case AGENT_CHOOSE:
        agent_choose(app);
        break;
    case AGENT_OPEN_ATTACHMENT:
        // b: which one, counted from 1; without it, the last one added.
        if (!a->attached.len)
            app_set_status(app, "nothing is attached to the next message");
        else
            open_attachment(
                app, &a->attached.items[b <= 0 || (usize)b > a->attached.len ? a->attached.len - 1
                                                                             : (usize)b - 1]);
        break;
    case AGENT_SIGN_IN:
        if (a->chosen < 0)
            app_set_status(app,
                           "Wye Agent takes its key from the environment: nothing to sign in to");
        else if (!a->acp)
            app_set_status(app, "%s is not running", agent_name(a));
        else if (!acp_auth_count(a->acp))
            app_set_status(app, "%s names no way of signing in from here", agent_name(a));
        else if (!acp_ask_auth(a->acp))
            app_set_status(app, "%s is busy with another question or sign-in", agent_name(a));
        break;
    case AGENT_PASTE_TEXT:
        a->paste_plain = true;
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
        app_run_action(app, "paste");
        a->paste_plain = false;
        break;
    case AGENT_REMOVE_ATTACHMENT:
        // b: which one, counted from 1; without it, the last one added.
        if (!a->attached.len)
            app_set_status(app, "nothing is attached to the next message");
        else if (b <= 0 || (usize)b > a->attached.len)
            agent_attached_remove(a, a->attached.len - 1);
        else
            agent_attached_remove(a, (usize)b - 1);
        break;
    case AGENT_OPTIONS:
        // b: which one, counted from 1; without it, a list of them all.
        if (b > 0)
            agent_use_option(app, (u32)b - 1);
        else
            agent_pick_option(app);
        break;
    default:
        break;
    }
    app->dirty = true;
}

// A whole file joins what the next message carries, as a selection does
// (agent_add_selection): dropped on the panel, dragged there from the file tree, or
// agent_chosen from the list of files. Text goes as text; a document or an archive as its text
// (add_document); a picture, a PDF or any other file that is not text goes as itself
// (add_binary), a picture the same way as one pasted from the clipboard (agent_paste_image).

// PNG, JPEG, GIF or WebP, told by their first bytes, as the models take them; or NULL.
static const char *image_type(Str d) {
    const char *mime = ai_file_mime(S(""), d);
    return ai_mime_is_image(mime) ? mime : NULL;
}

// Whether the next message cannot take this file, sent as itself; the status bar says why.
static bool file_refused(App *app, Str shown, Str bytes, const char *mime) {
    Agent *a = app->agent;
    bool image = ai_mime_is_image(mime);
    u32 files = 0;
    for (usize i = 0; i < a->attached.len; i++) files += a->attached.items[i].data != NULL;
    if (a->chosen >= 0 && a->acp && !acp_takes_file(a->acp, mime)) {
        if (image)
            app_set_status(app, "%s takes no images", agent_name(a));
        else
            app_set_status(app, "%s takes no files but text and pictures: %.*s is %s",
                           agent_name(a), STR_ARG(shown), mime);
    } else if (a->chosen < 0 && a->config.provider == AI_OPENAI) {
        app_set_status(app, image ? "local models get no images: choose Claude Agent, or an "
                                    "Anthropic or Gemini model"
                                  : "local models get no files but text: choose Claude Agent, "
                                    "or an Anthropic or Gemini model");
    } else if (a->chosen < 0 && !ai_provider_takes(a->config.provider, mime)) {
        app_set_status(app,
                       "%.*s is %s: the model takes text, images and PDF files; an external "
                       "agent such as Claude Agent takes any file",
                       STR_ARG(shown), mime);
    } else if (image && bytes.len > MAX_IMAGE) {
        app_set_status(app, "%.*s is over 5 MB, more than a model takes", STR_ARG(shown));
    } else if (!image && bytes.len > MAX_FILE) {
        app_set_status(app, "%.*s is over 20 MB, more than a message takes", STR_ARG(shown));
    } else if (files >= MAX_FILES) {
        app_set_status(app, "at most %d images and files in one message", MAX_FILES);
    } else {
        return false;
    }
    return true;
}

// A file that goes as itself: a picture, a PDF, or any file that is not text. path: its
// absolute path, or NULL for a picture pasted.
static bool add_binary(App *app, Str shown, Str bytes, const char *mime, const char *path) {
    Agent *a = app->agent;
    if (file_refused(app, shown, bytes, mime)) return false;
    ArenaMark scratch = scratch_begin(NULL);
    agent_attached_add(a, shown, S(""));
    if (path) agent_attached_place(a, path, 0, 0);
    Attachment *at = &a->attached.items[a->attached.len - 1];
    at->data = strdup(base64_encode(scratch.arena, bytes).ptr);
    ASSERT(at->data);
    at->mime = mime;
    scratch_end(scratch);
    return true;
}

bool agent_paste_image(App *app, Str bytes) {
    const char *mime = image_type(bytes);
    if (!mime) {
        app_set_status(app, "the clipboard's picture is not PNG, JPEG, GIF or WebP");
        return false;
    }
    // Checked before it is kept, so a picture refused leaves no file behind.
    if (file_refused(app, S("the picture"), bytes, mime)) return false;
    ArenaMark scratch = scratch_begin(NULL);
    const char *ext = !strcmp(mime, "image/png")    ? "png"
                      : !strcmp(mime, "image/jpeg") ? "jpg"
                      : !strcmp(mime, "image/gif")  ? "gif"
                                                    : "webp";
    char name[THREAD_IMAGE_NAME_MAX];
    const char *dir = str_cstr(scratch.arena, agent_pasted_dir(app, scratch.arena));
    bool kept = thread_save_image(dir, bytes, ext, name);
    bool added =
        add_binary(app, kept ? str_from_cstr(name) : S("pasted picture"), bytes, mime, NULL);
    if (added && !kept) app_set_status(app, "the picture could not be kept: it goes, unseen");
    if (added) {
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
    }
    scratch_end(scratch);
    app->dirty = true;
    return added;
}

// A document (Word, Excel, PowerPoint, OpenDocument, EPUB, RTF) or a ZIP archive goes as its
// text (office/office.h), to every agent alike: the model reads it whoever runs it, and a local
// model or an external agent that takes no such file still gets it. Too long, it goes by path,
// as a long text file does: read_file gives a document's text too.
static bool add_document(App *app, Str shown, const char *path, Str bytes, bool in_project) {
    Agent *a = app->agent;
    ArenaMark scratch = scratch_begin(NULL);
    const char *kind = office_kind_name(office_kind(bytes));
    Str text, why;
    bool added = false;
    if (!office_text(scratch.arena, bytes, &text, &why)) {
        app_set_status(app, "cannot read %.*s (%s): %.*s", STR_ARG(shown), kind, STR_ARG(why));
    } else if (a->attached_bytes + text.len <= MAX_ATTACHED) {
        Str fence = office_fence(scratch.arena, text);
        Str block = str_fmt(scratch.arena, "From %.*s (%s, as text):\n%.*smarkdown\n%.*s\n%.*s\n\n",
                            STR_ARG(shown), kind, STR_ARG(fence), STR_ARG(text), STR_ARG(fence));
        agent_attached_add(a, shown, block);
        agent_attached_place(a, path, 0, 0);
        added = true;
    } else if (in_project || a->chosen >= 0) {
        u32 lines = 1;
        for (usize i = 0; i < text.len; i++) lines += text.ptr[i] == '\n';
        Str block = str_fmt(scratch.arena,
                            "The file %.*s (%s, %u lines as text) goes with this message: it is "
                            "too long to include, read it with your tools.\n\n",
                            STR_ARG(shown), kind, lines);
        agent_attached_add(a, str_fmt(scratch.arena, "%.*s (by path)", STR_ARG(shown)), block);
        agent_attached_place(a, path, 0, 0);
        added = true;
    } else {
        app_set_status(app,
                       "%.*s is more than 64 KB as text and outside the project: Wye Agent cannot "
                       "read it",
                       STR_ARG(shown));
    }
    scratch_end(scratch);
    return added;
}

bool agent_add_file(App *app, const char *path) {
    Agent *a = app->agent;
    ArenaMark scratch = scratch_begin(NULL);
    Str shown = str_from_cstr(path);
    usize root_len = app->root ? strlen(app->root) : 0;
    if (root_len && shown.len > root_len + 1 && !strncmp(path, app->root, root_len) &&
        path[root_len] == '/')
        shown = str_sub(shown, root_len + 1, shown.len);
    // The tree and the list of files name a file from the project's folder.
    bool in_project = shown.ptr != path || (path[0] != '/' && app->root);
    if (path[0] != '/' && app->root)
        path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", app->root, path));
    FileInfo info = os_file_info(path);
    Str text = {0};
    bool added = false;
    if (!info.exists) {
        app_set_status(app, "%.*s is not there", STR_ARG(shown));
    } else if (info.is_dir) {
        app_set_status(app, "%.*s is a folder: add the files in it", STR_ARG(shown));
    } else if (!os_read_file(scratch.arena, path, &text)) {
        app_set_status(app, "cannot read %.*s", STR_ARG(shown));
    } else if (office_kind(text) != OFFICE_NONE) {
        added = add_document(app, shown, path, text, in_project);
    } else if (strcmp(ai_file_mime(S(""), text), "application/octet-stream") || !utf8_valid(text) ||
               str_find_char(text, 0) != STR_NPOS) {
        // Told by its first bytes (a picture, a PDF, a sound), or not text: it goes as itself.
        added = add_binary(app, shown, text, ai_file_mime(str_from_cstr(path), text), path);
    } else if (a->attached_bytes + text.len <= MAX_ATTACHED) {
        Str block = str_fmt(scratch.arena, "From %.*s:\n```\n%.*s%s```\n\n", STR_ARG(shown),
                            STR_ARG(text), !text.len || text.ptr[text.len - 1] == '\n' ? "" : "\n");
        agent_attached_add(a, shown, block);
        agent_attached_place(a, path, 0, 0);
        added = true;
    } else if (in_project || a->chosen >= 0) {
        // Too long to go in the message: both Wye's agent and external ones can
        // read the project's files, and an external agent others too, so the
        // message names it instead.
        u32 lines = text.len && text.ptr[text.len - 1] != '\n';
        for (usize i = 0; i < text.len; i++) lines += text.ptr[i] == '\n';
        Str block = str_fmt(scratch.arena,
                            "The file %.*s (%u lines) goes with this message: it "
                            "is too long to include, read it with your tools.\n\n",
                            STR_ARG(shown), lines);
        agent_attached_add(a, str_fmt(scratch.arena, "%.*s (by path)", STR_ARG(shown)), block);
        agent_attached_place(a, path, 0, 0);
        added = true;
    } else {
        app_set_status(app,
                       "%.*s is more than 64 KB and outside the project: Wye Agent cannot "
                       "read it",
                       STR_ARG(shown));
    }
    if (added) {
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
    }
    scratch_end(scratch);
    app->dirty = true;
    return added;
}
