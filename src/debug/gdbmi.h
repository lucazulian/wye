// debug/gdbmi: what gdb writes when it is driven through its machine interface (GDB/MI,
// "gdb --interpreter=mi2"), one line at a time. Headless.
//
// A line is a record: the answer to a command ("12^done,value=\"3\""), news about the
// program ("*stopped,reason=..."), a notification ("=breakpoint-modified,..."), or text for
// a person (the console, the target's output, the log). The results of a record are a tree
// of named strings, tuples and lists.
//
// gdb is another program, and what the target prints passes through it: a line is untrusted
// input. Depth and counts are bounded and a line that does not parse gives false.
#ifndef WYE_GDBMI_H
#define WYE_GDBMI_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

#define MI_MAX_DEPTH 64
#define MI_MAX_VALUES 200000 // in one record

typedef enum MiKind {
    MI_RESULT,  // ^done, ^running, ^connected, ^error, ^exit
    MI_EXEC,    // *stopped, *running
    MI_STATUS,  // +download
    MI_NOTIFY,  // =thread-created, =breakpoint-modified...
    MI_CONSOLE, // ~"text": what the command line would print
    MI_TARGET,  // @"text": what the program prints, when gdb can tell
    MI_LOG,     // &"text": gdb's own messages, and the echo of commands
    MI_PROMPT,  // (gdb)
    MI_OTHER,   // anything else: output of the program on gdb's own terminal
} MiKind;

typedef enum MiType { MI_STRING, MI_TUPLE, MI_LIST } MiType;

typedef struct MiValue {
    MiType type;
    Str name;   // empty for the items of a list of values
    Str string; // MI_STRING: unescaped
    struct MiValue **items;
    u32 count;
} MiValue;

typedef struct MiRecord {
    MiKind kind;
    i64 token;       // the number of the command it answers; -1 for none
    Str klass;       // "done", "stopped", "breakpoint-modified"...
    MiValue results; // a tuple of what follows the class
    Str text;        // of a stream record, unescaped; of MI_OTHER, the line itself
} MiRecord;

// Parses one line, without its line end. Everything of *out is in the arena. False when the
// line starts as a record and does not continue as one.
bool mi_parse(Arena *arena, Str line, MiRecord *out);

// The member of a tuple (or the first item of a list of results) with that name; NULL when
// there is none, or v is not a tuple or a list.
const MiValue *mi_get(const MiValue *v, const char *name);
// The string of a value; the fallback when it is NULL or not a string.
Str mi_str(const MiValue *v, Str fallback);
// mi_str(mi_get(v, name)).
Str mi_text(const MiValue *v, const char *name);
// A string value as a number: decimal, or hexadecimal with 0x. The fallback otherwise.
i64 mi_int(const MiValue *v, i64 fallback);

// Appends s as a C string of MI: quoted, with what must be escaped.
void mi_quote(ByteBuf *out, Str s);

#endif
