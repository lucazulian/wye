#include "workspace/user_snippets.h"

#include "base/json.h"
#include "platform/os.h"

#include <dirent.h>
#include <stdlib.h>

// How much of the line before the cursor a prefix is compared with.
#define MATCH_WINDOW 128

static u8 lower(u8 c) {
    return c >= 'A' && c <= 'Z' ? (u8)(c - 'A' + 'a') : c;
}

static bool eq_nocase(Str a, Str b) {
    if (a.len != b.len) return false;
    for (usize i = 0; i < a.len; i++)
        if (lower((u8)a.ptr[i]) != lower((u8)b.ptr[i])) return false;
    return true;
}

// A string, or the lines of an array of strings joined with "\n". False for anything else.
static bool string_or_lines(Arena *arena, const JsonValue *v, Str *out) {
    if (v && v->type == JSON_STRING) {
        *out = v->string;
        return true;
    }
    if (!v || v->type != JSON_ARRAY) return false;
    ByteBuf b = {0};
    bool ok = true;
    for (u32 i = 0; i < v->item_count && ok; i++) {
        ok = v->items[i]->type == JSON_STRING;
        if (!ok) break;
        if (i) array_push(&b, '\n');
        array_append(&b, (const u8 *)v->items[i]->string.ptr, v->items[i]->string.len);
    }
    if (ok) *out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b); // mutate: ignore (a leak, which the tests cannot see without LSan)
    return ok;
}

bool user_snippets_parse(UserSnippets *set, Str json, Str language, Str *error) {
    ArenaMark scratch = scratch_begin(NULL);
    Str parse_error = {0};
    const JsonValue *root = json_parse(scratch.arena, json, &parse_error);
    if (!root || root->type != JSON_OBJECT) {
        if (error) {
            // The parser's message is in the scratch arena: the set keeps a copy.
            if (!set->arena) set->arena = arena_new(0);
            *error = root ? S("snippets must be a JSON object of { \"prefix\", \"body\" }")
                          : str_dup(set->arena, parse_error);
        }
        scratch_end(scratch); // mutate: ignore (scratch released; nothing to see)
        return false;
    }
    for (u32 i = 0; i < root->member_count && set->items.len < USER_SNIPPETS_MAX; i++) {
        const JsonValue *v = root->members[i].value;
        if (v->type != JSON_OBJECT) continue;
        const JsonValue *prefix = json_get(v, "prefix");
        Str prefixes[USER_SNIPPETS_MAX_PREFIXES];
        u32 n = 0;
        if (prefix && prefix->type == JSON_STRING && prefix->string.len) {
            prefixes[n++] = prefix->string;
        } else if (prefix && prefix->type == JSON_ARRAY) {
            for (u32 k = 0; k < prefix->item_count && n < USER_SNIPPETS_MAX_PREFIXES; k++)
                if (prefix->items[k]->type == JSON_STRING && prefix->items[k]->string.len)
                    prefixes[n++] = prefix->items[k]->string;
        }
        Str body, description = {0};
        if (!n || !string_or_lines(scratch.arena, json_get(v, "body"), &body)) continue;
        string_or_lines(scratch.arena, json_get(v, "description"), &description);
        Str scope = language.len ? language : json_str(json_get(v, "scope"), S(""));
        if (!set->arena) set->arena = arena_new(0);
        UserSnippet s = {.name = str_dup(set->arena, root->members[i].key),
                         .prefixes = arena_alloc_n(set->arena, Str, n),
                         .prefix_count = n,
                         .body = str_dup(set->arena, body),
                         .description = str_dup(set->arena, description),
                         .scope = str_dup(set->arena, scope)};
        for (u32 k = 0; k < n; k++) s.prefixes[k] = str_dup(set->arena, prefixes[k]);
        array_push(&set->items, s);
    }
    scratch_end(scratch); // mutate: ignore (scratch released; nothing to see)
    return true;
}

bool user_snippet_applies(const UserSnippet *s, Str language) {
    if (!str_trim(s->scope).len) return true;
    Str rest = s->scope;
    while (rest.len) {
        usize comma = str_find_char(rest, ',');
        if (comma == STR_NPOS) comma = rest.len;
        if (eq_nocase(str_trim(str_sub(rest, 0, comma)), language)) return true;
        rest = str_sub(rest, MIN(comma + 1, rest.len), rest.len);
    }
    return false;
}

bool user_snippets_file_language(Str name, Str *language) {
    *language = S("");
    if (!name.len || name.ptr[0] == '.') return false; // hidden files, editors' backups
    if (str_ends_with(name, S(".code-snippets"))) return true;
    if (!str_ends_with(name, S(".json"))) return false;
    if (!str_eq(name, S("snippets.json"))) *language = str_sub(name, 0, name.len - 5);
    return true;
}

u32 user_snippets_match(const UserSnippets *set, Str language, Str before, u32 word,
                        UserSnippetMatch *out, u32 cap) {
    // The window only bounds the work: at exactly its length, or without it, the matches are
    // the same, so these two lines are not mutated.
    usize from = before.len > MATCH_WINDOW ? before.len - MATCH_WINDOW : 0; // mutate: ignore
    before = str_sub(before, from, before.len);                             // mutate: ignore
    word = MIN(word, (u32)before.len);
    // Nothing typed: after a space or at the start of a line, every prefix is offered.
    bool fresh = !word && (!before.len || before.ptr[before.len - 1] == ' ' ||
                           before.ptr[before.len - 1] == '\t');
    u32 n = 0;
    for (usize i = 0; i < set->items.len; i++) {
        const UserSnippet *s = &set->items.items[i];
        if (!user_snippet_applies(s, language)) continue;
        for (u32 k = 0; k < s->prefix_count && n < cap; k++) {
            Str p = s->prefixes[k];
            u32 take = 0;
            // At least the word typed, so that a match never starts inside a word.
            for (u32 len = (u32)MIN(before.len, p.len); len >= MAX(word, 1u); len--) {
                if (eq_nocase(str_sub(before, before.len - len, before.len), str_sub(p, 0, len))) {
                    take = len;
                    break;
                }
            }
            if (take || fresh) out[n++] = (UserSnippetMatch){s, p, take};
        }
    }
    return n;
}

static bool snippet_entry(const char *dir, const char *name, Arena *arena, char **path,
                          FileInfo *info) {
    Str language;
    if (!user_snippets_file_language(str_from_cstr(name), &language)) return false;
    *path = str_cstr(arena, str_fmt(arena, "%s/%s", dir, name));
    *info = os_file_info(*path);
    return info->exists && !info->is_dir;
}

u64 user_snippets_stamp(const char *const *dirs, u32 count) {
    u64 stamp = count;
    for (u32 d = 0; d < count; d++) {
        DIR *dir = dirs[d] ? opendir(dirs[d]) : NULL;
        if (!dir) continue;
        ArenaMark scratch = scratch_begin(NULL);
        for (struct dirent *e; (e = readdir(dir)) != NULL;) {
            char *path;
            FileInfo info;
            if (!snippet_entry(dirs[d], e->d_name, scratch.arena, &path, &info)) continue;
            // A sum, so that the order the folder lists its files in does not matter. Any other
            // mix of path, time and size would change as well: those mutants are equivalent.
            u64 h = str_hash(str_from_cstr(path)) ^ hash_u64((u64)info.mtime_ns); // mutate: ignore
            stamp += hash_u64(h ^ hash_u64(info.size + 1));                       // mutate: ignore
        }
        closedir(dir);        // mutate: ignore (a handle released: no test sees it)
        scratch_end(scratch); // mutate: ignore (likewise)
    }
    return stamp;
}

static int name_cmp(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

void user_snippets_load(UserSnippets *set, const char *const *dirs, u32 count) {
    user_snippets_free(set);
    set->stamp = user_snippets_stamp(dirs, count);
    for (u32 d = 0; d < count; d++) {
        DIR *dir = dirs[d] ? opendir(dirs[d]) : NULL;
        if (!dir) continue;
        ArenaMark scratch = scratch_begin(NULL);
        Array(char *) names = {0};
        for (struct dirent *e; (e = readdir(dir)) != NULL;)
            array_push(&names, str_cstr(scratch.arena, str_from_cstr(e->d_name)));
        closedir(dir); // mutate: ignore (a handle released: no test sees it)
        if (names.len) qsort(names.items, names.len, sizeof(char *), name_cmp);
        for (usize i = 0; i < names.len; i++) {
            char *path;
            FileInfo info;
            Str language, text, error = {0};
            if (!snippet_entry(dirs[d], names.items[i], scratch.arena, &path, &info)) continue;
            user_snippets_file_language(str_from_cstr(names.items[i]), &language);
            bool ok = info.size <= USER_SNIPPETS_MAX_FILE &&
                      os_read_file(scratch.arena, path, &text) &&
                      user_snippets_parse(set, text, language, &error);
            if (ok || set->failed++) continue;
            if (!set->arena) set->arena = arena_new(0);
            set->error = str_fmt(set->arena, "%s: %.*s", path,
                                 STR_ARG(error.len ? error : S("cannot be read")));
        }
        array_free(&names);   // mutate: ignore (a leak, which the tests cannot see without LSan)
        scratch_end(scratch); // mutate: ignore (scratch released; nothing to see)
    }
}

void user_snippets_free(UserSnippets *set) {
    array_free(&set->items);                // mutate: ignore (a leak, see above)
    if (set->arena) arena_free(set->arena); // mutate: ignore (a leak, or arena_free(NULL))
    *set = (UserSnippets){0};
}
