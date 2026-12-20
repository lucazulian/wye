// User journeys (journey): the tasks of a journey from left to right, grouped in sections, each
// with a score from 1 to 5 shown as a face, and the actors who take part in it.
//
// Understood, as Mermaid 11 writes it: title (also from the front matter), accTitle and
// accDescr; "section Name"; tasks "Task name: 5: Alice, Bob", the actors optional; <br> in
// names. A score is any number: Mermaid draws one outside 1 to 5 off its scale, here it is
// held to the scale. Anything else is refused, and so is a task whose score is not a number.
//
// Layout, as Mermaid's: the actors listed on the left, each with a dot of its color; the
// sections as colored bands on top, over the cards of their tasks; each card has a dot for
// each of its actors on its top edge and a dashed line down to a face, set higher the better
// the score: smiling above 3, frowning below, straight at 3. An arrow along the bottom
// stands for the journey going on.
#include "text/mermaid_draw.h"

#include <math.h>
#include <string.h>

#define MAX_TASKS 200
#define MAX_SECTIONS 64
#define MAX_PEOPLE 32
#define WRAP_CELLS 22 // a card's label is wrapped at about this many columns

typedef struct Task {
    Str name;
    f32 score;
    i32 section;
    u64 people; // a bit per actor
} Task;

typedef struct Journey {
    Task tasks[MAX_TASKS];
    Str sections[MAX_SECTIONS];
    Str people[MAX_PEOPLE];
    u32 task_count, section_count, people_count;
    Str title;
} Journey;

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
            continue; // mutate: ignore: without it the same word is read, or an empty one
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

static i32 person_of(Journey *j, Str name) {
    for (u32 i = 0; i < j->people_count; i++)
        if (str_eq(j->people[i], name)) return (i32)i;
    if (j->people_count >= MAX_PEOPLE) return -1;
    j->people[j->people_count] = name;
    return (i32)j->people_count++;
}

// "Task name: 5: Alice, Bob".
static bool read_task(Arena *arena, Journey *j, Str line) {
    Str name, data, score_text, people = {0};
    if (!mermaid_split(line, S(":"), &name, &data) || !name.len) return false;
    if (!mermaid_split(data, S(":"), &score_text, &people)) score_text = data;
    f64 score;
    if (!mermaid_number(score_text, &score) || j->task_count >= MAX_TASKS) return false;
    Task *t = &j->tasks[j->task_count++];
    *t = (Task){.name = mermaid_label(arena, name),
                .score = (f32)CLAMP(score, 1, 5),
                .section = (i32)j->section_count - 1};
    for (usize at = 0; at <= people.len;) { // mutate: ignore: at == len only reads an empty name
        usize comma = str_find_char(str_sub(people, at, people.len), ',');
        usize end = comma == STR_NPOS ? people.len : at + comma;
        Str who = str_trim(str_sub(people, at, end));
        at = end + 1;
        if (!who.len) continue;
        i32 p = person_of(j, mermaid_label(arena, who));
        if (p < 0) return false;
        t->people |= 1ull << p;
    }
    return true;
}

static bool read_journey(Arena *arena, const MermaidSource *src, Journey *j) {
    if (src->head.len) return false;
    for (u32 i = 0; i < src->count; i++) {
        Str line = src->lines[i].text, title = {0};
        if (mermaid_common_line(line, &title)) {
            if (title.len) j->title = mermaid_label(arena, title);
            continue;
        }
        if (mermaid_word(line, "section", NULL)) {
            if (j->section_count >= MAX_SECTIONS) return false;
            j->sections[j->section_count++] = mermaid_label(arena, mermaid_rest(line, 7));
            continue;
        }
        if (!read_task(arena, j, line)) return false;
    }
    return j->task_count > 0;
}

// The face of a score: a disc with two eyes, and a mouth that smiles above 3 and frowns below.
static void paint_face(MermaidScene *s, f32 cx, f32 cy, f32 r, f32 score, f32 thin) {
    MermaidPaint ink = mermaid_paint(MERMAID_TONE_TEXT);
    mermaid_ellipse(s, cx - r, cy - r, 2 * r, 2 * r, mermaid_paint(MERMAID_TONE_NOTE),
                    mermaid_paint(MERMAID_TONE_DIM), thin);
    f32 eye = MAX(r * 0.12f, 1.5f);
    for (i32 side = -1; side <= 1; side += 2)
        mermaid_rect(s, cx + (f32)side * r * 0.35f - eye, cy - r * 0.25f - eye, 2 * eye, 2 * eye,
                     ink, mermaid_paint(MERMAID_TONE_NONE), 0, eye);
    f32 w = r * 0.45f;
    if (score == 3) {
        mermaid_segment(s, cx - w, cy + r * 0.35f, cx + w, cy + r * 0.35f, ink, thin,
                        MERMAID_DASH_NONE);
        return;
    }
    bool smile = score > 3;
    f32 ends = cy + (smile ? r * 0.2f : r * 0.55f), bend = cy + (smile ? r * 0.65f : r * 0.1f);
    MermaidPoint p[12];
    mermaid_bezier((MermaidPoint){cx - w, ends}, (MermaidPoint){cx - w * 0.4f, bend},
                   (MermaidPoint){cx + w * 0.4f, bend}, (MermaidPoint){cx + w, ends}, p, 12);
    mermaid_line(s, p, 12, ink, thin, MERMAID_DASH_NONE);
}

bool mermaid_draw_journey(MermaidScene *s, const MermaidSource *src) {
    Journey *j = arena_alloc(s->arena, Journey);
    j->title = src->title;
    if (!read_journey(s->arena, src, j))
        return false; // mutate: ignore: mermaid_draw refuses an empty scene
    MermaidMetrics m = s->m;
    f32 thin = MAX(1, roundf(m.line_h / 13));
    MermaidPaint text = mermaid_paint(MERMAID_TONE_TEXT), none = mermaid_paint(MERMAID_TONE_NONE),
                 dim = mermaid_paint(MERMAID_TONE_DIM), page = mermaid_paint(MERMAID_TONE_PAGE);

    // Cards all as wide as the widest label, wrapped; bands as high as the highest section.
    f32 card_w = 12 * m.cell_w, card_h = 0, band_h = 0;
    for (u32 i = 0; i < j->task_count; i++) {
        j->tasks[i].name = wrap(s->arena, m, j->tasks[i].name, WRAP_CELLS * m.cell_w);
        MermaidSize t = mermaid_label_size(m, j->tasks[i].name);
        card_w = MAX(card_w, t.w + 2 * m.cell_w);
        card_h = MAX(card_h, t.h + m.line_h * 1.4f);
    }
    for (u32 i = 0; i < j->section_count; i++) {
        j->sections[i] = wrap(s->arena, m, j->sections[i], card_w - 2 * m.cell_w);
        band_h = MAX(band_h, mermaid_label_size(m, j->sections[i]).h + m.line_h * 0.8f);
    }
    f32 legend_w = 0, dot = m.line_h * 0.35f;
    for (u32 i = 0; i < j->people_count; i++)
        legend_w = MAX(legend_w, mermaid_text_width(m, j->people[i]) + 2 * dot + 2 * m.cell_w);

    f32 x0 = legend_w > 0 ? legend_w + m.gap : 0, step_x = card_w + m.cell_w * 1.5f;
    f32 card_y = band_h > 0 ? band_h + m.line_h * 0.8f : m.line_h * 0.5f;
    f32 face_r = m.line_h * 0.75f, face_step = m.line_h * 1.6f;
    f32 faces_top = card_y + card_h + m.line_h * 1.5f + face_r;
    f32 axis_y = faces_top + 4 * face_step + face_r + m.line_h * 1.2f;
    f32 right = x0 + (f32)j->task_count * step_x - m.cell_w * 1.5f;

    // The actors, on the left.
    for (u32 i = 0; i < j->people_count; i++) {
        f32 y = card_y + (f32)i * m.line_h * 1.4f;
        mermaid_rect(s, 0, y + m.line_h * 0.5f - dot, 2 * dot, 2 * dot, mermaid_series(i + 6, 1),
                     none, 0, dot);
        mermaid_text(s, 2 * dot + m.cell_w, y, j->people[i], MERMAID_LEFT, 0, text);
    }
    // The sections, each over the run of tasks that follows it.
    for (u32 i = 0; i < j->task_count;) {
        u32 end = i;
        while (end < j->task_count && j->tasks[end].section == j->tasks[i].section) end++;
        i32 sec = j->tasks[i].section;
        if (sec >= 0) {
            f32 bx = x0 + (f32)i * step_x, bw = (f32)(end - i) * step_x - m.cell_w * 1.5f;
            mermaid_rect(s, bx, 0, bw, band_h, mermaid_series((u32)sec, 0.55f),
                         mermaid_series((u32)sec, 1), thin, m.line_h * 0.2f);
            mermaid_label_at(s, bx + bw * 0.5f, band_h * 0.5f, j->sections[sec], MERMAID_CENTER,
                             MERMAID_BOLD, text);
        }
        i = end;
    }
    // The tasks: a card, its actors' dots, the line down to its face.
    for (u32 i = 0; i < j->task_count; i++) {
        const Task *t = &j->tasks[i];
        f32 x = x0 + (f32)i * step_x, cx = x + card_w * 0.5f;
        f32 face_y = faces_top + (5 - t->score) * face_step;
        mermaid_segment(s, cx, card_y + card_h, cx, face_y - face_r, dim, thin, MERMAID_DASHED);
        MermaidPaint fill = t->section >= 0 ? mermaid_series((u32)t->section, 0.3f)
                                            : mermaid_paint(MERMAID_TONE_NODE);
        MermaidPaint edge =
            t->section >= 0 ? mermaid_series((u32)t->section, 1) : mermaid_paint(MERMAID_TONE_EDGE);
        mermaid_rect(s, x, card_y, card_w, card_h, page, none, 0, m.line_h * 0.2f);
        mermaid_rect(s, x, card_y, card_w, card_h, fill, edge, thin, m.line_h * 0.2f);
        mermaid_label_at(s, cx, card_y + card_h * 0.5f + m.line_h * 0.2f, t->name, MERMAID_CENTER,
                         0, text);
        u32 shown = 0;
        for (u32 p = 0; p < j->people_count; p++) {
            if (!(t->people >> p & 1)) continue;
            f32 dx = x + m.cell_w + (f32)shown++ * (2 * dot + m.cell_w * 0.5f);
            if (dx + 2 * dot > x + card_w) break;
            mermaid_rect(s, dx, card_y - dot, 2 * dot, 2 * dot, mermaid_series(p + 6, 1), page,
                         thin, dot);
        }
        paint_face(s, cx, face_y, face_r, t->score, thin);
    }
    MermaidPoint axis[2] = {{x0, axis_y}, {right + m.cell_w * 2, axis_y}};
    mermaid_link(s, axis, 2, MERMAID_MARK_NONE, MERMAID_MARK_ARROW, dim, thin * 1.5f,
                 MERMAID_DASH_NONE);
    mermaid_finish(s, j->title);
    return true;
}
