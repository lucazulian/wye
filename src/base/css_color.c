#include "base/css_color.h"

#include <math.h>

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
    *out = (CssColor){0, (u32)n, v[0], v[1], v[2], v[3]};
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
    *out = (CssColor){0, (u32)a.at, rgb[0], rgb[1], rgb[2], opacity};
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
