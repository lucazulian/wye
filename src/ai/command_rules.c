#include "ai/command_rules.h"

#include "platform/os.h"

#include <stdlib.h>
#include <string.h>

// What ends a word and starts another command, or makes a command more than one.
static bool is_control(char c) {
    return c == ';' || c == '&' || c == '|' || c == '<' || c == '>' || c == '(' || c == ')' ||
           c == '`' || c == '$' || c == '\'' || c == '"' || c == '\\' || c == '{' || c == '}';
}

static bool is_space(char c) {
    return c == ' ' || c == '\t';
}

static bool is_break(char c) {
    return (u8)c < 0x20 || c == 0x7f;
}

void cmdrules_clear(CommandRules *r) {
    // The mutants of the two loops only leak, which LeakSanitizer does not see on macOS.
    for (usize i = 0; i < r->allow.len; i++) // mutate: ignore, a leak
        free(r->allow.items[i]);             // mutate: ignore, a leak
    for (usize i = 0; i < r->deny.len; i++)  // mutate: ignore, a leak
        free(r->deny.items[i]);              // mutate: ignore, a leak
    r->allow.len = r->deny.len = 0;
}

void cmdrules_free(CommandRules *r) {
    cmdrules_clear(r);     // mutate: ignore (only a leak)
    array_free(&r->allow); // mutate: ignore (only a leak)
    array_free(&r->deny);  // mutate: ignore (only a leak)
}

bool cmdrules_normalize(Arena *arena, Str rule, Str *out) {
    *out = S("");
    if (rule.len > CMDRULE_MAX_LEN) return false;
    char buf[CMDRULE_MAX_LEN];
    usize n = 0;
    u32 words = 0;
    for (usize i = 0; i < rule.len;) { // mutate: ignore, the inner loops stop at the end
        while (i < rule.len && is_space(rule.ptr[i])) i++;
        if (i >= rule.len) break;
        if (++words > CMDRULE_MAX_WORDS) return false;
        if (n) buf[n++] = ' ';
        for (; i < rule.len && !is_space(rule.ptr[i]); i++) {
            char c = rule.ptr[i];
            if (is_control(c) || is_break(c)) return false;
            buf[n++] = c;
        }
    }
    if (!words) return false;
    *out = str_dup(arena, (Str){buf, n});
    return true;
}

static bool has(const char *const *items, usize len, Str rule) {
    for (usize i = 0; i < len; i++)
        if (str_eq(str_from_cstr(items[i]), rule)) return true;
    return false;
}

bool cmdrules_add(CommandRules *r, bool deny, Str rule) {
    ArenaMark scratch = scratch_begin(NULL);
    Str norm;
    bool ok = cmdrules_normalize(scratch.arena, rule, &norm);
    if (ok) {
        if (deny)
            ok = !has((const char *const *)r->deny.items, r->deny.len, norm);
        else
            ok = !has((const char *const *)r->allow.items, r->allow.len, norm);
    }
    if (ok) {
        char *copy = malloc(norm.len + 1);
        ASSERT(copy);
        memcpy(copy, norm.ptr, norm.len);
        copy[norm.len] = 0;
        if (deny)
            array_push(&r->deny, copy);
        else
            array_push(&r->allow, copy);
    }
    scratch_end(scratch); // mutate: ignore (the scratch arena is held longer, nothing else)
    return ok;
}

u32 cmdrules_add_json(CommandRules *r, bool deny, const JsonValue *list) {
    u32 bad = 0;
    if (!list) return 0;
    if (list->type != JSON_ARRAY) return 1;
    for (u32 i = 0; i < list->item_count; i++) {
        const JsonValue *v = list->items[i];
        ArenaMark scratch = scratch_begin(NULL);
        Str norm;
        bool not_text = !v || v->type != JSON_STRING; // mutate: ignore, items are never NULL
        if (not_text || !cmdrules_normalize(scratch.arena, v->string, &norm))
            bad++;
        else
            cmdrules_add(r, deny, norm);
        scratch_end(scratch); // mutate: ignore (the scratch arena is held longer, nothing else)
    }
    return bad;
}

// The words of a command that is one simple command: no control character anywhere, and the
// first word is the program (not NAME=value). Returns how many were written, at most `cap`;
// 0 when it is not simple.
static u32 simple_words(Str command, Str *words, u32 cap) {
    u32 n = 0;
    // Ignored mutant: a control character at 0 stays in the first word, which no rule matches.
    for (usize i = 0; i < command.len; i++) // mutate: ignore
        if (is_control(command.ptr[i]) || is_break(command.ptr[i])) return 0;
    for (usize i = 0; i < command.len;) { // mutate: ignore, the break below ends it
        while (i < command.len && is_space(command.ptr[i])) i++;
        if (i >= command.len) break; // mutate: ignore (i never passes the end)
        usize start = i;
        while (i < command.len && !is_space(command.ptr[i])) i++;
        if (n < cap) words[n++] = str_sub(command, start, i);
    }
    if (n && str_find_char(words[0], '=') != STR_NPOS) return 0;
    return n;
}

// Whether `rule`'s words are words[at], words[at+1]...
static bool words_match(const Str *words, u32 count, u32 at, Str rule) {
    usize i = 0;
    for (u32 k = at;; k++) {
        usize start = i;
        // Ignored mutant: a kept rule ends with a NUL, which is not a space either.
        while (i < rule.len && rule.ptr[i] != ' ') i++; // mutate: ignore
        if (k >= count || !str_eq(words[k], str_sub(rule, start, i))) return false;
        if (i >= rule.len) return true;
        i++;
    }
}

bool cmdrules_allows(const CommandRules *r, Str command) {
    Str words[CMDRULE_MAX_WORDS];
    u32 n = simple_words(command, words, ARRAY_LEN(words));
    if (!n) return false;
    for (usize i = 0; i < r->allow.len; i++)
        if (words_match(words, n, 0, str_from_cstr(r->allow.items[i]))) return true;
    return false;
}

const char *cmdrules_denies(const CommandRules *r, Str command) {
    if (!r->deny.len) return NULL;
    // Every word, with control characters and quotes as separators. What ends one command and
    // starts another (; & | ( ) ` $ and line breaks) also leaves an empty word, which no rule's
    // word matches: "git ; push" is two commands, not "git push".
    ArenaMark scratch = scratch_begin(NULL);
    Array(Str) words = {0};
    for (usize i = 0; i < command.len;) {
        char c = command.ptr[i];
        if (is_space(c) || is_control(c) || is_break(c)) {
            if (c == ';' || c == '&' || c == '|' || c == '(' || c == ')' || c == '`' || c == '$' ||
                c == '\n' || c == '\r')
                array_push(&words, S(""));
            i++;
            continue;
        }
        usize start = i;
        while (i < command.len && !is_space(command.ptr[i]) && !is_control(command.ptr[i]) &&
               !is_break(command.ptr[i]))
            i++;
        array_push(&words, str_sub(command, start, i));
    }
    const char *found = NULL;
    for (usize k = 0; k < words.len && !found; k++) // mutate: ignore, words_match stops at len
        for (usize i = 0; i < r->deny.len && !found; i++)
            if (words_match(words.items, (u32)words.len, (u32)k, str_from_cstr(r->deny.items[i])))
                found = r->deny.items[i];
    array_free(&words);
    scratch_end(scratch);
    return found;
}

// A subcommand's name: letters, digits, and - _ : inside, starting with a letter or digit.
static bool is_name(Str w) {
    if (!w.len || w.ptr[0] == '-') return false;
    for (usize i = 0; i < w.len; i++) {
        char c = w.ptr[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '-' || c == '_' || c == ':';
        if (!ok) return false;
    }
    return true;
}

Str cmdrules_suggest(Arena *arena, Str command) {
    Str words[2];
    u32 n = simple_words(command, words, 2);
    if (!n) return S("");
    Str rule = words[0];
    // Ignored mutants: n >= 1 would read words[1] unset, which no sanitizer sees.
    if (n > 1 && is_name(words[1])) // mutate: ignore
        rule = str_fmt(arena, "%.*s %.*s", STR_ARG(words[0]), STR_ARG(words[1]));
    Str norm;
    return cmdrules_normalize(arena, rule, &norm) ? norm : S("");
}

bool cmdrules_load_project(CommandRules *r, const char *file, Str project) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool ok = true;
    if (os_read_file(scratch.arena, file, &text)) {
        const JsonValue *root = json_parse(scratch.arena, text, NULL);
        if (!root || root->type != JSON_OBJECT) ok = false;
        for (u32 i = 0; ok && i < root->member_count; i++)
            if (str_eq(root->members[i].key, project))
                cmdrules_add_json(r, false, root->members[i].value);
    }
    scratch_end(scratch); // mutate: ignore (the scratch arena is held longer, nothing else)
    return ok;
}

bool cmdrules_save_project(Arena *arena, const char *file, Str project, Str rule, Str *error) {
    ArenaMark scratch = scratch_begin(arena);
    Str norm, text;
    bool ok = false;
    const JsonValue *root = NULL;
    if (!cmdrules_normalize(scratch.arena, rule, &norm)) {
        *error = str_fmt(arena, "\"%.*s\" cannot be a rule", (int)MIN(rule.len, 80), rule.ptr);
        goto done;
    }
    if (os_read_file(scratch.arena, file, &text)) {
        root = json_parse(scratch.arena, text, NULL);
        if (!root || root->type != JSON_OBJECT) {
            *error = str_fmt(arena, "%s is not a JSON object", file);
            goto done;
        }
    }
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 4);
    json_begin_object(&w);
    bool written = false;
    for (u32 i = 0; root && i < root->member_count; i++) {
        const JsonMember *m = &root->members[i];
        json_key(&w, str_cstr(scratch.arena, m->key));
        if (!str_eq(m->key, project)) {
            json_write_value(&w, m->value);
            continue;
        }
        written = true;
        CommandRules rules = {0};
        cmdrules_add_json(&rules, false, m->value);
        if (rules.allow.len >= CMDRULES_PER_PROJECT) {
            cmdrules_free(&rules); // mutate: ignore (only a leak)
            array_free(&out);      // mutate: ignore (only a leak)
            *error = str_fmt(arena, "this project has %u rules already", CMDRULES_PER_PROJECT);
            goto done;
        }
        cmdrules_add(&rules, false, norm);
        json_begin_array(&w);
        for (usize k = 0; k < rules.allow.len; k++)
            json_write_str(&w, str_from_cstr(rules.allow.items[k]));
        json_end_array(&w);
        cmdrules_free(&rules); // mutate: ignore (only a leak)
    }
    if (!written) {
        json_key(&w, str_cstr(scratch.arena, project));
        json_begin_array(&w);
        json_write_str(&w, norm);
        json_end_array(&w);
    }
    json_end_object(&w);
    array_push(&out, '\n');
    ok = os_write_file(file, (Str){(const char *)out.items, out.len});
    array_free(&out); // mutate: ignore (only a leak)
    if (!ok) *error = str_fmt(arena, "%s cannot be written", file);
done:
    scratch_end(scratch); // mutate: ignore (the scratch arena is held longer, nothing else)
    return ok;
}
