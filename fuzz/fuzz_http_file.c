// Request files (.http, .rest) are the person's files, and an answer is whatever a server sent:
//  - any text parses, every request's lines are inside its block and in order, and the line
//    lookup finds each request at its own lines;
//  - expanding any text with any variables ends, and fails only by naming a variable;
//  - an environment file of any shape is read or refused, never crashes;
//  - any head and body are formatted; a body shown as JSON is JSON again.
#include "base/arena.h"
#include "base/json.h"
#include "base/utf8.h"
#include "net/http_file.h"

#include <stdio.h>
#include <stdlib.h>

static const char *fake_env(void *user, const char *name) {
    UNUSED(user);
    return name[0] && name[0] < 'n' ? "value" : NULL;
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *arena = arena_new(MB(1));
    Str text = {(const char *)data, size};
    HttpFile f = http_file_parse(arena, text);
    u32 lines = 1;
    for (usize i = 0; i < size; i++) lines += data[i] == '\n';
    for (u32 i = 0; i < f.count; i++) {
        const HttpFileRequest *r = &f.requests[i];
        if (r->first_line > r->request_line || r->request_line > r->last_line ||
            r->last_line >= lines)
            abort();
        if (i && r->first_line <= f.requests[i - 1].last_line) abort();
        if (http_file_request_at(&f, r->request_line) != r) abort();
        HttpVarSource src = {.getenv = fake_env};
        Str out, error;
        if (!http_file_expand(arena, &f, &src, r->url, &out, &error) && !error.len) abort();
        for (u32 h = 0; h < r->header_count; h++)
            if (!http_file_expand(arena, &f, &src, r->headers[h].value, &out, &error) && !error.len)
                abort();
        if (!http_file_expand(arena, &f, &src, r->body, &out, &error) && !error.len) abort();
    }
    HttpFileVar vars[HTTP_FILE_MAX_VARS];
    u32 count = 0;
    Str why;
    http_file_env(arena, text, S("dev"), vars, &count, HTTP_FILE_MAX_VARS, &why);
    if (count > HTTP_FILE_MAX_VARS) abort();
    Str names[8];
    http_file_env_names(arena, text, names, 8);
    // The first half as a head, the rest as a body.
    Str head = str_sub(text, 0, size / 2), body = str_sub(text, size / 2, size);
    Str shown =
        http_file_format_response(arena, S("GET"), S("http://x/"), 200, head, body, 1000000, false);
    // The body follows the last blank line: pretty JSON has none of its own.
    usize blank = STR_NPOS;
    for (usize i = 0; i + 1 < shown.len; i++)
        if (shown.ptr[i] == '\n' && shown.ptr[i + 1] == '\n') blank = i;
    if (blank == STR_NPOS) abort();
    Str trimmed = str_trim(body);
    if (utf8_valid(body) && json_parse(arena, body, NULL) &&
        (str_starts_with(trimmed, S("{")) || str_starts_with(trimmed, S("[")))) {
        // JSON with a comment is shown as it came, blank lines and all: the body is then the
        // end of what is shown. Otherwise it is reindented, after the last blank line.
        bool as_it_came =
            str_ends_with(shown, body) || str_ends_with(shown, str_concat(arena, body, S("\n")));
        Str rest = str_sub(shown, blank + 2, shown.len);
        if (!as_it_came && !json_parse(arena, rest, NULL)) abort();
    }
    arena_free(arena);
    return 0;
}
