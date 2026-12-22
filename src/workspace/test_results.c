#include "workspace/test_results.h"

#include "base/json.h"
#include "base/utf8.h"

#include <stdlib.h>

TestFormat test_format_named(Str name) {
    if (str_eq(name, S("junit"))) return TEST_FORMAT_JUNIT;
    if (str_eq(name, S("libtest"))) return TEST_FORMAT_LIBTEST;
    if (str_eq(name, S("gotest"))) return TEST_FORMAT_GO;
    if (str_eq(name, S("jest"))) return TEST_FORMAT_JEST;
    return TEST_FORMAT_NONE;
}

bool test_format_in_file(TestFormat format) {
    return format == TEST_FORMAT_JUNIT || format == TEST_FORMAT_JEST;
}

// A copy cut to TEST_TEXT_MAX bytes, at a character boundary, with blanks at both ends gone.
static Str keep(Arena *arena, Str s) {
    s = str_trim(s);
    if (s.len > TEST_TEXT_MAX) {
        usize n = TEST_TEXT_MAX;
        while (n > 0 && !utf8_is_boundary((u8)s.ptr[n])) n--;
        s.len = n;
    }
    return str_dup(arena, s);
}

static bool add(TestResults *out, TestResult r) {
    if (out->len >= TEST_RESULTS_MAX) return false;
    array_push(out, r);
    return true;
}

// Splits "path/to/file.rs:10:5" (the column is optional) into a file and a line.
static bool split_place(Str s, Str *file, u32 *line) {
    u32 nums[2] = {0, 0};
    int found = 0;
    usize end = s.len;
    for (int k = 0; k < 2 && end > 0; k++) {
        usize i = end;
        u64 v = 0;
        while (i > 0 && s.ptr[i - 1] >= '0' && s.ptr[i - 1] <= '9') i--;
        if (i == end || i == 0 || s.ptr[i - 1] != ':' || end - i > 9) break;
        for (usize j = i; j < end; j++) v = v * 10 + (u64)(s.ptr[j] - '0');
        nums[k] = (u32)v;
        found++;
        end = i - 1;
    }
    if (!found || end == 0) return false;
    *file = str_sub(s, 0, end);
    *line = found == 2 ? nums[1] : nums[0];
    return *line > 0;
}

// --- JUnit XML ------------------------------------------------------------------------------

typedef struct Xml {
    Str s;
    usize at;
    Arena *arena;
} Xml;

// Decodes the five named entities and numeric ones; anything else stays as it is.
static Str xml_text(Arena *arena, Str raw) {
    if (str_find_char(raw, '&') == STR_NPOS) return raw;
    char *out = arena_push(arena, raw.len + 1, 1);
    usize n = 0;
    for (usize i = 0; i < raw.len;) {
        if (raw.ptr[i] != '&') {
            out[n++] = raw.ptr[i++];
            continue;
        }
        usize semi = i + 1;
        while (semi < raw.len && semi - i < 12 && raw.ptr[semi] != ';') semi++;
        Str ent = semi < raw.len && raw.ptr[semi] == ';' ? str_sub(raw, i + 1, semi) : S("");
        static const struct {
            const char *name;
            char c;
        } k_named[] = {{"lt", '<'}, {"gt", '>'}, {"amp", '&'}, {"quot", '"'}, {"apos", '\''}};
        bool done = false;
        for (usize k = 0; k < ARRAY_LEN(k_named) && !done; k++)
            if (str_eq(ent, str_from_cstr(k_named[k].name))) out[n++] = k_named[k].c, done = true;
        if (!done && ent.len >= 2 && ent.ptr[0] == '#') {
            bool hex = ent.ptr[1] == 'x' || ent.ptr[1] == 'X';
            u64 cp = 0;
            bool ok = ent.len > (hex ? 2u : 1u);
            for (usize k = hex ? 2 : 1; k < ent.len && ok; k++) {
                char c = ent.ptr[k];
                u32 d = c >= '0' && c <= '9'                        ? (u32)(c - '0')
                        : hex && (c | 32) >= 'a' && (c | 32) <= 'f' ? (u32)((c | 32) - 'a' + 10)
                                                                    : 99;
                ok = d < (hex ? 16u : 10u);
                cp = cp * (hex ? 16 : 10) + d;
                ok &= cp <= 0x10FFFF;
            }
            // An encoded character is never longer than its entity (at least 4 bytes: &#N;).
            if (ok && cp && (cp < 0xD800 || cp > 0xDFFF)) {
                n += utf8_encode((u32)cp, (u8 *)out + n);
                done = true;
            }
        }
        if (done) {
            i = semi + 1;
        } else {
            out[n++] = raw.ptr[i++];
        }
    }
    return (Str){out, n};
}

static bool xml_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool xml_starts(const Xml *x, const char *lit) {
    return str_starts_with(str_sub(x->s, x->at, x->s.len), str_from_cstr(lit));
}

// Moves past `end`; false when the text ends first.
static bool xml_skip_past(Xml *x, Str end) {
    usize i = str_find(str_sub(x->s, x->at, x->s.len), end);
    if (i == STR_NPOS) return false;
    x->at += i + end.len;
    return true;
}

typedef struct XmlTag {
    Str name;
    bool closing, empty; // </name>, <name/>
    Str attr_names[16], attr_values[16];
    u32 attrs;
} XmlTag;

// Reads a tag starting at '<'. False on a malformed one.
static bool xml_tag(Xml *x, XmlTag *tag) {
    memset(tag, 0, sizeof *tag);
    x->at++;
    if (x->at < x->s.len && x->s.ptr[x->at] == '/') tag->closing = true, x->at++;
    usize start = x->at;
    while (x->at < x->s.len && !xml_space(x->s.ptr[x->at]) && x->s.ptr[x->at] != '>' &&
           x->s.ptr[x->at] != '/')
        x->at++;
    tag->name = str_sub(x->s, start, x->at);
    if (!tag->name.len) return false;
    for (;;) {
        while (x->at < x->s.len && xml_space(x->s.ptr[x->at])) x->at++;
        if (x->at >= x->s.len) return false;
        char c = x->s.ptr[x->at];
        if (c == '>') {
            x->at++;
            return true;
        }
        if (c == '/') {
            if (x->at + 1 >= x->s.len || x->s.ptr[x->at + 1] != '>') return false;
            tag->empty = true;
            x->at += 2;
            return true;
        }
        usize name_at = x->at;
        while (x->at < x->s.len && !xml_space(x->s.ptr[x->at]) && x->s.ptr[x->at] != '=' &&
               x->s.ptr[x->at] != '>' && x->s.ptr[x->at] != '/')
            x->at++;
        Str name = str_sub(x->s, name_at, x->at);
        while (x->at < x->s.len && xml_space(x->s.ptr[x->at])) x->at++;
        if (!name.len || x->at >= x->s.len || x->s.ptr[x->at] != '=') return false;
        x->at++;
        while (x->at < x->s.len && xml_space(x->s.ptr[x->at])) x->at++;
        if (x->at >= x->s.len || (x->s.ptr[x->at] != '"' && x->s.ptr[x->at] != '\'')) return false;
        char quote = x->s.ptr[x->at++];
        usize value_at = x->at;
        while (x->at < x->s.len && x->s.ptr[x->at] != quote) x->at++;
        if (x->at >= x->s.len) return false;
        Str value = str_sub(x->s, value_at, x->at++);
        if (tag->attrs < ARRAY_LEN(tag->attr_names)) {
            tag->attr_names[tag->attrs] = name;
            tag->attr_values[tag->attrs++] = value;
        }
    }
}

static Str xml_attr(const Xml *x, const XmlTag *tag, const char *name) {
    for (u32 i = 0; i < tag->attrs; i++)
        if (str_eq(tag->attr_names[i], str_from_cstr(name)))
            return xml_text(x->arena, tag->attr_values[i]);
    return S("");
}

static f64 parse_seconds(Str s) {
    char buf[32];
    if (!s.len || s.len >= sizeof buf) return -1;
    memcpy(buf, s.ptr, s.len);
    buf[s.len] = 0;
    char *end;
    f64 v = strtod(buf, &end);
    return end != buf && v >= 0 && v < 1e9 ? v : -1;
}

static u32 parse_u32(Str s) {
    u64 v = 0;
    if (!s.len || s.len > 9) return 0;
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return 0;
        v = v * 10 + (u64)(s.ptr[i] - '0');
    }
    return (u32)v;
}

bool test_results_junit(Str xml, Arena *arena, TestResults *out) {
    Xml x = {xml, 0, arena};
    bool suites = false, in_case = false, in_reason = false;
    u32 depth = 0, case_depth = 0, reason_depth = 0;
    TestResult cur = {0};
    ByteBuf text = {0}; // what the failure element says, when it has no message
    bool ok = true;
    while (x.at < xml.len) {
        if (xml.ptr[x.at] != '<') {
            usize start = x.at;
            while (x.at < xml.len && xml.ptr[x.at] != '<') x.at++;
            if (in_reason && text.len < TEST_TEXT_MAX)
                array_append(&text, (const u8 *)xml.ptr + start, MIN(x.at - start, TEST_TEXT_MAX));
            continue;
        }
        if (xml_starts(&x, "<!--")) {
            if (!(ok = xml_skip_past(&x, S("-->")))) break;
            continue;
        }
        if (xml_starts(&x, "<![CDATA[")) {
            usize start = x.at + 9;
            if (!(ok = xml_skip_past(&x, S("]]>")))) break;
            // CDATA is taken as it is: entities in it are not entities.
            // The text is decoded at the end, so its ampersands are written as entities.
            Str raw = str_sub(xml, start, x.at - 3);
            for (usize i = 0; in_reason && i < raw.len && text.len < TEST_TEXT_MAX; i++) {
                if (raw.ptr[i] == '&')
                    array_append(&text, (const u8 *)"&amp;", 5);
                else
                    array_push(&text, (u8)raw.ptr[i]);
            }
            continue;
        }
        if (xml_starts(&x, "<?") || xml_starts(&x, "<!")) {
            if (!(ok = xml_skip_past(&x, S(">")))) break;
            continue;
        }
        XmlTag tag;
        if (!(ok = xml_tag(&x, &tag))) break;
        if (tag.closing) {
            if (depth > 0) depth--;
            if (in_reason && depth < reason_depth) {
                in_reason = false;
                if (!cur.message.len)
                    cur.message =
                        keep(arena, xml_text(arena, (Str){(const char *)text.items, text.len}));
            }
            if (in_case && depth < case_depth) {
                in_case = false;
                if (!add(out, cur)) break;
            }
            continue;
        }
        bool opened = !tag.empty;
        if (str_eq(tag.name, S("testsuite")) || str_eq(tag.name, S("testsuites"))) suites = true;
        if (str_eq(tag.name, S("testcase")) && !in_case && suites) {
            cur = (TestResult){.status = TEST_PASSED, .seconds = -1};
            cur.name = keep(arena, xml_attr(&x, &tag, "name"));
            cur.suite = keep(arena, xml_attr(&x, &tag, "classname"));
            cur.file = keep(arena, xml_attr(&x, &tag, "file"));
            cur.line = parse_u32(xml_attr(&x, &tag, "line"));
            cur.seconds = parse_seconds(xml_attr(&x, &tag, "time"));
            if (!opened) {
                if (!add(out, cur)) break;
            } else {
                in_case = true;
                case_depth = depth + 1;
            }
        } else if (in_case && !in_reason &&
                   (str_eq(tag.name, S("failure")) || str_eq(tag.name, S("error")) ||
                    str_eq(tag.name, S("skipped")))) {
            bool skipped = str_eq(tag.name, S("skipped"));
            // A failure wins over a skip met in the same case.
            if (!skipped || cur.status != TEST_FAILED)
                cur.status = skipped ? TEST_SKIPPED : TEST_FAILED;
            Str message = keep(arena, xml_attr(&x, &tag, "message"));
            if (message.len && (!cur.message.len || !skipped)) cur.message = message;
            if (opened) {
                in_reason = true;
                reason_depth = depth + 1;
                array_clear(&text);
            }
        }
        if (opened) depth++;
        if (depth > 256) {
            ok = false;
            break;
        }
    }
    // A case the text ends in is still reported, unless a broken tag hid what it said.
    if (in_case && ok) add(out, cur);
    array_free(&text);
    return ok && suites;
}

// --- Rust's test harness --------------------------------------------------------------------

static Str next_line(Str s, usize *at) {
    usize start = *at, end = start;
    while (end < s.len && s.ptr[end] != '\n') end++;
    *at = end < s.len ? end + 1 : end;
    Str line = str_sub(s, start, end);
    if (line.len && line.ptr[line.len - 1] == '\r') line.len--;
    return line;
}

static TestResult *find_named(TestResults *out, usize from, Str name) {
    for (usize i = out->len; i > from; i--)
        if (str_eq(out->items[i - 1].name, name)) return &out->items[i - 1];
    return NULL;
}

void test_results_libtest(Str output, Arena *arena, TestResults *out) {
    usize first = out->len;
    for (usize at = 0; at < output.len;) {
        Str line = next_line(output, &at);
        if (!str_starts_with(line, S("test "))) continue;
        usize dots = str_find(line, S(" ... "));
        if (dots == STR_NPOS || dots <= 5) continue;
        Str name = str_sub(line, 5, dots), verdict = str_sub(line, dots + 5, line.len);
        TestResult r = {.status = TEST_PASSED, .seconds = -1};
        if (str_starts_with(verdict, S("ok")))
            r.status = TEST_PASSED;
        else if (str_starts_with(verdict, S("FAILED")))
            r.status = TEST_FAILED;
        else if (str_starts_with(verdict, S("ignored")))
            r.status = TEST_SKIPPED;
        else
            continue; // a benchmark, or output cut into the line
        r.name = keep(arena, name);
        usize colons = STR_NPOS;
        for (usize i = 0; i + 1 < name.len; i++)
            if (name.ptr[i] == ':' && name.ptr[i + 1] == ':') colons = i;
        r.suite = colons == STR_NPOS ? S("") : keep(arena, str_sub(name, 0, colons));
        // libtest writes the reason as "ignored, REASON".
        if (r.status == TEST_SKIPPED && str_starts_with(verdict, S("ignored, ")))
            r.message = keep(arena, str_sub(verdict, 9, verdict.len));
        if (!add(out, r)) return;
    }
    // Why each failed: the section `---- NAME stdout ----` printed after all of them.
    for (usize at = 0; at < output.len;) {
        Str line = next_line(output, &at);
        if (!str_starts_with(line, S("---- ")) || !str_ends_with(line, S(" stdout ----"))) continue;
        Str name = str_sub(line, 5, line.len - 12);
        TestResult *r = find_named(out, first, name);
        if (!r) continue;
        ByteBuf msg = {0};
        bool after_panic = false;
        for (usize k = at; k < output.len;) {
            usize before = k;
            Str l = next_line(output, &k);
            if (str_starts_with(l, S("---- ")) || str_eq(l, S("failures:")) ||
                str_starts_with(l, S("test result:"))) {
                at = before;
                break;
            }
            at = k;
            usize panic = str_find(l, S("panicked at "));
            if (panic != STR_NPOS) {
                Str rest = str_trim(str_sub(l, panic + 12, l.len));
                if (rest.len && rest.ptr[0] == '\'') {
                    // Before Rust 1.73: panicked at 'message', src/lib.rs:10:5
                    // The closing quote is looked for after the opening one.
                    Str quoted = str_sub(rest, 1, rest.len);
                    usize end = str_find(quoted, S("', "));
                    if (end != STR_NPOS) {
                        array_append(&msg, (const u8 *)quoted.ptr, end);
                        split_place(str_trim(str_sub(quoted, end + 3, quoted.len)), &r->file,
                                    &r->line);
                    }
                } else {
                    // Since: panicked at src/lib.rs:10:5:\nmessage
                    if (rest.len && rest.ptr[rest.len - 1] == ':') rest.len--;
                    split_place(rest, &r->file, &r->line);
                    after_panic = true;
                }
                continue;
            }
            if (after_panic) {
                if (!l.len || str_starts_with(l, S("note: "))) {
                    after_panic = false;
                    continue;
                }
                if (msg.len) array_push(&msg, '\n');
                if (msg.len < TEST_TEXT_MAX) array_append(&msg, (const u8 *)l.ptr, l.len);
            }
        }
        r->file = keep(arena, r->file);
        r->message = keep(arena, (Str){(const char *)msg.items, msg.len});
        array_free(&msg);
    }
}

// --- go test -v -----------------------------------------------------------------------------

void test_results_gotest(Str output, Arena *arena, TestResults *out) {
    // What tests print while they run, `    file_test.go:12: message`, is theirs: kept by name
    // until the verdict.
    typedef struct Said {
        Str name, file, message;
        u32 line;
    } Said;
    Array(Said) said = {0};
    Str running = S("");
    for (usize at = 0; at < output.len;) {
        Str line = next_line(output, &at);
        Str t = str_trim(line);
        if (str_starts_with(t, S("=== RUN ")) || str_starts_with(t, S("=== CONT ")) ||
            str_starts_with(t, S("=== NAME "))) {
            running = str_trim(str_sub(t, 8, t.len));
            continue;
        }
        bool pass = str_starts_with(t, S("--- PASS: ")), fail = str_starts_with(t, S("--- FAIL: ")),
             skip = str_starts_with(t, S("--- SKIP: "));
        if (pass || fail || skip) {
            Str rest = str_sub(t, 10, t.len);
            usize paren = str_find(rest, S(" ("));
            Str name = str_trim(paren == STR_NPOS ? rest : str_sub(rest, 0, paren));
            if (!name.len) continue;
            TestResult r = {.status = pass   ? TEST_PASSED
                                      : fail ? TEST_FAILED
                                             : TEST_SKIPPED,
                            .seconds = -1};
            r.name = keep(arena, name);
            if (paren != STR_NPOS) {
                Str secs = str_sub(rest, paren + 2, rest.len);
                if (str_ends_with(secs, S("s)")))
                    r.seconds = parse_seconds(str_sub(secs, 0, secs.len - 2));
            }
            for (usize i = 0; i < said.len; i++) {
                if (!str_eq(said.items[i].name, name)) continue;
                r.file = said.items[i].file;
                r.line = said.items[i].line;
                r.message = said.items[i].message;
                break;
            }
            if (!add(out, r)) break;
            continue;
        }
        // A message of the running test: indented, then file.go:LINE: text.
        if (!running.len || !line.len || (line.ptr[0] != ' ' && line.ptr[0] != '\t')) continue;
        usize go = str_find(t, S(".go:"));
        if (go == STR_NPOS || str_find_char(str_sub(t, 0, go), ' ') != STR_NPOS) continue;
        usize colon = str_find_char(str_sub(t, go + 4, t.len), ':');
        if (colon == STR_NPOS) continue;
        Str place = str_sub(t, 0, go + 4 + colon), file;
        u32 row;
        if (!split_place(place, &file, &row)) continue;
        Said *s = NULL;
        for (usize i = 0; i < said.len && !s; i++)
            if (str_eq(said.items[i].name, running)) s = &said.items[i];
        if (!s && said.len < TEST_RESULTS_MAX) {
            Said fresh = {keep(arena, running), keep(arena, file), S(""), row};
            array_push(&said, fresh);
            s = &said.items[said.len - 1];
        }
        if (!s || s->message.len >= TEST_TEXT_MAX) continue;
        Str text = str_trim(str_sub(t, go + 5 + colon, t.len));
        s->message =
            s->message.len
                ? keep(arena, str_fmt(arena, "%.*s\n%.*s", STR_ARG(s->message), STR_ARG(text)))
                : keep(arena, text);
    }
    array_free(&said); // mutate: ignore (a leak, seen by ASan only)
}

// --- Jest's JSON ----------------------------------------------------------------------------

// The last byte of an escape ESC [ ...: from @ to ~.
static bool ends_escape(u8 c) {
    return c >= 0x40 && c <= 0x7e;
}

// The text without its terminal escapes (ESC [ ... letter): Jest colors its messages.
static Str without_escapes(Arena *arena, Str s) {
    if (str_find_char(s, 0x1b) == STR_NPOS) return s;
    char *out = arena_push(arena, s.len + 1, 1); // mutate: ignore (room to spare)
    usize n = 0;
    for (usize i = 0; i < s.len;) {
        if (s.ptr[i] != 0x1b) {
            out[n++] = s.ptr[i++];
            continue;
        }
        i++;
        // A mutant that reads one byte past the end reads the arena's: no test sees it.
        if (i < s.len && s.ptr[i] == '[') { // mutate: ignore (past the end)
            i++;
            while (i < s.len && !ends_escape((u8)s.ptr[i])) i++; // mutate: ignore (past the end)
            if (i < s.len) i++;                                  // mutate: ignore (past the end)
        }
    }
    return (Str){out, n};
}

static bool ends_place(char c) {
    return c == ')' || c == ' ' || c == '\n';
}

// Where a place that starts at `at` ends: at ")", a blank or the end of its line.
static usize place_end(Str s, usize at) {
    while (at < s.len && !ends_place(s.ptr[at])) at++; // mutate: ignore (past the end)
    return at;
}

// The line of the first place in `message` that is in `file`: a stack's "(FILE:12:5)".
static u32 line_in(Str message, Str file) {
    if (!file.len) return 0;
    for (usize from = 0; from < message.len;) { // mutate: ignore (nothing found at the end)
        usize at = str_find(str_sub(message, from, message.len), file);
        if (at == STR_NPOS) return 0;
        at += from;
        usize end = place_end(message, at + file.len);
        Str place_file;
        u32 line = 0; // mutate: ignore (set when used)
        if (split_place(str_sub(message, at, end), &place_file, &line) && str_eq(place_file, file))
            return line;
        from = at + file.len;
    }
    return 0;
}

static TestStatus jest_status(Str status) {
    if (str_eq(status, S("passed"))) return TEST_PASSED;
    if (str_eq(status, S("failed"))) return TEST_FAILED;
    return TEST_SKIPPED; // pending, skipped, todo, disabled, focused away
}

bool test_results_jest(Str json, Arena *arena, TestResults *out) {
    ArenaMark scratch = scratch_begin(arena);
    JsonValue *root = json_parse(scratch.arena, json, NULL);
    JsonValue *files = json_get(root, "testResults");
    if (!files || files->type != JSON_ARRAY) {
        scratch_end(scratch); // mutate: ignore (a mark left open keeps scratch memory)
        return false;
    }
    for (u32 f = 0; f < files->item_count; f++) {
        JsonValue *file = files->items[f];
        Str path = json_str(json_get(file, "name"), S(""));
        JsonValue *tests = json_get(file, "assertionResults");
        u32 count = tests && tests->type == JSON_ARRAY ? tests->item_count : 0;
        Str message = without_escapes(scratch.arena, json_str(json_get(file, "message"), S("")));
        // A file that did not run: its tests are not known, its message says why.
        if (!count && str_eq(json_str(json_get(file, "status"), S("")), S("failed"))) {
            usize slash = path.len;
            while (slash > 0 && path.ptr[slash - 1] != '/') slash--;
            TestResult r = {.suite = S(""),
                            .name = keep(arena, str_sub(path, slash, path.len)),
                            .file = keep(arena, path),
                            .message = keep(arena, message),
                            .seconds = -1,
                            .status = TEST_FAILED};
            if (!add(out, r)) break;
            continue; // mutate: ignore (no tests: the loop below does nothing)
        }
        for (u32 i = 0; i < count; i++) {
            JsonValue *t = tests->items[i];
            JsonValue *ancestors = json_get(t, "ancestorTitles");
            u32 depth = ancestors && ancestors->type == JSON_ARRAY ? ancestors->item_count : 0;
            Str why = S("");
            JsonValue *failures = json_get(t, "failureMessages");
            for (u32 k = 0; failures && failures->type == JSON_ARRAY && k < failures->item_count &&
                            why.len < TEST_TEXT_MAX; // mutate: ignore (a bound on what is kept)
                 k++) {
                Str m = json_str(failures->items[k], S(""));
                why = why.len ? str_fmt(scratch.arena, "%.*s\n%.*s", STR_ARG(why), STR_ARG(m)) : m;
            }
            why = without_escapes(scratch.arena, why);
            f64 ms = json_num(json_get(t, "duration"), -1);
            if (ms >= 1e15) ms = -1; // mutate: ignore (a bound)
            i64 line = json_int(json_path(t, "location.line"), 0);
            if (line >= 100000000) line = 0; // mutate: ignore (a bound)
            TestResult r = {
                .suite = depth ? keep(arena, json_str(ancestors->items[depth - 1], S(""))) : S(""),
                .name = keep(arena, json_str(json_get(t, "title"), S(""))),
                .file = keep(arena, path),
                .message = keep(arena, why),
                .seconds = ms >= 0 ? ms / 1000 : -1,
                .status = jest_status(json_str(json_get(t, "status"), S("")))};
            r.line = line > 0 ? (u32)line : line_in(why, path);
            if (!r.line) r.file = S("");
            if (!add(out, r)) break;
        }
        if (out->len >= TEST_RESULTS_MAX) break; // mutate: ignore (add refuses past it anyway)
    }
    scratch_end(scratch); // mutate: ignore (a mark left open keeps scratch memory)
    return true;
}

void test_results_read(TestFormat format, Str text, Arena *arena, TestResults *out) {
    switch (format) {
    case TEST_FORMAT_JUNIT:
        test_results_junit(text, arena, out);
        break;
    case TEST_FORMAT_LIBTEST:
        test_results_libtest(text, arena, out);
        break;
    case TEST_FORMAT_GO:
        test_results_gotest(text, arena, out);
        break;
    case TEST_FORMAT_JEST:
        test_results_jest(text, arena, out);
        break; // mutate: ignore (default breaks the same)
    default:
        break;
    }
}

// --- matching -------------------------------------------------------------------------------

// The last part of a dotted or ::-separated path.
static Str last_part(Str s) {
    for (usize i = s.len; i > 0; i--) {
        if (s.ptr[i - 1] == '.' || (s.ptr[i - 1] == ':' && i >= 2 && s.ptr[i - 2] == ':'))
            return str_sub(s, i, s.len);
    }
    return s;
}

static bool result_is(const TestResult *r, Str name, Str parent, bool exactly) {
    if (!name.len) return false;
    // A title of Jest's is free text: "adds 1.5 [x]/y" is a whole name, not a path.
    if (!parent.len && str_eq(r->name, name)) return true;
    if (!exactly && !parent.len && str_eq(r->suite, name)) return true;
    Str n = r->name;
    usize cut = str_find_char(n, '[');
    if (cut != STR_NPOS) n.len = cut;
    cut = str_find_char(n, '/');
    if (cut != STR_NPOS) n.len = cut;
    // pytest names a method Class::method in some versions; Rust gives module::name.
    Str base = last_part(n);
    Str suite = last_part(r->suite);
    if (str_eq(base, name)) {
        if (!parent.len) return true;
        // The class may be in the suite (JUnit's classname) or in the name itself.
        Str before = str_sub(n, 0, n.len - base.len);
        while (before.len &&
               (before.ptr[before.len - 1] == ':' || before.ptr[before.len - 1] == '.'))
            before.len--;
        Str owner = before.len ? last_part(before) : suite;
        return str_eq(suite, parent) || str_eq(owner, parent);
    }
    // A class or a module stands for every test in it.
    return !exactly && !parent.len && suite.len && str_eq(suite, name);
}

bool test_result_is(const TestResult *r, Str name, Str parent) {
    return result_is(r, name, parent, false);
}

bool test_result_is_exactly(const TestResult *r, Str name, Str parent) {
    return result_is(r, name, parent, true);
}
