#include "base/css_color.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static bool is_word(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
           c == '-';
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static usize parse_hex(Str t, CssColor *out) {
    usize n = 1;
    // Nine digits at most are looked at: more, and the tenth makes it a word.
    while (n < t.len && n <= 9 && hex_digit(t.ptr[n]) >= 0) n++; // mutate: ignore
    usize digits = n - 1;
    if (digits != 3 && digits != 4 && digits != 6 && digits != 8) return 0;
    if (n < t.len && is_word(t.ptr[n])) return 0;
    u8 v[4] = {0, 0, 0, 255}; // mutate: ignore: the first three are always written
    bool wide = digits > 4;   // mutate: ignore: there are 3, 4, 6 or 8 digits: > 5 is the same
    for (usize i = 0; i < digits / (wide ? 2 : 1); i++) {
        int hi = hex_digit(t.ptr[1 + i * (wide ? 2 : 1)]);
        int lo = wide ? hex_digit(t.ptr[2 + i * 2]) : hi;
        v[i] = (u8)(hi * 16 + lo);
    }
    *out = (CssColor){
        .len = (u32)n, .r = v[0], .g = v[1], .b = v[2], .a = v[3], .form = CSS_COLOR_HEX};
    return n;
}

// A cursor over the arguments of a color function.
typedef struct Args {
    Str t;
    usize at;
} Args;

static void skip_blanks(Args *a) {
    while (a->at < a->t.len && (a->t.ptr[a->at] == ' ' || a->t.ptr[a->at] == '\t')) a->at++;
}

// A number such as 12, 12.5, .5 or -3, at most 12 characters of it. False when none is there.
static bool number(Args *a, f64 *out) {
    usize start = a->at;
    f64 sign = 1, value = 0, scale = 1;
    bool any = false;
    if (a->at < a->t.len && (a->t.ptr[a->at] == '-' || a->t.ptr[a->at] == '+'))
        sign = a->t.ptr[a->at++] == '-' ? -1 : 1;
    for (;
         a->at < a->t.len && a->at - start < 12 && a->t.ptr[a->at] >= '0' && a->t.ptr[a->at] <= '9';
         a->at++, any = true)
        value = value * 10 + (a->t.ptr[a->at] - '0');
    if (a->at < a->t.len && a->t.ptr[a->at] == '.') {
        a->at++;
        for (; a->at < a->t.len && a->at - start < 12 && a->t.ptr[a->at] >= '0' &&
               a->t.ptr[a->at] <= '9';
             a->at++, any = true) {
            scale /= 10;
            value += (a->t.ptr[a->at] - '0') * scale;
        }
    }
    *out = sign * value;
    return any;
}

static bool take(Args *a, char c) {
    if (a->at >= a->t.len || a->t.ptr[a->at] != c) return false;
    a->at++;
    return true;
}

// What separates two parts: a comma, or blanks alone. False when neither is there.
static bool separator(Args *a) {
    usize before = a->at;
    skip_blanks(a);
    if (take(a, ',')) {
        skip_blanks(a);
        return true;
    }
    return a->at > before;
}

// To the nearest of 0..255; a hair more than half rounds up what arithmetic left just under.
static u8 to_byte(f64 v) {
    return (u8)(CLAMP(v, 0.0, 255.0) + 0.5 + 1e-9);
}

// The opacity after the three parts, when there is one: after a comma, a slash or blanks.
static bool alpha(Args *a, u8 *out) {
    skip_blanks(a);
    *out = 255;
    if (a->at < a->t.len && a->t.ptr[a->at] == ')') return true;
    if (!take(a, ',') && !take(a, '/')) return false; // mutate: ignore: no ) follows either
    skip_blanks(a);
    f64 v;
    if (!number(a, &v)) return false;
    *out = to_byte(take(a, '%') ? v * 255 / 100 : v * 255);
    skip_blanks(a);
    return true;
}

// The branches meet where they change: at each boundary both sides give the same value, and
// a hue one turn off is the same hue. The comparisons are marked mutate: ignore, not the
// formulas.
static f64 hue_part(f64 p, f64 q, f64 t) {
    if (t < 0) // mutate: ignore
        t += 1;
    if (t > 1) // mutate: ignore
        t -= 1;
    if (t < 1.0 / 6) // mutate: ignore
        return p + (q - p) * 6 * t;
    if (t < 1.0 / 2) // mutate: ignore
        return q;
    if (t < 2.0 / 3) // mutate: ignore
        return p + (q - p) * (2.0 / 3 - t) * 6;
    return p;
}

static bool starts_with_word(Str t, const char *word, usize *len) {
    usize n = 0;
    *len = 0; // mutate: ignore: only read when the whole word matched, which sets it
    for (; word[n]; n++) {
        if (n >= t.len) return false; // mutate: ignore: with *len 0 the parse then fails
        char c = t.ptr[n];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a'); // mutate: ignore: no name has a z
        if (c != word[n]) return false;
    }
    *len = n;
    return true;
}

static usize parse_function(Str t, CssColor *out) {
    usize name;
    bool hsl = false;
    if (starts_with_word(t, "rgba(", &name) || starts_with_word(t, "rgb(", &name)) {
    } else if (starts_with_word(t, "hsla(", &name) || starts_with_word(t, "hsl(", &name)) {
        hsl = true;
    } else {
        return 0;
    }
    Args a = {t, name};
    f64 v[3];
    bool percent[3];
    skip_blanks(&a);
    for (int i = 0; i < 3; i++) {
        if (i && !separator(&a)) return 0;
        if (!number(&a, &v[i])) return 0;
        percent[i] = take(&a, '%');
        // A hue may say its unit.
        usize unit;
        if (hsl && i == 0 && starts_with_word(str_sub(t, a.at, t.len), "deg", &unit)) a.at += unit;
    }
    u8 opacity;
    if (!alpha(&a, &opacity) || !take(&a, ')')) return 0;
    u8 rgb[3];
    if (hsl) {
        if (percent[0] || !percent[1] || !percent[2]) return 0;
        f64 h = fmod(v[0], 360.0) / 360.0, s = CLAMP(v[1], 0.0, 100.0) / 100,
            l = CLAMP(v[2], 0.0, 100.0) / 100;
        // hue_part turns a value just below 0 round, not one far below; 0 and 1 are one hue.
        if (h < 0) // mutate: ignore
            h += 1;
        f64 q = l < 0.5 ? l * (1 + s) : l + s - l * s; // mutate: ignore: equal at l = 0.5
        f64 p = 2 * l - q;
        rgb[0] = to_byte(hue_part(p, q, h + 1.0 / 3) * 255);
        rgb[1] = to_byte(hue_part(p, q, h) * 255);
        rgb[2] = to_byte(hue_part(p, q, h - 1.0 / 3) * 255);
    } else {
        for (int i = 0; i < 3; i++) rgb[i] = to_byte(percent[i] ? v[i] * 255 / 100 : v[i]);
    }
    bool commas = str_find_char(str_sub(t, name, a.at), ',') != STR_NPOS;
    *out = (CssColor){
        0, (u32)a.at, rgb[0], rgb[1], rgb[2], opacity, hsl ? CSS_COLOR_HSL : CSS_COLOR_RGB, commas};
    return a.at;
}

usize css_color_parse(Str text, CssColor *out) {
    if (!text.len) return 0;
    return text.ptr[0] == '#' ? parse_hex(text, out) : parse_function(text, out);
}

u32 css_colors_find(Str text, CssColor *out, u32 cap) {
    u32 n = 0;
    bool colon = false; // one was seen on this line
    for (usize i = 0; i < text.len && n < cap; i++) {
        char c = text.ptr[i];
        if (c == '\n') colon = false;
        if (c == ':') colon = true;
        bool hash = c == '#';
        bool function = c == 'r' || c == 'R' || c == 'h' || c == 'H';
        if ((!hash && !function) || (hash && !colon)) continue;
        if (i > 0 && is_word(text.ptr[i - 1])) continue;
        CssColor found;
        usize len = css_color_parse(str_sub(text, i, text.len), &found);
        if (!len) continue;
        found.start = (u32)i;
        out[n++] = found;
        i += len - 1; // mutate: ignore: no color holds #, r or h
    }
    return n;
}

bool css_color_at(Str text, usize at, CssColor *out) {
    if (at > text.len) return false;
    // The longest color, rgba() with blanks and fractions, is under 64 bytes.
    usize from = at > 64 ? at - 64 : 0; // mutate: ignore (a bound: one byte more finds the same)
    bool found = false;
    for (usize i = from; i <= at && i < text.len; i++) { // mutate: ignore (nothing after the end)
        char c = text.ptr[i];
        if (c != '#' && c != 'r' && c != 'R' && c != 'h' && c != 'H') continue;
        if (i > 0 && is_word(text.ptr[i - 1])) continue;
        CssColor here;
        usize len = css_color_parse(str_sub(text, i, text.len), &here);
        if (!len || i + len < at) continue;
        here.start = (u32)i;
        *out = here;
        found = true; // a later start is nearer: keep looking
    }
    return found;
}

// A number with at most `places` decimals, without trailing zeros: 0.5, 33.3, 1.
static void write_number(char *out, usize cap, f64 v, int places) {
    snprintf(out, cap, "%.*f", places, v);
    char *dot = strchr(out, '.');
    if (!dot) return;
    char *end = out + strlen(out);
    while (end[-1] == '0') *--end = 0; // the dot stops it
    if (end[-1] == '.') end[-1] = 0;
}

static void to_hsl(CssColor c, f64 *h, f64 *s, f64 *l) {
    f64 r = c.r / 255.0, g = c.g / 255.0, b = c.b / 255.0;
    f64 hi = MAX(r, MAX(g, b)), lo = MIN(r, MIN(g, b)), d = hi - lo;
    *l = (hi + lo) / 2;
    *s = d == 0 ? 0 : d / (1 - fabs(2 * *l - 1));
    *h = 0;
    if (d > 0) {
        if (hi == r)
            *h = fmod((g - b) / d + 6, 6);
        else if (hi == g)
            *h = (b - r) / d + 2;
        else
            *h = (r - g) / d + 4;
        *h *= 60;
    }
}

usize css_color_write(CssColor c, char *out, usize cap) {
    if (!cap) return 0;
    bool opaque = c.a == 255;
    char alpha[16]; // mutate: ignore (room to spare for "0.25")
    write_number(alpha, sizeof alpha, c.a / 255.0, 2);
    int n;
    if (c.form == CSS_COLOR_HEX) {
        n = opaque ? snprintf(out, cap, "#%02x%02x%02x", c.r, c.g, c.b)
                   : snprintf(out, cap, "#%02x%02x%02x%02x", c.r, c.g, c.b, c.a);
    } else {
        char parts[3][16]; // mutate: ignore (room to spare for "100%")
        const char *name = c.form == CSS_COLOR_HSL ? "hsl" : "rgb";
        if (c.form == CSS_COLOR_HSL) {
            f64 h, s, l;
            to_hsl(c, &h, &s, &l);
            write_number(parts[0], sizeof parts[0], h, 1);
            write_number(parts[1], sizeof parts[1], s * 100, 1);
            write_number(parts[2], sizeof parts[2], l * 100, 1);
            strcat(parts[1], "%");
            strcat(parts[2], "%");
        } else {
            snprintf(parts[0], sizeof parts[0], "%u", c.r);
            snprintf(parts[1], sizeof parts[1], "%u", c.g);
            snprintf(parts[2], sizeof parts[2], "%u", c.b);
        }
        if (c.commas)
            n = opaque ? snprintf(out, cap, "%s(%s, %s, %s)", name, parts[0], parts[1], parts[2])
                       : snprintf(out, cap, "%sa(%s, %s, %s, %s)", name, parts[0], parts[1],
                                  parts[2], alpha);
        else
            n = opaque ? snprintf(out, cap, "%s(%s %s %s)", name, parts[0], parts[1], parts[2])
                       : snprintf(out, cap, "%s(%s %s %s / %s)", name, parts[0], parts[1], parts[2],
                                  alpha);
    }
    return n < 0 ? 0 : MIN((usize)n, cap - 1); // mutate: ignore (these formats never fail)
}

void css_color_to_hsv(CssColor c, f32 *h, f32 *s, f32 *v) {
    f32 r = c.r / 255.0f, g = c.g / 255.0f, b = c.b / 255.0f;
    f32 hi = MAX(r, MAX(g, b)), lo = MIN(r, MIN(g, b)), d = hi - lo;
    *v = hi;
    *s = hi > 0 ? d / hi : 0;
    *h = 0;
    if (d > 0) {
        if (hi == r)
            *h = fmodf((g - b) / d + 6, 6);
        else if (hi == g)
            *h = (b - r) / d + 2;
        else
            *h = (r - g) / d + 4;
        *h *= 60;
        if (*h >= 360) *h -= 360; // mutate: ignore (only rounding reaches 360)
    }
}

CssColor css_color_from_hsv(CssColor c, f32 h, f32 s, f32 v) {
    h = fmodf(h, 360);
    if (h < 0) h += 360; // mutate: ignore (0 and 360 are one hue)
    s = CLAMP(s, 0.0f, 1.0f);
    v = CLAMP(v, 0.0f, 1.0f);
    // NaN, which CLAMP lets through.
    if (h != h) h = 0;
    if (s != s) s = 0;
    if (v != v) v = 0;
    f32 k[3] = {5, 3, 1};
    u8 rgb[3];
    for (int i = 0; i < 3; i++) {
        f32 t = fmodf(k[i] + h / 60, 6);
        f32 f = v - v * s * MAX(0.0f, MIN(t, MIN(4 - t, 1.0f)));
        rgb[i] = to_byte(f * 255.0);
    }
    c.r = rgb[0];
    c.g = rgb[1];
    c.b = rgb[2];
    return c;
}
