#include "workspace/tasks.h"

#include "base/json.h"

Str tasks_quote(Arena *arena, Str w) {
    bool plain = w.len > 0;
    for (usize i = 0; i < w.len; i++) {
        char c = w.ptr[i];
        plain &= (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                 (c && strchr("-_./=:,+@%", c));
    }
    if (plain) return w;
    ByteBuf b = {0};
    array_push(&b, '\'');
    for (usize i = 0; i < w.len; i++) {
        if (w.ptr[i] == '\'')
            array_append(&b, (const u8 *)"'\\''", 4);
        else
            array_push(&b, (u8)w.ptr[i]);
    }
    array_push(&b, '\'');
    Str out = str_dup(arena, (Str){(char *)b.items, b.len});
    array_free(&b);
    return out;
}

bool tasks_load(Tasks *tasks, Str json, bool project, Arena *arena, Str *error) {
    const JsonValue *list = json_parse(arena, json, error);
    if (!list) return false;
    if (list->type != JSON_ARRAY) {
        if (error) *error = S("tasks must be a JSON array of { label, command }");
        return false;
    }
    for (u32 i = 0; i < list->item_count; i++) {
        const JsonValue *v = list->items[i], *args = json_get(v, "args"), *env = json_get(v, "env");
        Task t = {.command = json_str(json_get(v, "command"), S("")),
                  .cwd = json_str(json_get(v, "cwd"), S("")),
                  .coverage = str_trim(json_str(json_get(v, "coverage"), S(""))),
                  .project = project};
        const JsonValue *flash = json_get(v, "flash"), *monitor = json_get(v, "monitor");
        if (flash && flash->type == JSON_STRING) {
            t.flash = flash->string;
        } else if (flash && flash->type == JSON_OBJECT) {
            t.flash = json_str(json_get(flash, "file"), S(""));
            t.flash_port = json_str(json_get(flash, "port"), S(""));
            t.flash_volume = json_str(json_get(flash, "volume"), S(""));
        }
        if (monitor && monitor->type == JSON_OBJECT) {
            t.monitor = true;
            t.monitor_port = json_str(json_get(monitor, "port"), S(""));
            i64 baud = json_int(json_get(monitor, "baud"), 0);
            t.monitor_baud = baud > 0 && baud <= 4000000 ? (u32)baud : 0;
        } else {
            t.monitor = json_bool(monitor, false);
        }
        if (!t.monitor_port.len) t.monitor_port = t.flash_port;
        if (!t.command.len && !t.flash.len && !t.monitor) continue;
        for (u32 k = 0; t.command.len && args && args->type == JSON_ARRAY && k < args->item_count;
             k++)
            t.command = str_fmt(arena, "%.*s %.*s", STR_ARG(t.command),
                                STR_ARG(tasks_quote(arena, json_str(args->items[k], S("")))));
        for (u32 k = 0; env && env->type == JSON_OBJECT && k < env->member_count; k++)
            array_push(&t.env, str_fmt(arena, "%.*s=%.*s", STR_ARG(env->members[k].key),
                                       STR_ARG(json_str(env->members[k].value, S("")))));
        Str fallback = t.command.len ? t.command
                       : t.flash.len ? str_fmt(arena, "flash %.*s", STR_ARG(t.flash))
                                     : S("serial monitor");
        t.label = json_str(json_get(v, "label"), fallback);
        array_push(tasks, t);
    }
    return true;
}

const Task *tasks_find(const Tasks *tasks, Str label, bool typed) {
    const Task *theirs = NULL;
    for (usize i = 0; i < tasks->len; i++) {
        const Task *t = &tasks->items[i];
        if (!str_eq(t->label, label)) continue;
        if (!t->project) return t;
        if (!theirs) theirs = t;
    }
    return typed ? NULL : theirs;
}

void tasks_free(Tasks *tasks) {
    for (usize i = 0; i < tasks->len; i++) array_free(&tasks->items[i].env);
    array_free(tasks);
}
