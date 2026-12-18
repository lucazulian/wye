#include "workspace/macro.h"

#include "base/json.h"
#include "base/utf8.h"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>

void macro_clear(Macro *m) {
    // Ignored by mutation testing: a leak, which the tests cannot see without LSan.
    for (usize i = 0; i < m->steps.len; i++) free(m->steps.items[i].text); // mutate: ignore
    array_free(&m->steps);                                                 // mutate: ignore
    *m = (Macro){0};
}

static bool has_room(const Macro *m, usize len, bool new_step) {
    return len <= MACRO_MAX_BYTES - m->bytes && (!new_step || m->steps.len < MACRO_MAX_STEPS);
}

// Whether a byte below `lowest` is in the text.
static bool has_byte_below(Str s, u8 lowest) {
    for (usize i = 0; i < s.len; i++)
        if ((u8)s.ptr[i] < lowest) return true;
    return false;
}

// An action is a word of the keymap: nothing below a space. Text may hold a tab.
static bool step_valid(MacroStepKind kind, Str text) {
    return text.len > 0 && utf8_valid(text) && !has_byte_below(text, kind == MACRO_ACTION ? 32 : 1);
}

static bool add_step(Macro *m, MacroStepKind kind, Str text) {
    if (!step_valid(kind, text)) return false;
    MacroStep *last = m->steps.len ? &array_last(&m->steps) : NULL;
    bool joins = kind == MACRO_TEXT && last && last->kind == MACRO_TEXT;
    if (!has_room(m, text.len, !joins)) return false;
    MacroStep step = joins ? *last : (MacroStep){.kind = kind};
    step.text = realloc(step.text, step.len + text.len + 1);
    ASSERT(step.text);
    memcpy(step.text + step.len, text.ptr, text.len);
    step.len += (u32)text.len;
    step.text[step.len] = 0;
    if (joins)
        *last = step;
    else
        array_push(&m->steps, step);
    m->bytes += (u32)text.len;
    return true;
}

bool macro_add_action(Macro *m, Str action) {
    return add_step(m, MACRO_ACTION, action);
}

bool macro_add_text(Macro *m, Str text) {
    return add_step(m, MACRO_TEXT, text);
}

void macro_write(const Macro *m, ByteBuf *out) {
    JsonWriter w = json_writer_pretty(out, 2);
    json_begin_array(&w);
    for (usize i = 0; i < m->steps.len; i++) {
        const MacroStep *step = &m->steps.items[i];
        json_begin_object(&w);
        json_key(&w, step->kind == MACRO_ACTION ? "action" : "text");
        json_write_str(&w, (Str){step->text, step->len});
        json_end_object(&w);
    }
    json_end_array(&w);
    array_push(out, '\n');
}

static bool refuse(Macro *m, Arena *arena, Str *error, Str why) {
    macro_clear(m);
    if (error) *error = str_dup(arena, why);
    return false;
}

bool macro_parse(Macro *m, Str json, Arena *arena, Str *error) {
    macro_clear(m);
    if (error) *error = (Str){0};
    if (json.len > MACRO_MAX_BYTES) return refuse(m, arena, error, S("the file is too large"));
    ArenaMark scratch = scratch_begin(arena);
    Str json_error = {0};
    const JsonValue *root = json_parse(scratch.arena, json, &json_error);
    Str why = {0};
    if (!root)
        why = json_error.len ? json_error : S("not JSON");
    else if (root->type != JSON_ARRAY)
        why = S("a macro is a list of steps");
    for (u32 i = 0; !why.len && i < root->item_count; i++) {
        const JsonValue *action = json_get(root->items[i], "action");
        const JsonValue *text = json_get(root->items[i], "text");
        bool is_action = action && action->type == JSON_STRING;
        bool is_text = text && text->type == JSON_STRING;
        MacroStepKind kind = is_action ? MACRO_ACTION : MACRO_TEXT;
        const char *problem = NULL;
        if (is_action == is_text)
            problem = "expected {\"action\": \"...\"} or {\"text\": \"...\"}";
        else if (!step_valid(kind, is_action ? action->string : text->string))
            problem = is_action ? "not the name of an action" : "not text that can be typed";
        else if (!add_step(m, kind, is_action ? action->string : text->string))
            problem = "more than a macro may hold";
        if (problem) why = str_fmt(scratch.arena, "step %u: %s", i + 1, problem);
    }
    bool ok = !why.len;
    if (!ok) refuse(m, arena, error, why);
    scratch_end(scratch); // mutate: ignore (scratch released; nothing to see)
    return ok;
}

bool macro_name_valid(Str name) {
    if (name.len == 0 || name.len > MACRO_MAX_NAME || name.ptr[0] == '.') return false;
    for (usize i = 0; i < name.len; i++) {
        char c = name.ptr[i];
        bool word = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!word && c != '-' && c != '_' && c != '.') return false;
    }
    return true;
}

static int name_cmp(const void *a, const void *b) {
    return str_cmp(*(const Str *)a, *(const Str *)b);
}

u32 macro_list(Arena *arena, const char *dir, Str **names) {
    *names = NULL;
    DIR *d = opendir(dir);
    if (!d) return 0;
    Array(Str) found = {0};
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        Str file = str_from_cstr(e->d_name);
        if (!str_ends_with(file, S(".json"))) continue;
        Str name = {file.ptr, file.len - 5};
        if (macro_name_valid(name)) array_push(&found, str_dup(arena, name));
    }
    closedir(d); // mutate: ignore (a handle released: no test sees it)
    u32 count = (u32)found.len;
    if (count) {
        qsort(found.items, count, sizeof(Str), name_cmp);
        *names = arena_alloc_n(arena, Str, count);
        memcpy(*names, found.items, count * sizeof(Str));
    }
    array_free(&found); // mutate: ignore (a leak, which the tests cannot see without LSan)
    return count;
}
