#include "net/update.h"

#include "base/json.h"
#include "base/utf8.h"

#include <stdio.h>
#include <string.h>

bool update_version_parse(Str text, UpdateVersion *out) {
    *out = (UpdateVersion){0};
    if (str_starts_with(text, S("v"))) text = str_sub(text, 1, text.len);
    u32 parts = 0, digits = 0;
    for (usize i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (c == '.') {
            if (!digits || ++parts == UPDATE_VERSION_PARTS) return false;
            digits = 0;
        } else if (c >= '0' && c <= '9') {
            if (++digits > 9) return false;
            out->part[parts] = out->part[parts] * 10 + (u32)(c - '0');
        } else {
            return false;
        }
    }
    return digits > 0;
}

int update_version_compare(const UpdateVersion *a, const UpdateVersion *b) {
    for (u32 i = 0; i < UPDATE_VERSION_PARTS; i++) {
        if (a->part[i] == b->part[i]) continue;
        return a->part[i] < b->part[i] ? -1 : 1; // mutate: ignore (<=: they differ here)
    }
    return 0;
}

static bool is_hex(Str s) {
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

// The full name of a commit: SHA-1 or SHA-256, in lower case.
static bool is_commit(Str s) {
    return (s.len == 40 || s.len == 64) && is_hex(s);
}

Str update_release_address(Arena *arena, Str api) {
    return str_fmt(arena, "%.*s/releases/latest", STR_ARG(api));
}

Str update_commits_address(Arena *arena, Str api, Str commit) {
    if (!is_commit(commit)) return S("");
    return str_fmt(arena, "%.*s/compare/%.*s..." UPDATE_BRANCH, STR_ARG(api), STR_ARG(commit));
}

// Text from outside into a field: trimmed, on one line, as much as fits, never cut inside a
// character.
static void copy_text(char *dst, usize cap, Str s) {
    s = str_trim(s);
    usize n = MIN(s.len, cap - 1);
    // Valid UTF-8 starts at a boundary, and <= would only read one byte past the text.
    while (n > 0 && n < s.len && !utf8_is_boundary((u8)s.ptr[n])) n--; // mutate: ignore
    for (usize i = 0; i < n; i++) { // mutate: ignore (<=: dst[n] is written again below)
        u8 c = (u8)s.ptr[i];
        dst[i] = c < ' ' || c == 0x7f ? ' ' : (char)c; // mutate: ignore (<=: a space for a space)
    }
    dst[n] = 0; // mutate: ignore (the callers' fields start as zeros)
}

// A page the browser may be sent to: https, with nothing a shell or a terminal would read
// as more than an address.
static bool copy_page(char *dst, usize cap, Str url) {
    if (!str_starts_with(url, S("https://")) || url.len <= 8 || url.len >= cap) return false;
    for (usize i = 0; i < url.len; i++) { // mutate: ignore (from 1: the first is the "h")
        u8 c = (u8)url.ptr[i];
        if (c <= ' ' || c >= 0x7f || c == '"' || c == '\'' || c == '\\' || c == '`') return false;
    }
    memcpy(dst, url.ptr, url.len);
    dst[url.len] = 0; // mutate: ignore (the callers' fields start as zeros)
    return true;
}

static void add_line(Update *u, Str mark, Str text) {
    if (u->line_count == UPDATE_LINES) {
        u->more++;
        return;
    }
    UpdateLine *line = &u->lines[u->line_count++];
    copy_text(line->mark, sizeof line->mark, mark);
    copy_text(line->text, sizeof line->text, text);
}

// The notes of a release are the items of the lists its description holds.
static void read_notes(Update *u, Str body) {
    while (body.len) {
        usize end = MIN(str_find_char(body, '\n'), body.len);
        Str line = str_trim(str_sub(body, 0, end));
        body = str_sub(body, MIN(end + 1, body.len), body.len);
        if (!str_starts_with(line, S("- ")) && !str_starts_with(line, S("* "))) continue;
        line = str_trim(str_sub(line, 2, line.len)); // mutate: ignore (1: the blank is trimmed)
        if (line.len) add_line(u, S(""), line);
    }
}

bool update_read_release(Str json, Str current, Update *out) {
    *out = (Update){0};
    UpdateVersion mine, latest;
    if (!update_version_parse(current, &mine)) return false;
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *root = json_parse(scratch.arena, json, NULL);
    Str tag = json_str(json_get(root, "tag_name"), S(""));
    bool ok = root && root->type == JSON_OBJECT && update_version_parse(tag, &latest) &&
              copy_page(out->url, sizeof out->url, json_str(json_get(root, "html_url"), S("")));
    if (ok) {
        bool unfinished = json_bool(json_get(root, "draft"), false) ||
                          json_bool(json_get(root, "prerelease"), false);
        out->newer = !unfinished && update_version_compare(&latest, &mine) > 0;
        copy_text(out->id, sizeof out->id,
                  str_starts_with(tag, S("v")) ? str_sub(tag, 1, tag.len) : tag);
        read_notes(out, json_str(json_get(root, "body"), S("")));
    }
    scratch_end(scratch); // mutate: ignore (scratch memory: nothing a test can see)
    return ok;
}

bool update_read_commits(Str json, Update *out) {
    *out = (Update){.commits = true};
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *root = json_parse(scratch.arena, json, NULL);
    const JsonValue *commits = json_get(root, "commits");
    i64 ahead = json_int(json_get(root, "ahead_by"), -1);
    bool ok = root && root->type == JSON_OBJECT && ahead >= 0 && ahead <= UPDATE_COMMITS_MAX;
    if (ok && ahead > 0) {
        // The service lists them oldest first.
        ok = commits && commits->type == JSON_ARRAY && commits->item_count > 0 &&
             copy_page(out->url, sizeof out->url, json_str(json_get(root, "html_url"), S("")));
        u32 i = ok ? commits->item_count : 0; // mutate: ignore (1: not ok, nothing is read)
        while (ok && i-- > 0 && out->line_count < UPDATE_LINES) {
            const JsonValue *c = commits->items[i];
            Str name = json_str(json_get(c, "sha"), S(""));
            Str message = json_str(json_path(c, "commit.message"), S(""));
            ok = is_commit(name);
            if (!ok) break;
            // The first one read is the newest; a name has more than one character.
            if (!out->id[0]) copy_text(out->id, sizeof out->id, name); // mutate: ignore
            add_line(out, str_sub(name, 0, 7),
                     str_sub(message, 0, MIN(str_find_char(message, '\n'), message.len)));
        }
        out->newer = ok;
        out->count = (u32)ahead;
        // As many shown as there are leaves none, whichever way they are compared.
        u32 shown = out->line_count;
        out->more = out->count > shown ? out->count - shown : 0; // mutate: ignore
    }
    scratch_end(scratch); // mutate: ignore (scratch memory: nothing a test can see)
    return ok;
}

bool update_due(bool asked, bool same_channel, u64 asked_ns, u64 now_ns) {
    if (!asked || !same_channel) return true;
    if (now_ns < asked_ns) return false; // mutate: ignore (<=: no time passed is not a day)
    return now_ns - asked_ns >= UPDATE_EVERY_NS;
}

void update_label(const Update *u, char *out, usize cap) {
    if (u->commits)
        snprintf(out, cap, "%u commit%s", u->count, u->count == 1 ? "" : "s");
    else
        snprintf(out, cap, "Wye %s", u->id);
}

void update_title(const Update *u, char *out, usize cap) {
    if (u->commits)
        snprintf(out, cap, "%u new commit%s on " UPDATE_BRANCH, u->count, u->count == 1 ? "" : "s");
    else
        snprintf(out, cap, "Wye %s is available", u->id);
}
