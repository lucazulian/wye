#include "workspace/rebase.h"

#include <string.h>

// Indexed by RebaseAction; the first letter of each is its short form.
static const Str k_names[] = {S("pick"),   S("reword"), S("edit"),
                              S("squash"), S("fixup"),  S("drop")};

static bool blank(char c) {
    return c == ' ' || c == '\t';
}

static bool hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// The word at the start of s, up to a blank; *rest is what follows the blanks after it.
static Str first_word(Str s, Str *rest) {
    usize end = 0;
    while (end < s.len && !blank(s.ptr[end])) end++;
    usize next = end;
    while (next < s.len && blank(s.ptr[next])) next++;
    *rest = str_sub(s, next, s.len);
    return str_sub(s, 0, end);
}

// The action a word names, in full or by its letter; REBASE_OTHER when it names none.
static RebaseAction action_of(Str word) {
    for (usize i = 0; i < ARRAY_LEN(k_names); i++)
        if (str_eq(word, k_names[i]) || (word.len == 1 && word.ptr[0] == k_names[i].ptr[0]))
            return (RebaseAction)i;
    return REBASE_OTHER;
}

// One line that is neither blank nor a comment, without the blanks around it.
static RebaseEntry parse_line(Str line) {
    RebaseEntry other = {.action = REBASE_OTHER, .text = line};
    Str after, text;
    RebaseAction action = action_of(first_word(line, &after));
    if (action == REBASE_OTHER) return other;
    Str hash = first_word(after, &text);
    if (hash.len < 4 || hash.len > 64) return other;
    for (usize i = 0; i < hash.len; i++)
        if (!hex(hash.ptr[i])) return other;
    Str subject = text;
    if (str_starts_with(subject, S("#"))) {
        subject = str_sub(subject, 1, subject.len);
        while (subject.len && blank(subject.ptr[0])) subject = str_sub(subject, 1, subject.len);
    }
    return (RebaseEntry){.action = action, .hash = hash, .subject = subject, .text = text};
}

bool rebase_parse(Str text, RebaseTodo *out) {
    array_clear(out);
    if (text.len > REBASE_MAX_BYTES) return false;
    usize at = 0;
    while (at < text.len) {
        const char *nl = memchr(text.ptr + at, '\n', text.len - at);
        usize end = nl ? (usize)(nl - text.ptr) : text.len;
        usize start = at;
        at = end + 1;
        // The blanks around a line mean nothing to git, which also reads CRLF line ends.
        while (end > start && (text.ptr[end - 1] == '\r' || blank(text.ptr[end - 1]))) end--;
        while (start < end && blank(text.ptr[start])) start++;
        if (start == end || text.ptr[start] == '#') continue;
        if (out->len == REBASE_MAX_ENTRIES) {
            array_clear(out);
            return false;
        }
        array_push(out, parse_line(str_sub(text, start, end)));
    }
    return true;
}

Str rebase_action_name(RebaseAction action) {
    return (usize)action < ARRAY_LEN(k_names) ? k_names[action] : S("");
}

bool rebase_set_action(RebaseTodo *todo, u32 index, RebaseAction action) {
    if (index >= todo->len || (usize)action >= ARRAY_LEN(k_names)) return false;
    if (todo->items[index].action == REBASE_OTHER) return false;
    todo->items[index].action = action;
    return true;
}

bool rebase_move(RebaseTodo *todo, u32 from, u32 to) {
    if (from >= todo->len || to >= todo->len) return false;
    RebaseEntry moved = todo->items[from];
    if (moved.action == REBASE_OTHER) return false;
    RebaseEntry *items = todo->items;
    if (from < to)
        memmove(items + from, items + from + 1, (to - from) * sizeof *items);
    else
        memmove(items + to + 1, items + to, (from - to) * sizeof *items);
    items[to] = moved;
    return true;
}

// What an entry is to the entries after it.
typedef enum Role {
    ROLE_NOTHING, // a drop, a noop: as if the line were not there
    ROLE_MELD,    // needs something before it
    ROLE_STEP,    // anything else
} Role;

static Role role_of(const RebaseEntry *e) {
    RebaseAction action = e->action;
    if (action == REBASE_OTHER) {
        // `fixup -C`, or a drop of something that is not a hash: git knows them by their word.
        Str rest, word = first_word(e->text, &rest);
        if (str_eq(word, S("noop"))) return ROLE_NOTHING;
        action = action_of(word);
    }
    if (action == REBASE_DROP) return ROLE_NOTHING;
    return action == REBASE_SQUASH || action == REBASE_FIXUP ? ROLE_MELD : ROLE_STEP;
}

RebaseProblem rebase_validate(const RebaseTodo *todo, u32 *index) {
    u32 unused;
    if (!index) index = &unused;
    *index = 0;
    for (usize i = 0; i < todo->len; i++) {
        Role role = role_of(&todo->items[i]);
        if (role == ROLE_NOTHING) continue;
        if (role == ROLE_STEP) return REBASE_OK;
        *index = (u32)i;
        return REBASE_NO_PREVIOUS_COMMIT;
    }
    return REBASE_NOTHING_TO_DO;
}

Str rebase_problem_text(RebaseProblem problem) {
    switch (problem) {
    case REBASE_NOTHING_TO_DO:
        return S("No commit is left to apply.");
    case REBASE_NO_PREVIOUS_COMMIT:
        return S("A squash or fixup needs a commit before it.");
    default:
        return S("");
    }
}

Str rebase_serialize(const RebaseTodo *todo, Arena *arena) {
    ByteBuf out = {0};
    for (usize i = 0; i < todo->len; i++) {
        const RebaseEntry *e = &todo->items[i];
        if (e->action != REBASE_OTHER) {
            Str name = rebase_action_name(e->action);
            array_append(&out, name.ptr, name.len);
            array_push(&out, ' ');
            array_append(&out, e->hash.ptr, e->hash.len);
            if (e->text.len) array_push(&out, ' ');
        }
        array_append(&out, e->text.ptr, e->text.len);
        array_push(&out, '\n');
    }
    Str text = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}
