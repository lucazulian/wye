#include "ext/tool.h"

#include "base/ed25519.h"

#include "base/json.h"
#include "base/sha256.h"
#include "ext/extension.h"
#include "ext/registry.h"
#include "ext/run.h"
#include "platform/os.h"
#include "text/buffer.h"
#include "workspace/project_search.h"

#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// extensions/wye.h, embedded at build time: what `new` writes beside the source.
extern const char k_ext_sdk_header[];

enum { MAX_FILES = 64, MAX_LISTED_DEPTH = 12 };

static const char k_usage[] =
    "usage: wye-ext new DIR\n"
    "       wye-ext check DIR\n"
    "       wye-ext run DIR NAME [--file F]... [--project DIR] [--answers A] [--event KIND]\n"
    "                            [--setting KEY=VALUE]...\n"
    "       wye-ext pack DIR [--out DIR]\n"
    "       wye-ext key               (the secret seed in $WYE_EXT_KEY)\n"
    "       wye-ext sign INDEX        (the secret seed in $WYE_EXT_KEY)\n"
    "       wye-ext verify INDEX KEY\n";

static void say(ByteBuf *to, const char *format, ...) {
    char line[2048];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(line, sizeof line, format, args);
    va_end(args);
    if (n > 0) array_append(to, (const u8 *)line, MIN((usize)n, sizeof line - 1));
}

static void say_str(ByteBuf *to, Str s) {
    array_append(to, (const u8 *)s.ptr, s.len);
}

// --- new ------------------------------------------------------------------------------

static const char k_new_source[] =
    "#include \"wye.h\"\n"
    "\n"
    "// Makes the selection upper case; with nothing selected, says so.\n"
    "WYE_COMMAND(shout) {\n"
    "    wye_doc doc = wye_doc_active();\n"
    "    uint32_t len;\n"
    "    char *text = wye_doc_text(doc, &len);\n"
    "    if (!text) return;\n"
    "    uint32_t start = wye_doc_selection_start(doc, 0), end = wye_doc_selection_end(doc, 0);\n"
    "    if (start == end) {\n"
    "        wye_say(\"select something first\");\n"
    "        return;\n"
    "    }\n"
    "    for (uint32_t i = start; i < end; i++)\n"
    "        if (text[i] >= 'a' && text[i] <= 'z') text[i] -= 32;\n"
    "    wye_doc_replace(doc, start, end, text + start, end - start);\n"
    "}\n";

static const char k_new_build[] =
    "#!/bin/sh\n"
    "# Builds %s.wasm from %s.c. Needs a clang with the wasm32 target and wasm-ld (Apple's\n"
    "# clang has neither; Homebrew's llvm and lld do). CLANG and WASM_LD override the search.\n"
    "set -e\n"
    "cd \"$(dirname \"$0\")\"\n"
    "find_tool() {\n"
    "    for dir in $(ls -d /opt/homebrew/opt/llvm*/bin /opt/homebrew/opt/lld*/bin \\\n"
    "        /usr/local/opt/llvm*/bin /usr/local/opt/lld*/bin /usr/lib/llvm-*/bin 2>/dev/null); "
    "do\n"
    "        [ -x \"$dir/$1\" ] && echo \"$dir/$1\" && return\n"
    "    done\n"
    "    command -v \"$1\" || true\n"
    "}\n"
    "CLANG=${CLANG:-$(find_tool clang)}\n"
    "WASM_LD=${WASM_LD:-$(find_tool wasm-ld)}\n"
    "[ -n \"$CLANG\" ] && [ -n \"$WASM_LD\" ] || { echo \"build.sh: clang or wasm-ld not found\" "
    ">&2; "
    "exit 1; }\n"
    "\"$CLANG\" --target=wasm32 -O2 -nostdlib -ffreestanding -Wall -Wextra -c %s.c -o %s.o\n"
    "\"$WASM_LD\" --no-entry --strip-all %s.o -o %s.wasm\n"
    "rm -f %s.o\n";

// The folder's name as an id: lower case, what is not a letter or a digit a "-".
static void id_from(const char *dir, char *id, usize cap) {
    const char *name = strrchr(dir, '/');
    name = name && name[1] ? name + 1 : dir;
    usize n = 0;
    for (const char *p = name; *p && n + 1 < cap && n < 24; p++) {
        char ch = *p >= 'A' && *p <= 'Z' ? (char)(*p + 32) : *p;
        bool word = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9');
        if (!word && (!n || id[n - 1] == '-')) continue;
        id[n++] = word ? ch : '-';
    }
    while (n && id[n - 1] == '-') n--;
    id[n] = 0;
}

static bool write_in(const char *dir, const char *name, Str text, ByteBuf *err) {
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (os_write_file(path, text)) return true;
    say(err, "wye-ext: cannot write %s\n", path);
    return false;
}

static int tool_new(const char *dir, ByteBuf *out, ByteBuf *err) {
    char id[32];
    id_from(dir, id, sizeof id);
    if (!extension_id_ok(str_from_cstr(id))) {
        say(err, "wye-ext: the folder's name gives no id (a-z, 0-9 and -, 24 at most)\n");
        return 1;
    }
    if (os_file_info(dir).exists) {
        say(err, "wye-ext: %s exists already\n", dir);
        return 1;
    }
    if (!os_make_dir(dir)) {
        say(err, "wye-ext: cannot make %s\n", dir);
        return 1;
    }
    char name[32];
    snprintf(name, sizeof name, "%s", id);
    if (name[0] >= 'a' && name[0] <= 'z') name[0] -= 32;
    char manifest[1024], build[2048], source[64];
    snprintf(
        manifest, sizeof manifest,
        "{\n"
        "    \"id\": \"%s\",\n"
        "    \"name\": \"%s\",\n"
        "    \"version\": \"0.1.0\",\n"
        "    \"api\": %d,\n"
        "    \"description\": \"What it does, in a sentence.\",\n"
        "    \"module\": \"%s.wasm\",\n"
        "    \"commands\": [ { \"id\": \"shout\", \"title\": \"Shout\", \"menu\": \"Edit\" } ]\n"
        "}\n",
        id, name, EXT_API_VERSION, id);
    snprintf(build, sizeof build, k_new_build, id, id, id, id, id, id, id);
    snprintf(source, sizeof source, "%s.c", id);
    bool ok = write_in(dir, "extension.json", str_from_cstr(manifest), err) &&
              write_in(dir, "wye.h", str_from_cstr(k_ext_sdk_header), err) &&
              write_in(dir, source, str_from_cstr(k_new_source), err) &&
              write_in(dir, "build.sh", str_from_cstr(build), err);
    if (!ok) return 1;
    say(out,
        "made %s: extension.json, wye.h, %s, build.sh\n"
        "next: sh %s/build.sh, then wye-ext check %s\n",
        dir, source, dir, dir);
    return 0;
}

// --- check ----------------------------------------------------------------------------

static Extension *load(const char *dir, ByteBuf *err) {
    char error[400];
    Extension *ext = extension_load(dir, error, sizeof error);
    if (!ext) say(err, "wye-ext: %s: %s\n", dir, error);
    return ext;
}

static int tool_check(const char *dir, ByteBuf *out, ByteBuf *err) {
    Extension *ext = load(dir, err);
    if (!ext) return 1;
    say(out, "ok: %.*s %.*s, api %u", STR_ARG(ext->id), STR_ARG(ext->version), ext->api);
    const struct {
        u32 count;
        const char *one, *many;
    } parts[] = {{ext->command_count, "command", "commands"},
                 {ext->event_count, "event", "events"},
                 {ext->language_count, "language", "languages"},
                 {ext->theme_count, "theme", "themes"},
                 {ext->icon_theme_count, "icon theme", "icon themes"},
                 {ext->setting_count, "setting", "settings"}};
    for (u32 i = 0; i < ARRAY_LEN(parts); i++)
        if (parts[i].count)
            say(out, ", %u %s", parts[i].count, parts[i].count == 1 ? parts[i].one : parts[i].many);
    say(out, "\n");
    Str may = ext_permissions_text(ext->arena, &ext->permissions);
    if (may.len) say(out, "permissions: %.*s\n", STR_ARG(may));
    if (ext->native) say(out, "native code: a grammar or a language server, not sandboxed\n");
    extension_free(ext);
    return 0;
}

// --- run ------------------------------------------------------------------------------

typedef struct RunArgs {
    const char *dir, *name, *project, *answers, *event;
    const char *files[MAX_FILES];
    u32 file_count;
    const char *settings[MAX_FILES];
    u32 setting_count;
} RunArgs;

// The path as the module sees it: inside the project when it is there.
static Str relative_to(Arena *arena, const char *project, const char *path) {
    Str p = str_from_cstr(path), root = str_from_cstr(project);
    if (str_eq(root, S("."))) return path[0] == '/' ? S("") : str_dup(arena, p);
    if (p.len > root.len + 1 && str_starts_with(p, root) && p.ptr[root.len] == '/')
        return str_dup(arena, str_sub(p, root.len + 1, p.len));
    return S("");
}

static bool doc_from_file(Arena *arena, const char *project, const char *path, u64 id,
                          ExtDocInput *in, ByteBuf *err) {
    Str text;
    if (!os_read_file(arena, path, &text)) {
        say(err, "wye-ext: cannot read %s\n", path);
        return false;
    }
    Buffer *buf = buf_new(1, text);
    ExtRange *all = arena_alloc(arena, ExtRange);
    *all = (ExtRange){0, 0};
    *in = (ExtDocInput){.id = id,
                        .snap = buf_snapshot(buf),
                        .path = str_dup(arena, str_from_cstr(path)),
                        .relative = relative_to(arena, project, path),
                        .selections = all,
                        .selection_count = 1};
    buf_free(buf);
    return true;
}

static void list_files(const char *root, Str under, Str glob, u32 depth, ByteBuf *list,
                       u32 *listed) {
    char dir[4096];
    snprintf(dir, sizeof dir, "%s%s%.*s", root, under.len ? "/" : "", STR_ARG(under));
    DIR *d = opendir(dir);
    if (!d) return;
    // Sorted, so that a run lists the same on every machine.
    Array(char *) names = {0};
    for (struct dirent *e; (e = readdir(d)) != NULL;)
        if (e->d_name[0] != '.') array_push(&names, strdup(e->d_name));
    closedir(d);
    for (usize i = 1; i < names.len; i++)
        for (usize k = i; k > 0 && strcmp(names.items[k - 1], names.items[k]) > 0; k--) {
            char *swap = names.items[k];
            names.items[k] = names.items[k - 1];
            names.items[k - 1] = swap;
        }
    for (usize i = 0; i < names.len; i++) {
        char rel[4096], full[4096];
        snprintf(rel, sizeof rel, "%.*s%s%s", STR_ARG(under), under.len ? "/" : "", names.items[i]);
        snprintf(full, sizeof full, "%s/%s", root, rel);
        Str path = str_from_cstr(rel);
        if (os_file_info(full).is_dir) {
            if (depth < MAX_LISTED_DEPTH) list_files(root, path, glob, depth + 1, list, listed);
        } else if (*listed < EXT_MAX_FILES && list->len + path.len + 1 <= EXT_MAX_ANSWER &&
                   psearch_wants(glob, path)) {
            if ((*listed)++) array_push(list, '\n');
            array_append(list, (const u8 *)path.ptr, path.len);
        }
        free(names.items[i]);
    }
    array_free(&names);
}

// The next line of the answers; false at their end.
static bool next_answer(Str *answers, Str *line) {
    if (!answers->len) return false;
    usize end = str_find_char(*answers, '\n');
    *line = end == STR_NPOS ? *answers : str_sub(*answers, 0, end);
    *answers = end == STR_NPOS ? S("") : str_sub(*answers, end + 1, answers->len);
    if (line->len && line->ptr[line->len - 1] == '\r') line->len--;
    return true;
}

// A picker is answered by the number of an item, from 1, or by its text.
static i32 picked(Str items, Str answer) {
    u32 number = 0;
    bool digits = answer.len > 0;
    for (usize i = 0; i < answer.len; i++) {
        digits = digits && answer.ptr[i] >= '0' && answer.ptr[i] <= '9' && number < 100000;
        number = number * 10 + (u32)(answer.ptr[i] - '0');
    }
    i32 index = 0;
    for (Str rest = items;; index++) {
        usize end = str_find_char(rest, '\n');
        Str item = end == STR_NPOS ? rest : str_sub(rest, 0, end);
        if (digits ? number == (u32)index + 1 : str_eq(item, answer)) return index;
        if (end == STR_NPOS) return -1;
        rest = str_sub(rest, end + 1, rest.len);
    }
}

static void answer(ExtRun *run, const RunArgs *args, Arena *arena, Str *answers, u64 *next_id,
                   Str *names, ByteBuf *out, ByteBuf *err) {
    const ExtRequest *q = ext_run_request(run);
    char path[4096];
    snprintf(path, sizeof path, "%s/%.*s", args->project, STR_ARG(q->text));
    Str line;
    switch (q->kind) {
    case EXT_ASK_OPEN: {
        ExtDocInput in;
        ByteBuf quiet = {0};
        bool there = os_file_info(path).exists && !os_file_info(path).is_dir &&
                     doc_from_file(arena, args->project, path, ++*next_id, &in, &quiet);
        array_free(&quiet);
        if (there) in.relative = names[in.id] = q->text;
        ext_run_answer(run, there ? &(ExtAnswer){.doc = &in} : &(ExtAnswer){.cancelled = true});
        return;
    }
    case EXT_ASK_CREATE:
        ext_run_answer(run, &(ExtAnswer){.value = !os_file_info(path).exists});
        return;
    case EXT_ASK_FILES: {
        ByteBuf list = {0};
        u32 listed = 0;
        list_files(args->project, S(""), q->text, 0, &list, &listed);
        ext_run_answer(run, &(ExtAnswer){.text = {(const char *)list.items, list.len}});
        array_free(&list);
        return;
    }
    case EXT_ASK_PROMPT:
    case EXT_ASK_PICK:
    case EXT_ASK_CONFIRM: {
        static const char *const kinds[] = {
            [EXT_ASK_PROMPT] = "prompt", [EXT_ASK_PICK] = "pick", [EXT_ASK_CONFIRM] = "confirm"};
        ExtAnswer a = {0};
        if (!next_answer(answers, &line) || str_eq(line, S("cancel"))) {
            a.cancelled = true;
            line = S("(closed)");
        } else if (q->kind == EXT_ASK_PROMPT) {
            a.text = line;
        } else if (q->kind == EXT_ASK_CONFIRM) {
            a.value = str_eq(line, S("yes")) || str_eq(line, S("y"));
            if (!a.value && !str_eq(line, S("no")) && !str_eq(line, S("n")))
                say(err, "wye-ext: a confirmation is answered yes or no, not \"%.*s\"\n",
                    STR_ARG(line));
        } else {
            a.value = picked(q->detail, line);
            if (a.value < 0) {
                say(err, "wye-ext: \"%.*s\" is not an item of the picker\n", STR_ARG(line));
                a.cancelled = true;
            }
        }
        say(out, "%s: %.*s -> %.*s\n", kinds[q->kind], STR_ARG(q->text), STR_ARG(line));
        ext_run_answer(run, &a);
        return;
    }
    case EXT_ASK_EXEC:
    case EXT_ASK_HTTP: // never asked: the run is not trusted
        ext_run_answer(run, &(ExtAnswer){.cancelled = true});
        return;
    }
}

static void print_tellings(ExtRun *run, ByteBuf *out) {
    static const char *const kinds[] = {"message", "log", "output"};
    u32 count;
    const ExtTelling *told = ext_run_tellings(run, &count);
    for (u32 i = 0; i < count; i++) {
        Str text = told[i].text;
        say(out, "%s: ", kinds[told[i].kind]);
        say_str(out, text);
        if (!text.len || text.ptr[text.len - 1] != '\n') say(out, "\n");
    }
}

static void print_effects(const ExtEffects *e, const Str *names, Arena *arena, ByteBuf *out) {
    for (u32 i = 0; i < e->doc_count; i++) {
        const ExtDocEffects *d = &e->docs[i];
        Str before = d->snap ? rope_to_str(&d->snap->text, arena) : S("");
        Str name = d->path;
        if (d->id) name = names[d->id];
        u32 count;
        Replacement *edits = ext_join_edits(arena, d->edits, d->edit_count, &count);
        ByteBuf text = {0};
        u32 at = 0;
        for (u32 k = 0; k < count; k++) {
            array_append(&text, (const u8 *)before.ptr + at, edits[k].start - at);
            array_append(&text, (const u8 *)edits[k].text.ptr, edits[k].text.len);
            at = edits[k].end;
        }
        array_append(&text, (const u8 *)before.ptr + at, before.len - at);
        say(out, "file %.*s%s%s%s:\n", STR_ARG(name), d->id ? "" : " (new)",
            d->save ? " (saved)" : "", d->show ? " (shown)" : "");
        array_append(out, text.items, text.len);
        if (!text.len || text.items[text.len - 1] != '\n') say(out, "\n");
        array_free(&text);
        for (u32 k = 0; k < d->selection_count; k++) {
            ExtRange r = ext_map_range(d->edits, d->edit_count, d->selections[k]);
            say(out, "selection %.*s: %u-%u\n", STR_ARG(name), r.start, r.end);
        }
    }
    for (u32 i = 0; i < e->state_count; i++)
        say(out, "state: %.*s = %.*s\n", STR_ARG(e->state[i].key), STR_ARG(e->state[i].value));
    for (u32 i = 0; i < e->action_count; i++) say(out, "action: %.*s\n", STR_ARG(e->actions[i]));
}

// "--setting KEY=VALUE"s as the object wye_setting reads: a value that is JSON stays so
// (true, 12), anything else is a string.
static const JsonValue *settings_from(Arena *arena, const RunArgs *args) {
    ByteBuf text = {0};
    JsonWriter w = json_writer(&text);
    json_begin_object(&w);
    for (u32 i = 0; i < args->setting_count; i++) {
        const char *eq = strchr(args->settings[i], '=');
        char *key = str_cstr(arena, (Str){args->settings[i], (usize)(eq - args->settings[i])});
        Str value = str_from_cstr(eq + 1);
        const JsonValue *parsed = json_parse(arena, str_dup(arena, value), NULL);
        json_key(&w, key);
        if (parsed && (parsed->type == JSON_NUMBER || parsed->type == JSON_BOOL))
            json_write_value(&w, parsed);
        else
            json_write_str(&w, value);
    }
    json_end_object(&w);
    const JsonValue *v =
        json_parse(arena, str_dup(arena, (Str){(const char *)text.items, text.len}), NULL);
    array_free(&text);
    return v;
}

static int tool_run(const RunArgs *args, ByteBuf *out, ByteBuf *err) {
    Extension *ext = load(args->dir, err);
    if (!ext) return 1;
    Arena *arena = arena_new(0);
    int status = 1;
    ExtRun *run = NULL;
    // A command by its id, or any function by its name.
    Str function = str_from_cstr(args->name), title = function;
    for (u32 i = 0; i < ext->command_count; i++)
        if (str_eq(ext->commands[i].id, function)) {
            title = ext->commands[i].title;
            function = ext->commands[i].function;
        }
    ExtRunInput input = {0};
    if (args->event) {
        ExtEventKind kind = EXT_EVENT_KINDS;
        for (u32 k = 0; k < EXT_EVENT_KINDS; k++)
            if (!strcmp(args->event, ext_event_name((ExtEventKind)k))) kind = (ExtEventKind)k;
        if (kind == EXT_EVENT_KINDS) {
            say(err, "wye-ext: %s is not an event\n", args->event);
            status = 2;
            goto done;
        }
        input.refuses = ext_event_refuses(kind);
        if (kind != EXT_ON_PROJECT_OPEN && args->file_count) input.event = 1;
    }
    ExtDocInput *docs = arena_alloc_n(arena, ExtDocInput, args->file_count + 1);
    // The documents by their ids, for what is printed: those given, then those it opens.
    Str *names = arena_alloc_n(arena, Str, MAX_FILES + EXT_MAX_OPENED + 2);
    u64 next_id = 0;
    for (u32 i = 0; i < args->file_count; i++) {
        if (doc_from_file(arena, args->project, args->files[i], ++next_id, &docs[i], err)) {
            // Inside the project a file is named as the module sees it.
            names[next_id] =
                docs[i].relative.len ? docs[i].relative : str_from_cstr(args->files[i]);
            input.doc_count++;
            continue;
        }
        for (u32 k = 0; k < input.doc_count; k++) snapshot_free(&docs[k].snap);
        goto done;
    }
    input.docs = docs;
    input.active = input.doc_count ? 1 : 0;
    input.settings = settings_from(arena, args);
    Str answers = S("");
    if (args->answers && !os_read_file(arena, args->answers, &answers)) {
        say(err, "wye-ext: cannot read %s\n", args->answers);
        for (u32 k = 0; k < input.doc_count; k++) snapshot_free(&docs[k].snap);
        goto done;
    }
    char error[300];
    run = ext_run_new(ext, function, title, &input, NULL, error, sizeof error);
    if (!run) {
        say(err, "wye-ext: %s\n", error);
        goto done;
    }
    ExtStep step;
    for (;;) {
        step = ext_run_step(run);
        print_tellings(run, out);
        if (step != EXT_STEP_ASKS) break;
        answer(run, args, arena, &answers, &next_id, names, out, err);
    }
    if (step == EXT_STEP_FAILED) {
        say(err, "wye-ext: %s\n", ext_run_error(run));
        goto done;
    }
    print_effects(ext_run_effects(run), names, arena, out);
    status = 0;
done:
    ext_run_free(run);
    arena_free(arena);
    extension_free(ext);
    return status;
}

// --- pack -----------------------------------------------------------------------------

static void write_list(JsonWriter *w, const char *key, const Str *items, u32 count) {
    json_key(w, key);
    json_begin_array(w);
    for (u32 i = 0; i < count; i++) json_write_str(w, items[i]);
    json_end_array(w);
}

static int tool_pack(const char *dir, const char *out_dir, ByteBuf *out, ByteBuf *err) {
    Extension *ext = load(dir, err);
    if (!ext) return 1;
    Arena *arena = ext->arena;
    char *name = str_cstr(
        arena, str_fmt(arena, "%.*s-%.*s.tar.gz", STR_ARG(ext->id), STR_ARG(ext->version)));
    char *archive = str_cstr(arena, str_fmt(arena, "%s/%s", out_dir, name));
    char error[300];
    Str bytes;
    int status = 1;
    if (!ext_version_valid(ext->version)) {
        say(err, "wye-ext: a registry needs a version such as 1.2.3, not \"%.*s\"\n",
            STR_ARG(ext->version));
    } else if (!ext_registry_pack(str_cstr(arena, ext->dir), archive, error, sizeof error)) {
        say(err, "wye-ext: %s\n", error);
    } else if (!os_read_file(arena, archive, &bytes)) {
        say(err, "wye-ext: cannot read %s back\n", archive);
    } else {
        Sha256 sha;
        char hex[65];
        sha256_init(&sha);
        sha256_update(&sha, bytes.ptr, bytes.len);
        sha256_finish(&sha, hex);
        ByteBuf text = {0};
        JsonWriter w = json_writer_pretty(&text, 4);
        json_begin_object(&w);
        json_key(&w, "id");
        json_write_str(&w, ext->id);
        json_key(&w, "name");
        json_write_str(&w, ext->name);
        json_key(&w, "version");
        json_write_str(&w, ext->version);
        json_key(&w, "description");
        json_write_str(&w, ext->description);
        json_key(&w, "api");
        json_write_num(&w, ext->api);
        json_key(&w, "archive");
        json_write_str(&w, str_from_cstr(name));
        json_key(&w, "sha256");
        json_write_str(&w, str_from_cstr(hex));
        json_key(&w, "native");
        json_write_bool(&w, ext->native);
        const ExtPermissions *p = &ext->permissions;
        json_key(&w, "permissions");
        json_begin_object(&w);
        write_list(&w, "exec", p->exec, p->exec_count);
        write_list(&w, "net", p->net, p->net_count);
        write_list(&w, "actions", p->actions, p->action_count);
        json_end_object(&w);
        json_end_object(&w);
        say(err, "wrote %s\n", archive);
        array_append(out, text.items, text.len);
        say(out, "\n");
        array_free(&text);
        status = 0;
    }
    extension_free(ext);
    return status;
}

// --- arguments ------------------------------------------------------------------------

// --- key, sign, verify ----------------------------------------------------------------

// The seed a registry signs with, from the environment: it is never an argument, which other
// processes can read, nor a file of the registry's repository.
static bool signing_seed(u8 seed[ED25519_KEY], ByteBuf *err) {
    const char *hex = getenv(EXT_TOOL_KEY_ENV);
    if (!hex || !ext_registry_key_parse(str_from_cstr(hex), seed)) {
        say(err,
            "wye-ext: $%s must hold the secret seed: 64 hexadecimal digits, made once with a\n"
            "random source (such as `openssl rand -hex 32`) and kept where secrets are kept\n",
            EXT_TOOL_KEY_ENV);
        return false;
    }
    return true;
}

static void say_key(ByteBuf *to, const u8 seed[ED25519_KEY]) {
    u8 key[ED25519_KEY];
    ed25519_public(seed, key);
    for (usize i = 0; i < sizeof key; i++) say(to, "%02x", key[i]);
    say(to, "\n");
}

static int tool_key(ByteBuf *out, ByteBuf *err) {
    u8 seed[ED25519_KEY];
    if (!signing_seed(seed, err)) return 1;
    say_key(out, seed);
    return 0;
}

static int tool_sign(const char *index, ByteBuf *out, ByteBuf *err) {
    u8 seed[ED25519_KEY], signature[ED25519_SIGNATURE];
    if (!signing_seed(seed, err)) return 1;
    Arena *arena = arena_new(0);
    Str text;
    int status = 1;
    char *to = str_cstr(arena, str_fmt(arena, "%s.sig", index));
    Registry registry;
    char error[300];
    RegistryHost host = {EXT_API_VERSION, S(""), os_platform()};
    if (!os_read_file(arena, index, &text)) {
        say(err, "wye-ext: cannot read %s\n", index);
    } else if (!ext_registry_parse(text, &host, arena, &registry, error, sizeof error)) {
        // Only an index is signed: a signature on anything else would vouch for it.
        say(err, "wye-ext: %s: %s\n", index, error);
    } else {
        ed25519_sign(seed, text, signature);
        if (!os_write_file(to, (Str){(const char *)signature, sizeof signature})) {
            say(err, "wye-ext: cannot write %s\n", to);
        } else {
            say(err, "wrote %s (serial %llu), for the key:\n", to,
                (unsigned long long)registry.serial);
            say_key(out, seed);
            status = 0;
        }
    }
    arena_free(arena);
    return status;
}

static int tool_verify(const char *index, const char *key, ByteBuf *out, ByteBuf *err) {
    Arena *arena = arena_new(0);
    Str text, signature;
    char error[300];
    int status = 1;
    char *from = str_cstr(arena, str_fmt(arena, "%s.sig", index));
    if (!os_read_file(arena, index, &text))
        say(err, "wye-ext: cannot read %s\n", index);
    else if (!os_read_file(arena, from, &signature))
        say(err, "wye-ext: %s is not signed: there is no %s\n", index, from);
    else if (!ext_registry_verify(text, signature, str_from_cstr(key), error, sizeof error))
        say(err, "wye-ext: %s\n", error);
    else {
        say(out, "%s is what the key signed\n", index);
        status = 0;
    }
    arena_free(arena);
    return status;
}

int ext_tool(int argc, char **argv, ByteBuf *out, ByteBuf *err) {
    const char *command = argc > 1 ? argv[1] : "";
    if (argc == 3 && !strcmp(command, "new")) return tool_new(argv[2], out, err);
    if (argc == 3 && !strcmp(command, "check")) return tool_check(argv[2], out, err);
    if (argc == 2 && !strcmp(command, "key")) return tool_key(out, err);
    if (argc == 3 && !strcmp(command, "sign")) return tool_sign(argv[2], out, err);
    if (argc == 4 && !strcmp(command, "verify")) return tool_verify(argv[2], argv[3], out, err);
    if (argc >= 3 && !strcmp(command, "pack")) {
        const char *out_dir = ".";
        bool ok = argc == 3 || (argc == 5 && !strcmp(argv[3], "--out"));
        if (argc == 5) out_dir = argv[4];
        if (ok) return tool_pack(argv[2], out_dir, out, err);
    }
    if (argc >= 4 && !strcmp(command, "run")) {
        RunArgs args = {.dir = argv[2], .name = argv[3], .project = "."};
        bool ok = true;
        for (int i = 4; i < argc && ok; i += 2) {
            const char *option = argv[i], *value = i + 1 < argc ? argv[i + 1] : NULL;
            if (!value)
                ok = false;
            else if (!strcmp(option, "--file") && args.file_count < MAX_FILES)
                args.files[args.file_count++] = value;
            else if (!strcmp(option, "--setting") && args.setting_count < MAX_FILES &&
                     strchr(value, '=') > value)
                args.settings[args.setting_count++] = value;
            else if (!strcmp(option, "--project"))
                args.project = value;
            else if (!strcmp(option, "--answers"))
                args.answers = value;
            else if (!strcmp(option, "--event"))
                args.event = value;
            else
                ok = false;
        }
        if (ok) return tool_run(&args, out, err);
    }
    say(err, "%s", k_usage);
    return 2;
}
