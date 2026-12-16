// ai/inline_assist: the inline assistant's requests and answers. A part of a file is rewritten
// as the person describes, or a shell command is written for a terminal from a description.
// Headless: the app sends the request and puts the answer in place.
//
// The answer is the model's and is read as hostile: a fence around it is taken off, and a
// command for a terminal is one line of printable text, never a line break or a control
// character (which the terminal would take as Enter or as keys).
#ifndef WYE_AI_INLINE_ASSIST_H
#define WYE_AI_INLINE_ASSIST_H

#include "base/arena.h"
#include "base/str.h"

#define INLINE_ASSIST_CONTEXT KB(8)      // bytes of the file before and after the part sent
#define INLINE_ASSIST_MAX_ANSWER KB(256) // longer answers are refused

typedef struct InlineAssistFile {
    Str path;     // as the project names it
    Str language; // the language's name, or empty
    Str before;   // up to INLINE_ASSIST_CONTEXT bytes before the part, whole lines
    Str part;     // what is to be rewritten; empty to insert at the cursor
    Str after;    // up to INLINE_ASSIST_CONTEXT bytes after it, whole lines
} InlineAssistFile;

// The system prompt and the message for rewriting a part of a file as `prompt` says.
Str inline_assist_system(void);
Str inline_assist_message(Arena *arena, const InlineAssistFile *file, Str prompt);
// The same for a terminal: `screen` is what it shows (its last lines), `shell` the shell's
// name or empty.
Str inline_assist_command_system(void);
Str inline_assist_command_message(Arena *arena, Str screen, Str shell, Str prompt);

// The new text of the part from an answer: a fence around the whole answer is taken off, and
// so is the line break the fence leaves at the end when the part did not end with one. False
// when the answer is not UTF-8 text or is longer than INLINE_ASSIST_MAX_ANSWER.
bool inline_assist_answer(Arena *arena, Str answer, Str part, Str *out);
// The command from an answer: unfenced, its first line that is not empty, trimmed, with no
// control character. False when there is none. *more says other lines were left out.
bool inline_assist_command(Arena *arena, Str answer, Str *out, bool *more);

// The lines around [start, end) of `text` that inline_assist_message sends: whole lines, at
// most INLINE_ASSIST_CONTEXT bytes each side.
void inline_assist_context(Str text, u32 start, u32 end, u32 *from, u32 *to);

#endif
