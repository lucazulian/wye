// workspace/keycast: the keys being pressed, shown on screen as KeyCastr does
// for presentations and screencasts. This module decides what is shown: the
// label of a key ("⇧⌘P"), which keys count, how they group into bubbles, and
// when a bubble fades. Drawing is the application's (src/app/keycast.c).
//
// Feed it key presses and clicks with the time they happened; ask it for the
// bubbles and their opacity at the time of a frame.
#ifndef WYE_KEYCAST_H
#define WYE_KEYCAST_H

#include "base/base.h"
#include "base/str.h"

// The same bits as the window layer's MOD_* values.
enum { KC_SHIFT = 1, KC_CTRL = 2, KC_ALT = 4, KC_CMD = 8 };

typedef enum KeycastMode {
    KEYCAST_COMMANDS, // only with Command or Control held (KeyCastr's default)
    KEYCAST_MODIFIED, // with any modifier held, Shift included
    KEYCAST_ALL,      // every key
} KeycastMode;

typedef enum KeycastPosition {
    KEYCAST_BOTTOM_LEFT,
    KEYCAST_BOTTOM_CENTER,
    KEYCAST_BOTTOM_RIGHT,
    KEYCAST_TOP_LEFT,
    KEYCAST_TOP_CENTER,
    KEYCAST_TOP_RIGHT,
    KEYCAST_POSITION_COUNT,
} KeycastPosition;

extern const char *const k_keycast_positions[KEYCAST_POSITION_COUNT]; // "bottom-left"...

typedef struct KeycastSettings {
    bool show;
    u8 mode;                // KeycastMode
    u8 position;            // KeycastPosition
    bool mouse;             // mouse clicks too
    bool mac;               // macOS symbols (⌃⌥⇧⌘) rather than "Ctrl+Alt+Shift+Super+"
    f32 margin_x, margin_y; // points from the window's edges
    f32 font_size;          // points
    f32 fade_delay;         // seconds a bubble stays after its last key
    f32 fade_duration;      // seconds it takes to fade out
    f32 keystroke_delay;    // a pause longer than this starts a new bubble
    u32 background, text;   // 0xRRGGBBAA
    char font[512];         // a family name or a path; empty for the system's proportional font
} KeycastSettings;

void keycast_settings_default(KeycastSettings *s);

#define KEYCAST_MAX_BUBBLES 8

typedef struct KeycastBubble {
    char text[192];
    u64 last_ns; // when a key was last added to it
} KeycastBubble;

typedef struct Keycast {
    KeycastBubble bubbles[KEYCAST_MAX_BUBBLES]; // oldest first
    u32 count;
    bool open; // the newest bubble takes more keys
} Keycast;

// The label of a key with modifiers, in the order ⌃⌥⇧⌘ and with KeyCastr's
// symbols. key is a name as in keymap.json: "a", "enter", "left", "f5",
// "space", "/". Writes "" and returns false when the key is not one to show.
bool keycast_label(const KeycastSettings *s, u32 mods, Str key, char *out, usize cap);
// A key was pressed. Returns whether it is shown.
bool keycast_key(Keycast *k, const KeycastSettings *s, u64 now_ns, u32 mods, Str key);
// A mouse button went down (1 left, 2 middle, 3 right). Returns whether it is shown.
bool keycast_click(Keycast *k, const KeycastSettings *s, u64 now_ns, u32 mods, u32 button);
// Drops the bubbles that have faded out, and closes the newest one after a
// pause. Returns whether anything is still on screen.
bool keycast_tick(Keycast *k, const KeycastSettings *s, u64 now_ns);
// Opacity of a bubble, from 1 down to 0 as it fades.
f32 keycast_alpha(const Keycast *k, const KeycastSettings *s, u32 i, u64 now_ns);
void keycast_clear(Keycast *k);

#endif
