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
    // What follows the command when it ended with 0 (or stands alone, without a command).
    Str flash;        // a UF2 file to write to the board over USB; empty for none
    Str flash_port;   // which serial port is the board's; empty for the only one on USB
    Str flash_volume; // which bootloader drive; empty for the only one
    bool monitor;     // then show what the board prints, in a serial monitor
    Str monitor_port; // empty: the flash's port
    u32 monitor_baud; // 0: the settings' speed
    // A coverage report the command writes (documentation/coverage.md), from the task's
    // folder when relative; loaded when the task ends. Empty for none.
    Str coverage;
} Task;
typedef Array(Task) Tasks;

// Appends the tasks of a file: a list of
//   { "label": "test", "command": "make", "args": ["test"], "cwd": "", "env": {} }
// and, for a board on USB,
//   { "label": "flash", "command": "make firmware", "flash": "build/app.uf2", "monitor": true }
// where "flash" may be { "file", "port", "volume" } and "monitor" { "port", "baud" }. A task
// needs a command, a flash or a monitor. A task whose command writes a coverage report names
// it: { "label": "cover", "command": "make coverage", "coverage": "build/lcov.info" }.
bool tasks_load(Tasks *tasks, Str json, bool project, Arena *arena, Str *error);
// The task a label names: the person's own before a project's of the same name. For a label
// that was typed, not chosen from the list, a project's task is no answer: what was typed is
// then a command.
const Task *tasks_find(const Tasks *tasks, Str label, bool typed);
void tasks_free(Tasks *tasks);
// A word as the shell must see it to take it literally.
Str tasks_quote(Arena *arena, Str word);

#endif
