// ai/rule_library: the person's own rules for agents, kept as Markdown files in a folder of the
// configuration (`<config>/rules/NAME.md`), whatever the project. Headless.
//
// A rule file may start with a header between two lines `---`, with `title: ...` and
// `default: true`. A default rule goes with every message to Wye's own agent, in its system
// prompt after the project's rules file; any rule can also be added to one message (an
// @-mention or /rule). The rest of the file is the rule's text. Only names made of letters,
// digits, '-', '_', '.' and ' ' and ending in .md are listed; links, folders and files that are
// not UTF-8 text are passed over, and a rule is cut at RULE_MAX bytes.
#ifndef WYE_AI_RULE_LIBRARY_H
#define WYE_AI_RULE_LIBRARY_H

#include "base/arena.h"
#include "base/str.h"

#define RULE_MAX KB(64)          // bytes of one rule sent to a model
#define RULE_LIBRARY_MAX 256     // files listed
#define RULE_DEFAULT_MAX KB(128) // bytes of all the default rules together in a prompt

typedef struct Rule {
    Str name;  // the file's name without .md
    Str title; // from the header; the name when there is none
    bool is_default;
    Str text; // the text after the header, at most RULE_MAX bytes
    bool cut; // the text was longer
} Rule;

// The header and the text of a rule file's contents. Never fails: a malformed header is text.
Rule rule_parse(Str name, Str contents);
// The contents again with `default:` set to `on` in its header, which is added when there is
// none; the rest of the file as it was.
Str rule_set_default(Arena *arena, Str contents, bool on);
// Whether a name may be a rule's (and a file's) name.
bool rule_name_valid(Str name);

// The rules of a folder, sorted by name, in arena. 0 when there is no such folder.
u32 rule_library_list(const char *dir, Arena *arena, Rule **out);
// The default rules as a part of a system prompt, starting with a blank line; "" when there are
// none. At most RULE_DEFAULT_MAX bytes: later rules are left out, and the prompt says so.
Str rule_library_prompt(Arena *arena, const Rule *rules, u32 count);
// A rule as the text added in front of one message.
Str rule_block(Arena *arena, const Rule *rule);

#endif
