// ai/rules: the project's rules file, the instructions a project writes for agents
// (AGENTS.md, CLAUDE.md, .rules...), read into the system prompt of Wye's own agent.
// Headless.
//
// One file is used: the first of rules_file_names() found at the top of the folder, in
// order. Only a regular file whose real path is inside the folder counts (a link that leads
// out of it is passed over, as are folders and files that are not UTF-8 text). The text is
// cut at RULES_MAX bytes. It is text for the model to read: nothing in it is run, and it is
// sent only to the agent's own provider, like the files the agent reads.
#ifndef WYE_AI_RULES_H
#define WYE_AI_RULES_H

#include "base/arena.h"
#include "base/str.h"

#define RULES_MAX KB(64) // bytes of a rules file sent to the model

// The names looked for, in their order.
const char *const *rules_file_names(u32 *count);

typedef struct ProjectRules {
    const char *name; // one of rules_file_names(); NULL when there is none
    Str text;         // in the arena, at most RULES_MAX bytes, valid UTF-8
    u64 size;         // of the whole file
    bool cut;         // the file was longer than text
} ProjectRules;

// The file that would be used, without reading it: its name, or NULL.
const char *rules_find(const char *root);
// Reads the rules file of the folder `root`. False, with out->name NULL, when there is none.
bool rules_read(const char *root, Arena *arena, ProjectRules *out);
// The rules as a part of a system prompt, starting with a blank line; "" for none.
Str rules_prompt(Arena *arena, const ProjectRules *rules);

#endif
