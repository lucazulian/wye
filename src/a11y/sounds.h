// a11y/sounds: the short sounds that say what a line has without a word being spoken: an
// error, a warning, a breakpoint, folded lines. Each is a few notes made here as samples;
// playing them is the window's part (platform/window.h, window_sound_play).
#ifndef WYE_A11Y_SOUNDS_H
#define WYE_A11Y_SOUNDS_H

#include "base/base.h"

typedef enum A11ySound {
    A11Y_SOUND_ERROR,      // two notes, falling
    A11Y_SOUND_WARNING,    // one note
    A11Y_SOUND_BREAKPOINT, // two short high ticks
    A11Y_SOUND_FOLD,       // two notes, rising
    A11Y_SOUND_COUNT
} A11ySound;

#define A11Y_SOUND_RATE 44100
// No sound is longer than this many samples.
#define A11Y_SOUND_MAX (A11Y_SOUND_RATE / 2)

// A sound as 16-bit mono samples at A11Y_SOUND_RATE, at a volume from 0 (silence) to 100.
// Returns how many were written, at most cap; 0 for a sound that does not exist.
usize a11y_sound_render(A11ySound sound, u32 volume, i16 *out, usize cap);

// What a line has, and which sounds say so, in the order they are played: the worse of an
// error and a warning (not both), then a breakpoint, then a fold; each only when `enabled`
// says so. Returns how many.
typedef struct A11yLine {
    bool error, warning, breakpoint, folded;
} A11yLine;
u32 a11y_line_sounds(A11yLine line, const bool enabled[A11Y_SOUND_COUNT],
                     A11ySound out[A11Y_SOUND_COUNT]);

#endif
