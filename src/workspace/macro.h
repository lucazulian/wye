// workspace/macro: a macro, what a person did at the keyboard, kept to be done again.
//
// A macro is a list of steps. A step is a named action, written as the keymap writes it
// ("move-line-end", "open-project:/path"), or text that was typed. A file holds one macro
// as JSON:
//
//   [ {"action": "move-line-end"}, {"text": "; "}, {"action": "move-down"} ]
//
// The application records the steps and runs them; this module keeps them, writes the file
// and reads it. A file is untrusted input: one that is not a list of steps is refused with
// a message, and nothing here knows which actions exist (running a step finds that out).
#ifndef WYE_MACRO_H
#define WYE_MACRO_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

#define MACRO_MAX_STEPS 10000
// The bytes of every action and text of a macro together; no larger file is read either.
#define MACRO_MAX_BYTES (1u << 20)
// "macro-run:" and a name fit in the action of a key binding, 47 bytes.
#define MACRO_MAX_NAME 37

typedef enum MacroStepKind { MACRO_ACTION, MACRO_TEXT } MacroStepKind;

typedef struct MacroStep {
    MacroStepKind kind;
    char *text; // the action with its argument, or what was typed; malloc'd, ends with a NUL
    u32 len;
} MacroStep;

typedef struct Macro {
    Array(MacroStep) steps;
    u32 bytes; // of every step's text
} Macro;

// Empties the macro and frees what it holds.
void macro_clear(Macro *m);

// Appends a step. Text typed after text joins the step before it, so a word is one step.
// False, with the macro as it was, when it is full (MACRO_MAX_STEPS, MACRO_MAX_BYTES), when
// the step is empty or not valid UTF-8, when an action holds a control character, and when
// text holds a NUL.
bool macro_add_action(Macro *m, Str action);
bool macro_add_text(Macro *m, Str text);

// The macro as the JSON of a file, appended to `out`.
void macro_write(const Macro *m, ByteBuf *out);

// Replaces the macro with the one a file holds. False, with the macro empty and *error
// (may be NULL) set in `arena`, when the text is not a list of steps or holds more than
// a macro may.
bool macro_parse(Macro *m, Str json, Arena *arena, Str *error);

// Whether a macro can be saved under the name: 1 to MACRO_MAX_NAME bytes of letters,
// digits, '-', '_' and '.', not starting with a '.'; the file is NAME.json.
bool macro_name_valid(Str name);

// The names of the macros saved in a folder (its NAME.json files with a valid name),
// sorted, in `arena`. Returns how many; 0 also when the folder is missing.
u32 macro_list(Arena *arena, const char *dir, Str **names);

#endif
