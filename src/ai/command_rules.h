// ai/command_rules: which commands an agent may run without asking, and which it may never run;
// and which folder a command goes to (cmdrules_folder).
//
// A rule is a few words, such as "make test" or "git push". An allow rule lets a command run
// without the person's yes, in ask mode, when the command is one simple command whose first
// words are the rule's: "make test -j4" matches "make test", "make test; rm x" does not, nor
// does anything with a pipe, a redirection, a substitution, a quote or a variable before the
// program. A deny rule refuses a command, in every mode, when its words appear one after the
// other in any of the commands it holds, quoted or not: "cd a && git push", "sh -c 'git push'"
// and "echo git push" all match "git push"; "git ; push" does not. Neither is a boundary an agent
// cannot get around (`git -C . push` is not "git push"); the sandbox is. They spare questions and
// stop the usual mistakes.
//
// The person's rules come from their settings (ai.allowed_commands, ai.denied_commands), and a
// project's allow rules from a file in the configuration folder that Wye writes when the person
// chooses to always run a command there: never from the project, which an agent can change.
// Headless.
#ifndef WYE_AI_COMMAND_RULES_H
#define WYE_AI_COMMAND_RULES_H

#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/str.h"

#define CMDRULE_MAX_WORDS 8 // words of a rule
#define CMDRULE_MAX_LEN 200 // bytes of a rule
#define CMDRULES_PER_PROJECT 200

typedef struct CommandRules {
    Array(char *) allow;
    Array(char *) deny;
} CommandRules;

void cmdrules_free(CommandRules *r);
void cmdrules_clear(CommandRules *r);

// A rule written as it is kept: its words, one space between them. False, with `out` empty,
// for one that is empty, too long, has too many words, or holds a character that is not a
// plain part of a word (`;&|<>()$` and quotes, backquotes, backslashes, control characters).
bool cmdrules_normalize(Arena *arena, Str rule, Str *out);
// Adds a rule to a list, normalized, unless it is invalid or there already. False when not
// added.
bool cmdrules_add(CommandRules *r, bool deny, Str rule);
// Adds the strings of a JSON array of rules (a setting). Returns how many were invalid.
u32 cmdrules_add_json(CommandRules *r, bool deny, const JsonValue *list);

// Whether the command runs without asking: one simple command that begins with an allow rule.
bool cmdrules_allows(const CommandRules *r, Str command);
// The deny rule the command matches, or NULL.
const char *cmdrules_denies(const CommandRules *r, Str command);
// The rule "always run" would add for this command: its program, and a second word when that
// is a plain name (a subcommand: "make test", "git status", "cargo build"), not an option or a
// path. Empty when the command is not one simple command.
Str cmdrules_suggest(Arena *arena, Str command);

// The folder a shell command says it works in: the last one named by `cd DIR`, `pushd DIR` or
// `git -C DIR`, a relative one taken from `root` (absolute, with no `.` or `..` parts) and from
// the folders the command went to before it. False when no folder is named, or when the last
// cannot be known without a shell: a variable, `~`, a substitution, a pattern, `cd` alone,
// `cd -`, `popd`. The folder is written in `arena`, absolute, with no `.`, `..` or empty parts.
// Nothing is read from disk: an agent's command tells where the agent went, so that the thread
// can say which branch it works on.
bool cmdrules_folder(Arena *arena, Str root, Str command, Str *folder);

// The project's allow rules, kept in `file` (a JSON object of folder to list of rules), added
// to `r`. A missing file is no rules. False when the file cannot be read as such.
bool cmdrules_load_project(CommandRules *r, const char *file, Str project);
// Adds a rule to the project's list in `file`, writing it again whole. False, with why, when
// the rule is invalid, the project has too many, or the file cannot be written.
bool cmdrules_save_project(Arena *arena, const char *file, Str project, Str rule, Str *error);

#endif
