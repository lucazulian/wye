#include "ai/rule_library.h"

#include "base/array.h"
#include "base/utf8.h"

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define RULE_TITLE_MAX 200      // bytes of a title
#define RULE_NAME_MAX 120       // bytes of a name, without .md
#define RULE_HEADER_SLACK KB(4) // bytes read past RULE_MAX, for the header

// One line of the contents from `at`: without its end, which `next` is past.
// A \r before the end is trimmed with the line's other white space.
static Str line_at(Str s, usize at, usize *next) {
    const char *nl = memchr(s.ptr + at, '\n', s.len - at);
    usize end = nl ? (usize)(nl - s.ptr) : s.len;
    *next = nl ? end + 1 : end;
    return str_sub(s, at, end);
}

static bool is_fence(Str line) {
    return str_eq(str_trim(line), S("---"));
}

static bool key_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-';
}

// A header line: blank, or `key: value`. *key is empty for a blank one.
static bool header_line(Str line, Str *key, Str *value) {
    *key = *value = S("");
    Str t = str_trim(line);
    if (!t.len) return true;
    usize k = 0;
    while (k < t.len && key_char(t.ptr[k])) k++; // mutate: ignore (one past is the line's end)
    if (!k || !str_starts_with(str_sub(t, k, t.len), S(":"))) return false;
    *key = str_sub(t, 0, k);
    *value = str_trim(str_sub(t, k + 1, t.len));
    return true;
}

static bool eq_nocase(Str a, const char *b) {
    usize n = strlen(b);
    if (a.len != n) return false;
    for (usize i = 0; i < n; i++) {
        char c = a.ptr[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a'); // mutate: ignore (no word has a z)
        if (c != b[i]) return false;
    }
    return true;
}

// Where the header's lines start and end, and where the text starts. False: no header.
static bool find_header(Str s, usize *first, usize *close, usize *text) {
    usize next;
    Str line = line_at(s, 0, &next);
    if (!is_fence(line)) return false;
    *first = next;
    for (usize at = next; at < s.len;) {
        Str key, value;
        line = line_at(s, at, &next);
        if (is_fence(line)) {
            *close = at;
            *text = next;
            return true;
        }
        if (!header_line(line, &key, &value)) return false;
        at = next;
    }
    return false;
}

// At most `max` bytes, at a character, then at the end of a line when there is one.
static Str cut_text(Str s, usize max, bool at_line) {
    if (s.len <= max) return s;
    s.len = utf8_valid_prefix(str_sub(s, 0, max));
    usize nl = s.len;
    while (at_line && nl > 0 && s.ptr[nl - 1] != '\n') nl--;
    if (nl) s.len = nl;
    return s;
}

Rule rule_parse(Str name, Str contents) {
    Rule r = {.name = name, .title = name};
    usize first, close, text = 0;
    if (find_header(contents, &first, &close, &text)) {
        for (usize at = first, next; at != close; at = next) {
            Str key, value;
            header_line(line_at(contents, at, &next), &key, &value);
            // A value is one line: cut at a line or at a character, the same.
            if (eq_nocase(key, "title") && value.len)
                r.title = cut_text(value, RULE_TITLE_MAX, false); // mutate: ignore (see above)
            if (eq_nocase(key, "default")) r.is_default = eq_nocase(value, "true");
        }
    }
    r.text = str_sub(contents, text, contents.len);
    r.cut = r.text.len > RULE_MAX;
    r.text = cut_text(r.text, RULE_MAX, true);
    return r;
}

Str rule_set_default(Arena *arena, Str contents, bool on) {
    Str value = on ? S("true") : S("false");
    usize first, close, text;
    if (!find_header(contents, &first, &close, &text))
        // Joined, not formatted: the contents are counted, not ended by a NUL.
        return str_concat(
            arena, on ? S("---\ndefault: true\n---\n") : S("---\ndefault: false\n---\n"), contents);
    ByteBuf b = {0};
    array_append(&b, (const u8 *)contents.ptr, first);
    bool set = false;
    for (usize at = first, next; at < close; at = next) {
        Str key, old, line = line_at(contents, at, &next);
        header_line(line, &key, &old);
        if (eq_nocase(key, "default")) {
            array_append(&b, (const u8 *)"default: ", 9);
            array_append(&b, (const u8 *)value.ptr, value.len);
            array_push(&b, '\n');
            set = true;
        } else {
            // With its end: the fence follows, so every line of the header has one.
            array_append(&b, (const u8 *)contents.ptr + at, next - at);
        }
    }
    if (!set) {
        array_append(&b, (const u8 *)"default: ", 9);
        array_append(&b, (const u8 *)value.ptr, value.len);
        array_push(&b, '\n');
    }
    array_append(&b, (const u8 *)contents.ptr + close, contents.len - close);
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b); // mutate: ignore (a leak, which the macOS sanitizers do not report)
    return out;
}

bool rule_name_valid(Str name) {
    if (!name.len || name.len > RULE_NAME_MAX) return false;
    if (name.ptr[0] == '.' || name.ptr[0] == ' ' || name.ptr[name.len - 1] == ' ') return false;
    for (usize i = 0; i < name.len; i++) {
        char c = name.ptr[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '-' || c == '_' || c == '.' || c == ' ';
        if (!ok) return false;
    }
    return true;
}

static bool inside(const char *path, const char *root) {
    usize n = strlen(root);
    return !strncmp(path, root, n) && path[n] == '/';
}

// One rule file, if it is a regular UTF-8 file inside the folder.
static bool read_rule(const char *real_dir, const char *file, Arena *arena, Rule *out) {
    char real[PATH_MAX];
    const char *path = str_cstr(arena, str_fmt(arena, "%s/%s", real_dir, file));
    if (!realpath(path, real) || !inside(real, real_dir)) return false;
    // Opened without blocking, as a pipe would block, then looked at: only a regular file.
    int fd = open(real, O_RDONLY | O_NONBLOCK); // mutate: ignore (only a pipe would block)
    if (fd < 0) return false; // mutate: ignore (descriptor 0 is taken: never returned here)
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd); // mutate: ignore (a descriptor left open is not seen by a test)
        return false;
    }
    usize cap = RULE_MAX + RULE_HEADER_SLACK + 1; // mutate: ignore (the slack is ample)
    char *buf = arena_alloc_n(arena, char, cap);
    usize len = 0;
    while (len < cap) {                             // mutate: ignore (one read)
        ssize_t n = read(fd, buf + len, cap - len); // mutate: ignore (one read)
        if (n <= 0) break;                          // mutate: ignore (one read)
        len += (usize)n;
    }
    close(fd); // mutate: ignore (a descriptor left open is not seen by a test)
    Str contents = {buf, len};
    bool longer = len == cap;
    if (longer) contents.len = cap - 1; // mutate: ignore (a byte more or less is past RULE_MAX)
    if (longer) contents.len = utf8_valid_prefix(contents);
    if (!utf8_valid(contents) || memchr(contents.ptr, 0, contents.len)) return false;
    Str name = str_from_cstr(file);
    name.len -= 3;
    *out = rule_parse(str_dup(arena, name), contents);
    out->cut |= longer;
    return true;
}

static int name_cmp(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

u32 rule_library_list(const char *dir, Arena *arena, Rule **out) {
    *out = NULL;
    char real_dir[PATH_MAX];
    if (!dir || !realpath(dir, real_dir)) return 0;
    DIR *d = opendir(real_dir);
    if (!d) return 0;
    ArenaMark scratch = scratch_begin(arena);
    Array(char *) names = {0};
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        Str file = str_from_cstr(e->d_name);
        if (!str_ends_with(file, S(".md")) || !rule_name_valid(str_sub(file, 0, file.len - 3)))
            continue;
        array_push(&names, str_cstr(scratch.arena, file));
    }
    closedir(d); // mutate: ignore (a handle released: no test sees it)
    if (names.len) qsort(names.items, names.len, sizeof(char *), name_cmp);
    usize cap = MIN(names.len, RULE_LIBRARY_MAX) + 1; // mutate: ignore (a size, spare)
    Rule *rules = arena_alloc_n(arena, Rule, cap);
    u32 n = 0;
    for (usize i = 0; i < names.len && n < RULE_LIBRARY_MAX; i++)
        if (read_rule(real_dir, names.items[i], arena, &rules[n])) n++;
    array_free(&names);   // mutate: ignore (a leak, which the macOS sanitizers do not report)
    scratch_end(scratch); // mutate: ignore (memory given back, not seen by a test)
    *out = rules;
    return n;
}

// `s` with every `</TAG` written `<\/TAG`, so that the text cannot close the element it is
// quoted in.
static void append_escaped(ByteBuf *b, Str s, Str tag) {
    for (usize at = 0;;) {
        usize hit = str_find(str_sub(s, at, s.len), tag);
        if (hit == STR_NPOS) {
            array_append(b, (const u8 *)s.ptr + at, s.len - at);
            return;
        }
        array_append(b, (const u8 *)s.ptr + at, hit);
        array_append(b, (const u8 *)"<\\/", 3);
        array_append(b, (const u8 *)tag.ptr + 2, tag.len - 2);
        at += hit + tag.len;
    }
}

// A rule as an element: <rule name="NAME">\nTEXT\n</rule>\n.
static void append_rule(ByteBuf *b, const Rule *rule) {
    array_append(b, (const u8 *)"<rule name=\"", 12);
    for (usize i = 0; i < rule->name.len; i++) {
        char c = rule->name.ptr[i];
        if (c != '"' && c != '<' && c != '>' && c != '&' && c != '\n' && c != '\r')
            array_push(b, (u8)c);
    }
    array_append(b, (const u8 *)"\">\n", 3);
    Str text = rule->text;
    while (text.len && (text.ptr[text.len - 1] == '\n' || text.ptr[text.len - 1] == '\r' ||
                        text.ptr[text.len - 1] == ' ' || text.ptr[text.len - 1] == '\t'))
        text.len--;
    ByteBuf once = {0};
    append_escaped(&once, text, S("</rule"));
    append_escaped(b, (Str){(const char *)once.items, once.len}, S("</user_rules"));
    array_free(&once); // mutate: ignore (a leak, which the macOS sanitizers do not report)
    array_append(b, (const u8 *)"\n</rule>\n", 9);
}

Str rule_library_prompt(Arena *arena, const Rule *rules, u32 count) {
    static const char head[] =
        "\n\nThe person's own rules for coding agents, for every project, are quoted below: "
        "follow them where they apply, and the person's requests come first.\n<user_rules>\n";
    static const char tail[] = "</user_rules>";
    // Room for the line that says how many were left out.
    usize room = RULE_DEFAULT_MAX - (sizeof head - 1) - (sizeof tail - 1) - 120;
    ByteBuf body = {0}, one = {0};
    bool used = false;
    u32 left = 0;
    for (u32 i = 0; i < count; i++) {
        if (!rules[i].is_default) continue;
        if (left) {
            left++;
            continue;
        }
        array_clear(&one);
        append_rule(&one, &rules[i]);
        if (body.len + one.len > room) {
            left++;
            continue;
        }
        array_append(&body, one.items, one.len);
        used = true;
    }
    array_free(&one); // mutate: ignore (a leak, which the macOS sanitizers do not report)
    Str out = S("");
    if (used || left) {
        Str note = left ? str_fmt(arena,
                                  "%u more default rule%s left out: together they are longer "
                                  "than Wye sends.\n",
                                  left, left == 1 ? " was" : "s were")
                        : S("");
        // Joined, not formatted: a rule's text may hold a NUL.
        out = str_concat(arena, S(head), (Str){(const char *)body.items, body.len});
        out = str_concat(arena, out, str_concat(arena, note, S(tail)));
    }
    array_free(&body); // mutate: ignore (a leak, which the macOS sanitizers do not report)
    return out;
}

Str rule_block(Arena *arena, const Rule *rule) {
    ByteBuf b = {0};
    append_rule(&b, rule);
    array_push(&b, '\n');
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b); // mutate: ignore (a leak, which the macOS sanitizers do not report)
    return out;
}
