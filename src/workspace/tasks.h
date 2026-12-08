// workspace/tasks: commands defined in tasks.json, to run in a terminal.
#ifndef WYE_TASKS_H
#define WYE_TASKS_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"

typedef struct Task {
    Str label;
    Str command;    // a line for the shell, arguments included
    Str cwd;        // empty for the project's folder
    Array(Str) env; // "NAME=value"
    bool project;   // from the project's file rather than the person's own
} Task;
typedef Array(Task) Tasks;

// Appends the tasks of a file: a list of
//   { "label": "test", "command": "make", "args": ["test"], "cwd": "", "env": {} }
bool tasks_load(Tasks *tasks, Str json, bool project, Arena *arena, Str *error);
void tasks_free(Tasks *tasks);
// A word as the shell must see it to take it literally.
Str tasks_quote(Arena *arena, Str word);

#endif
