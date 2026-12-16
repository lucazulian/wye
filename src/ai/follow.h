// ai/follow: what following an agent through the files needs that no window does. Where the
// text of a file differs once the agent has written it, which lines that is, where a line the
// agent names is, and how long the lines stay tinted. Headless: the application keeps the
// place as anchors and draws it (app/agent.c, app/editor_view.c).
#ifndef WYE_AI_FOLLOW_H
#define WYE_AI_FOLLOW_H

#include "base/str.h"
#include "text/rope.h"

// One replacement: bytes [start, old_end) of the text before become [start, new_end) of the
// text after.
typedef struct FollowSpan {
    usize start, old_end, new_end;
} FollowSpan;

// The one replacement that turns `before` into `after`, as small as what the two share at
// their start and at their end allows, and never cutting a character of valid UTF-8 in two.
// Equal texts give an empty one (start == old_end == new_end).
FollowSpan follow_span(Str before, Str after);

// The lines, from 0, that hold bytes [start, end) of a text: those to point out after a
// change. A range that ends right after a line break does not take the line that follows;
// an empty one (something was only taken out) is the line it is on.
void follow_lines(const Rope *text, u32 start, u32 end, u32 *first, u32 *last);

// Where line `line` starts, counted from 1 as agents count them. 0, which is how an agent
// says no line in particular, is the start of the text; a line past the end is the last one.
u32 follow_line_offset(const Rope *text, u32 line);

// How strongly lines marked at `marked_ns` are still tinted at `now_ns`, when the tint lasts
// `fade_ns`: 1 at first, 0 from the end on, and 0 always when it lasts no time.
f32 follow_fade(u64 marked_ns, u64 now_ns, u64 fade_ns);

#endif
