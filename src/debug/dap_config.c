// Launch configurations: debug.json, and the adapters Wye knows how to start.
#include "debug/dap.h"

#include "platform/os.h"
#include "platform/process.h"

#define MAX_CONFIGS 256
#define MAX_COMMAND_WORDS 64

static bool is_object(const JsonValue *v) {
    return v && v->type == JSON_OBJECT;
}

bool dap_configs_load(DapConfigs *configs, Str json, bool project, Arena *arena, Str *error) {
    const JsonValue *root = json_parse(arena, json, error);
    if (!root) return false;
    const JsonValue *list = is_object(root) ? json_get(root, "configurations") : root;
    if (!list || list->type != JSON_ARRAY) {
        if (error) *error = S("debug configurations must be a JSON array of { label, program }");
        return false;
    }
    for (u32 i = 0; i < list->item_count && configs->len < MAX_CONFIGS; i++) {
        const JsonValue *v = list->items[i];
        if (!is_object(v)) continue;
        DapConfig c = {.raw = v, .project = project};
        c.adapter = json_str(json_get(v, "adapter"), json_str(json_get(v, "type"), S("lldb-dap")));
        // A NUL would cut the path short where it becomes a C string.
        Str python = json_str(json_get(v, "python"), S(""));
        if (str_find_char(python, 0) == STR_NPOS) c.python = python;
        c.attach = str_eq(json_str(json_get(v, "request"), S("launch")), S("attach"));
        c.label = json_str(json_get(v, "label"), json_str(json_get(v, "name"), S("")));
        if (!c.label.len) c.label = json_str(json_get(v, "program"), c.adapter);
        const JsonValue *command = json_get(v, "command");
        if (command && command->type == JSON_STRING && command->string.len) {
            array_push(&c.command, command->string);
        } else if (command && command->type == JSON_ARRAY) {
            for (u32 k = 0; k < command->item_count && k < MAX_COMMAND_WORDS; k++)
                if (command->items[k]->type == JSON_STRING)
                    array_push(&c.command, command->items[k]->string);
        }
        array_push(configs, c);
    }
    return true;
}

void dap_configs_free(DapConfigs *configs) {
    for (usize i = 0; i < configs->len; i++) array_free(&configs->items[i].command);
    array_free(configs);
}

static char **words(Arena *arena, const char *a, const char *b, const char *c) {
    char **argv = arena_alloc_n(arena, char *, 4);
    argv[0] = (char *)a;
    argv[1] = (char *)b;
    argv[2] = (char *)c;
    return argv;
}

char **dap_adapter_command(const DapConfig *config, Arena *arena, Str *error) {
    Str none = {0};
    if (!error) error = &none;
    if (config->command.len) {
        char **argv = arena_alloc_n(arena, char *, config->command.len + 1);
        for (usize i = 0; i < config->command.len; i++)
            argv[i] = str_cstr(arena, config->command.items[i]);
        if (!strchr(argv[0], '/')) {
            char *found = process_find(arena, argv[0]);
            if (!found) {
                *error = str_fmt(arena, "%s is not installed", argv[0]);
                return NULL;
            }
            argv[0] = found;
        }
        return argv;
    }
    Str adapter = config->adapter;
    char *program;
    if (str_eq(adapter, S("lldb-dap")) || str_eq(adapter, S("lldb"))) {
        if ((program = process_find(arena, "lldb-dap")) != NULL) return words(arena, program, 0, 0);
#ifdef __APPLE__
        // Xcode keeps it out of PATH; xcrun knows where the chosen Xcode is.
        static const char *const places[] = {
            "/Applications/Xcode.app/Contents/Developer/usr/bin/lldb-dap",
            "/Library/Developer/CommandLineTools/usr/bin/lldb-dap",
        };
        for (usize i = 0; i < ARRAY_LEN(places); i++)
            if (os_file_info(places[i]).exists) return words(arena, places[i], 0, 0);
        if (os_file_info("/usr/bin/xcrun").exists)
            return words(arena, "/usr/bin/xcrun", "lldb-dap", 0);
#endif
        if ((program = process_find(arena, "lldb-vscode")) != NULL) // its name before LLVM 18
            return words(arena, program, 0, 0);
        *error = S("lldb-dap is not installed");
        return NULL;
    }
    if (str_eq(adapter, S("gdb"))) {
        if ((program = process_find(arena, "gdb")) != NULL)
            return words(arena, program, "--interpreter=dap", 0);
        *error = S("gdb is not installed");
        return NULL;
    }
    if (str_eq(adapter, S("gdb-mi"))) {
        // Wye's own adapter (debug/gdb_adapter.h): a program beside the editor, or the
        // editor itself where it is installed alone.
        char *self = process_self(arena);
        char *slash = self ? strrchr(self, '/') : NULL;
        if (slash) {
            char *beside =
                str_cstr(arena, str_fmt(arena, "%.*s/wye-gdb", (int)(slash - self), self));
            if (os_file_info(beside).exists) return words(arena, beside, 0, 0);
            if (!strcmp(slash + 1, "wye")) return words(arena, self, "gdb-adapter", 0);
        }
        *error = S("wye-gdb, the adapter that drives gdb, is not beside the editor");
        return NULL;
    }
    if (dap_config_is_python(config)) {
        if (config->python.len) {
            program = str_cstr(arena, config->python);
            if (os_file_info(program).exists) return words(arena, program, "-m", "debugpy.adapter");
            *error = str_fmt(arena, "the Python interpreter %s is not there", program);
            return NULL;
        }
        if ((program = process_find(arena, "python3")) != NULL)
            return words(arena, program, "-m", "debugpy.adapter");
        *error = S("python3 is not installed");
        return NULL;
    }
    if (adapter.len > 80) adapter.len = 80;
    *error =
        str_fmt(arena, "unknown debug adapter \"%.*s\": give its \"command\"", STR_ARG(adapter));
    return NULL;
}

bool dap_config_is_python(const DapConfig *config) {
    return str_eq(config->adapter, S("debugpy")) || str_eq(config->adapter, S("python"));
}

static Str substitute(Arena *arena, Str s, Str root) {
    Str var = S("${workspaceFolder}");
    for (u32 guard = 0; guard < 16; guard++) {
        usize at = str_find(s, var);
        if (at == STR_NPOS) break;
        s = str_fmt(arena, "%.*s%.*s%.*s", STR_ARG(str_sub(s, 0, at)), STR_ARG(root),
                    STR_ARG(str_sub(s, at + var.len, s.len)));
    }
    return s;
}

static void write_value(JsonWriter *w, const JsonValue *v, Str root, Arena *arena) {
    switch (v->type) {
    case JSON_STRING:
        json_write_str(w, substitute(arena, v->string, root));
        break;
    case JSON_ARRAY:
        json_begin_array(w);
        for (u32 i = 0; i < v->item_count; i++) write_value(w, v->items[i], root, arena);
        json_end_array(w);
        break;
    case JSON_OBJECT:
        json_begin_object(w);
        for (u32 i = 0; i < v->member_count; i++) {
            json_key(w, str_cstr(arena, v->members[i].key));
            write_value(w, v->members[i].value, root, arena);
        }
        json_end_object(w);
        break;
    default:
        json_write_value(w, v);
    }
}

Str dap_launch_arguments(const DapConfig *config, const char *root_path, Arena *arena) {
    static const char *const own[] = {"label", "name", "adapter", "type", "command", "request"};
    Str root = str_from_cstr(root_path);
    bool lldb = str_eq(config->adapter, S("lldb-dap")) || str_eq(config->adapter, S("lldb"));
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    bool has_cwd = false;
    for (u32 i = 0; is_object(config->raw) && i < config->raw->member_count; i++) {
        Str key = config->raw->members[i].key;
        const JsonValue *v = config->raw->members[i].value;
        bool skip = str_find_char(key, 0) != STR_NPOS;
        for (usize k = 0; k < ARRAY_LEN(own); k++) skip |= str_eq(key, str_from_cstr(own[k]));
        // When a key is repeated the last one wins, here as for the reader.
        if (skip || json_get(config->raw, str_cstr(arena, key)) != v) continue;
        json_key(&w, str_cstr(arena, key));
        bool path = str_eq(key, S("program")) || str_eq(key, S("cwd"));
        if (path && v->type == JSON_STRING) {
            Str s = substitute(arena, v->string, root);
            if (str_eq(s, S(".")))
                s = root;
            else if (s.len && s.ptr[0] != '/')
                s = str_fmt(arena, "%.*s/%.*s", STR_ARG(root), STR_ARG(s));
            json_write_str(&w, s);
            has_cwd |= str_eq(key, S("cwd"));
        } else if (lldb && str_eq(key, S("env")) && v->type == JSON_OBJECT) {
            // lldb-dap wants a list of "NAME=value".
            json_begin_array(&w);
            for (u32 k = 0; k < v->member_count; k++)
                json_write_str(
                    &w, str_fmt(arena, "%.*s=%.*s", STR_ARG(v->members[k].key),
                                STR_ARG(substitute(arena, json_str(v->members[k].value, S("")),
                                                   root))));
            json_end_array(&w);
        } else {
            write_value(&w, v, root, arena);
        }
    }
    if (!has_cwd) {
        json_key(&w, "cwd");
        json_write_str(&w, root);
    }
    if (dap_config_is_python(config) && config->python.len && !json_get(config->raw, "python")) {
        json_key(&w, "python");
        json_write_str(&w, config->python);
    }
    json_end_object(&w);
    Str text = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}
