// Timelines (timeline): periods in order, each with the events that happened in it, the
// periods optionally grouped in sections.
//
// Understood, as Mermaid 11 writes it: "timeline", "timeline LR" and "timeline TD"; title
// (also from the front matter), accTitle and accDescr; "section Name"; "period : event :
// event", a period alone, and lines ": event" that add events to the period before them;
// <br> in texts. An event's text may hold a colon that is not followed by a blank, as
// Mermaid's does. Not understood, so refused: anything else, an event before any period.
// The front matter's disableMulticolor is not read.
//
// Layout, as Mermaid's: left to right, the sections as colored headers over their periods,
// the periods as boxes in a row, an arrow under them for time, and below each period its
// events as boxes stacked down, a dashed line joining them. Top to bottom, the same turned:
// sections on the left, a period per row, the arrow going down, the events to its right.
// Each section has a color its periods and events share; without sections, each period has
// one of its own.
#include "text/mermaid_draw.h"

#include <math.h>
#include <string.h>

#define MAX_PERIODS 100
#define MAX_EVENTS 50 // of one period
#define MAX_SECTIONS 32
#define WRAP_CELLS 22

typedef struct Period {
    Str name;
    i32 section;
    Str events[MAX_EVENTS];
    u32 event_count;
} Period;

typedef struct Timeline {
    Period periods[MAX_PERIODS];
    Str sections[MAX_SECTIONS];
    u32 period_count, section_count;
    bool down;
    Str title;
} Timeline;

// A label wrapped at word boundaries so that no line is wider than `width` pixels, unless a
// single word is. Lines it already has are kept.
static Str wrap(Arena *arena, MermaidMetrics m, Str label, f32 width) {
    char *out =
        arena_push(arena, label.len + 1, 1); // mutate: ignore: the byte more is never written
    usize n = 0;
    f32 line_w = 0;
    for (usize at = 0; at < label.len;) {
        if (label.ptr[at] == '\n') {
            out[n++] = '\n';
            line_w = 0;
            at++;
            continue; // mutate: ignore: without it the same word is read, or an empty one
        }
        if (label.ptr[at] == ' ') {
            at++;
            continue;
        }
        usize end = at;
        while (end < label.len && label.ptr[end] != ' ' && label.ptr[end] != '\n') end++;
        Str word = str_sub(label, at, end);
        f32 w = mermaid_text_width(m, word), space = line_w > 0 ? m.cell_w : 0;
        if (line_w > 0 && line_w + space + w > width) {
            out[n++] = '\n';
            line_w = 0, space = 0;
        } else if (space > 0) {
            out[n++] = ' ';
        }
        memcpy(out + n, word.ptr, word.len);
        n += word.len;
        line_w += space + w;
        at = end;
    }
    return (Str){out, n};
}

// The events of a line, after the colon that starts the first: separated by colons that a
// blank follows.
static bool add_events(Arena *arena, Period *p, Str rest) {
    usize start = 0;
    for (usize i = 0; i <= rest.len; i++) {
        bool sep = i < rest.len && rest.ptr[i] == ':' &&
                   (i + 1 == rest.len || rest.ptr[i + 1] == ' ' || rest.ptr[i + 1] == '\t');
        if (i < rest.len && !sep) continue;
        Str event = str_trim(str_sub(rest, start, i));
        start = i + 1;
        if (!event.len) continue;
        if (p->event_count >= MAX_EVENTS) return false;
        p->events[p->event_count++] = mermaid_label(arena, event);
    }
    return true;
}

static bool read_timeline(Arena *arena, const MermaidSource *src, Timeline *t) {
    if (str_eq(src->head, S("TD")))
        t->down = true;
    else if (src->head.len && !str_eq(src->head, S("LR")))
        return false;
    for (u32 i = 0; i < src->count; i++) {
        Str line = src->lines[i].text, title = {0};
        if (mermaid_common_line(line, &title)) {
            if (title.len) t->title = mermaid_label(arena, title);
            continue;
        }
        if (mermaid_word(line, "section", NULL)) {
            if (t->section_count >= MAX_SECTIONS) return false;
            t->sections[t->section_count++] = mermaid_label(arena, mermaid_rest(line, 7));
            continue;
        }
        if (line.ptr[0] == ':') {
            if (!t->period_count) return false;
            if (!add_events(arena, &t->periods[t->period_count - 1], mermaid_rest(line, 1)))
                return false;
            continue;
        }
        usize colon = str_find_char(line, ':');
        Str name = str_trim(str_sub(line, 0, colon == STR_NPOS ? line.len : colon));
        if (!name.len || t->period_count >= MAX_PERIODS) return false;
        Period *p = &t->periods[t->period_count++];
        *p = (Period){.name = mermaid_label(arena, name), .section = (i32)t->section_count - 1};
        if (colon != STR_NPOS && !add_events(arena, p, mermaid_rest(line, colon + 1))) return false;
    }
    return t->period_count > 0 || t->section_count > 0;
}

typedef struct Box {
    f32 x, y, w, h;
} Box;

static void paint_box(MermaidScene *s, Box b, Str label, u32 color, bool colored, f32 alpha,
                      f32 thin, u8 font) {
    MermaidPaint fill = colored ? mermaid_series(color, alpha) : mermaid_paint(MERMAID_TONE_NODE);
    MermaidPaint edge = colored ? mermaid_series(color, 1) : mermaid_paint(MERMAID_TONE_EDGE);
    f32 radius = s->m.line_h * 0.25f;
    mermaid_rect(s, b.x, b.y, b.w, b.h, mermaid_paint(MERMAID_TONE_PAGE),
                 mermaid_paint(MERMAID_TONE_NONE), 0, radius);
    mermaid_rect(s, b.x, b.y, b.w, b.h, fill, edge, thin, radius);
    mermaid_label_at(s, b.x + b.w * 0.5f, b.y + b.h * 0.5f, label, MERMAID_CENTER, font,
                     mermaid_paint(MERMAID_TONE_TEXT));
}

bool mermaid_draw_timeline(MermaidScene *s, const MermaidSource *src) {
    Timeline *t = arena_alloc(s->arena, Timeline);
    t->title = src->title;
    if (!read_timeline(s->arena, src, t))
        return false; // mutate: ignore: mermaid_draw refuses an empty scene
    MermaidMetrics m = s->m;
    f32 thin = MAX(1, roundf(m.line_h / 13));
    f32 wrap_w = WRAP_CELLS * m.cell_w;

    // Every box as wide as the widest text, wrapped; periods as high as the highest.
    f32 box_w = 12 * m.cell_w, period_h = 0, section_h = 0;
    for (u32 i = 0; i < t->period_count; i++) {
        Period *p = &t->periods[i];
        p->name = wrap(s->arena, m, p->name, wrap_w);
        box_w = MAX(box_w, mermaid_label_size(m, p->name).w + 2 * m.cell_w);
        period_h = MAX(period_h, mermaid_label_size(m, p->name).h + m.line_h);
        for (u32 k = 0; k < p->event_count; k++) {
            p->events[k] = wrap(s->arena, m, p->events[k], wrap_w);
            box_w = MAX(box_w, mermaid_label_size(m, p->events[k]).w + 2 * m.cell_w);
        }
    }
    for (u32 i = 0; i < t->section_count; i++) {
        t->sections[i] = wrap(s->arena, m, t->sections[i], wrap_w);
        MermaidSize size = mermaid_label_size(m, t->sections[i]);
        box_w = MAX(box_w, size.w + 2 * m.cell_w);
        section_h = MAX(section_h, size.h + m.line_h);
    }
    bool by_section = t->section_count > 0;
    // The slots: a period each, and one for a section that has none.
    u32 slot_of[MAX_PERIODS], first_slot[MAX_SECTIONS] = {0}, slot_count[MAX_SECTIONS] = {0};
    u32 slots = 0;
    i32 last_section = -1;
    for (u32 i = 0; i < t->period_count; i++) {
        i32 sec = t->periods[i].section;
        // Sections with no period before this one take a slot each.
        for (i32 e = last_section + 1; e < sec; e++) first_slot[e] = slots++, slot_count[e] = 1;
        if (sec >= 0 && sec != last_section) first_slot[sec] = slots;
        if (sec >= 0) slot_count[sec]++;
        last_section = MAX(last_section, sec);
        slot_of[i] = slots++;
    }
    for (i32 e = last_section + 1; e < (i32)t->section_count; e++)
        first_slot[e] = slots++, slot_count[e] = 1;

    MermaidPaint dim = mermaid_paint(MERMAID_TONE_DIM);
    f32 apart = m.cell_w * 2, event_gap = m.line_h * 0.5f;
    f32 section_room = by_section ? (t->down ? box_w + apart : section_h + m.line_h * 0.6f) : 0;
    // Where each slot starts along the timeline. Down the page, a row is as high as its period
    // or its events, whichever is higher.
    f32 *slot_at = arena_alloc_n(s->arena, f32, slots + 1);
    f32 *slot_len = arena_alloc_n(s->arena, f32, slots + 1);
    for (u32 k = 0; k < slots; k++) slot_len[k] = t->down ? period_h : box_w;
    if (t->down)
        for (u32 i = 0; i < t->period_count; i++)
            for (u32 k = 0; k < t->periods[i].event_count; k++)
                slot_len[slot_of[i]] =
                    MAX(slot_len[slot_of[i]],
                        mermaid_label_size(m, t->periods[i].events[k]).h + m.line_h * 0.6f);
    f32 at = 0;
    for (u32 k = 0; k < slots; k++) {
        slot_at[k] = at;
        at += slot_len[k] + (t->down ? m.line_h * 0.8f : apart);
    }

    for (u32 sec = 0; sec < t->section_count; sec++) {
        f32 from = slot_at[first_slot[sec]];
        u32 last = first_slot[sec] + slot_count[sec] - 1;
        f32 to = slot_at[last] + slot_len[last];
        Box b = t->down ? (Box){0, from, box_w, to - from} : (Box){from, 0, to - from, section_h};
        paint_box(s, b, t->sections[sec], sec, true, 0.6f, thin, MERMAID_BOLD);
    }
    f32 axis = t->down ? section_room + box_w + m.line_h * 1.2f
                       : section_room + period_h + m.line_h * 1.2f;
    MermaidPoint line[2] = {{t->down ? axis : -m.cell_w, t->down ? -m.line_h * 0.5f : axis},
                            {t->down ? axis : at + m.cell_w, t->down ? at + m.line_h : axis}};
    mermaid_link(s, line, 2, MERMAID_MARK_NONE, MERMAID_MARK_ARROW, dim, thin * 1.5f,
                 MERMAID_DASH_NONE);
    for (u32 i = 0; i < t->period_count; i++) {
        const Period *p = &t->periods[i];
        bool colored = !by_section || p->section >= 0;
        u32 color = by_section ? (u32)MAX(p->section, 0) : i;
        f32 slot = slot_at[slot_of[i]], len = slot_len[slot_of[i]];
        Box pb = t->down ? (Box){section_room, slot + (len - period_h) * 0.5f, box_w, period_h}
                         : (Box){slot, section_room, box_w, period_h};
        // The events, each after the one before, away from the axis.
        f32 next = axis + m.line_h * 1.2f;
        Box last = pb;
        Box *boxes = arena_alloc_n(s->arena, Box, p->event_count + 1);
        for (u32 k = 0; k < p->event_count; k++) {
            MermaidSize size = mermaid_label_size(m, p->events[k]);
            f32 h = size.h + m.line_h * 0.6f;
            boxes[k] = t->down ? (Box){next, slot + (len - h) * 0.5f, box_w, h}
                               : (Box){slot, next, box_w, h};
            next += (t->down ? box_w + apart : h + event_gap);
            last = boxes[k];
        }
        if (p->event_count) {
            if (t->down)
                mermaid_segment(s, pb.x + pb.w, pb.y + pb.h * 0.5f, last.x, pb.y + pb.h * 0.5f, dim,
                                thin, MERMAID_DASHED);
            else
                mermaid_segment(s, pb.x + pb.w * 0.5f, pb.y + pb.h, pb.x + pb.w * 0.5f, last.y, dim,
                                thin, MERMAID_DASHED);
        }
        paint_box(s, pb, p->name, color, colored, 0.45f, thin, MERMAID_BOLD);
        for (u32 k = 0; k < p->event_count; k++)
            paint_box(s, boxes[k], p->events[k], color, colored, 0.2f, thin, 0);
    }
    mermaid_finish(s, t->title);
    return true;
}
