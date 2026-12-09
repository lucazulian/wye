#include "workspace/keycast.h"

#include <stdio.h>
#include <string.h>

const char *const k_keycast_positions[KEYCAST_POSITION_COUNT] = {
    "bottom-left", "bottom-center", "bottom-right", "top-left", "top-center", "top-right"};

// KeyCastr's defaults: commands only, 16 points, black at 80% under white,
// gone 2 s after the last key in 0.2 s, a new bubble after half a second.
void keycast_settings_default(KeycastSettings *s) {
    *s = (KeycastSettings){.show = false,
                           .mode = KEYCAST_COMMANDS,
                           .position = KEYCAST_BOTTOM_LEFT,
                           .mouse = false,
                           .mac = true,
                           .margin_x = 10,
                           .margin_y = 10,
                           .font_size = 16,
                           .fade_delay = 2.0f,
                           .fade_duration = 0.2f,
                           .keystroke_delay = 0.5f,
                           .background = 0x000000cc,
                           .text = 0xffffffff};
}

typedef struct KeyName {
    const char *name, *mac, *other;
} KeyName;

// KeyCastr's symbols on macOS, words elsewhere.
static const KeyName k_names[] = {
    {"up", "\xe2\x87\xa1", "Up"},               // ⇡
    {"down", "\xe2\x87\xa3", "Down"},           // ⇣
    {"left", "\xe2\x87\xa0", "Left"},           // ⇠
    {"right", "\xe2\x87\xa2", "Right"},         // ⇢
    {"tab", "\xe2\x87\xa5", "Tab"},             // ⇥
    {"escape", "\xe2\x8e\x8b", "Esc"},          // ⎋
    {"backspace", "\xe2\x8c\xab", "Backspace"}, // ⌫
    {"delete", "\xe2\x8c\xa6", "Del"},          // ⌦
    {"enter", "\xe2\x86\xa9", "Enter"},         // ↩
    {"space", "\xe2\x90\xa3", "Space"},         // ␣
    {"home", "\xe2\x86\x96", "Home"},           // ↖
    {"end", "\xe2\x86\x98", "End"},             // ↘
    {"pageup", "\xe2\x87\x9e", "PgUp"},         // ⇞
    {"pagedown", "\xe2\x87\x9f", "PgDn"},       // ⇟
};

static bool wanted(const KeycastSettings *s, u32 mods) {
    switch (s->mode) {
    case KEYCAST_COMMANDS:
        return (mods & (KC_CTRL | KC_CMD)) != 0;
    case KEYCAST_MODIFIED:
        return (mods & (KC_CTRL | KC_CMD | KC_ALT | KC_SHIFT)) != 0;
    default:
        return true;
    }
}

static usize put(char *out, usize cap, usize o, const char *text) {
    if (o >= cap) return o;
    int n = snprintf(out + o, cap - o, "%s", text);
    return n < 0 ? o : MIN(o + (usize)n, cap - 1);
}

static usize put_mods(const KeycastSettings *s, u32 mods, char *out, usize cap, usize o) {
    // ⌃ ⌥ ⇧ ⌘, the order macOS writes them in.
    static const struct {
        u32 bit;
        const char *mac, *other;
    } k_mods[] = {{KC_CTRL, "\xe2\x8c\x83", "Ctrl+"},
                  {KC_ALT, "\xe2\x8c\xa5", "Alt+"},
                  {KC_SHIFT, "\xe2\x87\xa7", "Shift+"},
                  {KC_CMD, "\xe2\x8c\x98", "Super+"}};
    for (usize i = 0; i < ARRAY_LEN(k_mods); i++)
        if (mods & k_mods[i].bit) o = put(out, cap, o, s->mac ? k_mods[i].mac : k_mods[i].other);
    return o;
}

bool keycast_label(const KeycastSettings *s, u32 mods, Str key, char *out, usize cap) {
    ASSERT(cap > 0);
    out[0] = 0;
    if (!key.len || !wanted(s, mods)) return false;
    // Shift+Tab is a key of its own on macOS: ⇤.
    if (s->mac && str_eq(key, S("tab")) && (mods & KC_SHIFT)) {
        put(out, cap, put_mods(s, mods & ~(u32)KC_SHIFT, out, cap, 0), "\xe2\x87\xa4");
        return true;
    }
    usize o = put_mods(s, mods, out, cap, 0);
    for (usize i = 0; i < ARRAY_LEN(k_names); i++) {
        if (!str_eq(key, str_from_cstr(k_names[i].name))) continue;
        put(out, cap, o, s->mac ? k_names[i].mac : k_names[i].other);
        return true;
    }
    // F1 to F24 as text.
    if (key.len >= 2 && key.len <= 3 && key.ptr[0] == 'f' && key.ptr[1] >= '1' &&
        key.ptr[1] <= '9') {
        char f[8];
        snprintf(f, sizeof f, "F%.*s", (int)(key.len - 1), key.ptr + 1);
        put(out, cap, o, f);
        return true;
    }
    // A character: a capital with Command, Shift or Option held, as KeyCastr
    // writes it; and always with a modifier outside macOS ("Ctrl+S").
    char c[8] = {0};
    memcpy(c, key.ptr, MIN(key.len, sizeof c - 1));
    bool upper = s->mac ? (mods & (KC_CMD | KC_SHIFT | KC_ALT)) != 0 : mods != 0;
    if (upper && c[0] >= 'a' && c[0] <= 'z' && !c[1]) c[0] = (char)(c[0] - 'a' + 'A');
    put(out, cap, o, c);
    return true;
}

static void drop_oldest(Keycast *k) {
    memmove(k->bubbles, k->bubbles + 1, (k->count - 1) * sizeof k->bubbles[0]);
    k->count--;
}

static void add(Keycast *k, u64 now_ns, const char *label, bool fresh) {
    KeycastBubble *b = k->count ? &k->bubbles[k->count - 1] : NULL;
    // A pause also ends a bubble, whether or not a tick saw it.
    if (b && k->open && !fresh && strlen(b->text) + strlen(label) < sizeof b->text) {
        strcat(b->text, label);
        b->last_ns = now_ns;
        return;
    }
    if (k->count == KEYCAST_MAX_BUBBLES) drop_oldest(k);
    b = &k->bubbles[k->count++];
    snprintf(b->text, sizeof b->text, "%s", label);
    b->last_ns = now_ns;
    k->open = true;
}

static bool paused(const Keycast *k, const KeycastSettings *s, u64 now_ns) {
    if (!k->count) return true;
    u64 last = k->bubbles[k->count - 1].last_ns;
    return now_ns > last && (f64)(now_ns - last) / 1e9 > s->keystroke_delay;
}

bool keycast_key(Keycast *k, const KeycastSettings *s, u64 now_ns, u32 mods, Str key) {
    char label[64];
    if (!keycast_label(s, mods, key, label, sizeof label)) return false;
    // A command always starts a bubble of its own; typing joins the last one.
    bool command = (mods & (KC_CTRL | KC_CMD)) != 0;
    add(k, now_ns, label, command || paused(k, s, now_ns));
    return true;
}

bool keycast_click(Keycast *k, const KeycastSettings *s, u64 now_ns, u32 mods, u32 button) {
    if (!s->mouse || button < 1 || button > 3) return false;
    char label[64];
    usize o = put_mods(s, mods, label, sizeof label, 0);
    static const char *const names[] = {"\xf0\x9f\x96\xb1", "\xf0\x9f\x96\xb1 middle",
                                        "\xf0\x9f\x96\xb1 right"}; // 🖱
    put(label, sizeof label, o, names[button - 1]);
    add(k, now_ns, label, true);
    return true;
}

f32 keycast_alpha(const Keycast *k, const KeycastSettings *s, u32 i, u64 now_ns) {
    if (i >= k->count) return 0;
    u64 last = k->bubbles[i].last_ns;
    f64 t = now_ns > last ? (f64)(now_ns - last) / 1e9 : 0;
    if (t < s->fade_delay) return 1;
    if (s->fade_duration < 0.01f) return 0;
    f64 a = 1 - (t - s->fade_delay) / s->fade_duration;
    return (f32)CLAMP(a, 0, 1);
}

bool keycast_tick(Keycast *k, const KeycastSettings *s, u64 now_ns) {
    if (k->open && paused(k, s, now_ns)) k->open = false;
    // Keys must not join an older bubble once the newest has gone.
    if (k->count && keycast_alpha(k, s, k->count - 1, now_ns) <= 0) k->open = false;
    u32 kept = 0;
    for (u32 i = 0; i < k->count; i++)
        if (keycast_alpha(k, s, i, now_ns) > 0) k->bubbles[kept++] = k->bubbles[i];
    k->count = kept;
    return k->count > 0;
}

void keycast_clear(Keycast *k) {
    memset(k, 0, sizeof *k);
}
