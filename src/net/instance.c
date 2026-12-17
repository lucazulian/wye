#include "net/instance.h"

#include "base/array.h"
#include "net/control.h"

#include <string.h>

Str instance_encode(Arena *arena, const InstanceRequest *request) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "cwd");
    json_write_str(&w, request->cwd);
    json_key(&w, "paths");
    json_begin_array(&w);
    for (u32 i = 0; i < request->path_count; i++) json_write_str(&w, request->paths[i]);
    json_end_array(&w);
    if (request->new_window) {
        json_key(&w, "new_window");
        json_write_bool(&w, true);
    }
    if (request->line) {
        json_key(&w, "line");
        json_write_int(&w, request->line);
    }
    json_end_object(&w);
    Str text = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return text;
}

// A path a C string can hold and the file system can name.
static bool usable(Str path) {
    return path.len && path.len < INSTANCE_PATH_MAX && !memchr(path.ptr, 0, path.len);
}

bool instance_from_json(Arena *arena, const JsonValue *params, InstanceRequest *out, Str *error) {
    *out = (InstanceRequest){0};
    if (!params || params->type != JSON_OBJECT) {
        *error = S("the request is not an object");
        return false;
    }
    const JsonValue *cwd = json_get(params, "cwd");
    if (!cwd || cwd->type != JSON_STRING || !usable(cwd->string) || cwd->string.ptr[0] != '/') {
        *error = S("cwd has to be an absolute path");
        return false;
    }
    out->cwd = cwd->string;
    const JsonValue *paths = json_get(params, "paths");
    if (paths && paths->type != JSON_ARRAY) {
        *error = S("paths has to be a list");
        return false;
    }
    u32 count = paths ? paths->item_count : 0;
    if (count > INSTANCE_PATHS_MAX) {
        *error = S("too many paths");
        return false;
    }
    out->paths = arena_alloc_n(arena, Str, count ? count : 1); // mutate: ignore (room unused)
    for (u32 i = 0; i < count; i++) {
        const JsonValue *v = paths->items[i];
        // A value that is not text has an empty string, which is not usable either.
        bool text = v && v->type == JSON_STRING; // mutate: ignore (see above)
        if (!text || !usable(v->string)) {
            *error = S("a path is empty, too long or not text");
            return false;
        }
        Str path = v->string;
        if (path.ptr[0] != '/') {
            bool slash = out->cwd.ptr[out->cwd.len - 1] == '/';
            path = str_fmt(arena, "%.*s%s%.*s", STR_ARG(out->cwd), slash ? "" : "/", STR_ARG(path));
            if (path.len >= INSTANCE_PATH_MAX) {
                *error = S("a path is too long");
                return false;
            }
        }
        out->paths[out->path_count++] = path;
    }
    out->new_window = json_bool(json_get(params, "new_window"), false);
    f64 line = json_num(json_get(params, "line"), 0);
    bool fits = line <= 4294967295.0;
    out->line = fits && line >= 1 ? (u32)line : 0; // mutate: ignore (below 1 is 0 either way)
    return true;
}

bool instance_decode(Arena *arena, Str text, InstanceRequest *out, Str *error) {
    *out = (InstanceRequest){0};
    const JsonValue *params = json_parse(arena, text, NULL);
    if (!params) {
        *error = S("the request is not JSON");
        return false;
    }
    return instance_from_json(arena, params, out, error);
}

Str instance_socket_path(Arena *arena, Str config_dir, bool make) {
    return control_socket_path(arena, str_fmt(arena, "instance:%.*s", STR_ARG(config_dir)), make);
}
