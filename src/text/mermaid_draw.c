#include "text/mermaid_draw.h"

#include "base/css_color.h"
#include "base/grapheme.h"
#include "base/utf8.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI_F 3.14159265f

f32 mermaid_text_width(MermaidMetrics m, Str text) {
    u32 cells = 0;
    for (usize at = 0; at < text.len;) {
        usize next = grapheme_next(text, at);
        if (next <= at) break; // mutate: ignore: grapheme_next always moves on
        cells += grapheme_width(str_sub(text, at, next));
        at = next;
    }
    return (f32)cells * m.cell_w;
}

// --- the source -----------------------------------------------------------------------------

static bool is_blank(char c) {
    return c == ' ' || c == '\t';
}

bool mermaid_word(Str line, const char *word, const char *after) {
    usize n = strlen(word);
    if (line.len < n || memcmp(line.ptr, word, n)) return false;
    if (line.len == n || is_blank(line.ptr[n])) return true;
    return after && strchr(after, line.ptr[n]);
}

Str mermaid_rest(Str line, usize n) {
    return str_trim(str_sub(line, MIN(n, line.len), line.len));
}

bool mermaid_split(Str line, Str sep, Str *left, Str *right) {
    usize at = str_find(line, sep);
    if (at == STR_NPOS) return false;
    *left = str_trim(str_sub(line, 0, at));
    *right = str_trim(str_sub(line, at + sep.len, line.len));
    return true;
}

bool mermaid_number(Str text, f64 *out) {
    text = str_trim(text);
    if (!text.len || text.len > 48) return false;
    char buf[64];
    bool digit = false;
    for (usize i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (c >= '0' && c <= '9')
            digit = true;
        else if (c != '.' && c != '-' && c != '+' && c != 'e' && c != 'E')
            return false;
        buf[i] = c;
    }
    if (!digit) return false;
    buf[text.len] = 0;
    char *end = NULL;
    f64 v = strtod(buf, &end);
    if (end != buf + text.len || !isfinite(v)) return false;
    *out = v;
    return true;
}

Str mermaid_number_text(Arena *arena, f64 value, u32 decimals) {
    char buf[64];
    snprintf(buf, sizeof buf, "%.*f", (int)MIN(decimals, 6), value);
    usize n = strlen(buf);
    if (strchr(buf, '.')) {
        while (n > 0 && buf[n - 1] == '0') n--;
        if (n > 0 && buf[n - 1] == '.') n--;
    }
    buf[n] = 0;
    if (!strcmp(buf, "-0")) return str_dup(arena, S("0"));
    return str_dup(arena, (Str){buf, n});
}

void mermaid_accessibility(Arena *arena, Str source, Str *title, Str *description) {
    *title = *description = S("");
    if (source.len > MERMAID_MAX_SOURCE) return; // not drawn either
    bool in_block = false;
    usize at = 0;
    while (at < source.len) {
        usize end = str_find_char(str_sub(source, at, source.len), '\n');
        end = end == STR_NPOS ? source.len : at + end;
        Str line = str_trim(str_sub(source, at, end));
        at = end + 1;
        if (in_block) {
            usize close = str_find_char(line, '}');
            Str part = str_trim(close == STR_NPOS ? line : str_sub(line, 0, close));
            if (part.len)
                *description = description->len ? str_fmt(arena, "%.*s %.*s", STR_ARG(*description),
                                                          STR_ARG(part))
                                                : str_dup(arena, part);
            in_block = close == STR_NPOS;
            continue;
        }
        if (mermaid_word(line, "accTitle", ":")) {
            usize colon = str_find_char(line, ':');
            if (colon != STR_NPOS)
                *title = str_dup(arena, str_trim(str_sub(line, colon + 1, line.len)));
        } else if (mermaid_word(line, "accDescr", ":{")) {
            usize colon = str_find_char(line, ':'), open = str_find_char(line, '{');
            if (open != STR_NPOS && (colon == STR_NPOS || open < colon)) {
                usize close = str_find_char(line, '}');
                Str part = str_trim(str_sub(line, open + 1, close == STR_NPOS ? line.len : close));
                *description = str_dup(arena, part);
                in_block = close == STR_NPOS;
            } else if (colon != STR_NPOS) {
                *description = str_dup(arena, str_trim(str_sub(line, colon + 1, line.len)));
            }
        }
    }
}

bool mermaid_common_line(Str line, Str *title) {
    if (mermaid_word(line, "accTitle", ":") || mermaid_word(line, "accDescr", ":{")) return true;
    if (mermaid_word(line, "title", NULL)) {
        if (title) *title = mermaid_rest(line, 5);
        return true;
    }
    return false;
}

static u32 indent_of(Str raw) {
    u32 n = 0;
    for (usize i = 0; i < raw.len && is_blank(raw.ptr[i]); i++) n += raw.ptr[i] == '\t' ? 4 : 1;
    return n;
}

// The front matter's title: "title: Text", unquoted.
static Str front_title(Str line) {
    if (!str_starts_with(line, S("title:"))) return (Str){0};
    Str t = mermaid_rest(line, 6);
    if (t.len >= 2 && (t.ptr[0] == '"' || t.ptr[0] == '\'') && t.ptr[t.len - 1] == t.ptr[0])
        t = str_sub(t, 1, t.len - 1);
    return t;
}

// The lines of a source: the front matter read for its title, directives (%%{...}%%),
// comments, accDescr { ... } and blank lines left out. The first line is the kind's.
static u32 split_lines(Arena *arena, Str source, MermaidSourceLine **out, Str *title) {
    u32 cap = 1;
    for (usize i = 0; i < source.len; i++) cap += source.ptr[i] == '\n';
    MermaidSourceLine *lines = arena_alloc_n(arena, MermaidSourceLine, cap);
    u32 count = 0, number = 0;
    bool in_front = false, front_done = false, in_directive = false, in_descr = false;
    for (usize at = 0; at <= source.len; number++) {
        usize end = at;
        while (end < source.len && source.ptr[end] != '\n') end++;
        Str raw = str_sub(source, at, end);
        if (raw.len && raw.ptr[raw.len - 1] == '\r') raw.len--;
        at = end + 1;
        Str text = str_trim(raw);
        if (in_front) {
            if (str_eq(text, S("---")))
                in_front = false;
            else if (!indent_of(raw) && front_title(text).len)
                *title = front_title(text);
            continue;
        }
        if (in_directive) {
            if (str_find(text, S("}%%")) != STR_NPOS) in_directive = false;
            continue;
        }
        if (in_descr) {
            if (str_find_char(text, '}') != STR_NPOS) in_descr = false;
            continue;
        }
        if (!text.len) continue;
        if (!front_done && !count && str_eq(text, S("---"))) {
            in_front = front_done = true;
            continue;
        }
        front_done = true;
        if (str_starts_with(text, S("%%{"))) {
            in_directive = str_find(text, S("}%%")) == STR_NPOS;
            continue;
        }
        if (str_starts_with(text, S("%%"))) continue;
        if (mermaid_word(text, "accDescr", "{") && str_find_char(text, '{') != STR_NPOS &&
            str_find_char(text, '}') == STR_NPOS) {
            in_descr = true;
            continue;
        }
        lines[count++] = (MermaidSourceLine){text, indent_of(raw), number};
        if (end >= source.len) break;
    }
    *out = lines;
    return count;
}

// --- labels ---------------------------------------------------------------------------------

typedef struct Entity {
    const char *name;
    u32 cp;
} Entity;

static const Entity k_entities[] = {
    {"quot", '"'},     {"amp", '&'},      {"lt", '<'},      {"gt", '>'},        {"apos", '\''},
    {"nbsp", ' '},     {"copy", 0xa9},    {"reg", 0xae},    {"deg", 0xb0},      {"hellip", 0x2026},
    {"ndash", 0x2013}, {"mdash", 0x2014}, {"rarr", 0x2192}, {"larr", 0x2190},   {"infin", 0x221e},
    {"times", 0xd7},   {"middot", 0xb7},  {"bull", 0x2022}, {"hearts", 0x2665}, {"euro", 0x20ac},
};

// An entity at the start of `s` (after its # or &): the code point and its length up to and
// with the semicolon, or 0.
static usize entity_at(Str s, u32 *cp) {
    usize semi = str_find_char(str_sub(s, 0, MIN(s.len, 12)), ';');
    if (semi == STR_NPOS || semi == 0) return 0;
    Str name = str_sub(s, 0, semi);
    if (name.ptr[0] == '#') name = str_sub(name, 1, name.len); // &#35;
    if (!name.len) return 0;
    bool hex = name.ptr[0] == 'x' || name.ptr[0] == 'X';
    u32 v = 0;
    bool digits = name.len > (hex ? 1u : 0u);
    for (usize i = hex ? 1 : 0; i < name.len && digits; i++) {
        char c = name.ptr[i];
        u32 d = c >= '0' && c <= '9'          ? (u32)(c - '0')
                : hex && c >= 'a' && c <= 'f' ? (u32)(c - 'a' + 10)
                : hex && c >= 'A' && c <= 'F' ? (u32)(c - 'A' + 10)
                                              : 99;
        if (d == 99)
            digits = false;
        else
            v = v * (hex ? 16 : 10) + d;
        if (v > 0x10ffff) digits = false;
    }
    if (digits) {
        if (!v || (v >= 0xd800 && v <= 0xdfff)) return 0;
        *cp = v;
        return semi + 1;
    }
    for (usize i = 0; i < ARRAY_LEN(k_entities); i++)
        if (str_eq(name, str_from_cstr(k_entities[i].name))) {
            *cp = k_entities[i].cp;
            return semi + 1;
        }
    return 0;
}

// A tag at the start of `s`: its length, or 0. A <br> in any of its spellings is told apart.
static usize tag_at(Str s, bool *is_break) {
    if (s.len < 3 || s.ptr[0] != '<') return 0;
    char c = s.ptr[1];
    bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '/';
    if (!letter) return 0;
    usize close = str_find_char(str_sub(s, 0, MIN(s.len, 40)), '>');
    if (close == STR_NPOS) return 0;
    Str inner = str_sub(s, 1, close);
    *is_break = inner.len >= 2 && (inner.ptr[0] == 'b' || inner.ptr[0] == 'B') &&
                (inner.ptr[1] == 'r' || inner.ptr[1] == 'R') &&
                (inner.len == 2 || inner.ptr[2] == '/' || inner.ptr[2] == ' ');
    return close + 1;
}

Str mermaid_label(Arena *arena, Str raw) {
    raw = str_trim(raw);
    if (raw.len >= 2 && raw.ptr[0] == '"' && raw.ptr[raw.len - 1] == '"')
        raw = str_trim(str_sub(raw, 1, raw.len - 1));
    bool markdown = raw.len >= 2 && raw.ptr[0] == '`' && raw.ptr[raw.len - 1] == '`';
    if (markdown) raw = str_trim(str_sub(raw, 1, raw.len - 1));
    // Four bytes for an entity's character at most, which is never longer than the entity.
    char *out = arena_push(arena, raw.len + 1, 1);
    usize n = 0, line_start = 0;
    for (usize i = 0; i < raw.len; i++) {
        char c = raw.ptr[i];
        Str rest = str_sub(raw, i, raw.len);
        bool is_break = false;
        usize tag = tag_at(rest, &is_break);
        bool newline = is_break || c == '\n' ||
                       (c == '\\' && i + 1 < raw.len && raw.ptr[i + 1] == 'n' && markdown);
        if (newline) {
            while (n > line_start && out[n - 1] == ' ') n--;
            out[n++] = '\n';
            line_start = n;
            i += tag ? tag - 1 : c == '\\' ? 1 : 0;
            continue;
        }
        if (tag) {
            i += tag - 1;
            continue;
        }
        if (markdown && (c == '*' || c == '_')) continue;
        u32 cp = 0;
        usize ent = (c == '#' || c == '&') ? entity_at(str_sub(raw, i + 1, raw.len), &cp) : 0;
        u8 enc[4];
        u32 len = 1;
        if (ent) {
            len = utf8_encode(cp, enc);
            i += ent;
        } else {
            enc[0] = (u8)(c == '\t' || c == '\r' ? ' ' : c);
        }
        if (n - line_start + len > MERMAID_MAX_LABEL) continue;
        memcpy(out + n, enc, len);
        n += len;
    }
    while (n > line_start && out[n - 1] == ' ') n--;
    Str label = {out, n};
    // A cut may have fallen inside a character: drop the pieces of one.
    if (!utf8_valid(label)) {
        usize w = 0;
        for (usize r = 0; r < n;) {
            u32 cp;
            bool valid;
            u32 step = utf8_decode((const u8 *)out + r, n - r, &cp, &valid);
            if (!step) step = 1;
            if (valid) memmove(out + w, out + r, step), w += step;
            r += step;
        }
        label.len = w;
    }
    return label;
}

u32 mermaid_label_lines(Str label, Str *lines, u32 cap) {
    u32 count = 0;
    usize start = 0;
    for (usize i = 0; i <= label.len && count < cap; i++) {
        if (i < label.len && label.ptr[i] != '\n') continue;
        lines[count++] = str_sub(label, start, i);
        start = i + 1;
    }
    return count;
}

// --- colors and styles ----------------------------------------------------------------------

static const struct {
    const char *name;
    u32 rgb;
} k_color_names[] = {
    {"black", 0x000000},      {"white", 0xffffff},       {"red", 0xff0000},
    {"green", 0x008000},      {"blue", 0x0000ff},        {"yellow", 0xffff00},
    {"orange", 0xffa500},     {"purple", 0x800080},      {"pink", 0xffc0cb},
    {"gray", 0x808080},       {"grey", 0x808080},        {"brown", 0xa52a2a},
    {"cyan", 0x00ffff},       {"magenta", 0xff00ff},     {"lime", 0x00ff00},
    {"navy", 0x000080},       {"teal", 0x008080},        {"olive", 0x808000},
    {"maroon", 0x800000},     {"silver", 0xc0c0c0},      {"aqua", 0x00ffff},
    {"fuchsia", 0xff00ff},    {"gold", 0xffd700},        {"coral", 0xff7f50},
    {"salmon", 0xfa8072},     {"tomato", 0xff6347},      {"crimson", 0xdc143c},
    {"indigo", 0x4b0082},     {"violet", 0xee82ee},      {"orchid", 0xda70d6},
    {"plum", 0xdda0dd},       {"lavender", 0xe6e6fa},    {"beige", 0xf5f5dc},
    {"ivory", 0xfffff0},      {"khaki", 0xf0e68c},       {"tan", 0xd2b48c},
    {"chocolate", 0xd2691e},  {"sienna", 0xa0522d},      {"peru", 0xcd853f},
    {"turquoise", 0x40e0d0},  {"skyblue", 0x87ceeb},     {"steelblue", 0x4682b4},
    {"royalblue", 0x4169e1},  {"dodgerblue", 0x1e90ff},  {"lightblue", 0xadd8e6},
    {"darkblue", 0x00008b},   {"lightgreen", 0x90ee90},  {"darkgreen", 0x006400},
    {"seagreen", 0x2e8b57},   {"forestgreen", 0x228b22}, {"lightgray", 0xd3d3d3},
    {"lightgrey", 0xd3d3d3},  {"darkgray", 0xa9a9a9},    {"darkgrey", 0xa9a9a9},
    {"dimgray", 0x696969},    {"darkred", 0x8b0000},     {"darkorange", 0xff8c00},
    {"hotpink", 0xff69b4},    {"deeppink", 0xff1493},    {"lightyellow", 0xffffe0},
    {"lightpink", 0xffb6c1},  {"wheat", 0xf5deb3},       {"slategray", 0x708090},
    {"whitesmoke", 0xf5f5f5}, {"gainsboro", 0xdcdcdc},   {"mintcream", 0xf5fffa},
    {"honeydew", 0xf0fff0},   {"aliceblue", 0xf0f8ff},   {"lemonchiffon", 0xfffacd},
};

bool mermaid_color(Str text, u32 *rgb) {
    text = str_trim(text);
    if (!text.len) return false;
    CssColor c;
    usize used = css_color_parse(text, &c);
    if (used && used == text.len) {
        *rgb = (u32)c.r << 16 | (u32)c.g << 8 | c.b;
        return true;
    }
    for (usize i = 0; i < ARRAY_LEN(k_color_names); i++) {
        Str name = str_from_cstr(k_color_names[i].name);
        if (name.len != text.len) continue;
        bool same = true;
        for (usize k = 0; k < name.len && same; k++) {
            char ch = text.ptr[k];
            same = (ch >= 'A' && ch <= 'Z' ? ch + 32 : ch) == name.ptr[k];
        }
        if (same) {
            *rgb = k_color_names[i].rgb;
            return true;
        }
    }
    return false;
}

void mermaid_style_read(Str css, MermaidStyle *style) {
    usize at = 0;
    while (at < css.len) {
        // A declaration ends at a comma or semicolon that is not inside parentheses.
        usize end = at;
        int depth = 0;
        while (end < css.len && (depth > 0 || (css.ptr[end] != ',' && css.ptr[end] != ';'))) {
            depth += css.ptr[end] == '(' ? 1 : css.ptr[end] == ')' ? -1 : 0;
            if (depth < 0) depth = 0;
            end++;
        }
        Str decl = str_sub(css, at, end), key, value;
        at = end + 1;
        if (!mermaid_split(decl, S(":"), &key, &value)) continue;
        if (str_ends_with(value, S("!important")))
            value = str_trim(str_sub(value, 0, value.len - 10));
        u32 rgb;
        if (str_eq(key, S("fill")) || str_eq(key, S("background")) ||
            str_eq(key, S("background-color"))) {
            if (mermaid_color(value, &rgb)) style->has_fill = true, style->fill = rgb;
        } else if (str_eq(key, S("stroke")) || str_eq(key, S("border-color"))) {
            if (mermaid_color(value, &rgb)) style->has_stroke = true, style->stroke = rgb;
        } else if (str_eq(key, S("color"))) {
            if (mermaid_color(value, &rgb)) style->has_color = true, style->color = rgb;
        } else if (str_eq(key, S("stroke-width"))) {
            Str num = value;
            if (str_ends_with(num, S("px"))) num = str_sub(num, 0, num.len - 2);
            f64 w;
            if (mermaid_number(num, &w) && w >= 0 && w <= 20)
                style->has_width = true, style->stroke_w = (f32)w;
        } else if (str_eq(key, S("stroke-dasharray"))) {
            style->dashed = !str_eq(value, S("0")) && !str_eq(value, S("none"));
        } else if (str_eq(key, S("font-weight"))) {
            f64 weight = 0;
            style->bold = str_eq(value, S("bold")) || str_eq(value, S("bolder")) ||
                          (mermaid_number(value, &weight) && weight >= 600);
        } else if (str_eq(key, S("font-style"))) {
            style->italic = str_eq(value, S("italic")) || str_eq(value, S("oblique"));
        }
    }
}

void mermaid_style_apply(const MermaidStyle *style, MermaidItem *item) {
    if (!item) return;
    if (item->kind == MERMAID_ITEM_TEXT) {
        if (style->has_color) item->fill = mermaid_rgb(style->color);
        if (style->bold) item->font |= MERMAID_BOLD;
        if (style->italic) item->font |= MERMAID_ITALIC;
        return;
    }
    if (style->has_fill && item->kind != MERMAID_ITEM_LINE) item->fill = mermaid_rgb(style->fill);
    if (style->has_stroke) item->stroke = mermaid_rgb(style->stroke);
    if (style->has_width) item->stroke_w = style->stroke_w;
    if (style->dashed) item->dash = MERMAID_DASHED;
}

// --- painting -------------------------------------------------------------------------------

MermaidPaint mermaid_paint(u8 tone) {
    return (MermaidPaint){.tone = tone, .alpha = 1};
}

MermaidPaint mermaid_paint_alpha(u8 tone, f32 alpha) {
    return (MermaidPaint){.tone = tone, .alpha = alpha};
}

MermaidPaint mermaid_series(u32 index, f32 alpha) {
    return (MermaidPaint){
        .tone = MERMAID_TONE_SERIES, .series = (u8)(index % MERMAID_SERIES), .alpha = alpha};
}

MermaidPaint mermaid_rgb(u32 rgb) {
    return (MermaidPaint){.tone = MERMAID_TONE_RGB, .rgb = rgb & 0xffffff, .alpha = 1};
}

static MermaidItem *new_item(MermaidScene *s, u8 kind) {
    if (s->item_count >= MERMAID_MAX_ITEMS) {
        s->full = true;
        return NULL;
    }
    if (s->item_count == s->item_cap) {
        u32 cap = MIN(MAX(s->item_cap * 2, 256u), (u32)MERMAID_MAX_ITEMS);
        MermaidItem *items = arena_alloc_n(s->arena, MermaidItem, cap);
        if (s->item_count) memcpy(items, s->items, s->item_count * sizeof *items);
        s->items = items;
        s->item_cap = cap;
    }
    MermaidItem *it = &s->items[s->item_count++];
    *it = (MermaidItem){.kind = kind};
    return it;
}

// Room for n points more: where they go, or NULL when the scene is full.
static MermaidPoint *new_points(MermaidScene *s, u32 n) {
    if (n > MERMAID_MAX_POINTS - s->point_count) {
        s->full = true;
        return NULL;
    }
    if (s->point_count + n > s->point_cap) {
        u32 cap = MAX(s->point_cap * 2, 1024u);
        while (cap < s->point_count + n) cap *= 2;
        cap = MIN(cap, (u32)MERMAID_MAX_POINTS);
        MermaidPoint *points = arena_alloc_n(s->arena, MermaidPoint, cap);
        if (s->point_count) memcpy(points, s->points, s->point_count * sizeof *points);
        s->points = points;
        s->point_cap = cap;
    }
    MermaidPoint *p = &s->points[s->point_count];
    s->point_count += n;
    return p;
}

MermaidItem *mermaid_rect(MermaidScene *s, f32 x, f32 y, f32 w, f32 h, MermaidPaint fill,
                          MermaidPaint stroke, f32 stroke_w, f32 radius) {
    MermaidItem *it = new_item(s, MERMAID_ITEM_RECT);
    if (!it) return NULL;
    it->x = x, it->y = y, it->w = MAX(w, 0), it->h = MAX(h, 0);
    it->fill = fill;
    it->stroke = stroke;
    it->stroke_w = stroke_w;
    it->radius = radius;
    return it;
}

static MermaidItem *with_points(MermaidScene *s, u8 kind, const MermaidPoint *p, u32 n) {
    if (!n) return NULL;
    MermaidPoint *to = new_points(s, n);
    if (!to) return NULL;
    MermaidItem *it = new_item(s, kind);
    if (!it) return NULL;
    memcpy(to, p, n * sizeof *p);
    it->first = (u32)(to - s->points);
    it->count = n;
    return it;
}

MermaidItem *mermaid_line(MermaidScene *s, const MermaidPoint *p, u32 n, MermaidPaint stroke,
                          f32 width, u8 dash) {
    MermaidItem *it = with_points(s, MERMAID_ITEM_LINE, p, n);
    if (!it) return NULL;
    it->stroke = stroke;
    it->stroke_w = width;
    it->dash = dash;
    return it;
}

MermaidItem *mermaid_segment(MermaidScene *s, f32 x0, f32 y0, f32 x1, f32 y1, MermaidPaint stroke,
                             f32 width, u8 dash) {
    MermaidPoint p[2] = {{x0, y0}, {x1, y1}};
    return mermaid_line(s, p, 2, stroke, width, dash);
}

MermaidItem *mermaid_polygon(MermaidScene *s, const MermaidPoint *p, u32 n, MermaidPaint fill,
                             MermaidPaint stroke, f32 stroke_w) {
    if (n < 3) return NULL;
    MermaidItem *it = with_points(s, MERMAID_ITEM_POLYGON, p, n);
    if (!it) return NULL;
    it->fill = fill;
    it->stroke = stroke;
    it->stroke_w = stroke_w;
    return it;
}

MermaidItem *mermaid_strip(MermaidScene *s, const MermaidPoint *p, u32 n, MermaidPaint fill) {
    if (n < 4) return NULL;
    MermaidItem *it = with_points(s, MERMAID_ITEM_STRIP, p, n & ~1u);
    if (!it) return NULL;
    it->fill = fill;
    return it;
}

MermaidItem *mermaid_text(MermaidScene *s, f32 x, f32 y, Str text, u8 align, u8 font,
                          MermaidPaint color) {
    if (!text.len) return NULL;
    MermaidItem *it = new_item(s, MERMAID_ITEM_TEXT);
    if (!it) return NULL;
    it->x = x, it->y = y;
    it->w = mermaid_text_width(s->m, text);
    it->h = s->m.line_h;
    it->text = text;
    it->align = align;
    it->font = font;
    it->fill = color;
    return it;
}

#define MAX_LABEL_LINES 32

MermaidSize mermaid_label_size(MermaidMetrics m, Str label) {
    Str lines[MAX_LABEL_LINES];
    u32 n = mermaid_label_lines(label, lines, MAX_LABEL_LINES);
    MermaidSize size = {0, (f32)n * m.line_h};
    for (u32 i = 0; i < n; i++) size.w = MAX(size.w, mermaid_text_width(m, lines[i]));
    return size;
}

void mermaid_label_at(MermaidScene *s, f32 cx, f32 cy, Str label, u8 align, u8 font,
                      MermaidPaint color) {
    Str lines[MAX_LABEL_LINES];
    u32 n = mermaid_label_lines(label, lines, MAX_LABEL_LINES);
    f32 top = cy - (f32)n * s->m.line_h * 0.5f;
    for (u32 i = 0; i < n; i++)
        mermaid_text(s, cx, top + (f32)i * s->m.line_h, lines[i], align, font, color);
}

void mermaid_label_patch(MermaidScene *s, f32 cx, f32 cy, Str label, MermaidPaint color) {
    if (!label.len) return;
    MermaidSize size = mermaid_label_size(s->m, label);
    f32 pad = s->m.cell_w * 0.5f;
    mermaid_rect(s, cx - size.w * 0.5f - pad, cy - size.h * 0.5f, size.w + 2 * pad, size.h,
                 mermaid_paint(MERMAID_TONE_PAGE), mermaid_paint(MERMAID_TONE_NONE), 0, 2);
    mermaid_label_at(s, cx, cy, label, MERMAID_CENTER, 0, color);
}

void mermaid_ellipse(MermaidScene *s, f32 x, f32 y, f32 w, f32 h, MermaidPaint fill,
                     MermaidPaint stroke, f32 stroke_w) {
    enum { N = 64 };
    MermaidPoint p[N];
    for (u32 i = 0; i < N; i++) {
        f32 a = 2 * PI_F * (f32)i / N;
        p[i] = (MermaidPoint){x + w * 0.5f + w * 0.5f * sinf(a), y + h * 0.5f - h * 0.5f * cosf(a)};
    }
    mermaid_polygon(s, p, N, fill, stroke, stroke_w);
}

void mermaid_wedge(MermaidScene *s, f32 cx, f32 cy, f32 r, f32 a0, f32 a1, MermaidPaint fill,
                   MermaidPaint stroke, f32 stroke_w) {
    if (a1 - a0 >= 2 * PI_F - 1e-4f) {
        mermaid_ellipse(s, cx - r, cy - r, 2 * r, 2 * r, fill, stroke, stroke_w);
        return;
    }
    // A point every three degrees at most, and at least two along the arc.
    u32 steps = (u32)CLAMP(ceilf((a1 - a0) / (PI_F / 60)), 2, 120);
    MermaidPoint p[122];
    p[0] = (MermaidPoint){cx, cy};
    for (u32 i = 0; i <= steps; i++) {
        f32 a = a0 + (a1 - a0) * (f32)i / (f32)steps;
        p[i + 1] = (MermaidPoint){cx + r * sinf(a), cy - r * cosf(a)};
    }
    mermaid_polygon(s, p, steps + 2, fill, stroke, stroke_w);
}

void mermaid_bezier(MermaidPoint p0, MermaidPoint p1, MermaidPoint p2, MermaidPoint p3,
                    MermaidPoint *out, u32 n) {
    for (u32 i = 0; i < n; i++) {
        f32 t = n > 1 ? (f32)i / (f32)(n - 1) : 0, u = 1 - t;
        f32 a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
        out[i] = (MermaidPoint){a * p0.x + b * p1.x + c * p2.x + d * p3.x,
                                a * p0.y + b * p1.y + c * p2.y + d * p3.y};
    }
}

// --- marks ----------------------------------------------------------------------------------

// Draws a mark whose tip is at `tip`, on a line that comes from `from`. Returns how far back
// from the tip the line should stop.
static f32 draw_mark(MermaidScene *s, MermaidPoint tip, MermaidPoint from, u8 mark,
                     MermaidPaint paint, f32 width) {
    f32 dx = tip.x - from.x, dy = tip.y - from.y, len = sqrtf(dx * dx + dy * dy);
    if (len < 1e-3f || mark == MERMAID_MARK_NONE) return 0;
    dx /= len, dy /= len;
    f32 nx = -dy, ny = dx; // across the line
    f32 a = s->m.line_h * 0.55f;
#define AT(back, side)                                                                             \
    ((MermaidPoint){tip.x - dx * (back) + nx * (side), tip.y - dy * (back) + ny * (side)})
    MermaidPaint page = mermaid_paint(MERMAID_TONE_PAGE), none = mermaid_paint(MERMAID_TONE_NONE);
    switch (mark) {
    case MERMAID_MARK_ARROW: {
        MermaidPoint p[3] = {tip, AT(a, a * 0.42f), AT(a, -a * 0.42f)};
        mermaid_polygon(s, p, 3, paint, none, 0);
        return a * 0.8f;
    }
    case MERMAID_MARK_OPEN: {
        MermaidPoint p[3] = {AT(a, a * 0.45f), tip, AT(a, -a * 0.45f)};
        mermaid_line(s, p, 3, paint, width, MERMAID_DASH_NONE);
        return 0;
    }
    case MERMAID_MARK_HALF: {
        MermaidPoint p[2] = {AT(a, a * 0.45f), tip};
        mermaid_line(s, p, 2, paint, width, MERMAID_DASH_NONE);
        return 0;
    }
    case MERMAID_MARK_TRIANGLE: {
        f32 b = a * 1.25f;
        MermaidPoint p[3] = {tip, AT(b, b * 0.5f), AT(b, -b * 0.5f)};
        mermaid_polygon(s, p, 3, page, paint, width);
        return b;
    }
    case MERMAID_MARK_DIAMOND:
    case MERMAID_MARK_DIAMOND_OPEN: {
        f32 b = a * 0.95f;
        MermaidPoint p[4] = {tip, AT(b, b * 0.45f), AT(2 * b, 0), AT(b, -b * 0.45f)};
        mermaid_polygon(s, p, 4, mark == MERMAID_MARK_DIAMOND ? paint : page, paint, width);
        return 2 * b;
    }
    case MERMAID_MARK_CIRCLE:
    case MERMAID_MARK_DOT: {
        f32 r = a * 0.38f;
        MermaidPoint c = AT(r, 0);
        mermaid_rect(s, c.x - r, c.y - r, 2 * r, 2 * r, mark == MERMAID_MARK_DOT ? paint : page,
                     paint, width, r);
        return 2 * r;
    }
    case MERMAID_MARK_CROSS: {
        f32 r = a * 0.4f;
        MermaidPoint c = AT(r, 0);
        mermaid_segment(s, c.x - r * 0.7f, c.y - r * 0.7f, c.x + r * 0.7f, c.y + r * 0.7f, paint,
                        width * 1.3f, MERMAID_DASH_NONE);
        mermaid_segment(s, c.x - r * 0.7f, c.y + r * 0.7f, c.x + r * 0.7f, c.y - r * 0.7f, paint,
                        width * 1.3f, MERMAID_DASH_NONE);
        return 0;
    }
    case MERMAID_MARK_ONE:
    case MERMAID_MARK_ZERO_ONE:
    case MERMAID_MARK_ONE_MANY:
    case MERMAID_MARK_ZERO_MANY: {
        bool many = mark == MERMAID_MARK_ONE_MANY || mark == MERMAID_MARK_ZERO_MANY;
        bool zero = mark == MERMAID_MARK_ZERO_ONE || mark == MERMAID_MARK_ZERO_MANY;
        f32 h = a * 0.55f;
        if (many) {
            MermaidPoint p[3] = {AT(0, h), AT(a, 0), AT(0, -h)};
            mermaid_line(s, p, 3, paint, width, MERMAID_DASH_NONE);
        } else {
            MermaidPoint p0 = AT(a * 0.45f, h), p1 = AT(a * 0.45f, -h);
            mermaid_segment(s, p0.x, p0.y, p1.x, p1.y, paint, width, MERMAID_DASH_NONE);
        }
        f32 at = a * 1.25f;
        if (zero) {
            f32 r = a * 0.33f;
            MermaidPoint c = AT(at + r, 0);
            mermaid_rect(s, c.x - r, c.y - r, 2 * r, 2 * r, page, paint, width, r);
        } else {
            MermaidPoint p0 = AT(at, h), p1 = AT(at, -h);
            mermaid_segment(s, p0.x, p0.y, p1.x, p1.y, paint, width, MERMAID_DASH_NONE);
        }
        return 0;
    }
    default:
        return 0;
    }
#undef AT
}

void mermaid_link(MermaidScene *s, const MermaidPoint *p, u32 n, u8 start_mark, u8 end_mark,
                  MermaidPaint paint, f32 width, u8 dash) {
    if (n < 2) return;
    MermaidPoint *q = arena_alloc_n(s->arena, MermaidPoint, n);
    memcpy(q, p, n * sizeof *p);
    // The marks first, then the line shortened under the ones with a body.
    f32 back_end = draw_mark(s, q[n - 1], q[n - 2], end_mark, paint, width);
    f32 back_start = draw_mark(s, q[0], q[1], start_mark, paint, width);
    struct {
        u32 at, toward;
        f32 back;
    } ends[2] = {{n - 1, n - 2, back_end}, {0, 1, back_start}};
    for (u32 k = 0; k < 2; k++) {
        MermaidPoint *a = &q[ends[k].at], b = q[ends[k].toward];
        f32 dx = b.x - a->x, dy = b.y - a->y, len = sqrtf(dx * dx + dy * dy);
        if (ends[k].back <= 0 || len < 1e-3f) continue;
        f32 t = MIN(ends[k].back, len) / len;
        a->x += dx * t;
        a->y += dy * t;
    }
    mermaid_line(s, q, n, paint, width, dash);
}

// --- the end of a picture -------------------------------------------------------------------

typedef struct Bounds {
    f32 x0, y0, x1, y1;
    bool any;
} Bounds;

static void grow(Bounds *b, f32 x0, f32 y0, f32 x1, f32 y1) {
    if (!b->any) {
        *b = (Bounds){x0, y0, x1, y1, true};
        return;
    }
    b->x0 = MIN(b->x0, x0), b->y0 = MIN(b->y0, y0);
    b->x1 = MAX(b->x1, x1), b->y1 = MAX(b->y1, y1);
}

static Bounds bounds_of(const MermaidScene *s) {
    Bounds b = {0};
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind == MERMAID_ITEM_RECT) {
            grow(&b, it->x, it->y, it->x + it->w, it->y + it->h);
        } else if (it->kind == MERMAID_ITEM_TEXT) {
            f32 x = it->align == MERMAID_CENTER  ? it->x - it->w * 0.5f
                    : it->align == MERMAID_RIGHT ? it->x - it->w
                                                 : it->x;
            grow(&b, x, it->y, x + it->w, it->y + it->h);
        } else {
            f32 half = it->kind == MERMAID_ITEM_LINE ? it->stroke_w * 0.5f : 0;
            for (u32 k = 0; k < it->count; k++) {
                MermaidPoint p = s->points[it->first + k];
                grow(&b, p.x - half, p.y - half, p.x + half, p.y + half);
            }
        }
    }
    return b;
}

static void move_all(MermaidScene *s, f32 dx, f32 dy) {
    for (u32 i = 0; i < s->item_count; i++) {
        s->items[i].x += dx;
        s->items[i].y += dy;
    }
    for (u32 i = 0; i < s->point_count; i++) {
        s->points[i].x += dx;
        s->points[i].y += dy;
    }
}

void mermaid_finish(MermaidScene *s, Str title) {
    Bounds b = bounds_of(s);
    if (!b.any) b = (Bounds){0, 0, 0, 0, true};
    f32 w = b.x1 - b.x0, h = b.y1 - b.y0;
    f32 title_w = title.len ? mermaid_text_width(s->m, title) : 0;
    f32 title_h = title.len ? s->m.line_h * 2 : 0;
    f32 width = MAX(w, title_w);
    move_all(s, -b.x0 + (width - w) * 0.5f, -b.y0 + title_h);
    if (title.len)
        mermaid_text(s, width * 0.5f, 0, title, MERMAID_CENTER, MERMAID_BOLD,
                     mermaid_paint(MERMAID_TONE_TEXT));
    s->width = ceilf(width);
    s->height = ceilf(h + title_h);
}

// --- graphs of boxes ------------------------------------------------------------------------

void mermaid_graph_init(Arena *arena, MermaidGraph *g) {
    *g = (MermaidGraph){0};
    g->nodes = arena_alloc_n(arena, MermaidNode, MERMAID_MAX_NODES);
    g->edges = arena_alloc_n(arena, MermaidEdge, MERMAID_MAX_EDGES);
}

i32 mermaid_graph_node(Arena *arena, MermaidGraph *g, Str id) {
    for (u32 i = 0; i < g->node_count; i++)
        if (str_eq(g->nodes[i].id, id)) return (i32)i;
    if (g->node_count >= MERMAID_MAX_NODES) return -1;
    g->nodes[g->node_count] = (MermaidNode){.id = str_dup(arena, id), .label = id, .cluster = -1};
    return (i32)g->node_count++;
}

bool mermaid_graph_edge(MermaidGraph *g, u32 from, u32 to) {
    if (g->edge_count >= MERMAID_MAX_EDGES || from >= g->node_count || to >= g->node_count)
        return false;
    g->edges[g->edge_count++] =
        (MermaidEdge){.from = from, .to = to, .head = MERMAID_END_ARROW, .span = 1};
    return true;
}

u32 mermaid_edge_points(const MermaidEdge *e, MermaidPoint *out) {
    u32 n = 0;
    for (u32 k = 0; k < MERMAID_POINTS; k++) {
        MermaidPoint p = {e->px[k], e->py[k]};
        if (n && fabsf(out[n - 1].x - p.x) < 0.01f && fabsf(out[n - 1].y - p.y) < 0.01f) continue;
        out[n++] = p;
    }
    return n;
}

// --- which kind ---------------------------------------------------------------------------------

typedef enum KindId {
    K_FLOWCHART,
    K_SEQUENCE,
    K_CLASS,
    K_STATE,
    K_ER,
    K_REQUIREMENT,
    K_C4,
    K_PIE,
    K_GANTT,
    K_XYCHART,
    K_QUADRANT,
    K_SANKEY,
    K_RADAR,
    K_TREEMAP,
    K_PACKET,
    K_JOURNEY,
    K_TIMELINE,
    K_GITGRAPH,
    K_MINDMAP,
    K_KANBAN,
    K_BLOCK,
    K_ARCHITECTURE,
} KindId;

static const struct {
    const char *word, *name;
    KindId id;
} k_kinds[] = {
    {"graph", "flowchart", K_FLOWCHART},
    {"flowchart", "flowchart", K_FLOWCHART},
    {"flowchart-elk", "flowchart", K_FLOWCHART},
    {"sequenceDiagram", "sequence", K_SEQUENCE},
    {"classDiagram", "class", K_CLASS},
    {"classDiagram-v2", "class", K_CLASS},
    {"stateDiagram", "state", K_STATE},
    {"stateDiagram-v2", "state", K_STATE},
    {"erDiagram", "er", K_ER},
    {"requirementDiagram", "requirement", K_REQUIREMENT},
    {"C4Context", "c4", K_C4},
    {"C4Container", "c4", K_C4},
    {"C4Component", "c4", K_C4},
    {"C4Dynamic", "c4", K_C4},
    {"C4Deployment", "c4", K_C4},
    {"pie", "pie", K_PIE},
    {"gantt", "gantt", K_GANTT},
    {"xychart-beta", "xychart", K_XYCHART},
    {"xychart", "xychart", K_XYCHART},
    {"quadrantChart", "quadrant", K_QUADRANT},
    {"sankey-beta", "sankey", K_SANKEY},
    {"sankey", "sankey", K_SANKEY},
    {"radar-beta", "radar", K_RADAR},
    {"radar", "radar", K_RADAR},
    {"treemap-beta", "treemap", K_TREEMAP},
    {"treemap", "treemap", K_TREEMAP},
    {"packet-beta", "packet", K_PACKET},
    {"packet", "packet", K_PACKET},
    {"journey", "journey", K_JOURNEY},
    {"timeline", "timeline", K_TIMELINE},
    {"gitGraph", "gitgraph", K_GITGRAPH},
    {"mindmap", "mindmap", K_MINDMAP},
    {"kanban", "kanban", K_KANBAN},
    {"block-beta", "block", K_BLOCK},
    {"block", "block", K_BLOCK},
    {"architecture-beta", "architecture", K_ARCHITECTURE},
    {"architecture", "architecture", K_ARCHITECTURE},
};

static bool draw_kind(MermaidScene *s, KindId id, const MermaidSource *src, Str source, Str word) {
    switch (id) {
    case K_FLOWCHART:
        return mermaid_draw_flowchart(s, src, source);
    case K_SEQUENCE:
        return mermaid_draw_sequence(s, src);
    case K_CLASS:
        return mermaid_draw_class(s, src);
    case K_STATE:
        return mermaid_draw_state(s, src);
    case K_ER:
        return mermaid_draw_er(s, src);
    case K_REQUIREMENT:
        return mermaid_draw_requirement(s, src);
    case K_C4:
        return mermaid_draw_c4(s, src, word);
    case K_PIE:
        return mermaid_draw_pie(s, src);
    case K_GANTT:
        return mermaid_draw_gantt(s, src);
    case K_XYCHART:
        return mermaid_draw_xychart(s, src);
    case K_QUADRANT:
        return mermaid_draw_quadrant(s, src);
    case K_SANKEY:
        return mermaid_draw_sankey(s, src);
    case K_RADAR:
        return mermaid_draw_radar(s, src);
    case K_TREEMAP:
        return mermaid_draw_treemap(s, src);
    case K_PACKET:
        return mermaid_draw_packet(s, src);
    case K_JOURNEY:
        return mermaid_draw_journey(s, src);
    case K_TIMELINE:
        return mermaid_draw_timeline(s, src);
    case K_GITGRAPH:
        return mermaid_draw_gitgraph(s, src);
    case K_MINDMAP:
        return mermaid_draw_mindmap(s, src);
    case K_KANBAN:
        return mermaid_draw_kanban(s, src);
    case K_BLOCK:
        return mermaid_draw_block(s, src);
    case K_ARCHITECTURE:
        return mermaid_draw_architecture(s, src);
    }
    return false;
}

bool mermaid_draw(Arena *arena, Str source, MermaidMetrics m, MermaidScene *out) {
    *out = (MermaidScene){.arena = arena, .m = m};
    if (source.len > MERMAID_MAX_SOURCE || !utf8_valid(source)) return false;
    if (!(m.cell_w > 0) || !(m.line_h > 0) || !(m.gap >= 0)) return false;
    MermaidSourceLine *lines;
    Str title = {0};
    u32 count = split_lines(arena, source, &lines, &title);
    if (!count) return false;
    Str first = lines[0].text;
    usize word_end = 0;
    while (word_end < first.len && !is_blank(first.ptr[word_end]) && first.ptr[word_end] != ':' &&
           first.ptr[word_end] != ';' && first.ptr[word_end] != '{')
        word_end++;
    Str word = str_sub(first, 0, word_end);
    for (usize k = 0; k < ARRAY_LEN(k_kinds); k++) {
        if (!str_eq(word, str_from_cstr(k_kinds[k].word))) continue;
        Str head = mermaid_rest(first, word_end);
        if (head.len && head.ptr[0] == ':') head = mermaid_rest(head, 1);
        if (head.len && head.ptr[head.len - 1] == ':')
            head = str_trim(str_sub(head, 0, head.len - 1));
        MermaidSource src = {head, title, lines + 1, count - 1};
        out->kind = k_kinds[k].name;
        // The source of a flowchart is read by its own reader, front matter and all.
        Str body = source;
        if (k_kinds[k].id == K_FLOWCHART) {
            usize from = 0, line = 0;
            while (line < lines[0].number && from < source.len) {
                usize nl = str_find_char(str_sub(source, from, source.len), '\n');
                if (nl == STR_NPOS) break;
                from += nl + 1;
                line++;
            }
            body = str_sub(source, from, source.len);
        }
        if (!draw_kind(out, k_kinds[k].id, &src, body, word) || out->full) return false;
        return out->item_count > 0;
    }
    return false;
}
