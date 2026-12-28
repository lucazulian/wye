#include "a11y/sounds.h"

#include <math.h>

typedef struct Note {
    u16 hz; // 0: a rest
    u16 ms;
} Note;

static const Note k_notes[A11Y_SOUND_COUNT][3] = {
    [A11Y_SOUND_ERROR] = {{330, 90}, {220, 140}},
    [A11Y_SOUND_WARNING] = {{440, 120}},
    [A11Y_SOUND_BREAKPOINT] = {{880, 50}, {0, 40}, {880, 50}},
    [A11Y_SOUND_FOLD] = {{520, 60}, {780, 80}},
};

// A note starts and ends at nothing over this long, so that it does not click.
#define EDGE_MS 5

usize a11y_sound_render(A11ySound sound, u32 volume, i16 *out, usize cap) {
    if ((u32)sound >= A11Y_SOUND_COUNT) return 0;
    f64 peak = 32767.0 * 0.6 * (f64)MIN(volume, 100u) / 100.0;
    usize edge = A11Y_SOUND_RATE * EDGE_MS / 1000, n = 0; // mutate: ignore (220 either way)
    for (usize k = 0; k < ARRAY_LEN(k_notes[sound]); k++) {
        Note note = k_notes[sound][k];
        usize len = (usize)A11Y_SOUND_RATE * note.ms / 1000;
        for (usize i = 0; i < len && n < cap; i++) {
            usize from_edge = MIN(i, len - 1 - i);
            // At the edge itself the quotient is 1 too.
            f64 gain = from_edge >= edge ? 1.0 : (f64)from_edge / (f64)edge; // mutate: ignore
            f64 phase = 2.0 * 3.14159265358979323846 * note.hz * (f64)i / A11Y_SOUND_RATE;
            out[n++] = (i16)(peak * gain * sin(phase));
        }
    }
    return n;
}

u32 a11y_line_sounds(A11yLine line, const bool enabled[A11Y_SOUND_COUNT],
                     A11ySound out[A11Y_SOUND_COUNT]) {
    u32 n = 0;
    if (line.error && enabled[A11Y_SOUND_ERROR])
        out[n++] = A11Y_SOUND_ERROR;
    else if (line.warning && !line.error && enabled[A11Y_SOUND_WARNING])
        out[n++] = A11Y_SOUND_WARNING;
    if (line.breakpoint && enabled[A11Y_SOUND_BREAKPOINT]) out[n++] = A11Y_SOUND_BREAKPOINT;
    if (line.folded && enabled[A11Y_SOUND_FOLD]) out[n++] = A11Y_SOUND_FOLD;
    return n;
}
