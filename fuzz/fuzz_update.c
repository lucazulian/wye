// What the hosting service answers about releases and commits (net/update), from arbitrary
// bytes: reading never crashes, and what is kept is bounded, one line each, valid UTF-8, with
// a page that is https.
#include "net/update.h"

#include "base/utf8.h"

#include <string.h>

static void check_text(const char *text, usize cap) {
    usize len = strnlen(text, cap);
    ASSERT(len < cap);
    ASSERT(utf8_valid((Str){text, len}));
    for (usize i = 0; i < len; i++) ASSERT((u8)text[i] >= ' ' && (u8)text[i] != 0x7f);
}

static void check_update(const Update *u) {
    ASSERT(u->line_count <= UPDATE_LINES);
    check_text(u->id, sizeof u->id);
    check_text(u->url, sizeof u->url);
    for (u32 i = 0; i < u->line_count; i++) {
        check_text(u->lines[i].mark, sizeof u->lines[i].mark);
        check_text(u->lines[i].text, sizeof u->lines[i].text);
    }
    if (u->newer) {
        ASSERT(!strncmp(u->url, "https://", 8));
        ASSERT(u->id[0]);
    }
    if (u->newer && u->commits) {
        ASSERT(u->count > 0 && u->line_count > 0);
        ASSERT(u->count >= u->line_count && u->more == u->count - u->line_count);
    }
    char label[64], title[128];
    update_label(u, label, sizeof label);
    update_title(u, title, sizeof title);
    check_text(label, sizeof label);
    check_text(title, sizeof title);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Str text = {(const char *)data, size};
    Update u;
    if (update_read_release(text, S("0.9.5"), &u)) {
        ASSERT(!u.commits && u.count == 0);
        UpdateVersion v;
        ASSERT(update_version_parse(str_from_cstr(u.id), &v));
        check_update(&u);
    }
    if (update_read_commits(text, &u)) {
        ASSERT(u.commits);
        check_update(&u);
    }
    UpdateVersion v;
    if (update_version_parse(text, &v)) ASSERT(update_version_compare(&v, &v) == 0);
    Arena *arena = arena_new(0);
    Str where = update_commits_address(arena, S("https://example.com"), text);
    ASSERT(!where.len || !memchr(where.ptr, ' ', where.len));
    arena_free(arena);
    return 0;
}
