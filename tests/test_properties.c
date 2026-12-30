// Properties of the core modules, checked on generated input (see prop.h). Each name starts
// with its area, so `wye_tests rope_` runs the rope's examples and properties together, and
// `wye_tests _prop_` runs every property.
#include "prop.h"
#include "db/mysql.h"
#include "record/mkv.h"
#include "record/record.h"

#include "base/array.h"
#include "base/fuzzy.h"
#include "base/base64.h"
#include "base/pool.h"
#include "base/json.h"
#include "base/jsonc_edit.h"
#include "workspace/settings_schema.h"
#include "workspace/ignore.h"
#include "workspace/project.h"
#include "ai/proposal.h"
#include "ai/agent.h"
#include "ai/thread_file.h"
#include "ai/thread_search.h"
#include "text/shown_find.h"
#include "ai/acp.h"
#include "ai/command_rules.h"
#include "ai/follow.h"
#include "ai/inline_assist.h"
#include "base/css_color.h"
#include "display/display_map.h"
#include "display/indent_guides.h"
#include "display/minimap.h"
#include "text/md_math.h"
#include "text/mermaid.h"
#include "text/notebook.h"
#include "ai/provider.h"
#include "ai/rules.h"
#include "ai/checkpoint.h"
#include "office/html_text.h"
#include "office/office.h"
#include "office/office_parts.h"
#include "office/sheet.h"
#include "office/receipt.h"
#include "receipt_writer.h"
#include "base/inflate.h"
#include "base/zip.h"
#include "zip_writer.h"
#include "ai/profile.h"
#include "ai/rule_library.h"
#include "ai/tools.h"
#include "collab/remote.h"
#include "workspace/windows.h"
#include "workspace/hot_exit.h"
#include "workspace/macro.h"
#include "editor/modal.h"
#include "workspace/python_env.h"
#include "base/xml.h"
#include "base/regex.h"
#include "base/utf8.h"
#include "text/search.h"
#include "debug/dap.h"
#include "debug/gdbmi.h"
#include "debug/svd.h"
#include "device/flash.h"
#include "device/uf2.h"
#include "db/edit.h"
#include "db/export.h"
#include "db/import.h"
#include "db/plan.h"
#include "db/sql.h"
#include "db/sqlite.h"
#include "editor/editor.h"
#include "editor/emmet.h"
#include "editor/html_tags.h"
#include "language/snippet.h"
#include "net/hosting.h"
#include "net/hosting_wire.h"
#include "net/http_file.h"
#include "net/jupyter.h"
#include "net/zmtp.h"
#include "workspace/python_data.h"
#include "pcb/pcb.h"
#include "mesh/mesh.h"
#include "docker/model.h"
#include "kube/model.h"
#include "platform/os.h"
#include "platform/process.h"
#include "base/utf8.h"
#include "telemetry/cpu.h"
#include "telemetry/memory.h"
#include "platform/os.h"
#include "predict/predict.h"
#include "term/term.h"
#include "term/sixel.h"
#include "text/buffer.h"
#include "text/document.h"
#include "text/diff.h"
#include "text/merge3.h"
#include "text/rope.h"
#include "text/undo_file.h"
#include "voice/voice.h"
#include "workspace/editorconfig.h"
#include "workspace/config.h"
#include "workspace/keymap.h"
#include "workspace/conflict.h"
#include "workspace/code_stats.h"
#include "workspace/disk_usage.h"
#include "workspace/storage.h"
#include "workspace/git.h"
#include "workspace/local_history.h"
#include "workspace/rebase.h"
#include "workspace/review.h"
#include "workspace/spell.h"
#include "workspace/user_snippets.h"
#include "workspace/worktree.h"
#include "ext/registry.h"
#include "net/update.h"
#include "workspace/test_results.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <string.h>
#include <unistd.h>

// --- UTF-8 ----------------------------------------------------------------------------------

PROP(utf8_prop_sanitize_gives_valid_text, 300) {
    Str s = prop_chance(p, 50) ? prop_bytes(p, 40) : prop_utf8(p, 40);
    bool valid = utf8_valid(s);
    prop_label(p, valid ? "valid input" : "invalid input");
    usize prefix = utf8_valid_prefix(s);
    PROP_CHECK(prefix <= s.len);
    PROP_CHECK(utf8_valid(str_sub(s, 0, prefix)));
    PROP_CHECK_EQ(valid, prefix == s.len);
    Str clean = utf8_sanitize(prop_arena(p), s);
    PROP_CHECK(utf8_valid(clean));
    if (valid) PROP_CHECK_STR(clean, s);
}

PROP(utf8_prop_decode_walks_the_whole_text, 300) {
    Str s = prop_chance(p, 70) ? prop_utf8(p, 60) : prop_bytes(p, 60);
    usize at = 0, points = 0, units = 0;
    bool all_valid = true;
    while (at < s.len) {
        u32 cp;
        bool ok;
        u32 n = utf8_decode((const u8 *)s.ptr + at, s.len - at, &cp, &ok);
        PROP_CHECK(n >= 1 && n <= 4 && at + n <= s.len);
        if (n == 0) break;
        PROP_CHECK(cp <= 0x10FFFF);
        if (ok) {
            u8 enc[4];
            PROP_CHECK_EQ(utf8_encode(cp, enc), n); // shortest form only
            PROP_CHECK(memcmp(enc, s.ptr + at, n) == 0);
        } else {
            PROP_CHECK_EQ(cp, UTF8_REPLACEMENT);
            PROP_CHECK_EQ(n, 1);
        }
        all_valid &= ok;
        points++;
        units += cp > 0xFFFF ? 2 : 1;
        at += n;
    }
    PROP_CHECK_EQ(all_valid, utf8_valid(s));
    if (all_valid) {
        PROP_CHECK_EQ(utf8_count(s), points);
        PROP_CHECK_EQ(utf8_utf16_len(s), units);
    }
}

// --- Base64 ---------------------------------------------------------------------------------

PROP(base64_prop_roundtrip, 300) {
    Str data = prop_bytes(p, 64);
    Str enc = base64_encode(prop_arena(p), data);
    PROP_CHECK_EQ(enc.len, (data.len + 2) / 3 * 4);
    Str dec = {0};
    PROP_CHECK(base64_decode(prop_arena(p), enc, &dec));
    PROP_CHECK_STR(dec, data);
    // A length that is not a multiple of four is never canonical.
    Str longer = str_concat(prop_arena(p), enc, prop_chance(p, 50) ? S("A") : S("AAA"));
    PROP_CHECK(!base64_decode(prop_arena(p), longer, &dec));
}

PROP(base64_prop_decode_accepts_only_what_encode_makes, 300) {
    Str text = prop_from(p, S("AQgw+/=Zz09"), 16);
    Str dec = {0};
    if (!base64_decode(prop_arena(p), text, &dec)) return;
    prop_label(p, "decoded");
    PROP_CHECK_STR(base64_encode(prop_arena(p), dec), text);
}

// --- Strings --------------------------------------------------------------------------------

static usize naive_find(Str h, Str n) {
    if (n.len == 0) return 0;
    for (usize i = 0; i + n.len <= h.len; i++)
        if (memcmp(h.ptr + i, n.ptr, n.len) == 0) return i;
    return STR_NPOS;
}

PROP(str_prop_find_matches_naive_search, 400) {
    Str h = prop_from(p, S("ab"), 30), n = prop_from(p, S("ab"), 4);
    usize want = naive_find(h, n);
    prop_label(p, want != STR_NPOS ? "found" : "not found");
    PROP_CHECK_EQ(str_find(h, n), want);
}

PROP(str_prop_to_u32_reads_back_what_was_printed, 300) {
    u32 want = (u32)prop_u64(p, UINT32_MAX), got = 0;
    char text[16];
    int len = snprintf(text, sizeof text, "%u", want);
    PROP_CHECK(str_to_u32((Str){text, (usize)len}, &got));
    PROP_CHECK_EQ(got, want);
}

// The model: digits alone, and a value the C library reads as one that fits.
PROP(str_prop_to_u32_agrees_with_a_slow_reading, 600) {
    Str text = prop_from(p, S("0123456789 -+.x"), 12);
    char copy[16];
    snprintf(copy, sizeof copy, "%.*s", STR_ARG(text));
    bool digits = text.len > 0 && strspn(copy, "0123456789") == text.len;
    unsigned long long value = digits ? strtoull(copy, NULL, 10) : 0;
    bool want = digits && value <= UINT32_MAX;
    prop_label(p, want ? "a number" : digits ? "too large" : "not a number");
    u32 got = 0;
    PROP_CHECK_EQ(str_to_u32(text, &got), want);
    if (want) PROP_CHECK_EQ(got, (u32)value);
}

// Matches found code point by code point on folded text: the model of a search that ignores
// case. Non-overlapping, leftmost first.
static u32 naive_folded_matches(Str text, Str query, SearchHit *out, u32 max) {
    u32 q[64], nq = 0;
    for (usize i = 0; i < query.len && nq < 64;) {
        u32 cp;
        i += utf8_decode((const u8 *)query.ptr + i, query.len - i, &cp, NULL);
        q[nq++] = unicode_fold(cp);
    }
    u32 n = 0;
    for (usize at = 0; at < text.len && n < max;) {
        usize i = at;
        u32 k = 0;
        while (k < nq && i < text.len) {
            u32 cp;
            i += utf8_decode((const u8 *)text.ptr + i, text.len - i, &cp, NULL);
            if (unicode_fold(cp) != q[k]) break;
            k++;
        }
        if (k == nq) {
            out[n++] = (SearchHit){(u32)at, (u32)i};
            at = i;
        } else {
            at += utf8_decode((const u8 *)text.ptr + at, text.len - at, &(u32){0}, NULL);
        }
    }
    return n;
}

PROP(search_prop_ignoring_case_matches_folded_model, 400) {
    // Letters with several cases and widths: k, K, the Kelvin sign, s, S, long s, σ, Σ, ς, é, É.
    static const char *const pieces[] = {
        "k",        "K",        "\xE2\x84\xAA", "s",        "S", "\xC5\xBF", "\xCF\x83",
        "\xCE\xA3", "\xCF\x82", "\xC3\xA9",     "\xC3\x89", "x", " "};
    Arena *a = prop_arena(p);
    Str text = {0}, query = {0};
    u32 n = 0;
    while (prop_more(p, &n, 12, 40))
        text = str_concat(a, text, prop_one_of(p, pieces, ARRAY_LEN(pieces)));
    u32 m = 0;
    while (prop_more(p, &m, 2, 4) || !query.len)
        query = str_concat(a, query, prop_one_of(p, pieces, ARRAY_LEN(pieces) - 1));
    prop_note(p, "text \"%.*s\" query \"%.*s\"", STR_ARG(text), STR_ARG(query));
    SearchHit want[64];
    u32 count = naive_folded_matches(text, query, want, 64);
    Search *s = search_new(query, 0, NULL);
    SearchHits got = {0};
    search_all(s, text, 64, &got);
    PROP_CHECK_EQ(got.len, count);
    for (u32 i = 0; i < count && i < got.len; i++) {
        PROP_CHECK_EQ(got.items[i].start, want[i].start);
        PROP_CHECK_EQ(got.items[i].end, want[i].end);
    }
    // The regular expression of the same text, case aside, finds the same matches.
    Regex *re = regex_compile(query, REGEX_ICASE, NULL);
    RegexMatch rm;
    usize from = 0;
    for (u32 i = 0; re && i < count; i++) {
        PROP_CHECK(regex_search(re, text, from, &rm, 1));
        PROP_CHECK_EQ(rm.start, want[i].start);
        PROP_CHECK_EQ(rm.end, want[i].end);
        from = want[i].end;
    }
    regex_free(re);
    array_free(&got);
    search_free(s);
}

// --- JSON -----------------------------------------------------------------------------------

static void gen_json(Prop *p, JsonWriter *w, u32 depth) {
    u32 kind = prop_weighted(p, (const u32[]){5, 5, 15, 15, depth ? 6 : 0, depth ? 6 : 0}, 6);
    switch (kind) {
    case 0:
        json_write_null(w);
        break;
    case 1:
        json_write_bool(w, prop_bool(p));
        break;
    case 2:
        if (prop_bool(p))
            json_write_int(w, prop_i64(p, INT64_MIN / 2, INT64_MAX / 2));
        else
            json_write_num(w, prop_f64(p));
        break;
    case 3:
        json_write_str(w, prop_chance(p, 80) ? prop_utf8(p, 20) : prop_bytes(p, 10));
        break;
    case 4: {
        json_begin_array(w);
        u32 n = 0;
        while (prop_more(p, &n, 3, 8)) gen_json(p, w, depth - 1);
        json_end_array(w);
        break;
    }
    default: {
        json_begin_object(w);
        u32 n = 0;
        while (prop_more(p, &n, 3, 8)) {
            json_key(w, str_cstr(prop_arena(p), prop_utf8(p, 8)));
            gen_json(p, w, depth - 1);
        }
        json_end_object(w);
        break;
    }
    }
}

static bool json_same(const JsonValue *a, const JsonValue *b) {
    if (a->type != b->type) return false;
    switch (a->type) {
    case JSON_NULL:
        return true;
    case JSON_BOOL:
        return a->boolean == b->boolean;
    case JSON_NUMBER:
        return a->number == b->number;
    case JSON_STRING:
        return str_eq(a->string, b->string);
    case JSON_ARRAY:
        if (a->item_count != b->item_count) return false;
        for (u32 i = 0; i < a->item_count; i++)
            if (!json_same(a->items[i], b->items[i])) return false;
        return true;
    case JSON_OBJECT:
        if (a->member_count != b->member_count) return false;
        for (u32 i = 0; i < a->member_count; i++)
            if (!str_eq(a->members[i].key, b->members[i].key) ||
                !json_same(a->members[i].value, b->members[i].value))
                return false;
        return true;
    }
    return false;
}

// The same value written for people and for programs reads back the same, and the pretty
// text is the compact one with blanks between the tokens.
PROP(json_prop_pretty_reads_like_compact, 300) {
    u32 indent = prop_u32(p, 8) + 1;
    ByteBuf compact = {0}, pretty = {0};
    JsonWriter w = json_writer(&compact);
    gen_json(p, &w, 4);
    Str text = {(const char *)compact.items, compact.len};
    prop_note(p, "json %.*s, indent %u", STR_ARG(text), indent);
    JsonValue *v = json_parse(prop_arena(p), text, NULL);
    PROP_CHECK(v != NULL);
    if (v) {
        JsonWriter wp = json_writer_pretty(&pretty, indent);
        json_write_value(&wp, v);
        PROP_CHECK_EQ(wp.depth, 0);
        Str again = {(const char *)pretty.items, pretty.len};
        JsonValue *v2 = json_parse(prop_arena(p), again, NULL);
        PROP_CHECK(v2 != NULL && json_same(v, v2));
        // Written again compactly, the pretty value gives the compact text of the first.
        ByteBuf back = {0}, first = {0};
        JsonWriter wb = json_writer(&back), wf = json_writer(&first);
        if (v2) json_write_value(&wb, v2);
        json_write_value(&wf, v);
        PROP_CHECK_STR(((Str){(const char *)back.items, back.len}),
                       ((Str){(const char *)first.items, first.len}));
        array_free(&back);
        array_free(&first);
    }
    array_free(&compact);
    array_free(&pretty);
}

PROP(json_prop_written_values_parse_back, 300) {
    ByteBuf first = {0}, second = {0};
    JsonWriter w = json_writer(&first);
    gen_json(p, &w, 4);
    Str text = {(const char *)first.items, first.len};
    prop_note(p, "json %.*s", STR_ARG(text));
    Str error = {0};
    JsonValue *v = json_parse(prop_arena(p), text, &error);
    PROP_CHECK(v != NULL);
    if (v) {
        prop_label(p, v->type == JSON_OBJECT || v->type == JSON_ARRAY ? "container" : "scalar");
        JsonWriter w2 = json_writer(&second);
        json_write_value(&w2, v);
        Str again = {(const char *)second.items, second.len};
        JsonValue *v2 = json_parse(prop_arena(p), again, NULL);
        PROP_CHECK(v2 != NULL && json_same(v, v2));
        // The text may change once (an integer from json_write_int can come back in the form
        // json_write_num gives it), but writing what was read is then a fixed point.
        if (v2) {
            ByteBuf third = {0};
            JsonWriter w3 = json_writer(&third);
            json_write_value(&w3, v2);
            PROP_CHECK_STR(((Str){(const char *)third.items, third.len}), again);
            array_free(&third);
        }
    }
    array_free(&first);
    array_free(&second);
}

PROP(json_prop_damaged_text_parses_or_fails_cleanly, 300) {
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    gen_json(p, &w, 3);
    u32 damage = 0;
    while (buf.len && prop_more(p, &damage, 2, 4)) {
        u32 at = prop_u32(p, (u32)buf.len - 1);
        buf.items[at] = (u8)prop_from(p, S("{}[]\",:01e-.ntf\\ /*"), 1).ptr[0];
    }
    Str text = {(const char *)buf.items, buf.len};
    Str error = {0};
    JsonValue *v = json_parse(prop_arena(p), text, &error);
    prop_label(p, v ? "still parses" : "rejected");
    if (v) {
        PROP_CHECK(error.len == 0);
        ByteBuf again = {0};
        JsonWriter w2 = json_writer(&again);
        json_write_value(&w2, v);
        JsonValue *v2 =
            json_parse(prop_arena(p), (Str){(const char *)again.items, again.len}, NULL);
        PROP_CHECK(v2 != NULL && json_same(v, v2));
        array_free(&again);
    } else {
        PROP_CHECK(error.len > 0);
    }
    array_free(&buf);
}

// --- JSON written by hand, edited in place (base/jsonc_edit) ----------------------------------

// Text as a person writes it: comments numbered c0, c1... so that a check can find them, keys
// from a small set (written twice at times), trailing commas, objects on one line or several.
typedef struct GenJsonc {
    Prop *p;
    ByteBuf *out;
    u32 comments;
} GenJsonc;

static const char *const k_jsonc_keys[] = {"a", "b", "c", "d"};

static void gj_put(GenJsonc *g, Str s) {
    array_append(g->out, (const u8 *)s.ptr, s.len);
}

static void gj_fmt(GenJsonc *g, const char *fmt, u32 n) {
    char buf[32];
    int len = snprintf(buf, sizeof buf, fmt, n);
    gj_put(g, (Str){buf, (usize)len});
}

static void gj_indent(GenJsonc *g, u32 level) {
    for (u32 i = 0; i < level; i++) gj_put(g, S("    "));
}

// A block comment, sometimes, where blanks may go.
static void gj_note(GenJsonc *g) {
    if (prop_chance(g->p, 20)) gj_fmt(g, " /* c%u */", g->comments++);
}

static void gj_value(GenJsonc *g, u32 depth, u32 level);

static void gj_object(GenJsonc *g, u32 depth, u32 level) {
    bool lines = prop_chance(g->p, 75);
    gj_put(g, S("{"));
    u32 n = 0, count = 0;
    while (prop_more(g->p, &n, 3, 6)) count++;
    for (u32 i = 0; i < count; i++) {
        if (lines) {
            gj_put(g, S("\n"));
            if (prop_chance(g->p, 15)) {
                gj_indent(g, level + 1);
                gj_fmt(g, "// c%u\n", g->comments++);
            }
            gj_indent(g, level + 1);
        } else if (i) {
            gj_put(g, S(" "));
        }
        gj_put(g, S("\""));
        gj_put(g, prop_one_of(g->p, k_jsonc_keys, ARRAY_LEN(k_jsonc_keys)));
        gj_put(g, S("\": "));
        gj_value(g, depth, level + 1);
        gj_note(g);
        if (i + 1 < count || prop_chance(g->p, 30)) gj_put(g, S(","));
        if (lines && prop_chance(g->p, 20)) gj_fmt(g, " // c%u", g->comments++);
    }
    if (lines) {
        gj_put(g, S("\n"));
        gj_indent(g, level);
    }
    gj_put(g, S("}"));
}

static void gj_value(GenJsonc *g, u32 depth, u32 level) {
    switch (prop_weighted(g->p, (const u32[]){4, 3, 2, depth ? 3 : 0, depth ? 4 : 0}, 5)) {
    case 0:
        gj_fmt(g, "%u", prop_u32(g->p, 1000));
        break;
    case 1:
        gj_put(g, prop_one_of(g->p, (const char *const[]){"\"x\"", "\"{ // }\"", "\"/*\"", "\"\""},
                              4));
        break;
    case 2:
        gj_put(g, prop_one_of(g->p, (const char *const[]){"true", "false", "null"}, 3));
        break;
    case 3:
        gj_put(g, S("[1, \"]\", {\"a\": 2}]"));
        break;
    default:
        gj_object(g, depth - 1, level);
        break;
    }
}

static Str gen_jsonc(Prop *p, u32 *comments) {
    ByteBuf b = {0};
    GenJsonc g = {.p = p, .out = &b};
    if (prop_chance(p, 20)) gj_fmt(&g, "// c%u\n", g.comments++);
    gj_object(&g, 3, 0);
    gj_put(&g, S("\n"));
    Str text = str_dup(prop_arena(p), (Str){(const char *)b.items, b.len});
    array_free(&b);
    *comments = g.comments;
    return text;
}

// What a reader finds at the path: the last member of each name.
static const JsonValue *jsonc_at(const JsonValue *v, const Str *path, u32 n) {
    for (u32 i = 0; i < n && v; i++) {
        if (v->type != JSON_OBJECT) return NULL;
        const JsonValue *found = NULL;
        for (u32 m = 0; m < v->member_count; m++)
            if (str_eq(v->members[m].key, path[i])) found = v->members[m].value;
        v = found;
    }
    return v;
}

// Every value a reader finds, but at `path` and below it, is the same in both.
static bool jsonc_same_except(const JsonValue *a, const JsonValue *b, const Str *path, u32 n) {
    if (!a || !b || a->type != JSON_OBJECT || b->type != JSON_OBJECT) return json_same(a, b);
    for (u32 side = 0; side < 2; side++) {
        const JsonValue *v = side ? b : a;
        for (u32 m = 0; m < v->member_count; m++) {
            Str key = v->members[m].key;
            const JsonValue *x = jsonc_at(a, &key, 1), *y = jsonc_at(b, &key, 1);
            if (n && str_eq(key, path[0])) {
                if (n == 1 || !x || !y) continue;
                if (!jsonc_same_except(x, y, path + 1, n - 1)) return false;
            } else if (!x || !y || !json_same(x, y)) {
                return false;
            }
        }
    }
    return true;
}

static u32 gen_path(Prop *p, Str *path) {
    u32 n = prop_range_u32(p, 1, 3);
    for (u32 i = 0; i < n; i++)
        path[i] = prop_one_of(p, (const char *const[]){"a", "b", "c", "d", "new"}, 5);
    return n;
}

static Str gen_small_value(Prop *p) {
    return prop_one_of(p, (const char *const[]){"1", "true", "\"s\"", "[2, 3]", "{\"k\": null}"},
                       5);
}

// After a value is set, a reader finds it at its path and every other value where it was.
PROP(jsonc_prop_set_then_parse_gives_the_value, 400) {
    u32 comments;
    Str text = gen_jsonc(p, &comments);
    Str path[3];
    u32 n = gen_path(p, path);
    Str value = gen_small_value(p);
    prop_note(p, "text:\n%.*s", STR_ARG(text));
    prop_note(p, "path %u keys, first %.*s, value %.*s", n, STR_ARG(path[0]), STR_ARG(value));
    Arena *a = prop_arena(p);
    JsonValue *before = json_parse(a, text, NULL);
    PROP_CHECK(before != NULL);
    Str out = {0}, error = {0};
    bool ok = jsonc_set(text, path, n, value, a, &out, &error);
    if (!ok) {
        // Only when the path goes through something that is not an object.
        prop_label(p, "refused");
        bool blocked = false;
        for (u32 i = 1; i < n; i++) {
            const JsonValue *v = jsonc_at(before, path, i);
            blocked = blocked || (v && v->type != JSON_OBJECT);
        }
        PROP_CHECK(blocked);
        return;
    }
    prop_label(p, jsonc_at(before, path, n) ? "replaced" : "inserted");
    JsonValue *after = json_parse(a, out, NULL);
    PROP_CHECK(after != NULL);
    if (!after || !before) return;
    PROP_CHECK(json_same(jsonc_at(after, path, n), json_parse(a, value, NULL)));
    PROP_CHECK(jsonc_same_except(before, after, path, n));
}

// Setting a value keeps every comment of the file, in order, but those inside a value it
// replaces.
PROP(jsonc_prop_set_keeps_other_bytes, 400) {
    u32 comments;
    Str text = gen_jsonc(p, &comments);
    Str path[3];
    u32 n = gen_path(p, path);
    Str value = gen_small_value(p);
    prop_note(p, "text:\n%.*s", STR_ARG(text));
    Arena *a = prop_arena(p);
    const JsonValue *old = jsonc_at(json_parse(a, text, NULL), path, n);
    Str out = {0}, error = {0};
    if (!jsonc_set(text, path, n, value, a, &out, &error)) return;
    prop_note(p, "out:\n%.*s", STR_ARG(out));
    if (old && (old->type == JSON_OBJECT || old->type == JSON_ARRAY)) {
        prop_label(p, "replaced a container");
        return;
    }
    usize from = 0;
    for (u32 c = 0; c < comments; c++) {
        char mark[16];
        snprintf(mark, sizeof mark, " c%u ", c);
        Str marker = str_from_cstr(mark);
        // A line comment ends at the line's end: look for it without its last blank.
        usize at = str_find(str_sub(out, from, out.len), marker);
        if (at == STR_NPOS) {
            snprintf(mark, sizeof mark, " c%u\n", c);
            at = str_find(str_sub(out, from, out.len), str_from_cstr(mark));
        }
        PROP_CHECK(at != STR_NPOS);
        if (at == STR_NPOS) return;
        from += at + 1;
    }
    // The text before the first change and after the last is the original's.
    usize head = 0;
    while (head < text.len && head < out.len && text.ptr[head] == out.ptr[head]) head++;
    PROP_CHECK(head > 0);
}

// A key that was not in an object, set and removed again, leaves the text as it was.
PROP(jsonc_prop_remove_after_insert_restores_the_text, 400) {
    u32 comments;
    Str text = gen_jsonc(p, &comments);
    Arena *a = prop_arena(p);
    const JsonValue *root = json_parse(a, text, NULL);
    // A parent that is an object with members, then a key it does not have.
    Str path[4];
    u32 n = 0;
    const JsonValue *parent = root;
    while (n < 2 && prop_bool(p)) {
        Str key = prop_one_of(p, k_jsonc_keys, ARRAY_LEN(k_jsonc_keys));
        const JsonValue *v = jsonc_at(parent, &key, 1);
        if (!v || v->type != JSON_OBJECT) break;
        path[n++] = key;
        parent = v;
    }
    if (!prop_assume(p, parent && parent->member_count > 0)) return;
    path[n++] = S("fresh");
    Str value = gen_small_value(p);
    prop_note(p, "text:\n%.*s", STR_ARG(text));
    prop_note(p, "%u keys deep, value %.*s", n, STR_ARG(value));
    Str with = {0}, back = {0}, error = {0};
    PROP_CHECK(jsonc_set(text, path, n, value, a, &with, &error));
    prop_note(p, "with:\n%.*s", STR_ARG(with));
    PROP_CHECK(jsonc_set(with, path, n, S(""), a, &back, &error));
    PROP_CHECK_STR(back, text);
}

// --- Rope -----------------------------------------------------------------------------------

static Str model_str(const ByteBuf *m) {
    return (Str){(const char *)m->items, m->len};
}

PROP(rope_prop_edits_match_model, 200) {
    Rope rope = rope_new();
    ByteBuf model = {0};
    u32 steps = 0;
    while (prop_more(p, &steps, 12, 60)) {
        u32 a = prop_u32(p, (u32)model.len);
        u32 b = prop_range_u32(p, a, MIN((u32)model.len, a + 16));
        Str text = prop_chance(p, 20) ? prop_utf8(p, 400) : prop_utf8(p, 12);
        prop_note(p, "replace %u..%u with %zu bytes", a, b, text.len);
        rope_replace(&rope, a, b, text);
        ByteBuf next = {0};
        array_append(&next, model.items, a);
        array_append(&next, (const u8 *)text.ptr, text.len);
        array_append(&next, model.items + b, model.len - b);
        array_free(&model);
        model = next;
    }
    rope_check(&rope);
    PROP_CHECK_EQ(rope_len(&rope), model.len);
    PROP_CHECK_STR(rope_to_str(&rope, prop_arena(p)), model_str(&model));
    TextSummary s1 = rope_summary(&rope), s2 = text_summarize(model_str(&model));
    PROP_CHECK(memcmp(&s1, &s2, sizeof s1) == 0);
    rope_free(&rope);
    array_free(&model);
}

PROP(rope_prop_split_and_join_restore_the_text, 200) {
    Str text = prop_chance(p, 30) ? prop_utf8(p, 3000) : prop_utf8(p, 80);
    Rope rope = rope_from_str(text);
    u32 at = prop_u32(p, (u32)text.len);
    Rope left = rope_new(), right = rope_new();
    rope_split(&rope, at, &left, &right);
    rope_check(&left);
    rope_check(&right);
    PROP_CHECK_STR(rope_to_str(&left, prop_arena(p)), str_sub(text, 0, at));
    PROP_CHECK_STR(rope_to_str(&right, prop_arena(p)), str_sub(text, at, text.len));
    rope_append_rope(&left, right);
    rope_check(&left);
    Rope whole = rope_from_str(text);
    PROP_CHECK(rope_eq(&left, &whole));
    u32 a = prop_u32(p, (u32)text.len), b = prop_range_u32(p, a, (u32)text.len);
    Rope slice = rope_slice(&whole, a, b);
    PROP_CHECK_STR(rope_to_str(&slice, prop_arena(p)), str_sub(text, a, b));
    rope_free(&slice);
    rope_free(&whole);
    rope_free(&left);
    rope_free(&rope);
}

PROP(rope_prop_points_and_offsets_agree, 200) {
    Str text = prop_utf8(p, 400);
    Rope rope = rope_from_str(text);
    u32 off = prop_u32(p, (u32)text.len);
    while (off > 0 && off < text.len && !utf8_is_boundary((u8)text.ptr[off])) off--;
    TextPoint pt = rope_offset_to_point(&rope, off);
    PROP_CHECK_EQ(rope_point_to_offset(&rope, pt), off);
    // The same, counted by hand.
    u32 row = 0, line_start = 0;
    for (u32 i = 0; i < off; i++)
        if (text.ptr[i] == '\n') row++, line_start = i + 1;
    PROP_CHECK_EQ(pt.row, row);
    PROP_CHECK_EQ(pt.col, off - line_start);
    PROP_CHECK_EQ(rope_line_start(&rope, row), line_start);
    TextPointUtf16 p16 = rope_offset_to_point_utf16(&rope, off);
    PROP_CHECK_EQ(p16.row, row);
    PROP_CHECK_EQ(p16.col, utf8_utf16_len(str_sub(text, line_start, off)));
    PROP_CHECK_EQ(rope_point_utf16_to_offset(&rope, p16), off);
    rope_free(&rope);
}

// --- Buffer and operations -------------------------------------------------------------------

static const char *const k_words[] = {"a", "bc", "\n", "\xC3\xA9", "\xF0\x9F\x99\x82", "wxyz ", ""};

// One random action on a buffer: an edit, an undo, a redo or a selection change.
static void random_action(Prop *p, Buffer *b) {
    switch (prop_weighted(p, (const u32[]){70, 12, 8, 10}, 4)) {
    case 0: {
        u32 len = buf_len(b);
        u32 start = prop_u32(p, len);
        u32 end = prop_range_u32(p, start, MIN(len, start + 8));
        Str text =
            prop_chance(p, 85) ? prop_one_of(p, k_words, ARRAY_LEN(k_words)) : prop_utf8(p, 30);
        prop_note(p, "replica %u: edit %u..%u \"%.*s\"", buf_replica(b), start, end, STR_ARG(text));
        buf_edit(b, start, end, text);
        break;
    }
    case 1:
        prop_note(p, "replica %u: undo", buf_replica(b));
        buf_undo(b);
        break;
    case 2:
        prop_note(p, "replica %u: redo", buf_replica(b));
        buf_redo(b);
        break;
    default: {
        u32 len = buf_len(b), a = prop_u32(p, len), z = prop_range_u32(p, a, len);
        Selection sel = {buf_anchor_at(b, a, BIAS_RIGHT), buf_anchor_at(b, z, BIAS_LEFT),
                         prop_bool(p)};
        buf_set_selections(b, &sel, 1);
        break;
    }
    }
}

PROP(buffer_prop_operations_survive_the_wire, 150) {
    Buffer *b = buf_new(1 + prop_u32(p, 100), S("base\ntext"));
    u32 steps = 0;
    while (prop_more(p, &steps, 15, 80)) random_action(p, b);
    for (usize i = 0; i < buf_op_count(b); i++) {
        const Operation *op = buf_op(b, i);
        ByteBuf enc = {0};
        op_encode(op, &enc);
        usize used = 0;
        Operation *dec = op_decode(enc.items, enc.len, &used);
        PROP_CHECK(dec != NULL);
        PROP_CHECK_EQ(used, enc.len);
        if (dec) PROP_CHECK(op_eq(op, dec));
        op_free(dec);
        array_free(&enc);
    }
    buf_check(b);
    buf_free(b);
}

PROP(buffer_prop_undo_all_and_redo_all, 150) {
    Str base = prop_utf8(p, 30);
    Buffer *b = buf_new(1, base);
    u32 steps = 0;
    while (prop_more(p, &steps, 15, 60)) random_action(p, b);
    // Undos among the actions may have left something to redo: the furthest state is the one
    // with every redo done.
    while (buf_redo(b)) {
    }
    Str final = rope_to_str(buf_text(b), prop_arena(p));
    u32 undone = 0;
    while (buf_undo(b)) undone++;
    PROP_CHECK_STR(rope_to_str(buf_text(b), prop_arena(p)), base);
    for (u32 i = 0; i < undone; i++) PROP_CHECK(buf_redo(b) != NULL);
    PROP_CHECK(buf_redo(b) == NULL);
    PROP_CHECK_STR(rope_to_str(buf_text(b), prop_arena(p)), final);
    buf_check(b);
    buf_free(b);
}

// A history kept and read back (after a restart) is the same buffer: the same text, and the
// same answer to every undo, redo and edit that follows, the original being the model.
PROP(undo_file_prop_restored_buffer_behaves_like_the_original, 120) {
    Buffer *b = buf_new(1, prop_utf8(p, 30));
    u32 steps = 0;
    while (prop_more(p, &steps, 15, 60)) random_action(p, b);
    Arena *a = prop_arena(p);
    ByteBuf file = {0};
    undo_file_encode(b, &file);
    Buffer *back = undo_file_decode(1, file.items, file.len, rope_to_str(buf_text(b), a));
    array_free(&file);
    PROP_CHECK(back != NULL);
    if (!back) {
        buf_free(b);
        return;
    }
    PROP_CHECK_EQ(buf_history_steps(back, false), buf_history_steps(b, false));
    PROP_CHECK_EQ(buf_history_steps(back, true), buf_history_steps(b, true));
    u32 after = 0;
    while (prop_more(p, &after, 15, 60)) {
        switch (prop_weighted(p, (const u32[]){45, 35, 20}, 3)) {
        case 0:
            prop_note(p, "both: undo");
            PROP_CHECK((buf_undo(b) != NULL) == (buf_undo(back) != NULL));
            break;
        case 1:
            prop_note(p, "both: redo");
            PROP_CHECK((buf_redo(b) != NULL) == (buf_redo(back) != NULL));
            break;
        default: {
            u32 len = buf_len(b), start = prop_u32(p, len);
            u32 end = prop_range_u32(p, start, MIN(len, start + 8));
            Str text = prop_one_of(p, k_words, ARRAY_LEN(k_words));
            prop_note(p, "both: edit %u..%u \"%.*s\"", start, end, STR_ARG(text));
            buf_edit(b, start, end, text);
            buf_edit(back, start, end, text);
            break;
        }
        }
        PROP_CHECK_STR(rope_to_str(buf_text(back), a), rope_to_str(buf_text(b), a));
    }
    buf_check(back);
    buf_free(back);
    buf_free(b);
}

// A label as it is kept is a label the list of labels reads back unchanged.
PROP(lhist_prop_cleaned_labels_read_back, 300) {
    Arena *a = prop_arena(p);
    Str label = prop_chance(p, 80) ? prop_utf8(p, 200) : prop_bytes(p, 200);
    Str clean = lhist_clean_label(a, label);
    PROP_CHECK(clean.len <= LHIST_LABEL_MAX);
    PROP_CHECK(utf8_valid(clean));
    PROP_CHECK_STR(lhist_clean_label(a, clean), clean);
    i64 time = prop_u32(p, UINT32_MAX);
    LhistEntry *got;
    u32 n = lhist_parse_labels(a, str_fmt(a, "%lld %.*s\n", (long long)time, STR_ARG(clean)), &got);
    PROP_CHECK_EQ(n, clean.len ? 1u : 0u);
    if (n == 1) {
        PROP_CHECK_STR(got[0].label, clean);
        PROP_CHECK_EQ(got[0].time_ms, time);
    }
}

// A path is accepted exactly when it is made of non-empty components that are not "." or "..".
PROP(lhist_prop_paths_stay_in_the_project, 300) {
    Arena *a = prop_arena(p);
    static const Str parts[] = {S("src"), S("a.c"), S("."), S(".."), S(""), S(".git"), S("é")};
    Str path = S("");
    bool ok = true;
    u32 count = 0;
    while (prop_more(p, &count, 3, 8)) {
        Str part = parts[prop_pick(p, ARRAY_LEN(parts))];
        ok = ok && part.len && !str_eq(part, S(".")) && !str_eq(part, S(".."));
        path = count == 1 ? part : str_fmt(a, "%.*s/%.*s", STR_ARG(path), STR_ARG(part));
    }
    prop_note(p, "path \"%.*s\"", STR_ARG(path));
    PROP_CHECK_EQ(lhist_path_ok(path), ok && count > 0);
}

// Applying the unified diff to the old text, as patch would, gives the new text, line for line.
PROP(lhist_prop_diff_text_rebuilds_the_new_text, 200) {
    Arena *a = prop_arena(p);
    static const char *const lines[] = {"a\n", "b\n", "c\n", "\n", "dd\n", "\xC3\xA9\n"};
    Str texts[2];
    for (u32 k = 0; k < 2; k++) {
        texts[k] = S("");
        u32 count = 0;
        while (prop_more(p, &count, 8, 30))
            texts[k] = str_concat(a, texts[k], prop_one_of(p, lines, ARRAY_LEN(lines)));
    }
    u32 context = prop_u32(p, 4);
    Str diff = lhist_diff_text(a, texts[0], texts[1], S("old"), S("new"), context);
    prop_note(p, "diff:\n%.*s", STR_ARG(diff));
    // The old text's lines, with each group's '-' lines left out and its '+' lines put in.
    Str rebuilt = S(""), old = texts[0], rest = diff;
    u32 old_row = 0;
    Str line;
    while (rest.len) {
        usize nl = str_find_char(rest, '\n');
        line = str_sub(rest, 0, nl == STR_NPOS ? rest.len : nl);
        rest = str_sub(rest, nl == STR_NPOS ? rest.len : nl + 1, rest.len);
        if (str_starts_with(line, S("---")) || str_starts_with(line, S("+++"))) continue;
        if (str_starts_with(line, S("@@ -"))) {
            u32 start = (u32)strtoul(str_cstr(a, str_sub(line, 4, line.len)), NULL, 10);
            u32 count = (u32)strtoul(strchr(str_cstr(a, line), ',') + 1, NULL, 10);
            u32 to = count ? start - 1 : start; // lines before the group, unchanged
            for (; old_row < to; old_row++) {
                usize e = str_find_char(old, '\n');
                rebuilt = str_concat(a, rebuilt, str_sub(old, 0, e + 1));
                old = str_sub(old, e + 1, old.len);
            }
            continue;
        }
        PROP_CHECK(line.len > 0);
        if (line.len == 0) break;
        if (line.ptr[0] != '-')
            rebuilt = str_fmt(a, "%.*s%.*s\n", STR_ARG(rebuilt), (int)line.len - 1, line.ptr + 1);
        if (line.ptr[0] != '+') {
            usize e = str_find_char(old, '\n');
            PROP_CHECK(e != STR_NPOS);
            if (e == STR_NPOS) break;
            PROP_CHECK_STR(str_sub(old, 0, e), str_sub(line, 1, line.len));
            old = str_sub(old, e + 1, old.len);
            old_row++;
        }
    }
    rebuilt = str_concat(a, rebuilt, old);
    PROP_CHECK_STR(rebuilt, texts[1]);
}

// A file read on the thread pool, in chunks of any size, gives the document doc_open gives:
// the same text, line ending, byte order mark and lossiness, and the same state on disk.
PROP(document_prop_background_load_matches_open, 150) {
    static const char *const ends[] = {"\n", "\r\n", "\r"};
    Str body = prop_chance(p, 30) ? prop_bytes(p, 300) : prop_utf8(p, 300);
    Str end = str_from_cstr(ends[prop_pick(p, 3)]);
    Str text = S("");
    for (usize i = 0; i < body.len; i++)
        text = str_concat(prop_arena(p), text, body.ptr[i] == '\n' ? end : str_sub(body, i, i + 1));
    if (prop_chance(p, 20)) text = str_concat(prop_arena(p), S("\xEF\xBB\xBF"), text);
    u32 chunk = prop_range_u32(p, 1, 400);
    prop_note(p, "%zu bytes, chunks of %u", text.len, chunk);
    char path[128];
    snprintf(path, sizeof path, "/tmp/wye-prop-load-%d.txt", (int)getpid());
    test_temp_path(path);
    if (!os_write_file(path, text)) {
        prop_fail(p, __FILE__, __LINE__, "cannot write %s", path);
        return;
    }
    Document *want = doc_open(1, path);
    FileInfo info = os_file_info(path);
    Document *got = doc_new_loading(1, path, info.size, info.mtime_ns);
    ThreadPool *pool = pool_new(1);
    DocLoad *load = doc_load_new(path, chunk, ENCODING_FALLBACK_DEFAULT);
    doc_load_start(load, pool);
    pool_wait_idle(pool);
    u64 done, total;
    PROP_CHECK_EQ(doc_load_poll(load, &done, &total), DOC_LOAD_DONE);
    PROP_CHECK_EQ(done, text.len);
    PROP_CHECK(doc_load_finish(load, got));
    doc_load_free(load);
    pool_free(pool);
    PROP_CHECK(want != NULL);
    if (want) {
        PROP_CHECK_STR(rope_to_str(buf_text(got->buf), prop_arena(p)),
                       rope_to_str(buf_text(want->buf), prop_arena(p)));
        PROP_CHECK_EQ(got->line_ending, want->line_ending);
        PROP_CHECK_EQ(got->has_bom, want->has_bom);
        PROP_CHECK_EQ(got->lossy, want->lossy);
        PROP_CHECK_EQ(got->disk_size, want->disk_size);
        PROP_CHECK_EQ(doc_disk_state(got), DISK_UNCHANGED);
        PROP_CHECK(!doc_is_dirty(got));
    }
    doc_free(got);
    doc_free(want);
    os_remove_file(path);
}

typedef Array(ByteBuf) Wire;

// Three replicas edit at once; operations reach each of the others late, out of order and
// sometimes twice. Once everything is delivered the texts are equal.
PROP(buffer_prop_replicas_converge, 150) {
    enum { N = 3 };
    Buffer *bufs[N];
    Wire inbox[N] = {{0}};
    usize sent[N] = {0}; // operations of replica i already put on the wire
    for (u32 i = 0; i < N; i++) bufs[i] = buf_new(i + 1, S("shared\n"));

    u32 steps = 0;
    while (prop_more(p, &steps, 25, 120)) {
        u32 r = prop_pick(p, N);
        if (prop_chance(p, 60)) {
            random_action(p, bufs[r]);
        } else if (inbox[r].len) {
            u32 k = prop_u32(p, (u32)inbox[r].len - 1);
            ByteBuf msg = inbox[r].items[k];
            Operation *op = op_decode(msg.items, msg.len, NULL);
            PROP_CHECK(op != NULL);
            if (op) buf_apply(bufs[r], op);
            op_free(op);
            prop_note(p, "replica %u: receives a message", r + 1);
            if (prop_chance(p, 85)) { // otherwise kept, to be delivered again
                array_free(&inbox[r].items[k]);
                array_remove(&inbox[r], k);
            }
        }
        // New operations of every replica go on the wire to the others.
        for (u32 i = 0; i < N; i++) {
            for (; sent[i] < buf_op_count(bufs[i]); sent[i]++) {
                const Operation *op = buf_op(bufs[i], sent[i]);
                if (op->id.replica != i + 1) continue; // only its own operations
                for (u32 j = 0; j < N; j++) {
                    if (j == i) continue;
                    ByteBuf enc = {0};
                    op_encode(op, &enc);
                    array_push(&inbox[j], enc);
                }
            }
        }
    }
    // Deliver what is left, in order; deferred operations wait for what they depend on.
    for (u32 j = 0; j < N; j++) {
        for (usize k = 0; k < inbox[j].len; k++) {
            Operation *op = op_decode(inbox[j].items[k].items, inbox[j].items[k].len, NULL);
            if (op) buf_apply(bufs[j], op);
            op_free(op);
            array_free(&inbox[j].items[k]);
        }
        array_free(&inbox[j]);
    }
    Str first = rope_to_str(buf_text(bufs[0]), prop_arena(p));
    for (u32 i = 0; i < N; i++) {
        buf_check(bufs[i]);
        PROP_CHECK_EQ(buf_deferred_count(bufs[i]), 0);
        if (i) PROP_CHECK_STR(rope_to_str(buf_text(bufs[i]), prop_arena(p)), first);
        buf_free(bufs[i]);
    }
}

// --- Diff -----------------------------------------------------------------------------------

typedef Array(Str) Lines;

static void split_lines(Str text, Lines *out) {
    usize start = 0;
    for (usize i = 0; i < text.len; i++) {
        if (text.ptr[i] != '\n') continue;
        array_push(out, str_sub(text, start, i));
        start = i + 1;
    }
    if (start < text.len) array_push(out, str_sub(text, start, text.len));
}

static usize lcs_len(const Lines *a, const Lines *b) {
    usize *row = calloc(b->len + 1, sizeof *row);
    for (usize i = 0; i < a->len; i++) {
        usize diag = 0;
        for (usize j = 0; j < b->len; j++) {
            usize up = row[j + 1];
            row[j + 1] = str_eq(a->items[i], b->items[j]) ? diag + 1 : MAX(up, row[j]);
            diag = up;
        }
    }
    usize len = row[b->len];
    free(row);
    return len;
}

// A text and a variation of it: some of its lines removed, changed or added.
static Str vary(Prop *p, Str text) {
    if (prop_chance(p, 20)) return prop_lines(p, 12, 6);
    Lines lines = {0};
    split_lines(text, &lines);
    ByteBuf out = {0};
    for (usize i = 0; i <= lines.len; i++) {
        while (prop_chance(p, 15)) {
            Str extra = prop_lines(p, 1, 6);
            array_append(&out, extra.ptr, extra.len);
            if (!extra.len || extra.ptr[extra.len - 1] != '\n') array_push(&out, '\n');
        }
        if (i == lines.len) break;
        u32 what = prop_weighted(p, (const u32[]){80, 10, 10}, 3);
        if (what == 1) continue; // removed
        Str line = what == 2 ? prop_one_of(p, (const char *const[]){"changed", "x;", ""}, 3)
                             : lines.items[i];
        array_append(&out, line.ptr, line.len);
        array_push(&out, '\n');
    }
    array_free(&lines);
    Str s = str_dup(prop_arena(p), (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

PROP(diff_prop_hunks_rebuild_the_new_text, 300) {
    Str a = prop_lines(p, 14, 6), b = vary(p, a);
    prop_note(p, "old \"%.*s\"", STR_ARG(a));
    prop_note(p, "new \"%.*s\"", STR_ARG(b));
    DiffHunks hunks = {0};
    diff_lines(a, b, &hunks);
    Lines la = {0}, lb = {0};
    split_lines(a, &la);
    split_lines(b, &lb);
    usize i = 0, j = 0, edits = 0;
    for (usize h = 0; h < hunks.len && !prop_failed(p); h++) {
        DiffHunk k = hunks.items[h];
        PROP_CHECK(k.old_count + k.new_count > 0);
        PROP_CHECK(k.old_start >= i && k.new_start >= j);
        PROP_CHECK(h == 0 || k.old_start > i); // maximal: hunks never touch
        PROP_CHECK(k.old_start + k.old_count <= la.len && k.new_start + k.new_count <= lb.len);
        PROP_CHECK_EQ(k.old_start - i, k.new_start - j);
        if (prop_failed(p)) break;
        for (; i < k.old_start; i++, j++) PROP_CHECK_STR(la.items[i], lb.items[j]);
        i += k.old_count;
        j += k.new_count;
        edits += k.old_count + k.new_count;
    }
    if (!prop_failed(p)) {
        PROP_CHECK_EQ(la.len - i, lb.len - j);
        for (; i < la.len && j < lb.len; i++, j++) PROP_CHECK_STR(la.items[i], lb.items[j]);
        // Small inputs are far below the coarse-hunk limit, so the script is the shortest.
        PROP_CHECK_EQ(edits, la.len + lb.len - 2 * lcs_len(&la, &lb));
    }
    prop_label(p, hunks.len == 0 ? "no change" : hunks.len == 1 ? "one hunk" : "several hunks");
    array_free(&la);
    array_free(&lb);
    array_free(&hunks);
}

// Whether row r of the new side is within `context` rows of a change, or revealed.
static bool layout_wants(const DiffHunks *hunks, u32 r, u32 context, const u32 *reveal, u32 n) {
    for (u32 i = 0; i + 1 < n; i += 2)
        if (r >= reveal[i] && r < reveal[i + 1]) return true;
    for (usize h = 0; h < hunks->len; h++) {
        DiffHunk k = hunks->items[h];
        u32 end = k.new_start + k.new_count;
        if (r < k.new_start && k.new_start - r <= context) return true;
        if (r >= end && r - end < context) return true;
    }
    return false;
}

PROP(diff_prop_layout_covers_both_sides_in_order, 300) {
    Str a = prop_lines(p, 16, 4), b = vary(p, a);
    u32 context = prop_u32(p, 5);
    u32 reveal[4];
    u32 nreveal = prop_chance(p, 40) ? 4 : 0;
    for (u32 i = 0; i < nreveal; i += 2) {
        reveal[i] = prop_u32(p, 20);
        reveal[i + 1] = reveal[i] + prop_u32(p, 6);
    }
    prop_note(p, "old \"%.*s\"", STR_ARG(a));
    prop_note(p, "new \"%.*s\" context %u", STR_ARG(b), context);
    DiffHunks hunks = {0};
    diff_lines(a, b, &hunks);
    Lines la = {0}, lb = {0};
    split_lines(a, &la);
    split_lines(b, &lb);
    DiffBlocks blocks = {0};
    diff_layout(hunks.items, (u32)hunks.len, (u32)la.len, (u32)lb.len, context, reveal, nreveal,
                &blocks);
    u32 old_at = 0, new_at = 0, changes = 0, folds = 0;
    for (usize i = 0; i < blocks.len && !prop_failed(p); i++) {
        DiffBlock k = blocks.items[i];
        PROP_CHECK(k.old_count + k.new_count > 0);
        PROP_CHECK_EQ(k.old_start, old_at);
        PROP_CHECK_EQ(k.new_start, new_at);
        if (k.kind == DIFF_CHANGE) {
            PROP_CHECK_EQ(k.hunk, changes);
            if (k.hunk < hunks.len) {
                DiffHunk h = hunks.items[k.hunk];
                PROP_CHECK(h.old_count == k.old_count && h.new_count == k.new_count);
            }
            changes++;
        } else {
            PROP_CHECK_EQ(k.old_count, k.new_count);
            PROP_CHECK(i == 0 || k.kind != DIFF_FOLD || blocks.items[i - 1].kind != DIFF_FOLD);
            PROP_CHECK(i == 0 || k.kind != DIFF_SAME || blocks.items[i - 1].kind != DIFF_SAME);
            // Shown rows are wanted, folded ones are not.
            for (u32 r = k.new_start; r < k.new_start + k.new_count && !prop_failed(p); r++)
                PROP_CHECK_EQ(layout_wants(&hunks, r, context, reveal, nreveal),
                              k.kind == DIFF_SAME);
            folds += k.kind == DIFF_FOLD;
        }
        old_at += k.old_count;
        new_at += k.new_count;
    }
    PROP_CHECK_EQ(changes, (u32)hunks.len);
    if (hunks.len) {
        PROP_CHECK_EQ(old_at, (u32)la.len);
        PROP_CHECK_EQ(new_at, (u32)lb.len);
    } else {
        PROP_CHECK_EQ(blocks.len, 0);
    }
    if (context >= MAX(la.len, lb.len)) PROP_CHECK_EQ(folds, 0);
    prop_label(p, folds ? "with folds" : hunks.len ? "no fold" : "the same texts");
    array_free(&blocks);
    array_free(&la);
    array_free(&lb);
    array_free(&hunks);
}

PROP(diff_prop_words_are_ordered_ranges, 300) {
    Str alphabet = S("abc xyz_();=\t");
    Str a = prop_from(p, alphabet, 40);
    Str b = prop_chance(p, 50) ? prop_from(p, alphabet, 40) : a;
    if (b.len && prop_chance(p, 70)) { // a small change of a
        ByteBuf m = {0};
        u32 at = prop_u32(p, (u32)a.len);
        Str ins = prop_from(p, S("xy _(;"), 5);
        array_append(&m, a.ptr, at);
        array_append(&m, ins.ptr, ins.len);
        array_append(&m, a.ptr + at, a.len - at);
        b = str_dup(prop_arena(p), (Str){(const char *)m.items, m.len});
        array_free(&m);
    }
    DiffSpans sa = {0}, sb = {0};
    if (diff_words(a, b, &sa, &sb)) {
        prop_label(p, "compared word by word");
        const DiffSpans *spans[2] = {&sa, &sb};
        const usize lens[2] = {a.len, b.len};
        for (u32 side = 0; side < 2; side++) {
            u32 prev = 0;
            for (usize i = 0; i < spans[side]->len; i++) {
                DiffSpan s = spans[side]->items[i];
                PROP_CHECK(s.start < s.end && s.end <= lens[side]);
                PROP_CHECK(i == 0 || s.start > prev); // apart
                prev = s.end;
            }
        }
        if (str_eq(a, b)) PROP_CHECK(sa.len == 0 && sb.len == 0);
    } else {
        PROP_CHECK(sa.len == 0 && sb.len == 0);
    }
    array_free(&sa);
    array_free(&sb);
}

// --- Git branches and stashes ---------------------------------------------------------------

static void put_fields(ByteBuf *out, const Str *fields, u32 n) {
    for (u32 i = 0; i < n; i++) {
        if (i) array_push(out, 0);
        array_append(out, (const u8 *)fields[i].ptr, fields[i].len);
    }
    array_push(out, '\n');
}

// A cell of the blame column is valid UTF-8 and exactly as many characters as the column is
// wide, whoever the author is and whenever the line was written.
PROP(git_prop_blame_label_fills_its_column, 300) {
    GitBlameLine b = {.author = prop_bool(p) ? prop_utf8(p, 30) : prop_bytes(p, 30),
                      .time = (i64)prop_u32(p, 2000000000)};
    i64 now = (i64)prop_u32(p, 2000000000);
    char out[GIT_BLAME_BYTES];
    git_blame_label(&b, now, out, sizeof out);
    Str s = str_from_cstr(out);
    PROP_CHECK(utf8_valid(s));
    u32 columns = 0;
    for (usize i = 0; i < s.len; i++) columns += ((u8)s.ptr[i] & 0xC0) != 0x80;
    PROP_CHECK_EQ(columns, GIT_BLAME_COLUMNS);
    for (usize i = 0; i < s.len; i++) PROP_CHECK((u8)s.ptr[i] >= 0x20 && s.ptr[i] != 0x7f);
}

// Of two lines the one written first never looks more recent, and time only makes a line older.
PROP(git_prop_age_never_goes_back, 300) {
    i64 now = 2000000000, span = 800 * 86400;
    i64 older = now - (i64)prop_u32(p, (u32)span), newer = now - (i64)prop_u32(p, (u32)span);
    if (older > newer) {
        i64 swap = older;
        older = newer;
        newer = swap;
    }
    PROP_CHECK(git_age(older, now) >= git_age(newer, now));
    PROP_CHECK(git_age(newer, now + (i64)prop_u32(p, (u32)span)) >= git_age(newer, now));
}

// A model's answer cleaned into a commit message is something git takes as written: no blank
// line at either end, no space at the end of a line, one blank line after the subject and
// never two in a row. Nothing but white space, a fence or a pair of quotes is lost.
PROP(git_prop_message_clean_is_tidy, 400) {
    Arena *a = prop_arena(p);
    Str answer = prop_from(p, S("ab `\"'\n\n\t\r"), 40);
    Str got = git_message_clean(answer, a);
    PROP_CHECK(!got.len || (got.ptr[0] != '\n' && got.ptr[got.len - 1] != '\n'));
    PROP_CHECK(str_find(got, S("\n\n\n")) == STR_NPOS);
    PROP_CHECK(str_find(got, S(" \n")) == STR_NPOS && str_find(got, S("\t\n")) == STR_NPOS);
    PROP_CHECK(str_find_char(got, '\r') == STR_NPOS || str_find(got, S("\r\n")) == STR_NPOS);
    usize eol = str_find_char(got, '\n');
    if (eol != STR_NPOS) PROP_CHECK(got.ptr[eol + 1] == '\n');
    u32 letters_in = 0, letters_out = 0;
    for (usize i = 0; i < answer.len; i++)
        letters_in += answer.ptr[i] == 'a' || answer.ptr[i] == 'b';
    for (usize i = 0; i < got.len; i++) letters_out += got.ptr[i] == 'a' || got.ptr[i] == 'b';
    PROP_CHECK_EQ(letters_out, letters_in);
    // The prompt holds the diff whole when it fits, and never more of it than the budget.
    Str diff = prop_from(p, S("+-x\n"), 30);
    u32 budget = prop_u32(p, 40);
    Str system, user;
    git_message_prompt(diff, S(""), budget, a, &system, &user);
    Str open = S("```diff\n");
    usize at = str_find(user, open);
    PROP_CHECK(at != STR_NPOS);
    if (at != STR_NPOS) {
        Str rest = str_sub(user, at + open.len, user.len);
        bool whole = diff.len <= budget;
        PROP_CHECK(whole == (str_find(user, S("not shown")) == STR_NPOS));
        if (whole) PROP_CHECK(str_starts_with(rest, diff));
        usize shown = str_find(rest, S("```"));
        PROP_CHECK(shown != STR_NPOS && shown <= (usize)budget + 1);
    }
}

// What git writes for a list of branches, with lines of the wrong shape among them, parses
// back to the same branches, in the same order.
PROP(git_prop_branches_written_parse_back, 300) {
    Arena *a = prop_arena(p);
    Str chars = S("ab /-_'*.:{}@ \t");
    GitBranch want[16];
    u32 lines = 0, count = 0;
    ByteBuf text = {0};
    while (prop_more(p, &lines, 6, ARRAY_LEN(want))) {
        if (prop_chance(p, 20)) {
            // A line with another number of fields than five.
            Str junk[8];
            u32 n = prop_u32(p, 7);
            if (n >= 5) n++;
            for (u32 i = 0; i < n; i++) junk[i] = prop_from(p, chars, 4);
            put_fields(&text, junk, n);
            continue;
        }
        GitBranch *b = &want[count++];
        b->head = prop_bool(p);
        b->name = str_concat(a, S("b"), prop_from(p, chars, 8));
        b->author = prop_from(p, chars, 8);
        b->when = prop_from(p, chars, 8);
        b->subject = prop_from(p, chars, 12);
        Str fields[5] = {b->head ? S("*") : S(" "), b->name, b->author, b->when, b->subject};
        put_fields(&text, fields, 5);
    }
    if (text.len && prop_bool(p)) text.len--; // the last newline is optional
    GitBranch *got;
    u32 n = git_parse_branches((Str){(const char *)text.items, text.len}, a, &got);
    PROP_CHECK_EQ(n, count);
    for (u32 i = 0; i < MIN(n, count); i++) {
        PROP_CHECK_STR(got[i].name, want[i].name);
        PROP_CHECK_STR(got[i].author, want[i].author);
        PROP_CHECK_STR(got[i].when, want[i].when);
        PROP_CHECK_STR(got[i].subject, want[i].subject);
        PROP_CHECK(got[i].head == want[i].head);
    }
    array_free(&text);
}

// A hash git could write: 40 hexadecimal digits, the first few drawn.
static Str prop_hash(Prop *p, Arena *a) {
    Str head = prop_from(p, S("0123456789abcdef"), 6);
    return str_fmt(a, "%.*s%.*s", STR_ARG(head), (int)(40 - head.len),
                   "0000000000000000000000000000000000000000");
}

// What git log writes for a list of commits, with lines of the wrong shape among them, parses
// back to the same commits, in the same order.
PROP(git_prop_log_written_parse_back, 300) {
    Arena *a = prop_arena(p);
    Str chars = S("ab /-_'*.:{}@>,\t");
    GitCommit want[12];
    Str parents[12][3];
    u32 lines = 0, count = 0;
    ByteBuf text = {0};
    while (prop_more(p, &lines, 5, ARRAY_LEN(want))) {
        if (prop_chance(p, 20)) {
            // Six fields, one of them broken: a short hash, a letter in the time.
            Str junk[6] = {prop_hash(p, a), S(""), S("x"), S("1"), S(""), S("s")};
            static const u32 field[] = {0, 1, 3};
            static const char *const bad[] = {"abc", "xyz", "1x"};
            u32 broken = prop_u32(p, 2);
            junk[field[broken]] = str_from_cstr(bad[broken]);
            put_fields(&text, junk, 6);
            continue;
        }
        GitCommit *c = &want[count];
        c->hash = prop_hash(p, a);
        c->parents = parents[count];
        c->parent_count = prop_u32(p, 3);
        Str list = S("");
        for (u32 i = 0; i < c->parent_count; i++) {
            c->parents[i] = prop_hash(p, a);
            list = str_fmt(a, "%.*s%s%.*s", STR_ARG(list), i ? " " : "", STR_ARG(c->parents[i]));
        }
        c->author = prop_from(p, chars, 8);
        c->time = prop_u32(p, 2000000000);
        c->refs = prop_from(p, chars, 12);
        c->subject = prop_from(p, chars, 12);
        Str fields[6] = {c->hash, list,      c->author, str_fmt(a, "%lld", (long long)c->time),
                         c->refs, c->subject};
        put_fields(&text, fields, 6);
        count++;
    }
    if (text.len && prop_bool(p)) text.len--; // the last newline is optional
    GitCommit *got;
    u32 n = git_parse_log((Str){(const char *)text.items, text.len}, a, &got);
    PROP_CHECK_EQ(n, count);
    for (u32 i = 0; i < MIN(n, count); i++) {
        PROP_CHECK_STR(got[i].hash, want[i].hash);
        PROP_CHECK_EQ(got[i].parent_count, want[i].parent_count);
        for (u32 k = 0; k < MIN(got[i].parent_count, want[i].parent_count); k++)
            PROP_CHECK_STR(got[i].parents[k], want[i].parents[k]);
        PROP_CHECK_STR(got[i].author, want[i].author);
        PROP_CHECK_EQ(got[i].time, want[i].time);
        PROP_CHECK_STR(got[i].refs, want[i].refs);
        PROP_CHECK_STR(got[i].subject, want[i].subject);
    }
    array_free(&text);
}

// The graph of any history, newest first, is drawn with lines that meet: a line going down
// from a cell goes on in the cell below, a line going right in the cell on the right. Every row
// has its commit, and the last commit of the history ends every lane.
PROP(git_prop_graph_lines_meet, 300) {
    Arena *a = prop_arena(p);
    GitCommit c[24];
    Str parents[24][3];
    u32 n = 0;
    while (prop_more(p, &n, 10, ARRAY_LEN(c))) {
    }
    if (!n) return;
    for (u32 i = 0; i < n; i++)
        c[i] = (GitCommit){.hash = str_fmt(a, "%u", i), .parents = parents[i]};
    // Parents come later in the list; the last commit has none.
    for (u32 i = 0; i + 1 < n; i++) {
        c[i].parent_count = 1 + (prop_chance(p, 25) ? prop_u32(p, 2) : 0);
        for (u32 k = 0; k < c[i].parent_count; k++) {
            u32 to = prop_range_u32(p, i + 1, n - 1);
            parents[i][k] = c[to].hash;
            prop_note(p, "%u -> %u", i, to);
        }
    }
    GitGraphRow rows[24];
    git_log_graph(c, n, a, rows);
    for (u32 r = 0; r < n; r++) {
        const GitGraphRow *row = &rows[r];
        PROP_CHECK(row->column < row->width);
        u32 nodes = 0;
        for (u32 i = 0; i < row->width; i++) {
            u8 cell = row->cells[i];
            nodes += (cell & GRAPH_NODE) != 0;
            u8 right = i + 1 < row->width ? row->cells[i + 1] : 0;
            PROP_CHECK(((cell & GRAPH_RIGHT) != 0) == ((right & GRAPH_LEFT) != 0));
            const GitGraphRow *below = r + 1 < n ? &rows[r + 1] : NULL;
            u8 under = below && i < below->width ? below->cells[i] : 0;
            PROP_CHECK(((cell & GRAPH_DOWN) != 0) == ((under & GRAPH_UP) != 0));
        }
        if (row->column < row->width) PROP_CHECK(row->cells[row->column] & GRAPH_NODE);
        PROP_CHECK_EQ(nodes, 1);
        PROP_CHECK(git_graph_text(row, a).len >= row->width);
    }
}

// Staging lines: none leaves the index as it is, all of them make it the text, and so do the
// lines up to any row followed by the rest.
PROP(git_prop_stage_lines_in_two_parts, 300) {
    Arena *a = prop_arena(p);
    Str alphabet = S("ab\n\n");
    Str index = prop_from(p, alphabet, 24), text = prop_from(p, alphabet, 24);
    u32 rows = 1;
    for (usize i = 0; i < text.len; i++) rows += text.ptr[i] == '\n';
    PROP_CHECK_STR(git_stage_lines(a, index, text, 1, 0), index);
    PROP_CHECK_STR(git_stage_lines(a, index, text, 0, rows), text);
    u32 cut = prop_u32(p, rows);
    prop_note(p, "index \"%.*s\", text \"%.*s\", first part: rows 0 to %u", STR_ARG(index),
              STR_ARG(text), cut);
    Str half = git_stage_lines(a, index, text, 0, cut);
    PROP_CHECK_STR(git_stage_lines(a, half, text, cut + 1, rows), text);
}

// Unstaging lines: all of them make the index the commit's text again, some and then all of
// them too, none leave it, and with nothing staged there is nothing to take back.
PROP(git_prop_unstage_lines_undoes_staging, 300) {
    Arena *a = prop_arena(p);
    Str alphabet = S("ab\n\n");
    Str head = prop_from(p, alphabet, 24), text = prop_from(p, alphabet, 24);
    u32 rows = 1;
    for (usize i = 0; i < text.len; i++) rows += text.ptr[i] == '\n';
    u32 first = prop_u32(p, rows), last = first + prop_u32(p, rows);
    prop_note(p, "head \"%.*s\", text \"%.*s\", rows %u to %u", STR_ARG(head), STR_ARG(text), first,
              last);
    PROP_CHECK_STR(git_unstage_lines(a, head, text, text, 0, rows), head);
    PROP_CHECK_STR(git_unstage_lines(a, head, text, text, 1, 0), text);
    PROP_CHECK_STR(git_unstage_lines(a, head, head, text, first, last), head);
    // Whatever lines left the index first, all of them leave it the commit's text.
    Str once = git_unstage_lines(a, head, text, text, first, last);
    PROP_CHECK_STR(git_unstage_lines(a, head, once, once, 0, rows + 24), head);
}

// What a worktree's HEAD file says is checked out: a branch written after "ref: refs/heads/"
// is that branch, whatever follows on the next lines; a commit is its first 7 digits; and
// what is read is always a branch git takes or 7 hex digits.
PROP(worktree_prop_head_names_its_branch_or_commit, 300) {
    Arena *a = prop_arena(p);
    Str name = prop_from(p, S("abz09/-._"), 30);
    Str rest = prop_ascii(p, 20);
    Str head = str_fmt(a, "ref: refs/heads/%.*s\n%.*s", STR_ARG(name), STR_ARG(rest));
    prop_note(p, "HEAD \"%.*s\"", STR_ARG(head));
    Str got = S("");
    bool read = worktree_head_branch(head, &got);
    PROP_CHECK_EQ(read, worktree_branch_valid(name));
    if (read) PROP_CHECK_STR(got, name);
    bool sha256 = prop_bool(p);
    Str commit = prop_from(p, S("0123456789abcdef"), sha256 ? 64 : 40);
    prop_note(p, "commit \"%.*s\"", STR_ARG(commit));
    bool whole = commit.len == 40 || commit.len == 64; // SHA-1 or SHA-256 object names
    got = S("");
    PROP_CHECK_EQ(worktree_head_branch(str_fmt(a, "%.*s\n", STR_ARG(commit)), &got), whole);
    if (whole) PROP_CHECK_STR(got, str_sub(commit, 0, 7));
    Str any = prop_bytes(p, 80);
    got = S("");
    if (worktree_head_branch(any, &got)) PROP_CHECK(worktree_branch_valid(got) || got.len == 7);
}

// --- Merge conflicts ------------------------------------------------------------------------

// Lines that look like markers and are not: too short, too long, indented, glued to a label.
static const char *const k_near_markers[] = {
    "x",         "",         "<<<<<< six", "<<<<<<<< eight", " <<<<<<< in", "<<<<<<<glued",
    "======= x", "========", "|||||| six", ">>>>>>>> eight", "a =======",   ">>>>>>>b",
};

static void put_line(ByteBuf *out, Str line) {
    array_append(out, (const u8 *)line.ptr, line.len);
    array_push(out, '\n');
}

static Str put_side(Prop *p, ByteBuf *out) {
    usize from = out->len;
    u32 lines = 0;
    while (prop_more(p, &lines, 2, 5)) put_line(out, prop_one_of(p, k_near_markers, 12));
    return (Str){(const char *)out->items + from, out->len - from}; // valid until out grows
}

// A text of plain lines and regions git could have written parses to exactly those regions,
// with their sides and labels; resolving each one, from the last, gives the text the choices
// stand for.
PROP(conflict_prop_written_regions_parse_back, 300) {
    Arena *a = prop_arena(p);
    ByteBuf text = {0}, want = {0};
    typedef struct {
        usize ours, base, theirs, ours_len, base_len, theirs_len; // offsets into text
        Str ours_label, base_label, theirs_label;
        bool has_base;
        ConflictChoice choice;
    } Expected;
    Expected regions[8];
    u32 count = 0, parts = 0;
    Str label_chars = S("ab/-_.0");
    bool last_is_region = false;
    usize last_chosen_len = 0;
    while (prop_more(p, &parts, 5, 12)) {
        if (count == ARRAY_LEN(regions) || prop_chance(p, 50)) {
            Str line = prop_one_of(p, k_near_markers, 12);
            put_line(&text, line);
            put_line(&want, line);
            last_is_region = false;
            continue;
        }
        Expected *e = &regions[count++];
        e->ours_label = prop_from(p, label_chars, 6);
        e->theirs_label = prop_from(p, label_chars, 6);
        e->base_label = prop_from(p, label_chars, 6);
        e->has_base = prop_chance(p, 40);
        e->choice = (ConflictChoice)prop_pick(p, 4);
        put_line(&text, str_concat(a, S("<<<<<<< "), e->ours_label));
        e->ours = text.len;
        e->ours_len = put_side(p, &text).len;
        if (e->has_base) {
            put_line(&text, e->base_label.len ? str_concat(a, S("||||||| "), e->base_label)
                                              : S("|||||||"));
            e->base = text.len;
            e->base_len = put_side(p, &text).len;
        }
        put_line(&text, S("======="));
        e->theirs = text.len;
        e->theirs_len = put_side(p, &text).len;
        put_line(&text, str_concat(a, S(">>>>>>> "), e->theirs_label));
        Str t = {(const char *)text.items, text.len};
        Str ours = str_sub(t, e->ours, e->ours + e->ours_len),
            theirs = str_sub(t, e->theirs, e->theirs + e->theirs_len);
        Str chosen = e->choice == CONFLICT_OURS     ? ours
                     : e->choice == CONFLICT_THEIRS ? theirs
                     : e->choice == CONFLICT_BOTH   ? str_concat(a, ours, theirs)
                     : e->has_base                  ? str_sub(t, e->base, e->base + e->base_len)
                                                    : ours;
        array_append(&want, (const u8 *)chosen.ptr, chosen.len);
        last_is_region = true;
        last_chosen_len = chosen.len;
    }
    // The file may end without a newline, after its last marker or its last line.
    if (text.len && prop_chance(p, 30)) {
        text.len--;
        if (!last_is_region || last_chosen_len) want.len--;
        prop_label(p, "no final newline");
    }
    Str t = {(const char *)text.items, text.len};
    prop_note(p, "text: %.*s", STR_ARG(t));
    ConflictRegions got = {0};
    conflict_parse(t, &got);
    PROP_CHECK_EQ(got.len, count);
    for (u32 i = 0; i < MIN(got.len, count); i++) {
        const ConflictRegion *g = &got.items[i];
        Expected *e = &regions[i];
        PROP_CHECK_EQ(g->ours.start, e->ours);
        PROP_CHECK_EQ(g->ours.end - g->ours.start, e->ours_len);
        PROP_CHECK_EQ(g->theirs.start, e->theirs);
        PROP_CHECK_EQ(g->theirs.end - g->theirs.start, e->theirs_len);
        PROP_CHECK_EQ(g->has_base, e->has_base);
        if (e->has_base) {
            PROP_CHECK_EQ(g->base.start, e->base);
            PROP_CHECK_EQ(g->base.end - g->base.start, e->base_len);
            PROP_CHECK_STR(str_sub(t, g->base_label.start, g->base_label.end), e->base_label);
        }
        PROP_CHECK_STR(str_sub(t, g->ours_label.start, g->ours_label.end), e->ours_label);
        PROP_CHECK_STR(str_sub(t, g->theirs_label.start, g->theirs_label.end), e->theirs_label);
    }
    if (got.len == count) {
        ByteBuf out = {0};
        array_append(&out, (const u8 *)t.ptr, t.len);
        for (u32 i = count; i-- > 0;) {
            const ConflictRegion *g = &got.items[i];
            Str with = conflict_resolve(t, g, regions[i].choice, a);
            ByteBuf next = {0};
            array_append(&next, out.items, g->whole.start);
            array_append(&next, (const u8 *)with.ptr, with.len);
            array_append(&next, out.items + g->whole.end, out.len - g->whole.end);
            array_free(&out);
            out = next;
        }
        PROP_CHECK_STR(((Str){(const char *)out.items, out.len}),
                       ((Str){(const char *)want.items, want.len}));
        array_free(&out);
    }
    array_free(&got);
    array_free(&text);
    array_free(&want);
}

// Whatever the lines, the regions found are ordered and apart, their parts nested in them and
// each opened by a marker; the region of an offset is the one a plain search finds.
PROP(conflict_prop_regions_are_well_formed, 300) {
    static const char *const vocabulary[] = {
        "<<<<<<< a", "=======", ">>>>>>> b",   "||||||| o", "x",       "",
        "<<<<<<<",   ">>>>>>>", "<<<<<<<< no", "=======  ", "|||||||",
    };
    ByteBuf text = {0};
    u32 lines = 0;
    while (prop_more(p, &lines, 12, 40)) put_line(&text, prop_one_of(p, vocabulary, 11));
    if (text.len && prop_bool(p)) text.len--;
    Str t = {(const char *)text.items, text.len};
    ConflictRegions got = {0};
    conflict_parse(t, &got);
    if (got.len) prop_label(p, "has regions");
    u32 previous_end = 0;
    for (usize i = 0; i < got.len; i++) {
        const ConflictRegion *g = &got.items[i];
        PROP_CHECK(g->whole.start >= previous_end);
        PROP_CHECK(g->whole.start < g->ours.start && g->ours.start <= g->ours.end);
        u32 after_ours = g->has_base ? g->base.end : g->ours.end;
        if (g->has_base) PROP_CHECK(g->ours.end < g->base.start && g->base.start <= g->base.end);
        PROP_CHECK(after_ours < g->theirs.start && g->theirs.start <= g->theirs.end);
        PROP_CHECK(g->theirs.end < g->whole.end && g->whole.end <= t.len);
        PROP_CHECK(str_starts_with(str_sub(t, g->whole.start, t.len), S("<<<<<<<")));
        PROP_CHECK(str_starts_with(str_sub(t, g->theirs.end, t.len), S(">>>>>>>")));
        u32 sep = g->theirs.start - 1; // the separator's line ends there
        while (sep > 0 && t.ptr[sep - 1] != '\n') sep--;
        PROP_CHECK(str_starts_with(str_sub(t, sep, t.len), S("=======")));
        PROP_CHECK_EQ(g->open_end, t.ptr[g->whole.end - 1] != '\n');
        // Each line of the region is named by where it ends: a marker line ends where the
        // lines it opens start; the last marker is the one theirs end at.
        for (u32 at = g->whole.start; at < g->whole.end;) {
            const char *nl = memchr(t.ptr + at, '\n', t.len - at);
            u32 next = nl ? (u32)(nl - t.ptr) + 1 : (u32)t.len;
            ConflictMarker want = CONFLICT_MARKER_NONE;
            if (next == g->ours.start && at == g->whole.start)
                want = CONFLICT_MARKER_OURS;
            else if (g->has_base && next == g->base.start && at == g->ours.end)
                want = CONFLICT_MARKER_BASE;
            else if (next == g->theirs.start && at == after_ours)
                want = CONFLICT_MARKER_SEPARATOR;
            else if (at == g->theirs.end)
                want = CONFLICT_MARKER_THEIRS;
            static const char k_marks[] = " <|=>";
            if (want != CONFLICT_MARKER_NONE) PROP_CHECK_EQ(t.ptr[at], k_marks[want]);
            PROP_CHECK_EQ(conflict_marker_at(g, at), want);
            at = next;
        }
        previous_end = g->whole.end;
    }
    for (u32 at = 0; at <= t.len; at++) {
        i32 want = -1;
        for (usize i = 0; i < got.len; i++) {
            const ConflictRegion *g = &got.items[i];
            if ((at >= g->whole.start && at < g->whole.end) || (g->open_end && at == g->whole.end))
                want = (i32)i;
        }
        PROP_CHECK_EQ(conflict_index_at(got.items, (u32)got.len, at), want);
    }
    array_free(&got);
    array_free(&text);
}

// --- processor time by part ----------------------------------------------------------------------

// Shares agree with a plain sum: every part's time that grew, over the time between the samples,
// the largest first, none negative, none of a part that was not there before.
PROP(telemetry_prop_cpu_shares_add_up, 300) {
    CpuSample a = {.at_ns = 1 + prop_u64(p, 1000000000ull)}, b = a;
    b.at_ns = a.at_ns + 1 + prop_u64(p, 2000000000ull);
    b.count = 0;
    f64 want = 0;
    u32 parts = 0, grown = 0;
    while (prop_more(p, &parts, 8, CPU_PARTS_MAX)) {
        char name[16];
        snprintf(name, sizeof name, "p%u", parts);
        bool process = prop_bool(p), there = prop_u32(p, 4) > 0;
        u64 then = prop_u64(p, 1000000000ull), now = prop_u64(p, 2000000000ull);
        if (process) {
            if (there) cpu_sample_add_process(&a, (int)parts, name, then);
            cpu_sample_add_process(&b, (int)parts, name, now);
        } else {
            if (there) cpu_sample_add(&a, CPU_WYE, name, then);
            cpu_sample_add(&b, CPU_WYE, name, now);
        }
        if (there && now > then) {
            want += (f64)(now - then) / (f64)(b.at_ns - a.at_ns) * 100.0;
            grown++;
        }
    }
    prop_note(p, "%u parts, %u grew", parts, grown);
    CpuShare s[CPU_PARTS_MAX];
    u32 n = cpu_shares(&a, &b, s, CPU_PARTS_MAX);
    PROP_CHECK_EQ(n, grown);
    f64 got = 0;
    for (u32 i = 0; i < n; i++) {
        PROP_CHECK(s[i].percent > 0);
        if (i) PROP_CHECK(s[i - 1].percent >= s[i].percent);
        got += s[i].percent;
    }
    PROP_CHECK(fabs(got - want) <= 1e-3 * (want + 1));
}

// Wye's parts and "Other" add up to its footprint whenever the parts fit in it, the programs are
// kept as they are, and the list goes from the largest down.
PROP(telemetry_prop_memory_parts_add_up, 300) {
    MemoryPart in[MEMORY_PARTS_MAX];
    u32 count = 0;
    u64 wye = 0, programs = 0;
    while (prop_more(p, &count, 8, MEMORY_PARTS_MAX)) {
        MemoryPart *m = &in[count - 1]; // prop_more has counted it
        *m = (MemoryPart){.group = prop_bool(p) ? MEMORY_PROCESS : MEMORY_WYE,
                          .bytes = prop_u64(p, 1ull << 32)};
        snprintf(m->name, sizeof m->name, "p%u", count);
        *(m->group == MEMORY_WYE ? &wye : &programs) += m->bytes;
    }
    u64 footprint = prop_u64(p, 1ull << 36);
    prop_note(p, "%u parts, Wye's %llu, footprint %llu", count, (unsigned long long)wye,
              (unsigned long long)footprint);
    MemoryPart out[MEMORY_PARTS_MAX + 1];
    u32 n = memory_parts(in, count, footprint, out, ARRAY_LEN(out));
    u64 got_wye = 0, got_programs = 0;
    for (u32 i = 0; i < n; i++) {
        PROP_CHECK(out[i].bytes > 0);
        if (i) PROP_CHECK(out[i - 1].bytes >= out[i].bytes);
        *(out[i].group == MEMORY_WYE ? &got_wye : &got_programs) += out[i].bytes;
    }
    PROP_CHECK_EQ(got_programs, programs);
    PROP_CHECK_EQ(got_wye, MAX(wye, footprint));
}

// --- Settings ---------------------------------------------------------------------------------

// The value at a dotted key of what settings_write writes for `s`.
static const JsonValue *written_at(Prop *p, const Settings *s, const char *key) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    settings_write(&w, s);
    json_end_object(&w);
    JsonValue *doc = json_parse(prop_arena(p), (Str){(const char *)out.items, out.len}, NULL);
    array_free(&out);
    return json_path(doc, key);
}

// settings.json with one key set, as the Settings tab writes it.
static Str one_key(Prop *p, const char *key, Str json) {
    Str parts[4];
    u32 n = 0;
    Str rest = str_from_cstr(key);
    while (rest.len && n < 4) {
        usize dot = str_find_char(rest, '.');
        parts[n++] = dot == STR_NPOS ? rest : str_sub(rest, 0, dot);
        rest = dot == STR_NPOS ? S("") : str_sub(rest, dot + 1, rest.len);
    }
    Str out = {0}, error = {0};
    jsonc_set(S("{}"), parts, n, json, prop_arena(p), &out, &error);
    return out;
}

// Any number a row's field takes, written and read by settings_load, comes back as the
// schema says: brought within range, whole where it must be, 0 where 0 follows something else,
// and an ignored one leaves the default.
PROP(settings_prop_schema_and_load_agree, 600) {
    u32 count;
    const SettingRow *rows = settings_schema(&count);
    const SettingRow *row = &rows[prop_u32(p, count - 1)];
    if (!prop_assume(p, row->kind == SETTING_NUMBER || row->kind == SETTING_ENUM)) return;
    Settings s, d;
    settings_default(&d);
    s = d;
    Arena *a = prop_arena(p);
    if (row->kind == SETTING_ENUM) {
        Str value;
        u32 n = 0;
        while (setting_value_at(row, n, &value)) n++;
        setting_value_at(row, prop_u32(p, n - 1), &value);
        prop_note(p, "%s = %.*s", row->key, STR_ARG(value));
        // A speed this system does not have is not kept; "after_delay" is written as its object.
        if (!strcmp(row->key, "serial.baud") || str_eq(value, S("after_delay"))) return;
        Str error = {0};
        PROP_CHECK(
            settings_load(&s, one_key(p, row->key, setting_value_json(a, value)), a, &error));
        Str got = setting_text(a, written_at(p, &s, row->key));
        PROP_CHECK_STR(got, value);
        return;
    }
    f64 span = row->max - row->min;
    f64 v = row->min - span / 2 + prop_u32(p, 1000000) / 1e6 * span * 2;
    if (prop_chance(p, 20)) v = prop_bool(p) ? row->min : row->max;
    if (prop_chance(p, 10)) v = 0;
    if (prop_chance(p, 30) && fabs(v) < 1e15) v = trunc(v);
    char text[40];
    snprintf(text, sizeof text, "%.17g", v);
    prop_note(p, "%s = %s", row->key, text);
    Str error = {0};
    PROP_CHECK(settings_load(&s, one_key(p, row->key, str_from_cstr(text)), a, &error));
    bool in_range;
    f64 want = setting_clamp(row, v, &in_range);
    const JsonValue *got = written_at(p, &s, row->key);
    if ((row->flags & SETTING_IGNORE) && !in_range) {
        const JsonValue *before = written_at(p, &d, row->key);
        PROP_CHECK(got && before && got->number == before->number);
        return;
    }
    // Fractions are kept as f32 by the settings.
    PROP_CHECK(got && got->type == JSON_NUMBER && (f32)got->number == (f32)want);
}

// Words some settings take, so that random values often mean something.
static const char *const k_setting_words[] = {"left",
                                              "right",
                                              "top",
                                              "bottom",
                                              "default",
                                              "all",
                                              "none",
                                              "hover",
                                              "always",
                                              "hidden",
                                              "bar",
                                              "block",
                                              "underline",
                                              "hollow",
                                              "system",
                                              "light",
                                              "dark",
                                              "one_page",
                                              "off",
                                              "vertical_scroll_margin",
                                              "auto",
                                              "never",
                                              "gutter",
                                              "line",
                                              "selection",
                                              "boundary",
                                              "trailing",
                                              "commands",
                                              "modified",
                                              "top-right",
                                              "comfortable",
                                              "compact",
                                              "tracked_files",
                                              "hide",
                                              "project",
                                              "head",
                                              "merge-base",
                                              "unix:///tmp/docker.sock",
                                              "tcp://host:2375",
                                              "#123",
                                              "#11223344",
                                              "wye-light",
                                              "calt=0,ss01=1",
                                              ""};

static void gen_setting_string(Prop *p, JsonWriter *w) {
    if (prop_chance(p, 70))
        json_write_str(w, prop_one_of(p, k_setting_words, ARRAY_LEN(k_setting_words)));
    else
        json_write_str(w, prop_utf8(p, 20));
}

// The settings written for the defaults, with values changed at random along the way: every key
// settings_write knows is a key this can change, with no list of them kept here.
static void gen_settings_like(Prop *p, JsonWriter *w, const JsonValue *v, Str key) {
    switch (v->type) {
    case JSON_OBJECT:
        json_begin_object(w);
        for (u32 i = 0; i < v->member_count; i++) {
            if (prop_chance(p, 20)) continue; // left at its default
            json_key(w, str_cstr(prop_arena(p), v->members[i].key));
            gen_settings_like(p, w, v->members[i].value, v->members[i].key);
        }
        json_end_object(w);
        break;
    case JSON_ARRAY: {
        json_begin_array(w);
        u32 n = 0;
        bool numbers = str_eq(key, S("wrap_guides"));
        while (prop_more(p, &n, 3, 12)) {
            if (numbers)
                json_write_int(w, prop_i64(p, -2, 1200));
            else
                gen_setting_string(p, w);
        }
        json_end_array(w);
        break;
    }
    case JSON_BOOL:
        json_write_bool(w, prop_chance(p, 50) ? v->boolean : prop_bool(p));
        break;
    case JSON_NUMBER:
        if (prop_chance(p, 30))
            json_write_num(w, v->number);
        else if (prop_bool(p))
            json_write_int(w, prop_i64(p, -5, 200000));
        else
            json_write_num(w, (f64)prop_i64(p, -40, 4000) / 8);
        break;
    case JSON_STRING:
        if (prop_chance(p, 30))
            json_write_str(w, v->string);
        else
            gen_setting_string(p, w);
        break;
    default:
        json_write_value(w, v);
        break;
    }
}

static Str settings_written(Arena *a, const Settings *s) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    settings_write(&w, s);
    json_end_object(&w);
    Str text = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}

// Whatever settings were read, writing them and reading that gives them back, to the byte.
PROP(config_prop_written_settings_read_back, 200) {
    Arena *a = prop_arena(p);
    Settings d, first, second;
    settings_default(&d);
    JsonValue *defaults = json_parse(a, settings_written(a, &d), NULL);
    PROP_CHECK(defaults != NULL);
    if (!defaults) return;
    ByteBuf changed = {0};
    JsonWriter w = json_writer(&changed);
    gen_settings_like(p, &w, defaults, S(""));
    Str input = str_dup(a, (Str){(const char *)changed.items, changed.len});
    array_free(&changed);
    prop_note(p, "settings %.*s", STR_ARG(input));
    settings_default(&first);
    PROP_CHECK(settings_load(&first, input, a, NULL));
    // A host refused is a report about the file read, not a setting.
    first.containers.host_refused = false;
    first.podman.host_refused = false;
    Str text = settings_written(a, &first);
    settings_default(&second);
    PROP_CHECK(settings_load(&second, text, a, NULL));
    PROP_CHECK(memcmp(&first, &second, sizeof first) == 0);
    PROP_CHECK_STR(settings_written(a, &second), text);
}

// The settings other modules read: each parsed, written, parsed again gives the same text.
typedef enum { PART_PREDICT, PART_VOICE, PART_AI } SettingsPart;

static Str part_written(Arena *a, SettingsPart part, const void *s) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    if (part == PART_PREDICT) predict_settings_write(&w, s);
    if (part == PART_VOICE) voice_settings_write(&w, s);
    if (part == PART_AI) ai_config_write(&w, s);
    json_end_object(&w);
    Str text = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}

// Parses into *s; returns its error, "" when there is none.
static const char *part_parse(SettingsPart part, const JsonValue *v, void *s) {
    if (part == PART_PREDICT) {
        predict_settings_parse(v, s);
        return ((PredictSettings *)s)->error;
    }
    if (part == PART_VOICE) {
        voice_settings_parse(v, s);
        return ((VoiceSettings *)s)->error;
    }
    *(AiConfig *)s = (AiConfig){0};
    ai_config_load(s, v);
    return "";
}

static void part_free(SettingsPart part, void *s) {
    if (part == PART_PREDICT) predict_settings_free(s);
    if (part == PART_VOICE) voice_settings_free(s);
    if (part == PART_AI) ai_config_free(s);
}

PROP(settings_prop_module_settings_read_back, 300) {
    Arena *a = prop_arena(p);
    SettingsPart part = (SettingsPart)prop_pick(p, 3);
    union {
        PredictSettings predict;
        VoiceSettings voice;
        AiConfig ai;
    } defaults, first, second;
    part_parse(part, NULL, &defaults);
    JsonValue *shape = json_parse(a, part_written(a, part, &defaults), NULL);
    part_free(part, &defaults);
    PROP_CHECK(shape != NULL);
    if (!shape) return;
    ByteBuf changed = {0};
    JsonWriter w = json_writer(&changed);
    gen_settings_like(p, &w, shape, S(""));
    Str input = str_dup(a, (Str){(const char *)changed.items, changed.len});
    array_free(&changed);
    prop_note(p, "part %d: %.*s", (int)part, STR_ARG(input));
    bool fine = !part_parse(part, json_parse(a, input, NULL), &first)[0];
    // Settings with a mistake are reported, not written: only those without one round-trip.
    prop_label(p, fine ? "accepted" : "refused");
    if (fine) {
        Str text = part_written(a, part, &first);
        PROP_CHECK(!part_parse(part, json_parse(a, text, NULL), &second)[0]);
        PROP_CHECK_STR(part_written(a, part, &second), text);
        part_free(part, &second);
    }
    part_free(part, &first);
}

// Whatever names are offered to a list of themes, in whatever order: the list holds each name
// the settings can hold once, in the order they first came, with the origin they first came
// with; the answer of an addition says whether it was kept, and a name is found where it is.
PROP(config_prop_theme_choices_keep_the_first_of_each_name, 300) {
    static const char *const k_names[] = {"wye-dark", "dusk", "Dusk", "dus", "dusk2", "", "a"};
    ThemeChoices list = {0};
    char model[32][64];
    u8 model_origin[32];
    u32 model_len = 0, count = 0;
    char long_name[80];
    memset(long_name, 'n', sizeof long_name);
    while (prop_more(p, &count, 8, 30)) {
        u32 pick = prop_pick(p, (u32)ARRAY_LEN(k_names) + 2);
        Str name = pick < ARRAY_LEN(k_names)
                       ? str_from_cstr(k_names[pick])
                       : (Str){long_name, pick == ARRAY_LEN(k_names) ? 63 : 64};
        ThemeOrigin origin = (ThemeOrigin)prop_pick(p, 3);
        prop_note(p, "add \"%.*s\" from %d", STR_ARG(name), (int)origin);
        bool fits = name.len > 0 && name.len < 64;
        u32 at = 0;
        while (at < model_len && !str_eq(str_from_cstr(model[at]), name)) at++;
        bool want = fits && at == model_len;
        PROP_CHECK_EQ(theme_choices_add(&list, name, origin), want);
        if (want) {
            snprintf(model[model_len], sizeof model[0], "%.*s", STR_ARG(name));
            model_origin[model_len++] = (u8)origin;
        }
        PROP_CHECK_EQ(theme_choices_find(&list, name), fits ? at : model_len);
    }
    PROP_CHECK_EQ(list.len, model_len);
    for (u32 i = 0; i < model_len && i < list.len; i++) {
        PROP_CHECK_STR(str_from_cstr(list.items[i].name), str_from_cstr(model[i]));
        PROP_CHECK_EQ(list.items[i].origin, model_origin[i]);
        PROP_CHECK_EQ(theme_choices_find(&list, str_from_cstr(model[i])), i);
    }
    array_free(&list);
}

// A gray background is dark under half way and light from there, whatever the other colors
// and the alpha are; and making one channel lighter never turns a light background dark.
PROP(config_prop_theme_darkness_follows_the_background, 300) {
    ThemeSpec t;
    PROP_CHECK(theme_builtin(&t, S("wye-dark")));
    for (u32 i = 0; i < THEME_COLOR_COUNT; i++) t.colors[i] = prop_u32(p, 0xffffffffu);
    u32 gray = prop_u32(p, 255), alpha = prop_u32(p, 255);
    t.colors[THEME_background] = gray << 24 | gray << 16 | gray << 8 | alpha;
    prop_note(p, "gray %u", gray);
    PROP_CHECK_EQ(theme_is_dark(&t), gray < 128);
    u32 c = prop_u32(p, 0xffffffffu), shift = 8 + 8 * prop_pick(p, 3);
    u32 channel = (c >> shift) & 0xff, more = channel + prop_u32(p, 255 - channel);
    u32 lighter = (c & ~(0xffu << shift)) | more << shift;
    prop_note(p, "#%08x then #%08x", c, lighter);
    t.colors[THEME_background] = c;
    bool was_dark = theme_is_dark(&t);
    t.colors[THEME_background] = lighter;
    PROP_CHECK(was_dark || !theme_is_dark(&t));
}

// Any built-in theme, written out as a theme file, loads back to the same colors: a theme file
// can say everything a built-in one does. And a color a theme_overrides part names for that
// theme takes the value given, while every other color the theme names keeps its own.
PROP(config_prop_builtin_theme_written_loads_back, 100) {
    Arena *a = prop_arena(p);
    u32 count = 0;
    while (theme_builtin_name(count)) count++;
    Str name = str_from_cstr(theme_builtin_name(prop_pick(p, count)));
    prop_note(p, "theme %.*s", STR_ARG(name));
    ThemeSpec want, got;
    PROP_CHECK(theme_builtin(&want, name));
    Str json = S("{\"colors\": {");
    for (u32 i = 0; i < THEME_COLOR_COUNT; i++)
        if (want.named[i])
            json = str_fmt(a, "%.*s\"%s\": \"#%08x\", ", STR_ARG(json), theme_color_name(i),
                           want.colors[i]);
    json = str_fmt(a, "%.*s}}", STR_ARG(json));
    Str err = {0};
    PROP_CHECK(theme_builtin(&got, S("wye-dark")));
    PROP_CHECK(theme_load(&got, json, a, &err));
    theme_resolve(&got);
    PROP_CHECK(memcmp(got.colors, want.colors, sizeof got.colors) == 0);

    u32 color = prop_pick(p, THEME_COLOR_COUNT);
    u32 value = (prop_u32(p, 0xffffff) << 8) | 0xff;
    prop_note(p, "%s = #%08x", theme_color_name(color), value);
    JsonValue *over = json_parse(a,
                                 str_fmt(a, "{\"%.*s\": {\"%s\": \"#%08x\"}}", STR_ARG(name),
                                         theme_color_name(color), value),
                                 NULL);
    PROP_CHECK(over != NULL);
    got = want;
    PROP_CHECK(theme_apply_overrides(&got, over, name, a, &err));
    theme_resolve(&got);
    PROP_CHECK_EQ(got.colors[color], value);
    for (u32 i = 0; i < THEME_COLOR_COUNT; i++)
        if (i != color && want.named[i]) PROP_CHECK_EQ(got.colors[i], want.colors[i]);
}

// --- request files, remote projects, changed cells -----------------------------------------

static Str http_word(Prop *p, Arena *a, u32 max) {
    static const char k_chars[] = "abcdefghijklmnopqrstuvwxyz0123456789-_";
    u32 n = 1 + prop_u32(p, max - 1);
    char *s = arena_push(a, n, 1);
    for (u32 i = 0; i < n; i++) s[i] = k_chars[prop_u32(p, (u32)sizeof k_chars - 2)];
    return (Str){s, n};
}

// Requests written in the format come back as they were written.
PROP(http_file_prop_written_requests_parse_back, 300) {
    static const char *const k_methods[] = {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD"};
    Arena *a = arena_new(0);
    u32 count = 1 + prop_u32(p, 4);
    Str text = S("");
    struct {
        Str method, url, name, header_name, header_value, body;
        bool header;
    } want[5];
    for (u32 i = 0; i < count; i++) {
        want[i].method = str_from_cstr(k_methods[prop_u32(p, ARRAY_LEN(k_methods) - 1)]);
        // Drawn first: STR_ARG names its argument twice, so a generator in it would be drawn
        // twice, its length from one word and its bytes from another.
        Str host = http_word(p, a, 10), path = http_word(p, a, 10);
        want[i].url = str_fmt(a, "http://%.*s/%.*s", STR_ARG(host), STR_ARG(path));
        want[i].name = prop_bool(p) ? http_word(p, a, 12) : S("");
        want[i].header = prop_bool(p);
        want[i].header_name = http_word(p, a, 8);
        want[i].header_value = http_word(p, a, 8);
        want[i].body = S("");
        if (prop_bool(p)) {
            Str key = http_word(p, a, 6);
            want[i].body = str_fmt(a, "{\"%.*s\":\n %u}", STR_ARG(key), prop_u32(p, 1000));
        }
        text =
            str_fmt(a, "%.*s###%s%.*s\n%s%.*s %.*s\n", STR_ARG(text), want[i].name.len ? " " : "",
                    STR_ARG(want[i].name), prop_bool(p) ? "# a comment\n" : "",
                    STR_ARG(want[i].method), STR_ARG(want[i].url));
        if (want[i].header)
            text = str_fmt(a, "%.*s%.*s: %.*s\n", STR_ARG(text), STR_ARG(want[i].header_name),
                           STR_ARG(want[i].header_value));
        if (want[i].body.len)
            text = str_fmt(a, "%.*s\n%.*s\n", STR_ARG(text), STR_ARG(want[i].body));
        if (prop_bool(p)) text = str_fmt(a, "%.*s\n\n", STR_ARG(text));
    }
    prop_note(p, "%.*s", STR_ARG(text));
    HttpFile f = http_file_parse(a, text);
    PROP_CHECK_EQ(f.count, count);
    for (u32 i = 0; i < MIN(count, f.count); i++) {
        const HttpFileRequest *r = &f.requests[i];
        PROP_CHECK_STR(r->method, want[i].method);
        PROP_CHECK_STR(r->url, want[i].url);
        PROP_CHECK_STR(r->name, want[i].name);
        PROP_CHECK_EQ(r->header_count, want[i].header ? 1u : 0u);
        if (want[i].header && r->header_count) {
            PROP_CHECK_STR(r->headers[0].name, want[i].header_name);
            PROP_CHECK_STR(r->headers[0].value, want[i].header_value);
        }
        PROP_CHECK_STR(r->body, want[i].body);
        PROP_CHECK(http_file_request_at(&f, r->request_line) == r);
    }
    arena_free(a);
}

static void http_random_json(Prop *p, Arena *a, ByteBuf *b, u32 depth) {
    u32 kind = prop_u32(p, depth < 3 ? 4 : 2);
    char tmp[64];
    if (kind == 0) {
        snprintf(tmp, sizeof tmp, "%llu", (unsigned long long)prop_u32(p, 100000) * 1000003ull);
        array_append(b, (const u8 *)tmp, strlen(tmp));
    } else if (kind == 1) {
        Str w = http_word(p, a, 6);
        array_append(b, (const u8 *)"\"", 1);
        array_append(b, (const u8 *)w.ptr, w.len);
        if (prop_bool(p)) array_append(b, (const u8 *)"\\\" ,:{}[]", 9);
        array_append(b, (const u8 *)"\"", 1);
    } else if (kind == 2) {
        array_append(b, (const u8 *)"true", 4);
    } else {
        bool object = kind == 4;
        array_push(b, object ? '{' : '[');
        u32 n = prop_u32(p, 3);
        for (u32 i = 0; i < n; i++) {
            const char *gap = prop_bool(p) ? " , " : ",";
            if (i) array_append(b, (const u8 *)gap, strlen(gap));
            if (object) {
                snprintf(tmp, sizeof tmp, "\"k%u\" :", i);
                array_append(b, (const u8 *)tmp, strlen(tmp));
            }
            http_random_json(p, a, b, depth + 1);
        }
        array_push(b, object ? '}' : ']');
    }
}

static Str http_compact(Arena *a, const JsonValue *v) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_write_value(&w, v);
    Str out = str_dup(a, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

// Pretty printing changes only the space between the tokens.
PROP(http_file_prop_pretty_json_is_the_same_json, 300) {
    Arena *a = arena_new(0);
    ByteBuf b = {0};
    array_push(&b, '[');
    http_random_json(p, a, &b, 0);
    array_push(&b, ']');
    Str body = {(const char *)b.items, b.len};
    prop_note(p, "%.*s", STR_ARG(body));
    Str out = http_file_format_response(a, S("GET"), S("u"), 200,
                                        S("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"),
                                        body, 0, false);
    usize blank = str_find(out, S("\n\n"));
    PROP_CHECK(blank != STR_NPOS);
    if (blank != STR_NPOS) {
        Str pretty = str_sub(out, blank + 2, out.len);
        JsonValue *x = json_parse(a, body, NULL), *y = json_parse(a, pretty, NULL);
        PROP_CHECK(x && y);
        if (x && y) PROP_CHECK_STR(http_compact(a, x), http_compact(a, y));
        // Every line but the first and the last is indented by two spaces a level.
        PROP_CHECK(str_find(pretty, S("\n\n")) == STR_NPOS);
    }
    array_free(&b);
    arena_free(a);
}

// --- the agent's project rules and its deletions and renames ------------------------------------

// What is sent of a rules file is its beginning, valid UTF-8 and within the limit, all of it
// when it fits, and it is read whenever the file is text.
PROP(rules_prop_text_is_a_capped_prefix_of_the_file, 80) {
    char root[] = "/tmp/wye-prop-rules-XXXXXX";
    if (!test_temp_dir(root)) {
        PROP_CHECK(false);
        return;
    }
    Arena *a = prop_arena(p);
    // A line repeated, from a few bytes to past the limit, maybe with a byte that is not text.
    Str line = prop_utf8(p, 60);
    u32 near = RULES_MAX / (u32)MAX(line.len, 1);
    u32 times = prop_chance(p, 50) ? prop_range_u32(p, 1, 4)
                                   : prop_range_u32(p, near > 2 ? near - 2 : 1, near + 3);
    ByteBuf b = {0};
    for (u32 i = 0; i < times; i++) array_append(&b, (const u8 *)line.ptr, line.len);
    if (prop_chance(p, 15)) array_push(&b, prop_chance(p, 50) ? 0 : 0xff);
    Str file = {(const char *)b.items, b.len};
    char path[128];
    snprintf(path, sizeof path, "%s/AGENTS.md", root);
    PROP_CHECK(os_write_file(path, file));
    prop_note(p, "%zu bytes, a line of %zu", file.len, line.len);
    prop_label(p, file.len > RULES_MAX ? "cut" : "whole");
    ProjectRules r;
    bool ok = rules_read(root, a, &r);
    bool text = utf8_valid(file) && !memchr(file.ptr ? file.ptr : "", 0, file.len);
    if (file.len <= RULES_MAX) PROP_CHECK_EQ(ok, text);
    if (ok) {
        PROP_CHECK_STR(str_from_cstr(r.name), S("AGENTS.md"));
        PROP_CHECK(r.text.len <= RULES_MAX);
        PROP_CHECK(utf8_valid(r.text));
        PROP_CHECK(str_starts_with(file, r.text));
        PROP_CHECK_EQ(r.cut, file.len > RULES_MAX);
        PROP_CHECK_EQ(r.size, file.len);
        if (!r.cut) PROP_CHECK_STR(r.text, file);
        // Cut at the end of a line when the part sent has one.
        if (r.cut && str_find_char(str_sub(file, 0, RULES_MAX), '\n') != STR_NPOS)
            PROP_CHECK(r.text.len && r.text.ptr[r.text.len - 1] == '\n');
    }
    array_free(&b);
    unlink(path);
    rmdir(root);
}

typedef struct MoveWorld {
    char root[64];
    Array(char *) proposed; // what reached the environment, absolute
} MoveWorld;

static const char *move_record(MoveWorld *w, const char *abs) {
    array_push(&w->proposed, strdup(abs));
    return NULL;
}
static const char *move_delete(void *user, const char *abs) {
    return move_record(user, abs);
}
static const char *move_rename(void *user, const char *from, const char *to) {
    move_record(user, from);
    return move_record(user, to);
}

// Whatever path a model names, a deletion or a rename reaches the editor only for a file of
// the project that is not ignored, and a new name only inside the project, never in .git, on
// no file that exists; plan mode lets nothing through.
PROP(tools_prop_deletes_and_renames_stay_in_the_project, 150) {
    MoveWorld w = {0};
    char outside[] = "/tmp/wye-prop-out-XXXXXX";
    snprintf(w.root, sizeof w.root, "/tmp/wye-prop-moves-XXXXXX");
    if (!test_temp_dir(w.root) || !test_temp_dir(outside)) {
        PROP_CHECK(false);
        return;
    }
    char real[PATH_MAX], path[600];
    PROP_CHECK(realpath(w.root, real) != NULL);
    snprintf(w.root, sizeof w.root, "%s", real);
    static const char *const files[] = {"a.txt", "sub/b.txt", ".gitignore", "ignored.txt"};
    snprintf(path, sizeof path, "%s/sub", w.root);
    os_make_dir(path);
    snprintf(path, sizeof path, "%s/.git", w.root);
    os_make_dir(path);
    for (usize i = 0; i < ARRAY_LEN(files); i++) {
        snprintf(path, sizeof path, "%s/%s", w.root, files[i]);
        os_write_file(path, i == 2 ? S("ignored.txt\n") : S("text\n"));
    }
    snprintf(path, sizeof path, "%s/link", w.root);
    PROP_CHECK_EQ(symlink(outside, path), 0);
    ProjectSnapshot *project = project_scan(w.root);
    ToolEnv env = {.root = w.root,
                   .project = project,
                   .user = &w,
                   .propose_delete = move_delete,
                   .propose_rename = move_rename,
                   .mode = (u8)(prop_chance(p, 15) ? TOOL_MODE_PLAN : TOOL_MODE_ASK)};
    // Paths made of parts that are fine, odd, or try to leave.
    static const char *const parts[] = {"a.txt", "sub",  "b.txt",       "new.txt", ".", "..",
                                        "link",  ".git", "ignored.txt", "",        "x", "/"};
    Arena *a = prop_arena(p);
    Str names[2] = {S(""), S("")};
    // Often a usable one, so that what goes through is looked at as well.
    static const char *const usable[2][4] = {
        {"a.txt", "sub/b.txt", "./sub//b.txt", ".gitignore"},
        {"new.txt", "sub/new.txt", "deep/er/n.txt", "./c.txt"}};
    for (int k = 0; k < 2; k++) {
        u32 n = 0;
        if (prop_chance(p, 60)) {
            names[k] = prop_one_of(p, usable[k], 4);
            continue;
        }
        if (prop_chance(p, 20)) names[k] = str_from_cstr(w.root);
        while (prop_more(p, &n, 3, 6))
            names[k] = str_fmt(a, "%.*s%s%s", STR_ARG(names[k]), names[k].len ? "/" : "",
                               prop_one_of(p, parts, ARRAY_LEN(parts)).ptr);
    }
    bool rename = prop_bool(p);
    JsonWriter jw;
    ByteBuf input = {0};
    jw = json_writer(&input);
    json_begin_object(&jw);
    json_key(&jw, "path");
    json_write_str(&jw, names[0]);
    if (rename) {
        json_key(&jw, "new_path");
        json_write_str(&jw, names[1]);
    }
    json_end_object(&jw);
    prop_note(p, "%s %.*s", rename ? "rename_file" : "delete_file", (int)input.len,
              (const char *)input.items);
    const JsonValue *v = json_parse(a, (Str){(const char *)input.items, input.len}, NULL);
    ToolRun *run = tool_start(&env, rename ? S("rename_file") : S("delete_file"), v);
    Str result;
    bool is_error;
    PROP_CHECK(tool_poll(run, &result, &is_error));
    PROP_CHECK_EQ(is_error, w.proposed.len == 0);
    prop_label(p, w.proposed.len ? "proposed" : "refused");
    if (env.mode == TOOL_MODE_PLAN) PROP_CHECK_EQ(w.proposed.len, 0);
    for (usize i = 0; i < w.proposed.len; i++) {
        const char *abs = w.proposed.items[i];
        Str rel = str_from_cstr(abs + strlen(w.root) + 1);
        PROP_CHECK(!strncmp(abs, w.root, strlen(w.root)) && abs[strlen(w.root)] == '/');
        PROP_CHECK(str_find(str_fmt(a, "%s/", abs), S("/.git/")) == STR_NPOS);
        PROP_CHECK(str_find(str_from_cstr(abs), S("/../")) == STR_NPOS);
        if (i == 0)
            PROP_CHECK(str_eq(rel, S("a.txt")) || str_eq(rel, S("sub/b.txt")) ||
                       str_eq(rel, S(".gitignore")));
        else
            PROP_CHECK(!os_file_info(abs).exists);
        // Every part of it that exists is a folder of the project, through no link out of it.
        char *up = str_cstr(a, str_from_cstr(abs)), resolved[PATH_MAX];
        for (char *slash; (slash = strrchr(up, '/')) && slash > up + strlen(w.root);) {
            *slash = 0;
            FileInfo info = os_file_info(up);
            PROP_CHECK(!info.exists || info.is_dir);
            if (info.exists && realpath(up, resolved))
                PROP_CHECK(!strncmp(resolved, w.root, strlen(w.root)) &&
                           (resolved[strlen(w.root)] == '/' || !resolved[strlen(w.root)]));
        }
    }
    tool_free(run);
    array_free(&input);
    for (usize i = 0; i < w.proposed.len; i++) free(w.proposed.items[i]);
    array_free(&w.proposed);
    project_snapshot_free(project);
    for (usize i = 0; i < ARRAY_LEN(files); i++) {
        snprintf(path, sizeof path, "%s/%s", w.root, files[i]);
        unlink(path);
    }
    snprintf(path, sizeof path, "%s/link", w.root);
    unlink(path);
    snprintf(path, sizeof path, "%s/sub", w.root);
    rmdir(path);
    snprintf(path, sizeof path, "%s/.git", w.root);
    rmdir(path);
    rmdir(w.root);
    rmdir(outside);
}

// Every target written back by remote_format is read back the same.
PROP(remote_prop_format_parses_back, 300) {
    static const char k_name[] = "abcdefghijklmnopqrstuvwxyz0123456789._-";
    RemoteTarget t = {0};
    t.kind = prop_bool(p) ? REMOTE_DOCKER : REMOTE_SSH;
    Str host = prop_from(p, S(k_name), 20);
    if (!prop_assume(p, host.len && host.ptr[0] != '-')) return;
    snprintf(t.host, sizeof t.host, "%.*s", STR_ARG(host));
    if (t.kind == REMOTE_SSH && prop_bool(p)) {
        Str user = prop_from(p, S(k_name), 10);
        if (user.len && user.ptr[0] != '-') snprintf(t.user, sizeof t.user, "%.*s", STR_ARG(user));
    }
    if (t.kind == REMOTE_SSH && prop_bool(p)) t.port = (u16)prop_range_u32(p, 1, 65535);
    static const char *const prefixes[] = {".", "/", "~", "~/"};
    u32 kind = prop_u32(p, t.kind == REMOTE_SSH ? 3 : 1);
    Str rest = prop_from(p, S("abc /._-'$"), 20);
    if (kind == 0)
        snprintf(t.path, sizeof t.path, ".");
    else if (kind == 1)
        snprintf(t.path, sizeof t.path, "/%.*s", STR_ARG(rest));
    else if (kind == 2)
        snprintf(t.path, sizeof t.path, "~");
    else
        snprintf(t.path, sizeof t.path, "%s%.*s", prefixes[3], STR_ARG(rest));
    char text[1400];
    remote_format(&t, text, sizeof text);
    prop_note(p, "%s", text);
    RemoteTarget back;
    const char *why;
    PROP_CHECK(remote_parse(str_from_cstr(text), &back, &why));
    PROP_CHECK_EQ(back.kind, t.kind);
    PROP_CHECK_STR(str_from_cstr(back.host), str_from_cstr(t.host));
    PROP_CHECK_STR(str_from_cstr(back.user), str_from_cstr(t.user));
    PROP_CHECK_EQ(back.port, t.port);
    PROP_CHECK_STR(str_from_cstr(back.path), str_from_cstr(t.path));
}

// The far side's shell gives back exactly what was quoted.
PROP(remote_prop_shell_quote_round_trips, 40) {
    Arena *a = prop_arena(p);
    Str s = prop_from(p, S("ab '\"$`\\!*?;&|<>(){}~#\t"), 24);
    if (!prop_assume(p, !str_starts_with(s, S("~")))) return;
    prop_note(p, "[%.*s]", STR_ARG(s));
    Str cmd = str_fmt(a, "printf %%s %.*s", STR_ARG(remote_shell_quote(a, s)));
    FILE *f = popen(str_cstr(a, cmd), "r");
    PROP_CHECK(f != NULL);
    if (!f) return;
    char out[256];
    usize n = fread(out, 1, sizeof out, f);
    pclose(f);
    PROP_CHECK_STR(((Str){out, n}), s);
}

// A change set against a model: the last value set for each cell, minus the cells set back to
// what was read. The UPDATEs name every changed row once, by its key as it was read.
static bool edit_original(void *user, u64 row, u32 col, Str *value) {
    UNUSED(user);
    if (col == 2 && row % 3 == 0) return false; // some NULLs
    static char text[4][8];
    snprintf(text[col % 4], sizeof text[0], "r%uc%u", (unsigned)row, (unsigned)col);
    *value = str_from_cstr(text[col % 4]);
    return true;
}

PROP(db_edit_prop_changes_follow_a_model, 300) {
    Arena *a = prop_arena(p);
    DbChangeSet cs = {0};
    // model[row][col]: 0 unchanged, 1 a value, 2 NULL
    u8 kind[6][3] = {{0}};
    char value[6][3][8];
    u32 count = 0;
    while (prop_more(p, &count, 12, 40)) {
        u32 row = prop_u32(p, 5), col = prop_u32(p, 2);
        // A NULL cell leaves it unset, and "the value read" of one is then the empty text.
        Str original = S("");
        bool original_null = !edit_original(NULL, row, col, &original);
        u32 what = prop_u32(p, 3);
        if (what == 3) {
            db_changes_revert(&cs, row, col);
            kind[row][col] = 0;
            continue;
        }
        bool null = what == 2;
        // Sometimes the value read: the change goes away.
        char v[8];
        if (what == 1)
            snprintf(v, sizeof v, "%.*s", STR_ARG(original));
        else
            snprintf(v, sizeof v, "v%u", prop_u32(p, 9));
        db_changes_set(&cs, row, col, str_from_cstr(v), null, original, original_null);
        bool same = null ? original_null : (!original_null && str_eq(str_from_cstr(v), original));
        kind[row][col] = same ? 0 : null ? 2 : 1;
        snprintf(value[row][col], sizeof value[0][0], "%s", v);
    }
    u32 rows = 0;
    for (u32 r = 0; r < 6; r++) {
        bool any = false;
        for (u32 c = 0; c < 3; c++) {
            const DbCellChange *ch = db_changes_get(&cs, r, c);
            PROP_CHECK_EQ(ch != NULL, kind[r][c] != 0);
            if (ch && kind[r][c] == 2) PROP_CHECK(ch->null);
            if (ch && kind[r][c] == 1)
                PROP_CHECK_STR(((Str){ch->value, ch->len}), str_from_cstr(value[r][c]));
            any |= kind[r][c] != 0;
        }
        rows += any;
    }
    PROP_CHECK_EQ(db_changes_rows(&cs), rows);
    Str names[3] = {S("id"), S("name"), S("note")};
    u32 key = 0;
    Str sql, error;
    DbTable table = {SQL_POSTGRES, S("public"), S("t"), names, 3, &key, 1};
    bool ok = db_changes_sql(a, &cs, &table, edit_original, NULL, &sql, &error);
    PROP_CHECK_EQ(ok, rows > 0);
    u32 updates = 0;
    for (usize i = 0; ok && i + 6 < sql.len; i++) updates += !memcmp(sql.ptr + i, "UPDATE ", 7);
    if (ok) PROP_CHECK_EQ(updates, rows);
    db_changes_clear(&cs);
}

// Rows added and deleted against a model: a count of rows added and a set of rows read marked
// deleted. Deleting a row added takes it away; deleting a row read twice marks it once.
PROP(db_edit_prop_rows_added_and_deleted_follow_a_model, 300) {
    DbChangeSet cs = {0};
    bool deleted[6] = {0};
    u32 added = 0, count = 0;
    while (prop_more(p, &count, 12, 40)) {
        u32 what = prop_u32(p, 3), row = prop_u32(p, 5);
        if (what == 0) {
            PROP_CHECK_EQ(db_changes_add_row(&cs), DB_ROW_ADDED | added);
            added++;
        } else if (what == 1) {
            db_changes_delete_row(&cs, row);
            deleted[row] = true;
        } else if (what == 2) {
            PROP_CHECK_EQ(db_changes_undelete(&cs, row), deleted[row]);
            deleted[row] = false;
        } else if (added) {
            db_changes_delete_row(&cs, DB_ROW_ADDED | (row % added));
            added--;
        }
    }
    PROP_CHECK_EQ(cs.added, added);
    u32 marked = 0;
    for (u32 r = 0; r < 6; r++) {
        PROP_CHECK_EQ(db_changes_is_deleted(&cs, r), deleted[r]);
        marked += deleted[r];
    }
    PROP_CHECK_EQ(cs.deleted.len, marked);
    PROP_CHECK_EQ(db_changes_any(&cs), added + marked > 0);
    db_changes_clear(&cs);
}

// What an export writes, an import reads back, cell for cell, NULL apart from the empty text.
PROP(db_import_prop_reads_what_export_writes, 200) {
    Arena *a = prop_arena(p);
    static const DbExportFormat k_out[3] = {DB_EXPORT_CSV, DB_EXPORT_TSV, DB_EXPORT_JSON};
    static const DbImportFormat k_in[3] = {DB_IMPORT_CSV, DB_IMPORT_TSV, DB_IMPORT_JSON};
    u32 f = prop_u32(p, 2), cols = prop_range_u32(p, 1, 3);
    PgColumn columns[3] = {{.name = S("a"), .type_oid = 25},
                           {.name = S("b"), .type_oid = 25},
                           {.name = S("c"), .type_oid = 25}};
    Str values[30];
    bool nulls[30];
    u32 rows = 0;
    ByteBuf out = {0};
    DbExport e = {.format = k_out[f], .cols = columns, .col_count = cols, .header = true};
    db_export_begin(&e, &out);
    while (prop_more(p, &rows, 4, 10)) {
        Str *row = values + (rows - 1) * cols;
        bool *row_nulls = nulls + (rows - 1) * cols;
        for (u32 c = 0; c < cols; c++) {
            row[c] = prop_utf8(p, 12);
            row_nulls[c] = prop_chance(p, 20);
        }
        db_export_row(&e, &out, row, row_nulls);
    }
    db_export_end(&e, &out);
    prop_note(p, "format %u: %.*s", f, (int)out.len, (const char *)out.items);
    DbImportData d;
    Str error = {0};
    DbImportOptions o = {.format = k_in[f], .header = true, .empty_null = true};
    bool ok = db_import_read(a, (Str){(const char *)out.items, out.len}, &o, &d, &error);
    prop_note(p, "error: %.*s", STR_ARG(error));
    PROP_CHECK(ok);
    if (ok && d.rows == rows && d.cols == cols) {
        for (u32 i = 0; i < rows * cols; i++) {
            PROP_CHECK_EQ(d.nulls[i], nulls[i]);
            if (!nulls[i] && !d.nulls[i]) PROP_CHECK_STR(d.cells[i], values[i]);
        }
    } else if (ok) {
        PROP_CHECK_EQ(d.rows, rows);
        // JSON names its columns in its objects: an empty array has none.
        PROP_CHECK_EQ(d.cols, k_in[f] == DB_IMPORT_JSON && !rows ? 0 : cols);
    }
    array_free(&out);
}

// --- terminal -------------------------------------------------------------------------------

static Str term_all_text(const Term *t, Arena *arena) {
    ByteBuf b = {0};
    term_copy_text(t, -(i32)term_scrollback_count(t), 0, (i32)term_rows(t) - 1, term_cols(t) - 1,
                   &b);
    while (b.len && b.items[b.len - 1] == '\n') b.len--;
    Str s = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return s;
}

// Lines written at one width and read at others are the same lines, and the cursor stays at the
// end of the last one: typing goes on there.
PROP(term_prop_reflow_keeps_the_text, 300) {
    static const char *const k_bits[] = {"a", "b", " ", "\xe4\xb8\xad", "\xc3\xa9", "-"};
    Arena *arena = prop_arena(p);
    ByteBuf fed = {0}, want = {0};
    u32 lines = 0;
    while (prop_more(p, &lines, 4, 10)) {
        if (lines > 1) {
            array_append(&fed, (const u8 *)"\r\n", 2);
            array_push(&want, '\n');
        }
        u32 bits = 0, start = (u32)want.len;
        while (prop_more(p, &bits, 8, 30)) {
            Str bit = str_from_cstr(k_bits[prop_pick(p, ARRAY_LEN(k_bits))]);
            array_append(&fed, (const u8 *)bit.ptr, bit.len);
            array_append(&want, (const u8 *)bit.ptr, bit.len);
        }
        // Blanks at the end of a line are not kept by a terminal.
        while (want.len > start && want.items[want.len - 1] == ' ') want.len--, fed.len--;
    }
    array_append(&want, (const u8 *)"X", 1);
    u32 cols = prop_range_u32(p, 2, 12), rows = prop_range_u32(p, 1, 6);
    Term *t = term_new(cols, rows, 1000, (TermCallbacks){0});
    term_feed(t, fed.items, fed.len);
    u32 resizes = 0;
    while (prop_more(p, &resizes, 2, 4)) {
        u32 c = prop_range_u32(p, 2, 30), r = prop_range_u32(p, 1, 6);
        prop_note(p, "resize to %ux%u", c, r);
        term_resize(t, c, r);
    }
    term_feed(t, (const u8 *)"X", 1);
    Str expect = {(const char *)want.items, want.len};
    prop_note(p, "written at %ux%u: \"%.*s\"", cols, rows, (int)fed.len, (const char *)fed.items);
    Str got = term_all_text(t, arena);
    PROP_CHECK_STR(got, expect);
    term_free(t);
    array_free(&fed);
    array_free(&want);
}

// A picture of up to three colors written as sixels, bands and colors in any order, plain or
// with repeats, reads back pixel for pixel; pixels no sixel sets stay clear.
PROP(sixel_prop_written_picture_reads_back, 300) {
    Arena *arena = prop_arena(p);
    u32 w = prop_range_u32(p, 1, 24), h = prop_range_u32(p, 1, 18);
    u8 *model = arena_alloc_n(arena, u8, (usize)w * h); // 0 clear, else the register
    for (usize i = 0; i < (usize)w * h; i++) model[i] = (u8)prop_u32(p, 3);
    u32 pct[4][3];
    Str out = str_fmt(arena, "\"1;1;%u;%u", w, h);
    for (u32 reg = 1; reg <= 3; reg++) {
        for (u32 k = 0; k < 3; k++) pct[reg][k] = prop_u32(p, 100);
        out = str_fmt(arena, "%.*s#%u;2;%u;%u;%u", STR_ARG(out), reg, pct[reg][0], pct[reg][1],
                      pct[reg][2]);
    }
    bool repeats = prop_bool(p);
    for (u32 band = 0; band * 6 < h; band++) {
        if (band) out = str_fmt(arena, "%.*s-", STR_ARG(out));
        u32 first = prop_u32(p, 2); // which color of the band goes first
        for (u32 n = 0; n < 3; n++) {
            u32 reg = 1 + (first + n) % 3;
            out = str_fmt(arena, "%.*s%s#%u", STR_ARG(out), n ? "$" : "", reg);
            for (u32 x = 0; x < w;) {
                u32 bits = 0;
                for (u32 k = 0; k < 6 && band * 6 + k < h; k++)
                    bits |= (u32)(model[(band * 6 + k) * w + x] == reg) << k;
                u32 run = 1;
                while (repeats && x + run < w) {
                    u32 next = 0;
                    for (u32 k = 0; k < 6 && band * 6 + k < h; k++)
                        next |= (u32)(model[(band * 6 + k) * w + x + run] == reg) << k;
                    if (next != bits) break;
                    run++;
                }
                out = run > 1 ? str_fmt(arena, "%.*s!%u%c", STR_ARG(out), run, '?' + bits)
                              : str_fmt(arena, "%.*s%c", STR_ARG(out), '?' + bits);
                x += run;
            }
        }
    }
    prop_note(p, "%ux%u: %.*s", w, h, STR_ARG(out));
    u32 gw = 0, gh = 0;
    u8 *rgba = sixel_decode(out, true, &gw, &gh);
    PROP_CHECK(rgba != NULL);
    PROP_CHECK_EQ(gw, w);
    PROP_CHECK_EQ(gh, h);
    for (usize i = 0; rgba && gw == w && gh == h && i < (usize)w * h; i++) {
        u8 want[4] = {0, 0, 0, 0};
        if (model[i]) {
            for (u32 k = 0; k < 3; k++) want[k] = (u8)((pct[model[i]][k] * 255 + 50) / 100);
            want[3] = 255;
        }
        if (memcmp(rgba + i * 4, want, 4)) {
            prop_note(p, "pixel %u,%u", (u32)(i % w), (u32)(i / w));
            PROP_CHECK(false);
            break;
        }
    }
    free(rgba);
}

// An opaque picture sent with the kitty protocol, its data cut in chunks anywhere on a base64
// boundary, is the picture the terminal then holds, over as many cells as were asked for.
PROP(term_prop_kitty_picture_arrives_whole, 200) {
    Arena *arena = prop_arena(p);
    u32 w = prop_range_u32(p, 1, 12), h = prop_range_u32(p, 1, 12);
    usize n = (usize)w * h * 4;
    u8 *px = arena_alloc_n(arena, u8, n);
    for (usize i = 0; i < n; i++) px[i] = (i % 4 == 3) ? 255 : (u8)prop_u32(p, 255);
    Str data = base64_encode(arena, (Str){(const char *)px, n});
    u32 cols = prop_range_u32(p, 1, 5), rows = prop_range_u32(p, 1, 4);
    Term *t = term_new(20, 8, 100, (TermCallbacks){0});
    usize at = 0;
    bool first = true;
    while (at < data.len) {
        usize len = 4 * (1 + prop_u32(p, (u32)((data.len - at) / 4 - 1)));
        bool more = at + len < data.len;
        Str seq = first ? str_fmt(arena, "\x1b_Ga=T,f=32,s=%u,v=%u,c=%u,r=%u,q=2,m=%d;%.*s\x1b\\",
                                  w, h, cols, rows, more, (int)len, data.ptr + at)
                        : str_fmt(arena, "\x1b_Gm=%d;%.*s\x1b\\", more, (int)len, data.ptr + at);
        term_feed(t, (const u8 *)seq.ptr, seq.len);
        at += len;
        first = false;
    }
    TermImage im = {0};
    u16 id = term_row(t, 0)[0].image;
    PROP_CHECK(id != 0 && term_image(t, id, &im));
    PROP_CHECK_EQ(im.width, w);
    PROP_CHECK_EQ(im.height, h);
    PROP_CHECK(im.cols == (f32)cols && im.rows == (f32)rows);
    PROP_CHECK(im.rgba && im.width == w && im.height == h && !memcmp(im.rgba, px, n));
    PROP_CHECK_EQ(term_row(t, (i32)rows - 1)[cols - 1].image, id);
    if (cols < 20) PROP_CHECK_EQ(term_row(t, 0)[cols].image, 0);
    term_free(t);
}

// --- debugger -------------------------------------------------------------------------------

static int dap_prop_by_row(const void *a, const void *b) {
    u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return x < y ? -1 : x > y;
}

// Breakpoints toggled and given settings in any order, with no program running, are where a
// plain map of rows says, each with the settings it was last given.
PROP(dap_prop_breakpoints_follow_a_map, 300) {
    static const char *const k_texts[] = {"", "i == 2", "3", ">= 4", "total is {total}"};
    Arena *arena = prop_arena(p);
    DapSession *s = dap_new((DapHost){0});
    enum { ROWS = 12 };
    bool on[ROWS] = {0};
    u32 cond[ROWS] = {0}, hit[ROWS] = {0}, log[ROWS] = {0};
    u32 steps = 0;
    while (prop_more(p, &steps, 10, 40)) {
        u32 row = prop_u32(p, ROWS - 1);
        if (prop_bool(p)) {
            prop_note(p, "toggle %u", row);
            dap_break_toggle(s, "/a.c", row);
            on[row] = !on[row];
            cond[row] = hit[row] = log[row] = 0;
        } else {
            u32 c = prop_u32(p, 4), h = prop_u32(p, 4), l = prop_u32(p, 4);
            prop_note(p, "set %u: %u %u %u", row, c, h, l);
            DapBreakSettings set = {str_from_cstr(k_texts[c]), str_from_cstr(k_texts[h]),
                                    str_from_cstr(k_texts[l])};
            PROP_CHECK(dap_break_set(s, "/a.c", row, &set));
            on[row] = true;
            cond[row] = c, hit[row] = h, log[row] = l;
        }
    }
    u32 *rows = NULL;
    u32 n = dap_break_rows(s, "/a.c", arena, &rows);
    if (n) qsort(rows, n, sizeof *rows, dap_prop_by_row);
    u32 k = 0;
    for (u32 row = 0; row < ROWS; row++) {
        PROP_CHECK_EQ(dap_break_at(s, "/a.c", row), on[row]);
        DapBreakSettings got;
        PROP_CHECK_EQ(dap_break_settings(s, "/a.c", row, &got), on[row]);
        if (!on[row]) continue;
        PROP_CHECK(k < n && rows[k] == row);
        k++;
        PROP_CHECK_STR(got.condition, str_from_cstr(k_texts[cond[row]]));
        PROP_CHECK_STR(got.hit, str_from_cstr(k_texts[hit[row]]));
        PROP_CHECK_STR(got.log, str_from_cstr(k_texts[log[row]]));
    }
    PROP_CHECK_EQ(k, n);
    dap_free(s);
}

// --- test results ---------------------------------------------------------------------------

static void xml_escaped(ByteBuf *out, Str s) {
    for (usize i = 0; i < s.len; i++) {
        switch (s.ptr[i]) {
        case '<':
            array_append(out, (const u8 *)"&lt;", 4);
            break;
        case '>':
            array_append(out, (const u8 *)"&gt;", 4);
            break;
        case '&':
            array_append(out, (const u8 *)"&amp;", 5);
            break;
        case '"':
            array_append(out, (const u8 *)"&quot;", 6);
            break;
        case '\'':
            array_append(out, (const u8 *)"&#39;", 5);
            break;
        default:
            array_push(out, (u8)s.ptr[i]);
        }
    }
}

// Results written as JUnit XML, the way any runner would, read back the same.
PROP(testresults_prop_junit_written_reads_back, 300) {
    Arena *arena = prop_arena(p);
    ByteBuf xml = {0};
    array_append(&xml, (const u8 *)"<?xml version=\"1.0\"?><testsuites><testsuite name=\"s\">", 54);
    Array(TestResult) want = {0};
    u32 n = 0;
    while (prop_more(p, &n, 4, 12)) {
        TestResult r = {.status = (TestStatus)prop_pick(p, 3), .seconds = -1};
        r.name = str_trim(prop_utf8(p, 20));
        r.suite = str_trim(prop_ascii(p, 12));
        // Line breaks inside an attribute are turned into spaces by XML readers; keep to one line.
        r.message = r.status == TEST_PASSED ? S("") : str_trim(prop_from(p, S("ab <>&\"'x"), 30));
        array_append(&xml, (const u8 *)"<testcase name=\"", 16);
        xml_escaped(&xml, r.name);
        array_append(&xml, (const u8 *)"\" classname=\"", 13);
        xml_escaped(&xml, r.suite);
        array_append(&xml, (const u8 *)"\">", 2);
        if (r.status != TEST_PASSED) {
            bool as_text = prop_bool(p);
            const char *tag = r.status == TEST_FAILED ? "failure" : "skipped";
            Str open = str_fmt(arena, "<%s%s", tag, as_text ? ">" : " message=\"");
            array_append(&xml, (const u8 *)open.ptr, open.len);
            xml_escaped(&xml, r.message);
            Str close = str_fmt(arena, as_text ? "</%s>" : "\"/>", tag);
            array_append(&xml, (const u8 *)close.ptr, close.len);
        }
        array_append(&xml, (const u8 *)"</testcase>", 11);
        array_push(&want, r);
    }
    array_append(&xml, (const u8 *)"</testsuite></testsuites>", 25);
    Str doc = {(const char *)xml.items, xml.len};
    prop_note(p, "%.*s", STR_ARG(doc));
    TestResults got = {0};
    PROP_CHECK(test_results_junit(doc, arena, &got));
    PROP_CHECK_EQ(got.len, want.len);
    for (usize i = 0; i < got.len && i < want.len; i++) {
        PROP_CHECK_STR(got.items[i].name, want.items[i].name);
        PROP_CHECK_STR(got.items[i].suite, want.items[i].suite);
        PROP_CHECK_EQ(got.items[i].status, want.items[i].status);
        PROP_CHECK_STR(got.items[i].message, want.items[i].message);
    }
    array_free(&got);
    array_free(&want);
    array_free(&xml);
}

// Results written as Jest's JSON report read back the same, whatever the titles hold.
PROP(testresults_prop_jest_written_reads_back, 300) {
    Arena *arena = prop_arena(p);
    ByteBuf json = {0};
    JsonWriter w = json_writer(&json);
    json_begin_object(&w);
    json_key(&w, "testResults");
    json_begin_array(&w);
    json_begin_object(&w);
    json_key(&w, "name");
    json_write_str(&w, S("/p/a.test.js"));
    json_key(&w, "assertionResults");
    json_begin_array(&w);
    static const char *const k_status[3] = {"passed", "failed", "skipped"};
    Array(TestResult) want = {0};
    u32 n = 0;
    while (prop_more(p, &n, 4, 12)) {
        TestResult r = {.status = (TestStatus)prop_pick(p, 3), .seconds = -1};
        r.name = str_trim(prop_utf8(p, 20));
        r.suite = str_trim(prop_utf8(p, 12));
        r.message = r.status == TEST_FAILED ? str_trim(prop_from(p, S("ab \n\"\\x"), 30)) : S("");
        json_begin_object(&w);
        json_key(&w, "ancestorTitles");
        json_begin_array(&w);
        if (prop_bool(p)) json_write_str(&w, S("outer"));
        json_write_str(&w, r.suite);
        json_end_array(&w);
        json_key(&w, "title");
        json_write_str(&w, r.name);
        json_key(&w, "status");
        json_write_str(&w, str_from_cstr(k_status[r.status]));
        json_key(&w, "failureMessages");
        json_begin_array(&w);
        if (r.message.len) json_write_str(&w, r.message);
        json_end_array(&w);
        json_end_object(&w);
        array_push(&want, r);
    }
    json_end_array(&w);
    json_end_object(&w);
    json_end_array(&w);
    json_end_object(&w);
    Str doc = {(const char *)json.items, json.len};
    prop_note(p, "%.*s", STR_ARG(doc));
    TestResults got = {0};
    PROP_CHECK(test_results_jest(doc, arena, &got));
    PROP_CHECK_EQ(got.len, want.len);
    for (usize i = 0; i < got.len && i < want.len; i++) {
        PROP_CHECK_STR(got.items[i].name, want.items[i].name);
        PROP_CHECK_STR(got.items[i].suite, want.items[i].suite);
        PROP_CHECK_EQ(got.items[i].status, want.items[i].status);
        PROP_CHECK_STR(got.items[i].message, want.items[i].message);
        // Every test is matched by its own title, as its ▶ names it.
        if (want.items[i].name.len)
            PROP_CHECK(test_result_is_exactly(&got.items[i], want.items[i].name, S("")));
    }
    array_free(&got);
    array_free(&want);
    array_free(&json);
}

// --- Spell checking ---------------------------------------------------------------------------

static Str prop_word(Prop *p, Arena *a) {
    Str tail = prop_from(p, S("abcdefghijklmnopqrstuvwxyz"), 7);
    Str head = prop_from(p, S("bcdfghjklmnpqrstvwxz"), 1);
    return str_fmt(a, "%.*sq%.*sx", STR_ARG(head), STR_ARG(tail)); // never a common word
}

// Every word added is known, whatever its case; a word made of other letters is not.
PROP(spell_prop_added_words_are_known, 200) {
    Arena *a = prop_arena(p);
    SpellDict *d = spell_new();
    Str words[12];
    u32 n = 0;
    while (prop_more(p, &n, 6, ARRAY_LEN(words))) words[n - 1] = prop_word(p, a);
    Str list = S("");
    for (u32 i = 0; i < n; i++)
        list =
            str_fmt(a, "%.*s%.*s%s\n", STR_ARG(list), STR_ARG(words[i]), prop_bool(p) ? "/XY" : "");
    spell_add_list(d, list);
    for (u32 i = 0; i < n; i++) {
        PROP_CHECK(spell_known(d, words[i]));
        Str upper = str_dup(a, words[i]);
        for (usize k = 0; k < upper.len; k++) ((char *)upper.ptr)[k] = (char)(upper.ptr[k] - 32);
        PROP_CHECK(spell_known(d, upper));
    }
    PROP_CHECK(!spell_known(d, S("zzzqqqzzz")));
    spell_free(d);
}

// The words of any text are inside it, in order, apart, and at least three letters long.
PROP(spell_prop_words_inside_the_text, 300) {
    Str text = prop_utf8(p, 120);
    bool names = prop_bool(p);
    SpellWord w[64];
    u32 n = spell_words(text, names, w, 64);
    for (u32 i = 0; i < n; i++) {
        PROP_CHECK(w[i].start < w[i].end && w[i].end <= text.len);
        PROP_CHECK(i == 0 || w[i - 1].end <= w[i].start);
        PROP_CHECK(w[i].end - w[i].start >= 3);
        PROP_CHECK(utf8_valid(str_sub(text, w[i].start, w[i].end)));
    }
}

// A known word with one typo in it (a letter added, removed, changed, two swapped) has the
// word among its suggestions.
PROP(spell_prop_one_typo_is_suggested, 300) {
    Arena *a = prop_arena(p);
    SpellDict *d = spell_new();
    Str words[10];
    u32 n = 0;
    while (prop_more(p, &n, 5, ARRAY_LEN(words))) {
        words[n - 1] = prop_word(p, a);
        spell_add_word(d, words[n - 1]);
    }
    if (!n) {
        spell_free(d);
        return;
    }
    Str right = words[prop_u32(p, n - 1)];
    char typo[80];
    usize len = right.len;
    memcpy(typo, right.ptr, len);
    u32 at = prop_u32(p, (u32)len - 1), kind = prop_u32(p, 3);
    if (kind == 0) { // a letter added
        memmove(typo + at + 1, typo + at, len - at);
        typo[at] = 'k';
        len++;
    } else if (kind == 1) { // removed
        memmove(typo + at, typo + at + 1, len - at - 1);
        len--;
    } else if (kind == 2) { // changed
        typo[at] = typo[at] == 'e' ? 'o' : 'e';
    } else if (at + 1 < len) { // two swapped
        char c = typo[at];
        typo[at] = typo[at + 1];
        typo[at + 1] = c;
    }
    Str wrong = str_dup(a, (Str){typo, len});
    prop_note(p, "%.*s written %.*s", STR_ARG(right), STR_ARG(wrong));
    if (!spell_known(d, wrong)) {
        Str s[64];
        u32 m = spell_suggest(d, wrong, a, s, 64);
        bool found = false;
        for (u32 i = 0; i < m; i++) found |= str_eq(s[i], right);
        PROP_CHECK(found);
    }
    spell_free(d);
}

// Agreement with a plain expansion of the rules: every form the .aff makes from a stem is
// known, in any case, after an elision too; the forms of flags the stem lacks are not.
PROP(spell_prop_affix_forms_are_known, 200) {
    Arena *a = prop_arena(p);
    SpellDict *d = spell_new();
    spell_set_english_endings(d, false);
    // Stems end in x (prop_word): A replaces it, B never applies, C is a prefix, D one without
    // cross products.
    Str aff = S("SFX A Y 1\nSFX A x yz x\nSFX B Y 1\nSFX B 0 ka [^x]\nPFX C Y 1\nPFX C 0 zo .\n"
                "SFX D N 1\nSFX D 0 vu .\n");
    Str stems[8];
    u32 flags[8], n = 0;
    Str dic = S("8\n");
    while (prop_more(p, &n, 4, ARRAY_LEN(stems))) {
        // A first letter of its own: a stem listed twice would have the flags of both.
        Str word = prop_word(p, a);
        stems[n - 1] = str_fmt(a, "%c%.*s", "bcdfghjk"[n - 1], STR_ARG(word));
        flags[n - 1] = prop_u32(p, 15);
        Str f = S("");
        for (u32 k = 0; k < 4; k++)
            if (flags[n - 1] & 1u << k) f = str_fmt(a, "%.*s%c", STR_ARG(f), 'A' + k);
        dic = str_fmt(a, "%.*s%.*s%s%.*s\n", STR_ARG(dic), STR_ARG(stems[n - 1]), f.len ? "/" : "",
                      STR_ARG(f));
    }
    prop_note(p, "%.*s", STR_ARG(dic));
    spell_add_hunspell(d, dic, aff);
    for (u32 i = 0; i < n; i++) {
        Str s = stems[i], cut = str_sub(s, 0, s.len - 1);
        bool fa = flags[i] & 1, fc = flags[i] & 4, fd = flags[i] & 8;
        Str a_form = str_fmt(a, "%.*syz", STR_ARG(cut));
        Str c_form = str_fmt(a, "zo%.*s", STR_ARG(s));
        Str ac_form = str_fmt(a, "zo%.*syz", STR_ARG(cut));
        Str d_form = str_fmt(a, "%.*svu", STR_ARG(s));
        Str cd_form = str_fmt(a, "zo%.*svu", STR_ARG(s));
        PROP_CHECK(spell_known(d, s));
        PROP_CHECK_EQ(spell_known(d, a_form), fa);
        PROP_CHECK(!spell_known(d, str_fmt(a, "%.*ska", STR_ARG(s))));
        PROP_CHECK_EQ(spell_known(d, c_form), fc);
        PROP_CHECK_EQ(spell_known(d, ac_form), fa && fc);
        PROP_CHECK_EQ(spell_known(d, d_form), fd);
        PROP_CHECK(!spell_known(d, cd_form));
        Str upper = str_dup(a, a_form);
        for (usize k = 0; k < upper.len; k++) ((char *)upper.ptr)[k] = (char)(upper.ptr[k] - 32);
        PROP_CHECK_EQ(spell_known(d, upper), fa);
        PROP_CHECK_EQ(spell_known(d, str_fmt(a, "dell'%.*s", STR_ARG(a_form))), fa);
    }
    spell_free(d);
}

// A word of accented, Greek or Cyrillic letters is known in capitals, and its capitalised
// misspelling is corrected in capitals.
PROP(spell_prop_case_of_every_script, 200) {
    static const char *const k_letters[] = {"a", "e", "r", "à", "è", "é", "ò", "ù", "ç", "ñ",
                                            "ö", "α", "β", "γ", "σ", "б", "в", "ж", "я"};
    Arena *a = prop_arena(p);
    SpellDict *d = spell_new();
    Str word = S("qq"); // never a built-in word
    u32 n = 0;
    while (prop_more(p, &n, 6, 12))
        word = str_fmt(a, "%.*s%s", STR_ARG(word), k_letters[prop_pick(p, ARRAY_LEN(k_letters))]);
    prop_note(p, "%.*s", STR_ARG(word));
    spell_add_word(d, word);
    char upper[256], first[256];
    usize un = 0, fn = 0;
    for (usize i = 0; i < word.len;) {
        u32 cp;
        i += utf8_decode((const u8 *)word.ptr + i, word.len - i, &cp, NULL);
        un += utf8_encode(unicode_to_upper(cp), (u8 *)upper + un);
        fn += utf8_encode(fn ? cp : unicode_to_upper(cp), (u8 *)first + fn);
    }
    Str up = {upper, un}, cap = {first, fn};
    PROP_CHECK(spell_known(d, up));
    PROP_CHECK(spell_known(d, cap));
    // "QQ...X": one letter added, in capitals; corrected back to the word in capitals.
    Str typo = str_fmt(a, "%.*sX", STR_ARG(up));
    Str s[8];
    u32 m = spell_suggest(d, typo, a, s, 8);
    bool found = false;
    for (u32 i = 0; i < m; i++) found |= str_eq(s[i], up);
    PROP_CHECK(found);
    spell_free(d);
}

// The date and time variables agree with the C library's calendar, before 1970 too.
PROP(snippet_prop_dates_agree_with_gmtime, 300) {
    static const char *const months[] = {"January",   "February", "March",    "April",
                                         "May",       "June",     "July",     "August",
                                         "September", "October",  "November", "December"};
    static const char *const days[] = {"Sunday",   "Monday", "Tuesday", "Wednesday",
                                       "Thursday", "Friday", "Saturday"};
    Arena *a = prop_arena(p);
    SnippetContext c = {0};
    c.time = prop_i64(p, -100000000000ll, 100000000000ll);
    c.utc_offset = (i32)prop_i64(p, -14 * 3600, 14 * 3600);
    prop_note(p, "time %lld offset %d", (long long)c.time, c.utc_offset);
    time_t local = (time_t)(c.time + c.utc_offset);
    struct tm tm;
    if (!gmtime_r(&local, &tm)) return;
    Str want =
        str_fmt(a, "%lld-%02d-%02d %02d:%02d:%02d %s %s %02lld", (long long)tm.tm_year + 1900,
                tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, days[tm.tm_wday],
                months[tm.tm_mon], (((long long)tm.tm_year + 1900) % 100 + 100) % 100);
    Str source = S("$CURRENT_YEAR-$CURRENT_MONTH-$CURRENT_DATE $CURRENT_HOUR:$CURRENT_MINUTE:"
                   "$CURRENT_SECOND $CURRENT_DAY_NAME $CURRENT_MONTH_NAME $CURRENT_YEAR_SHORT");
    Str got = snippet_parse(a, source, S(""), S("\t"), &c).text;
    PROP_CHECK_STR(got, want);
}

// A snippet transformation that writes back each whole match leaves the text as it was, for any
// pattern, and replacing a letter everywhere agrees with a plain byte loop.
PROP(snippet_prop_transform_agrees_with_a_model, 300) {
    static const char *const patterns[] = {"a",    "a*",      "b+", "(a|b)", ".",   "x?", "[ab]+",
                                           "\\w*", "(a)(b)?", "^",  "$",     "\\s", "b$"};
    Arena *a = prop_arena(p);
    Str text = prop_from(p, S("abAB x\n"), 30);
    Str pattern = prop_one_of(p, patterns, ARRAY_LEN(patterns));
    prop_note(p, "text \"%.*s\" pattern \"%.*s\"", STR_ARG(text), STR_ARG(pattern));
    PROP_CHECK_STR(snippet_transform(a, text, pattern, S("$0"), S("g")), text);
    PROP_CHECK_STR(snippet_transform(a, text, pattern, S("${0}"), S("gi")), text);
    char *want = arena_push(a, text.len + 1, 1);
    for (usize i = 0; i < text.len; i++) want[i] = text.ptr[i] == 'a' ? 'b' : text.ptr[i];
    PROP_CHECK_STR(snippet_transform(a, text, S("a"), S("b"), S("g")), ((Str){want, text.len}));
}

// --- User snippets ----------------------------------------------------------------------------

typedef struct GenSnippet {
    Str name, body, description, scope;
    Str prefixes[4];
    u32 prefix_count;
} GenSnippet;

static Str prop_snippet_text(Prop *p) {
    return prop_chance(p, 70) ? prop_from(p, S("ab$1{}:\\\" \t\n"), 12) : prop_utf8(p, 12);
}

// A file written with any mix of strings and arrays (and a comment, in a .code-snippets layout)
// reads back as the snippets written, those without a prefix left out.
PROP(user_snippets_prop_written_file_reads_back, 300) {
    Arena *a = prop_arena(p);
    GenSnippet want[6];
    u32 n = 0;
    while (prop_more(p, &n, 3, ARRAY_LEN(want))) {
        GenSnippet *g = &want[n - 1];
        Str name = prop_from(p, S("ab \"\\x"), 6);
        *g = (GenSnippet){.name = str_fmt(a, "s%u%.*s", n, STR_ARG(name))};
        while (prop_more(p, &g->prefix_count, 2, ARRAY_LEN(g->prefixes)))
            g->prefixes[g->prefix_count - 1] = prop_from(p, S("ab#.Z"), 4);
        g->body = prop_snippet_text(p);
        if (prop_bool(p)) g->description = prop_utf8(p, 10);
        if (prop_bool(p)) g->scope = prop_one_of(p, (const char *const[]){"c", "c,cpp", " go "}, 3);
    }
    ByteBuf out = {0};
    JsonWriter w = prop_bool(p) ? json_writer_pretty(&out, 4) : json_writer(&out);
    json_begin_object(&w);
    bool lines[6] = {0};
    for (u32 i = 0; i < n; i++) {
        const GenSnippet *g = &want[i];
        json_key(&w, str_cstr(a, g->name));
        json_begin_object(&w);
        json_key(&w, "prefix");
        if (g->prefix_count == 1 && prop_bool(p)) {
            json_write_str(&w, g->prefixes[0]);
        } else {
            json_begin_array(&w);
            for (u32 k = 0; k < g->prefix_count; k++) json_write_str(&w, g->prefixes[k]);
            json_end_array(&w);
        }
        json_key(&w, "body");
        lines[i] = prop_bool(p);
        if (lines[i]) {
            json_begin_array(&w);
            Str rest = g->body;
            for (;;) {
                usize nl = str_find_char(rest, '\n');
                json_write_str(&w, str_sub(rest, 0, nl == STR_NPOS ? rest.len : nl));
                if (nl == STR_NPOS) break;
                rest = str_sub(rest, nl + 1, rest.len);
            }
            json_end_array(&w);
        } else {
            json_write_str(&w, g->body);
        }
        if (g->description.len) {
            json_key(&w, "description");
            json_write_str(&w, g->description);
        }
        if (g->scope.len) {
            json_key(&w, "scope");
            json_write_str(&w, g->scope);
        }
        json_end_object(&w);
    }
    json_end_object(&w);
    Str file = str_fmt(a, "// mine\n%.*s", (int)out.len, (const char *)out.items);
    UserSnippets set = {0};
    PROP_CHECK(user_snippets_parse(&set, file, S(""), NULL));
    u32 at = 0;
    for (u32 i = 0; i < n; i++) {
        const GenSnippet *g = &want[i];
        u32 kept = 0;
        for (u32 k = 0; k < g->prefix_count; k++) kept += g->prefixes[k].len > 0;
        if (!kept) continue;
        PROP_CHECK(at < set.items.len);
        if (at >= set.items.len) break;
        const UserSnippet *s = &set.items.items[at++];
        PROP_CHECK_STR(s->name, g->name);
        PROP_CHECK_STR(s->body, g->body);
        PROP_CHECK_STR(s->description, g->description);
        PROP_CHECK_STR(s->scope, g->scope);
        PROP_CHECK_EQ(s->prefix_count, kept);
        for (u32 k = 0, j = 0; k < g->prefix_count && j < s->prefix_count; k++)
            if (g->prefixes[k].len) PROP_CHECK_STR(s->prefixes[j++], g->prefixes[k]);
    }
    PROP_CHECK_EQ(at, set.items.len);
    user_snippets_free(&set);
    array_free(&out);
}

// Matching agrees with a plain model: the longest end of the text before the cursor, at least
// the word typed, that begins the prefix, letter case aside; everything on a fresh line.
PROP(user_snippets_prop_match_agrees_with_a_model, 400) {
    Arena *a = prop_arena(p);
    Str file = S("{");
    u32 n = 0;
    while (prop_more(p, &n, 4, 8)) {
        Str prefix = prop_from(p, S("aB#."), 5);
        file = str_fmt(a, "%.*s%s\"s%u\": {\"prefix\": \"%.*s\", \"body\": \"\"}", STR_ARG(file),
                       n > 1 ? "," : "", n, STR_ARG(prefix));
    }
    file = str_concat(a, file, S("}"));
    UserSnippets set = {0};
    PROP_CHECK(user_snippets_parse(&set, file, S(""), NULL));
    Str before = prop_from(p, S("abAB#. "), 8);
    u32 word = 0;
    while (word < before.len && (before.ptr[before.len - word - 1] | 32) >= 'a' &&
           (before.ptr[before.len - word - 1] | 32) <= 'b')
        word++;
    prop_note(p, "before \"%.*s\", word %u", STR_ARG(before), word);
    UserSnippetMatch m[8];
    u32 got = user_snippets_match(&set, S("c"), before, word, m, 8), want = 0;
    bool fresh = !word && (!before.len || before.ptr[before.len - 1] == ' ');
    for (usize i = 0; i < set.items.len; i++) {
        Str pre = set.items.items[i].prefixes[0];
        u32 take = 0;
        for (u32 len = MAX(word, 1); len <= MIN(before.len, pre.len); len++) {
            bool same = true;
            for (u32 k = 0; k < len; k++)
                same &= (before.ptr[before.len - len + k] | 32) == (pre.ptr[k] | 32) ||
                        before.ptr[before.len - len + k] == pre.ptr[k];
            if (same) take = len;
        }
        if (!take && !fresh) continue;
        PROP_CHECK(want < got);
        if (want < got) {
            PROP_CHECK_STR(m[want].prefix, pre);
            PROP_CHECK_EQ(m[want].replace, take);
        }
        want++;
    }
    prop_label(p, want ? "some match" : "no match");
    PROP_CHECK_EQ(got, want);
    user_snippets_free(&set);
}

// A snippets file with some of its bytes damaged is read or refused, never half-read: what is
// kept has prefixes, and a refusal says why.
PROP(user_snippets_prop_damaged_file_reads_or_fails_cleanly, 300) {
    Arena *a = prop_arena(p);
    Str body = prop_from(p, S("ab$1"), 6);
    Str text =
        str_fmt(a,
                "{ // mine\n \"a\": {\"prefix\": [\"x\", \"y\"], \"body\": [\"%.*s\", \"z\"],"
                " \"description\": \"d\"}, \"b\": {\"prefix\": \"q\", \"body\": \"r\"},}",
                STR_ARG(body));
    char *bytes = (char *)text.ptr;
    u32 damage = 0;
    while (prop_more(p, &damage, 2, 4))
        bytes[prop_u32(p, (u32)text.len - 1)] = prop_from(p, S("{}[]\",:/*1 x"), 1).ptr[0];
    UserSnippets set = {0};
    Str error = {0};
    bool ok = user_snippets_parse(&set, text, S(""), &error);
    prop_label(p, ok ? "read" : "refused");
    PROP_CHECK(ok || (error.len > 0 && set.items.len == 0));
    for (usize i = 0; i < set.items.len; i++) {
        PROP_CHECK(set.items.items[i].prefix_count > 0);
        for (u32 k = 0; k < set.items.items[i].prefix_count; k++)
            PROP_CHECK(set.items.items[i].prefixes[k].len > 0);
    }
    user_snippets_free(&set);
}

// A snippet completed at several cursors, its stops then filled in order, gives every copy the
// text a plain substitution gives.
PROP(editor_prop_snippet_stops_fill_every_copy, 200) {
    Arena *a = prop_arena(p);
    u32 cursors = prop_range_u32(p, 1, 4);
    Str source = S(""), values[4] = {0};
    u32 parts = 0;
    bool used[4] = {0};
    Str model = S("");
    for (u32 i = 0; i < 4; i++) values[i] = prop_from(p, S("kz"), 3);
    while (prop_more(p, &parts, 3, 6)) {
        // Text between the stops keeps them apart.
        Str lit = str_concat(a, S("-"), prop_from(p, S("xy "), 3));
        u32 n = prop_range_u32(p, 1, 3);
        source = str_fmt(a, "%.*s%.*s", STR_ARG(source), STR_ARG(lit));
        model = str_fmt(a, "%.*s%.*s", STR_ARG(model), STR_ARG(lit));
        if (!used[n])
            source = str_fmt(a, "%.*s${%u:p%u}", STR_ARG(source), n, n);
        else
            source = str_fmt(a, "%.*s$%u", STR_ARG(source), n);
        model = str_fmt(a, "%.*s%.*s", STR_ARG(model),
                        STR_ARG(values[n].len ? values[n] : str_fmt(a, "p%u", n)));
        used[n] = true;
    }
    source = str_concat(a, source, S(";"));
    model = str_concat(a, model, S(";"));
    prop_note(p, "%u cursors, snippet %.*s", cursors, STR_ARG(source));
    Str start = S("");
    for (u32 i = 0; i < cursors; i++) start = str_concat(a, start, S("w\n"));
    Buffer *b = buf_new(1, start);
    Editor *ed = editor_new(b);
    editor_set_cursor(ed, 1);
    for (u32 i = 1; i < cursors; i++) editor_add_selection(ed, i * 2 + 1, i * 2 + 1);
    Snippet sn = editor_expand_snippet(ed, a, source, NULL);
    editor_complete(ed, 0, 0, &sn);
    for (u32 n = 1; n <= 3; n++) {
        if (!used[n]) continue;
        if (values[n].len) editor_type(ed, values[n]);
        editor_snippet_next(ed, false);
    }
    Str want = S("");
    for (u32 i = 0; i < cursors; i++)
        want = str_fmt(a, "%.*sw%.*s\n", STR_ARG(want), STR_ARG(model));
    PROP_CHECK_STR(rope_to_str(buf_text(b), a), want);
    editor_free(ed);
    buf_free(b);
}

// --- Versions of extensions -------------------------------------------------------------------

static Str prop_version(Prop *p, Arena *a) {
    u32 parts = 1 + prop_u32(p, 3);
    Str v = prop_bool(p) ? S("v") : S("");
    for (u32 i = 0; i < parts; i++)
        v = str_fmt(a, "%.*s%s%u", STR_ARG(v), i ? "." : "", prop_u32(p, 12));
    if (prop_chance(p, 30)) {
        static const char *const pre[] = {"alpha", "beta", "rc", "1", "2", "10", "a"};
        v = str_fmt(a, "%.*s-%s", STR_ARG(v), pre[prop_u32(p, 6)]);
        if (prop_bool(p)) v = str_fmt(a, "%.*s.%u", STR_ARG(v), prop_u32(p, 11));
    }
    if (prop_chance(p, 10)) v = str_concat(a, v, S("+build"));
    return v;
}

// A base taken apart into its two sides and put together again is the same base, whenever it
// has two sides a person can name: every kind but one commit alone.
PROP(review_prop_sides_and_compose_round_trip, 300) {
    static const char *const refs[] = {"main", "topic", "origin/main", "v1.0", "HEAD~2", "a-b"};
    Arena *a = prop_arena(p);
    Str x = prop_one_of(p, refs, ARRAY_LEN(refs)), y = prop_one_of(p, refs, ARRAY_LEN(refs));
    Str spec;
    switch (prop_pick(p, 5)) {
    case 0:
        spec = S("head");
        break;
    case 1:
        spec = S("index");
        break;
    case 2:
        spec = x;
        break;
    case 3:
        spec = str_fmt(a, "%.*s..%.*s", STR_ARG(x), STR_ARG(y));
        break;
    default:
        spec = str_fmt(a, "%.*s...%.*s", STR_ARG(x), STR_ARG(y));
        break;
    }
    prop_note(p, "spec %.*s", STR_ARG(spec));
    ReviewBase b, back;
    PROP_CHECK(review_base_parse(spec, &b));
    char newer[200], older[200], s1[256], s2[256];
    review_base_sides(&b, newer, sizeof newer, older, sizeof older);
    bool two_dots = b.kind == REVIEW_RANGE && !b.symmetric;
    bool ok = review_base_compose(str_from_cstr(newer), str_from_cstr(older), two_dots, &back);
    // A range of a ref with itself is the one base compose refuses.
    if (b.kind == REVIEW_RANGE && str_eq(x, y)) {
        PROP_CHECK(!ok);
        return;
    }
    PROP_CHECK(ok);
    review_base_spec(&b, s1, sizeof s1);
    review_base_spec(&back, s2, sizeof s2);
    PROP_CHECK_STR(str_from_cstr(s2), str_from_cstr(s1));
}

// Whatever the two sides are, a base that compose accepts is one that parse reads back from
// its spec, and never holds what git would take for an option.
PROP(review_prop_compose_gives_a_base_that_parses, 300) {
    Str alphabet = S("abm/.-^!: ~H");
    Str newer = prop_from(p, alphabet, 8), older = prop_from(p, alphabet, 8);
    prop_note(p, "newer \"%.*s\" older \"%.*s\"", STR_ARG(newer), STR_ARG(older));
    ReviewBase b, back;
    if (!review_base_compose(newer, older, prop_bool(p), &b)) return;
    char spec[256], again[256];
    review_base_spec(&b, spec, sizeof spec);
    PROP_CHECK(spec[0] != '-');
    PROP_CHECK(review_base_parse(str_from_cstr(spec), &back));
    review_base_spec(&back, again, sizeof again);
    PROP_CHECK_STR(str_from_cstr(again), str_from_cstr(spec));
    PROP_CHECK_EQ(back.kind, b.kind);
    if (b.kind == REVIEW_RANGE) PROP_CHECK(b.a[0] != '-' && b.b[0] != '-');
}

// Comparing versions is an order: each equals itself, swapping the two turns the answer
// around, and it is transitive.
PROP(registry_prop_versions_are_ordered, 500) {
    Arena *a = prop_arena(p);
    Str x = prop_version(p, a), y = prop_version(p, a), z = prop_version(p, a);
    prop_note(p, "%.*s %.*s %.*s", STR_ARG(x), STR_ARG(y), STR_ARG(z));
    PROP_CHECK(ext_version_valid(x) && ext_version_valid(y) && ext_version_valid(z));
    PROP_CHECK_EQ(ext_version_compare(x, x), 0);
    PROP_CHECK_EQ(ext_version_compare(x, y), -ext_version_compare(y, x));
    if (ext_version_compare(x, y) <= 0 && ext_version_compare(y, z) <= 0)
        PROP_CHECK(ext_version_compare(x, z) <= 0);
}

// The extensions turned off, written and read back, are the same.
PROP(registry_prop_disabled_round_trip, 200) {
    Arena *a = prop_arena(p);
    Str ids[8];
    u32 n = 0;
    while (prop_more(p, &n, 3, ARRAY_LEN(ids))) {
        Str id = str_concat(a, S("x"), prop_from(p, S("abc019-"), 8));
        bool seen = false;
        for (u32 i = 0; i + 1 < n; i++) seen |= str_eq(ids[i], id);
        if (seen) id = str_fmt(a, "%.*s%u", STR_ARG(id), n);
        ids[n - 1] = id;
    }
    Str *back;
    u32 m = ext_disabled_parse(ext_disabled_write(a, ids, n), a, &back);
    PROP_CHECK_EQ(m, n);
    for (u32 i = 0; i < MIN(m, n); i++) PROP_CHECK_STR(back[i], ids[i]);
}

// --- Three-way merge --------------------------------------------------------------------------

// A text of a few lines that repeat, so that the three texts of a merge have lines in common
// and changes can be told at more than one place. Every line has its newline.
static Str merge3_gen_text(Prop *p, u32 max_lines) {
    static const char *const k_lines[] = {"a", "b", "c", "", "d", "  e", "a b"};
    ByteBuf b = {0};
    u32 n = 0;
    while (prop_more(p, &n, MAX(1u, max_lines / 2), max_lines)) {
        Str line = prop_one_of(p, k_lines, ARRAY_LEN(k_lines));
        array_append(&b, line.ptr, line.len);
        array_push(&b, '\n');
    }
    Str out = str_dup(prop_arena(p), (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

// The text with a few of its lines removed, replaced or with a line put before them: what a
// side of a merge is to the base. With `fresh`, a line put in is one no other text has.
static Str merge3_gen_side(Prop *p, Str base, const char *fresh) {
    static const char *const k_lines[] = {"a", "b", "c", "", "x", "y"};
    static const u32 k_weights[] = {70, 10, 10, 10}; // keep, insert before, replace, remove
    Arena *a = prop_arena(p);
    ByteBuf b = {0};
    usize at = 0;
    u32 serial = 0;
    for (;;) {
        usize nl = str_find_char(str_sub(base, at, base.len), '\n');
        Str line = nl == STR_NPOS ? S("") : str_sub(base, at, at + nl + 1);
        u32 what = prop_weighted(p, k_weights, ARRAY_LEN(k_weights));
        if (what == 1 || what == 2) {
            Str put = fresh ? str_fmt(a, "%s%u", fresh, serial++)
                            : prop_one_of(p, k_lines, ARRAY_LEN(k_lines));
            array_append(&b, put.ptr, put.len);
            array_push(&b, '\n');
        }
        if (what < 2) array_append(&b, line.ptr, line.len);
        if (nl == STR_NPOS) break;
        at += nl + 1;
    }
    Str out = str_dup(a, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

// Base, ours and theirs: two sides of one base most of the time, three unrelated texts
// otherwise. With `open_ends`, some lose their last newline.
static void merge3_gen(Prop *p, bool open_ends, Str t[3]) {
    t[MERGE3_BASE] = merge3_gen_text(p, 10);
    if (prop_chance(p, 80)) {
        t[MERGE3_OURS] = merge3_gen_side(p, t[MERGE3_BASE], NULL);
        t[MERGE3_THEIRS] = merge3_gen_side(p, t[MERGE3_BASE], NULL);
    } else {
        t[MERGE3_OURS] = merge3_gen_text(p, 8);
        t[MERGE3_THEIRS] = merge3_gen_text(p, 8);
    }
    for (int s = 0; s < 3 && open_ends; s++)
        if (t[s].len && prop_chance(p, 20)) t[s].len--;
    prop_note(p, "base [%.*s] ours [%.*s] theirs [%.*s]", STR_ARG(t[0]), STR_ARG(t[1]),
              STR_ARG(t[2]));
}

static Str merge3_all(const Merge3 *m, Merge3Choice choice, Arena *a) {
    Merge3Choice *choices = arena_alloc_n(a, Merge3Choice, m->conflict_count + 1);
    for (u32 i = 0; i < m->conflict_count; i++) choices[i] = choice;
    static const Merge3Labels labels = {{"ours", 4}, {"base", 4}, {"theirs", 6}};
    return merge3_result(m, choices, m->conflict_count, &labels, a);
}

static Str merge3_without_last_newline(Str s) {
    if (str_ends_with(s, S("\n"))) s.len--;
    return s;
}

// A side merged with the base itself is that side, byte for byte, and so is a side merged
// with itself; nothing conflicts.
PROP(merge3_prop_one_change_is_taken_whole, 300) {
    Arena *a = prop_arena(p);
    Str t[3];
    merge3_gen(p, true, t);
    Str base = t[MERGE3_BASE], x = t[MERGE3_OURS];
    Merge3 m;
    PROP_CHECK(merge3(base, x, base, a, &m));
    PROP_CHECK_EQ(m.conflict_count, 0);
    for (u32 i = 0; i < m.chunk_count; i++)
        PROP_CHECK(m.chunks[i].kind == MERGE3_UNCHANGED || m.chunks[i].kind == MERGE3_CHANGED_OURS);
    PROP_CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), x);

    PROP_CHECK(merge3(base, base, x, a, &m));
    PROP_CHECK_EQ(m.conflict_count, 0);
    for (u32 i = 0; i < m.chunk_count; i++)
        PROP_CHECK(m.chunks[i].kind == MERGE3_UNCHANGED ||
                   m.chunks[i].kind == MERGE3_CHANGED_THEIRS);
    PROP_CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), x);

    PROP_CHECK(merge3(base, x, x, a, &m));
    PROP_CHECK_EQ(m.conflict_count, 0);
    for (u32 i = 0; i < m.chunk_count; i++)
        PROP_CHECK(m.chunks[i].kind == MERGE3_UNCHANGED || m.chunks[i].kind == MERGE3_CHANGED_SAME);
    PROP_CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), x);

    PROP_CHECK(merge3(x, x, x, a, &m));
    PROP_CHECK_EQ(m.chunk_count, x.len ? 1 : 0);
    PROP_CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), x);
}

static bool merge3_same_lines(const Merge3 *m, Merge3Side a, Merge3Side b, const Merge3Chunk *c) {
    if (c->side[a].count != c->side[b].count) return false;
    for (u32 i = 0; i < c->side[a].count; i++) {
        Str x = merge3_lines(m, a, (Merge3Range){c->side[a].start + i, 1});
        Str y = merge3_lines(m, b, (Merge3Range){c->side[b].start + i, 1});
        if (!str_eq(merge3_without_last_newline(x), merge3_without_last_newline(y))) return false;
    }
    return true;
}

// The chunks cover every line of each text once and in order, and each is what its kind says.
PROP(merge3_prop_chunks_cover_each_text_in_order, 400) {
    Arena *a = prop_arena(p);
    Str t[3];
    merge3_gen(p, true, t);
    Merge3 m;
    PROP_CHECK(merge3(t[0], t[1], t[2], a, &m));
    u32 next[3] = {0}, conflicts = 0;
    Str whole[3] = {S(""), S(""), S("")};
    for (u32 i = 0; i < m.chunk_count; i++) {
        const Merge3Chunk *c = &m.chunks[i];
        u32 lines = 0;
        for (int s = 0; s < 3; s++) {
            PROP_CHECK_EQ(c->side[s].start, next[s]);
            next[s] += c->side[s].count;
            lines += c->side[s].count;
            whole[s] = str_concat(a, whole[s], merge3_lines(&m, (Merge3Side)s, c->side[s]));
        }
        PROP_CHECK(lines > 0);
        bool ours_same = merge3_same_lines(&m, MERGE3_BASE, MERGE3_OURS, c);
        bool theirs_same = merge3_same_lines(&m, MERGE3_BASE, MERGE3_THEIRS, c);
        bool sides_same = merge3_same_lines(&m, MERGE3_OURS, MERGE3_THEIRS, c);
        switch (c->kind) {
        case MERGE3_UNCHANGED:
            prop_label(p, "unchanged");
            PROP_CHECK(ours_same && theirs_same);
            PROP_CHECK(i == 0 || m.chunks[i - 1].kind != MERGE3_UNCHANGED);
            break;
        case MERGE3_CHANGED_OURS:
            prop_label(p, "ours");
            PROP_CHECK(!ours_same && theirs_same);
            break;
        case MERGE3_CHANGED_THEIRS:
            prop_label(p, "theirs");
            PROP_CHECK(ours_same && !theirs_same);
            break;
        case MERGE3_CHANGED_SAME:
            prop_label(p, "same");
            PROP_CHECK(!ours_same && sides_same);
            break;
        default:
            prop_label(p, "conflict");
            PROP_CHECK_EQ(c->kind, MERGE3_CONFLICT);
            conflicts++;
        }
    }
    for (int s = 0; s < 3; s++) {
        PROP_CHECK_EQ(next[s], m.line_count[s]);
        PROP_CHECK_STR(whole[s], t[s]);
    }
    PROP_CHECK_EQ(conflicts, m.conflict_count);
}

// Taking one side at every conflict, when the other side changed nothing else, gives that
// side's lines; taking the base when nobody changed anything else gives the base's.
PROP(merge3_prop_one_side_everywhere_is_that_side, 400) {
    Arena *a = prop_arena(p);
    Str t[3];
    merge3_gen(p, true, t);
    Merge3 m;
    PROP_CHECK(merge3(t[0], t[1], t[2], a, &m));
    bool ours_only = false, theirs_only = false, same = false;
    for (u32 i = 0; i < m.chunk_count; i++) {
        ours_only |= m.chunks[i].kind == MERGE3_CHANGED_OURS;
        theirs_only |= m.chunks[i].kind == MERGE3_CHANGED_THEIRS;
        same |= m.chunks[i].kind == MERGE3_CHANGED_SAME;
    }
    if (!theirs_only) {
        prop_label(p, "ours");
        PROP_CHECK_STR(merge3_without_last_newline(merge3_all(&m, MERGE3_TAKE_OURS, a)),
                       merge3_without_last_newline(t[MERGE3_OURS]));
    }
    if (!ours_only) {
        prop_label(p, "theirs");
        PROP_CHECK_STR(merge3_without_last_newline(merge3_all(&m, MERGE3_TAKE_THEIRS, a)),
                       merge3_without_last_newline(t[MERGE3_THEIRS]));
    }
    if (!ours_only && !theirs_only && !same) {
        prop_label(p, "base");
        PROP_CHECK_STR(merge3_without_last_newline(merge3_all(&m, MERGE3_TAKE_BASE, a)),
                       merge3_without_last_newline(t[MERGE3_BASE]));
    }
}

// The merge does not care which side is called ours: with the sides swapped the chunks are
// the same with ours and theirs exchanged, and so is every way of resolving them.
PROP(merge3_prop_swapping_the_sides_swaps_the_choices, 400) {
    Arena *a = prop_arena(p);
    Str t[3];
    merge3_gen(p, true, t);
    Merge3 m, w;
    PROP_CHECK(merge3(t[0], t[1], t[2], a, &m));
    PROP_CHECK(merge3(t[0], t[2], t[1], a, &w));
    PROP_CHECK_EQ(m.chunk_count, w.chunk_count);
    PROP_CHECK_EQ(m.conflict_count, w.conflict_count);
    if (prop_failed(p)) return;
    static const Merge3Kind k_swapped[] = {MERGE3_UNCHANGED, MERGE3_CHANGED_THEIRS,
                                           MERGE3_CHANGED_OURS, MERGE3_CHANGED_SAME,
                                           MERGE3_CONFLICT};
    for (u32 i = 0; i < m.chunk_count; i++) {
        const Merge3Chunk *c = &m.chunks[i], *d = &w.chunks[i];
        PROP_CHECK_EQ(d->kind, k_swapped[c->kind]);
        PROP_CHECK_EQ(d->side[MERGE3_BASE].start, c->side[MERGE3_BASE].start);
        PROP_CHECK_EQ(d->side[MERGE3_BASE].count, c->side[MERGE3_BASE].count);
        PROP_CHECK_EQ(d->side[MERGE3_OURS].start, c->side[MERGE3_THEIRS].start);
        PROP_CHECK_EQ(d->side[MERGE3_OURS].count, c->side[MERGE3_THEIRS].count);
        PROP_CHECK_EQ(d->side[MERGE3_THEIRS].start, c->side[MERGE3_OURS].start);
        PROP_CHECK_EQ(d->side[MERGE3_THEIRS].count, c->side[MERGE3_OURS].count);
    }
    PROP_CHECK_STR(merge3_all(&m, MERGE3_TAKE_OURS, a), merge3_all(&w, MERGE3_TAKE_THEIRS, a));
    PROP_CHECK_STR(merge3_all(&m, MERGE3_TAKE_THEIRS, a), merge3_all(&w, MERGE3_TAKE_OURS, a));
    PROP_CHECK_STR(merge3_all(&m, MERGE3_TAKE_BASE, a), merge3_all(&w, MERGE3_TAKE_BASE, a));
}

// The conflicts written with markers are the regions the conflict parser finds, and
// resolving a region there gives what the merge writes for the same choice. Only the newline
// that ends the text can differ: a marker always has one.
PROP(merge3_prop_markers_are_read_back_as_the_conflicts, 400) {
    Arena *a = prop_arena(p);
    Str t[3];
    merge3_gen(p, true, t);
    Merge3 m;
    PROP_CHECK(merge3(t[0], t[1], t[2], a, &m));
    Str marked = merge3_all(&m, MERGE3_UNRESOLVED, a);
    ConflictRegions regions = {0};
    conflict_parse(marked, &regions);
    PROP_CHECK_EQ(regions.len, m.conflict_count);
    prop_label(p, m.conflict_count ? "conflicts" : "clean");
    u32 conflict = 0;
    for (u32 i = 0; i < m.chunk_count && !prop_failed(p); i++) {
        const Merge3Chunk *c = &m.chunks[i];
        if (c->kind != MERGE3_CONFLICT) continue;
        const ConflictRegion *r = &regions.items[conflict++];
        PROP_CHECK(r->has_base);
        PROP_CHECK_STR(merge3_without_last_newline(str_sub(marked, r->ours.start, r->ours.end)),
                       merge3_without_last_newline(merge3_lines(&m, MERGE3_OURS, c->side[1])));
        PROP_CHECK_STR(merge3_without_last_newline(str_sub(marked, r->base.start, r->base.end)),
                       merge3_without_last_newline(merge3_lines(&m, MERGE3_BASE, c->side[0])));
        PROP_CHECK_STR(merge3_without_last_newline(str_sub(marked, r->theirs.start, r->theirs.end)),
                       merge3_without_last_newline(merge3_lines(&m, MERGE3_THEIRS, c->side[2])));
        PROP_CHECK_STR(str_sub(marked, r->ours_label.start, r->ours_label.end), S("ours"));
        PROP_CHECK_STR(str_sub(marked, r->theirs_label.start, r->theirs_label.end), S("theirs"));
    }
    static const ConflictChoice k_same[] = {CONFLICT_OURS, CONFLICT_THEIRS, CONFLICT_BOTH,
                                            CONFLICT_BASE};
    for (u32 k = 0; k < ARRAY_LEN(k_same) && !prop_failed(p); k++) {
        Str by_hand = S("");
        u32 at = 0;
        for (usize i = 0; i < regions.len; i++) {
            const ConflictRegion *r = &regions.items[i];
            by_hand = str_concat(a, by_hand, str_sub(marked, at, r->whole.start));
            by_hand = str_concat(a, by_hand, conflict_resolve(marked, r, k_same[k], a));
            at = r->whole.end;
        }
        by_hand = str_concat(a, by_hand, str_sub(marked, at, marked.len));
        Str direct = merge3_all(&m, (Merge3Choice)(MERGE3_TAKE_OURS + k), a);
        PROP_CHECK_STR(merge3_without_last_newline(direct), merge3_without_last_newline(by_hand));
    }
    array_free(&regions);
}

// What `git merge-file -p --diff3` gives for three texts: its output, and how many conflicts
// it found. False when git is not there or failed.
static bool merge3_by_git(Arena *a, Str t[3], Str *out, int *conflicts) {
    char path[3][64];
    bool made = true;
    for (int s = 0; s < 3; s++) {
        snprintf(path[s], sizeof path[s], "/tmp/wye-merge3-XXXXXX");
        made = made && test_temp_file(path[s]) && os_write_file(path[s], t[s]);
    }
    const char *args[] = {"merge-file",
                          "-p",
                          "--diff3",
                          "-L",
                          "ours",
                          "-L",
                          "base",
                          "-L",
                          "theirs",
                          path[MERGE3_OURS],
                          path[MERGE3_BASE],
                          path[MERGE3_THEIRS],
                          NULL};
    GitResult r = {.code = -1};
    if (made) r = git_run(a, "/tmp", args);
    for (int s = 0; s < 3; s++) os_remove_file(path[s]);
    *out = r.out;
    *conflicts = r.code;
    // The exit status is the number of conflicts, 127 at most; above it something went wrong.
    return r.code >= 0 && r.code <= 127;
}

static bool merge3_git_is_there(void) {
    static int there = -1;
    if (there < 0) {
        Arena *a = arena_new(0);
        Str t[3] = {S("a\n"), S("b\n"), S("a\n")}, out;
        int conflicts;
        there = merge3_by_git(a, t, &out, &conflicts) && conflicts == 0 && str_eq(out, S("b\n"));
        arena_free(a);
    }
    return there == 1;
}

// On texts where a line is never there twice and the two sides add lines of their own, there
// is one way to compare a side with the base, so git and this merge must agree on everything:
// the conflicts, their markers and the text. Quietly nothing without git.
PROP(merge3_prop_agrees_with_git_on_texts_without_repeats, 60) {
    if (!merge3_git_is_there()) return;
    Arena *a = prop_arena(p);
    ByteBuf b = {0};
    u32 n = 0;
    while (prop_more(p, &n, 5, 12)) {
        Str line = str_fmt(a, "line %u\n", n);
        array_append(&b, line.ptr, line.len);
    }
    Str t[3];
    t[MERGE3_BASE] = str_dup(a, (Str){(const char *)b.items, b.len});
    array_free(&b);
    t[MERGE3_OURS] = merge3_gen_side(p, t[MERGE3_BASE], "ours ");
    t[MERGE3_THEIRS] = merge3_gen_side(p, t[MERGE3_BASE], "theirs ");
    prop_note(p, "base [%.*s] ours [%.*s] theirs [%.*s]", STR_ARG(t[0]), STR_ARG(t[1]),
              STR_ARG(t[2]));
    Str git;
    int conflicts;
    PROP_CHECK(merge3_by_git(a, t, &git, &conflicts));
    Merge3 m;
    PROP_CHECK(merge3(t[0], t[1], t[2], a, &m));
    prop_label(p, conflicts ? "conflicts" : "clean");
    PROP_CHECK_EQ(m.conflict_count, conflicts);
    PROP_CHECK_STR(merge3_all(&m, MERGE3_UNRESOLVED, a), git);
}

// The text with one change: a line of its own put before a line, put in its place, or the
// line there twice, or gone.
static Str merge3_gen_one_change(Prop *p, Str base, const char *own) {
    Arena *a = prop_arena(p);
    u32 lines = 0;
    for (usize i = 0; i < base.len; i++) lines += base.ptr[i] == '\n';
    u32 target = prop_u32(p, lines), what = prop_u32(p, 3);
    Str out = S("");
    usize at = 0;
    for (u32 i = 0;; i++) {
        usize nl = str_find_char(str_sub(base, at, base.len), '\n');
        Str line = nl == STR_NPOS ? S("") : str_sub(base, at, at + nl + 1);
        if (i == target && what < 2) out = str_fmt(a, "%.*s%s\n", STR_ARG(out), own);
        if (i != target || what == 0 || what == 2) out = str_concat(a, out, line);
        if (i == target && what == 2) out = str_concat(a, out, line);
        if (nl == STR_NPOS) break;
        at += nl + 1;
    }
    return out;
}

// On short texts of lines that repeat, each side making one change: the change can be told
// at several places among equal lines, and where it is told decides what it touches. git and
// this merge must put it at the same place, and so agree on everything. (With more changes
// on a side the two may compare the texts differently: see merge3.h.)
PROP(merge3_prop_agrees_with_git_on_one_change_among_equal_lines, 120) {
    if (!merge3_git_is_there()) return;
    Arena *a = prop_arena(p);
    static const char *const k_lines[] = {"a", "b", "", "c"};
    Str t[3] = {S(""), S(""), S("")};
    u32 n = 0;
    const char *line = "a";
    while (prop_more(p, &n, 5, 10)) {
        // Mostly the line before again, for runs of equal lines.
        if (prop_chance(p, 40)) line = k_lines[prop_pick(p, ARRAY_LEN(k_lines))];
        t[MERGE3_BASE] = str_fmt(a, "%.*s%s\n", STR_ARG(t[MERGE3_BASE]), line);
    }
    t[MERGE3_OURS] = merge3_gen_one_change(p, t[MERGE3_BASE], "ours");
    t[MERGE3_THEIRS] = merge3_gen_one_change(p, t[MERGE3_BASE], "theirs");
    prop_note(p, "base [%.*s] ours [%.*s] theirs [%.*s]", STR_ARG(t[0]), STR_ARG(t[1]),
              STR_ARG(t[2]));
    Str git;
    int conflicts;
    PROP_CHECK(merge3_by_git(a, t, &git, &conflicts));
    Merge3 m;
    PROP_CHECK(merge3(t[0], t[1], t[2], a, &m));
    prop_label(p, conflicts ? "conflicts" : "clean");
    PROP_CHECK_EQ(m.conflict_count, conflicts);
    PROP_CHECK_STR(merge3_all(&m, MERGE3_UNRESOLVED, a), git);
}

// --- Rebase todo ------------------------------------------------------------------------------

// A todo list as a person or git could leave it: commits, other commands, comments, blank
// lines, blanks around the words, either line end.
static Str rebase_gen_text(Prop *p) {
    static const char *const k_commands[] = {"pick",   "p",    "reword", "r",     "edit",  "e",
                                             "squash", "s",    "fixup",  "f",     "drop",  "d",
                                             "exec",   "noop", "break",  "label", "merge", "picks"};
    static const char *const k_hashes[] = {"1234567", "abcdef0", "DEAD", "123", "main", "-C", ""};
    Arena *a = prop_arena(p);
    Str out = S("");
    u32 n = 0;
    while (prop_more(p, &n, 6, 20)) {
        Str line;
        u32 kind = prop_u32(p, 9);
        if (kind == 9)
            line = prop_bytes(p, 12);
        else if (kind == 8)
            line = str_concat(a, S("#"), prop_ascii(p, 8));
        else if (kind == 7)
            line = prop_from(p, S(" \t"), 3);
        else {
            Str lead = prop_from(p, S(" \t"), 2), gap = prop_from(p, S(" \t"), 2);
            const char *command = k_commands[prop_pick(p, ARRAY_LEN(k_commands))];
            const char *hash = k_hashes[prop_pick(p, ARRAY_LEN(k_hashes))];
            Str gap2 = prop_from(p, S(" \t"), 2), rest = prop_from(p, S("# ab\t\r"), 8);
            Str tail = prop_from(p, S(" \t\r"), 2);
            line = str_fmt(a, "%.*s%s%.*s%s%.*s%.*s%.*s", STR_ARG(lead), command, STR_ARG(gap),
                           hash, STR_ARG(gap2), STR_ARG(rest), STR_ARG(tail));
        }
        out = str_concat(a, out, line);
        out = str_concat(a, out, prop_chance(p, 20) ? S("\r\n") : S("\n"));
    }
    if (out.len && prop_chance(p, 30)) out.len--; // the last line without its newline
    return out;
}

static bool rebase_blank(char c) {
    return c == ' ' || c == '\t';
}

// The same entry, down to the bytes of the text it points at.
static bool rebase_same_entry(const RebaseEntry *x, const RebaseEntry *y) {
    return x->action == y->action && x->hash.ptr == y->hash.ptr && x->hash.len == y->hash.len &&
           x->text.ptr == y->text.ptr && x->text.len == y->text.len &&
           x->subject.ptr == y->subject.ptr && x->subject.len == y->subject.len;
}

static void rebase_check_same(Prop *p, const RebaseTodo *x, const RebaseTodo *y) {
    PROP_CHECK_EQ(x->len, y->len);
    for (usize i = 0; i < MIN(x->len, y->len); i++) {
        PROP_CHECK_EQ(x->items[i].action, y->items[i].action);
        PROP_CHECK_STR(x->items[i].hash, y->items[i].hash);
        PROP_CHECK_STR(x->items[i].subject, y->items[i].subject);
        PROP_CHECK_STR(x->items[i].text, y->items[i].text);
    }
}

// What is written parses to the same list, and is written the same again; arbitrary bytes
// are read without harm, and every entry is a part of the text.
PROP(rebase_prop_serialize_and_parse_round_trip, 500) {
    Arena *a = prop_arena(p);
    Str text = prop_chance(p, 15) ? prop_bytes(p, 80) : rebase_gen_text(p);
    prop_note(p, "[%.*s]", STR_ARG(text));
    RebaseTodo t = {0}, again = {0};
    PROP_CHECK(rebase_parse(text, &t));
    for (usize i = 0; i < t.len; i++) {
        const RebaseEntry *e = &t.items[i];
        prop_label(p, e->action == REBASE_OTHER ? "other" : "commit");
        PROP_CHECK(e->text.len + e->hash.len > 0);
        PROP_CHECK(e->text.ptr >= text.ptr && e->text.ptr + e->text.len <= text.ptr + text.len);
        PROP_CHECK_EQ(e->action == REBASE_OTHER, e->hash.len == 0);
        PROP_CHECK(!memchr(e->text.ptr, '\n', e->text.len));
    }
    Str written = rebase_serialize(&t, a);
    PROP_CHECK(rebase_parse(written, &again));
    rebase_check_same(p, &t, &again);
    PROP_CHECK_STR(rebase_serialize(&again, a), written);
    array_free(&t);
    array_free(&again);
}

// Writing a list back keeps every line that is not a comment, in order, with its meaning:
// the same commit, the same action in full, the same words after it.
PROP(rebase_prop_serialize_keeps_every_line, 500) {
    Arena *a = prop_arena(p);
    Str text = rebase_gen_text(p);
    prop_note(p, "[%.*s]", STR_ARG(text));
    RebaseTodo t = {0};
    PROP_CHECK(rebase_parse(text, &t));
    Str written = rebase_serialize(&t, a);
    // The lines of the text by the slow road: split, trimmed, comments left out.
    usize at = 0, w = 0, entry = 0;
    while (at < text.len) {
        usize nl = str_find_char(str_sub(text, at, text.len), '\n');
        Str line = str_sub(text, at, nl == STR_NPOS ? text.len : at + nl);
        at += line.len + 1;
        while (line.len && (rebase_blank(line.ptr[line.len - 1]) || line.ptr[line.len - 1] == '\r'))
            line.len--;
        while (line.len && rebase_blank(line.ptr[0])) line = str_sub(line, 1, line.len);
        if (!line.len || line.ptr[0] == '#') continue;
        usize end = str_find_char(str_sub(written, w, written.len), '\n');
        PROP_CHECK(end != STR_NPOS && entry < t.len);
        if (prop_failed(p)) break;
        Str out = str_sub(written, w, w + end);
        w += end + 1;
        const RebaseEntry *e = &t.items[entry++];
        if (e->action == REBASE_OTHER) {
            PROP_CHECK_STR(out, line);
            continue;
        }
        // Same first letter, same hash, same rest.
        PROP_CHECK_EQ(out.ptr[0], line.ptr[0]);
        PROP_CHECK(str_starts_with(out, rebase_action_name(e->action)));
        PROP_CHECK(str_find(line, e->hash) != STR_NPOS && str_ends_with(line, e->text));
        PROP_CHECK(str_ends_with(out, str_fmt(a, " %.*s%s%.*s", STR_ARG(e->hash),
                                              e->text.len ? " " : "", STR_ARG(e->text))));
    }
    PROP_CHECK_EQ(entry, t.len);
    PROP_CHECK_EQ(w, written.len);
    array_free(&t);
}

// Moves and changes of action against a model: a move is a permutation that takes one commit
// to its place and keeps the order of the rest; other commands are never changed.
PROP(rebase_prop_moves_are_permutations, 500) {
    Arena *a = prop_arena(p);
    Str text = rebase_gen_text(p);
    prop_note(p, "[%.*s]", STR_ARG(text));
    RebaseTodo t = {0};
    PROP_CHECK(rebase_parse(text, &t));
    u32 steps = 0;
    while (prop_more(p, &steps, 4, 12) && !prop_failed(p)) {
        u32 len = (u32)t.len, from = prop_u32(p, len + 1), to = prop_u32(p, len + 1);
        RebaseEntry *before = arena_alloc_n(a, RebaseEntry, len + 1);
        if (len) memcpy(before, t.items, len * sizeof *before);
        bool commit = from < len && before[from].action != REBASE_OTHER;
        if (prop_bool(p)) {
            prop_note(p, "move %u to %u", from, to);
            bool moved = rebase_move(&t, from, to);
            PROP_CHECK_EQ(moved, commit && to < len);
            PROP_CHECK_EQ(t.len, len);
            if (!moved) {
                for (u32 i = 0; i < len; i++)
                    PROP_CHECK(rebase_same_entry(&t.items[i], &before[i]));
                continue;
            }
            PROP_CHECK_STR(t.items[to].hash, before[from].hash);
            // The rest, in the order it had.
            for (u32 i = 0, k = 0; i < len; i++) {
                if (i == from) continue;
                if (k == to) k++;
                PROP_CHECK(rebase_same_entry(&t.items[k], &before[i]));
                k++;
            }
        } else {
            RebaseAction action = (RebaseAction)prop_u32(p, 7);
            prop_note(p, "set %u to %d", from, (int)action);
            bool set = rebase_set_action(&t, from, action);
            PROP_CHECK_EQ(set, commit && action < REBASE_OTHER);
            PROP_CHECK_EQ(t.len, len);
            for (u32 i = 0; i < len; i++) {
                RebaseEntry want = before[i];
                if (set && i == from) want.action = action;
                PROP_CHECK(rebase_same_entry(&t.items[i], &want));
            }
        }
    }
    // Whatever was done, the list is still one git reads back the same.
    RebaseTodo again = {0};
    PROP_CHECK(rebase_parse(rebase_serialize(&t, a), &again));
    rebase_check_same(p, &t, &again);
    u32 index = 0;
    RebaseProblem problem = rebase_validate(&t, &index);
    PROP_CHECK(problem == REBASE_NOTHING_TO_DO || index < t.len);
    if (problem == REBASE_NO_PREVIOUS_COMMIT) prop_label(p, "no previous commit");
    array_free(&t);
    array_free(&again);
}

// --- the hosting service ---------------------------------------------------------------

static Str hosting_name(Prop *p, u32 max) {
    Arena *a = prop_arena(p);
    return str_concat(a, prop_one_of(p, (const char *const[]){"a", "Z", "0", "r9"}, 4),
                      prop_from(p, S("abcXYZ019._-"), max));
}

// A remote written in any of the forms git knows, with the decorations it allows, reads back
// as the same host, owner (with nested groups, on a host that is not GitHub's or Bitbucket's)
// and repository.
PROP(hosting_prop_remote_written_is_parsed_back, 500) {
    Arena *a = prop_arena(p);
    Str host = str_concat(a, prop_from(p, S("abc019"), 6), S("x"));
    u32 labels = 0;
    while (prop_more(p, &labels, 1, 3)) {
        Str label = prop_from(p, S("abc019-"), 5);
        host = str_fmt(a, "%.*s.%.*sy", STR_ARG(host), STR_ARG(label));
    }
    Str owner = hosting_name(p, 12);
    u32 groups = 0;
    while (prop_more(p, &groups, 1, 3))
        owner = str_fmt(a, "%.*s/%.*s", STR_ARG(owner), STR_ARG(hosting_name(p, 8)));
    HostRemote r = {host, owner, hosting_name(p, 12), HOST_GITHUB};
    HostRemoteForm form = (HostRemoteForm)prop_pick(p, 3);
    Str url = hosting_remote_url(a, &r, form);
    if (prop_bool(p)) url = str_sub(url, 0, url.len - 4); // without ".git"
    if (prop_bool(p)) url = str_concat(a, url, S("/"));
    if (form != HOST_REMOTE_SCP && prop_bool(p)) {
        // A port after the host.
        usize at = str_find(url, host) + host.len;
        url = str_fmt(a, "%.*s:%u%.*s", STR_ARG(str_sub(url, 0, at)), prop_range_u32(p, 1, 65535),
                      STR_ARG(str_sub(url, at, url.len)));
    }
    if (prop_bool(p)) url = str_fmt(a, " %.*s\n", STR_ARG(url));
    prop_note(p, "url %.*s", STR_ARG(url));
    HostRemote back;
    PROP_CHECK(hosting_remote_parse(a, url, &back));
    PROP_CHECK_STR(back.host, host);
    PROP_CHECK_STR(back.owner, r.owner);
    PROP_CHECK_STR(back.repo, r.repo);
    PROP_CHECK_EQ(back.provider, HOST_GITHUB); // a host of one's own: GitHub unless set
    // One byte changed gives a remote all the same, or a refusal that leaves nothing.
    char *damaged = str_cstr(a, url);
    damaged[prop_u32(p, (u32)url.len - 1)] = prop_from(p, S("/:@.?# %\\x"), 1).ptr[0];
    HostRemote other;
    if (hosting_remote_parse(a, (Str){damaged, url.len}, &other)) {
        PROP_CHECK(other.host.len && other.owner.len && other.repo.len);
        PROP_CHECK(str_find(other.owner, S("//")) == STR_NPOS);
        PROP_CHECK(other.owner.ptr[0] != '/' && other.owner.ptr[other.owner.len - 1] != '/');
        PROP_CHECK(str_find_char(other.repo, '/') == STR_NPOS);
        Str again = hosting_remote_url(a, &other, form);
        HostRemote twice;
        PROP_CHECK(hosting_remote_parse(a, again, &twice));
        PROP_CHECK_STR(twice.owner, other.owner);
        PROP_CHECK_STR(twice.repo, other.repo);
    } else {
        PROP_CHECK_EQ(other.host.len + other.owner.len + other.repo.len, 0);
    }
}

// The public services are known by their host, in any case and form: GitLab's groups nest,
// GitHub and Bitbucket have one owner, so a deeper path there is no repository.
PROP(hosting_prop_public_hosts_name_their_service, 300) {
    Arena *a = prop_arena(p);
    static const char *const hosts[] = {"github.com", "gitlab.com", "bitbucket.org"};
    u32 which = prop_pick(p, 3);
    char *host = str_cstr(a, str_from_cstr(hosts[which]));
    for (char *c = host; *c; c++)
        if (prop_bool(p) && *c >= 'a' && *c <= 'z') *c = (char)(*c - 32);
    Str owner = hosting_name(p, 10);
    u32 groups = 0;
    while (prop_more(p, &groups, 1, 3))
        owner = str_fmt(a, "%.*s/%.*s", STR_ARG(owner), STR_ARG(hosting_name(p, 8)));
    HostRemote r = {str_from_cstr(host), owner, hosting_name(p, 10), HOST_GITHUB};
    Str url = hosting_remote_url(a, &r, (HostRemoteForm)prop_pick(p, 3));
    prop_note(p, "url %.*s", STR_ARG(url));
    HostRemote back;
    bool parsed = hosting_remote_parse(a, url, &back);
    PROP_CHECK_EQ(parsed, which == HOST_GITLAB || !groups);
    if (parsed) {
        PROP_CHECK_EQ(back.provider, (HostProvider)which);
        PROP_CHECK_STR(back.host, str_from_cstr(hosts[which]));
        PROP_CHECK_STR(back.owner, owner);
        PROP_CHECK_EQ(hosting_provider(back.host, HOST_GITLAB), (HostProvider)which);
    }
}

// References found in any text are inside it, in order, apart, and each is its path followed
// by its line and column as written.
// Cleaning never adds, leaves no escape or control character, keeps a text that has none of
// what it drops, and cleaning again changes nothing unless a time was uncovered.
PROP(hosting_prop_log_clean_only_drops, 500) {
    Arena *a = prop_arena(p);
    static const char *const k_pieces[] = {"2026-01-31T12:00:00.123Z ",
                                           "\x1b[31m",
                                           "\x1b[0m",
                                           "\x1b]0;t\x07",
                                           "\n",
                                           "\r",
                                           "##[group]",
                                           "##[endgroup]",
                                           "make",
                                           " ",
                                           "a.c:3",
                                           "\t",
                                           "\x1b",
                                           "[",
                                           "Z",
                                           "\xc3\xa9"};
    Str text = S("");
    u32 n = 0;
    bool plain = true;
    while (prop_more(p, &n, 8, 40)) {
        u32 k = prop_u32(p, ARRAY_LEN(k_pieces) + 1);
        Str piece = k < ARRAY_LEN(k_pieces) ? str_from_cstr(k_pieces[k]) : prop_bytes(p, 3);
        plain = plain && k >= 8 && k < ARRAY_LEN(k_pieces) && k != 12;
        text = str_concat(a, text, piece);
    }
    Str clean = hosting_log_clean(a, text);
    prop_label(p, plain ? "plain" : "with something to drop");
    PROP_CHECK(clean.len <= text.len);
    for (usize i = 0; i < clean.len; i++) {
        u8 c = (u8)clean.ptr[i];
        PROP_CHECK(c >= 0x20 ? c != 0x7f : c == '\t' || c == '\n');
    }
    if (plain) PROP_CHECK_STR(clean, text);
    // What is kept is in the order it was in: a subsequence of the text.
    usize at = 0;
    for (usize i = 0; i < clean.len; i++) {
        while (at < text.len && text.ptr[at] != clean.ptr[i]) at++;
        PROP_CHECK(at < text.len);
        if (at >= text.len) break;
        at++;
    }
}

PROP(hosting_prop_log_refs_stay_inside_the_text, 500) {
    Arena *a = prop_arena(p);
    static const char *const k_pieces[] = {
        "src/a.c",       "a.c", ":",         "12", " ", "\n",      "./", "https://", "10:15:02",
        "1.2.3",         "/",   ".",         "x",  "@", "-",       "0",  "~",        "+",
        "tests/t.c:214", "_",   "b/c.h:3:9", "::", "(", "\xc3\xa9"};
    Str text = S("");
    u32 n = 0;
    while (prop_more(p, &n, 8, 40))
        text = str_concat(a, text,
                          prop_bool(p) ? prop_one_of(p, k_pieces, ARRAY_LEN(k_pieces))
                                       : prop_bytes(p, 3));
    HostLogRef *refs;
    u32 count = hosting_log_refs(a, text, &refs);
    prop_label(p, count ? "has references" : "none");
    PROP_CHECK(count <= HOST_MAX_LOG_REFS);
    for (u32 i = 0; i < count; i++) {
        const HostLogRef *r = &refs[i];
        PROP_CHECK(r->start < r->end && r->end <= text.len);
        if (r->start >= r->end || r->end > text.len) break;
        if (i) PROP_CHECK(r->start >= refs[i - 1].end);
        PROP_CHECK(r->line >= 1 && r->path.len >= 1);
        Str tail = r->col ? str_fmt(a, "%.*s:%u:%u", STR_ARG(r->path), r->line, r->col)
                          : str_fmt(a, "%.*s:%u", STR_ARG(r->path), r->line);
        Str whole = str_sub(text, r->start, r->end);
        // Numbers may be written with zeros in front; the path is where the reference starts,
        // after any "./".
        Str front = str_sub(whole, 0, (usize)(r->path.ptr - whole.ptr));
        PROP_CHECK(r->path.ptr >= whole.ptr && r->path.ptr + r->path.len < whole.ptr + whole.len);
        PROP_CHECK(front.len % 2 == 0);
        for (usize k = 0; k + 1 < front.len; k += 2)
            PROP_CHECK(front.ptr[k] == '.' && front.ptr[k + 1] == '/');
        PROP_CHECK(whole.ptr[front.len + r->path.len] == ':');
        if (str_find(whole, S(":0")) == STR_NPOS) PROP_CHECK(str_ends_with(whole, tail));
        // Not what follows a ":", as the rest of a URL or of a time does.
        if (r->start) PROP_CHECK(text.ptr[r->start - 1] != ':');
        PROP_CHECK(str_find(r->path, S("//")) == STR_NPOS);
    }
}

// References planted among words that are none are found, each of them and nothing else.
PROP(hosting_prop_planted_refs_are_the_ones_found, 500) {
    Arena *a = prop_arena(p);
    static const char *const k_not_refs[] = {"error:",
                                             "10:15:02",
                                             "2026-12-10T10:15:02.123Z",
                                             "v1.2.3:4",
                                             "localhost:8080",
                                             "CHECK",
                                             "failed",
                                             "https://example.com/a/b.c:12",
                                             "17.0.6",
                                             "node:18",
                                             "(clang)",
                                             "==",
                                             "a.c",
                                             "x:y",
                                             "12:30"};
    static const char *const k_dirs[] = {"", "src/", "tests/app/", "./", "/abs/", "../up/"};
    static const char *const k_exts[] = {".c", ".h", ".test.js", ".rs", ".py"};
    Str text = S("");
    Str paths[24];
    u32 lines[24], cols[24], planted = 0, n = 0;
    while (prop_more(p, &n, 8, 24)) {
        if (prop_bool(p)) {
            text = str_fmt(a, "%.*s%s ", STR_ARG(text),
                           prop_one_of(p, k_not_refs, ARRAY_LEN(k_not_refs)).ptr);
            continue;
        }
        Str dir = prop_one_of(p, k_dirs, ARRAY_LEN(k_dirs));
        Str name = prop_from(p, S("ab_1-"), 6);
        Str ext = prop_one_of(p, k_exts, ARRAY_LEN(k_exts));
        Str path = str_fmt(a, "%.*sf%.*s%.*s", STR_ARG(dir), STR_ARG(name), STR_ARG(ext));
        lines[planted] = prop_range_u32(p, 1, 9999999);
        cols[planted] = prop_bool(p) ? prop_range_u32(p, 1, 500) : 0;
        text = cols[planted]
                   ? str_fmt(a, "%.*s%.*s:%u:%u: ", STR_ARG(text), STR_ARG(path), lines[planted],
                             cols[planted])
                   : str_fmt(a, "%.*s%.*s:%u ", STR_ARG(text), STR_ARG(path), lines[planted]);
        paths[planted++] = str_starts_with(path, S("./")) ? str_sub(path, 2, path.len) : path;
    }
    prop_note(p, "text %.*s", STR_ARG(text));
    HostLogRef *refs;
    u32 count = hosting_log_refs(a, text, &refs);
    PROP_CHECK_EQ(count, planted);
    for (u32 i = 0; i < MIN(count, planted); i++) {
        PROP_CHECK_STR(refs[i].path, paths[i]);
        PROP_CHECK_EQ(refs[i].line, lines[i]);
        PROP_CHECK_EQ(refs[i].col, cols[i]);
    }
}

// The seconds of a time are those counted day by day.
PROP(hosting_prop_time_agrees_with_counting_days, 500) {
    Arena *a = prop_arena(p);
    static const u32 k_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    u32 year = prop_range_u32(p, 1970, 2400), month = prop_range_u32(p, 1, 12);
    bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    u32 in_month = k_days[month - 1] + (month == 2 && leap);
    u32 day = prop_range_u32(p, 1, in_month);
    u32 hour = prop_u32(p, 23), minute = prop_u32(p, 59), second = prop_u32(p, 59);
    i64 days = 0;
    for (u32 y = 1970; y < year; y++) days += 365 + (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
    for (u32 m = 1; m < month; m++) days += k_days[m - 1] + (m == 2 && leap);
    i64 want = (days + day - 1) * 86400 + hour * 3600 + minute * 60 + second;
    Str text = str_fmt(a, "%04u-%02u-%02uT%02u:%02u:%02u", year, month, day, hour, minute, second);
    if (prop_bool(p)) text = str_fmt(a, "%.*s.%u", STR_ARG(text), prop_u32(p, 9999999));
    if (prop_bool(p)) {
        text = str_concat(a, text, S("Z"));
    } else {
        u32 oh = prop_u32(p, 23), om = prop_u32(p, 59);
        bool east = prop_bool(p);
        text = str_fmt(a, "%.*s%c%02u:%02u", STR_ARG(text), east ? '+' : '-', oh, om);
        want += (east ? -1 : 1) * (i64)(oh * 3600 + om * 60);
    }
    prop_note(p, "time %.*s", STR_ARG(text));
    i64 got = -1;
    PROP_CHECK(hosting_time_parse(text, &got));
    PROP_CHECK_EQ(got, want);
    // The day after the last of a month is not a day.
    Str beyond = str_fmt(a, "%04u-%02u-%02uT00:00:00Z", year, month, in_month + 1);
    PROP_CHECK(!hosting_time_parse(beyond, &got));
    PROP_CHECK_EQ(got, 0);
}

// Every comment is in exactly one thread, in the order it came; a reply whose parent came
// before it is in its parent's thread, and any other comment starts one.
PROP(hosting_prop_threads_hold_every_comment_once, 500) {
    Arena *a = prop_arena(p);
    HostComment comments[40];
    memset(comments, 0, sizeof comments);
    u32 count = 0;
    while (prop_more(p, &count, 8, ARRAY_LEN(comments))) {
        comments[count - 1].id = prop_range_u32(p, 1, 12);
        comments[count - 1].in_reply_to = prop_bool(p) ? prop_u32(p, 12) : 0;
    }
    HostThread *threads;
    u32 n = hosting_threads(a, comments, count, &threads);
    PROP_CHECK(n <= count);
    u32 thread_of[ARRAY_LEN(comments)], seen = 0;
    for (u32 i = 0; i < count; i++) thread_of[i] = UINT32_MAX;
    for (u32 t = 0; t < n; t++) {
        PROP_CHECK(threads[t].count >= 1);
        for (u32 k = 0; k < threads[t].count; k++) {
            usize at = (usize)(threads[t].comments[k] - comments);
            PROP_CHECK(at < count);
            if (at >= count) continue;
            PROP_CHECK_EQ(thread_of[at], UINT32_MAX);
            thread_of[at] = t;
            seen++;
            if (k) PROP_CHECK(threads[t].comments[k] > threads[t].comments[k - 1]);
        }
        // Threads come in the order of their first comments.
        if (t) PROP_CHECK(threads[t].comments[0] > threads[t - 1].comments[0]);
    }
    PROP_CHECK_EQ(seen, count);
    for (u32 i = 0; i < count; i++) {
        u32 parent = UINT32_MAX;
        for (u32 k = 0; k < i && parent == UINT32_MAX; k++)
            if (comments[i].in_reply_to && comments[k].id == comments[i].in_reply_to) parent = k;
        if (thread_of[i] == UINT32_MAX) continue;
        if (parent != UINT32_MAX)
            PROP_CHECK_EQ(thread_of[i], thread_of[parent]);
        else
            PROP_CHECK(threads[thread_of[i]].comments[0] == &comments[i]);
    }
}

// A review's request is JSON that says what the review says.
PROP(hosting_prop_review_request_reads_back, 300) {
    Arena *a = prop_arena(p);
    HostClient c = {.api_base = S("https://api.example.com"), .owner = S("o"), .repo = S("r")};
    HostDraftComment drafts[8];
    u32 count = 0;
    while (prop_more(p, &count, 3, ARRAY_LEN(drafts))) {
        HostDraftComment *d = &drafts[count - 1];
        d->path = str_concat(a, S("p"), prop_utf8(p, 12));
        d->body = str_concat(a, S("b"), prop_utf8(p, 30));
        d->line = prop_range_u32(p, 1, 100000);
        d->start_line = prop_bool(p) ? prop_u32(p, d->line - 1) : 0;
        d->side = prop_bool(p) ? HOST_SIDE_LEFT : HOST_SIDE_RIGHT;
    }
    HostReview review = {.commit_id = S("0123456789abcdef"),
                         .body = prop_utf8(p, 40),
                         .event = (HostReviewEvent)prop_pick(p, 3),
                         .comments = drafts,
                         .comment_count = count};
    HostRequest req;
    Str error = S("");
    bool says = review.event == HOST_REVIEW_APPROVE || review.body.len || count;
    PROP_CHECK_EQ(github_req_review(a, &c, 7, &review, &req, &error), says);
    if (!says) {
        PROP_CHECK(error.len > 0 && !req.url.len && !req.body.len);
        return;
    }
    PROP_CHECK_STR(req.url, S("https://api.example.com/repos/o/r/pulls/7/reviews"));
    const JsonValue *v = json_parse(a, req.body, NULL);
    PROP_CHECK(v != NULL);
    static const char *const k_events[] = {"COMMENT", "APPROVE", "REQUEST_CHANGES"};
    PROP_CHECK_STR(json_str(json_get(v, "event"), S("")), str_from_cstr(k_events[review.event]));
    PROP_CHECK_STR(json_str(json_get(v, "body"), S("?")), review.body);
    PROP_CHECK_STR(json_str(json_get(v, "commit_id"), S("")), review.commit_id);
    const JsonValue *list = json_get(v, "comments");
    PROP_CHECK(list && list->type == JSON_ARRAY && list->item_count == count);
    for (u32 i = 0; list && i < MIN(count, list->item_count); i++) {
        const JsonValue *d = list->items[i];
        const char *side = drafts[i].side == HOST_SIDE_LEFT ? "LEFT" : "RIGHT";
        PROP_CHECK_STR(json_str(json_get(d, "path"), S("")), drafts[i].path);
        PROP_CHECK_STR(json_str(json_get(d, "body"), S("")), drafts[i].body);
        PROP_CHECK_EQ(json_int(json_get(d, "line"), 0), drafts[i].line);
        PROP_CHECK_EQ(json_int(json_get(d, "start_line"), 0), drafts[i].start_line);
        PROP_CHECK_STR(json_str(json_get(d, "side"), S("")), str_from_cstr(side));
        PROP_CHECK_STR(json_str(json_get(d, "start_side"), S("")),
                       drafts[i].start_line ? str_from_cstr(side) : S(""));
    }
}

// Comments written as the service writes them are read back field by field.
PROP(hosting_prop_comments_written_are_read_back, 300) {
    Arena *a = prop_arena(p);
    HostComment want[12];
    memset(want, 0, sizeof want);
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    u32 count = 0;
    json_begin_array(&w);
    while (prop_more(p, &count, 4, ARRAY_LEN(want))) {
        HostComment *c = &want[count - 1];
        c->id = prop_u64(p, 9007199254740991ull) + 1;
        c->in_reply_to = prop_bool(p) ? prop_u64(p, 1000000) : 0;
        c->path = str_concat(a, S("p"), prop_from(p, S("abc/._- "), 20));
        c->body = prop_utf8(p, 60);
        c->author = prop_from(p, S("abc-019"), 10);
        c->line = prop_bool(p) ? prop_range_u32(p, 1, 100000000) : 0;
        c->start_line = prop_bool(p) ? prop_range_u32(p, 1, 100000000) : 0;
        c->side = prop_bool(p) ? HOST_SIDE_LEFT : HOST_SIDE_RIGHT;
        c->commit_id = prop_from(p, S("0123456789abcdef"), 40);
        json_begin_object(&w);
        json_key(&w, "id");
        json_write_num(&w, (f64)c->id);
        json_key(&w, "path");
        json_write_str(&w, c->path);
        json_key(&w, "body");
        json_write_str(&w, c->body);
        json_key(&w, "user");
        json_begin_object(&w);
        json_key(&w, "login");
        json_write_str(&w, c->author);
        json_end_object(&w);
        json_key(&w, "line");
        if (c->line)
            json_write_int(&w, c->line);
        else
            json_write_null(&w);
        if (c->start_line) {
            json_key(&w, "start_line");
            json_write_int(&w, c->start_line);
        }
        if (c->in_reply_to) {
            json_key(&w, "in_reply_to_id");
            json_write_num(&w, (f64)c->in_reply_to);
        }
        json_key(&w, "side");
        json_write_str(&w, c->side == HOST_SIDE_LEFT ? S("LEFT") : S("RIGHT"));
        json_key(&w, "commit_id");
        json_write_str(&w, c->commit_id);
        json_end_object(&w);
    }
    json_end_array(&w);
    HostComment *got;
    u32 n;
    Str error = S("");
    PROP_CHECK(github_parse_comments(a, (Str){(const char *)buf.items, buf.len}, &got, &n, &error));
    PROP_CHECK_EQ(n, count);
    for (u32 i = 0; i < MIN(n, count); i++) {
        PROP_CHECK_EQ(got[i].id, want[i].id);
        PROP_CHECK_EQ(got[i].in_reply_to, want[i].in_reply_to);
        PROP_CHECK_STR(got[i].path, want[i].path);
        PROP_CHECK_STR(got[i].body, want[i].body);
        PROP_CHECK_STR(got[i].author, want[i].author);
        PROP_CHECK_EQ(got[i].line, want[i].line);
        PROP_CHECK_EQ(got[i].start_line, want[i].start_line);
        PROP_CHECK_EQ(got[i].side, want[i].side);
        PROP_CHECK_STR(got[i].commit_id, want[i].commit_id);
    }
    array_free(&buf);
}

// A conversation written as the service writes it is read back whole, and a comment asked to
// be sent carries its text.
PROP(hosting_prop_notes_written_are_read_back, 300) {
    Arena *a = prop_arena(p);
    HostClient c = {.api_base = S("https://api.example.com"), .owner = S("o"), .repo = S("r")};
    HostNote want[12];
    memset(want, 0, sizeof want);
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    u32 count = 0;
    json_begin_array(&w);
    while (prop_more(p, &count, 4, ARRAY_LEN(want))) {
        HostNote *n = &want[count - 1];
        n->id = prop_u64(p, 9007199254740991ull) + 1;
        n->body = prop_utf8(p, 60);
        n->author = prop_from(p, S("abc-019"), 10);
        json_begin_object(&w);
        json_key(&w, "id");
        json_write_num(&w, (f64)n->id);
        json_key(&w, "body");
        json_write_str(&w, n->body);
        json_key(&w, "user");
        json_begin_object(&w);
        json_key(&w, "login");
        json_write_str(&w, n->author);
        json_end_object(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    HostNote *got;
    u32 n;
    Str error = S("");
    PROP_CHECK(github_parse_notes(a, (Str){(const char *)buf.items, buf.len}, &got, &n, &error));
    PROP_CHECK_EQ(n, count);
    for (u32 i = 0; i < MIN(n, count); i++) {
        PROP_CHECK_EQ(got[i].id, want[i].id);
        PROP_CHECK_STR(got[i].body, want[i].body);
        PROP_CHECK_STR(got[i].author, want[i].author);
    }
    array_free(&buf);

    Str text = prop_utf8(p, 60);
    u32 number = prop_u32(p, 100000);
    HostRequest req;
    bool sent = github_req_note(a, &c, number, text, &req);
    PROP_CHECK_EQ(sent, number != 0 && text.len != 0);
    if (!sent) {
        PROP_CHECK(!req.url.len && !req.body.len);
        return;
    }
    PROP_CHECK_STR(req.url,
                   str_fmt(a, "https://api.example.com/repos/o/r/issues/%u/comments", number));
    const JsonValue *v = json_parse(a, req.body, NULL);
    PROP_CHECK(v != NULL);
    PROP_CHECK_STR(json_str(json_get(v, "body"), S("?")), text);
}

static void hosting_one_line(Prop *p, Str s) {
    PROP_CHECK(s.len <= HOST_MAX_NAME);
    for (usize i = 0; i < s.len; i++) PROP_CHECK((u8)s.ptr[i] >= ' ' && s.ptr[i] != 0x7f);
}

// Any JSON, whole or damaged, is read or refused by every parser: counts inside their
// bounds, names of one line, and a refusal that leaves nothing behind.
PROP(hosting_prop_parsers_bound_any_json, 400) {
    Arena *a = prop_arena(p);
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    // Sometimes under the keys the answers use, so that the parsers go further in.
    static const char *const k_keys[] = {
        "check_runs",    "data",   "repository", "pullRequest", "files", "nodes",
        "reviewThreads", "errors", "number",     "head",        "id",    "path",
        "message",       "login",  "ref",        "sha"};
    bool objects[5];
    u32 wraps = 0;
    while (prop_more(p, &wraps, 2, ARRAY_LEN(objects))) {
        objects[wraps - 1] = prop_bool(p);
        if (objects[wraps - 1]) {
            json_begin_object(&w);
            json_key(&w, prop_one_of(p, k_keys, ARRAY_LEN(k_keys)).ptr);
        } else {
            json_begin_array(&w);
        }
    }
    gen_json(p, &w, 3);
    while (wraps--) {
        if (objects[wraps])
            json_end_object(&w);
        else
            json_end_array(&w);
    }
    u32 damage = 0;
    while (buf.len && prop_chance(p, 30) && prop_more(p, &damage, 1, 3))
        buf.items[prop_u32(p, (u32)buf.len - 1)] = (u8)prop_from(p, S("{}[]\",:01\\n"), 1).ptr[0];
    Str text = {(const char *)buf.items, buf.len};
    prop_note(p, "json %.*s", STR_ARG(text));
    Str error = S("");

    HostPull *pulls, pull;
    u32 count, total;
    if (github_parse_pulls(a, text, &pulls, &count, &error)) {
        PROP_CHECK(count <= HOST_MAX_PULLS);
        for (u32 i = 0; i < count; i++) {
            PROP_CHECK(pulls[i].number && pulls[i].head_ref.len);
            hosting_one_line(p, pulls[i].title);
            PROP_CHECK(pulls[i].reviewer_count <= HOST_MAX_REVIEWERS);
        }
    } else {
        PROP_CHECK(!count && !pulls && error.len);
    }
    if (!github_parse_pull(a, text, &pull, &error)) PROP_CHECK(!pull.number && !pull.title.len);
    HostCheck *checks;
    if (github_parse_checks(a, text, &checks, &count, &total, &error)) {
        PROP_CHECK(count <= HOST_MAX_CHECKS && total >= count);
        for (u32 i = 0; i < count; i++) hosting_one_line(p, checks[i].name);
    } else {
        PROP_CHECK(!count && !total && !checks);
    }
    HostComment *comments;
    if (github_parse_comments(a, text, &comments, &count, &error)) {
        PROP_CHECK(count <= HOST_MAX_COMMENTS);
        for (u32 i = 0; i < count; i++) {
            PROP_CHECK(comments[i].id && comments[i].path.len);
            hosting_one_line(p, comments[i].path);
        }
    } else {
        PROP_CHECK(!count && !comments);
    }
    HostNote *notes, note;
    if (github_parse_notes(a, text, &notes, &count, &error)) {
        PROP_CHECK(count <= HOST_MAX_COMMENTS);
        for (u32 i = 0; i < count; i++) {
            PROP_CHECK(notes[i].id && notes[i].body.len <= HOST_MAX_TEXT);
            hosting_one_line(p, notes[i].author);
        }
    } else {
        PROP_CHECK(!count && !notes);
    }
    PROP_CHECK_EQ(github_parse_note(a, text, &note, &error), note.id != 0);
    HostThreadState *states;
    Str next, node;
    if (github_parse_thread_states(a, text, &states, &count, &next, &error)) {
        PROP_CHECK(count <= HOST_MAX_COMMENTS);
        for (u32 i = 0; i < count; i++) PROP_CHECK(states[i].node_id.len);
    } else {
        PROP_CHECK(!count && !next.len && !states);
    }
    HostFileView *files;
    if (github_parse_viewed(a, text, &files, &count, &node, &next, &error)) {
        PROP_CHECK(count <= HOST_MAX_FILES);
        for (u32 i = 0; i < count; i++) hosting_one_line(p, files[i].path);
    } else {
        PROP_CHECK(!count && !next.len && !node.len && !files);
    }
    Str login;
    PROP_CHECK_EQ(github_parse_user(a, text, &login, &error), login.len != 0);
    u64 id;
    PROP_CHECK_EQ(github_parse_review(a, text, &id, &error), id != 0);
    Str message = hosting_error_message(a, 418, text, S("secret"));
    PROP_CHECK(message.len && message.len <= 220);
    PROP_CHECK(str_find(message, S("secret")) == STR_NPOS);
    hosting_one_line(p, message);
    array_free(&buf);
}

// GitLab's place of a line in a diff agrees with the files the diff was written from: every
// line of either side is found with both of its numbers, inside the hunks or outside them.
typedef struct DiffEntry {
    u32 old_line, new_line; // 0: not on that side
    char kind;              // ' ', '-', '+'
} DiffEntry;

PROP(hosting_prop_gitlab_diff_line_agrees_with_the_files, 300) {
    Arena *a = prop_arena(p);
    DiffEntry e[96];
    u32 n = 0, old_n = 0, new_n = 0, steps = 0;
    while (n < ARRAY_LEN(e) && prop_more(p, &steps, 30, ARRAY_LEN(e))) {
        char kind = " -+"[prop_weighted(p, (const u32[]){6, 2, 2}, 3)];
        DiffEntry d = {kind != '+' ? ++old_n : 0, kind != '-' ? ++new_n : 0, kind};
        e[n++] = d;
    }
    u32 context = prop_u32(p, 3);
    // A hunk shows the changes and `context` lines either side of them.
    bool shown[ARRAY_LEN(e)] = {0};
    for (u32 i = 0; i < n; i++)
        for (u32 k = i > context ? i - context : 0;
             e[i].kind != ' ' && k <= MIN(i + context, n - 1); k++)
            shown[k] = true;
    Str diff = S("");
    u32 old_before = 0, new_before = 0; // the lines of each side before the next hunk
    for (u32 i = 0; i < n;) {
        if (!shown[i]) {
            old_before = e[i].old_line, new_before = e[i].new_line;
            i++;
            continue;
        }
        u32 end = i, olds = 0, news = 0;
        for (; end < n && shown[end]; end++)
            olds += e[end].old_line != 0, news += e[end].new_line != 0;
        // As git writes it: a side with no lines here names the line before.
        diff = str_fmt(a, "%.*s@@ -%u,%u +%u,%u @@\n", STR_ARG(diff), old_before + (olds != 0),
                       olds, new_before + (news != 0), news);
        for (u32 k = i; k < end; k++) {
            diff = str_fmt(a, "%.*s%cline %u\n", STR_ARG(diff), e[k].kind, k);
            if (e[k].old_line) old_before = e[k].old_line;
            if (e[k].new_line) new_before = e[k].new_line;
        }
        i = end;
    }
    prop_note(p, "diff\n%.*s", STR_ARG(diff));
    for (u32 i = 0; i < n; i++) {
        GitlabLine got;
        if (e[i].old_line) {
            PROP_CHECK(gitlab_diff_line(diff, HOST_SIDE_LEFT, e[i].old_line, &got));
            PROP_CHECK_EQ(got.old_line, e[i].old_line);
            PROP_CHECK_EQ(got.new_line, e[i].new_line);
            PROP_CHECK_EQ(got.removed, e[i].kind == '-');
            PROP_CHECK(!got.added);
        }
        if (e[i].new_line) {
            PROP_CHECK(gitlab_diff_line(diff, HOST_SIDE_RIGHT, e[i].new_line, &got));
            PROP_CHECK_EQ(got.old_line, e[i].old_line);
            PROP_CHECK_EQ(got.new_line, e[i].new_line);
            PROP_CHECK_EQ(got.added, e[i].kind == '+');
            PROP_CHECK(!got.removed);
        }
    }
    // Past the end of both files the two sides go on together.
    GitlabLine got;
    PROP_CHECK(gitlab_diff_line(diff, HOST_SIDE_RIGHT, new_n + 5, &got));
    PROP_CHECK_EQ(got.old_line, old_n + 5);
    PROP_CHECK(gitlab_diff_line(diff, HOST_SIDE_LEFT, old_n + 1, &got));
    PROP_CHECK_EQ(got.new_line, new_n + 1);
}

// Any JSON, whole or damaged, is read or refused by GitLab's and Bitbucket's parsers too:
// counts inside their bounds, names of one line, and a refusal that leaves nothing behind.
PROP(hosting_prop_gitlab_and_bitbucket_parsers_bound_any_json, 400) {
    Arena *a = prop_arena(p);
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    static const char *const k_keys[] = {
        "values", "next", "notes", "position", "inline",    "iid",        "id",     "source",
        "commit", "hash", "uuid",  "state",    "diff_refs", "line_range", "parent", "username"};
    bool objects[5];
    u32 wraps = 0;
    while (prop_more(p, &wraps, 2, ARRAY_LEN(objects))) {
        objects[wraps - 1] = prop_bool(p);
        if (objects[wraps - 1]) {
            json_begin_object(&w);
            json_key(&w, prop_one_of(p, k_keys, ARRAY_LEN(k_keys)).ptr);
        } else {
            json_begin_array(&w);
        }
    }
    gen_json(p, &w, 3);
    while (wraps--) {
        if (objects[wraps])
            json_end_object(&w);
        else
            json_end_array(&w);
    }
    u32 damage = 0;
    while (buf.len && prop_chance(p, 30) && prop_more(p, &damage, 1, 3))
        buf.items[prop_u32(p, (u32)buf.len - 1)] = (u8)prop_from(p, S("{}[]\",:01\\n"), 1).ptr[0];
    Str text = {(const char *)buf.items, buf.len};
    prop_note(p, "json %.*s", STR_ARG(text));
    Str error = S("");

    HostPull *pulls, pull;
    u32 count;
    bool more;
    for (u32 service = 0; service < 2; service++) {
        bool read = service ? bitbucket_parse_pulls(a, text, &pulls, &count, &more, &error)
                            : gitlab_parse_pulls(a, text, &pulls, &count, &error);
        if (!read) {
            PROP_CHECK(!count && !pulls && error.len);
            continue;
        }
        PROP_CHECK(count <= HOST_MAX_PULLS);
        for (u32 i = 0; i < count; i++) {
            PROP_CHECK(pulls[i].number && pulls[i].head_ref.len && pulls[i].head_sha.len);
            hosting_one_line(p, pulls[i].title);
            PROP_CHECK(pulls[i].reviewer_count <= HOST_MAX_REVIEWERS);
        }
    }
    GitlabRefs refs;
    if (!gitlab_parse_pull(a, text, &pull, &refs, &error))
        PROP_CHECK(!pull.number && !refs.head_sha.len);
    if (!bitbucket_parse_pull(a, text, &pull, &error)) PROP_CHECK(!pull.number);

    HostCheck *checks;
    for (u32 kind = 0; kind < 3; kind++) {
        bool read = kind == 0 ? gitlab_parse_jobs(a, text, &checks, &count, &error)
                    : kind == 1
                        ? bitbucket_parse_statuses(a, text, &checks, &count, &more, &error)
                        : bitbucket_parse_steps(a, text, S("{0}"), &checks, &count, &more, &error);
        if (!read) {
            PROP_CHECK(!count && !checks);
            continue;
        }
        PROP_CHECK(count <= HOST_MAX_CHECKS);
        for (u32 i = 0; i < count; i++) {
            hosting_one_line(p, checks[i].name);
            PROP_CHECK(checks[i].name.len);
            PROP_CHECK_EQ(checks[i].job.len != 0, kind != 1);
        }
    }

    GitlabDiscussion *ds;
    if (gitlab_parse_discussions(a, text, S(""), &ds, &count, &error)) {
        u32 notes = 0;
        for (u32 i = 0; i < count; i++) {
            notes += ds[i].count;
            for (u32 k = 0; k < ds[i].count; k++) {
                PROP_CHECK(ds[i].notes[k].id);
                hosting_one_line(p, ds[i].notes[k].path);
                PROP_CHECK_EQ(ds[i].notes[k].in_reply_to, k ? ds[i].notes[0].id : 0);
            }
        }
        PROP_CHECK(notes <= HOST_MAX_COMMENTS);
    } else {
        PROP_CHECK(!count && !ds);
    }
    BitbucketComment *comments;
    if (bitbucket_parse_comments(a, text, &comments, &count, &more, &error)) {
        PROP_CHECK(count <= HOST_MAX_COMMENTS);
        for (u32 i = 0; i < count; i++) {
            PROP_CHECK(comments[i].c.id);
            hosting_one_line(p, comments[i].c.path);
        }
    } else {
        PROP_CHECK(!count && !comments && !more);
    }
    GitlabFileDiff *files;
    if (gitlab_parse_diffs(a, text, &files, &count, &error))
        PROP_CHECK(count <= HOST_MAX_FILES);
    else
        PROP_CHECK(!count && !files);

    u64 id;
    if (!gitlab_parse_pipelines(a, text, &id, &error)) PROP_CHECK(!id);
    PROP_CHECK_EQ(gitlab_parse_draft(a, text, &id, &error), id != 0);
    Str uuid, login;
    if (bitbucket_parse_pipelines(a, text, &uuid, &error) && uuid.len)
        PROP_CHECK(uuid.ptr[0] == '{' && uuid.ptr[uuid.len - 1] == '}');
    PROP_CHECK_EQ(gitlab_parse_user(a, text, &login, &error), login.len != 0);
    PROP_CHECK_EQ(bitbucket_parse_user(a, text, &login, &error), login.len != 0);
    array_free(&buf);
}

// --- proposals of an agent (ai/proposal) -------------------------------------------------------

// A path of the characters a review's paths have, never empty.
static Str proposal_path(Prop *p, Arena *a) {
    static const char k_chars[] = "abcdefghijklmnopqrstuvwxyz0123456789_-./ ";
    u32 len = 1 + prop_u32(p, 24);
    char *s = arena_alloc_n(a, char, len);
    for (u32 i = 0; i < len; i++) s[i] = k_chars[prop_pick(p, (u32)sizeof k_chars - 1)];
    return (Str){s, len};
}

// The text of a proposal: trimmed, not empty, without anything that would close its block.
static Str proposal_text(Prop *p, Arena *a) {
    Str t = str_trim(prop_utf8(p, 60));
    if (!t.len || str_find(t, S("</wye-")) != STR_NPOS || str_find(t, S("<wye-")) != STR_NPOS)
        t = S("A comment.");
    return str_dup(a, t);
}

PROP(proposal_prop_format_then_split_gives_it_back, 300) {
    Arena *a = arena_new(0);
    Proposal want = {.summary = prop_u32(p, 4) == 0};
    if (!want.summary) {
        want.path = proposal_path(p, a);
        want.last = 1 + prop_u32(p, 5000);
        want.first = prop_bool(p) ? 1 + prop_u32(p, want.last - 1) : want.last;
        want.left = prop_bool(p);
    }
    want.id = prop_bool(p) ? 1 + prop_u32(p, 300) : 0;
    want.text = proposal_text(p, a);
    Str before = prop_bool(p) ? S("Before.\n") : S("");
    Str block = proposal_format(a, &want);
    prop_note(p, "%.*s", STR_ARG(block));
    Str said = str_fmt(a, "%.*s%.*s\nAfter.", STR_ARG(before), STR_ARG(block));
    ProposalPart *parts;
    u32 n = proposal_split(a, said, &parts);
    u32 k = before.len ? 1 : 0;
    PROP_CHECK_EQ(n, k + 2);
    if (n == k + 2) {
        const Proposal *got = &parts[k].p;
        PROP_CHECK_EQ(parts[k].kind, PROPOSAL_BLOCK);
        PROP_CHECK_EQ(got->summary, want.summary);
        PROP_CHECK_STR(got->path, want.path);
        PROP_CHECK_EQ(got->first, want.first);
        PROP_CHECK_EQ(got->last, want.last);
        PROP_CHECK_EQ(got->left, want.left);
        PROP_CHECK_EQ(got->id, want.id);
        PROP_CHECK_STR(got->text, want.text);
        PROP_CHECK_STR(parts[k].text, block);
    }
    arena_free(a);
}

// Whatever is said, the parts are the text in order, each block reads as one, and numbering
// never goes past what was collected.
PROP(proposal_prop_parts_cover_what_was_said, 400) {
    Arena *a = arena_new(0);
    // Pieces that look like blocks, whole, broken or cut, between free text.
    static const char *const k_pieces[] = {
        "<wye-comment path=\"a.c\" line=\"3\">x</wye-comment>",
        "<wye-summary>s</wye-summary>",
        "<wye-comment id=\"1\" path=\"b\" line=\"2\" start=\"1\">y</wye-comment>",
        "<wye-comment path=\"a.c\">",
        "</wye-comment>",
        "<wye-summary",
        "<wye-",
        "\n",
        " text ",
        "<wye-comment path=\"a.c\" line=\"3\" side=\"left\">",
    };
    Str said = S("");
    u32 count = 0;
    while (prop_more(p, &count, 6, 30)) {
        // Drawn once: STR_ARG names its argument twice.
        Str piece = prop_bool(p) ? str_from_cstr(k_pieces[prop_pick(p, ARRAY_LEN(k_pieces))])
                                 : prop_utf8(p, 8);
        said = str_fmt(a, "%.*s%.*s", STR_ARG(said), STR_ARG(piece));
    }
    prop_note(p, "%.*s", STR_ARG(said));
    ProposalPart *parts;
    u32 n = proposal_split(a, said, &parts);
    usize at = 0;
    u32 blocks = 0;
    for (u32 i = 0; i < n; i++) {
        PROP_CHECK(parts[i].text.len > 0);
        PROP_CHECK(parts[i].text.ptr == said.ptr + at);
        at += parts[i].text.len;
        if (parts[i].kind == PROPOSAL_UNFINISHED) PROP_CHECK_EQ(i, n - 1);
        if (parts[i].kind != PROPOSAL_BLOCK) continue;
        blocks++;
        ProposalPart *again;
        PROP_CHECK_EQ(proposal_split(a, parts[i].text, &again), 1);
        PROP_CHECK_EQ(again[0].kind, PROPOSAL_BLOCK);
    }
    PROP_CHECK_EQ(at, said.len);
    ProposalList *list = arena_alloc_n(a, ProposalList, 1);
    list->count = 0;
    u32 *ids = arena_alloc_n(a, u32, n + 1);
    PROP_CHECK_EQ(proposal_collect(list, parts, n, 0, ids), blocks);
    for (u32 i = 0; i < blocks; i++) PROP_CHECK(ids[i] >= 1 && ids[i] <= list->count);
    arena_free(a);
}

// --- query plans ------------------------------------------------------------------------

// A plan as the model sees it: nodes in preorder, each with its parent and the numbers written
// into the JSON. Times and loops are whole numbers, so the sums are exact.
typedef struct ModelPlan {
    u32 count;
    u32 parent[40], depth[40];
    u32 ms[40], loops[40], cost[40];
    const char *type[40], *relation[40];
} ModelPlan;

static const char *const k_plan_types[] = {"Seq Scan", "Index Scan", "Hash Join", "Sort", "Hash"};
static const char *const k_plan_relations[] = {"", "a", "b", "c"};

static void model_plan_node(Prop *p, ModelPlan *m, ByteBuf *out, u32 parent, u32 depth) {
    u32 at = m->count++;
    m->parent[at] = parent;
    m->depth[at] = depth;
    m->ms[at] = prop_u32(p, 50);
    m->loops[at] = prop_u32(p, 3);
    m->cost[at] = prop_u32(p, 90);
    m->type[at] = k_plan_types[prop_pick(p, ARRAY_LEN(k_plan_types))];
    m->relation[at] = k_plan_relations[prop_pick(p, ARRAY_LEN(k_plan_relations))];
    char head[256];
    int n = snprintf(head, sizeof head,
                     "{\"Node Type\": \"%s\", \"Relation Name\": \"%s\", \"Total Cost\": %u,"
                     " \"Actual Total Time\": %u, \"Actual Loops\": %u, \"Plans\": [",
                     m->type[at], m->relation[at], m->cost[at], m->ms[at], m->loops[at]);
    array_append(out, head, (usize)n);
    u32 children = 0;
    while (depth < 6 && m->count < 36 && prop_more(p, &children, 1, 3)) {
        if (children > 1) array_append(out, ",", 1);
        model_plan_node(p, m, out, at, depth + 1);
    }
    array_append(out, "]}", 2);
}

static Str model_plan(Prop *p, ModelPlan *m) {
    ByteBuf out = {0};
    m->count = 0;
    array_append(&out, "[{\"Plan\": ", 10);
    model_plan_node(p, m, &out, PLAN_NONE, 0);
    array_append(&out, "}]", 2);
    Str json = str_dup(prop_arena(p), (Str){(const char *)out.items, out.len});
    array_free(&out);
    return json;
}

// A plan read back is the tree it was written from, and each node's own time and cost are
// what its children leave of it, never less than nothing.
PROP(plan_prop_parse_agrees_with_the_tree_written, 300) {
    Arena *a = prop_arena(p);
    ModelPlan m;
    Str json = model_plan(p, &m);
    prop_note(p, "%.*s", STR_ARG(json));
    Plan plan;
    Str error = S("");
    PROP_CHECK(plan_parse(a, json, &plan, &error));
    if (prop_failed(p)) return;
    PROP_CHECK_EQ(plan.count, m.count);
    f64 best = 0;
    for (u32 i = 0; i < m.count; i++) {
        const PlanNode *n = &plan.nodes[i];
        PROP_CHECK_EQ(n->parent, m.parent[i]);
        PROP_CHECK_EQ(n->depth, m.depth[i]);
        PROP_CHECK_STR(n->type, str_from_cstr(m.type[i]));
        f64 children_ms = 0, children_cost = 0;
        u32 children = 0, last = i + 1;
        for (u32 k = i + 1; k < m.count; k++) {
            if (m.parent[k] != i) continue;
            children_ms += (f64)m.ms[k] * m.loops[k];
            children_cost += m.cost[k];
            children++;
        }
        // The subtree is what follows the node down to the next one that is not deeper.
        while (last < m.count && m.depth[last] > m.depth[i]) last++;
        PROP_CHECK_EQ(n->end, last);
        PROP_CHECK_EQ(n->child_count, children);
        f64 time = (f64)m.ms[i] * m.loops[i];
        PROP_CHECK(n->time_ms == time);
        PROP_CHECK(n->self_ms == (time > children_ms ? time - children_ms : 0));
        PROP_CHECK(n->self_cost == (m.cost[i] > children_cost ? m.cost[i] - children_cost : 0));
        PROP_CHECK(n->executed == (m.loops[i] > 0));
        PROP_CHECK(n->share >= 0 && n->share <= 1);
        if (n->share > best) best = n->share;
    }
    PROP_CHECK(plan.nodes[plan.slowest].share == best);
}

// Two plans lined up: the two maps are each other's inverse, pairs keep the order of both
// plans, a pair reads the same relation, the counts add up, and a plan against itself pairs
// every node with itself.
PROP(plan_prop_compare_is_an_ordered_pairing, 300) {
    Arena *a = prop_arena(p);
    ModelPlan mb, ma;
    Str jb = model_plan(p, &mb), ja = model_plan(p, &ma);
    prop_note(p, "before %.*s\nafter %.*s", STR_ARG(jb), STR_ARG(ja));
    Plan before, after;
    PROP_CHECK(plan_parse(a, jb, &before, NULL) && plan_parse(a, ja, &after, NULL));
    if (prop_failed(p)) return;
    PlanDiff d;
    plan_compare(a, &before, &after, &d);
    u32 pairs = 0, changed = 0, last = PLAN_NONE;
    for (u32 j = 0; j < after.count; j++) {
        u32 i = d.before_of[j];
        if (i == PLAN_NONE) continue;
        PROP_CHECK(i < before.count);
        if (prop_failed(p)) return;
        PROP_CHECK_EQ(d.after_of[i], j);
        PROP_CHECK(last == PLAN_NONE || i > last);
        last = i;
        pairs++;
        PROP_CHECK_STR(before.nodes[i].relation, after.nodes[j].relation);
        bool same = str_eq(before.nodes[i].type, after.nodes[j].type);
        PROP_CHECK(same || before.nodes[i].relation.len > 0);
        changed += !same;
    }
    for (u32 i = 0; i < before.count; i++)
        if (d.after_of[i] != PLAN_NONE) PROP_CHECK_EQ(d.before_of[d.after_of[i]], i);
    PROP_CHECK_EQ(d.matched, pairs);
    PROP_CHECK_EQ(d.changed, changed);
    PROP_CHECK_EQ(d.added, after.count - pairs);
    PROP_CHECK_EQ(d.removed, before.count - pairs);
    // The other way round pairs as many: the best pairing has one score.
    PlanDiff back;
    plan_compare(a, &after, &before, &back);
    PROP_CHECK_EQ(3 * back.matched - back.changed, 3 * d.matched - d.changed);
    PlanDiff self;
    plan_compare(a, &after, &after, &self);
    PROP_CHECK_EQ(self.matched, after.count);
    PROP_CHECK_EQ(self.changed + self.added + self.removed, 0);
    for (u32 j = 0; j < after.count; j++) PROP_CHECK_EQ(self.before_of[j], j);
    // The text has a line for the plan, one per node, and one per node that is gone.
    Str text = plan_text(a, &after, &before, &d);
    u32 lines = 0;
    for (usize k = 0; k < text.len; k++) lines += text.ptr[k] == '\n';
    PROP_CHECK_EQ(lines, 1 + after.count + d.removed);
}

// The EXPLAIN built for a statement is that statement and nothing more: one statement, or
// with the transaction around it BEGIN, the EXPLAIN and ROLLBACK, whatever the statement holds.
PROP(plan_prop_explain_sql_wraps_one_statement, 400) {
    Arena *a = prop_arena(p);
    static const char *const k_parts[] = {"SELECT", " ",      "1",      ";",       "'a;b'", "--x\n",
                                          "/*;*/",  "'",      "/*",     "EXPLAIN", "\n",    "t",
                                          "$$;$$",  "\"q;\"", "COMMIT", "FROM",    "(",     ")"};
    Str statement = S("");
    u32 n = 0;
    while (prop_more(p, &n, 5, 14))
        statement = str_concat(a, statement, prop_one_of(p, k_parts, ARRAY_LEN(k_parts)));
    bool analyze = prop_bool(p), rollback = prop_bool(p);
    prop_note(p, "statement [%.*s] analyze %d rollback %d", STR_ARG(statement), analyze, rollback);
    Str sql;
    const char *why = NULL;
    if (!plan_explain_sql(a, statement, analyze, rollback, &sql, &why)) {
        PROP_CHECK(why != NULL);
        return;
    }
    SqlRange in[2], out[4];
    PROP_CHECK_EQ(sql_split(SQL_POSTGRES, statement, in, 2), 1);
    u32 count = sql_split(SQL_POSTGRES, sql, out, 4);
    PROP_CHECK_EQ(count, rollback ? 3 : 1);
    if (prop_failed(p)) return;
    Str explain = str_sub(sql, out[rollback ? 1 : 0].start, out[rollback ? 1 : 0].end);
    Str head =
        analyze ? S("EXPLAIN (ANALYZE, BUFFERS, FORMAT JSON) ") : S("EXPLAIN (FORMAT JSON) ");
    PROP_CHECK(str_starts_with(explain, head));
    PROP_CHECK_STR(str_sub(explain, head.len, explain.len),
                   str_sub(statement, in[0].start, in[0].end));
    if (rollback) {
        PROP_CHECK_STR(str_sub(sql, out[0].start, out[0].end), S("BEGIN"));
        PROP_CHECK_STR(str_sub(sql, out[2].start, out[2].end), S("ROLLBACK"));
    }
}

// Any run of changes of one setting, with nothing said in between, leaves at most one mark:
// none when the setting is back where it began, otherwise one that goes back to the beginning.
PROP(ai_transcript_prop_changes_leave_one_mark_or_none, 200) {
    Transcript t = {0};
    u32 said = 1 + prop_u32(p, 3);
    for (u32 i = 0; i < said; i++) transcript_add(&t, NOTE_USER, S("said"));
    static const char *const values[] = {"a", "b", "c", "d"};
    u32 first = prop_u32(p, 3), now = first, steps = prop_u32(p, 12);
    for (u32 i = 0; i < steps; i++) {
        u32 to = prop_u32(p, 3);
        prop_note(p, "%s -> %s", values[now], values[to]);
        transcript_change(&t, "model", str_from_cstr(values[now]), str_from_cstr(values[to]),
                          str_from_cstr(values[to]));
        now = to;
    }
    Str what, before;
    bool marked = transcript_last_change(&t, &what, &before);
    PROP_CHECK_EQ(marked, now != first);
    PROP_CHECK_EQ(t.notes.len, said + (now != first));
    if (marked) {
        PROP_CHECK_STR(what, S("model"));
        PROP_CHECK_STR(before, str_from_cstr(values[first]));
        const Note *n = &t.notes.items[t.notes.len - 1];
        PROP_CHECK_STR(((Str){(const char *)n->text.items, n->text.len}),
                       str_from_cstr(values[now]));
    }
    transcript_clear(&t);
}

// A turn ends when the last of its notes changed, the marks of changed settings aside, as a
// slow walk over the notes finds; and a thread file gives every note its times back.
PROP(ai_transcript_prop_turn_ends_at_its_latest_note, 300) {
    Transcript t = {0};
    u32 n = 0;
    while (prop_more(p, &n, 1, 12)) {
        NoteKind kind = (NoteKind)prop_u32(p, NOTE_INFO);
        Note *note = transcript_add(&t, kind, S("x"));
        if (kind == NOTE_INFO && prop_bool(p)) snprintf(note->id, sizeof note->id, "change:mode");
        note->at = prop_bool(p) ? 0 : (i64)prop_u32(p, 100000);
        note->until = note->at + (i64)prop_u32(p, 5000);
        prop_note(p, "%s at %lld until %lld", note_is_change(note) ? "change" : "note",
                  (long long)note->at, (long long)note->until);
    }
    for (usize u = 0; u < t.notes.len; u++) {
        i64 start = 0, end = 0, want = 0;
        bool user = t.notes.items[u].kind == NOTE_USER;
        for (usize i = u + 1; user && i < t.notes.len; i++) {
            const Note *x = &t.notes.items[i];
            if (x->kind == NOTE_USER) break;
            if (!note_is_change(x) && x->until > want) want = x->until;
            if (!note_is_change(x) && x->at > want) want = x->at;
        }
        bool turn = transcript_turn(&t, u, &start, &end);
        PROP_CHECK_EQ(turn, user && t.notes.items[u].at > 0 && want > 0);
        if (turn) {
            PROP_CHECK_EQ(start, t.notes.items[u].at);
            PROP_CHECK_EQ(end, want);
        }
    }
    ThreadRecord r = {0}, back;
    snprintf(r.id, sizeof r.id, "t");
    r.transcript = t;
    ByteBuf json = {0};
    thread_encode(&r, &json);
    Arena *arena = arena_new(0);
    Str why;
    PROP_CHECK(thread_decode((Str){(const char *)json.items, json.len}, &back, arena, &why));
    PROP_CHECK_EQ(back.transcript.notes.len, t.notes.len);
    for (usize i = 0; i < back.transcript.notes.len && i < t.notes.len; i++) {
        PROP_CHECK_EQ(back.transcript.notes.items[i].at, t.notes.items[i].at);
        PROP_CHECK_EQ(back.transcript.notes.items[i].until, t.notes.items[i].until);
    }
    thread_record_free(&back);
    array_free(&json);
    arena_free(arena);
    thread_record_free(&r);
}

// The count used to decide whether to compact survives closing and reopening a thread.
PROP(threads_prop_context_survives_the_file, 100) {
    ThreadRecord r = {.id = "test"}, back;
    r.conversation.context = prop_u32(p, 10000000);
    ByteBuf json = {0};
    thread_encode(&r, &json);
    Str why;
    PROP_CHECK(
        thread_decode((Str){(const char *)json.items, json.len}, &back, prop_arena(p), &why));
    PROP_CHECK_EQ(back.conversation.context, r.conversation.context);
    thread_record_free(&back);
    array_free(&json);
}

// --- what a compacted conversation sends (ai/provider) ------------------------------------------

// Whatever the summary stands for and whatever is asked last, the view begins with the person,
// the two sides take turns as they did, and it says the summary, every message after it and
// the question, in that order, and nothing else. The conversation itself is not touched.
PROP(ai_compact_prop_view_is_the_summary_then_what_followed, 300) {
    AiConversation c = {0};
    ByteBuf want = {0};
    u32 count = prop_u32(p, 8);
    for (u32 i = 0; i < count; i++) {
        char text[16];
        snprintf(text, sizeof text, "<m%u>", i);
        ai_add_block(ai_add_message(&c, i % 2 == 1), AI_TEXT, str_from_cstr(text), S(""), S(""),
                     false);
    }
    u32 summarised = prop_u32(p, count), upto = prop_range_u32(p, summarised, count);
    Str summary = summarised ? prop_ascii(p, 20) : S("");
    if (summarised && !summary.len) summary = S("s");
    Str ask = prop_bool(p) ? S("<ask>") : S("");
    prop_note(p, "%u messages, summary of %u, view of %u, %s", count, summarised, upto,
              ask.len ? "asked" : "not asked");
    ai_conversation_set_summary(&c, summary, summarised);
    ArenaMark scratch = scratch_begin(NULL);
    AiConversation v = ai_conversation_view(&c, scratch.arena, upto, ask);

    ByteBuf got = {0};
    for (usize i = 0; i < v.messages.len; i++) {
        const AiMessage *m = &v.messages.items[i];
        PROP_CHECK(m->blocks.len > 0);
        if (i) PROP_CHECK(m->assistant != v.messages.items[i - 1].assistant);
        for (usize k = 0; k < m->blocks.len; k++) {
            Str text = str_from_cstr(m->blocks.items[k].text);
            if (i == 0 && k == 0 && summarised) {
                // The summary's block: its lead, the summary, its end.
                PROP_CHECK(str_starts_with(text, S(AI_SUMMARY_LEAD)));
                usize at = str_find(text, S("place:]\n\n")),
                      end = str_find(text, S("\n\n[End of the summary."));
                PROP_CHECK(at != STR_NPOS && end != STR_NPOS && at + 9 <= end);
                if (at != STR_NPOS && end != STR_NPOS && at + 9 <= end)
                    PROP_CHECK_STR(str_sub(text, at + 9, end), summary);
                // It says to go on only when nothing follows it.
                PROP_CHECK_EQ(str_find(text, S("Go on with the work")) != STR_NPOS,
                              upto == summarised && !ask.len);
                continue;
            }
            array_append(&got, (const u8 *)text.ptr, text.len);
        }
    }
    if (v.messages.len) PROP_CHECK(!v.messages.items[0].assistant);
    for (u32 i = summarised; i < upto; i++) {
        const char *text = c.messages.items[i].blocks.items[0].text;
        array_append(&want, (const u8 *)text, strlen(text));
    }
    array_append(&want, (const u8 *)ask.ptr, ask.len);
    PROP_CHECK_STR(((Str){(const char *)got.items, got.len}),
                   ((Str){(const char *)want.items, want.len}));
    if (ask.len && v.messages.len) PROP_CHECK(!array_last(&v.messages).assistant);
    PROP_CHECK_EQ(v.messages.len == 0, !summarised && !upto && !ask.len);
    for (u32 i = 0; i < count; i++) PROP_CHECK_EQ(c.messages.items[i].blocks.len, 1);
    PROP_CHECK_EQ(c.messages.len, count);

    array_free(&got);
    array_free(&want);
    scratch_end(scratch);
    ai_conversation_free(&c);
}

// --- rules for agents' commands (ai/command_rules) -----------------------------------------------

// A rule normalized is normalized again unchanged, and the command it stands for, with any
// plain words after it, runs without asking; the same with a control character anywhere after
// the rule never does.
PROP(command_rules_prop_allow_takes_its_words_and_nothing_more, 300) {
    static const char *const words[] = {"make",  "test",  "go", "-v",     "./...",
                                        "build", "a.txt", "x",  "--fast", "lint"};
    static const char *const bad[] = {";", "&",  "|",  ">",  "<",  "$(", "`",
                                      "'", "\"", "\\", "\n", "$X", "(",  ")"};
    Arena *arena = arena_new(0);
    Str rule = S("");
    u32 n = 0;
    // Each draw on its own line: STR_ARG names its argument twice, and the order in which a
    // call's arguments are worked out is the compiler's.
    while (prop_more(p, &n, 2, CMDRULE_MAX_WORDS)) {
        const char *space = prop_bool(p) ? "  " : " ";
        Str word = prop_one_of(p, words, ARRAY_LEN(words));
        rule = str_fmt(arena, "%.*s%s%.*s", STR_ARG(rule), space, STR_ARG(word));
    }
    Str norm, again;
    bool ok = cmdrules_normalize(arena, rule, &norm);
    PROP_CHECK(ok == (n > 0));
    if (ok) {
        PROP_CHECK(cmdrules_normalize(arena, norm, &again));
        PROP_CHECK_STR(again, norm);
        CommandRules r = {0};
        cmdrules_add(&r, false, norm);
        Str cmd = norm;
        u32 more = 0;
        while (prop_more(p, &more, 2, 6)) {
            Str word = prop_one_of(p, words, ARRAY_LEN(words));
            cmd = str_fmt(arena, "%.*s %.*s", STR_ARG(cmd), STR_ARG(word));
        }
        prop_note(p, "rule \"%.*s\", command \"%.*s\"", STR_ARG(norm), STR_ARG(cmd));
        PROP_CHECK(cmdrules_allows(&r, cmd));
        u32 at = prop_u32(p, (u32)cmd.len);
        Str inserted = prop_one_of(p, bad, ARRAY_LEN(bad));
        Str spoiled = str_fmt(arena, "%.*s%.*s%.*s", (int)at, cmd.ptr, STR_ARG(inserted),
                              (int)(cmd.len - at), cmd.ptr + at);
        prop_note(p, "spoiled \"%.*s\"", STR_ARG(spoiled));
        PROP_CHECK(!cmdrules_allows(&r, spoiled));
        cmdrules_free(&r);
    }
    arena_free(arena);
}

// A deny rule's words, put anywhere among other words and separators, are always refused.
PROP(command_rules_prop_deny_finds_its_words_anywhere, 300) {
    static const char *const words[] = {"cd", "a", "echo", "git", "status", "-C", "."};
    static const char *const seps[] = {" ",  " && ", ";",  " | ", "\n",     " '",
                                       "' ", "$(",   ") ", "`",   " > out "};
    Arena *arena = arena_new(0);
    CommandRules r = {0};
    cmdrules_add(&r, true, S("git push"));
    Str before = S(""), after = S("");
    u32 n = 0;
    // Each draw on its own line, as above.
    while (prop_more(p, &n, 3, 8)) {
        Str word = prop_one_of(p, words, ARRAY_LEN(words));
        Str sep = prop_one_of(p, seps, ARRAY_LEN(seps));
        before = str_fmt(arena, "%.*s%.*s%.*s", STR_ARG(before), STR_ARG(word), STR_ARG(sep));
    }
    n = 0;
    while (prop_more(p, &n, 3, 8)) {
        Str sep = prop_one_of(p, seps, ARRAY_LEN(seps));
        Str word = prop_one_of(p, words, ARRAY_LEN(words));
        after = str_fmt(arena, "%.*s%.*s%.*s", STR_ARG(after), STR_ARG(sep), STR_ARG(word));
    }
    Str cmd = str_fmt(arena, "%.*sgit push%.*s", STR_ARG(before), STR_ARG(after));
    prop_note(p, "command \"%.*s\"", STR_ARG(cmd));
    PROP_CHECK(cmdrules_denies(&r, cmd) != NULL);
    // Without the rule's words together, nothing is refused.
    Str other = str_fmt(arena, "%.*sgit status%.*s", STR_ARG(before), STR_ARG(after));
    PROP_CHECK(str_find(other, S("push")) != STR_NPOS || cmdrules_denies(&r, other) == NULL);
    cmdrules_free(&r);
    arena_free(arena);
}

// The folder of a command made of cd's and other commands is where a stack of folder names,
// pushed and popped one name at a time, ends; always absolute, with no ".", ".." or empty part.
PROP(command_rules_prop_folder_follows_every_cd, 300) {
    static const char *const parts[] = {"a", "b", "..", ".", ""};
    static const char *const others[] = {"make test", "echo cd", "git status", "ls -la"};
    static const char *const seps[] = {" && ", "; ", "\n", " | ", " || "};
    Arena *arena = arena_new(0);
    Str stack[64] = {S("p"), S("wye")};
    u32 depth = 2, n = 0;
    bool named = false;
    Str command = S("");
    while (prop_more(p, &n, 4, 12)) {
        Str sep = n > 1 ? prop_one_of(p, seps, ARRAY_LEN(seps)) : S("");
        if (prop_bool(p)) {
            Str other = prop_one_of(p, others, ARRAY_LEN(others));
            command =
                str_fmt(arena, "%.*s%.*s%.*s", STR_ARG(command), STR_ARG(sep), STR_ARG(other));
            continue;
        }
        // A relative path starts with a name, so that it is never empty (cd alone goes home).
        bool absolute = prop_bool(p);
        if (absolute)
            depth = 0;
        else
            stack[depth++] = S("a");
        Str path = absolute ? S("/") : S("a");
        u32 k = 0;
        while (prop_more(p, &k, 2, 4)) {
            Str part = prop_one_of(p, parts, ARRAY_LEN(parts));
            path = str_fmt(arena, "%.*s/%.*s", STR_ARG(path), STR_ARG(part));
            if (str_eq(part, S("..")))
                depth -= depth > 0;
            else if (part.len && !str_eq(part, S(".")))
                stack[depth++] = part;
        }
        named = true;
        command = str_fmt(arena, "%.*s%.*scd %.*s", STR_ARG(command), STR_ARG(sep), STR_ARG(path));
    }
    Str want = S("");
    for (u32 i = 0; i < depth; i++)
        want = str_fmt(arena, "%.*s/%.*s", STR_ARG(want), STR_ARG(stack[i]));
    if (!want.len) want = S("/");
    prop_note(p, "command \"%.*s\"", STR_ARG(command));
    Str got;
    bool ok = cmdrules_folder(arena, S("/p/wye"), command, &got);
    PROP_CHECK(ok == named);
    if (ok) {
        PROP_CHECK_STR(got, want);
        PROP_CHECK(got.ptr[0] == '/');
        PROP_CHECK(str_find(got, S("//")) == STR_NPOS && str_find(got, S("/./")) == STR_NPOS &&
                   str_find(got, S("/../")) == STR_NPOS);
    }
    arena_free(arena);
}

// --- circuit boards ----------------------------------------------------------------------------

static f64 pcbp_area(const PcbLayer *layer, const PcbPrim *prim) {
    f64 area = 0;
    for (u32 i = 0; i < prim->count; i++) {
        PcbPoint a = layer->points.items[prim->first + i];
        PcbPoint b = layer->points.items[prim->first + (i + 1) % prim->count];
        area += a.x * b.y - b.x * a.y;
    }
    return fabs(area) / 2;
}

// A length on a grid of a thousandth of a millimetre, so that it is written exactly.
static f64 pcbp_mm(Prop *p, i64 lo, i64 hi) {
    return (f64)prop_i64(p, lo * 1000, hi * 1000) / 1000;
}

// A number written as a decimal reads back as the number.
PROP(pcb_prop_number_reads_what_printf_writes, 300) {
    f64 want = (f64)prop_i64(p, -2000000000, 2000000000) / pow(10, (f64)prop_u32(p, 6));
    char text[64];
    snprintf(text, sizeof text, "%.*f", (int)prop_u32(p, 9), want);
    prop_note(p, "text \"%s\"", text);
    f64 got = 0;
    PROP_CHECK(pcb_number(str_from_cstr(text), &got));
    PROP_CHECK(fabs(got - strtod(text, NULL)) <= 1e-9 * MAX(1, fabs(got)));
    // With anything after it, it is not a number.
    char more[80];
    snprintf(more, sizeof more, "%s%c", text, "x- ,"[prop_u32(p, 3)]);
    PROP_CHECK(!pcb_number(str_from_cstr(more), &got));
}

// A Gerber file of flashes, written with any digits, unit and zero omission, puts each flash
// where the numbers say.
PROP(pcb_prop_gerber_flashes_land_where_the_format_says, 200) {
    Arena *arena = arena_new(0);
    int int_digits = (int)prop_range_u32(p, 1, 6), dec_digits = (int)prop_range_u32(p, 2, 6);
    bool inches = prop_bool(p), trailing = prop_bool(p);
    f64 unit = inches ? 25.4 : 1, ten = pow(10, dec_digits);
    i64 limit = (i64)MIN(pow(10, int_digits + dec_digits) - 1, 3000 * ten);
    Str text =
        str_fmt(arena, "%%FS%cAX%d%dY%d%d*%%%%MO%s*%%%%ADD10C,0.5*%%D10*", trailing ? 'T' : 'L',
                int_digits, dec_digits, int_digits, dec_digits, inches ? "IN" : "MM");
    PcbPoint want[16];
    u32 n = 0;
    while (n < 16 && prop_more(p, &n, 4, 16)) {
        i64 v[2];
        char digits[2][32];
        for (int k = 0; k < 2; k++) {
            v[k] = prop_i64(p, -limit, limit);
            i64 mag = v[k] < 0 ? -v[k] : v[k];
            if (trailing) {
                // Every digit from the first place, then the zeros at the end left out.
                snprintf(digits[k], sizeof digits[k], "%s%0*lld", v[k] < 0 ? "-" : "",
                         int_digits + dec_digits, (long long)mag);
                usize len = strlen(digits[k]);
                while (len > 1 && digits[k][len - 1] == '0' && digits[k][len - 2] != '-') len--;
                digits[k][len] = 0;
            } else {
                snprintf(digits[k], sizeof digits[k], "%lld", (long long)v[k]);
            }
        }
        want[n - 1] = (PcbPoint){(f64)v[0] / ten * unit, (f64)v[1] / ten * unit};
        text = str_fmt(arena, "%.*sX%sY%sD03*", STR_ARG(text), digits[0], digits[1]);
    }
    prop_note(p, "file \"%.*s\"", STR_ARG(text));
    PcbBoard *board = pcb_board_new();
    Str error = {0};
    PROP_CHECK(gerber_read(board, text, S("a.gbr"), arena, &error));
    const PcbLayer *layer = board->layers.items[0];
    PROP_CHECK_EQ(layer->prims.len, n);
    for (u32 i = 0; i < n && i < layer->prims.len; i++) {
        PROP_CHECK(fabs(layer->prims.items[i].a.x - want[i].x) < 1e-6);
        PROP_CHECK(fabs(layer->prims.items[i].a.y - want[i].y) < 1e-6);
    }
    pcb_board_free(board);
    arena_free(arena);
}

// A drill file's holes are where its lines say, whatever tool and unit it uses.
PROP(pcb_prop_excellon_holes_land_where_the_lines_say, 200) {
    Arena *arena = arena_new(0);
    bool inches = prop_bool(p);
    f64 unit = inches ? 25.4 : 1;
    f64 diameter = (f64)prop_range_u32(p, 1, 5000) / 1000;
    Str text = str_fmt(arena, "M48\n%s\nT7C%.3f\n%%\nT7\n", inches ? "INCH" : "METRIC", diameter);
    PcbPoint want[16];
    u32 n = 0;
    while (n < 16 && prop_more(p, &n, 4, 16)) {
        want[n - 1] = (PcbPoint){pcbp_mm(p, -900, 900), pcbp_mm(p, -900, 900)};
        text = str_fmt(arena, "%.*sX%.3fY%.3f\n", STR_ARG(text), want[n - 1].x, want[n - 1].y);
    }
    prop_note(p, "file \"%.*s\"", STR_ARG(text));
    PcbBoard *board = pcb_board_new();
    Str error = {0};
    PROP_CHECK(excellon_read(board, text, S("a.drl"), arena, &error));
    const PcbLayer *layer = board->layers.items[0];
    PROP_CHECK_EQ(layer->prims.len, n);
    for (u32 i = 0; i < n && i < layer->prims.len; i++) {
        const PcbPrim *hole = &layer->prims.items[i];
        PROP_CHECK(fabs(hole->a.x - want[i].x * unit) < 1e-6);
        PROP_CHECK(fabs(hole->a.y - want[i].y * unit) < 1e-6);
        PROP_CHECK(fabs(hole->r - diameter * unit / 2) < 1e-9);
    }
    pcb_board_free(board);
    arena_free(arena);
}

// A KiCad board's tracks are read back as written, with y turned up.
PROP(pcb_prop_kicad_tracks_are_read_as_written, 200) {
    Arena *arena = arena_new(0);
    static const char *const layers[] = {"F.Cu", "B.Cu", "In1.Cu"};
    Str text = S("(kicad_pcb (layers (0 \"F.Cu\" signal) (1 \"In1.Cu\" signal) (31 \"B.Cu\" x))");
    PcbPoint a[12], b[12];
    f64 width[12];
    u32 on[12], n = 0;
    while (n < 12 && prop_more(p, &n, 3, 12)) {
        u32 i = n - 1;
        a[i] = (PcbPoint){pcbp_mm(p, -500, 500), pcbp_mm(p, -500, 500)};
        b[i] = (PcbPoint){pcbp_mm(p, -500, 500), pcbp_mm(p, -500, 500)};
        width[i] = (f64)prop_range_u32(p, 1, 3000) / 1000;
        on[i] = prop_pick(p, 3);
        text = str_fmt(arena,
                       "%.*s\n  (segment (start %.3f %.3f) (end %.3f %.3f) (width %.3f)"
                       " (layer \"%s\") (net %u))",
                       STR_ARG(text), a[i].x, a[i].y, b[i].x, b[i].y, width[i], layers[on[i]], i);
    }
    text = str_concat(arena, text, S(")"));
    PcbBoard *board = pcb_board_new();
    Str error = {0};
    PROP_CHECK(kicad_read(board, text, arena, &error));
    u32 seen[3] = {0, 0, 0};
    for (u32 i = 0; i < n; i++) {
        const PcbLayer *layer = pcb_layer_find(board, str_from_cstr(layers[on[i]]));
        PROP_CHECK(layer && seen[on[i]] < layer->prims.len);
        if (!layer || seen[on[i]] >= layer->prims.len) break;
        const PcbPrim *track = &layer->prims.items[seen[on[i]]++];
        PROP_CHECK(fabs(track->a.x - a[i].x) < 1e-9 && fabs(track->a.y + a[i].y) < 1e-9);
        PROP_CHECK(fabs(track->b.x - b[i].x) < 1e-9 && fabs(track->b.y + b[i].y) < 1e-9);
        PROP_CHECK(fabs(track->r - width[i] / 2) < 1e-9);
    }
    pcb_board_free(board);
    arena_free(arena);
}

// Placing a shape and placing it back the other way leaves it where it was.
PROP(pcb_prop_place_is_undone_by_its_inverse, 300) {
    PcbPlace place = {.at = {pcbp_mm(p, -100, 100), pcbp_mm(p, -100, 100)},
                      .turn = (f64)prop_i64(p, -720, 720) * M_PI / 180,
                      .scale = (f64)prop_range_u32(p, 1, 80) / 10,
                      .mirror_x = prop_bool(p),
                      .mirror_y = prop_bool(p)};
    PcbPoint from = {pcbp_mm(p, -100, 100), pcbp_mm(p, -100, 100)};
    PcbPoint to = pcb_place(&place, from);
    // Undone in the reverse order: moved back, scaled and turned back, mirrored again.
    PcbPlace back = {.turn = -place.turn, .scale = 1 / place.scale};
    PcbPoint mid = pcb_place(&back, (PcbPoint){to.x - place.at.x, to.y - place.at.y});
    PcbPlace mirror = {.mirror_x = place.mirror_x, .mirror_y = place.mirror_y};
    PcbPoint got = pcb_place(&mirror, mid);
    PROP_CHECK(fabs(got.x - from.x) < 1e-6 && fabs(got.y - from.y) < 1e-6);
    // Distances grow by the scale and by nothing else.
    PcbPoint origin = pcb_place(&place, (PcbPoint){0, 0});
    PROP_CHECK(fabs(hypot(to.x - origin.x, to.y - origin.y) - place.scale * hypot(from.x, from.y)) <
               1e-6);
}

// An arc through three points of a circle has that circle's centre, starts at the first,
// passes the second and ends at the third.
PROP(pcb_prop_arc_through_three_points_of_a_circle, 300) {
    PcbPoint c = {pcbp_mm(p, -50, 50), pcbp_mm(p, -50, 50)};
    f64 r = (f64)prop_range_u32(p, 100, 20000) / 1000;
    f64 from = (f64)prop_u32(p, 359) * M_PI / 180;
    f64 sweep = (f64)prop_range_u32(p, 10, 350) * M_PI / 180 * (prop_bool(p) ? 1 : -1);
    PcbPoint a = {c.x + r * cos(from), c.y + r * sin(from)};
    PcbPoint mid = {c.x + r * cos(from + sweep / 2), c.y + r * sin(from + sweep / 2)};
    PcbPoint b = {c.x + r * cos(from + sweep), c.y + r * sin(from + sweep)};
    prop_note(p, "radius %g from %g sweep %g", r, from, sweep);
    PcbPoint got_c;
    f64 got_sweep;
    PROP_CHECK(pcb_arc_through(a, mid, b, &got_c, &got_sweep));
    PROP_CHECK(fabs(got_c.x - c.x) < 1e-6 && fabs(got_c.y - c.y) < 1e-6);
    PROP_CHECK(fabs(got_sweep - sweep) < 1e-6);
    PcbPoints points = {0};
    PROP_CHECK(pcb_arc_points(got_c, a, got_sweep, &points));
    PROP_CHECK(points.len >= 1);
    for (usize i = 0; i < points.len; i++)
        PROP_CHECK(fabs(hypot(points.items[i].x - c.x, points.items[i].y - c.y) - r) < 1e-6);
    if (points.len)
        PROP_CHECK(fabs(array_last(&points).x - b.x) < 1e-6 &&
                   fabs(array_last(&points).y - b.y) < 1e-6);
    // The chords are never further from the arc than a few thousandths of a millimetre.
    if (points.len > 1) {
        PcbPoint m = {(points.items[0].x + points.items[1].x) / 2,
                      (points.items[0].y + points.items[1].y) / 2};
        PROP_CHECK(r - hypot(m.x - c.x, m.y - c.y) < 0.0021);
    }
    array_free(&points);
}

// The sides of a polygon, given as an outline's strokes in any order and either direction,
// are joined back into that polygon.
PROP(pcb_prop_outline_strokes_in_any_order_make_the_board, 200) {
    PcbPoint corner[12];
    u32 n = prop_range_u32(p, 3, 12);
    // Corners around a centre, each in its own slice of the turn: never crossing.
    for (u32 i = 0; i < n; i++) {
        f64 angle = 2 * M_PI * ((f64)i + (f64)prop_u32(p, 60) / 100) / (f64)n;
        f64 r = (f64)prop_range_u32(p, 5000, 40000) / 1000;
        corner[i] = (PcbPoint){r * cos(angle), r * sin(angle)};
    }
    PcbBoard *board = pcb_board_new();
    PcbLayer *outline = pcb_layer_add(board, S("Edge"), PCB_OUTLINE, PCB_BOTH);
    u32 order[12];
    for (u32 i = 0; i < n; i++) order[i] = i;
    for (u32 i = n; i > 1; i--) {
        u32 j = prop_u32(p, i - 1), swap = order[i - 1];
        order[i - 1] = order[j];
        order[j] = swap;
    }
    f64 want = 0;
    for (u32 i = 0; i < n; i++) {
        PcbPoint a = corner[order[i]], b = corner[(order[i] + 1) % n];
        want += corner[i].x * corner[(i + 1) % n].y - corner[(i + 1) % n].x * corner[i].y;
        if (prop_bool(p))
            PROP_CHECK(pcb_add_stroke(board, outline, b, a, 0.1, false));
        else
            PROP_CHECK(pcb_add_stroke(board, outline, a, b, 0.1, false));
    }
    pcb_finish(board);
    PROP_CHECK(board->outline_closed);
    PROP_CHECK_EQ(board->substrate.prims.len, 1);
    if (board->substrate.prims.len == 1) {
        const PcbPrim *shape = &board->substrate.prims.items[0];
        PROP_CHECK_EQ(shape->count, n);
        PROP_CHECK(fabs(pcbp_area(&board->substrate, shape) - fabs(want) / 2) < 1e-6);
    }
    // With one side missing there is no loop, and the board is the box around its strokes.
    PcbBoard *open = pcb_board_new();
    PcbLayer *edge = pcb_layer_add(open, S("Edge"), PCB_OUTLINE, PCB_BOTH);
    for (u32 i = 0; i + 1 < n; i++)
        pcb_add_stroke(open, edge, corner[i], corner[i + 1], 0.1, false);
    pcb_finish(open);
    PROP_CHECK(!open->outline_closed);
    PROP_CHECK_EQ(open->substrate.prims.len, 1);
    PROP_CHECK_EQ(open->substrate.prims.items[0].count, 4);
    pcb_board_free(open);
    pcb_board_free(board);
}

// What a layer's picture gives for a polygon is the polygon's area, in pixels, wherever it is
// on the pixel grid.
PROP(pcb_prop_render_covers_a_polygon_by_its_area, 200) {
    PcbBoard *board = pcb_board_new();
    PcbLayer *layer = pcb_layer_add(board, S("L"), PCB_COPPER, PCB_TOP);
    PcbPoint pts[8];
    u32 n = prop_range_u32(p, 3, 8);
    f64 cx = 6 + (f64)prop_u32(p, 1000) / 1000, cy = -6 - (f64)prop_u32(p, 1000) / 1000;
    for (u32 i = 0; i < n; i++) {
        f64 angle = 2 * M_PI * ((f64)i + (f64)prop_u32(p, 60) / 100) / (f64)n;
        f64 r = (f64)prop_range_u32(p, 500, 5000) / 1000;
        pts[i] = (PcbPoint){cx + r * cos(angle), cy + r * sin(angle)};
    }
    // Wound either way.
    if (prop_bool(p)) {
        for (u32 i = 0; i < n / 2; i++) {
            PcbPoint swap = pts[i];
            pts[i] = pts[n - 1 - i];
            pts[n - 1 - i] = swap;
        }
    }
    PROP_CHECK(pcb_add_polygon(board, layer, pts, n, false, false));
    f64 scale = (f64)prop_range_u32(p, 30, 160) / 10;
    PcbView view = {.x = 0,
                    .y = 0,
                    .scale = scale,
                    .width = (int)(13 * scale) + 1,
                    .height = (int)(13 * scale) + 1};
    usize count = (usize)view.width * (usize)view.height;
    u8 *cover = malloc(count);
    PROP_CHECK(pcb_render_layer(layer, &view, cover));
    f64 sum = 0;
    usize edge = 0;
    for (usize i = 0; i < count; i++) {
        sum += cover[i];
        edge += cover[i] > 0 && cover[i] < 255;
    }
    // Each pixel of the edge is off by half a level at most.
    f64 want = pcbp_area(layer, &layer->prims.items[0]) * scale * scale;
    prop_note(p, "scale %g area %g px, covered %g", scale, want, sum / 255);
    PROP_CHECK(fabs(sum / 255 - want) <= (f64)edge * 0.5 / 255 + 1);
    free(cover);
    pcb_board_free(board);
}

// A picture of part of a layer is that part of the picture of the whole: what is outside
// the picture changes nothing inside it.
PROP(pcb_prop_render_of_a_part_is_a_part_of_the_render, 150) {
    PcbBoard *board = pcb_board_new();
    PcbLayer *layer = pcb_layer_add(board, S("L"), PCB_COPPER, PCB_TOP);
    u32 n = 0;
    while (prop_more(p, &n, 5, 12)) {
        PcbPoint a = {pcbp_mm(p, -2, 12), -pcbp_mm(p, -2, 12)};
        PcbPoint b = {a.x + pcbp_mm(p, -6, 6), a.y + pcbp_mm(p, -6, 6)};
        bool clear = prop_chance(p, 25);
        f64 size = (f64)prop_range_u32(p, 10, 3000) / 1000;
        switch (prop_pick(p, 4)) {
        case 0:
            PROP_CHECK(pcb_add_circle(board, layer, a, size, clear));
            break;
        case 1:
            PROP_CHECK(pcb_add_stroke(board, layer, a, b, size, clear));
            break;
        case 2: {
            PcbPoint tri[3] = {a, b, {a.x + pcbp_mm(p, -6, 6), a.y + pcbp_mm(p, -6, 6)}};
            PROP_CHECK(pcb_add_polygon(board, layer, tri, 3, clear, false));
            break;
        }
        default: {
            // A pad with a hole: a group.
            PROP_CHECK(pcb_add_group(board, layer, 2, clear));
            PROP_CHECK(pcb_add_circle(board, layer, a, size, false));
            PROP_CHECK(pcb_add_circle(board, layer, a, size / 2, true));
            break;
        }
        }
    }
    f64 scale = (f64)prop_range_u32(p, 2, 12);
    PcbView whole = {.x = -3,
                     .y = -3,
                     .scale = scale,
                     .width = (int)(16 * scale),
                     .height = (int)(16 * scale),
                     .bottom = prop_bool(p)};
    if (whole.bottom) whole.x = -13;
    int w = (int)prop_range_u32(p, 1, (u32)whole.width),
        h = (int)prop_range_u32(p, 1, (u32)whole.height);
    int dx = (int)prop_u32(p, (u32)(whole.width - w)),
        dy = (int)prop_u32(p, (u32)(whole.height - h));
    PcbView part = whole;
    part.x += dx / scale;
    part.y += dy / scale;
    part.width = w;
    part.height = h;
    prop_note(p, "scale %g, part %dx%d at %d,%d of %dx%d", scale, w, h, dx, dy, whole.width,
              whole.height);
    u8 *all = malloc((usize)whole.width * (usize)whole.height), *some = malloc((usize)w * (usize)h);
    PROP_CHECK(pcb_render_layer(layer, &whole, all));
    PROP_CHECK(pcb_render_layer(layer, &part, some));
    int worst = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            worst = MAX(worst, abs(some[y * w + x] - all[(y + dy) * whole.width + x + dx]));
    // Not a level more than what the two ways of adding the same numbers can differ by.
    PROP_CHECK(worst <= 3);
    free(all);
    free(some);
    pcb_board_free(board);
}

// Whatever a reader is given, it returns: with a board within its limits, or with a message.
PROP(pcb_prop_readers_take_any_text, 300) {
    Arena *arena = arena_new(0);
    static const char *const words[] = {
        "%FSLAX24Y24*%",
        "%MOMM*%",
        "%ADD10C,1*%",
        "%ADD11R,2X1X0.5*%",
        "D10*",
        "D11*",
        "X100Y200D03*",
        "X5000D01*",
        "G36*",
        "G37*",
        "G03*",
        "G75*",
        "I100J0",
        "%LPC*%",
        "%SRX2Y2I3J3*%",
        "%AMX*1,1,$1,0,0*%",
        "%ADD12X,2*%",
        "D12*",
        "M48\n",
        "METRIC\n",
        "T1C0.8\n",
        "%\n",
        "T1\n",
        "X1.5Y2.5\n",
        "G85",
        "R3X1\n",
        "(kicad_pcb ",
        "(segment ",
        "(start 1 2) ",
        "(end 3 4) ",
        "(layer \"F.Cu\") ",
        "(width 0.2) ",
        ")",
        "(",
        "\"",
        "*",
        "%",
    };
    Str text = S("");
    u32 n = 0;
    while (prop_more(p, &n, 12, 60))
        text = str_concat(arena, text,
                          prop_chance(p, 10) ? prop_bytes(p, 6)
                                             : prop_one_of(p, words, ARRAY_LEN(words)));
    static const PcbFormat formats[] = {PCB_FORMAT_GERBER, PCB_FORMAT_EXCELLON, PCB_FORMAT_KICAD};
    for (usize f = 0; f < ARRAY_LEN(formats); f++) {
        PcbBoard *board = pcb_board_new();
        Str error = {0};
        bool ok = pcb_read(board, formats[f], text, S("x.gbr"), arena, &error);
        PROP_CHECK(ok || error.len > 0);
        PROP_CHECK(board->items <= PCB_MAX_ITEMS && board->layers.len <= PCB_MAX_LAYERS);
        pcb_finish(board);
        u8 rgba[24 * 24 * 4];
        PcbView view = {
            .x = -5, .y = -5, .scale = 2, .width = 24, .height = 24, .show = PCB_SHOW_DEFAULT};
        PROP_CHECK(pcb_render(board, &view, rgba));
        pcb_board_free(board);
    }
    arena_free(arena);
}

// A stroke's picture is, pixel by pixel, what the pixel's distance from the centre line says:
// the rows and columns the renderer skips as out of reach hold nothing of it.
PROP(pcb_prop_render_of_a_stroke_is_its_distance_from_each_pixel, 200) {
    PcbBoard *board = pcb_board_new();
    PcbLayer *layer = pcb_layer_add(board, S("L"), PCB_COPPER, PCB_TOP);
    PcbPoint a = {pcbp_mm(p, -2, 10), -pcbp_mm(p, -2, 10)};
    PcbPoint b = prop_chance(p, 15) ? a : (PcbPoint){pcbp_mm(p, -2, 10), -pcbp_mm(p, -2, 10)};
    f64 width = (f64)prop_range_u32(p, 0, 3000) / 1000;
    f64 scale = (f64)prop_range_u32(p, 10, 120) / 10;
    PROP_CHECK(pcb_add_stroke(board, layer, a, b, width, false));
    PcbView view = {
        .x = -1, .y = -1, .scale = scale, .width = (int)(10 * scale), .height = (int)(10 * scale)};
    prop_note(p, "(%g, %g) to (%g, %g), %g wide, at %g pixels a millimetre", a.x, a.y, b.x, b.y,
              width, scale);
    u8 *got = malloc((usize)view.width * (usize)view.height);
    PROP_CHECK(pcb_render_layer(layer, &view, got));
    f64 ax = (a.x - view.x) * scale, ay = (-a.y - view.y) * scale;
    f64 bx = (b.x - view.x) * scale, by = (-b.y - view.y) * scale;
    // Half the width, never under a third of a pixel, and half a pixel of soft edge.
    f64 radius = MAX(width / 2 * scale, 0.35);
    int worst = 0;
    for (int y = 0; y < view.height; y++) {
        for (int x = 0; x < view.width; x++) {
            f64 px = x + 0.5, py = y + 0.5, dx = bx - ax, dy = by - ay;
            f64 len2 = dx * dx + dy * dy;
            f64 t = len2 > 0 ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0;
            t = CLAMP(t, 0, 1);
            f64 d = hypot(px - (ax + dx * t), py - (ay + dy * t));
            f64 coverage = CLAMP(radius + 0.5 - d, 0, 1);
            int want = (int)(coverage * 255 + 0.5);
            worst = MAX(worst, abs(want - got[y * view.width + x]));
        }
    }
    PROP_CHECK(worst <= 1);
    free(got);
    pcb_board_free(board);
}

// --- boards: gdb's records, chip descriptions, UF2 files, serial ports --------------------

// Any bytes, quoted for a command line of gdb, are one line that gdb's reader gives back.
PROP(gdbmi_prop_quoted_text_is_read_back, 300) {
    Str text = prop_bytes(p, 80);
    ByteBuf line = {0};
    array_push(&line, (u8)'~');
    mi_quote(&line, text);
    bool one_line = true;
    for (usize i = 0; i < line.len; i++) one_line &= line.items[i] != '\n' && line.items[i] != '\r';
    PROP_CHECK(one_line);
    Arena *arena = arena_new(0);
    MiRecord r;
    PROP_CHECK(mi_parse(arena, (Str){(const char *)line.items, line.len}, &r));
    PROP_CHECK_EQ(r.kind, MI_CONSOLE);
    PROP_CHECK_STR(r.text, text);
    array_free(&line);
    arena_free(arena);
}

// A value of a record, written as gdb writes it; the same draws describe it in `model`, one
// line a value, so that what is read back can be compared.
static void mip_value(Prop *p, ByteBuf *mi, ByteBuf *model, u32 depth) {
    static const char *const names[] = {"frame", "line", "thread-id", "bkpt", "a", "x_1"};
    u32 kind = depth >= 4 ? 0 : prop_pick(p, 3);
    if (kind == 0) {
        Str text = prop_bytes(p, 12);
        mi_quote(mi, text);
        array_append(model, (const u8 *)"s", 1);
        array_append(model, (const u8 *)text.ptr, text.len);
        array_push(model, (u8)'\n');
        return;
    }
    bool tuple = kind == 1, named = tuple || prop_bool(p);
    array_push(mi, (u8)(tuple ? '{' : '['));
    array_append(model, (const u8 *)(tuple ? "{\n" : "[\n"), 2);
    u32 count = 0;
    while (prop_more(p, &count, 2, 5)) {
        if (count > 1) array_push(mi, (u8)',');
        if (named) {
            const char *name = names[prop_pick(p, ARRAY_LEN(names))];
            array_append(mi, (const u8 *)name, strlen(name));
            array_push(mi, (u8)'=');
            array_append(model, (const u8 *)name, strlen(name));
            array_push(model, (u8)'=');
        }
        mip_value(p, mi, model, depth + 1);
    }
    array_push(mi, (u8)(tuple ? '}' : ']'));
    array_append(model, (const u8 *)"end\n", 4);
}

static void mip_describe(const MiValue *v, ByteBuf *out) {
    if (v->name.len) {
        array_append(out, (const u8 *)v->name.ptr, v->name.len);
        array_push(out, (u8)'=');
    }
    if (v->type == MI_STRING) {
        array_append(out, (const u8 *)"s", 1);
        array_append(out, (const u8 *)v->string.ptr, v->string.len);
        array_push(out, (u8)'\n');
        return;
    }
    array_append(out, (const u8 *)(v->type == MI_TUPLE ? "{\n" : "[\n"), 2);
    for (u32 i = 0; i < v->count; i++) mip_describe(v->items[i], out);
    array_append(out, (const u8 *)"end\n", 4);
}

PROP(gdbmi_prop_a_record_is_read_as_it_was_written, 300) {
    static const char *const classes[] = {"done", "stopped", "breakpoint-modified", "error"};
    static const char marks[] = "^*+=";
    ByteBuf mi = {0}, model = {0}, got = {0};
    bool has_token = prop_bool(p);
    u32 token = prop_u32(p, 99999), mark = prop_pick(p, 4);
    const char *klass = classes[prop_pick(p, ARRAY_LEN(classes))];
    char head[64];
    int n = has_token ? snprintf(head, sizeof head, "%u%c%s", token, marks[mark], klass)
                      : snprintf(head, sizeof head, "%c%s", marks[mark], klass);
    array_append(&mi, (const u8 *)head, (usize)n);
    u32 count = 0;
    while (prop_more(p, &count, 2, 5)) {
        char name[16];
        int len = snprintf(name, sizeof name, ",r%u=", count);
        array_append(&mi, (const u8 *)name, (usize)len);
        array_append(&model, (const u8 *)name + 1, (usize)len - 1);
        mip_value(p, &mi, &model, 0);
    }
    prop_note(p, "%.*s", (int)mi.len, (const char *)mi.items);
    Arena *arena = arena_new(0);
    MiRecord r;
    PROP_CHECK(mi_parse(arena, (Str){(const char *)mi.items, mi.len}, &r));
    PROP_CHECK_EQ(r.token, has_token ? (i64)token : -1);
    PROP_CHECK_EQ(r.kind,
                  (int)mark); // MI_RESULT, MI_EXEC, MI_STATUS, MI_NOTIFY: the order of the marks
    PROP_CHECK_STR(r.klass, str_from_cstr(klass));
    for (u32 i = 0; i < r.results.count; i++) mip_describe(r.results.items[i], &got);
    PROP_CHECK_STR(((Str){(const char *)got.items, got.len}),
                   ((Str){(const char *)model.items, model.len}));
    // Cut anywhere, it is refused or read, and never read as more than there was.
    usize cut = prop_u32(p, (u32)mi.len);
    MiRecord part;
    if (mi_parse(arena, (Str){(const char *)mi.items, cut}, &part))
        PROP_CHECK(part.results.count <= r.results.count);
    array_free(&mi);
    array_free(&model);
    array_free(&got);
    arena_free(arena);
}

// Text written with entities, named or numbered, decodes to the text.
PROP(xml_prop_escaped_text_decodes_to_the_text, 300) {
    Str text = prop_utf8(p, 60);
    ByteBuf escaped = {0};
    for (usize i = 0; i < text.len;) {
        u32 cp;
        bool valid;
        u32 len = utf8_decode((const u8 *)text.ptr + i, text.len - i, &cp, &valid);
        char buf[16];
        const char *named = cp == '<'    ? "&lt;"
                            : cp == '>'  ? "&gt;"
                            : cp == '&'  ? "&amp;"
                            : cp == '"'  ? "&quot;"
                            : cp == '\'' ? "&apos;"
                                         : NULL;
        if (named) {
            array_append(&escaped, (const u8 *)named, strlen(named));
        } else if (cp && prop_chance(p, 25)) {
            int n = prop_bool(p) ? snprintf(buf, sizeof buf, "&#%u;", cp)
                                 : snprintf(buf, sizeof buf, "&#x%X;", cp);
            array_append(&escaped, (const u8 *)buf, (usize)n);
        } else {
            array_append(&escaped, (const u8 *)text.ptr + i, len);
        }
        i += len;
    }
    Arena *arena = arena_new(0);
    PROP_CHECK_STR(xml_decode(arena, (Str){(const char *)escaped.items, escaped.len}), text);
    // And as the text of an element, the reader gives it whole.
    Str doc = str_fmt(arena, "<a>x%.*sx</a>", (int)escaped.len, (const char *)escaped.items);
    Xml x;
    xml_init(&x, doc);
    Str leaf;
    PROP_CHECK_EQ(xml_next(&x), XML_OPEN);
    PROP_CHECK(xml_leaf(&x, arena, &leaf));
    PROP_CHECK_STR(leaf, str_fmt(arena, "x%.*sx", STR_ARG(text)));
    array_free(&escaped);
    arena_free(arena);
}

// Whatever the pieces of a document are put together into, reading it ends, in no more
// events than it has bytes, and elements that were opened in order close in order.
PROP(xml_prop_reading_ends_and_nests, 300) {
    static const char *const pieces[] = {
        "<a>", "</a>",  "<b x='1'>",  "</b>",          "<c/>",  "text", " ", "<",
        ">",   "&amp;", "<!-- c -->", "<![CDATA[x]]>", "<?p?>", "'",    "/"};
    ByteBuf doc = {0};
    u32 count = 0;
    while (prop_more(p, &count, 8, 40)) {
        const char *piece = pieces[prop_pick(p, ARRAY_LEN(pieces))];
        array_append(&doc, (const u8 *)piece, strlen(piece));
    }
    prop_note(p, "%.*s", (int)doc.len, (const char *)doc.items);
    Xml x;
    xml_init(&x, (Str){(const char *)doc.items, doc.len});
    char open[XML_MAX_DEPTH + 1];
    u32 depth = 0, events = 0;
    bool nests = true;
    for (;;) {
        XmlEvent ev = xml_next(&x);
        if (ev == XML_END || ev == XML_ERROR) {
            if (ev == XML_END) PROP_CHECK_EQ(depth, 0);
            if (ev == XML_ERROR) PROP_CHECK(x.error != NULL);
            break;
        }
        if (++events > 2 * doc.len + 2) break;
        if (ev == XML_OPEN && depth < XML_MAX_DEPTH) open[depth++] = x.name.len ? x.name.ptr[0] : 0;
        if (ev == XML_CLOSE) {
            nests &= depth > 0 && x.name.len && open[depth - 1] == x.name.ptr[0];
            if (depth) depth--;
        }
    }
    PROP_CHECK(events <= 2 * doc.len + 2);
    PROP_CHECK(nests);
    array_free(&doc);
}

// An array of registers is written out as the file says: so many, so far apart, each named
// with its index.
PROP(svd_prop_an_array_is_its_registers_one_by_one, 200) {
    static const u32 sizes[] = {8, 16, 32, 64};
    u32 size = sizes[prop_pick(p, 4)];
    u32 dim = prop_range_u32(p, 1, 40), step = prop_range_u32(p, size / 8, 64);
    u32 base = prop_u32(p, 0xfffff), offset = prop_u32(p, 0xffff), from = prop_u32(p, 50);
    bool ranged = prop_bool(p), placed = prop_bool(p);
    u32 lsb = prop_u32(p, size - 1), width = prop_range_u32(p, 1, size - lsb);
    Arena *arena = arena_new(0);
    Str index = ranged ? str_fmt(arena, "<dimIndex>%u-%u</dimIndex>", from, from + dim - 1) : S("");
    Str xml = str_fmt(arena,
                      "<device><peripherals><peripheral><name>P</name>"
                      "<baseAddress>0x%x</baseAddress><registers><register><dim>%u</dim>"
                      "<dimIncrement>%u</dimIncrement>%.*s<name>R%s</name><size>%u</size>"
                      "<addressOffset>%u</addressOffset><fields><field><name>F</name>"
                      "<bitRange>[%u:%u]</bitRange></field></fields></register></registers>"
                      "</peripheral></peripherals></device>",
                      base, dim, step, STR_ARG(index), placed ? "%s_X" : "", size, offset,
                      lsb + width - 1, lsb);
    prop_note(p, "%.*s", STR_ARG(xml));
    Svd svd;
    PROP_CHECK(svd_parse(xml, arena, &svd, NULL));
    PROP_CHECK_EQ(svd.peripheral_count, 1);
    if (svd.peripheral_count == 1) {
        const SvdPeripheral *per = &svd.peripherals[0];
        PROP_CHECK_EQ(per->base, base);
        PROP_CHECK_EQ(per->register_count, dim);
        for (u32 i = 0; i < per->register_count && i < dim; i++) {
            const SvdRegister *r = &per->registers[i];
            PROP_CHECK_EQ(r->offset, (u64)offset + (u64)i * step);
            PROP_CHECK_EQ(r->size, size);
            PROP_CHECK_STR(r->name,
                           str_fmt(arena, "R%u%s", ranged ? from + i : i, placed ? "_X" : ""));
            PROP_CHECK_EQ(r->field_count, 1);
            if (r->field_count == 1) {
                PROP_CHECK(r->fields[0].lsb == lsb && r->fields[0].width == width);
                // The field's bits, by the slow way: one at a time.
                u64 value = prop_u64(p, UINT64_MAX), want = 0;
                for (u32 bit = 0; bit < width; bit++) want |= ((value >> (lsb + bit)) & 1) << bit;
                PROP_CHECK_EQ(svd_field_value(&r->fields[0], value), want);
            }
        }
    }
    arena_free(arena);
}

static void uf2p_put32(u8 *at, u32 v) {
    at[0] = (u8)v, at[1] = (u8)(v >> 8), at[2] = (u8)(v >> 16), at[3] = (u8)(v >> 24);
}

// Firmware made of blocks that follow each other is taken for what it is; with any of a
// block's three marks damaged, it is not UF2 any more.
PROP(uf2_prop_blocks_in_order_are_a_file_and_a_damaged_mark_is_not, 200) {
    u32 blocks = prop_range_u32(p, 1, 12), payload = prop_range_u32(p, 1, UF2_MAX_PAYLOAD);
    u32 base = prop_u32(p, 0x1fffffff), family = prop_u32(p, UINT32_MAX);
    bool has_family = prop_bool(p);
    usize size = (usize)blocks * UF2_BLOCK;
    u8 *file = calloc(1, size);
    for (u32 i = 0; i < blocks; i++) {
        u8 *b = file + (usize)i * UF2_BLOCK;
        uf2p_put32(b, 0x0A324655);
        uf2p_put32(b + 4, 0x9E5D5157);
        uf2p_put32(b + 8, has_family ? 0x2000 : 0);
        uf2p_put32(b + 12, base + i * payload);
        uf2p_put32(b + 16, payload);
        uf2p_put32(b + 20, i);
        uf2p_put32(b + 24, blocks);
        uf2p_put32(b + 28, has_family ? family : 0);
        uf2p_put32(b + UF2_BLOCK - 4, 0x0AB16F30);
    }
    Uf2Info info;
    const char *why = NULL;
    PROP_CHECK(uf2_check((Str){(const char *)file, size}, &info, &why));
    PROP_CHECK(info.blocks == blocks && info.flash == blocks);
    PROP_CHECK_EQ(info.bytes, (u64)blocks * payload);
    PROP_CHECK(info.first == base && info.last == base + blocks * payload);
    PROP_CHECK(info.has_family == has_family && (!has_family || info.family == family));
    // A file cut short is not one either.
    PROP_CHECK(
        !uf2_check((Str){(const char *)file, size - 1 - prop_u32(p, UF2_BLOCK - 2)}, &info, &why));
    static const u32 marks[] = {0, 4, UF2_BLOCK - 4};
    u32 at = prop_pick(p, blocks) * UF2_BLOCK + marks[prop_pick(p, 3)] + prop_pick(p, 4);
    file[at] ^= (u8)(1u << prop_pick(p, 8));
    why = NULL;
    PROP_CHECK(!uf2_check((Str){(const char *)file, size}, &info, &why));
    PROP_CHECK(why != NULL && *why);
    free(file);
}

// Which port a pattern means, against the rule said slowly: the port of that very name;
// else the only one whose name holds the pattern; with no pattern, the only one on USB.
PROP(device_prop_the_port_chosen_is_the_only_one_that_fits, 300) {
    static const char *const names[] = {"cu.usbmodem101", "cu.usbmodem1012", "cu.usbserial-A",
                                        "ttyACM0",        "ttyACM1",         "cu.Bluetooth"};
    static const char *const patterns[] = {
        "", "usbmodem", "cu.usbmodem101", "ACM", "ttyACM1", "nothing", "cu.", "A"};
    SerialPort ports[6] = {0};
    u32 count = 0;
    for (u32 i = 0; i < ARRAY_LEN(names); i++) {
        if (!prop_bool(p)) continue;
        snprintf(ports[count].name, sizeof ports[count].name, "%s", names[i]);
        snprintf(ports[count].path, sizeof ports[count].path, "/dev/%s", names[i]);
        ports[count].usb = prop_bool(p);
        count++;
    }
    const char *pattern = patterns[prop_pick(p, ARRAY_LEN(patterns))];
    int exact = -1, fits = 0, fit = -1;
    for (u32 i = 0; i < count; i++) {
        if (*pattern && !strcmp(ports[i].name, pattern) && exact < 0) exact = (int)i;
        bool ok = *pattern ? strstr(ports[i].name, pattern) != NULL : ports[i].usb;
        if (ok) fits++, fit = (int)i;
    }
    int want = exact >= 0 ? exact : fits == 1 ? fit : fits == 0 ? -1 : -2;
    prop_note(p, "%u ports, pattern \"%s\"", count, pattern);
    PROP_CHECK_EQ(device_pick_port(ports, count, pattern), want);
    // By its path a port is always found, whatever else is plugged in.
    if (count) {
        u32 any = prop_pick(p, count);
        PROP_CHECK_EQ(device_pick_port(ports, count, ports[any].path), (int)any);
    }
}

// What a size reads as, in bytes: the number before the unit, times the unit.
static f64 size_text_value(u64 bytes, usize *len) {
    static const char *const units[] = {"B", "KB", "MB", "GB", "TB", "PB", "EB"};
    char text[32], unit[8] = "";
    f64 number = -1;
    *len = disk_size_text(bytes, text, sizeof text);
    if (sscanf(text, "%lf %7s", &number, unit) != 2) return -1;
    f64 scale = 1;
    for (usize i = 0; i < ARRAY_LEN(units); i++, scale *= 1024)
        if (!strcmp(unit, units[i])) return number * scale;
    return -1;
}

// A size as text is never far from the size, and a larger size never reads as a smaller one.
PROP(disk_prop_size_text_is_close_and_keeps_the_order, 2000) {
    u64 a = prop_u64(p, UINT64_MAX) >> prop_u32(p, 63);
    u64 b = prop_u64(p, UINT64_MAX) >> prop_u32(p, 63);
    if (a > b) {
        u64 swap = a;
        a = b;
        b = swap;
    }
    prop_note(p, "%llu and %llu", (unsigned long long)a, (unsigned long long)b);
    usize len_a, len_b;
    f64 read_a = size_text_value(a, &len_a), read_b = size_text_value(b, &len_b);
    PROP_CHECK(read_a >= 0 && read_b >= 0);
    PROP_CHECK(len_a <= 7 && len_b <= 7);
    PROP_CHECK(read_a <= read_b);
    // Bytes are exact; above them the last digit shown is the nearest, which is within a
    // twentieth of the size where one decimal follows a 1.
    if (a < 1024) PROP_CHECK(read_a == (f64)a);
    f64 off = read_a > (f64)a ? read_a - (f64)a : (f64)a - read_a;
    PROP_CHECK(off <= (f64)a * 0.05);
}

// Each folder weighs what the files under it weigh together, wherever they were put.
PROP(disk_prop_a_folder_weighs_the_files_under_it, 40) {
    static const char *const folders[] = {"", "a", "a/b", "a/b/c", "d", ".hidden"};
    char dir[64];
    snprintf(dir, sizeof dir, "/tmp/wye-usage-prop-XXXXXX");
    if (!test_temp_dir(dir)) {
        PROP_CHECK(false);
        return;
    }
    Arena *arena = arena_new(0);
    for (usize i = 1; i < ARRAY_LEN(folders); i++)
        os_make_dir(str_cstr(arena, str_fmt(arena, "%s/%s", dir, folders[i])));
    u64 want[ARRAY_LEN(folders)] = {0};
    u32 files = 0, drawn = 0;
    while (prop_more(p, &drawn, 4, 12)) {
        u32 where = prop_pick(p, ARRAY_LEN(folders)), bytes = prop_u32(p, 3000);
        prop_note(p, "%u bytes in \"%s\"", bytes, folders[where]);
        char *text = arena_alloc_n(arena, char, bytes + 1);
        memset(text, 'x', bytes);
        char *path = str_cstr(arena, str_fmt(arena, "%s/%s/f%u", dir, folders[where], files++));
        PROP_CHECK(os_write_file(path, (Str){text, bytes}));
        // It weighs on its folder and on every folder above that one.
        for (usize i = 0; i < ARRAY_LEN(folders); i++) {
            usize len = strlen(folders[i]);
            bool above = !len || (!strncmp(folders[where], folders[i], len) &&
                                  (!folders[where][len] || folders[where][len] == '/'));
            if (above) want[i] += bytes;
        }
    }
    DiskRoot root = {dir, ""};
    DiskUsage *u = disk_usage_scan(&root, 1, NULL);
    PROP_CHECK(u != NULL);
    for (usize i = 0; u && i < ARRAY_LEN(folders); i++) {
        u64 got = UINT64_MAX;
        PROP_CHECK(disk_usage_folder(u, str_from_cstr(folders[i]), &got));
        PROP_CHECK_EQ(got, want[i]);
    }
    disk_usage_free(u);
    char *argv[] = {"rm", "-rf", dir, NULL};
    char out[16], err[64];
    usize len;
    process_capture(argv, out, sizeof out, &len, err, sizeof err, 5000);
    arena_free(arena);
}

// Whatever files there are and whatever is chosen, the kinds chosen go whole, the others weigh
// what they did, and a file that is of no kind stays.
PROP(storage_prop_clean_takes_the_kinds_chosen_alone, 40) {
    static const struct {
        const char *folder;
        u32 kind; // STORAGE_KINDS: none, it always stays
    } places[] = {
        {"config/logs", STORAGE_LOGS},
        {"data/history/1", STORAGE_HISTORY},
        {"data/history/2/files", STORAGE_HISTORY},
        {"data/servers/a/1", STORAGE_DOWNLOADS},
        {"data/predict/models", STORAGE_DOWNLOADS},
        {"data/voice/whisper-2", STORAGE_DOWNLOADS},
        {"config/sessions", STORAGE_KINDS},
        {"config/threads/1", STORAGE_KINDS},
        {"data/worktrees/1", STORAGE_KINDS},
        {"data/predict", STORAGE_KINDS},
        {"data/diagnostics", STORAGE_KINDS},
    };
    char dir[64];
    snprintf(dir, sizeof dir, "/tmp/wye-storage-prop-XXXXXX");
    if (!test_temp_dir(dir)) {
        PROP_CHECK(false);
        return;
    }
    Arena *arena = arena_new(0);
    u64 want[STORAGE_KINDS + 1] = {0};
    char *stay[16];
    u32 files = 0, stays = 0;
    while (prop_more(p, &files, 5, 15)) {
        u32 where = prop_pick(p, ARRAY_LEN(places)), bytes = prop_u32(p, 3000);
        prop_note(p, "%u bytes in \"%s\"", bytes, places[where].folder);
        char *folder = str_cstr(arena, str_fmt(arena, "%s/%s", dir, places[where].folder));
        char *path = str_cstr(arena, str_fmt(arena, "%s/f%u", folder, files));
        char *text = arena_alloc_n(arena, char, bytes + 1);
        memset(text, 'x', bytes);
        PROP_CHECK(os_make_dirs(folder) && os_write_file(path, (Str){text, bytes}));
        want[places[where].kind] += bytes;
        if (places[where].kind == STORAGE_KINDS) stay[stays++] = path;
    }
    u32 kinds = prop_u32(p, STORAGE_ALL);
    prop_note(p, "kinds %x", kinds);
    StorageDirs dirs = {str_fmt(arena, "%s/config", dir), str_fmt(arena, "%s/data", dir)};
    StorageCleaned cleaned;
    storage_clean(&dirs, kinds, &cleaned);
    u64 left[STORAGE_KINDS], removed = 0;
    storage_measure(&dirs, left);
    for (u32 i = 0; i < STORAGE_KINDS; i++) {
        bool chosen = kinds & (1u << i);
        PROP_CHECK_EQ(left[i], chosen ? 0 : want[i]);
        if (chosen) removed += want[i];
    }
    PROP_CHECK_EQ(cleaned.removed, removed);
    PROP_CHECK(cleaned.in_use == 0 && cleaned.failed == 0);
    for (u32 i = 0; i < stays; i++) PROP_CHECK(os_file_info(stay[i]).exists);
    os_remove_tree(dir);
    arena_free(arena);
}

// Text made of the pieces comment markers and strings are made of, for the line counter.
static Str code_prop_text(Prop *p) {
    static const char *const pieces[] = {
        "x",  " ",  "\t", "\r", "\n",   "\n",  "//", "/*", "*/", "#",  "--", "--[[", "]]",
        "{-", "-}", "(*", "*)", "<!--", "-->", "\"", "'",  "`",  "\\", ";",  "%",
    };
    ByteBuf b = {0};
    u32 n = 0;
    while (prop_more(p, &n, 20, 80)) {
        Str piece = prop_one_of(p, pieces, ARRAY_LEN(pieces));
        array_append(&b, (const u8 *)piece.ptr, piece.len);
    }
    Str text = str_dup(prop_arena(p), (Str){(const char *)b.items, b.len});
    array_free(&b);
    return text;
}

static const char *const k_code_prop_paths[] = {
    "a.c",   "a.rs",     "a.py",  "a.lua",     "a.hs",  "a.ml", "a.html",
    "a.sql", "Makefile", "a.txt", "a.unknown", "a.php", "a.jl", "a.css",
};

// Every line is of one kind, code, comment or blank, and the blank ones are the lines with
// nothing but white space, whatever the language.
PROP(code_stats_prop_every_line_is_of_one_kind, 1000) {
    Str text = code_prop_text(p);
    Str path = prop_one_of(p, k_code_prop_paths, ARRAY_LEN(k_code_prop_paths));
    prop_note(p, "%.*s: \"%.*s\"", STR_ARG(path), STR_ARG(text));
    u64 lines = 0, blank = 0, filled = 0;
    for (usize i = 0; i < text.len;) {
        usize end = i;
        bool empty = true;
        for (; end < text.len && text.ptr[end] != '\n'; end++)
            empty &= strchr(" \t\r\f\v", text.ptr[end]) != NULL;
        lines++;
        blank += empty;
        filled += !empty;
        i = end + 1;
    }
    CodeLines l = code_count_lines(text, code_syntax_for_path(path));
    PROP_CHECK_EQ(code_lines_total(l), lines);
    PROP_CHECK_EQ(l.blank, blank);
    // Without a language, nothing is a comment.
    CodeLines plain = code_count_lines(text, NULL);
    PROP_CHECK_EQ(plain.code, filled);
    PROP_CHECK_EQ(plain.comment, 0);
}

// A line that is only a line comment is a comment wherever it is added: after code, in a
// string left open on the line before, inside a block.
PROP(code_stats_prop_a_comment_line_is_a_comment_anywhere, 1000) {
    Str text = code_prop_text(p);
    Str ended = str_fmt(prop_arena(p), "%.*s\n", STR_ARG(text));
    Str more = str_fmt(prop_arena(p), "%.*s// x\n", STR_ARG(ended));
    prop_note(p, "\"%.*s\"", STR_ARG(text));
    const CodeSyntax *c = code_syntax_for_path(S("a.c"));
    CodeLines before = code_count_lines(ended, c), after = code_count_lines(more, c);
    PROP_CHECK_EQ(after.comment, before.comment + 1);
    PROP_CHECK_EQ(after.code, before.code);
    PROP_CHECK_EQ(after.blank, before.blank);
}

// A scan's parts add up to its whole: languages and binary files to the files, folders to the
// files and lines, languages to the lines.
PROP(code_stats_prop_a_scan_adds_up, 30) {
    static const char *const folders[] = {"", "a", "a/b", "d"};
    static const char *const names[] = {"x.c", "y.py", "z.md", "w.bin", "v.zz", "NOTES"};
    char dir[64];
    snprintf(dir, sizeof dir, "/tmp/wye-stats-prop-XXXXXX");
    if (!test_temp_dir(dir)) {
        PROP_CHECK(false);
        return;
    }
    Arena *arena = arena_new(0);
    for (usize i = 1; i < ARRAY_LEN(folders); i++)
        os_make_dir(str_cstr(arena, str_fmt(arena, "%s/%s", dir, folders[i])));
    u32 files = 0, drawn = 0;
    while (prop_more(p, &drawn, 5, 15)) {
        u32 where = prop_pick(p, ARRAY_LEN(folders)), name = prop_pick(p, ARRAY_LEN(names));
        Str text = code_prop_text(p);
        if (name == 3) text = str_fmt(arena, "%.*s%c", STR_ARG(text), 0);
        char *path = str_cstr(
            arena, str_fmt(arena, "%s/%s/%u%s", dir, folders[where], files++, names[name]));
        prop_note(p, "%s", path);
        PROP_CHECK(os_write_file(path, text));
    }
    ProjectSnapshot *snap = project_scan(dir);
    PROP_CHECK(snap != NULL);
    CodeStats *s = snap ? code_stats_scan(snap, S(""), NULL, NULL) : NULL;
    if (s) {
        PROP_CHECK_EQ(s->files, files);
        u64 lang_files = 0, folder_files = 0, folder_lines = 0, folder_code = 0, bytes = 0;
        CodeLines sum = {0};
        for (u32 i = 0; i < s->language_count; i++) {
            lang_files += s->languages[i].files;
            sum.code += s->languages[i].lines.code;
            sum.comment += s->languages[i].lines.comment;
            sum.blank += s->languages[i].lines.blank;
            bytes += s->languages[i].bytes;
            if (i) PROP_CHECK(s->languages[i - 1].lines.code >= s->languages[i].lines.code);
        }
        for (u32 i = 0; i < s->folder_count; i++) {
            folder_files += s->folders[i].files;
            folder_lines += s->folders[i].lines;
            folder_code += s->folders[i].code;
            if (i) PROP_CHECK(s->folders[i - 1].lines >= s->folders[i].lines);
        }
        for (u32 i = 1; i < s->largest_count; i++)
            PROP_CHECK(s->largest[i - 1].lines >= s->largest[i].lines);
        PROP_CHECK_EQ(lang_files + s->binary + s->unread, s->files);
        PROP_CHECK_EQ(folder_files, s->files);
        PROP_CHECK_EQ(folder_lines, code_lines_total(s->lines));
        PROP_CHECK_EQ(folder_code, s->lines.code);
        PROP_CHECK_EQ(sum.code, s->lines.code);
        PROP_CHECK_EQ(sum.comment, s->lines.comment);
        PROP_CHECK_EQ(sum.blank, s->lines.blank);
        PROP_CHECK_EQ(bytes + s->binary_bytes, s->bytes);
        PROP_CHECK(s->largest_count <= CODE_STATS_LARGEST);
    }
    code_stats_free(s);
    project_snapshot_free(snap);
    char *argv[] = {"rm", "-rf", dir, NULL};
    char out[16], err[64];
    usize len;
    process_capture(argv, out, sizeof out, &len, err, sizeof err, 5000);
    arena_free(arena);
}

// A sign-in's command line, read as a shell reads single quotes, gives back the command and
// its arguments as the agent wrote them: no word is split, joined or expanded.
PROP(acp_prop_login_line_keeps_every_word_as_it_is, 300) {
    Arena *arena = prop_arena(p);
    static const char *const pieces[] = {"a",    "login", " ",  "'",     "\"", "$HOME",
                                         "`id`", ";",     "\\", "--x=1", "&&", "|",
                                         "*",    "~",     "é",  "''",    "' '"};
    Str words[9];
    u32 count = 0;
    while (count < 9 && prop_more(p, &count, 3, 9)) {
        Str word = count == 1 ? S("x") : S(""); // a command is never empty
        u32 n = 0;
        while (prop_more(p, &n, 2, 6))
            word = str_concat(arena, word, prop_one_of(p, pieces, ARRAY_LEN(pieces)));
        words[count - 1] = word;
    }
    if (!prop_assume(p, count > 0)) return;
    ByteBuf json = {0};
    JsonWriter w = json_writer(&json);
    json_begin_object(&w);
    json_key(&w, "_meta");
    json_begin_object(&w);
    json_key(&w, "terminal-auth");
    json_begin_object(&w);
    json_key(&w, "command");
    json_write_str(&w, words[0]);
    json_key(&w, "args");
    json_begin_array(&w);
    for (u32 i = 1; i < count; i++) json_write_str(&w, words[i]);
    json_end_array(&w);
    json_end_object(&w);
    json_end_object(&w);
    json_end_object(&w);
    const JsonValue *method = json_parse(arena, (Str){(const char *)json.items, json.len}, NULL);
    Str line = acp_login_line(arena, method);
    prop_note(p, "line: %.*s", STR_ARG(line));
    // The shell's reading: text in single quotes is itself, \' outside them is a quote, a
    // space outside them ends a word. Anything else outside quotes would be the shell's to act on.
    Str got[16];
    u32 n = 0;
    ByteBuf word = {0};
    bool quoted = false, bare = false;
    for (usize i = 0; i < line.len; i++) {
        char c = line.ptr[i];
        if (quoted) {
            if (c == '\'')
                quoted = false;
            else
                array_push(&word, (u8)c);
        } else if (c == '\'') {
            quoted = true;
        } else if (c == '\\' && i + 1 < line.len && line.ptr[i + 1] == '\'') {
            array_push(&word, '\'');
            i++;
        } else if (c == ' ') {
            if (n < 16) got[n++] = str_dup(arena, (Str){(const char *)word.items, word.len});
            array_clear(&word);
        } else {
            bare = true;
        }
    }
    if (n < 16) got[n++] = str_dup(arena, (Str){(const char *)word.items, word.len});
    PROP_CHECK(!quoted && !bare);
    PROP_CHECK_EQ(n, count);
    for (u32 i = 0; i < count && i < n; i++) PROP_CHECK_STR(got[i], words[i]);
    array_free(&word);
    array_free(&json);
}

// --- following an agent ----------------------------------------------------------------------

// The span is a replacement that turns the old text into the new one, cuts no character in
// two, and leaves out everything the two share at the start and at the end that it can.
PROP(follow_prop_span_turns_the_text_before_into_the_text_after, 300) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *arena = scratch.arena;
    // Texts that share much: one made from the other by replacing a piece of it.
    Str before = prop_utf8(p, 60);
    Str after = prop_utf8(p, 60);
    if (prop_chance(p, 80)) {
        Str piece = prop_utf8(p, 12);
        usize a = prop_u32(p, (u32)before.len), b = a + prop_u32(p, (u32)(before.len - a));
        while (a > 0 && !utf8_is_boundary((u8)before.ptr[a])) a--;
        while (b < before.len && !utf8_is_boundary((u8)before.ptr[b])) b++;
        after = str_fmt(arena, "%.*s%.*s%.*s", STR_ARG(str_sub(before, 0, a)), STR_ARG(piece),
                        STR_ARG(str_sub(before, b, before.len)));
    }
    FollowSpan s = follow_span(before, after);
    prop_note(p, "span %zu..%zu -> %zu", s.start, s.old_end, s.new_end);
    PROP_CHECK(s.start <= s.old_end && s.old_end <= before.len);
    PROP_CHECK(s.start <= s.new_end && s.new_end <= after.len);
    if (s.start <= s.old_end && s.old_end <= before.len && s.start <= s.new_end &&
        s.new_end <= after.len) {
        Str made = str_fmt(arena, "%.*s%.*s%.*s", STR_ARG(str_sub(before, 0, s.start)),
                           STR_ARG(str_sub(after, s.start, s.new_end)),
                           STR_ARG(str_sub(before, s.old_end, before.len)));
        PROP_CHECK_STR(made, after);
        PROP_CHECK(utf8_valid(str_sub(before, s.start, s.old_end)));
        PROP_CHECK(utf8_valid(str_sub(after, s.start, s.new_end)));
        // Nothing shared is left at its ends, unless taking it would cut a character.
        Str old_part = str_sub(before, s.start, s.old_end);
        Str new_part = str_sub(after, s.start, s.new_end);
        if (old_part.len && new_part.len) {
            bool same_first = old_part.ptr[0] == new_part.ptr[0];
            bool same_last = old_part.ptr[old_part.len - 1] == new_part.ptr[new_part.len - 1];
            PROP_CHECK(!same_first || (u8)old_part.ptr[0] >= 0x80);
            PROP_CHECK(!same_last || (u8)old_part.ptr[old_part.len - 1] >= 0x80);
        }
        PROP_CHECK((s.old_end == s.start && s.new_end == s.start) == str_eq(before, after));
    }
    scratch_end(scratch);
}

// The lines of a range agree with counting line breaks by hand.
PROP(follow_prop_lines_agree_with_counting_line_breaks, 300) {
    Str text = prop_lines(p, 8, 6);
    u32 start = prop_u32(p, (u32)text.len + 2), end = prop_u32(p, (u32)text.len + 2);
    prop_note(p, "range %u..%u of %zu bytes", start, end, text.len);
    Rope rope = rope_from_str(text);
    u32 first, last;
    follow_lines(&rope, start, end, &first, &last);
    rope_free(&rope);
    u32 s = MIN(start, (u32)text.len), e = MIN(MAX(end, s), (u32)text.len);
    u32 want_first = 0, want_last = 0;
    for (u32 i = 0; i < e; i++) {
        if (text.ptr[i] != '\n') continue;
        if (i < s) want_first++;
        want_last++;
    }
    // The line after whole lines is not one of them.
    if (e > s && text.ptr[e - 1] == '\n') want_last--;
    PROP_CHECK_EQ(first, want_first);
    PROP_CHECK_EQ(last, want_last);
    PROP_CHECK(first <= last);
}

// A line an agent names is where that line starts, and never past the text.
PROP(follow_prop_line_offset_is_the_start_of_that_line, 200) {
    Str text = prop_lines(p, 8, 6);
    u32 line = prop_u32(p, 12);
    Rope rope = rope_from_str(text);
    u32 at = follow_line_offset(&rope, line);
    rope_free(&rope);
    u32 breaks = 0, want = 0, lines = 1;
    for (usize i = 0; i < text.len; i++) lines += text.ptr[i] == '\n';
    u32 row = line == 0 ? 0 : MIN(line, lines) - 1;
    for (u32 i = 0; i < text.len && breaks < row; i++)
        if (text.ptr[i] == '\n') {
            breaks++;
            want = i + 1;
        }
    PROP_CHECK_EQ(at, want);
    PROP_CHECK(at <= text.len);
}

// The tint only goes down with time, from 1 to 0, and is gone once its time is over.
PROP(follow_prop_fade_never_grows, 200) {
    u64 marked = prop_u64(p, 1000000), fade = prop_u64(p, 5000);
    u64 a = marked + prop_u64(p, 8000), b = a + prop_u64(p, 8000);
    f32 fa = follow_fade(marked, a, fade), fb = follow_fade(marked, b, fade);
    prop_note(p, "fade %llu: %f then %f", (unsigned long long)fade, (double)fa, (double)fb);
    PROP_CHECK(fa >= 0 && fa <= 1 && fb >= 0 && fb <= 1);
    PROP_CHECK(fb <= fa);
    PROP_CHECK((fb == 0) == (b - marked >= fade));
}

// Where a tool call says the agent is: the last location that names a file, whatever else
// the list holds.
PROP(acp_prop_tool_location_is_the_last_that_names_a_file, 200) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *arena = scratch.arena;
    ByteBuf json = {0};
    JsonWriter w = json_writer(&json);
    json_begin_array(&w);
    Str want_path = S("");
    u32 want_line = 0, count = 0;
    bool any = false;
    while (prop_more(p, &count, 3, 6)) {
        u32 kind = prop_pick(p, 5);
        if (kind == 0) {
            json_write_str(&w, S("not a place"));
            continue;
        }
        json_begin_object(&w);
        Str path = kind == 1 ? S("") : str_fmt(arena, "/p/f%u.c", prop_u32(p, 9));
        if (kind != 2) {
            json_key(&w, "path");
            json_write_str(&w, path);
        }
        i64 line = prop_i64(p, -3, 5000000000ll);
        bool with_line = prop_bool(p);
        if (with_line) {
            json_key(&w, "line");
            json_write_raw(&w, str_fmt(arena, "%lld", (long long)line));
        }
        json_end_object(&w);
        if (kind != 2 && path.len) {
            any = true;
            want_path = path;
            want_line = with_line && line > 0 && line <= (i64)UINT32_MAX ? (u32)line : 0;
        }
    }
    json_end_array(&w);
    Str text = str_dup(arena, (Str){(const char *)json.items, json.len});
    array_free(&json);
    prop_note(p, "locations: %.*s", STR_ARG(text));
    const JsonValue *v = json_parse(arena, text, NULL);
    PROP_CHECK(v != NULL);
    Str path = S("");
    u32 line = 0;
    bool found = acp_tool_location(v, &path, &line);
    PROP_CHECK_EQ(found, any);
    if (found && any) {
        PROP_CHECK_STR(path, want_path);
        PROP_CHECK_EQ(line, want_line);
    }
    scratch_end(scratch);
}

// The file a tool call changes by its content: the path of the last diff that names one,
// whatever else the content holds.
PROP(acp_prop_tool_diff_path_is_the_last_diff_that_names_a_file, 200) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *arena = scratch.arena;
    ByteBuf json = {0};
    JsonWriter w = json_writer(&json);
    json_begin_array(&w);
    Str want = S("");
    u32 count = 0;
    while (prop_more(p, &count, 3, 6)) {
        // 0 a string, 1 text content with a path, 2 a diff with no path, 3 one with an empty
        // path, 4 one with a path that is a number, 5 a diff with a path.
        u32 kind = prop_pick(p, 6);
        if (kind == 0) {
            json_write_str(&w, S("not a block"));
            continue;
        }
        Str path = str_fmt(arena, "/p/f%u.c", prop_u32(p, 9));
        json_begin_object(&w);
        json_key(&w, "type");
        json_write_str(&w, kind == 1 ? S("content") : S("diff"));
        if (kind == 1 || kind >= 3) {
            json_key(&w, "path");
            if (kind == 4)
                json_write_raw(&w, S("7"));
            else
                json_write_str(&w, kind == 3 ? S("") : path);
        }
        json_end_object(&w);
        if (kind == 5) want = path;
    }
    json_end_array(&w);
    Str text = str_dup(arena, (Str){(const char *)json.items, json.len});
    array_free(&json);
    prop_note(p, "content: %.*s", STR_ARG(text));
    const JsonValue *v = json_parse(arena, text, NULL);
    PROP_CHECK(v != NULL);
    Str path = S("");
    PROP_CHECK_EQ(acp_tool_diff_path(v, &path), want.len > 0);
    if (want.len) PROP_CHECK_STR(path, want);
    scratch_end(scratch);
}

// --- colors, guides, minimap, formulas, flowcharts -------------------------------------------

// A color written from its four parts reads back as those parts, in each of the forms.
PROP(css_prop_color_written_then_read_is_the_same, 300) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *arena = scratch.arena;
    u32 r = prop_u32(p, 255), g = prop_u32(p, 255), b = prop_u32(p, 255), a = prop_u32(p, 255);
    u32 form = prop_pick(p, 4);
    Str text = form == 0   ? str_fmt(arena, "#%02x%02x%02x%02x", r, g, b, a)
               : form == 1 ? str_fmt(arena, "#%02X%02X%02X", r, g, b)
               : form == 2 ? str_fmt(arena, "rgb(%u, %u, %u)", r, g, b)
                           : str_fmt(arena, "rgb(%u %u %u / %u%%)", r, g, b, a * 100 / 255);
    prop_note(p, "color: %.*s", STR_ARG(text));
    CssColor c = {0};
    PROP_CHECK_EQ(css_color_parse(text, &c), text.len);
    PROP_CHECK_EQ(c.r, r);
    PROP_CHECK_EQ(c.g, g);
    PROP_CHECK_EQ(c.b, b);
    if (form == 0) PROP_CHECK_EQ(c.a, a);
    if (form == 1 || form == 2) PROP_CHECK_EQ(c.a, 255);
    // Found again in a declaration, where it is, whatever stands around it.
    Str before = prop_from(p, S("ab -{};\n"), 12);
    Str line = str_fmt(arena, "%.*s\nx: %.*s;", STR_ARG(before), STR_ARG(text));
    CssColor found[4];
    u32 n = css_colors_find(line, found, ARRAY_LEN(found));
    PROP_CHECK(n >= 1);
    if (n) {
        PROP_CHECK_EQ(found[n - 1].start, before.len + 4);
        PROP_CHECK_EQ(found[n - 1].len, text.len);
    }
    scratch_end(scratch);
}

// Whatever the text, the colors found lie inside it, in order, without overlapping.
PROP(css_prop_colors_found_lie_in_the_text_in_order, 300) {
    Str text = prop_from(p, S("#0f9aAg rgb(,1 2%)/hsl\n:;."), 80);
    CssColor found[8];
    u32 n = css_colors_find(text, found, ARRAY_LEN(found));
    PROP_CHECK(n <= ARRAY_LEN(found));
    for (u32 i = 0; i < n; i++) {
        PROP_CHECK(found[i].len > 0 && (usize)found[i].start + found[i].len <= text.len);
        if (i) PROP_CHECK(found[i].start >= found[i - 1].start + found[i - 1].len);
    }
}

// The guides of a row never reach past the indentation of a row with text beside it.
PROP(guides_prop_blank_rows_stay_within_their_neighbours, 300) {
    u32 indent[16], extent[16], n = 0;
    bool blank[16];
    while (n < 16 && prop_more(p, &n, 6, 16)) {
        indent[n - 1] = prop_u32(p, 12);
        blank[n - 1] = prop_chance(p, 40);
    }
    indent_guide_extents(indent, blank, n, extent);
    for (u32 i = 0; i < n; i++) {
        if (!blank[i]) {
            PROP_CHECK_EQ(extent[i], indent[i]);
            continue;
        }
        // The nearest rows with text, each way.
        u32 up = UINT32_MAX, down = UINT32_MAX;
        for (u32 k = i; k-- > 0 && up == UINT32_MAX;)
            if (!blank[k]) up = indent[k];
        for (u32 k = i + 1; k < n && down == UINT32_MAX; k++)
            if (!blank[k]) down = indent[k];
        u32 want = MIN(up, down) == UINT32_MAX ? 0 : MIN(up, down);
        PROP_CHECK_EQ(extent[i], want);
    }
}

// The minimap's window holds the rows it says, and a point in it is a row of the text.
PROP(minimap_prop_window_and_rows_stay_in_the_text, 300) {
    u32 rows = prop_u32(p, 5000), fit = prop_u32(p, 600);
    f64 scrolled = (f64)prop_u32(p, 1000) / 1000.0;
    u32 first = minimap_first_row(rows, fit, scrolled);
    PROP_CHECK(first <= (rows > fit ? rows - fit : 0));
    u32 row = minimap_row_at(first, rows, (f32)prop_u32(p, 3000), 2);
    if (rows) PROP_CHECK(row >= MIN(first, rows - 1) && row < rows);
    u32 visible = prop_u32(p, 80);
    u32 top = minimap_top_for(row, visible, rows);
    PROP_CHECK(top <= row);
    PROP_CHECK(top <= (rows > visible ? rows - visible : 0));
    // Further down the text never means an earlier window.
    PROP_CHECK(minimap_first_row(rows, fit, MIN(scrolled + 0.1, 1.0)) >= first);
}

PROP(display_prop_row_starts_agree_with_single_rows, 200) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, prop_utf8(p, 300));
    DisplayMap *dm = dmap_new(b);
    dmap_set_wrap_width(dm, prop_u32(p, 2) ? 8 + prop_u32(p, 12) : 0);
    u32 lines = rope_line_count(buf_text(b));
    if (lines > 2) dmap_fold(dm, 0, 1 + prop_u32(p, lines - 2));
    dmap_sync(dm);
    u32 total = dmap_row_count(dm), first = prop_u32(p, total + 2), count = 1 + prop_u32(p, 40);
    DisplayRow *rows = arena_alloc_n(a, DisplayRow, count);
    u32 n = dmap_row_starts(dm, first, count, DMAP_MAX_LINE, a, rows);
    PROP_CHECK(n == (first < total ? MIN(count, total - first) : 0));
    for (u32 i = 0; i < n; i++) {
        DisplayRow r;
        PROP_CHECK(dmap_row(dm, first + i, a, &r));
        PROP_CHECK(r.buffer_row == rows[i].buffer_row && r.segment == rows[i].segment);
        PROP_CHECK(r.start == rows[i].start && r.end == rows[i].end);
        PROP_CHECK(r.count == rows[i].count && r.width == rows[i].width);
        PROP_CHECK(r.line_end == rows[i].line_end && r.fold_marker == rows[i].fold_marker);
        for (u32 k = 0; k < r.count; k++)
            PROP_CHECK(r.clusters[k].offset == rows[i].clusters[k].offset &&
                       r.clusters[k].col == rows[i].clusters[k].col);
    }
    dmap_free(dm);
    buf_free(b);
    arena_free(a);
}

PROP(minimap_prop_a_drag_and_back_returns, 300) {
    f64 from = (f64)prop_u32(p, 1000) / 1000.0;
    f32 travel = (f32)(1 + prop_u32(p, 2000));
    f32 dy = (f32)prop_u32(p, 4000) - 2000;
    f64 to = minimap_dragged(from, dy, travel);
    PROP_CHECK(to >= 0 && to <= 1);
    // Further down the strip is never further up the text.
    PROP_CHECK(minimap_dragged(from, dy + 1, travel) >= to);
    // Unless it met an end, the band moved by as much as the pointer.
    if (to > 0 && to < 1) PROP_CHECK(fabs((to - from) * (f64)travel - (f64)dy) < 0.001);
    PROP_CHECK(minimap_dragged(from, 0, travel) == from);
}

// A formula of valid text comes out as valid text on one line, whatever its commands.
PROP(math_prop_text_of_a_formula_is_valid_and_on_one_line, 300) {
    ArenaMark scratch = scratch_begin(NULL);
    static const char *const k_pieces[] = {"\\frac", "\\sqrt", "{",       "}",  "^",        "_",
                                           "x",      "12",     "\\alpha", "\\", "\\left(",  " ",
                                           "\n",     "é",      "[",       "]",  "\\mathbb", "R",
                                           "\\text", "+",      "&",       "~",  "\\\\"};
    ByteBuf latex = {0};
    u32 count = 0;
    while (prop_more(p, &count, 8, 40)) {
        Str piece = prop_one_of(p, k_pieces, ARRAY_LEN(k_pieces));
        array_append(&latex, (const u8 *)piece.ptr, piece.len);
    }
    Str in = {(const char *)latex.items, latex.len};
    prop_note(p, "formula: %.*s", STR_ARG(in));
    Str out = md_math_text(scratch.arena, in);
    PROP_CHECK(utf8_valid(out));
    PROP_CHECK(str_find_char(out, '\n') == STR_NPOS);
    PROP_CHECK(!out.len || (out.ptr[0] != ' ' && out.ptr[out.len - 1] != ' '));
    array_free(&latex);
    scratch_end(scratch);
}

// A chain of nodes written as a flowchart is read as those nodes and links, and laid out
// with every node inside the picture, apart from the others of its layer, and a layer after
// the node before it.
PROP(mermaid_prop_a_chain_is_read_and_laid_out_in_layers, 200) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *arena = scratch.arena;
    u32 nodes = prop_range_u32(p, 1, 12), extra = prop_u32(p, 6);
    bool across = prop_bool(p);
    Str text = str_fmt(arena, "flowchart %s\n", across ? "LR" : "TD");
    static const char *const k_links[] = {"-->", "---", "-.->", "==>", "-->|go|", "-- go -->"};
    static const char *const k_shapes[][2] = {{"[", "]"}, {"(", ")"}, {"{", "}"}, {"((", "))"}};
    for (u32 i = 0; i + 1 < nodes; i++) {
        u32 shape = prop_pick(p, 4);
        text =
            str_fmt(arena, "%.*s  n%u%sbox %u%s %s n%u\n", STR_ARG(text), i, k_shapes[shape][0], i,
                    k_shapes[shape][1], prop_one_of(p, k_links, ARRAY_LEN(k_links)).ptr, i + 1);
    }
    if (nodes == 1) text = str_fmt(arena, "%.*s  n0\n", STR_ARG(text));
    // Links between any two of them besides: back, over layers, onto itself.
    for (u32 i = 0; i < extra; i++)
        text = str_fmt(arena, "%.*s  n%u --> n%u\n", STR_ARG(text), prop_u32(p, nodes - 1),
                       prop_u32(p, nodes - 1));
    prop_note(p, "flowchart:\n%.*s", STR_ARG(text));
    MermaidGraph g;
    bool read = mermaid_parse(arena, text, &g);
    PROP_CHECK(read);
    if (read) {
        PROP_CHECK_EQ(g.node_count, nodes);
        PROP_CHECK_EQ(g.edge_count, nodes - 1 + extra);
        PROP_CHECK_EQ(g.across, across);
        mermaid_layout(&g, 8, 16, 24);
        for (u32 i = 0; i < g.node_count; i++) {
            const MermaidNode *n = &g.nodes[i];
            PROP_CHECK(n->x >= 0 && n->y >= 0 && n->w > 0 && n->h > 0);
            PROP_CHECK(n->x + n->w <= g.width && n->y + n->h <= g.height);
            for (u32 k = 0; k < i; k++) {
                const MermaidNode *o = &g.nodes[k];
                bool apart = n->x >= o->x + o->w || o->x >= n->x + n->w || n->y >= o->y + o->h ||
                             o->y >= n->y + n->h;
                PROP_CHECK(apart);
            }
        }
        for (u32 e = 0; e < g.edge_count; e++) {
            const MermaidEdge *edge = &g.edges[e];
            PROP_CHECK(edge->from < nodes && edge->to < nodes);
            // Pieces level or upright, inside the picture, and none through a node: a
            // piece may only touch a node at its own ends.
            for (int k = 0; k + 1 < MERMAID_POINTS; k++) {
                f32 x0 = MIN(edge->px[k], edge->px[k + 1]), x1 = MAX(edge->px[k], edge->px[k + 1]);
                f32 y0 = MIN(edge->py[k], edge->py[k + 1]), y1 = MAX(edge->py[k], edge->py[k + 1]);
                PROP_CHECK(x0 == x1 || y0 == y1);
                for (u32 i = 0; i < g.node_count; i++) {
                    const MermaidNode *nd = &g.nodes[i];
                    bool inside = x1 > nd->x + 0.5f && x0 < nd->x + nd->w - 0.5f &&
                                  y1 > nd->y + 0.5f && y0 < nd->y + nd->h - 0.5f;
                    if (inside) prop_note(p, "link %u, piece %d, through node %u", e, k, i);
                    PROP_CHECK(!inside);
                }
            }
            for (int k = 0; k < MERMAID_POINTS; k++)
                PROP_CHECK(edge->px[k] >= 0 && edge->px[k] <= g.width && edge->py[k] >= 0 &&
                           edge->py[k] <= g.height);
        }
    }
    scratch_end(scratch);
}

PROP(mermaid_prop_a_flowchart_with_subgraphs_is_drawn_inside_its_picture, 200) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *arena = scratch.arena;
    static const char *const k_ways[] = {"TD", "BT", "LR", "RL"};
    static const char *const k_links[] = {"-->", "<-->", "--o",       "x--x", "-.->",
                                          "==>", "--->", "-- go -->", "~~~"};
    static const char *const k_shapes[][2] = {{"[", "]"},   {"([", "])"},  {"[[", "]]"},
                                              {"[(", ")]"}, {"{{", "}}"},  {"[/", "/]"},
                                              {">", "]"},   {"(((", ")))"}};
    u32 nodes = prop_range_u32(p, 1, 10), groups = prop_u32(p, 3);
    Str text = str_fmt(arena, "flowchart %s\n", prop_one_of(p, k_ways, 4).ptr);
    // The nodes, each named with its shape once, some of them in subgraphs.
    for (u32 i = 0; i < nodes; i++) {
        u32 shape = prop_pick(p, ARRAY_LEN(k_shapes));
        bool grouped = groups && prop_chance(p, 50);
        if (grouped) text = str_fmt(arena, "%.*s  subgraph g%u [Group %u]\n", STR_ARG(text), i, i);
        text = str_fmt(arena, "%.*s  n%u%slabel %u%s\n", STR_ARG(text), i, k_shapes[shape][0], i,
                       k_shapes[shape][1]);
        if (grouped) text = str_fmt(arena, "%.*s  end\n", STR_ARG(text));
    }
    u32 links = prop_u32(p, 12);
    for (u32 i = 0; i < links; i++)
        text = str_fmt(arena, "%.*s  n%u %s n%u%s\n", STR_ARG(text), prop_u32(p, nodes - 1),
                       prop_one_of(p, k_links, ARRAY_LEN(k_links)).ptr, prop_u32(p, nodes - 1),
                       prop_chance(p, 20) ? " & n0" : "");
    if (prop_chance(p, 30)) text = str_fmt(arena, "%.*s  style n0 fill:#f00\n", STR_ARG(text));
    prop_note(p, "flowchart:\n%.*s", STR_ARG(text));
    MermaidScene s;
    bool drawn = mermaid_draw(arena, text, (MermaidMetrics){8, 16, 24}, &s);
    PROP_CHECK(drawn);
    if (drawn) {
        for (u32 i = 0; i < nodes; i++) {
            Str label = str_fmt(arena, "label %u", i);
            bool found = false;
            for (u32 k = 0; k < s.item_count && !found; k++)
                found = s.items[k].kind == MERMAID_ITEM_TEXT && str_eq(s.items[k].text, label);
            PROP_CHECK(found);
        }
        for (u32 k = 0; k < s.item_count; k++) {
            const MermaidItem *it = &s.items[k];
            if (it->kind == MERMAID_ITEM_RECT)
                PROP_CHECK(it->x >= -0.01f && it->y >= -0.01f && it->x + it->w <= s.width + 0.01f &&
                           it->y + it->h <= s.height + 0.01f);
            for (u32 q = 0; q < it->count; q++) {
                MermaidPoint pt = s.points[it->first + q];
                PROP_CHECK(pt.x >= -it->stroke_w && pt.y >= -it->stroke_w &&
                           pt.x <= s.width + it->stroke_w && pt.y <= s.height + it->stroke_w);
            }
        }
    }
    scratch_end(scratch);
}

// A glob of plain characters: no '*', '?', '[', '{' or backslash.
static Str ec_plain(Prop *p, u32 max_len) {
    return prop_from(p, S("abcAB.-_1/"), max_len);
}

PROP(editorconfig_prop_a_literal_pattern_matches_exactly_itself, 500) {
    Str name = ec_plain(p, 12);
    Str other = prop_chance(p, 50) ? name : ec_plain(p, 12);
    prop_note(p, "pattern \"%.*s\", path \"%.*s\"", STR_ARG(name), STR_ARG(other));
    if (!prop_assume(p, name.len && name.ptr[0] != '/' && name.ptr[name.len - 1] != '/' &&
                            str_find(name, S("//")) == STR_NPOS))
        return;
    PROP_CHECK(editorconfig_glob(name, name));
    if (str_find_char(name, '/') == STR_NPOS) {
        // Without a slash, the same name in any folder, and nothing else.
        Str in = str_concat(prop_arena(p), S("x/y/"), name);
        PROP_CHECK(editorconfig_glob(name, in));
        Str slash_name = str_concat(prop_arena(p), S("/"), name);
        PROP_CHECK_EQ(editorconfig_glob(name, other),
                      str_eq(other, name) || str_ends_with(other, slash_name));
    } else {
        Str rooted = str_concat(prop_arena(p), S("/"), name);
        PROP_CHECK_EQ(editorconfig_glob(name, other), str_eq(name, other) || str_eq(rooted, other));
    }
}

PROP(editorconfig_prop_a_star_matches_any_name_without_a_slash, 500) {
    Str prefix = prop_from(p, S("ab"), 3);
    Str name = prop_bytes(p, 16);
    prop_note(p, "prefix \"%.*s\", name of %zu bytes", STR_ARG(prefix), name.len);
    Arena *a = prop_arena(p);
    Str pattern = str_concat(a, S("dir/"), str_concat(a, prefix, S("*")));
    Str path = str_concat(a, S("dir/"), str_concat(a, prefix, name));
    bool slash = str_find_char(name, '/') != STR_NPOS;
    PROP_CHECK_EQ(editorconfig_glob(pattern, path), !slash);
    // `**` crosses folders.
    Str any = str_concat(a, S("dir/"), str_concat(a, prefix, S("**")));
    PROP_CHECK(editorconfig_glob(any, path));
}

PROP(editorconfig_prop_braces_are_either_alternative, 500) {
    static const char *const k_parts[] = {"a",    "b", "ab", "*",     "?",
                                          "[ab]", "",  "c*", "{a,b}", "{1..3}"};
    Arena *a = prop_arena(p);
    Str x = prop_one_of(p, k_parts, ARRAY_LEN(k_parts));
    Str y = prop_one_of(p, k_parts, ARRAY_LEN(k_parts));
    Str tail = prop_one_of(p, k_parts, ARRAY_LEN(k_parts));
    Str path = prop_from(p, S("abc12"), 4);
    Str both = str_fmt(a, "{%.*s,%.*s}%.*s", STR_ARG(x), STR_ARG(y), STR_ARG(tail));
    Str only_x = str_fmt(a, "%.*s%.*s", STR_ARG(x), STR_ARG(tail));
    Str only_y = str_fmt(a, "%.*s%.*s", STR_ARG(y), STR_ARG(tail));
    prop_note(p, "\"%.*s\" against \"%.*s\"", STR_ARG(both), STR_ARG(path));
    // An empty alternative leaves the other glob as it is, unless both are empty.
    if (!prop_assume(p, only_x.len && only_y.len)) return;
    PROP_CHECK_EQ(editorconfig_glob(both, path),
                  editorconfig_glob(only_x, path) || editorconfig_glob(only_y, path));
}

PROP(editorconfig_prop_a_range_is_the_numbers_in_it, 500) {
    i64 lo = prop_i64(p, -50, 50), hi = prop_i64(p, -50, 50), n = prop_i64(p, -80, 80);
    Arena *a = prop_arena(p);
    Str pattern = str_fmt(a, "f{%lld..%lld}", (long long)lo, (long long)hi);
    Str path = str_fmt(a, "f%lld", (long long)n);
    prop_note(p, "%.*s against %.*s", STR_ARG(pattern), STR_ARG(path));
    PROP_CHECK_EQ(editorconfig_glob(pattern, path), n >= MIN(lo, hi) && n <= MAX(lo, hi));
}

static bool ec_same(const EditorConfig *x, const EditorConfig *y) {
    return x->indent_style == y->indent_style && x->indent_size == y->indent_size &&
           x->indent_size_is_tab == y->indent_size_is_tab && x->tab_width == y->tab_width &&
           x->end_of_line == y->end_of_line && x->charset == y->charset &&
           x->trim_trailing_whitespace == y->trim_trailing_whitespace &&
           x->insert_final_newline == y->insert_final_newline &&
           x->max_line_length == y->max_line_length;
}

// A file of sections and keys from a small vocabulary.
static Str ec_file(Prop *p) {
    static const char *const k_lines[] = {
        "[*]",
        "[*.c]",
        "[src/**]",
        "[{a,b}.c]",
        "[x]",
        "root = true",
        "# comment",
        "indent_style = tab",
        "indent_style = space",
        "indent_size = 4",
        "indent_size = tab",
        "indent_size = unset",
        "tab_width = 8",
        "end_of_line = crlf",
        "charset = utf-8",
        "trim_trailing_whitespace = true",
        "insert_final_newline = false",
        "max_line_length = 120",
        "max_line_length = off",
        "garbage",
        "Indent_Size = 2",
    };
    Str text = S("");
    u32 n = 0;
    while (prop_more(p, &n, 8, 30))
        text = str_fmt(prop_arena(p), "%.*s%.*s\n", STR_ARG(text),
                       STR_ARG(prop_one_of(p, k_lines, ARRAY_LEN(k_lines))));
    return text;
}

PROP(editorconfig_prop_apply_is_idempotent, 300) {
    Str text = ec_file(p);
    static const char *const k_paths[] = {"a.c", "src/a.c", "src/d/b.h", "x", "b.c"};
    Str path = prop_one_of(p, k_paths, ARRAY_LEN(k_paths));
    prop_note(p, "%.*s on %.*s", STR_ARG(text), STR_ARG(path));
    EditorConfig once;
    editorconfig_init(&once);
    bool root = editorconfig_apply(&once, text, path);
    EditorConfig twice = once;
    PROP_CHECK_EQ(editorconfig_apply(&twice, text, path), root);
    PROP_CHECK(ec_same(&once, &twice));
    // Defaults too.
    EditorConfig d = once;
    editorconfig_defaults(&d);
    EditorConfig dd = d;
    editorconfig_defaults(&dd);
    PROP_CHECK(ec_same(&d, &dd));
    // Two files one after the other are the same as their text joined.
    Str more = ec_file(p);
    if (!prop_assume(p, str_find(more, S("root")) == STR_NPOS)) return;
    EditorConfig seq = once;
    editorconfig_apply(&seq, more, path);
    EditorConfig joined;
    editorconfig_init(&joined);
    editorconfig_apply(&joined,
                       str_fmt(prop_arena(p), "%.*s[__none__]\n%.*s", STR_ARG(text), STR_ARG(more)),
                       path);
    PROP_CHECK(ec_same(&seq, &joined));
}

// --- Emmet and tags -------------------------------------------------------------------------

static const char *const k_prop_tags[] = {"div", "p", "span", "ul", "li", "section", "em", "my-el"};

// An abbreviation from a small grammar: tags (or none, for an implicit one), a class, some
// multiplied, joined by '>', '+' and '^'.
static Str emmet_gen(Prop *p) {
    Arena *a = prop_arena(p);
    Str s = S("");
    u32 n = 0;
    do {
        if (n) s = str_concat(a, s, prop_one_of(p, (const char *const[]){">", "+", "^"}, 3));
        bool named = prop_chance(p, 80);
        if (named) s = str_concat(a, s, prop_one_of(p, k_prop_tags, ARRAY_LEN(k_prop_tags)));
        if (!named || prop_bool(p)) s = str_fmt(a, "%.*s.c%u", STR_ARG(s), prop_u32(p, 9));
        if (prop_chance(p, 30)) s = str_fmt(a, "%.*s*%u", STR_ARG(s), prop_range_u32(p, 1, 3));
    } while (prop_more(p, &n, 3, 5));
    return s;
}

static usize count_of(Str s, Str needle) {
    usize n = 0;
    for (usize i = 0; i + needle.len <= s.len; i++)
        n += memcmp(s.ptr + i, needle.ptr, needle.len) == 0;
    return n;
}

// Elements written open and closed with nothing between: "<p class=\"c\"></p>".
static usize count_empty(Str s) {
    usize n = 0;
    for (usize i = 0; i + 2 < s.len; i++) {
        if (s.ptr[i] != '>' || s.ptr[i + 1] != '<' || s.ptr[i + 2] != '/') continue;
        usize lt = i;
        while (lt > 0 && s.ptr[lt] != '<') lt--;
        n += s.ptr[lt] == '<' && s.ptr[lt + 1] != '/';
    }
    return n;
}

// Whether every tag of `s` is closed by the tag of its name, in order.
static bool tags_balanced(Str s) {
    Str stack[256];
    u32 depth = 0;
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] != '<') continue;
        bool closing = i + 1 < s.len && s.ptr[i + 1] == '/';
        usize from = i + 1 + closing, to = from;
        while (to < s.len && s.ptr[to] != '>' && s.ptr[to] != ' ') to++;
        Str name = str_sub(s, from, to);
        if (!closing) {
            if (depth == ARRAY_LEN(stack)) return false;
            stack[depth++] = name;
        } else if (!depth || !str_eq(stack[--depth], name)) {
            return false;
        }
    }
    return depth == 0;
}

PROP(emmet_prop_expansions_are_balanced_snippets, 300) {
    Arena *a = prop_arena(p);
    Str abbrev = emmet_gen(p);
    prop_note(p, "%.*s", STR_ARG(abbrev));
    Str out = {0};
    PROP_CHECK(emmet_expand(a, abbrev, EMMET_HTML, &out));
    Snippet sn = snippet_parse(a, out, S(""), S("  "), NULL);
    prop_note(p, "%.*s", STR_ARG(sn.text));
    PROP_CHECK(tags_balanced(sn.text));
    // Stops 1, 2, ... in the order of the text, then 0 at the end; one per empty element.
    PROP_CHECK(sn.count >= 2);
    for (u32 i = 0; i + 1 < sn.count; i++) PROP_CHECK_EQ(sn.stops[i].number, i + 1);
    PROP_CHECK_EQ(sn.stops[sn.count - 1].number, 0);
    PROP_CHECK_EQ(sn.stops[sn.count - 1].start, sn.text.len);
    for (u32 i = 1; i < sn.count; i++) PROP_CHECK(sn.stops[i - 1].start <= sn.stops[i].start);
    PROP_CHECK_EQ(count_empty(sn.text), sn.count - 1);
    // JSX differs only in class and className.
    Str jsx = {0};
    PROP_CHECK(emmet_expand(a, abbrev, EMMET_JSX, &jsx));
    PROP_CHECK_EQ(jsx.len, out.len + 4 * count_of(out, S(" class=")));
}

PROP(emmet_prop_multiplication_makes_numbered_copies, 200) {
    Arena *a = prop_arena(p);
    Str tag = prop_one_of(p, k_prop_tags, ARRAY_LEN(k_prop_tags));
    u32 n = prop_range_u32(p, 1, 40);
    bool reverse = prop_bool(p);
    Str abbrev = str_fmt(a, "%.*s.c%s*%u", STR_ARG(tag), reverse ? "$@-" : "$", n);
    prop_note(p, "%.*s", STR_ARG(abbrev));
    Str out = {0};
    PROP_CHECK(emmet_expand(a, abbrev, EMMET_HTML, &out));
    PROP_CHECK_EQ(count_of(out, str_fmt(a, "<%.*s ", STR_ARG(tag))), n);
    PROP_CHECK_EQ(count_of(out, str_fmt(a, "</%.*s>", STR_ARG(tag))), n);
    for (u32 k = 1; k <= n; k++) {
        Str one = str_fmt(a, "<%.*s class=\"c%u\">", STR_ARG(tag), k);
        PROP_CHECK_EQ(count_of(out, one), 1);
        // Copy k is the k-th, or the (n - k + 1)-th counting down.
        usize at = str_find(out, one);
        u32 before = (u32)count_of(str_sub(out, 0, at), str_fmt(a, "<%.*s ", STR_ARG(tag)));
        PROP_CHECK_EQ(before + 1, reverse ? n - k + 1 : k);
    }
}

// A well-formed document of nested elements, with text, comments and self-closing tags that
// must be skipped; `pairs` gets the name ranges of each element's two tags.
static void tags_gen(Prop *p, Arena *a, Str *doc, U32Array *pairs, u32 depth) {
    u32 n = 0;
    while (prop_more(p, &n, 2, depth ? 3 : 4)) {
        u32 kind = depth >= 4 ? 0 : prop_pick(p, 4);
        if (kind == 0) {
            *doc = str_concat(a, *doc, prop_from(p, S("ab =&>"), 6));
            if (prop_chance(p, 20)) *doc = str_concat(a, *doc, S(" < b "));
        } else if (kind == 1) {
            *doc = str_concat(a, *doc, S("<!-- </div> <p> -->"));
        } else if (kind == 2) {
            *doc = str_concat(a, *doc, S("<img src=\"x\"/>"));
        } else {
            Str name = prop_one_of(p, k_prop_tags, ARRAY_LEN(k_prop_tags));
            u32 open = (u32)doc->len + 1;
            Str attrs = prop_bool(p) ? S(" title=\"a>b </p>\"") : S("");
            *doc = str_fmt(a, "%.*s<%.*s%.*s>", STR_ARG(*doc), STR_ARG(name), STR_ARG(attrs));
            usize slot = pairs->len;
            for (int k = 0; k < 4; k++) array_push(pairs, 0);
            tags_gen(p, a, doc, pairs, depth + 1);
            u32 close = (u32)doc->len + 2;
            *doc = str_fmt(a, "%.*s</%.*s>", STR_ARG(*doc), STR_ARG(name));
            pairs->items[slot] = open;
            pairs->items[slot + 1] = open + (u32)name.len;
            pairs->items[slot + 2] = close;
            pairs->items[slot + 3] = close + (u32)name.len;
        }
    }
}

PROP(html_tag_prop_pairs_are_found_from_either_name, 300) {
    Arena *a = prop_arena(p);
    Str doc = S("");
    U32Array pairs = {0};
    tags_gen(p, a, &doc, &pairs, 0);
    prop_note(p, "%.*s", STR_ARG(doc));
    for (int mode = 0; mode < 3; mode++) {
        bool jsx = mode == 1, xml = mode == 2;
        for (usize i = 0; i < pairs.len; i += 4) {
            u32 os = pairs.items[i], oe = pairs.items[i + 1], cs = pairs.items[i + 2],
                ce = pairs.items[i + 3];
            u32 at = os + prop_u32(p, oe - os), s = 0, e = 0, ps = 0, pe = 0;
            PROP_CHECK(html_tag_pair(doc, at, jsx, xml, &s, &e, &ps, &pe));
            PROP_CHECK(s == os && e == oe && ps == cs && pe == ce);
            at = cs + prop_u32(p, ce - cs);
            PROP_CHECK(html_tag_pair(doc, at, jsx, xml, &s, &e, &ps, &pe));
            PROP_CHECK(s == cs && e == ce && ps == os && pe == oe);
        }
    }
    array_free(&pairs);
}

PROP(html_tag_prop_close_after_an_opening_tag, 300) {
    Arena *a = prop_arena(p);
    char first = "abcxyzABC"[prop_pick(p, 9)];
    Str name = str_concat(a, (Str){&first, 1}, prop_from(p, S("abcxyz019-:._"), 8));
    Str before = prop_from(p, S("ab \n</>p=\""), 20);
    for (int mode = 0; mode < 3; mode++) {
        bool jsx = mode == 1, xml = mode == 2;
        Str attrs = prop_one_of(p, (const char *const[]){"", " id=\"v>w\"", " a='<b>'", " x"}, 4);
        if (jsx && prop_bool(p)) attrs = S(" on={() => a > b}");
        Str text = str_fmt(a, "%.*s <%.*s%.*s>", STR_ARG(before), STR_ARG(name), STR_ARG(attrs));
        prop_note(p, "%d: %.*s", mode, STR_ARG(text));
        PROP_CHECK_STR(html_close_tag(a, text, jsx, xml), str_fmt(a, "</%.*s>", STR_ARG(name)));
        // Written self-closing, or closed, it gets nothing.
        Str self = str_fmt(a, "%.*s <%.*s%.*s/>", STR_ARG(before), STR_ARG(name), STR_ARG(attrs));
        PROP_CHECK_EQ(html_close_tag(a, self, jsx, xml).len, 0);
        Str closed = str_fmt(a, "%.*s</%.*s>", STR_ARG(text), STR_ARG(name));
        PROP_CHECK_EQ(html_close_tag(a, closed, jsx, xml).len, 0);
    }
}

// --- the inline assistant ---------------------------------------------------------------------

// Text in a fence comes back as it was, with the ending the part had.
PROP(inline_assist_prop_fenced_text_comes_back, 300) {
    Str text = prop_from(p, S("abc xyz\n\t{}();=+-"), 120);
    Str part = prop_bool(p) ? S("old\n") : S("old");
    prop_note(p, "text \"%.*s\"", STR_ARG(text));
    Arena *a = prop_arena(p);
    Str answer = str_fmt(a, "```\n%.*s\n```", STR_ARG(text));
    Str out;
    PROP_CHECK(inline_assist_answer(a, answer, part, &out));
    Str want = text;
    if (part.len == 3)
        while (want.len && want.ptr[want.len - 1] == '\n') want.len--;
    else
        want = str_fmt(a, "%.*s\n", STR_ARG(text));
    PROP_CHECK_STR(out, want);
}

// Whatever a model answers, a command typed in a terminal is one line with no control character.
PROP(inline_assist_prop_command_is_one_printable_line, 500) {
    Str answer = prop_bool(p) ? prop_utf8(p, 200) : prop_bytes(p, 200);
    Arena *a = prop_arena(p);
    Str out;
    bool more;
    if (inline_assist_command(a, answer, &out, &more)) {
        PROP_CHECK(out.len > 0 && utf8_valid(out));
        for (usize i = 0; i < out.len; i++)
            PROP_CHECK((u8)out.ptr[i] >= 0x20 && out.ptr[i] != 0x7f);
        PROP_CHECK(str_find(out, S("\xc2\x85")) == STR_NPOS);
    }
}

// Checkpoints against a simple model: a list of (note, path -> what the file was) maps, over
// any sequence of changes to a few files, restores and forgotten messages.
typedef struct CheckpointModel {
    u32 note;
    u32 count;
    u32 paths[4]; // in the order first changed
    u32 versions[4];
} CheckpointModel;

PROP(checkpoint_prop_agrees_with_a_model, 300) {
    Arena *a = prop_arena(p);
    Checkpoints *c = checkpoints_new();
    CheckpointModel model[64];
    u32 count = 0, note = 0, version[4] = {0}, steps = 0;
    static const char *const paths[] = {"/p/a", "/p/b", "/p/c", "/p/d"};
    while (prop_more(p, &steps, 20, 60) && !prop_failed(p)) {
        u32 op = prop_pick(p, 4);
        if (op <= 1) {
            // The agent changes a file, at this message or a later one, or an older one.
            u32 at = prop_chance(p, 15) ? prop_u32(p, note) : note + prop_u32(p, 2);
            u32 f = prop_u32(p, 3);
            prop_note(p, "touch note %u file %u", at, f);
            if (count && at < model[count - 1].note) at = model[count - 1].note;
            if (!count || model[count - 1].note != at)
                model[count++] = (CheckpointModel){.note = at};
            for (u32 k = 0; k < count; k++) {
                bool has = false;
                for (u32 i = 0; i < model[k].count; i++) has |= model[k].paths[i] == f;
                if (has) continue;
                model[k].paths[model[k].count] = f;
                model[k].versions[model[k].count++] = version[f];
            }
            CheckpointFile file = {.path = str_from_cstr(paths[f]),
                                   .existed = version[f] > 0,
                                   .text = str_fmt(a, "v%u", version[f])};
            PROP_CHECK(checkpoints_touch(c, at, &file));
            version[f]++;
            note = MAX(note, at);
        } else if (op == 2) {
            // Restore a message: the files go back, and that checkpoint and later ones go.
            u32 at = prop_u32(p, note + 1);
            prop_note(p, "restore note %u", at);
            u32 want = 0;
            while (want < count && model[want].note < at) want++;
            u32 index;
            bool found = checkpoints_find(c, at, &index);
            PROP_CHECK_EQ(found, want < count);
            if (!found || want >= count) continue;
            PROP_CHECK_EQ(index, want);
            for (u32 i = 0; i < model[want].count; i++)
                version[model[want].paths[i]] = model[want].versions[i];
            checkpoints_drop_from(c, index);
            count = want;
        } else {
            u32 at = prop_u32(p, note + 1);
            prop_note(p, "forget from note %u", at);
            checkpoints_forget_notes(c, at);
            while (count && model[count - 1].note >= at) count--;
        }
        PROP_CHECK_EQ(checkpoints_count(c), count);
        u32 *notes;
        PROP_CHECK_EQ(checkpoints_notes(c, a, &notes), count);
        for (u32 k = 0; k < count && k < checkpoints_count(c); k++) {
            PROP_CHECK_EQ(notes[k], model[k].note);
            CheckpointFile *files;
            u32 n = checkpoints_files(c, k, a, &files);
            PROP_CHECK_EQ(n, model[k].count);
            PROP_CHECK(checkpoints_complete(c, k));
            for (u32 i = 0; i < n && i < model[k].count; i++) {
                PROP_CHECK_STR(files[i].path, str_from_cstr(paths[model[k].paths[i]]));
                PROP_CHECK_STR(files[i].text, str_fmt(a, "v%u", model[k].versions[i]));
                PROP_CHECK_EQ(files[i].existed, model[k].versions[i] > 0);
            }
        }
    }
    checkpoints_free(c);
}

// Contents a rule file may have: a header of known and other keys, or not, then text.
static Str rule_contents(Prop *p) {
    Arena *a = prop_arena(p);
    Str out = S("");
    if (prop_bool(p)) {
        static const char *const lines[] = {
            "title: T",   "default: true", "default: false", "Default: TRUE", "",
            "author: me", "not a key",     "title:",         "x: ---"};
        out = S("---\n");
        u32 n = 0;
        while (prop_more(p, &n, 3, 6))
            out = str_fmt(a, "%.*s%.*s\n", STR_ARG(out),
                          STR_ARG(prop_one_of(p, lines, ARRAY_LEN(lines))));
        if (prop_chance(p, 80)) out = str_concat(a, out, S("---\n"));
    }
    Str body = prop_bool(p) ? prop_lines(p, 5, 20) : prop_from(p, S("-\n: abtd"), 40);
    return str_concat(a, out, body);
}

// Setting `default:` gives it back as set, and the same text and title.
PROP(rule_prop_set_default_round_trip, 500) {
    Arena *a = prop_arena(p);
    Str contents = rule_contents(p);
    bool on = prop_bool(p);
    prop_note(p, "contents \"%.*s\", on %d", STR_ARG(contents), on);
    Rule before = rule_parse(S("r"), contents);
    Str set = rule_set_default(a, contents, on);
    Rule after = rule_parse(S("r"), set);
    PROP_CHECK_EQ(after.is_default, on);
    PROP_CHECK_STR(after.text, before.text);
    PROP_CHECK_STR(after.title, before.title);
    PROP_CHECK_STR(rule_set_default(a, set, on), set);
}

// A profile of the settings offers exactly the tools it sets to true, and the servers' tools
// as it says.
PROP(ai_profile_prop_offers_what_it_sets, 300) {
    Arena *a = prop_arena(p);
    u32 count;
    const AiTool *tools = tools_builtin(&count);
    bool on[64] = {0};
    Str json = S("{\"default_profile\": \"mine\", \"profiles\": {\"mine\": {\"tools\": {");
    u32 n = 0;
    for (u32 i = 0; i < count; i++) {
        u32 how = prop_pick(p, 3); // left out, false, true
        if (!how) continue;
        on[i] = how == 2;
        json = str_fmt(a, "%.*s%s\"%.*s\": %s", STR_ARG(json), n++ ? ", " : "",
                       STR_ARG(tools[i].name), on[i] ? "true" : "false");
    }
    if (prop_bool(p))
        json = str_fmt(a, "%.*s%s\"unknown_tool\": true", STR_ARG(json), n ? ", " : "");
    bool mcp = prop_bool(p);
    json = str_fmt(a, "%.*s}, \"enable_all_context_servers\": %s}}}", STR_ARG(json),
                   mcp ? "true" : "false");
    prop_note(p, "%.*s", STR_ARG(json));
    AiProfiles profiles;
    ai_profiles_load(&profiles, json_parse(a, json, NULL));
    PROP_CHECK_EQ(profiles.count, 4);
    PROP_CHECK_EQ(profiles.chosen, 3);
    const AiProfile *mine = &profiles.items[profiles.chosen];
    for (u32 i = 0; i < count; i++) PROP_CHECK_EQ(ai_profile_offers(mine, tools[i].name), on[i]);
    PROP_CHECK_EQ(ai_profile_offers(mine, S("server__tool")), mcp);
    PROP_CHECK(!ai_profile_offers(mine, S("unknown_tool")));
    // The built-in ones are as they were.
    PROP_CHECK_EQ(profiles.items[0].tools_off, 0);
}

// Whatever the bytes, the text is valid UTF-8 and at most HTML_TEXT_MAX bytes.
PROP(html_text_prop_valid_and_bounded, 500) {
    Arena *a = prop_arena(p);
    Str html = prop_pick(p, 3) == 0 ? prop_bytes(p, 300)
               : prop_bool(p)       ? prop_from(p, S("<>/=\"' &#;xp aliprehdvbr!-\n\xc3\xa9"), 300)
                                    : prop_utf8(p, 300);
    prop_note(p, "html \"%.*s\"", STR_ARG(html));
    Str title;
    Str out = html_to_text(a, html, &title);
    PROP_CHECK(utf8_valid(out) && utf8_valid(title));
    PROP_CHECK(out.len <= HTML_TEXT_MAX);
}

// Text without '<' or '&' comes out with its words as they were, runs of white space made one
// space, none at either end.
PROP(html_text_prop_plain_text_keeps_its_words, 500) {
    Arena *a = prop_arena(p);
    Str text = prop_from(p, S("abc XYZ 019.,;:!?\n\t\r-_/()[]\"'>"), 200);
    prop_note(p, "text \"%.*s\"", STR_ARG(text));
    ByteBuf want = {0};
    bool space = false;
    for (usize i = 0; i < text.len; i++) {
        char ch = text.ptr[i];
        if (ch == ' ' || ch == '\n' || ch == '\t' || ch == '\r') {
            space = want.len > 0;
            continue;
        }
        if (space) array_push(&want, ' ');
        space = false;
        array_push(&want, (u8)ch);
    }
    PROP_CHECK_STR(html_to_text(a, text, NULL),
                   str_dup(a, (Str){(const char *)want.items, want.len}));
    array_free(&want);
}

// --- python_env ---------------------------------------------------------------------------

// A version cleaned is clean: cleaning it again changes nothing, and it is made of at most
// three numbers with dots between them.
PROP(python_prop_version_clean_is_idempotent, 500) {
    Str text = prop_chance(p, 50) ? prop_from(p, S("0123456789. abPy+-"), 24) : prop_ascii(p, 24);
    prop_note(p, "text \"%.*s\"", STR_ARG(text));
    char v[24], again[24];
    if (!python_version_clean(text, v, sizeof v)) {
        PROP_CHECK_EQ(v[0], 0);
        return;
    }
    PROP_CHECK(python_version_clean(str_from_cstr(v), again, sizeof again));
    PROP_CHECK_STR(str_from_cstr(again), str_from_cstr(v));
    u32 dots = 0;
    usize n = strlen(v);
    PROP_CHECK(n > 0 && v[0] != '.' && v[n - 1] != '.');
    for (usize i = 0; i < n; i++) {
        PROP_CHECK((v[i] >= '0' && v[i] <= '9') || v[i] == '.');
        if (v[i] == '.') {
            dots++;
            PROP_CHECK(i + 1 < n && v[i + 1] != '.');
        }
    }
    PROP_CHECK(dots <= 2);
}

// A pyvenv.cfg written from its parts reads back as them, whatever else is in the file and
// however the lines are spaced.
PROP(python_prop_pyvenv_cfg_reads_what_was_written, 400) {
    Arena *a = prop_arena(p);
    char version[24];
    snprintf(version, sizeof version, "%u.%u.%u", prop_u32(p, 4), prop_u32(p, 30), prop_u32(p, 99));
    Str home = str_fmt(a, "/%.*s", STR_ARG(prop_from(p, S("abc/_-."), 20)));
    Str prompt = prop_from(p, S("abcXYZ-_"), 10);
    static const char *const k_noise[] = {"include-system-site-packages = false\n",
                                          "# a comment\n",
                                          "\n",
                                          "implementation = CPython\n",
                                          "uv = 0.4.1\n",
                                          "words without a sign\n"};
    Str lines[3] = {str_fmt(a, "%s%s=%s%s", prop_bool(p) ? "version" : "version_info",
                            prop_bool(p) ? " " : "", prop_bool(p) ? " " : "", version),
                    str_fmt(a, "home%s=%s%.*s", prop_bool(p) ? " " : "", prop_bool(p) ? "  " : "",
                            STR_ARG(home)),
                    str_fmt(a, "prompt = %.*s", STR_ARG(prompt))};
    Str text = S("");
    u32 order = prop_u32(p, 5);
    static const u8 k_orders[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2},
                                      {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    for (u32 i = 0; i < 3; i++) {
        u32 n = 0;
        while (prop_more(p, &n, 1, 3))
            text = str_concat(a, text, prop_one_of(p, k_noise, ARRAY_LEN(k_noise)));
        text = str_fmt(a, "%.*s%.*s%s", STR_ARG(text), STR_ARG(lines[k_orders[order][i]]),
                       prop_bool(p) ? "\r\n" : "\n");
    }
    prop_note(p, "file:\n%.*s", STR_ARG(text));
    PyvenvCfg c;
    PROP_CHECK(pyvenv_cfg_parse(text, &c));
    PROP_CHECK_STR(str_from_cstr(c.version), str_from_cstr(version));
    PROP_CHECK_STR(str_from_cstr(c.home), str_trim(home));
    PROP_CHECK_STR(str_from_cstr(c.prompt), prompt);
}

// What the parsers of the project's files accept is a plain name, bounded and terminated,
// on any bytes.
PROP(python_prop_names_from_files_are_plain, 500) {
    Str text = prop_chance(p, 60)
                   ? str_concat(prop_arena(p), prop_chance(p, 50) ? S("name: ") : S(""),
                                prop_from(p, S("abc3.12-_+/ '\"#\n"), 30))
                   : prop_bytes(p, 40);
    char name[16];
    bool (*const parsers[2])(Str, char *, usize) = {python_version_file_parse,
                                                    python_conda_name_parse};
    for (int i = 0; i < 2; i++) {
        memset(name, 'x', sizeof name);
        if (!parsers[i](text, name, sizeof name)) {
            PROP_CHECK_EQ(name[0], 0);
            continue;
        }
        usize n = strnlen(name, sizeof name);
        PROP_CHECK(n > 0 && n < sizeof name);
        PROP_CHECK(name[0] != '-' && name[0] != '.');
        for (usize k = 0; k < n; k++)
            PROP_CHECK(name[k] != '/' && name[k] != ' ' && name[k] != '\n' && name[k] != 0);
    }
}

// An answer written as JSON is read back the same, and what is read is always absolute.
PROP(python_prop_env_json_round_trip, 400) {
    Arena *a = prop_arena(p);
    PythonEnv e = {.source = (PythonSource)prop_u32(p, PYTHON_SOURCE_COUNT - 1),
                   .flavor = (PythonFlavor)prop_u32(p, PYTHON_CONDA),
                   .bad_setting = prop_bool(p)};
    Str alphabet = S("abc/ .-_\"\\'");
    if (prop_bool(p))
        snprintf(e.python, sizeof e.python, "/%.*s", STR_ARG(prop_from(p, alphabet, 40)));
    if (prop_bool(p)) snprintf(e.env, sizeof e.env, "/%.*s", STR_ARG(prop_from(p, alphabet, 40)));
    if (prop_bool(p))
        snprintf(e.version, sizeof e.version, "%u.%u", prop_u32(p, 9), prop_u32(p, 40));
    snprintf(e.name, sizeof e.name, "%.*s", STR_ARG(prop_from(p, alphabet, 30)));
    snprintf(e.held, sizeof e.held, "%.*s", STR_ARG(prop_from(p, alphabet, 30)));
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    python_env_write(&w, &e);
    Str json = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    prop_note(p, "json %.*s", STR_ARG(json));
    PythonEnv back;
    PROP_CHECK(python_env_read(json, &back));
    PROP_CHECK(python_env_same(&e, &back));
    char label[256];
    python_env_label(&back, label, sizeof label);
    PROP_CHECK(strlen(label) < sizeof label);
    // Any other text is read or refused, and what is read holds no relative path.
    Str other = prop_chance(p, 50)
                    ? prop_ascii(p, 60)
                    : str_fmt(a, "{\"source\":%u,\"flavor\":%u,\"python\":\"%.*s\"}",
                              prop_u32(p, 9), prop_u32(p, 4), STR_ARG(prop_from(p, S("/ab."), 8)));
    if (python_env_read(other, &back)) {
        PROP_CHECK(!back.python[0] || back.python[0] == '/');
        PROP_CHECK(!back.env[0] || back.env[0] == '/');
        PROP_CHECK(back.source < PYTHON_SOURCE_COUNT);
    }
}

// The shell prefix of an environment, given to a real shell, sets exactly the folder that
// was asked for and puts its bin first in PATH: no character of a path ends the quoting.
PROP(python_prop_shell_prefix_quotes_any_path, 40) {
    Arena *a = prop_arena(p);
    PythonEnv e = {.flavor = prop_bool(p) ? PYTHON_VENV : PYTHON_CONDA};
    Str path = prop_from(p, S("ab c'\"$`\\;&|*(é\n"), 24);
    snprintf(e.env, sizeof e.env, "/%.*s", STR_ARG(path));
    Str prefix = python_env_shell_prefix(&e, a);
    prop_note(p, "prefix %.*s", STR_ARG(prefix));
    char *script = str_cstr(
        a, str_fmt(a, "PATH=/usr/bin:/bin; %.*sprintf '%%s|%%s' \"$%s\" \"$PATH\"", STR_ARG(prefix),
                   e.flavor == PYTHON_CONDA ? "CONDA_PREFIX" : "VIRTUAL_ENV"));
    char *argv[] = {"/bin/sh", "-c", script, NULL};
    char out[512], err[128];
    usize len = 0;
    PROP_CHECK_EQ(process_capture(argv, out, sizeof out, &len, err, sizeof err, 10000), 0);
    PROP_CHECK_STR(((Str){out, len}), str_fmt(a, "%s|%s/bin:/usr/bin:/bin", e.env, e.env));
}

// Code cells cover a text that has markers: one starts where the other ends, each marker
// line starts one, every offset is in exactly the cell that holds it, and nothing of the text
// is in two cells or (but for blank lines above the first) in none.
PROP(cells_prop_cover_the_text, 300) {
    Arena *a = prop_arena(p);
    Str text = prop_from(p, S("# %x\n \n\n#%%"), 60);
    prop_note(p, "text %.*s", STR_ARG(text));
    Rope rope = rope_from_str(text);
    Array(u32) markers = {0};
    u32 count = 0;
    for (u32 at = 0; at < text.len;) {
        usize nl = str_find_char(str_sub(text, at, text.len), '\n');
        Str line = str_sub(text, at, nl == STR_NPOS ? text.len : at + nl);
        Str title;
        bool md;
        if (cell_marker_parse(line, &title, &md)) {
            array_push(&markers, at);
            count++;
        }
        // Offsets that are not markers do not make cells.
        if (prop_bool(p)) array_push(&markers, at + prop_u32(p, 3));
        if (nl == STR_NPOS) break;
        at += (u32)nl + 1;
    }
    CodeCells cells = {0};
    cells_build(&rope, markers.items, markers.len, a, &cells);
    u32 marked = 0;
    for (usize i = 0; i < cells.len; i++) {
        const CodeCell *c = &cells.items[i];
        marked += c->marked;
        PROP_CHECK(c->offset <= c->body && c->body <= c->end && c->end <= text.len);
        PROP_CHECK_EQ(c->end, i + 1 < cells.len ? cells.items[i + 1].offset : text.len);
        PROP_CHECK(c->marked || i == 0);
        if (c->marked) PROP_CHECK_EQ(rope_line_start(&rope, c->row), c->offset);
        for (u32 at = c->offset; at < c->end; at++)
            PROP_CHECK_EQ(cells_find(cells.items, cells.len, at), i);
        // What a cell runs is made of its own lines, and never of a marker.
        Str code = cell_code(&rope, c, a);
        PROP_CHECK(code.len <= c->end - c->body);
        PROP_CHECK(!code.len || !c->markdown);
    }
    PROP_CHECK_EQ(marked, count);
    if (cells.len) {
        Str above = str_sub(text, 0, cells.items[0].offset);
        PROP_CHECK(str_trim(above).len == 0);
        PROP_CHECK_EQ(cells_find(cells.items, cells.len, (u32)text.len), cells.len - 1);
    } else {
        PROP_CHECK_EQ(count, 0);
    }
    array_free(&cells);
    array_free(&markers);
    rope_free(&rope);
}

// Typing a cell into an interpreter sends every visible character of it, in order, and
// nothing that a terminal takes as a command: no control character but Enter and the tab of
// an indentation, and an escape only in the two brackets of a paste.
PROP(cells_prop_paste_sends_the_code_and_no_controls, 300) {
    Arena *a = prop_arena(p);
    Str code = prop_from(p, S("ab:= \t\n\n\x1b\x03\x7f[2~if else"), 60);
    bool bracketed = prop_bool(p);
    prop_note(p, "bracketed %d", bracketed);
    Str sent = cell_paste(a, code, bracketed);
    Str body = sent;
    if (bracketed) {
        PROP_CHECK(str_starts_with(sent, S("\x1b[200~")) && str_ends_with(sent, S("\x1b[201~")));
        if (sent.len >= 12) body = str_sub(sent, 6, sent.len - 6);
    }
    char *want = arena_push(a, code.len + 1, 1), *got = arena_push(a, body.len + 1, 1);
    usize nw = 0, ng = 0;
    for (usize i = 0; i < code.len; i++)
        if ((u8)code.ptr[i] > 0x20 && code.ptr[i] != 0x7f) want[nw++] = code.ptr[i];
    for (usize i = 0; i < body.len; i++) {
        u8 c = (u8)body.ptr[i];
        PROP_CHECK(c >= 0x20 ? c != 0x7f : c == '\r' || c == '\t');
        if (c > 0x20) got[ng++] = (char)c;
    }
    PROP_CHECK_STR(((Str){got, ng}), ((Str){want, nw}));
    // Line by line, no empty line is sent before the first, nor two in a row.
    if (!bracketed) {
        PROP_CHECK(!body.len || body.ptr[0] != '\r');
        PROP_CHECK(str_find(body, S("\r\r\r")) == STR_NPOS);
        PROP_CHECK(!body.len || body.ptr[body.len - 1] == '\r');
    }
}

// A notebook as a simple model has it: its cells, each with a kind, a text and a number the
// reader knows nothing about, which must stay with its cell through every change.
typedef struct NbModelCell {
    NbCellKind kind;
    Str source;
    i64 keep; // -1 for a cell the notebook made itself
} NbModelCell;

static Str nb_model_text(Prop *p, Arena *a, const NbModelCell *cells, u32 count, bool pretty) {
    ByteBuf b = {0};
    JsonWriter w = pretty ? json_writer_pretty(&b, 1) : json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "later");
    json_write_str(&w, S("kept"));
    json_key(&w, "cells");
    json_begin_array(&w);
    for (u32 i = 0; i < count; i++) {
        json_begin_object(&w);
        json_key(&w, "cell_type");
        json_write_str(&w, cells[i].kind == NB_CODE       ? S("code")
                           : cells[i].kind == NB_MARKDOWN ? S("markdown")
                                                          : S("raw"));
        json_key(&w, "keep");
        json_write_int(&w, cells[i].keep);
        if (cells[i].kind == NB_CODE) {
            json_key(&w, "outputs");
            json_begin_array(&w);
            json_end_array(&w);
            json_key(&w, "execution_count");
            json_write_null(&w);
        }
        json_key(&w, "source");
        if (prop_bool(p)) {
            json_write_str(&w, cells[i].source);
        } else {
            json_begin_array(&w);
            for (usize k = 0; k < cells[i].source.len;) {
                usize nl = str_find_char(str_sub(cells[i].source, k, cells[i].source.len), '\n');
                usize end = nl == STR_NPOS ? cells[i].source.len : k + nl + 1;
                json_write_str(&w, str_sub(cells[i].source, k, end));
                k = end;
            }
            json_end_array(&w);
        }
        json_end_object(&w);
    }
    json_end_array(&w);
    json_key(&w, "nbformat");
    json_write_int(&w, 4);
    json_key(&w, "nbformat_minor");
    json_write_int(&w, 5);
    json_end_object(&w);
    Str out = str_dup(a, (Str){(char *)b.items, b.len});
    array_free(&b);
    return out;
}

// Any run of changes to a notebook leaves the file a notebook whose cells are those of a
// plain list changed the same way, and whatever the reader does not know (a key of each
// cell, a key of the file) is where it was: with its cell, wherever the cell went.
PROP(notebook_prop_edits_agree_with_a_list_of_cells, 150) {
    Arena *a = prop_arena(p);
    NbModelCell model[24];
    u32 count = 0, more = 0;
    while (count < 6 && prop_more(p, &more, 3, 6)) {
        model[count] = (NbModelCell){(NbCellKind)prop_u32(p, 2), prop_utf8(p, 24), count};
        count++;
    }
    bool pretty = prop_bool(p);
    Str text = nb_model_text(p, a, model, count, pretty);
    u32 steps = 0;
    for (;;) {
        Notebook nb;
        Str error;
        bool ok = notebook_parse(a, text, &nb, &error);
        prop_note(p, "text %.*s", STR_ARG(text));
        PROP_CHECK(ok);
        if (!ok) return;
        PROP_CHECK_EQ(nb.count, count);
        JsonValue *root = json_parse(a, text, NULL);
        PROP_CHECK_STR(json_str(json_get(root, "later"), S("")), S("kept"));
        for (u32 i = 0; i < count && i < nb.count; i++) {
            PROP_CHECK_EQ(nb.cells[i].kind, model[i].kind);
            PROP_CHECK_STR(nb.cells[i].source, model[i].source);
            JsonValue *cell = json_at(json_get(root, "cells"), i);
            PROP_CHECK_EQ(json_int(json_get(cell, "keep"), -1), model[i].keep);
            // A code cell has its outputs and its count, another has neither.
            PROP_CHECK_EQ(json_get(cell, "outputs") != NULL, model[i].kind == NB_CODE);
            PROP_CHECK_EQ(json_get(cell, "execution_count") != NULL, model[i].kind == NB_CODE);
        }
        if (!prop_more(p, &steps, 5, 10)) break;
        u32 op = prop_u32(p, 4), cell = prop_u32(p, count);
        NbEdits edits = {0};
        bool made = false;
        if (op == 0) {
            Str source = prop_utf8(p, 24);
            made = notebook_set_source(a, text, &nb, cell, source, &edits);
            PROP_CHECK_EQ(made, cell < count && !str_eq(source, model[cell].source));
            if (made) model[cell].source = source;
        } else if (op == 1) {
            NbCellKind kind = (NbCellKind)prop_u32(p, 2);
            made = notebook_insert_cell(a, text, &nb, cell, kind, prop_u32(p, 1000), &edits);
            PROP_CHECK(made);
            memmove(model + cell + 1, model + cell, (count - cell) * sizeof *model);
            model[cell] = (NbModelCell){kind, S(""), -1};
            count++;
        } else if (op == 2) {
            made = notebook_delete_cell(a, text, &nb, cell, &edits);
            PROP_CHECK_EQ(made, cell < count);
            if (made) {
                memmove(model + cell, model + cell + 1, (count - cell - 1) * sizeof *model);
                count--;
            }
        } else if (op == 3) {
            made = notebook_swap_cells(a, text, &nb, cell, &edits);
            PROP_CHECK_EQ(made, cell + 1 < count);
            if (made) {
                NbModelCell t = model[cell];
                model[cell] = model[cell + 1];
                model[cell + 1] = t;
            }
        } else {
            NbCellKind kind = (NbCellKind)prop_u32(p, 2);
            made = notebook_set_kind(a, text, &nb, cell, kind, &edits);
            PROP_CHECK_EQ(made, cell < count && model[cell].kind != kind);
            if (made) model[cell].kind = kind;
        }
        prop_note(p, "op %u on cell %u", op, cell);
        PROP_CHECK_EQ(made, edits.len > 0);
        // A file without line breaks gains none, whatever is done to it.
        text = notebook_apply(a, text, edits.items, edits.len);
        if (!pretty) {
            // Line breaks of the sources are escaped, so none is in the file.
            PROP_CHECK(str_find_char(text, '\n') == STR_NPOS);
        }
        array_free(&edits);
        if (count >= ARRAY_LEN(model) - 1) break;
    }
}

// Setting a cell's text changes the file only where the text changed: what is replaced and
// what replaces it share no first and no last byte, and nothing outside the source moves.
PROP(notebook_prop_source_edit_is_minimal, 200) {
    Arena *a = prop_arena(p);
    NbModelCell model[2] = {{NB_CODE, prop_utf8(p, 40), 1}, {NB_MARKDOWN, prop_utf8(p, 10), 2}};
    Str text = nb_model_text(p, a, model, 2, prop_bool(p));
    Notebook nb;
    PROP_CHECK(notebook_parse(a, text, &nb, NULL));
    if (nb.count != 2) return;
    // The new text is the old one with a piece of it replaced.
    Str old = model[0].source;
    u32 from = prop_u32(p, (u32)old.len), to = prop_range_u32(p, from, (u32)old.len);
    while (from > 0 && !utf8_is_boundary((u8)old.ptr[from])) from--;
    while (to < old.len && !utf8_is_boundary((u8)old.ptr[to])) to++;
    Str typed = prop_utf8(p, 6);
    Str source = str_fmt(a, "%.*s%.*s%.*s", STR_ARG(str_sub(old, 0, from)), STR_ARG(typed),
                         STR_ARG(str_sub(old, to, old.len)));
    prop_note(p, "text %.*s\nsource %.*s", STR_ARG(text), STR_ARG(source));
    NbEdits edits = {0};
    bool made = notebook_set_source(a, text, &nb, 0, source, &edits);
    PROP_CHECK_EQ(made, !str_eq(source, old));
    PROP_CHECK_EQ(edits.len, made ? 1 : 0);
    if (edits.len == 1) {
        NbEdit e = edits.items[0];
        Str gone = str_sub(text, e.start, e.end);
        PROP_CHECK(e.start >= nb.cells[0].source_start && e.end <= nb.cells[0].source_end);
        PROP_CHECK(utf8_valid(gone) && utf8_valid(e.text));
        // It is as small as bytes allow, give or take the inside of one character.
        if (gone.len && e.text.len) {
            PROP_CHECK(gone.ptr[0] != e.text.ptr[0] || (u8)gone.ptr[0] >= 0x80);
            PROP_CHECK(gone.ptr[gone.len - 1] != e.text.ptr[e.text.len - 1] ||
                       (u8)gone.ptr[gone.len - 1] >= 0x80);
        }
        Str next = notebook_apply(a, text, &e, 1);
        Notebook after;
        PROP_CHECK(notebook_parse(a, next, &after, NULL));
        if (after.count == 2) {
            PROP_CHECK_STR(after.cells[0].source, source);
            PROP_CHECK_STR(str_sub(next, after.cells[0].end, next.len),
                           str_sub(text, nb.cells[0].end, text.len));
        }
    }
    array_free(&edits);
}

// Every place of a cell's text is a place of the file, and that place is the same place of
// the text: escapes, characters of several bytes and the strings of the lines are all
// counted as the reader of the file counts them.
PROP(notebook_prop_source_places_round_trip, 200) {
    Arena *a = prop_arena(p);
    NbModelCell model[1] = {{NB_CODE, prop_utf8(p, 40), 1}};
    Str text = nb_model_text(p, a, model, 1, prop_bool(p));
    // Some characters as escapes, which the writer above never makes.
    if (prop_bool(p)) {
        Notebook first;
        PROP_CHECK(notebook_parse(a, text, &first, NULL));
        u32 at = 0;
        if (first.count && model[0].source.len &&
            notebook_source_to_text(text, &first.cells[0], 0, &at) && text.ptr[at] != '\\' &&
            (u8)text.ptr[at] < 0x80)
            text = str_fmt(a, "%.*s\\u%04x%.*s", STR_ARG(str_sub(text, 0, at)), (u8)text.ptr[at],
                           STR_ARG(str_sub(text, at + 1, text.len)));
    }
    prop_note(p, "text %.*s", STR_ARG(text));
    Notebook nb;
    PROP_CHECK(notebook_parse(a, text, &nb, NULL));
    if (nb.count != 1) return;
    const NbCell *c = &nb.cells[0];
    PROP_CHECK_STR(c->source, model[0].source);
    u32 last = 0;
    for (u32 o = 0; o <= c->source.len; o++) {
        u32 at = 0, back = 0;
        bool boundary = o == c->source.len || utf8_is_boundary((u8)c->source.ptr[o]);
        bool found = notebook_source_to_text(text, c, o, &at);
        // An empty list of lines has no string to be in; an empty string has one place.
        PROP_CHECK_EQ(found, boundary && (c->source.len > 0 || text.ptr[c->source_start] == '"'));
        if (!found) continue;
        PROP_CHECK(at > last && at < c->source_end);
        last = at;
        PROP_CHECK(notebook_text_to_source(text, c, at, &back));
        PROP_CHECK_EQ(back, o);
    }
}

// The runs of an output's text are the text without what a terminal would not show.
PROP(notebook_prop_ansi_runs_are_the_text, 200) {
    Arena *a = prop_arena(p);
    Str text = prop_from(p, S("ab \n\x1b[[0138;5mK"), 40);
    usize at = 0;
    NbAnsi state = {0};
    Str run, all = S("");
    int color;
    bool bold;
    while (nb_ansi_next(text, &at, &state, &run, &color, &bold)) {
        PROP_CHECK(run.len > 0 && color >= -1 && color < 16);
        PROP_CHECK(str_find_char(run, 0x1b) == STR_NPOS);
        all = str_concat(a, all, run);
    }
    PROP_CHECK_EQ(at, text.len);
    // Nothing is invented, and a text without escapes is one run, itself.
    usize k = 0;
    for (usize i = 0; i < all.len; i++) {
        while (k < text.len && text.ptr[k] != all.ptr[i]) k++;
        PROP_CHECK(k < text.len);
        k++;
    }
    if (str_find_char(text, 0x1b) == STR_NPOS) PROP_CHECK_STR(all, text);
}

// --- kernels: ZMTP, Jupyter messages, tables ------------------------------------------------

// Messages written and read back are the same, however the bytes are cut on their way.
PROP(zmtp_prop_messages_survive_any_cut, 200) {
    Arena *a = prop_arena(p);
    ByteBuf wire = {0};
    zmtp_greeting(&wire);
    zmtp_ready(&wire, prop_bool(p) ? "ROUTER" : "PUB", prop_bool(p) ? S("id") : S(""));
    Str sent[6][5];
    u32 counts[6], messages = 0, n = 0;
    while (messages < 6 && prop_more(p, &n, 3, 6)) {
        counts[messages] = prop_range_u32(p, 1, 5);
        for (u32 i = 0; i < counts[messages]; i++) {
            // Short frames and, now and then, one past 255 bytes.
            Str part = prop_bytes(p, 12);
            if (prop_chance(p, 15)) {
                char *big = arena_push(a, 300, 1);
                memset(big, 'a' + (int)(i % 26), 300);
                part = (Str){big, 256 + prop_u32(p, 44)};
            }
            sent[messages][i] = part;
        }
        zmtp_message(&wire, sent[messages], counts[messages]);
        messages++;
    }
    ZmtpReader r = {0};
    u32 got = 0, peers = 0, readies = 0;
    for (usize at = 0; at < wire.len;) {
        // Drawn once: MIN would evaluate the draw twice.
        usize want = 1 + prop_u32(p, 40);
        usize piece = MIN(want, wire.len - at);
        zmtp_feed(&r, wire.items + at, piece);
        at += piece;
        for (;;) {
            Str *parts;
            u32 count;
            ZmtpEvent ev = zmtp_next(&r, a, &parts, &count);
            if (ev == ZMTP_WAIT) break;
            PROP_CHECK(ev != ZMTP_FAILED && ev != ZMTP_COMMAND);
            if (ev == ZMTP_FAILED) break;
            peers += ev == ZMTP_PEER;
            readies += ev == ZMTP_READY;
            if (ev != ZMTP_MESSAGE) continue;
            PROP_CHECK(got < messages);
            if (got >= messages) break;
            PROP_CHECK_EQ(count, counts[got]);
            for (u32 i = 0; i < count && i < counts[got]; i++)
                PROP_CHECK_STR(parts[i], sent[got][i]);
            got++;
        }
    }
    PROP_CHECK_EQ(got, messages);
    PROP_CHECK_EQ(peers, 1);
    PROP_CHECK_EQ(readies, 1);
    zmtp_reader_free(&r);
    array_free(&wire);
}

// A message is read under the key it was signed with; one changed byte of what is signed, or
// of the signature, and it is not.
PROP(jupyter_prop_only_untouched_messages_are_read, 200) {
    Arena *a = prop_arena(p);
    Str key = prop_from(p, S("0123456789abcdef-"), 40);
    Str code = prop_utf8(p, 40);
    Str parts[6];
    char id[JUPYTER_ID_LEN + 1];
    jupyter_message(a, key, S("session"), "execute_request",
                    jupyter_execute_content(a, code, false), id, parts);
    JupyterMsg m;
    PROP_CHECK(jupyter_parse(a, parts, 6, key, &m));
    PROP_CHECK_STR(m.type, S("execute_request"));
    PROP_CHECK_STR(m.id, str_from_cstr(id));
    PROP_CHECK_STR(json_str(json_get(m.content, "code"), S("?")), code);
    // Identities before the delimiter do not matter.
    Str routed[8] = {S("peer"), prop_bytes(p, 6)};
    memcpy(routed + 2, parts, sizeof parts);
    if (!str_eq(routed[1], S("<IDS|MSG>"))) PROP_CHECK(jupyter_parse(a, routed, 8, key, &m));
    if (!key.len) return;
    u32 which = prop_range_u32(p, 1, 5);
    if (!parts[which].len) return;
    u32 at = prop_u32(p, (u32)parts[which].len - 1);
    char *changed = str_cstr(a, parts[which]);
    changed[at] = (char)(changed[at] ^ (1 << prop_u32(p, 6)));
    prop_note(p, "part %u, byte %u", which, at);
    parts[which] = (Str){changed, parts[which].len};
    PROP_CHECK(!jupyter_parse(a, parts, 6, key, &m));
}

// What Python shows for a string in quotes is undone: the string is back.
PROP(python_data_prop_unquote_undoes_how_python_shows_a_string, 300) {
    Arena *a = prop_arena(p);
    Str text = prop_from(p, S("ab \"'\\{}[]:,0n\n\t"), 40);
    // As repr() writes it: single quotes unless the string holds one and no double quote.
    bool has_single = str_find_char(text, '\'') != STR_NPOS;
    bool has_double = str_find_char(text, '"') != STR_NPOS;
    char q = has_single && !has_double ? '"' : '\'';
    ByteBuf b = {0};
    array_push(&b, (u8)q);
    for (usize i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (c == '\n' || c == '\t') {
            array_push(&b, '\\');
            array_push(&b, c == '\n' ? 'n' : 't');
            continue;
        }
        if (c == '\\' || c == q) array_push(&b, '\\');
        array_push(&b, (u8)c);
    }
    array_push(&b, (u8)q);
    Str shown = str_dup(a, (Str){(char *)b.items, b.len});
    array_free(&b);
    PROP_CHECK_STR(python_data_unquote(a, shown), text);
}

// Only dotted names become code, and the code names nothing else of what was asked.
PROP(python_data_prop_only_names_reach_the_code, 300) {
    Arena *a = prop_arena(p);
    Str expr = prop_from(p, S("ab_.1 ()'\"\n;"), 12);
    bool name = python_data_is_name(expr);
    bool plain = expr.len > 0;
    for (usize i = 0; i < expr.len; i++) {
        char c = expr.ptr[i];
        plain &= c == 'a' || c == 'b' || c == '_' || c == '.' || c == '1';
    }
    if (name) PROP_CHECK(plain);
    Str code = python_data_code(a, expr, prop_u32(p, 5000), (int)prop_u32(p, 5) - 1, prop_bool(p));
    PROP_CHECK_EQ(code.len > 0, name);
    if (name) PROP_CHECK(str_find(code, str_fmt(a, "\"v\": (%.*s), ", STR_ARG(expr))) != STR_NPOS);
}

// What a cell prints, piece by piece, is in the file as Jupyter would have it: one output for
// each run of the same stream, holding the pieces joined.
PROP(notebook_prop_printed_pieces_join_by_stream, 150) {
    Arena *a = prop_arena(p);
    Str text = S("{\"cells\":[{\"cell_type\":\"code\",\"execution_count\":null,\"outputs\":[],"
                 "\"source\":\"\"}],\"nbformat\":4,\"nbformat_minor\":4}");
    Notebook nb;
    Str error;
    PROP_CHECK(notebook_parse(a, text, &nb, &error));
    Str model[24];
    bool model_err[24];
    u32 outputs = 0, n = 0;
    while (outputs < 24 && prop_more(p, &n, 6, 30)) {
        bool is_stderr = prop_chance(p, 30);
        Str more = prop_utf8(p, 10);
        NbEdits edits = {0};
        bool made = notebook_append_stream(a, text, &nb, 0, is_stderr, more, &edits);
        PROP_CHECK_EQ(made, more.len > 0);
        text = notebook_apply(a, text, edits.items, edits.len);
        array_free(&edits);
        PROP_CHECK(notebook_parse(a, text, &nb, &error));
        if (!more.len) continue;
        if (outputs && model_err[outputs - 1] == is_stderr) {
            model[outputs - 1] = str_concat(a, model[outputs - 1], more);
        } else {
            model[outputs] = more;
            model_err[outputs++] = is_stderr;
        }
    }
    PROP_CHECK_EQ(nb.cells[0].output_count, outputs);
    for (u32 i = 0; i < outputs && i < nb.cells[0].output_count; i++) {
        PROP_CHECK_STR(nb.cells[0].outputs[i].text, model[i]);
        PROP_CHECK_EQ(nb.cells[0].outputs[i].is_stderr, model_err[i]);
    }
}

// --- the windows of a process (workspace/windows) -------------------------------------------

// A folder out of a few, so that windows meet on one: absolute, sometimes one inside another,
// sometimes written with parts that name nothing.
static Str windows_prop_folder(Prop *p) {
    static const char *const k_folders[] = {"/w/app",     "/w/lib", "/w/app/vendor",
                                            "/w/app/src", "/w",     "/w/application"};
    Str base = str_from_cstr(k_folders[prop_pick(p, ARRAY_LEN(k_folders))]);
    static const char *const k_tails[] = {"", "/", "/.", "//"};
    return str_fmt(prop_arena(p), "%.*s%s", STR_ARG(base),
                   k_tails[prop_pick(p, ARRAY_LEN(k_tails))]);
}

PROP(windows_prop_session_round_trip, 200) {
    SessionWindow in[WINDOWS_SESSION_MAX];
    u32 n = 0, count = 0;
    bool front = false;
    while (count < WINDOWS_SESSION_MAX && prop_more(p, &n, 5, WINDOWS_SESSION_MAX)) {
        SessionWindow *s = &in[count++];
        *s = (SessionWindow){0};
        // A folder with any text in its name, cleaned as the set keeps it. The text is UTF-8:
        // the file is JSON, which holds nothing else.
        if (prop_chance(p, 80)) {
            Str name = prop_chance(p, 50) ? prop_from(p, S("ab/. \"\\\n"), 12) : prop_utf8(p, 12);
            s->root =
                windows_clean_path(prop_arena(p), str_fmt(prop_arena(p), "/%.*s", STR_ARG(name)));
        }
        s->has_place = prop_bool(p);
        if (s->has_place) {
            s->x = (i32)prop_i64(p, -1000000, 1000000);
            s->y = (i32)prop_i64(p, -1000000, 1000000);
        }
        if (prop_chance(p, 85)) {
            s->w = (i32)prop_range_u32(p, 1, 100000);
            s->h = (i32)prop_range_u32(p, 1, 100000);
        }
        s->display = prop_u32(p, 255);
        s->front = !front && prop_chance(p, 20);
        front = front || s->front;
    }
    Str text = windows_session_encode(prop_arena(p), in, count);
    SessionWindow *out;
    u32 got;
    PROP_CHECK(windows_session_decode(prop_arena(p), text, &out, &got));
    PROP_CHECK_EQ(got, count);
    for (u32 i = 0; i < count && i < got; i++) {
        PROP_CHECK_STR(out[i].root, in[i].root);
        PROP_CHECK_EQ(out[i].has_place, in[i].has_place);
        PROP_CHECK_EQ(out[i].x, in[i].x);
        PROP_CHECK_EQ(out[i].y, in[i].y);
        PROP_CHECK_EQ(out[i].w, in[i].w);
        PROP_CHECK_EQ(out[i].h, in[i].h);
        PROP_CHECK_EQ(out[i].display, in[i].display);
        PROP_CHECK_EQ(out[i].front, in[i].front);
    }
    // What a start brings back is part of the list, in its order.
    u32 all = windows_session_restore(out, got, WINDOWS_RESTORE_ALL);
    PROP_CHECK_EQ(all, got);
    u32 last = windows_session_restore(out, got, WINDOWS_RESTORE_LAST);
    PROP_CHECK_EQ(last, got ? 1 : 0);
    PROP_CHECK_EQ(windows_session_restore(out, got, WINDOWS_RESTORE_NONE), 0);
}

// Against a model that is a plain list of (window, folder): a project is there exactly while a
// window shows its folder, with as many windows as the list has, and keeps what was hung on it.
PROP(windows_prop_projects_live_while_referenced, 300) {
    enum { CAP = 24 };
    WindowSet *ws = winset_new();
    u32 ids[CAP];
    Str roots[CAP];
    // The model's projects: windows without a folder are together only when one was opened
    // beside the other or joined it, which this number says.
    u32 group[CAP];
    u32 live = 0, steps = 0, groups = 0;
    static int k_marks[64];
    while (prop_more(p, &steps, 20, 60)) {
        u32 what = prop_pick(p, 6);
        if (what == 0 && live < CAP) {
            Str root = prop_chance(p, 15) ? S("") : windows_prop_folder(p);
            prop_note(p, "open %.*s", STR_ARG(root));
            ids[live] = winset_open(ws, root);
            group[live] = ++groups;
            roots[live++] = windows_clean_path(prop_arena(p), root);
        } else if (what == 1 && live) {
            u32 at = prop_u32(p, live - 1);
            prop_note(p, "close #%u", at);
            winset_close(ws, ids[at]);
            ids[at] = ids[live - 1];
            roots[at] = roots[live - 1];
            group[at] = group[live - 1];
            live--;
        } else if (what == 2 && live) {
            u32 at = prop_u32(p, live - 1);
            Str root = prop_chance(p, 15) ? S("") : windows_prop_folder(p);
            prop_note(p, "move #%u to %.*s", at, STR_ARG(root));
            winset_move(ws, ids[at], root);
            group[at] = ++groups;
            roots[at] = windows_clean_path(prop_arena(p), root);
        } else if (what == 4 && live && live < CAP) {
            u32 at = prop_u32(p, live - 1);
            prop_note(p, "open beside #%u", at);
            ids[live] = winset_open_beside(ws, ids[at]);
            group[live] = group[at];
            roots[live++] = roots[at];
        } else if (what == 5 && live) {
            u32 at = prop_u32(p, live - 1), other = prop_u32(p, live - 1);
            prop_note(p, "#%u joins #%u", at, other);
            winset_join(ws, ids[at], ids[other]);
            group[at] = group[other];
            roots[at] = roots[other];
        } else if (live) {
            // Something of the application's hung on a window's project.
            u32 at = prop_u32(p, live - 1);
            u32 project = winset_project(ws, ids[at]);
            if (!winset_project_user(ws, project))
                winset_set_project_user(ws, project, &k_marks[project % 64]);
        }
        PROP_CHECK_EQ(winset_count(ws), live);
        u32 distinct = 0;
        for (u32 i = 0; i < live; i++) {
            u32 project = winset_project(ws, ids[i]);
            PROP_CHECK(project != 0);
            PROP_CHECK_STR(winset_root(ws, ids[i]), roots[i]);
            u32 same = 0;
            bool first = true;
            for (u32 j = 0; j < live; j++) {
                bool shared = roots[i].len ? str_eq(roots[i], roots[j]) : group[i] == group[j];
                PROP_CHECK_EQ(winset_project(ws, ids[j]) == project, shared);
                if (!shared) continue;
                same++;
                if (j < i) first = false;
            }
            distinct += first;
            PROP_CHECK_EQ(winset_project_windows(ws, project), same);
            if (roots[i].len) PROP_CHECK_EQ(winset_find_project(ws, roots[i]), project);
            void *user = winset_project_user(ws, project);
            PROP_CHECK(!user || user == &k_marks[project % 64]);
        }
        PROP_CHECK_EQ(winset_project_count(ws), distinct);
        PROP_CHECK_EQ(winset_front(ws) != 0, live != 0);
    }
    for (u32 i = 0; i < live; i++) winset_close(ws, ids[i]);
    PROP_CHECK_EQ(winset_project_count(ws), 0);
    winset_free(ws);
}

// Any path goes to one place, whatever the windows are: to a window that is there, of the
// project with the longest folder that holds the file, or to a new window; the same answer
// however the path is written.
PROP(windows_prop_path_goes_to_one_project, 300) {
    enum { CAP = 12 };
    WindowSet *ws = winset_new();
    u32 ids[CAP];
    u32 live = 0, n = 0;
    while (live < CAP && prop_more(p, &n, 5, CAP))
        ids[live++] = winset_open(ws, prop_chance(p, 20) ? S("") : windows_prop_folder(p));
    u32 uses = 0;
    while (live && prop_more(p, &uses, 3, 8)) winset_use(ws, ids[prop_u32(p, live - 1)]);

    bool is_dir = prop_bool(p), new_window = prop_chance(p, 25);
    Str folder = windows_prop_folder(p);
    static const char *const k_files[] = {"/a.c", "/src/a.c", "/vendor/x/y.c", "/../z.c"};
    Str path = is_dir ? folder
                      : str_fmt(prop_arena(p), "%.*s%s", STR_ARG(folder),
                                k_files[prop_pick(p, ARRAY_LEN(k_files))]);
    prop_note(p, "%s %.*s%s", is_dir ? "folder" : "file", STR_ARG(path),
              new_window ? " in a new window" : "");
    Route r = winset_route(ws, prop_arena(p), path, is_dir, new_window);
    Str clean = windows_clean_path(prop_arena(p), path);

    // The longest folder of the windows that holds the path, by a plain walk.
    Str holder = S("");
    for (u32 i = 0; i < live; i++) {
        Str root = winset_root(ws, ids[i]);
        bool holds = is_dir ? str_eq(root, clean) : windows_path_inside(root, clean);
        if (holds && root.len > holder.len) holder = root;
    }
    if (r.kind == ROUTE_NEW_WINDOW) {
        PROP_CHECK_EQ(r.window, 0);
        if (is_dir)
            PROP_CHECK_STR(r.root, clean);
        else
            PROP_CHECK_STR(r.root, holder);
        // Only when asked for, or when no window could take it.
        if (!new_window) {
            PROP_CHECK(!holder.len);
            if (!is_dir)
                PROP_CHECK_EQ(live, 0);
            else if (live)
                PROP_CHECK(winset_root(ws, winset_front(ws)).len > 0);
        }
    } else {
        PROP_CHECK(!new_window);
        bool there = false;
        for (u32 i = 0; i < live; i++) there = there || ids[i] == r.window;
        PROP_CHECK(there);
        if (r.kind == ROUTE_FOLDER) {
            PROP_CHECK(is_dir && !holder.len);
            PROP_CHECK_EQ(r.window, winset_front(ws));
            PROP_CHECK_STR(winset_root(ws, r.window), S(""));
            PROP_CHECK_STR(r.root, clean);
        } else if (holder.len) {
            // One project: the holder's, and of its windows the one used last.
            PROP_CHECK_EQ(r.kind, is_dir ? ROUTE_RAISE : ROUTE_FILE);
            PROP_CHECK_STR(winset_root(ws, r.window), holder);
            PROP_CHECK_EQ(r.window, winset_project_window(ws, winset_project(ws, r.window)));
        } else {
            PROP_CHECK_EQ(r.kind, ROUTE_FILE);
            PROP_CHECK_EQ(r.window, winset_front(ws));
        }
        if (r.kind == ROUTE_FILE) PROP_CHECK_STR(r.file, clean);
    }
    // Written another way, it goes to the same place.
    Str other = str_fmt(prop_arena(p), "%.*s/.", STR_ARG(path));
    Route same = winset_route(ws, prop_arena(p), other, is_dir, new_window);
    PROP_CHECK_EQ(same.kind, r.kind);
    PROP_CHECK_EQ(same.window, r.window);
    PROP_CHECK_STR(same.root, r.root);
    winset_free(ws);
}

// --- screen recording (record/record.h, record/mkv.h) ----------------------------------------

// Frames: times only grow, one a slot except the first after a pause, none while paused, and the
// media time is the wall time without the pauses (a model that adds them up itself).
PROP(record_prop_clock_frames_and_pauses, 300) {
    RecordClock c;
    u32 fps = prop_range_u32(p, 1, 80);
    u64 now = prop_u64(p, 1000000000ull);
    record_clock_start(&c, now, fps);
    u64 start = now, paused_total = 0, pause_from = 0, last_pts = 0, written = 0;
    bool paused = false, after_resume = false;
    u32 steps = 0;
    while (prop_more(p, &steps, 30, 200)) {
        now += prop_u64(p, 80000000ull); // up to 80 ms later
        if (prop_chance(p, 10)) {
            RecordState st = record_clock_pause(&c, now);
            if (paused)
                paused_total += now - pause_from, after_resume = true;
            else
                pause_from = now;
            paused = !paused;
            PROP_CHECK_EQ(st, paused ? RECORD_PAUSED : RECORD_RECORDING);
            continue;
        }
        u64 model = (paused ? pause_from : now) - start - paused_total;
        PROP_CHECK_EQ(record_clock_media_ns(&c, now), model);
        u64 pts;
        bool took = record_clock_frame(&c, now, &pts);
        if (paused) {
            PROP_CHECK(!took);
            continue;
        }
        if (!took) {
            PROP_CHECK(written > 0 && !after_resume);
            PROP_CHECK(c.owed);
            continue;
        }
        if (written) {
            PROP_CHECK(pts > last_pts);
            if (!after_resume)
                PROP_CHECK(pts / record_clock_period_ns(&c) >
                           last_pts / record_clock_period_ns(&c));
        } else {
            PROP_CHECK_EQ(pts, 0);
        }
        after_resume = false;
        last_pts = pts;
        written++;
    }
    PROP_CHECK_EQ(c.frames, written);
    u64 end = record_clock_stop(&c, now + 5);
    PROP_CHECK(end >= last_pts);
    PROP_CHECK_EQ(c.state, RECORD_FINISHING);
}

// Audio: the runs follow each other without overlap, and after each the samples are never more
// than the slack behind the media time.
PROP(record_prop_clock_audio_in_step, 300) {
    RecordClock c;
    record_clock_start(&c, 0, 30);
    u64 now = 0, expect_at = 0;
    u32 steps = 0;
    u64 slack = (u64)RECORD_AUDIO_SLACK_MS * RECORD_AUDIO_RATE / 1000;
    while (prop_more(p, &steps, 20, 100)) {
        now += prop_u64(p, 2000000000ull); // up to 2 s later
        usize n = prop_u32(p, 40000);
        u64 silence;
        u64 at = record_clock_audio(&c, now, n, &silence);
        PROP_CHECK_EQ(at, expect_at + silence);
        expect_at = at + n;
        PROP_CHECK_EQ(c.samples, expect_at);
        u64 due = record_clock_media_ns(&c, now) * RECORD_AUDIO_RATE / 1000000000ull;
        PROP_CHECK(c.samples + slack >= due);
    }
}

PROP(record_prop_crop_inside_and_even, 500) {
    RecordRect want = {(i32)prop_i64(p, -300, 3000), (i32)prop_i64(p, -300, 3000),
                       (i32)prop_i64(p, -10, 4000), (i32)prop_i64(p, -10, 4000)};
    i32 fw = (i32)prop_u32(p, 4000), fh = (i32)prop_u32(p, 4000);
    RecordRect r = record_crop(want, fw, fh);
    if (r.w == 0 || r.h == 0) {
        PROP_CHECK(r.w == 0 && r.h == 0);
        return;
    }
    PROP_CHECK(r.w >= 2 && r.h >= 2 && r.w % 2 == 0 && r.h % 2 == 0);
    PROP_CHECK(r.x >= 0 && r.y >= 0 && r.x + r.w <= fw && r.y + r.h <= fh);
    PROP_CHECK(r.x >= want.x && r.y >= want.y);
    PROP_CHECK(r.x + r.w <= want.x + want.w && r.y + r.h <= want.y + want.h);
}

PROP(record_prop_video_size_fits, 500) {
    i32 w = (i32)prop_u32(p, 9000), h = (i32)prop_u32(p, 9000), vw, vh;
    record_video_size(w, h, &vw, &vh);
    PROP_CHECK(vw >= 2 && vh >= 2 && vw % 2 == 0 && vh % 2 == 0);
    PROP_CHECK(vw <= RECORD_MAX_W && vh <= RECORD_MAX_H);
    PROP_CHECK(vw <= MAX(w, 2) && vh <= MAX(h, 2));
    if (w <= RECORD_MAX_W && h <= RECORD_MAX_H && w >= 2 && h >= 2) {
        PROP_CHECK_EQ(vw, w & ~1);
        PROP_CHECK_EQ(vh, h & ~1);
    }
}

PROP(record_prop_fit_inside_and_keeps_shape, 500) {
    i32 sw = (i32)prop_range_u32(p, 1, 5000), sh = (i32)prop_range_u32(p, 1, 5000);
    i32 dw = (i32)prop_range_u32(p, 1, 5000), dh = (i32)prop_range_u32(p, 1, 5000);
    RecordRect r = record_fit(sw, sh, dw, dh);
    PROP_CHECK(r.w >= 1 && r.h >= 1 && r.x >= 0 && r.y >= 0);
    PROP_CHECK(r.x + r.w <= dw && r.y + r.h <= dh);
    PROP_CHECK(r.w == dw || r.h == dh); // as large as fits
    // Centred, to a pixel.
    PROP_CHECK(dw - r.w - 2 * r.x <= 1 && dh - r.h - 2 * r.y <= 1);
    // The shape kept, within the rounding of a side.
    f64 err = fabs((f64)r.w * sh - (f64)r.h * sw);
    PROP_CHECK(err <= (f64)MAX(sw, sh));
}

// A picture blitted into another: the same pixels when the sizes are the same, and only the
// fill outside the place record_fit gives it.
PROP(record_prop_blit_bars_are_fill, 200) {
    i32 sw = (i32)prop_range_u32(p, 1, 24), sh = (i32)prop_range_u32(p, 1, 24);
    bool same = prop_chance(p, 30);
    i32 dw = same ? sw : (i32)prop_range_u32(p, 1, 24);
    i32 dh = same ? sh : (i32)prop_range_u32(p, 1, 24);
    usize stride = (usize)sw * 4 + prop_u32(p, 3) * 4;
    u8 *src = malloc(stride * (usize)sh), *dst = malloc((usize)dw * (usize)dh * 4);
    for (usize i = 0; i < stride * (usize)sh; i++) src[i] = (u8)prop_u32(p, 255);
    const u8 fill[4] = {7, 8, 9, 255};
    record_blit(src, sw, sh, stride, dst, dw, dh, fill);
    RecordRect r = record_fit(sw, sh, dw, dh);
    for (i32 y = 0; y < dh; y++) {
        for (i32 x = 0; x < dw; x++) {
            const u8 *px = dst + ((usize)y * (usize)dw + (usize)x) * 4;
            bool inside = x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
            if (same)
                PROP_CHECK(!memcmp(px, src + (usize)y * stride + (usize)x * 4, 4));
            else if (!inside)
                PROP_CHECK(!memcmp(px, fill, 4));
        }
    }
    free(src);
    free(dst);
}

PROP(record_prop_elapsed_text_reads_back, 300) {
    u64 ns = prop_u64(p, 400000ull * 1000000000ull);
    char t[32];
    record_elapsed_text(ns, t, sizeof t);
    u64 parts[3] = {0}, n = 0, v = 0;
    for (const char *c = t;; c++) {
        if (*c >= '0' && *c <= '9') {
            v = v * 10 + (u64)(*c - '0');
            continue;
        }
        PROP_CHECK(n < 3);
        if (n < 3) parts[n++] = v;
        v = 0;
        if (!*c) break;
        PROP_CHECK(*c == ':');
    }
    u64 secs = n == 3 ? parts[0] * 3600 + parts[1] * 60 + parts[2] : parts[0] * 60 + parts[1];
    PROP_CHECK_EQ(secs, ns / 1000000000ull);
    PROP_CHECK(n == 3 ? parts[1] < 60 && parts[2] < 60 : parts[1] < 60 && parts[0] < 60);
}

PROP(mkv_prop_sizes_round_trip, 500) {
    u64 v = prop_chance(p, 50) ? prop_u64(p, 1000) : prop_u64(p, ((u64)1 << 56) - 2);
    u8 b[8];
    usize n = mkv_write_size(b, v), len;
    u64 back;
    PROP_CHECK(n >= 1 && n <= 8);
    PROP_CHECK(mkv_read_size(b, n, &back, &len));
    PROP_CHECK_EQ(back, v);
    PROP_CHECK_EQ(len, n);
    // The shortest that holds it: one byte less would not.
    if (n > 1) PROP_CHECK(v >= ((u64)1 << (7 * (n - 1))) - 1);
}

// A text kept for hot exit comes back as it was written, whatever the text and the path.
PROP(hot_exit_prop_a_kept_text_is_read_back_the_same, 300) {
    Arena *arena = prop_arena(p);
    HotExitBackup b = {.text = prop_utf8(p, 200), .language = prop_from(p, S("abc+#_"), 8)};
    if (prop_bool(p)) {
        b.path = str_concat(arena, S("/"), prop_utf8(p, 40));
        if (!prop_assume(p, !memchr(b.path.ptr, 0, b.path.len))) return;
    }
    b.encoding = (Encoding)prop_u32(p, ENCODING_COUNT - 1);
    b.bom = encoding_bom(b.encoding).len && prop_bool(p);
    b.on_disk = prop_bool(p);
    b.disk_size = prop_u64(p, UINT64_MAX);
    b.disk_mtime_ns = prop_i64(p, -INT64_MAX, INT64_MAX);
    ByteBuf out = {0};
    hot_exit_encode(&b, &out);
    Str data = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    HotExitBackup got = {0};
    PROP_CHECK(hot_exit_decode(arena, data, &got));
    PROP_CHECK_STR(got.path, b.path);
    PROP_CHECK_STR(got.text, b.text);
    PROP_CHECK_STR(got.language, b.language);
    PROP_CHECK(got.encoding == b.encoding && got.bom == b.bom);
    PROP_CHECK(got.on_disk == b.on_disk);
    PROP_CHECK(got.disk_size == b.disk_size);
    PROP_CHECK(got.disk_mtime_ns == b.disk_mtime_ns);
    PROP_CHECK(hot_exit_can_keep(b.path, b.text.len));
    // Cut anywhere before its end, it is refused: the header says how long the text is.
    u32 cut = prop_u32(p, (u32)data.len - 1);
    prop_note(p, "cut at %u of %u", cut, (u32)data.len);
    PROP_CHECK(!hot_exit_decode(arena, str_sub(data, 0, cut), &got));
}

// Bytes that are not a kept text are refused or understood, never a crash; what is understood
// is understood the same once written again.
PROP(hot_exit_prop_decode_takes_any_bytes, 400) {
    Arena *arena = prop_arena(p);
    Str header = prop_bool(p)
                     ? S("{\"wye_unsaved\":1,\"path\":\"/a\",\"on_disk\":false,\"disk_size\":\"1\","
                         "\"disk_mtime_ns\":\"2\",\"language\":\"\",\"bytes\":3}\n")
                     : prop_bytes(p, 60);
    Str data = str_concat(arena, header, prop_bytes(p, 6));
    HotExitBackup got;
    if (!hot_exit_decode(arena, data, &got)) return;
    PROP_CHECK(utf8_valid(got.text));
    ByteBuf out = {0};
    hot_exit_encode(&got, &out);
    HotExitBackup again = {0};
    PROP_CHECK(hot_exit_decode(arena, (Str){(const char *)out.items, out.len}, &again));
    PROP_CHECK_STR(again.text, got.text);
    PROP_CHECK_STR(again.path, got.path);
    array_free(&out);
}

// Every number has one name, which names that number and nothing else.
PROP(hot_exit_prop_untitled_names_and_numbers_agree, 200) {
    Arena *arena = prop_arena(p);
    u32 id = prop_range_u32(p, 1, HOT_EXIT_MAX_UNTITLED);
    Str name = hot_exit_untitled_name(arena, id);
    PROP_CHECK_EQ(hot_exit_untitled_id(name), id);
    PROP_CHECK(hot_exit_name_ok(name));
    Str any = prop_from(p, S("u-f0123456789a/."), 8);
    u32 read = hot_exit_untitled_id(any);
    if (read) PROP_CHECK_STR(hot_exit_untitled_name(arena, read), any);
    PROP_CHECK(read <= HOT_EXIT_MAX_UNTITLED);
}

// A file's type is always a string of the table, read back as the same string; the first bytes
// of a PDF win over any name, and a known extension decides for bytes that say nothing.
PROP(ai_prop_file_type_is_from_the_table, 300) {
    Arena *arena = prop_arena(p);
    static const char *const exts[] = {"pdf", "PDF", "docx", "mp3", "zip", "png", "weird", ""};
    Str ext = prop_one_of(p, exts, ARRAY_LEN(exts));
    Str name = str_fmt(arena, "%.*s.%.*s", STR_ARG(prop_ascii(p, 12)), STR_ARG(ext));
    Str bytes = prop_bytes(p, 40);
    const char *mime = ai_file_mime(name, bytes);
    PROP_CHECK(mime != NULL);
    PROP_CHECK(ai_mime_known(str_from_cstr(mime)) == mime ||
               !strcmp(mime, "application/octet-stream"));
    Str pdf = str_concat(arena, S("%PDF-"), bytes);
    PROP_CHECK_STR(str_from_cstr(ai_file_mime(name, pdf)), S("application/pdf"));
    // Bytes no signature starts with: the extension, whatever its case, else nothing known.
    Str plain = str_concat(arena, S("\x01"), bytes);
    const char *by_name = ai_file_mime(name, plain);
    if (str_eq(ext, S("pdf")) || str_eq(ext, S("PDF")))
        PROP_CHECK_STR(str_from_cstr(by_name), S("application/pdf"));
    if (str_eq(ext, S("weird")) || !ext.len)
        PROP_CHECK_STR(str_from_cstr(by_name), S("application/octet-stream"));
}

// --- net/update ---------------------------------------------------------------------------

static Str prop_update_version(Prop *p, UpdateVersion *v) {
    *v = (UpdateVersion){0};
    u32 parts = prop_range_u32(p, 1, UPDATE_VERSION_PARTS);
    Str text = prop_bool(p) ? S("v") : S("");
    for (u32 i = 0; i < parts; i++) {
        v->part[i] = prop_bool(p) ? prop_u32(p, 12) : prop_u32(p, 999999999);
        text = str_fmt(prop_arena(p), "%.*s%s%u", STR_ARG(text), i ? "." : "", v->part[i]);
    }
    return text;
}

PROP(update_prop_version_reads_back_what_was_written, 300) {
    UpdateVersion want, got;
    Str text = prop_update_version(p, &want);
    prop_note(p, "version %.*s", STR_ARG(text));
    PROP_CHECK(update_version_parse(text, &got));
    for (u32 i = 0; i < UPDATE_VERSION_PARTS; i++) PROP_CHECK_EQ(got.part[i], want.part[i]);
    PROP_CHECK_EQ(update_version_compare(&got, &want), 0);
    // One part more makes it newer, whatever follows that part, and the order has two sides.
    u32 at = prop_u32(p, UPDATE_VERSION_PARTS - 1);
    UpdateVersion next = want;
    next.part[at]++;
    for (u32 i = at + 1; i < UPDATE_VERSION_PARTS; i++) next.part[i] = prop_u32(p, 999999999);
    PROP_CHECK_EQ(update_version_compare(&next, &want), 1);
    PROP_CHECK_EQ(update_version_compare(&want, &next), -1);
}

PROP(update_prop_release_is_newer_when_its_version_is, 300) {
    UpdateVersion mine, latest;
    Str current = prop_update_version(p, &mine), tag = prop_update_version(p, &latest);
    if (str_starts_with(current, S("v"))) current = str_sub(current, 1, current.len);
    bool draft = prop_chance(p, 10), pre = prop_chance(p, 10);
    u32 notes = prop_u32(p, 9);
    Str body = S("Notes.\\n");
    for (u32 i = 0; i < notes; i++)
        body = str_fmt(prop_arena(p), "%.*s%s note %u\\n", STR_ARG(body), i % 2 ? "-" : "*", i);
    Str json =
        str_fmt(prop_arena(p),
                "{\"tag_name\":\"%.*s\",\"draft\":%s,\"prerelease\":%s,"
                "\"html_url\":\"https://e.example/r\",\"body\":\"%.*s\"}",
                STR_ARG(tag), draft ? "true" : "false", pre ? "true" : "false", STR_ARG(body));
    prop_note(p, "have %.*s, answer %.*s", STR_ARG(current), STR_ARG(json));
    Update u;
    PROP_CHECK(update_read_release(json, current, &u));
    PROP_CHECK_EQ(u.newer, !draft && !pre && update_version_compare(&latest, &mine) > 0);
    PROP_CHECK_EQ(u.line_count, MIN(notes, UPDATE_LINES));
    PROP_CHECK_EQ(u.more, notes - MIN(notes, UPDATE_LINES));
    UpdateVersion id;
    PROP_CHECK(update_version_parse(str_from_cstr(u.id), &id));
    PROP_CHECK_EQ(update_version_compare(&id, &latest), 0);
}

PROP(update_prop_commits_are_counted_and_listed_newest_first, 300) {
    u32 listed = prop_range_u32(p, 1, 12), ahead = listed + prop_u32(p, 400);
    Str commits = S("");
    for (u32 i = 0; i < listed; i++)
        commits =
            str_fmt(prop_arena(p),
                    "%.*s%s{\"sha\":\"%040x\",\"commit\":{\"message\":\"commit %u\\n\\nbody\"}}",
                    STR_ARG(commits), i ? "," : "", i + 1, i + 1);
    Str json = str_fmt(prop_arena(p),
                       "{\"ahead_by\":%u,\"html_url\":\"https://e.example/c\",\"commits\":[%.*s]}",
                       ahead, STR_ARG(commits));
    prop_note(p, "%u listed of %u", listed, ahead);
    Update u;
    PROP_CHECK(update_read_commits(json, &u));
    PROP_CHECK(u.newer && u.commits);
    PROP_CHECK_EQ(u.count, ahead);
    PROP_CHECK_EQ(u.line_count, MIN(listed, UPDATE_LINES));
    PROP_CHECK_EQ(u.line_count + u.more, ahead);
    PROP_CHECK_STR(str_from_cstr(u.id), str_fmt(prop_arena(p), "%040x", listed));
    for (u32 i = 0; i < u.line_count; i++)
        PROP_CHECK_STR(str_from_cstr(u.lines[i].text),
                       str_fmt(prop_arena(p), "commit %u", listed - i));
}

// --- Encodings ------------------------------------------------------------------------------

static Str encoding_prop_encoded(Prop *p, Encoding e, Str text, bool *ok) {
    ByteBuf out = {0};
    *ok = encoding_encode(&out, e, text);
    Str bytes = str_dup(prop_arena(p), (Str){(const char *)out.items, out.len});
    array_free(&out);
    return bytes;
}

PROP(encoding_prop_single_byte_bytes_come_back, 300) {
    Encoding e = (Encoding)prop_range_u32(p, ENCODING_ISO_8859_1, ENCODING_COUNT - 1);
    Str bytes = prop_bytes(p, 80);
    prop_note(p, "%s, %zu bytes", encoding_name(e), bytes.len);
    bool lossy = true;
    Str text = encoding_decode(prop_arena(p), e, bytes, &lossy);
    PROP_CHECK(!lossy);
    PROP_CHECK(utf8_valid(text));
    PROP_CHECK_EQ(utf8_count(text), bytes.len); // a character for every byte
    PROP_CHECK_EQ(encoding_unencodable(e, text), STR_NPOS);
    bool ok;
    PROP_CHECK_STR(encoding_prop_encoded(p, e, text, &ok), bytes);
    PROP_CHECK(ok);
}

PROP(encoding_prop_text_comes_back_from_unicode_encodings, 300) {
    Encoding e = (Encoding)prop_pick(p, 3); // UTF-8 and the two UTF-16
    Str text = prop_utf8(p, 80);
    prop_note(p, "%s, %zu bytes", encoding_name(e), text.len);
    PROP_CHECK_EQ(encoding_unencodable(e, text), STR_NPOS);
    bool ok, lossy = true;
    Str bytes = encoding_prop_encoded(p, e, text, &ok);
    PROP_CHECK(ok);
    if (e != ENCODING_UTF8) PROP_CHECK_EQ(bytes.len, utf8_utf16_len(text) * 2);
    PROP_CHECK_STR(encoding_decode(prop_arena(p), e, bytes, &lossy), text);
    PROP_CHECK(!lossy);
}

PROP(encoding_prop_any_bytes_decode_to_valid_text, 400) {
    Encoding e = (Encoding)prop_pick(p, ENCODING_COUNT);
    Str bytes = prop_chance(p, 30) ? prop_utf8(p, 80) : prop_bytes(p, 80);
    prop_note(p, "%s, %zu bytes", encoding_name(e), bytes.len);
    bool lossy;
    Str text = encoding_decode(prop_arena(p), e, bytes, &lossy);
    PROP_CHECK(utf8_valid(text));
    prop_label(p, lossy ? "damaged" : "read whole");
    if (encoding_is_single_byte(e)) PROP_CHECK(!lossy);
    if (e == ENCODING_UTF8) PROP_CHECK_EQ(lossy, !utf8_valid(bytes));
    if (lossy) {
        PROP_CHECK(str_find(text, S("\xEF\xBF\xBD")) != STR_NPOS);
    } else {
        // What was read whole is written back byte for byte.
        bool ok;
        PROP_CHECK_STR(encoding_prop_encoded(p, e, text, &ok), bytes);
        PROP_CHECK(ok);
    }
}

PROP(encoding_prop_unencodable_is_the_first_character_that_is, 400) {
    Encoding e = (Encoding)prop_pick(p, ENCODING_COUNT);
    Str text = prop_chance(p, 85) ? prop_utf8(p, 60) : prop_bytes(p, 60);
    prop_note(p, "%s, %zu bytes", encoding_name(e), text.len);
    usize at = encoding_unencodable(e, text);
    bool ok;
    Str bytes = encoding_prop_encoded(p, e, text, &ok);
    PROP_CHECK_EQ(ok, at == STR_NPOS);
    if (ok) {
        prop_label(p, "written");
        PROP_CHECK(utf8_valid(text));
        bool lossy;
        PROP_CHECK_STR(encoding_decode(prop_arena(p), e, bytes, &lossy), text);
        PROP_CHECK(!lossy);
        return;
    }
    prop_label(p, "refused");
    PROP_CHECK_EQ(bytes.len, 0);
    PROP_CHECK(at < text.len);
    PROP_CHECK(utf8_is_boundary((u8)text.ptr[at]) || !utf8_valid(text));
    // Everything before it can be written, and nothing from it on.
    PROP_CHECK_EQ(encoding_unencodable(e, str_sub(text, 0, at)), STR_NPOS);
    PROP_CHECK_EQ(encoding_unencodable(e, str_sub(text, at, text.len)), 0);
    if (!encoding_is_single_byte(e)) PROP_CHECK(!utf8_valid(text));
}

PROP(encoding_prop_detect_is_consistent, 400) {
    Encoding fallback = (Encoding)prop_pick(p, ENCODING_COUNT);
    Str raw = prop_chance(p, 40) ? prop_utf8(p, 60) : prop_bytes(p, 60);
    if (prop_chance(p, 30)) {
        Encoding marked = (Encoding)prop_pick(p, 3);
        raw = str_concat(prop_arena(p), encoding_bom(marked), raw);
    }
    prop_note(p, "fallback %s, %zu bytes", encoding_name(fallback), raw.len);
    bool bom;
    Encoding e = encoding_detect(raw, fallback, &bom);
    PROP_CHECK(e < ENCODING_COUNT);
    PROP_CHECK_EQ(e, encoding_detect(raw, fallback, NULL));
    if (bom) {
        PROP_CHECK(encoding_bom(e).len > 0);
        PROP_CHECK(str_starts_with(raw, encoding_bom(e)));
    }
    if (encoding_is_single_byte(e)) {
        prop_label(p, "fallback");
        PROP_CHECK_EQ(e, fallback);
        PROP_CHECK(!bom && !utf8_valid(raw));
    } else if (e == ENCODING_UTF8) {
        prop_label(p, "UTF-8");
        // Bytes that are not UTF-8 are only called so with a mark, or with no table to read
        // them.
        if (!bom && encoding_is_single_byte(fallback)) PROP_CHECK(utf8_valid(raw));
    } else {
        prop_label(p, "UTF-16");
        PROP_CHECK(bom || raw.len % 2 == 0);
    }
    // Detection then decoding never fails, whatever the bytes.
    Str rest = bom ? str_sub(raw, encoding_bom(e).len, raw.len) : raw;
    PROP_CHECK(utf8_valid(encoding_decode(prop_arena(p), e, rest, NULL)));
}

PROP(encoding_prop_document_saved_in_any_encoding_reads_back, 150) {
    Encoding e = (Encoding)prop_pick(p, ENCODING_COUNT);
    bool bom = prop_bool(p), crlf = prop_bool(p);
    // Text the encoding can write: for a single-byte one, what it reads from any bytes.
    Str text = encoding_is_single_byte(e)
                   ? encoding_decode(prop_arena(p), e, prop_bytes(p, 120), NULL)
                   : prop_utf8(p, 120);
    text = text_normalize_newlines(prop_arena(p), text);
    prop_note(p, "%s%s%s, %zu bytes", encoding_name(e), bom ? " with a mark" : "",
              crlf ? ", CRLF" : "", text.len);
    char path[128];
    snprintf(path, sizeof path, "/tmp/wye-prop-encoding-%d.txt", (int)getpid());
    test_temp_path(path);
    Document *doc = doc_new(1);
    buf_edit(doc->buf, 0, 0, text);
    doc_set_encoding(doc, e, bom);
    doc->line_ending = crlf ? LINE_ENDING_CRLF : LINE_ENDING_LF;
    PROP_CHECK(!doc_unencodable(doc, NULL));
    bool saved = doc_save(doc, path);
    PROP_CHECK(saved);
    doc_free(doc);
    if (!saved) return;
    Str raw;
    PROP_CHECK(os_read_file(prop_arena(p), path, &raw));
    // Read again as that encoding, the text is the same; and with a mark, nobody has to say
    // which encoding it is.
    Document *again = doc_open(1, path);
    PROP_CHECK(again != NULL);
    if (again) {
        bool marked = bom && encoding_bom(e).len > 0;
        if (marked) PROP_CHECK_EQ(again->encoding, e);
        bool reread = doc_reload_as(again, e);
        PROP_CHECK(reread);
        // A text that itself starts with the encoding's mark, saved without one, reads back
        // without it: the one case a file cannot tell apart.
        Str first = encoding_bom(e);
        bool ambiguous = !marked && first.len && text.len && str_starts_with(raw, first);
        if (!ambiguous) {
            PROP_CHECK_STR(rope_to_str(buf_text(again->buf), prop_arena(p)), text);
            PROP_CHECK_EQ(again->has_bom, marked);
            PROP_CHECK(!again->lossy);
            if (str_find_char(text, '\n') != STR_NPOS)
                PROP_CHECK_EQ(again->line_ending, crlf ? LINE_ENDING_CRLF : LINE_ENDING_LF);
        }
        doc_free(again);
    }
    os_remove_file(path);
}

// A macro of any steps is read back from its file as it was: the same steps in the same
// order, texts in a row as one, and the bytes counted.
PROP(macro_prop_written_and_read_back_is_the_same, 300) {
    Arena *arena = prop_arena(p);
    static const char *const actions[] = {"move-line-end", "newline", "macro-run:a.b",
                                          "open-project:/tmp/a \"b\" \\c", "é"};
    Macro m = {0}, back = {0};
    ByteBuf expect = {0}; // the steps as "A" or "T", then the text, then a NUL
    bool last_text = false;
    u32 count = 0;
    while (prop_more(p, &count, 6, 40)) {
        bool text = prop_bool(p);
        Str s = text ? prop_utf8(p, 12) : prop_one_of(p, actions, ARRAY_LEN(actions));
        bool valid = s.len > 0 && memchr(s.ptr, 0, s.len) == NULL;
        PROP_CHECK(valid == (text ? macro_add_text(&m, s) : macro_add_action(&m, s)));
        if (!valid) continue;
        if (text && last_text)
            expect.len--; // joins: over the NUL
        else
            array_push(&expect, text ? 'T' : 'A');
        array_append(&expect, (const u8 *)s.ptr, s.len);
        array_push(&expect, 0);
        last_text = text;
    }
    ByteBuf out = {0}, got = {0};
    macro_write(&m, &out);
    Str error = {0};
    PROP_CHECK(macro_parse(&back, (Str){(const char *)out.items, out.len}, arena, &error));
    PROP_CHECK_EQ(error.len, 0);
    PROP_CHECK_EQ(back.bytes, m.bytes);
    for (usize i = 0; i < back.steps.len; i++) {
        const MacroStep *step = &back.steps.items[i];
        array_push(&got, step->kind == MACRO_TEXT ? 'T' : 'A');
        array_append(&got, (const u8 *)step->text, step->len + 1);
    }
    PROP_CHECK_STR(((Str){(const char *)got.items, got.len}),
                   ((Str){(const char *)expect.items, expect.len}));
    array_free(&out);
    array_free(&got);
    array_free(&expect);
    macro_clear(&m);
    macro_clear(&back);
}

// Any bytes as a macro file: read or refused, never a crash; a refusal says why and leaves
// nothing, and what is read stays within a macro's limits.
PROP(macro_prop_any_file_is_read_or_refused, 400) {
    Arena *arena = prop_arena(p);
    static const char *const pieces[] = {"[",       "]",          "{",        "}",     ",",
                                         ":",       "\"action\"", "\"text\"", "\"a\"", "\"\"",
                                         "\"\\n\"", "1",          "null",     " ",     "//x\n"};
    Str text = S("");
    if (prop_chance(p, 30)) {
        text = prop_bytes(p, 60);
    } else {
        u32 count = 0;
        while (prop_more(p, &count, 12, 60))
            text = str_concat(arena, text, prop_one_of(p, pieces, ARRAY_LEN(pieces)));
    }
    Macro m = {0};
    macro_add_text(&m, S("before"));
    Str error = {0};
    if (macro_parse(&m, text, arena, &error)) {
        PROP_CHECK_EQ(error.len, 0);
        u32 bytes = 0;
        for (usize i = 0; i < m.steps.len; i++) {
            PROP_CHECK(m.steps.items[i].len > 0);
            bytes += m.steps.items[i].len;
        }
        PROP_CHECK_EQ(bytes, m.bytes);
    } else {
        PROP_CHECK(error.len > 0);
        PROP_CHECK_EQ(m.steps.len, 0);
        PROP_CHECK_EQ(m.bytes, 0);
    }
    macro_clear(&m);
}

// A name that is valid is one a file can have in the macros folder, whatever the bytes.
PROP(macro_prop_valid_names_are_file_names, 300) {
    Str name = prop_chance(p, 50) ? prop_bytes(p, 45) : prop_from(p, S("abzAZ09-_./ :"), 45);
    bool plain = name.len >= 1 && name.len <= MACRO_MAX_NAME && name.ptr[0] != '.';
    for (usize i = 0; i < name.len; i++) {
        u8 c = (u8)name.ptr[i];
        plain = plain && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                          (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.');
    }
    PROP_CHECK(macro_name_valid(name) == plain);
}

// The edits of a group are one undo step, whatever they are: one undo gives the text back.
PROP(editor_prop_group_undoes_in_one_step, 200) {
    Arena *arena = prop_arena(p);
    Str start = prop_lines(p, 6, 12);
    Buffer *b = buf_new(1, start);
    Editor *ed = editor_new(b);
    editor_set_time(ed, 1000);
    editor_set_cursor(ed, prop_u32(p, (u32)start.len));
    editor_group_begin(ed);
    u32 count = 0, edits = 0;
    while (prop_more(p, &count, 6, 30)) {
        usize before = buf_op_count(b);
        switch (prop_pick(p, 6)) {
        case 0:
            editor_type(ed, prop_one_of(p, (const char *const[]){"a", "(", "\"", "é"}, 4));
            break;
        case 1:
            editor_insert(ed, prop_ascii(p, 5));
            break;
        case 2:
            editor_delete(ed, prop_bool(p) ? MOVE_LEFT : MOVE_RIGHT);
            break;
        case 3:
            editor_move(ed, prop_bool(p) ? MOVE_DOWN : MOVE_LINE_END, prop_bool(p));
            break;
        case 4:
            editor_newline(ed);
            break;
        default:
            editor_move_lines(ed, prop_bool(p));
            break;
        }
        edits += buf_op_count(b) > before;
    }
    editor_group_end(ed);
    if (edits) editor_undo(ed);
    PROP_CHECK_STR(rope_to_str(buf_text(b), arena), start);
    PROP_CHECK(!buf_can_undo(b));
    editor_free(ed);
    buf_free(b);
}

// Readings laid out in columns agree with a model that looks at each column on its own: the
// latest reading inside it, else the reading after it when the one before it is close enough,
// else a gap.
PROP(docker_prop_stats_columns_match_a_model, 300) {
    u64 slot = 1000;
    u32 slots = prop_range_u32(p, 1, 40);
    static DockerEntry e;
    memset(&e, 0, sizeof e);
    u64 t = prop_u64(p, 5000), times[64];
    u32 n = 0;
    while (prop_more(p, &n, 20, 64)) {
        t += prop_u64(p, 4000);
        times[n - 1] = t;
    }
    // The ring may have wrapped: start it anywhere.
    e.ring_head = prop_u32(p, DOCKER_STATS_RING - 1);
    for (u32 i = 0; i < n; i++) {
        u32 at = (e.ring_head + i) % DOCKER_STATS_RING;
        e.sample_ns[at] = times[i];
        e.cpu_ring[at] = (f32)(i + 1);
        e.memory_ring[at] = (f32)(i + 1);
    }
    e.ring_head = (e.ring_head + n) % DOCKER_STATS_RING;
    e.ring_count = n;
    u64 now = (n ? times[n - 1] : 0) + prop_u64(p, 6000);
    if (n && prop_chance(p, 20)) now = times[prop_u32(p, n - 1)]; // readings after now
    prop_note(p, "%u readings, %u slots, now %llu", n, slots, (unsigned long long)now);
    f32 cpu[40], mem[40];
    docker_stats_columns(&e, now, slot, slots, cpu, mem);
    for (u32 c = 0; c < slots; c++) {
        // The column holds the ages [slots-1-c, slots-c) slots: times in (lo, hi].
        u64 hi_age = slots - 1 - c;
        f32 want = -1;
        i64 after = -1;
        for (u32 i = 0; i < n; i++) {
            if (times[i] > now) break;
            u64 age = (now - times[i]) / slot;
            if (age == hi_age) want = (f32)(i + 1);
            if (age < hi_age && after < 0) after = i;
        }
        if (want < 0 && after > 0 && times[after] - times[after - 1] <= slot + slot / 2 &&
            (now - times[after - 1]) / slot > hi_age)
            want = (f32)(after + 1);
        PROP_CHECK(cpu[c] == want);
        PROP_CHECK(mem[c] == cpu[c]);
    }
}

// The cluster's objects of a kind, after any lists and watch events, are those of a model
// that keeps one slot per namespace and name: sorted, each found, each with its last value.
PROP(kube_prop_cluster_matches_a_model, 300) {
    static const char *const k_ns[] = {"a", "b", "default"};
    static const char *const k_names[] = {"x", "y", "zz", "x-1"};
    enum { NS = 3, NAMES = 4, SLOTS = NS * NAMES };
    i32 model[SLOTS]; // the value (desired) of each slot; -1 when absent
    for (u32 i = 0; i < SLOTS; i++) model[i] = -1;
    KubeCluster c = {0};
    u64 generation = 0;
    u32 steps = 0;
    while (prop_more(p, &steps, 12, 40)) {
        u32 op = prop_u32(p, 4);
        if (op == 0) {
            // A new list: any subset, in any order, maybe naming a slot twice (the last wins).
            KubeObject items[SLOTS + 4];
            u32 n = 0;
            for (u32 i = 0; i < SLOTS; i++) model[i] = -1;
            while (prop_more(p, &n, 6, SLOTS + 4)) {
                u32 s = prop_u32(p, SLOTS - 1);
                KubeObject o = {.kind = KUBE_DEPLOYMENT,
                                .ns = str_from_cstr(k_ns[s / NAMES]),
                                .name = str_from_cstr(k_names[s % NAMES]),
                                .desired = (i32)prop_u32(p, 9)};
                items[n - 1] = o;
                model[s] = o.desired;
            }
            prop_note(p, "list of %u", n);
            kube_cluster_replace(&c, KUBE_DEPLOYMENT, items, n);
        } else {
            u32 s = prop_u32(p, SLOTS - 1);
            KubeWatchEvent ev = {.type = op == 1   ? KUBE_WATCH_ADDED
                                         : op == 2 ? KUBE_WATCH_MODIFIED
                                         : op == 3 ? KUBE_WATCH_DELETED
                                                   : KUBE_WATCH_BOOKMARK};
            ev.object = (KubeObject){.kind = KUBE_DEPLOYMENT,
                                     .ns = str_from_cstr(k_ns[s / NAMES]),
                                     .name = str_from_cstr(k_names[s % NAMES]),
                                     .desired = (i32)prop_u32(p, 9)};
            prop_note(p, "event %u on %s/%s", op, k_ns[s / NAMES], k_names[s % NAMES]);
            kube_cluster_apply(&c, KUBE_DEPLOYMENT, &ev);
            if (op == 1 || op == 2) model[s] = ev.object.desired;
            if (op == 3) model[s] = -1;
        }
        PROP_CHECK(c.generation >= generation);
        generation = c.generation;
        u32 present = 0;
        for (u32 s = 0; s < SLOTS; s++) {
            KubeEntry *e = kube_cluster_find(&c, KUBE_DEPLOYMENT, str_from_cstr(k_ns[s / NAMES]),
                                             str_from_cstr(k_names[s % NAMES]));
            PROP_CHECK((e != NULL) == (model[s] >= 0));
            if (e && model[s] >= 0) PROP_CHECK_EQ(e->o.desired, model[s]);
            present += model[s] >= 0;
        }
        PROP_CHECK_EQ(c.objects[KUBE_DEPLOYMENT].len, present);
        for (usize i = 1; i < c.objects[KUBE_DEPLOYMENT].len; i++) {
            const KubeObject *a = &c.objects[KUBE_DEPLOYMENT].items[i - 1]->o;
            const KubeObject *b = &c.objects[KUBE_DEPLOYMENT].items[i]->o;
            i32 by_ns = str_cmp(a->ns, b->ns);
            PROP_CHECK(by_ns < 0 || (by_ns == 0 && str_cmp(a->name, b->name) < 0));
        }
    }
    kube_cluster_free(&c);
}

#include "ai/agent_plan.h"

// The steps of a plan agree with a model built with the text: a numbered item at the margin or
// a heading begins one, except inside a fence; every byte from the first step on is in one.
PROP(agent_plan_prop_steps_match_a_model, 300) {
    Arena *arena = prop_arena(p);
    Str text = S("");
    u32 starts[64], expected = 0, count = 0;
    bool fenced = false;
    while (prop_more(p, &count, 10, 60)) {
        static const char *const plain[] = {"text", "  2. indented", "1.5 kg",  "#tag",
                                            "",     "- item",        "**bold**"};
        u32 kind = prop_pick(p, 5);
        Str line;
        bool step = false;
        if (kind == 0) {
            line = prop_one_of(p, plain, ARRAY_LEN(plain));
        } else if (kind == 1) {
            line = str_fmt(arena, "%u%c %.*s", prop_u32(p, 999), prop_bool(p) ? '.' : ')',
                           STR_ARG(prop_ascii(p, 12)));
            step = true;
        } else if (kind == 2) {
            line = str_fmt(arena, "%.*s %.*s", (int)prop_range_u32(p, 1, 6), "######",
                           STR_ARG(prop_ascii(p, 12)));
            step = true;
        } else if (kind == 3) {
            line = S("```");
            fenced = !fenced;
        } else {
            line = prop_utf8(p, 20);
            usize nl = str_find_char(line, '\n');
            if (nl != STR_NPOS) line = str_sub(line, 0, nl);
            // Text that happens to look like a step, or a fence, is not this kind's.
            AgentPlanStep one[1];
            if (agent_plan_steps(line, one, 1) || str_find(line, S("```")) != STR_NPOS ||
                str_find(line, S("~~~")) != STR_NPOS)
                line = S("words");
        }
        // A line of a step's text with a newline in it would be two lines.
        if (str_find_char(line, '\n') != STR_NPOS) {
            line = S("words");
            step = false;
        }
        if (step && !fenced && expected < ARRAY_LEN(starts)) starts[expected++] = (u32)text.len;
        text = str_fmt(arena, "%.*s%.*s\n", STR_ARG(text), STR_ARG(line));
    }
    AgentPlanStep steps[64];
    u32 n = agent_plan_steps(text, steps, ARRAY_LEN(steps));
    prop_note(p, "text: %.*s", STR_ARG(text));
    PROP_CHECK_EQ(n, expected);
    for (u32 i = 0; i < n && i < expected; i++) {
        PROP_CHECK_EQ(steps[i].start, starts[i]);
        PROP_CHECK_EQ(steps[i].end, i + 1 < n ? steps[i + 1].start : (u32)text.len);
    }
}

// A plan written, commented and kept in a thread's file reads back the same, and writes the
// same bytes again.
PROP(agent_plan_prop_file_round_trip, 300) {
    Arena *arena = prop_arena(p);
    AgentPlan plan = {0};
    const char *why;
    Str text = str_fmt(arena, "1. %.*s\n## %.*s\n%.*s", STR_ARG(prop_ascii(p, 20)),
                       STR_ARG(prop_ascii(p, 20)), STR_ARG(prop_utf8(p, 60)));
    // A plan that is not UTF-8, or has a NUL in it, is no text, and is refused.
    bool text_ok = utf8_valid(text) && !memchr(text.ptr, 0, text.len);
    PROP_CHECK_EQ(agent_plan_write(&plan, text, prop_ascii(p, 100), &why), text_ok);
    if (!text_ok) return;
    u32 count = 0;
    while (prop_more(p, &count, 4, 20)) {
        u32 step = prop_bool(p) ? AGENT_PLAN_WHOLE : prop_u32(p, 2);
        agent_plan_comment(&plan, step, prop_utf8(p, 40), &why);
    }
    if (prop_bool(p)) agent_plan_sent(&plan, PLAN_VERDICT_PROCEED);
    ByteBuf out = {0}, again = {0};
    JsonWriter w = json_writer(&out);
    agent_plan_encode(&plan, &w);
    AgentPlan back;
    Str json = {(const char *)out.items, out.len};
    PROP_CHECK(agent_plan_decode(json_parse(arena, json, NULL), &back));
    PROP_CHECK_EQ(back.version, plan.version);
    PROP_CHECK_EQ(back.approved, plan.approved);
    PROP_CHECK_EQ(back.comments.len, plan.comments.len);
    PROP_CHECK_STR(str_from_cstr(back.call), str_from_cstr(plan.call));
    w = json_writer(&again);
    agent_plan_encode(&back, &w);
    PROP_CHECK_STR(((Str){(const char *)again.items, again.len}), json);
    array_free(&out);
    array_free(&again);
    agent_plan_free(&back);
    agent_plan_free(&plan);
}

// A comment stays with the step it was written on when the plan is written again with its
// steps in another order, and is on an earlier version when its step is gone.
PROP(agent_plan_prop_comments_follow_their_step, 300) {
    Arena *arena = prop_arena(p);
    u32 n = prop_range_u32(p, 1, 8);
    Str titles[8], text = S("");
    for (u32 i = 0; i < n; i++) {
        titles[i] = str_fmt(arena, "step %u %.*s", i, STR_ARG(prop_from(p, S("abc "), 6)));
        titles[i] = str_trim(titles[i]);
        text = str_fmt(arena, "%.*s%u. %.*s\n", STR_ARG(text), i + 1, STR_ARG(titles[i]));
    }
    AgentPlan plan = {0};
    const char *why;
    PROP_CHECK(agent_plan_write(&plan, text, S("c"), &why));
    u32 on = prop_u32(p, n - 1);
    PROP_CHECK(agent_plan_comment(&plan, on, S("a comment"), &why));
    // The steps again, shuffled, some left out.
    u32 order[8];
    for (u32 i = 0; i < n; i++) order[i] = i;
    for (u32 i = n; i > 1; i--) {
        u32 j = prop_u32(p, i - 1), t = order[i - 1];
        order[i - 1] = order[j];
        order[j] = t;
    }
    u32 kept = prop_range_u32(p, 1, n);
    Str again = S("");
    i64 expected = -1;
    for (u32 i = 0; i < kept; i++) {
        again = str_fmt(arena, "%.*s## %.*s\n", STR_ARG(again), STR_ARG(titles[order[i]]));
        if (order[i] == on && expected < 0) expected = i;
    }
    PROP_CHECK(agent_plan_write(&plan, again, S("d"), &why));
    prop_note(p, "first: %.*s again: %.*s", STR_ARG(text), STR_ARG(again));
    PROP_CHECK_EQ(agent_plan_comment_step(&plan, 0), expected);
    agent_plan_free(&plan);
}

// --- ZIP archives and documents as text (base/zip, office/office) --------------------------------

PROP(inflate_prop_deflate_round_trip, 300) {
    Arena *a = prop_arena(p);
    // Bytes with repeats in them, so the encoder finds matches near and far.
    Str text = prop_bytes(p, 64);
    for (u32 n = 0; prop_more(p, &n, 3, 8);)
        text = str_concat(a, text, prop_chance(p, 50) ? text : prop_bytes(p, 300));
    u32 block = prop_pick(p, 4) * 97;
    bool stored = prop_bool(p);
    prop_note(p, "%zu bytes, blocks of %u%s", text.len, block, stored ? ", stored" : "");
    ByteBuf packed = {0};
    zw_deflate(&packed, text, block, stored);
    u8 *out = arena_push(a, text.len + 1, 1);
    PROP_CHECK(inflate_raw((Str){(const char *)packed.items, packed.len}, out, text.len));
    PROP_CHECK(!memcmp(out, text.ptr, text.len));
    // One byte more than the stream holds is a failure, not a guess.
    PROP_CHECK(!inflate_raw((Str){(const char *)packed.items, packed.len}, out, text.len + 1));
    array_free(&packed);
}

PROP(zip_prop_entries_read_back_as_written, 200) {
    Arena *a = prop_arena(p);
    ZipWriter w = {
        .zip64 = prop_bool(p), .block_len = prop_pick(p, 3) * 50, .stored_blocks = prop_bool(p)};
    Str names[12], datas[12];
    u32 count = 0;
    for (u32 n = 0; prop_more(p, &n, 4, 12);) {
        names[count] = str_fmt(a, "%u/%.*s", count, STR_ARG(prop_from(p, S("abc.-_/ "), 12)));
        datas[count] = prop_chance(p, 50) ? prop_bytes(p, 200) : prop_lines(p, 20, 30);
        zw_add(&w, str_cstr(a, names[count]), datas[count], prop_bool(p));
        count++;
    }
    Zip z;
    Str error = S("");
    PROP_CHECK(zip_open(&z, a, zw_finish(&w), &error));
    PROP_CHECK_EQ(z.count, count);
    for (u32 i = 0; i < count && i < z.count; i++) {
        Str out;
        PROP_CHECK_STR(z.entries[i].name, names[i]);
        PROP_CHECK(zip_find(&z, names[i]) == &z.entries[i]);
        PROP_CHECK(zip_read(&z, &z.entries[i], a, KB(64), &out, &error));
        PROP_CHECK_STR(out, datas[i]);
    }
    zw_free(&w);
}

PROP(office_prop_word_paragraphs_come_back, 200) {
    Arena *a = prop_arena(p);
    // Paragraphs of words, some with what XML escapes, some split into runs.
    ByteBuf body = {0}, want = {0};
    for (u32 n = 0; prop_more(p, &n, 4, 10);) {
        Str para = str_trim(prop_from(p, S("abc xyz<>&\"'1."), 30));
        Str xml = S("<w:p>");
        for (usize i = 0; i < para.len;) {
            usize run = MIN(para.len - i, (usize)prop_pick(p, 8) + 1);
            Str piece = str_sub(para, i, i + run), escaped = S("");
            for (usize k = 0; k < piece.len; k++) {
                char c = piece.ptr[k];
                Str e = c == '<'   ? S("&lt;")
                        : c == '>' ? S("&gt;")
                        : c == '&' ? S("&amp;")
                        : c == '"' ? S("&quot;")
                                   : (Str){&piece.ptr[k], 1};
                escaped = str_concat(a, escaped, e);
            }
            xml = str_fmt(a, "%.*s<w:r><w:t xml:space=\"preserve\">%.*s</w:t></w:r>", STR_ARG(xml),
                          STR_ARG(escaped));
            i += run;
        }
        xml = str_concat(a, xml, S("</w:p>"));
        array_append(&body, (const u8 *)xml.ptr, xml.len);
        if (!para.len) continue;
        if (want.len) array_append(&want, (const u8 *)"\n\n", 2);
        array_append(&want, (const u8 *)para.ptr, para.len);
    }
    Str doc = str_fmt(a, "<w:document xmlns:w=\"w\"><w:body>%.*s</w:body></w:document>",
                      (int)body.len, (const char *)body.items);
    ZipWriter w = {0};
    zw_add(&w, "[Content_Types].xml",
           S("<Types><Override PartName=\"/word/document.xml\" ContentType=\"application/"
             "vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/></Types>"),
           true);
    zw_add(&w, "_rels/.rels",
           S("<Relationships><Relationship Id=\"r\" Type=\"x/officeDocument\" "
             "Target=\"word/document.xml\"/></Relationships>"),
           true);
    zw_add(&w, "word/document.xml", doc, prop_bool(p));
    Str text, error = S("");
    prop_note(p, "%.*s", STR_ARG(doc));
    PROP_CHECK(office_text(a, zw_finish(&w), &text, &error));
    PROP_CHECK_STR(text, ((Str){(const char *)want.items, want.len}));
    zw_free(&w);
    array_free(&body);
    array_free(&want);
}

// Records of lines, written as the Agenzia writes them, padded or not, give back each record's
// lines without the spaces after them, less the blank ones a record starts and ends with, in
// blocks that start on the lines they say and come from the lines of the file they say.
PROP(receipt_prop_records_give_back_their_lines, 200) {
    Arena *a = prop_arena(p);
    ByteBuf file = {0}, want = {0};
    u32 row = 0, records = 0, want_rows[8], want_md[8], blocks = 0, md_row = 0;
    const char *eol = prop_bool(p) ? "\r\n" : "\n";
    for (u32 n = 0; prop_more(p, &n, 3, 8);) {
        const char *lines[12];
        u32 count = 0;
        for (u32 k = 0; prop_more(p, &k, 4, 12);)
            lines[count++] = str_cstr(a, prop_from(p, S("ab :,' "), 79));
        Str record = receipt_record(a, (char)('A' + prop_pick(p, 26)), prop_bool(p) ? 'P' : ' ',
                                    lines, count, prop_bool(p));
        array_append(&file, (const u8 *)record.ptr, record.len);
        array_append(&file, (const u8 *)eol, strlen(eol));
        // The model: trimmed lines, from the first that is not blank to the last.
        u32 first = count, last = 0;
        for (u32 k = 0; k < count; k++) {
            if (!str_trim(str_from_cstr(lines[k])).len) continue;
            first = MIN(first, k);
            last = k;
        }
        if (first < count) {
            if (want.len) array_append(&want, (const u8 *)"\n", 1), md_row++;
            want_rows[blocks] = row, want_md[blocks++] = md_row;
            array_append(&want, (const u8 *)"```\n", 4);
            for (u32 k = first; k <= last; k++) {
                Str line = str_from_cstr(lines[k]);
                while (line.len && line.ptr[line.len - 1] == ' ') line.len--;
                array_append(&want, (const u8 *)line.ptr, line.len);
                array_append(&want, (const u8 *)"\n", 1);
            }
            array_append(&want, (const u8 *)"```\n", 4);
            md_row += last - first + 3;
        }
        row++, records++;
        if (prop_chance(p, 20)) {
            array_append(&file, (const u8 *)eol, strlen(eol)); // an empty line between
            row++;
        }
    }
    Receipt r;
    Str error = S("");
    // No record at all is not a receipt.
    PROP_CHECK_EQ(receipt_read(a, (Str){(const char *)file.items, file.len}, &r, &error),
                  records > 0);
    PROP_CHECK_STR(r.markdown, ((Str){(const char *)want.items, want.len}));
    PROP_CHECK_EQ(r.blocks, blocks);
    for (u32 i = 0; i < MIN(blocks, r.blocks); i++) {
        PROP_CHECK_EQ(r.file_rows[i], want_rows[i]);
        PROP_CHECK_EQ(r.markdown_rows[i], want_md[i]);
        PROP_CHECK_EQ(receipt_file_row(&r, want_md[i]), want_rows[i]);
    }
    array_free(&file);
    array_free(&want);
}

PROP(office_prop_archive_lists_every_entry, 150) {
    Arena *a = prop_arena(p);
    ZipWriter w = {0};
    Str names[10];
    u32 count = 0;
    for (u32 n = 0; prop_more(p, &n, 4, 10);) {
        names[count] = str_fmt(a, "f%u%.*s", count, STR_ARG(prop_from(p, S("abc._-"), 8)));
        zw_add(&w, str_cstr(a, names[count]),
               prop_chance(p, 50) ? prop_bytes(p, 40) : prop_ascii(p, 40), prop_bool(p));
        count++;
    }
    Str text, error = S("");
    PROP_CHECK(office_text(a, zw_finish(&w), &text, &error));
    PROP_CHECK(utf8_valid(text));
    for (u32 i = 0; i < count; i++)
        PROP_CHECK(str_find(text, str_fmt(a, "| %.*s |", STR_ARG(names[i]))) != STR_NPOS);
    zw_free(&w);
}

// What a cell's text is once read: blank ones are no cells.
static void prop_want_cell(Prop *p, ByteBuf *want, u32 row, u32 col, Str text) {
    if (!str_trim(text).len) return;
    Str line = str_fmt(prop_arena(p), "%u,%u=%.*s\x1f", row, col, STR_ARG(text));
    array_append(want, (const u8 *)line.ptr, line.len);
}

static Str prop_book_cells(Prop *p, const OfficeBook *book) {
    ByteBuf got = {0};
    for (u32 s = 0; s < book->count; s++)
        for (usize i = 0; i < book->sheets[s].count; i++) {
            const OfficeCell *c = &book->sheets[s].cells[i];
            Str line = str_fmt(prop_arena(p), "%u,%u=%.*s\x1f", c->row, c->col, STR_ARG(c->text));
            array_append(&got, (const u8 *)line.ptr, line.len);
        }
    Str out = str_dup(prop_arena(p), (Str){(const char *)got.items, got.len});
    array_free(&got);
    return out;
}

PROP(office_prop_csv_fields_come_back_as_cells, 200) {
    Arena *a = prop_arena(p);
    // Fields with delimiters, quotes and line breaks in them, quoted when they need it and
    // sometimes when they do not.
    ByteBuf csv = {0}, want = {0};
    u32 row = 0;
    for (u32 r = 0; prop_more(p, &r, 5, 12); row++) {
        u32 cols = prop_pick(p, 5) + 1;
        for (u32 c = 0; c < cols; c++) {
            Str field = prop_from(p, S("ab 1,;\"\n\r"), 8);
            bool needs =
                str_find_char(field, ',') != STR_NPOS || str_find_char(field, ';') != STR_NPOS ||
                str_find_char(field, '"') != STR_NPOS || str_find_char(field, '\n') != STR_NPOS ||
                str_find_char(field, '\r') != STR_NPOS;
            if (c) array_push(&csv, ',');
            if (needs || prop_chance(p, 20)) {
                array_push(&csv, '"');
                for (usize i = 0; i < field.len; i++) {
                    if (field.ptr[i] == '"') array_push(&csv, '"');
                    array_push(&csv, (u8)field.ptr[i]);
                }
                array_push(&csv, '"');
            } else {
                array_append(&csv, (const u8 *)field.ptr, field.len);
            }
            prop_want_cell(p, &want, row, c, field);
        }
        if (prop_bool(p)) array_push(&csv, '\r');
        array_push(&csv, '\n');
    }
    Str text = str_dup(a, (Str){(const char *)csv.items, csv.len}), error = S("");
    prop_note(p, "%.*s", STR_ARG(text));
    OfficeBook book;
    PROP_CHECK(office_csv(a, text, 100000, &book, &error));
    PROP_CHECK_STR(prop_book_cells(p, &book), ((Str){(const char *)want.items, want.len}));
    array_free(&csv);
    array_free(&want);
}

PROP(office_prop_xlsx_cells_come_back, 150) {
    Arena *a = prop_arena(p);
    // Cells at places in rising order, some with what XML escapes, as inline strings.
    ByteBuf sheet = {0}, want = {0};
    Str head = S("<worksheet><sheetData>");
    array_append(&sheet, (const u8 *)head.ptr, head.len);
    u32 row = 0;
    for (u32 r = 0; prop_more(p, &r, 4, 10);) {
        row += prop_pick(p, 3) + (r > 1);
        Str xml = str_fmt(a, "<row r=\"%u\">", row + 1);
        u32 col = 0;
        for (u32 c = 0; prop_more(p, &c, 3, 6);) {
            col += prop_pick(p, 30) + (c > 1);
            Str text = prop_from(p, S("ab 1<>&\"'"), 8);
            Str escaped = S("");
            for (usize k = 0; k < text.len; k++) {
                char ch = text.ptr[k];
                Str e = ch == '<'   ? S("&lt;")
                        : ch == '>' ? S("&gt;")
                        : ch == '&' ? S("&amp;")
                                    : (Str){&text.ptr[k], 1};
                escaped = str_concat(a, escaped, e);
            }
            xml = str_fmt(a,
                          "%.*s<c r=\"%.*s%u\" t=\"inlineStr\"><is><t xml:space=\"preserve\">"
                          "%.*s</t></is></c>",
                          STR_ARG(xml), STR_ARG(office_column_name(a, col)), row + 1,
                          STR_ARG(escaped));
            prop_want_cell(p, &want, row, col, text);
        }
        xml = str_concat(a, xml, S("</row>"));
        array_append(&sheet, (const u8 *)xml.ptr, xml.len);
    }
    Str tail = S("</sheetData></worksheet>");
    array_append(&sheet, (const u8 *)tail.ptr, tail.len);
    ZipWriter w = {0};
    zw_add(&w, "[Content_Types].xml",
           S("<Types><Override PartName=\"/xl/workbook.xml\" ContentType=\"application/"
             "vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/></Types>"),
           true);
    zw_add(&w, "_rels/.rels",
           S("<Relationships><Relationship Id=\"r\" Type=\"x/officeDocument\" "
             "Target=\"xl/workbook.xml\"/></Relationships>"),
           true);
    zw_add(&w, "xl/workbook.xml",
           S("<workbook><sheets><sheet name=\"S\" r:id=\"rId1\"/></sheets></workbook>"), true);
    zw_add(&w, "xl/_rels/workbook.xml.rels",
           S("<Relationships><Relationship Id=\"rId1\" Type=\"x/worksheet\" "
             "Target=\"sheet.xml\"/></Relationships>"),
           true);
    Str xml = str_dup(a, (Str){(const char *)sheet.items, sheet.len});
    zw_add(&w, "xl/sheet.xml", xml, prop_bool(p));
    prop_note(p, "%.*s", STR_ARG(xml));
    OfficeBook book;
    Str error = S("");
    PROP_CHECK(office_book(a, zw_finish(&w), 100000, &book, &error));
    PROP_CHECK_STR(prop_book_cells(p, &book), ((Str){(const char *)want.items, want.len}));
    zw_free(&w);
    array_free(&sheet);
    array_free(&want);
}

// Mermaid: C4, mind maps, kanban, block and architecture diagrams.

// Whether a scene drawn from `text` holds every label of `labels` as a line of text, and
// every item lies inside its picture with no coordinate that is not a number.
static void mm_misc_check(Prop *p, Str text, const Str *labels, u32 count) {
    Arena *arena = prop_arena(p);
    MermaidScene s;
    bool drawn = mermaid_draw(arena, text, (MermaidMetrics){8, 16, 24}, &s);
    PROP_CHECK(drawn);
    if (!drawn) return;
    for (u32 i = 0; i < count; i++) {
        bool found = false;
        for (u32 k = 0; k < s.item_count && !found; k++)
            found = s.items[k].kind == MERMAID_ITEM_TEXT && str_eq(s.items[k].text, labels[i]);
        if (!found) prop_note(p, "label \"%.*s\" not drawn", STR_ARG(labels[i]));
        PROP_CHECK(found);
    }
    const f32 e = 0.5f;
    for (u32 k = 0; k < s.item_count; k++) {
        const MermaidItem *it = &s.items[k];
        PROP_CHECK(isfinite(it->x) && isfinite(it->y) && isfinite(it->w) && isfinite(it->h));
        PROP_CHECK(str_find_char(it->text, '\n') == STR_NPOS); // a text is one line
        if (it->kind == MERMAID_ITEM_RECT)
            PROP_CHECK(it->x >= -e && it->y >= -e && it->x + it->w <= s.width + e &&
                       it->y + it->h <= s.height + e);
        if (it->kind == MERMAID_ITEM_TEXT) {
            f32 left = it->align == MERMAID_CENTER  ? it->x - it->w * 0.5f
                       : it->align == MERMAID_RIGHT ? it->x - it->w
                                                    : it->x;
            PROP_CHECK(left >= -e && it->y >= -e && left + it->w <= s.width + e &&
                       it->y + it->h <= s.height + e);
        }
        for (u32 q = 0; q < it->count; q++) {
            MermaidPoint pt = s.points[it->first + q];
            f32 slack = it->stroke_w + e;
            PROP_CHECK(isfinite(pt.x) && isfinite(pt.y) && pt.x >= -slack && pt.y >= -slack &&
                       pt.x <= s.width + slack && pt.y <= s.height + slack);
        }
    }
}

PROP(mermaid_kanban_prop_every_column_and_card_is_drawn_inside, 200) {
    Arena *arena = prop_arena(p);
    static const char *const k_meta[] = {"",
                                         "@{ ticket: T-1 }",
                                         "@{ assigned: 'ann', priority: 'High' }",
                                         "@{ priority: 'Very Low', ticket: \"X, Y\" }",
                                         "@{ priority: 'Very High' }",
                                         "@{ ticket: 'A<br>B' }"};
    Str text = S("kanban\n"), labels[64];
    u32 count = 0, columns = 0;
    while (prop_more(p, &columns, 3, 8)) {
        labels[count++] = str_fmt(arena, "Column %u", columns);
        text = str_fmt(arena, "%.*s  c%u[Column %u]\n", STR_ARG(text), columns, columns);
        u32 cards = 0;
        while (prop_more(p, &cards, 3, 6)) {
            labels[count] = str_fmt(arena, "card %u.%u", columns, cards);
            text = str_fmt(arena, "%.*s    k%u_%u[%.*s]%s\n", STR_ARG(text), columns, cards,
                           STR_ARG(labels[count]), prop_one_of(p, k_meta, ARRAY_LEN(k_meta)).ptr);
            count++;
        }
    }
    if (!prop_assume(p, columns > 0)) return;
    prop_note(p, "%.*s", STR_ARG(text));
    mm_misc_check(p, text, labels, count);
}

PROP(mermaid_mindmap_prop_every_node_is_drawn_inside, 200) {
    Arena *arena = prop_arena(p);
    static const char *const k_shapes[][2] = {{"[", "]"}, {"(", ")"},   {"((", "))"}, {"))", "(("},
                                              {")", "("}, {"{{", "}}"}, {"", ""}};
    Str text = S("mindmap\n"), labels[40];
    u32 count = 0, depth = 0;
    while (prop_more(p, &count, 10, 40)) {
        // The first is the root; the others go at most one level under the one before.
        if (count > 1) depth = prop_range_u32(p, 1, depth + 1);
        u32 shape = prop_pick(p, ARRAY_LEN(k_shapes));
        labels[count - 1] = str_fmt(arena, "node %u", count - 1);
        text =
            str_fmt(arena, "%.*s%*sn%u%s%.*s%s\n", STR_ARG(text), (int)(2 + 2 * depth), "",
                    count - 1, k_shapes[shape][0], STR_ARG(labels[count - 1]), k_shapes[shape][1]);
        if (!k_shapes[shape][0][0]) // the default shape: its whole line is its label
            labels[count - 1] = str_fmt(arena, "n%unode %u", count - 1, count - 1);
        if (prop_chance(p, 10))
            text =
                str_fmt(arena, "%.*s%*s::icon(fa fa-x)\n", STR_ARG(text), (int)(4 + 2 * depth), "");
        if (count == 1) depth = 0;
    }
    if (!prop_assume(p, count > 0)) return;
    prop_note(p, "%.*s", STR_ARG(text));
    mm_misc_check(p, text, labels, count);
}

PROP(mermaid_block_prop_every_block_is_drawn_inside, 200) {
    Arena *arena = prop_arena(p);
    static const char *const k_shapes[][2] = {
        {"[\"", "\"]"},    {"(\"", "\")"},    {"([\"", "\"])"},   {"[[\"", "\"]]"},
        {"[(\"", "\")]"},  {"((\"", "\"))"},  {">\"", "\"]"},     {"{\"", "\"}"},
        {"{{\"", "\"}}"},  {"[/\"", "\"/]"},  {"[\\\"", "\"\\]"}, {"[/\"", "\"\\]"},
        {"[\\\"", "\"/]"}, {"(((\"", "\")))"}};
    static const char *const k_dirs[] = {"right", "left", "up", "down", "x", "y", "right, down"};
    static const char *const k_links[] = {"-->", "---", "-.->", "==>",
                                          "--x", "--o", "<-->", "-- \"says\" -->"};
    Str text = prop_chance(p, 70)
                   ? str_fmt(arena, "block-beta\n  columns %u\n", prop_range_u32(p, 1, 5))
                   : S("block\n");
    Str labels[40];
    u32 count = 0, group = 0;
    bool open = false;
    while (prop_more(p, &count, 8, 30)) {
        u32 i = count - 1;
        if (!open && prop_chance(p, 10)) {
            text = str_fmt(arena, "%.*s  block:g%u%s\n    columns %u\n", STR_ARG(text), group++,
                           prop_chance(p, 50) ? ":2" : "", prop_range_u32(p, 1, 3));
            open = true;
        }
        if (prop_chance(p, 10))
            text = str_fmt(arena, "%.*s  space:%u\n", STR_ARG(text), prop_range_u32(p, 1, 3));
        labels[i] = str_fmt(arena, "b %u", i);
        Str span = prop_chance(p, 25) ? str_fmt(arena, ":%u", prop_range_u32(p, 1, 4)) : S("");
        if (prop_chance(p, 15))
            text = str_fmt(arena, "%.*s  a%u<[\"%.*s\"]>(%s)%.*s\n", STR_ARG(text), i,
                           STR_ARG(labels[i]), prop_one_of(p, k_dirs, ARRAY_LEN(k_dirs)).ptr,
                           STR_ARG(span));
        else {
            u32 shape = prop_pick(p, ARRAY_LEN(k_shapes));
            text = str_fmt(arena, "%.*s  a%u%s%.*s%s%.*s\n", STR_ARG(text), i, k_shapes[shape][0],
                           STR_ARG(labels[i]), k_shapes[shape][1], STR_ARG(span));
        }
        if (open && prop_chance(p, 30))
            text = str_fmt(arena, "%.*s  end\n", STR_ARG(text)), open = false;
    }
    if (!prop_assume(p, count > 0)) return;
    if (open) text = str_fmt(arena, "%.*s  end\n", STR_ARG(text));
    u32 links = prop_u32(p, 6);
    for (u32 k = 0; k < links; k++)
        text = str_fmt(arena, "%.*s  a%u %s a%u\n", STR_ARG(text), prop_u32(p, count - 1),
                       prop_one_of(p, k_links, ARRAY_LEN(k_links)).ptr, prop_u32(p, count - 1));
    if (prop_chance(p, 30)) text = str_fmt(arena, "%.*s  style a0 fill:#f00\n", STR_ARG(text));
    prop_note(p, "%.*s", STR_ARG(text));
    mm_misc_check(p, text, labels, count);
}

PROP(mermaid_architecture_prop_every_service_is_drawn_inside, 200) {
    Arena *arena = prop_arena(p);
    static const char *const k_icons[] = {"(cloud)",  "(database)",  "(disk)",  "(internet)",
                                          "(server)", "(logos:aws)", "(\"T\")", ""};
    static const char *const k_arrows[] = {"--", "-->", "<--", "<-->", "-[t]-"};
    const char *sides = "LRTB";
    Str text = S("architecture-beta\n"), labels[24];
    u32 groups = prop_u32(p, 3);
    for (u32 g = 0; g < groups; g++)
        text = str_fmt(arena, "%.*s  group g%u(cloud)[G %u<br>x]%s\n", STR_ARG(text), g, g,
                       g && prop_chance(p, 50) ? str_fmt(arena, " in g%u", prop_u32(p, g - 1)).ptr
                                               : "");
    u32 count = 0;
    while (prop_more(p, &count, 6, 20)) {
        u32 i = count - 1;
        labels[i] = str_fmt(arena, "S %u", i);
        Str in = groups && prop_chance(p, 50) ? str_fmt(arena, " in g%u", prop_u32(p, groups - 1))
                                              : S("");
        if (prop_chance(p, 10)) {
            text = str_fmt(arena, "%.*s  junction s%u%.*s\n", STR_ARG(text), i, STR_ARG(in));
            labels[i] = S("");
        } else {
            text = str_fmt(arena, "%.*s  service s%u%s[%.*s]%.*s\n", STR_ARG(text), i,
                           prop_one_of(p, k_icons, ARRAY_LEN(k_icons)).ptr, STR_ARG(labels[i]),
                           STR_ARG(in));
        }
    }
    if (!prop_assume(p, count > 0)) return;
    u32 edges = prop_u32(p, 2 * count);
    for (u32 k = 0; k < edges; k++)
        text = str_fmt(arena, "%.*s  s%u%s:%c %s %c:s%u%s\n", STR_ARG(text), prop_u32(p, count - 1),
                       prop_chance(p, 10) ? "{group}" : "", sides[prop_u32(p, 3)],
                       prop_one_of(p, k_arrows, ARRAY_LEN(k_arrows)).ptr, sides[prop_u32(p, 3)],
                       prop_u32(p, count - 1), prop_chance(p, 10) ? "{group}" : "");
    prop_note(p, "%.*s", STR_ARG(text));
    u32 n = 0;
    for (u32 i = 0; i < count; i++)
        if (labels[i].len) labels[n++] = labels[i];
    mm_misc_check(p, text, labels, n);
}

PROP(mermaid_c4_prop_every_element_is_drawn_inside, 200) {
    Arena *arena = prop_arena(p);
    static const char *const k_elements[] = {"Person",       "Person_Ext",         "System",
                                             "SystemDb_Ext", "SystemQueue",        "Container",
                                             "ContainerDb",  "ContainerQueue_Ext", "Component",
                                             "ComponentDb",  "Component_Ext"};
    static const char *const k_boundaries[] = {"Boundary",        "Enterprise_Boundary",
                                               "System_Boundary", "Container_Boundary",
                                               "Deployment_Node", "Node_L"};
    static const char *const k_rels[] = {"Rel", "BiRel", "Rel_U", "Rel_Back", "Rel_R"};
    Str text = S("C4Context\n"), labels[40];
    u32 count = 0, depth = 0, boundaries = 0;
    while (prop_more(p, &count, 8, 30)) {
        u32 i = count - 1;
        if (depth < 4 && prop_chance(p, 15)) {
            text = str_fmt(arena, "%.*s%s(b%u, \"Bound %u\", \"kind<br/>two\") {\n", STR_ARG(text),
                           prop_one_of(p, k_boundaries, ARRAY_LEN(k_boundaries)).ptr, boundaries,
                           boundaries);
            boundaries++, depth++;
        }
        labels[i] = str_fmt(arena, "E %u", i);
        text = str_fmt(arena, "%.*s%s(e%u, \"%.*s\", \"tech\", \"some words of description\")\n",
                       STR_ARG(text), prop_one_of(p, k_elements, ARRAY_LEN(k_elements)).ptr, i,
                       STR_ARG(labels[i]));
        if (depth && prop_chance(p, 25)) text = str_fmt(arena, "%.*s}\n", STR_ARG(text)), depth--;
    }
    if (!prop_assume(p, count > 0)) return;
    while (depth--) text = str_fmt(arena, "%.*s}\n", STR_ARG(text));
    u32 rels = prop_u32(p, 8);
    for (u32 k = 0; k < rels; k++)
        text = str_fmt(arena, "%.*s%s(e%u, e%u, \"uses\", \"HTTP\")\n", STR_ARG(text),
                       prop_one_of(p, k_rels, ARRAY_LEN(k_rels)).ptr, prop_u32(p, count - 1),
                       prop_u32(p, count - 1));
    if (prop_chance(p, 30))
        text = str_fmt(arena, "%.*sUpdateLayoutConfig($c4ShapeInRow=\"%u\")\n", STR_ARG(text),
                       prop_range_u32(p, 1, 5));
    prop_note(p, "%.*s", STR_ARG(text));
    mm_misc_check(p, text, labels, count);
}

// A diagram of one of the five kinds, changed at random: drawn or refused, never a crash, and
// what is drawn lies inside its picture.
PROP(mermaid_misc_prop_a_damaged_diagram_is_drawn_inside_or_refused, 400) {
    Arena *arena = prop_arena(p);
    static const char *const k_sources[] = {
        "kanban\n  Todo\n    a[Write]@{ ticket: T-1, assigned: 'ann', priority: 'High' }\n  Done\n "
        "   b[Read]\n",
        "mindmap\n  root((Root))\n    A[Square]\n      B))Bang((\n    C)Cloud(\n    D{{Hex}}\n",
        "block-beta\n  columns 3\n  a[\"A\"] b:2\n  block:g:2\n    c d\n  end\n  "
        "e<[\"go\"]>(right)\n  a --> c\n",
        "architecture-beta\n  group g(cloud)[G]\n  service a(server)[A] in g\n  service "
        "b(disk)[B]\n  a:R --> L:b\n  b:B -[x]- T:a\n",
        "C4Context\n  Boundary(b, \"B\") {\n    Person(p, \"P\", \"d\")\n    SystemDb(s, \"S\")\n  "
        "}\n  Rel(p, s, \"uses\", \"HTTP\")\n",
    };
    Str source = prop_one_of(p, k_sources, ARRAY_LEN(k_sources));
    u32 edits = 0;
    while (prop_more(p, &edits, 3, 8)) {
        u32 at = prop_u32(p, (u32)source.len);
        Str piece = prop_from(p, S("[](){}<>:-\"' \n9xLRTB$=@,|/\\"), 3);
        u32 cut = prop_u32(p, MIN(3u, (u32)source.len - at));
        source = str_fmt(arena, "%.*s%.*s%.*s", (int)at, source.ptr, STR_ARG(piece),
                         (int)(source.len - at - cut), source.ptr + at + cut);
    }
    prop_note(p, "%.*s", STR_ARG(source));
    MermaidScene s;
    if (!mermaid_draw(arena, source, (MermaidMetrics){8, 16, 24}, &s)) return;
    for (u32 k = 0; k < s.item_count; k++) {
        const MermaidItem *it = &s.items[k];
        PROP_CHECK(isfinite(it->x) && isfinite(it->y));
        for (u32 q = 0; q < it->count; q++) {
            MermaidPoint pt = s.points[it->first + q];
            f32 slack = it->stroke_w + 0.5f;
            PROP_CHECK(pt.x >= -slack && pt.y >= -slack && pt.x <= s.width + slack &&
                       pt.y <= s.height + slack);
        }
    }
}

// --- Mermaid class, state, entity-relationship and requirement diagrams ------------------------

// Every item of a scene inside its picture, with no coordinate that is not a number.
static bool graphs_inside(const MermaidScene *s) {
    f32 e = 1.5f;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (!isfinite(it->x) || !isfinite(it->y) || !isfinite(it->w) || !isfinite(it->h))
            return false;
        if (it->kind == MERMAID_ITEM_RECT) {
            if (it->x < -e || it->y < -e || it->x + it->w > s->width + e ||
                it->y + it->h > s->height + e)
                return false;
        } else if (it->kind == MERMAID_ITEM_TEXT) {
            f32 x = it->align == MERMAID_CENTER  ? it->x - it->w * 0.5f
                    : it->align == MERMAID_RIGHT ? it->x - it->w
                                                 : it->x;
            if (x < -e || it->y < -e || x + it->w > s->width + e || it->y + it->h > s->height + e)
                return false;
        } else {
            for (u32 k = 0; k < it->count; k++) {
                MermaidPoint q = s->points[it->first + k];
                if (!isfinite(q.x) || !isfinite(q.y) || q.x < -e || q.y < -e ||
                    q.x > s->width + e || q.y > s->height + e)
                    return false;
            }
        }
    }
    return true;
}

static bool graphs_has_text(const MermaidScene *s, Str text) {
    for (u32 i = 0; i < s->item_count; i++)
        if (s->items[i].kind == MERMAID_ITEM_TEXT && str_eq(s->items[i].text, text)) return true;
    return false;
}

static const char *const k_graphs_ways[] = {"TB", "LR", "BT", "RL"};

// Classes with members, related by any kind of relation, some in namespaces, are drawn inside
// their picture with every class's name.
PROP(mermaid_class_prop_generated_diagrams_are_drawn_with_every_class, 150) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    static const char *const k_arrows[] = {"<|--", "*--", "o--",    "-->",  "--",   "..>",
                                           "..|>", "..",  "<|--|>", "*--o", "()--", "<-->"};
    static const char *const k_members[] = {"+int age", "-List~int~ items",  "#run()$",
                                            "+draw()*", "get(int i) String", "~pack()"};
    u32 classes = prop_range_u32(p, 1, 14);
    Str text = str_fmt(a, "classDiagram\ndirection %s\n", k_graphs_ways[prop_u32(p, 3)]);
    u32 ns = prop_u32(p, 2), count = 0;
    for (u32 n = 0; n < ns; n++) {
        text = str_fmt(a, "%.*snamespace N%u {\n", STR_ARG(text), n);
        u32 from = prop_u32(p, classes - 1);
        text = str_fmt(a, "%.*sclass C%u\n}\n", STR_ARG(text), from);
    }
    for (u32 i = 0; i < classes; i++) {
        text = str_fmt(a, "%.*sclass C%u {\n", STR_ARG(text), i);
        u32 members = 0;
        while (prop_more(p, &members, 2, 5))
            text = str_fmt(a, "%.*s  %s\n", STR_ARG(text),
                           k_members[prop_u32(p, ARRAY_LEN(k_members) - 1)]);
        text = str_fmt(a, "%.*s}\n", STR_ARG(text));
    }
    while (prop_more(p, &count, 6, 30)) {
        u32 x = prop_u32(p, classes - 1), y = prop_u32(p, classes - 1);
        bool card = prop_bool(p), label = prop_bool(p);
        text = str_fmt(a, "%.*sC%u %s%s %s%sC%u%s\n", STR_ARG(text), x, card ? "\"1\" " : "",
                       k_arrows[prop_u32(p, ARRAY_LEN(k_arrows) - 1)], card ? "\"*\" " : "", "", y,
                       label ? " : uses" : "");
    }
    if (prop_bool(p)) text = str_fmt(a, "%.*snote for C0 \"a note\"\n", STR_ARG(text));
    prop_note(p, "%.*s", STR_ARG(text));
    MermaidScene s;
    PROP_CHECK(mermaid_draw(a, text, (MermaidMetrics){8, 16, 24}, &s));
    if (!prop_failed(p)) {
        PROP_CHECK(graphs_inside(&s));
        for (u32 i = 0; i < classes; i++) PROP_CHECK(graphs_has_text(&s, str_fmt(a, "C%u", i)));
    }
    scratch_end(scratch);
}

// States in nested composite states, with regions, notes, forks and choices, are drawn inside
// their picture with every state's name.
PROP(mermaid_state_prop_generated_diagrams_are_drawn_with_every_state, 150) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str text = str_fmt(a, "stateDiagram-v2\ndirection %s\n", k_graphs_ways[prop_u32(p, 3)]);
    u32 depth = 0, steps = 0, states = 0, regions[12] = {0};
    while (prop_more(p, &steps, 12, 50)) {
        u32 op = prop_u32(p, 7);
        if (op == 0 && depth < 4) {
            text = str_fmt(a, "%.*sstate S%u {\n", STR_ARG(text), states++);
            regions[++depth] = 0;
        } else if (op == 1 && depth) {
            text = str_fmt(a, "%.*s}\n", STR_ARG(text));
            depth--;
        } else if (op == 2 && depth && regions[depth] < 2) {
            text = str_fmt(a, "%.*s--\n", STR_ARG(text));
            regions[depth]++;
        } else if (op == 3 && states) {
            text = str_fmt(a, "%.*snote %s of S%u : a note\n", STR_ARG(text),
                           prop_bool(p) ? "left" : "right", prop_u32(p, states - 1));
        } else if (op == 4) {
            static const char *const k_kinds[] = {"<<fork>>", "<<join>>", "<<choice>>"};
            text = str_fmt(a, "%.*sstate K%u %s\n", STR_ARG(text), steps, k_kinds[prop_u32(p, 2)]);
            text = str_fmt(a, "%.*sS%u --> K%u\n", STR_ARG(text), states++, steps);
        } else {
            bool start = prop_chance(p, 20), end = prop_chance(p, 20);
            u32 x = states ? prop_u32(p, states) : 0, y = states ? prop_u32(p, states) : 0;
            if (!start) states = MAX(states, x + 1);
            if (!end) states = MAX(states, y + 1);
            Str from = start ? S("[*]") : str_fmt(a, "S%u", x);
            Str to = end ? S("[*]") : str_fmt(a, "S%u", y);
            text = str_fmt(a, "%.*s%.*s --> %.*s%s\n", STR_ARG(text), STR_ARG(from), STR_ARG(to),
                           prop_bool(p) ? " : go" : "");
        }
    }
    while (depth--) text = str_fmt(a, "%.*s}\n", STR_ARG(text));
    if (!states) text = str_fmt(a, "%.*sS0\n", STR_ARG(text)), states = 1;
    prop_note(p, "%.*s", STR_ARG(text));
    MermaidScene s;
    PROP_CHECK(mermaid_draw(a, text, (MermaidMetrics){8, 16, 24}, &s));
    if (!prop_failed(p)) {
        PROP_CHECK(graphs_inside(&s));
        for (u32 i = 0; i < states; i++) PROP_CHECK(graphs_has_text(&s, str_fmt(a, "S%u", i)));
    }
    scratch_end(scratch);
}

// Entities with attributes, related with any pair of cardinalities, are drawn inside their
// picture with every entity's name and every attribute's name.
PROP(mermaid_er_prop_generated_diagrams_are_drawn_with_every_entity, 150) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    static const char *const k_left[] = {"||", "|o", "}o", "}|", "one or more", "zero or one"};
    static const char *const k_right[] = {"||", "o|", "o{", "|{", "1+", "only one"};
    static const char *const k_lines[] = {"--", "..", " to ", " optionally to "};
    u32 entities = prop_range_u32(p, 1, 12), attrs = 0, count = 0;
    Str text = str_fmt(a, "erDiagram\ndirection %s\n", k_graphs_ways[prop_u32(p, 3)]);
    for (u32 i = 0; i < entities; i++) {
        text = str_fmt(a, "%.*sE%u {\n", STR_ARG(text), i);
        u32 n = 0;
        while (prop_more(p, &n, 2, 5))
            text = str_fmt(a, "%.*s  string a%u%s%s\n", STR_ARG(text), attrs++,
                           prop_bool(p) ? " PK, FK" : "", prop_bool(p) ? " \"why\"" : "");
        text = str_fmt(a, "%.*s}\n", STR_ARG(text));
    }
    while (prop_more(p, &count, 6, 30)) {
        u32 x = prop_u32(p, entities - 1), y = prop_u32(p, entities - 1);
        text = str_fmt(a, "%.*sE%u %s%s%s E%u : rel\n", STR_ARG(text), x,
                       k_left[prop_u32(p, ARRAY_LEN(k_left) - 1)],
                       k_lines[prop_u32(p, ARRAY_LEN(k_lines) - 1)],
                       k_right[prop_u32(p, ARRAY_LEN(k_right) - 1)], y);
    }
    prop_note(p, "%.*s", STR_ARG(text));
    MermaidScene s;
    PROP_CHECK(mermaid_draw(a, text, (MermaidMetrics){8, 16, 24}, &s));
    if (!prop_failed(p)) {
        PROP_CHECK(graphs_inside(&s));
        for (u32 i = 0; i < entities; i++) PROP_CHECK(graphs_has_text(&s, str_fmt(a, "E%u", i)));
        for (u32 i = 0; i < attrs; i++) PROP_CHECK(graphs_has_text(&s, str_fmt(a, "a%u", i)));
    }
    scratch_end(scratch);
}

// Requirements and elements related by any kind of relation, either way round, are drawn
// inside their picture with every name and every relation's kind.
PROP(mermaid_requirement_prop_generated_diagrams_are_drawn_with_every_box, 150) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    static const char *const k_kinds[] = {"requirement",          "functionalRequirement",
                                          "interfaceRequirement", "performanceRequirement",
                                          "physicalRequirement",  "designConstraint"};
    static const char *const k_rels[] = {"contains", "copies",  "derives", "satisfies",
                                         "verifies", "refines", "traces"};
    u32 boxes = prop_range_u32(p, 1, 12), count = 0;
    Str text = str_fmt(a, "requirementDiagram\ndirection %s\n", k_graphs_ways[prop_u32(p, 3)]);
    for (u32 i = 0; i < boxes; i++) {
        if (prop_bool(p))
            text = str_fmt(a, "%.*selement R%u {\ntype: thing\n}\n", STR_ARG(text), i);
        else
            text = str_fmt(a, "%.*s%s R%u {\nid: %u\ntext: words and more words to wrap, %u\n}\n",
                           STR_ARG(text), k_kinds[prop_u32(p, ARRAY_LEN(k_kinds) - 1)], i, i,
                           prop_u32(p, 1000000));
    }
    u32 used = 0;
    while (prop_more(p, &count, 6, 30)) {
        u32 x = prop_u32(p, boxes - 1), y = prop_u32(p, boxes - 1), kind = prop_u32(p, 6);
        used |= 1u << kind;
        if (prop_bool(p))
            text = str_fmt(a, "%.*sR%u - %s -> R%u\n", STR_ARG(text), x, k_rels[kind], y);
        else
            text = str_fmt(a, "%.*sR%u <- %s - R%u\n", STR_ARG(text), y, k_rels[kind], x);
    }
    prop_note(p, "%.*s", STR_ARG(text));
    MermaidScene s;
    PROP_CHECK(mermaid_draw(a, text, (MermaidMetrics){8, 16, 24}, &s));
    if (!prop_failed(p)) {
        PROP_CHECK(graphs_inside(&s));
        for (u32 i = 0; i < boxes; i++) PROP_CHECK(graphs_has_text(&s, str_fmt(a, "R%u", i)));
        for (u32 k = 0; k < 7; k++)
            if (used & (1u << k)) PROP_CHECK(graphs_has_text(&s, str_fmt(a, "<<%s>>", k_rels[k])));
    }
    scratch_end(scratch);
}

// Whatever follows the first line of a class, state, entity-relationship or requirement
// diagram, it is drawn inside its picture or refused, and nothing breaks.
PROP(mermaid_graphs_prop_any_text_is_drawn_inside_or_refused, 400) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    static const char *const k_heads[] = {"classDiagram\n", "stateDiagram-v2\n", "erDiagram\n",
                                          "requirementDiagram\n"};
    static const char *const k_pieces[] = {"A",
                                           "B",
                                           " ",
                                           "\n",
                                           "{",
                                           "}",
                                           "--",
                                           "-->",
                                           "..",
                                           "<|",
                                           "|>",
                                           "*",
                                           "o",
                                           ":",
                                           "\"",
                                           "[*]",
                                           "state ",
                                           "class ",
                                           "note ",
                                           "right of ",
                                           "end note",
                                           "<<fork>>",
                                           "||",
                                           "o{",
                                           "}|",
                                           "PK",
                                           "string ",
                                           "requirement ",
                                           "element ",
                                           "- satisfies ->",
                                           "id: 1",
                                           ":::c",
                                           "~T~",
                                           "namespace ",
                                           "direction LR",
                                           "--\n",
                                           "(",
                                           ")",
                                           "$",
                                           "`",
                                           "["};
    Str text = str_from_cstr(k_heads[prop_u32(p, ARRAY_LEN(k_heads) - 1)]);
    u32 count = 0;
    while (prop_more(p, &count, 20, 120))
        text = str_concat(a, text, prop_one_of(p, k_pieces, ARRAY_LEN(k_pieces)));
    prop_note(p, "%.*s", STR_ARG(text));
    MermaidScene s;
    if (mermaid_draw(a, text, (MermaidMetrics){8, 16, 24}, &s)) {
        prop_label(p, "drawn");
        PROP_CHECK(graphs_inside(&s));
        PROP_CHECK(s.width > 0 && s.height > 0);
    }
    scratch_end(scratch);
}

// A chart drawn: every label named is one of its texts, every number is finite and every item
// lies inside the picture.
static void mm_chart_check(Prop *p, Str text, const Str *labels, u32 count) {
    MermaidScene s;
    bool drawn = mermaid_draw(prop_arena(p), text, (MermaidMetrics){8, 16, 24}, &s);
    PROP_CHECK(drawn);
    if (!drawn) return;
    for (u32 i = 0; i < count; i++) {
        bool found = false;
        for (u32 k = 0; k < s.item_count && !found; k++)
            found = s.items[k].kind == MERMAID_ITEM_TEXT && str_eq(s.items[k].text, labels[i]);
        if (!found) prop_note(p, "label \"%.*s\" not drawn", STR_ARG(labels[i]));
        PROP_CHECK(found);
    }
    const f32 e = 0.5f;
    PROP_CHECK(isfinite(s.width) && isfinite(s.height) && s.width > 0 && s.height > 0);
    for (u32 k = 0; k < s.item_count; k++) {
        const MermaidItem *it = &s.items[k];
        PROP_CHECK(isfinite(it->x) && isfinite(it->y) && isfinite(it->w) && isfinite(it->h));
        if (it->kind == MERMAID_ITEM_RECT)
            PROP_CHECK(it->x >= -e && it->y >= -e && it->x + it->w <= s.width + e &&
                       it->y + it->h <= s.height + e);
        if (it->kind == MERMAID_ITEM_TEXT) {
            f32 left = it->align == MERMAID_CENTER  ? it->x - it->w * 0.5f
                       : it->align == MERMAID_RIGHT ? it->x - it->w
                                                    : it->x;
            PROP_CHECK(left >= -e && it->y >= -e && left + it->w <= s.width + e &&
                       it->y + it->h <= s.height + e);
        }
        for (u32 q = 0; q < it->count; q++) {
            MermaidPoint pt = s.points[it->first + q];
            f32 slack = it->stroke_w + e;
            PROP_CHECK(isfinite(pt.x) && isfinite(pt.y) && pt.x >= -slack && pt.y >= -slack &&
                       pt.x <= s.width + slack && pt.y <= s.height + slack);
        }
    }
}

PROP(mermaid_pie_prop_every_slice_is_in_the_legend, 200) {
    Arena *arena = prop_arena(p);
    bool data = prop_chance(p, 30);
    Str text = str_fmt(arena, "pie%s\n", data ? " showData" : "");
    if (prop_chance(p, 40)) text = str_fmt(arena, "%.*s  title Slices\n", STR_ARG(text));
    Str labels[24];
    u32 count = 0;
    while (prop_more(p, &count, 6, 24)) {
        u32 value = prop_u32(p, 1000);
        bool fraction = prop_chance(p, 30);
        Str label = str_fmt(arena, "slice %u", count - 1);
        text = str_fmt(arena, "%.*s  \"%.*s\" : %u%s\n", STR_ARG(text), STR_ARG(label), value,
                       fraction ? ".25" : "");
        labels[count - 1] =
            data ? str_fmt(arena, "%.*s [%u%s]", STR_ARG(label), value, fraction ? ".25" : "")
                 : label;
    }
    if (!prop_assume(p, count > 0)) return;
    prop_note(p, "%.*s", STR_ARG(text));
    mm_chart_check(p, text, labels, count);
}

PROP(mermaid_gantt_prop_every_task_and_section_is_drawn, 200) {
    Arena *arena = prop_arena(p);
    static const char *const k_tags[] = {"",       "done, ",       "active, ",
                                         "crit, ", "crit, done, ", "milestone, "};
    static const char *const k_units[] = {"d", "h", "w"};
    Str text = S("gantt\n  dateFormat YYYY-MM-DD\n");
    if (prop_chance(p, 30)) text = str_fmt(arena, "%.*s  excludes weekends\n", STR_ARG(text));
    if (prop_chance(p, 20)) text = str_fmt(arena, "%.*s  axisFormat %%d/%%m\n", STR_ARG(text));
    Str labels[40];
    u32 count = 0, tasks = 0, sections = 0;
    while (prop_more(p, &tasks, 8, 24)) {
        u32 i = tasks - 1;
        if (prop_chance(p, 25)) {
            labels[count++] = str_fmt(arena, "Part %u", sections);
            text = str_fmt(arena, "%.*s  section Part %u\n", STR_ARG(text), sections++);
        }
        Str start = i && prop_chance(p, 50)
                        ? str_fmt(arena, "after t%u", prop_u32(p, i - 1))
                        : str_fmt(arena, "2024-0%u-%02u", prop_range_u32(p, 1, 3),
                                  prop_range_u32(p, 1, 28));
        Str end = prop_chance(p, 70) ? str_fmt(arena, "%u%s", prop_range_u32(p, 1, 9),
                                               prop_one_of(p, k_units, ARRAY_LEN(k_units)).ptr)
                                     : S("2024-04-15");
        labels[count++] = str_fmt(arena, "Task %u", i);
        text =
            str_fmt(arena, "%.*s  Task %u : %st%u, %.*s, %.*s\n", STR_ARG(text), i,
                    prop_one_of(p, k_tags, ARRAY_LEN(k_tags)).ptr, i, STR_ARG(start), STR_ARG(end));
    }
    if (!prop_assume(p, tasks > 0)) return;
    prop_note(p, "%.*s", STR_ARG(text));
    mm_chart_check(p, text, labels, count);
}

PROP(mermaid_xychart_prop_every_series_is_drawn_inside, 200) {
    Arena *arena = prop_arena(p);
    bool horizontal = prop_chance(p, 30);
    u32 columns = prop_range_u32(p, 1, 12);
    Str text = str_fmt(arena, "xychart-beta%s\n  title \"Sales\"\n  x-axis [",
                       horizontal ? " horizontal" : "");
    for (u32 i = 0; i < columns; i++)
        text = str_fmt(arena, "%.*s%sc%u", STR_ARG(text), i ? ", " : "", i);
    text = str_fmt(arena, "%.*s]\n", STR_ARG(text));
    if (prop_chance(p, 40))
        text = str_fmt(arena, "%.*s  y-axis \"Money\" %d --> %d\n", STR_ARG(text),
                       -(int)prop_u32(p, 50), (int)prop_range_u32(p, 1, 500));
    Str labels[12];
    u32 count = 0, series = 0;
    labels[count++] = S("Sales");
    while (!series || prop_more(p, &series, 2, 8)) {
        if (!series) series = 1;
        bool named = prop_chance(p, 50);
        Str name = str_fmt(arena, "S%u", series - 1);
        if (named) labels[count++] = name;
        text =
            str_fmt(arena, "%.*s  %s %s%.*s%s[", STR_ARG(text), prop_chance(p, 50) ? "bar" : "line",
                    named ? "\"" : "", named ? (int)name.len : 0, name.ptr, named ? "\" " : "");
        u32 values = prop_range_u32(p, 1, columns + 2);
        for (u32 i = 0; i < values; i++)
            text = str_fmt(arena, "%.*s%s%d.5", STR_ARG(text), i ? ", " : "",
                           (int)prop_u32(p, 2000) - 1000);
        text = str_fmt(arena, "%.*s]\n", STR_ARG(text));
    }
    prop_note(p, "%.*s", STR_ARG(text));
    mm_chart_check(p, text, labels, count);
}

PROP(mermaid_quadrant_prop_every_point_is_drawn_inside, 200) {
    Arena *arena = prop_arena(p);
    static const char *const k_styles[] = {"", " radius: 12", " color: #ff3300",
                                           " stroke-color: #00f, stroke-width: 3px", ":::hot"};
    Str text = S("quadrantChart\n  title Reach\n  x-axis Low --> High\n  y-axis Bottom\n"
                 "  quadrant-1 One\n  classDef hot color: #f00, radius: 8\n");
    Str labels[40] = {S("Reach"), S("Low"), S("High"), S("Bottom"), S("One")};
    u32 count = 5, points = 0;
    while (prop_more(p, &points, 10, 30)) {
        labels[count] = str_fmt(arena, "P%u", points - 1);
        u32 style = prop_pick(p, ARRAY_LEN(k_styles));
        bool cls = style == ARRAY_LEN(k_styles) - 1;
        u32 x = prop_u32(p, 99);
        Str y = prop_chance(p, 10) ? S("1") : str_fmt(arena, "0.%u", prop_u32(p, 99));
        text =
            str_fmt(arena, "%.*s  %.*s%s: [0.%u, %.*s]%s\n", STR_ARG(text), STR_ARG(labels[count]),
                    cls ? k_styles[style] : "", x, STR_ARG(y), cls ? "" : k_styles[style]);
        count++;
    }
    prop_note(p, "%.*s", STR_ARG(text));
    mm_chart_check(p, text, labels, count);
}

PROP(mermaid_sankey_prop_every_node_is_drawn_inside, 200) {
    Arena *arena = prop_arena(p);
    // Links only go from a lower node to a higher one, so there is never a cycle.
    u32 nodes = prop_range_u32(p, 2, 12);
    Str text = S("sankey-beta\n");
    bool used[12] = {0};
    u32 links = 0;
    while (prop_more(p, &links, 6, 20)) {
        u32 from = prop_u32(p, nodes - 2);
        u32 to = prop_range_u32(p, from + 1, nodes - 1);
        used[from] = used[to] = true;
        text = str_fmt(arena, "%.*sNode %u,Node %u,%u.%u\n", STR_ARG(text), from, to,
                       prop_range_u32(p, 1, 500), prop_u32(p, 9));
    }
    if (!prop_assume(p, links > 0)) return;
    Str labels[12];
    u32 count = 0;
    for (u32 i = 0; i < nodes; i++)
        if (used[i]) labels[count++] = str_fmt(arena, "Node %u", i);
    prop_note(p, "%.*s", STR_ARG(text));
    mm_chart_check(p, text, labels, count);
}

PROP(mermaid_radar_prop_every_axis_and_curve_is_drawn_inside, 200) {
    Arena *arena = prop_arena(p);
    u32 axes = prop_range_u32(p, 1, 10);
    Str text = S("radar-beta\n  axis ");
    Str labels[24];
    u32 count = 0;
    for (u32 i = 0; i < axes; i++) {
        labels[count++] = str_fmt(arena, "Axis %u", i);
        text = str_fmt(arena, "%.*s%sa%u[\"Axis %u\"]", STR_ARG(text), i ? ", " : "", i, i);
    }
    text = str_fmt(arena, "%.*s\n", STR_ARG(text));
    u32 curves = 0;
    while (prop_more(p, &curves, 3, 8)) {
        labels[count++] = str_fmt(arena, "Curve %u", curves - 1);
        bool named = prop_chance(p, 50);
        text =
            str_fmt(arena, "%.*s  curve c%u[\"Curve %u\"]{", STR_ARG(text), curves - 1, curves - 1);
        for (u32 i = 0; i < axes; i++)
            text = named
                       ? str_fmt(arena, "%.*s%sa%u: %u", STR_ARG(text), i ? ", " : "", i,
                                 prop_u32(p, 100))
                       : str_fmt(arena, "%.*s%s%u", STR_ARG(text), i ? ", " : "", prop_u32(p, 100));
        text = str_fmt(arena, "%.*s}\n", STR_ARG(text));
    }
    if (prop_chance(p, 30)) text = str_fmt(arena, "%.*s  graticule polygon\n", STR_ARG(text));
    if (prop_chance(p, 30))
        text =
            str_fmt(arena, "%.*s  ticks %u\n  max 120\n", STR_ARG(text), prop_range_u32(p, 1, 8));
    prop_note(p, "%.*s", STR_ARG(text));
    mm_chart_check(p, text, labels, count);
}

PROP(mermaid_treemap_prop_every_box_is_drawn_inside, 200) {
    Arena *arena = prop_arena(p);
    Str text = S("treemap-beta\n");
    u32 nodes = 0, depth = 0;
    bool leaf_last = true;
    while (prop_more(p, &nodes, 12, 40)) {
        // A section is followed by something one level under it; a leaf is not.
        u32 most = leaf_last ? depth : depth + 1;
        depth = leaf_last ? prop_u32(p, most) : most;
        leaf_last = depth >= 3 || prop_chance(p, 60);
        if (leaf_last)
            text = str_fmt(arena, "%.*s%*s\"L%u\": %u\n", STR_ARG(text), (int)(2 + 2 * depth), "",
                           nodes - 1, prop_range_u32(p, 1, 1000));
        else
            text = str_fmt(arena, "%.*s%*s\"S%u\"\n", STR_ARG(text), (int)(2 + 2 * depth), "",
                           nodes - 1);
    }
    if (!leaf_last || !nodes)
        text = str_fmt(arena, "%.*s%*s\"Last\": 7\n", STR_ARG(text), (int)(4 + 2 * depth), "");
    prop_note(p, "%.*s", STR_ARG(text));
    // Names are cut to fit their boxes, so only the geometry is checked.
    mm_chart_check(p, text, NULL, 0);
}

PROP(mermaid_packet_prop_every_field_is_drawn_inside, 200) {
    Arena *arena = prop_arena(p);
    Str text = S("packet-beta\n");
    if (prop_chance(p, 40)) text = str_fmt(arena, "%.*s  title Header\n", STR_ARG(text));
    Str labels[24];
    u32 count = 0, bit = 0;
    while (prop_more(p, &count, 8, 24)) {
        u32 width = prop_chance(p, 20) ? prop_range_u32(p, 33, 70) : prop_range_u32(p, 2, 16);
        labels[count - 1] = str_fmt(arena, "f%u", count - 1);
        if (prop_chance(p, 30))
            text = str_fmt(arena, "%.*s  +%u: \"f%u\"\n", STR_ARG(text), width, count - 1);
        else
            text = str_fmt(arena, "%.*s  %u-%u: \"f%u\"\n", STR_ARG(text), bit, bit + width - 1,
                           count - 1);
        bit += width;
    }
    if (!prop_assume(p, count > 0)) return;
    prop_note(p, "%.*s", STR_ARG(text));
    mm_chart_check(p, text, labels, count);
}

// One of the eight charts, changed at random: drawn or refused, never a crash, and what is
// drawn lies inside its picture.
PROP(mermaid_charts_prop_a_damaged_chart_is_drawn_inside_or_refused, 600) {
    Arena *arena = prop_arena(p);
    static const char *const k_sources[] = {
        "pie showData\n  title Pets\n  \"Dogs\" : 386\n  \"Cats\" : 85.5\n  \"Rats\" : 15\n",
        "gantt\n  dateFormat YYYY-MM-DD\n  excludes weekends\n  section A\n  One :a1, 2024-01-01, "
        "30d\n  Two :after a1, 20d\n  section B\n  Three :crit, 2024-01-12, 12d\n  M :milestone, "
        "2024-02-01, 0d\n",
        "xychart-beta\n  title \"Sales\"\n  x-axis [jan, feb, mar]\n  y-axis \"R\" 4000 --> "
        "11000\n  bar [5000, 6000, 7500]\n  line \"L\" [5000, 6000, 7500]\n",
        "quadrantChart\n  title Reach\n  x-axis Low --> High\n  y-axis Low --> High\n  "
        "quadrant-1 Expand\n  A: [0.3, 0.6] radius: 9\n  B:::c: [0.45, 0.23]\n  classDef c "
        "color: #f00\n",
        "sankey-beta\nA,B,10\nA,C,5.5\n\"B, x\",D,3\nC,D,4\n",
        "radar-beta\n  axis a[\"A\"], b[\"B\"], c[\"C\"]\n  curve x[\"X\"]{1, 2, 3}\n  curve "
        "y{a: 3, b: 2, c: 1}\n  max 5\n",
        "treemap-beta\n  \"Root\"\n    \"A\": 10\n    \"B\"\n      \"C\": 5\n      \"D\": 1,000\n",
        "packet-beta\n  title UDP\n  0-15: \"Source\"\n  16-31: \"Dest\"\n  +16: \"Length\"\n  "
        "+16: \"Sum\"\n  64-95: \"Data\"\n",
    };
    Str source = prop_one_of(p, k_sources, ARRAY_LEN(k_sources));
    u32 edits = 0;
    while (prop_more(p, &edits, 3, 8)) {
        u32 at = prop_u32(p, (u32)source.len);
        Str piece = prop_from(p, S("[](){}:,-+\"' \n90.5x#%>|"), 3);
        u32 cut = prop_u32(p, MIN(3u, (u32)source.len - at));
        source = str_fmt(arena, "%.*s%.*s%.*s", (int)at, source.ptr, STR_ARG(piece),
                         (int)(source.len - at - cut), source.ptr + at + cut);
    }
    prop_note(p, "%.*s", STR_ARG(source));
    MermaidScene s;
    bool drawn = mermaid_draw(arena, source, (MermaidMetrics){8, 16, 24}, &s);
    prop_label(p, drawn ? "drawn" : "refused");
    if (drawn) mm_chart_check(p, source, NULL, 0);
}

// A scene that mermaid_draw made lies within (0, 0) and its size, with no coordinate that is
// not a number.
static bool seqmm_inside(const MermaidScene *s) {
    const f32 slack = 0.5f;
    if (!(s->width >= 0) || !(s->height >= 0)) return false;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        f32 x0 = it->x, x1 = it->x + it->w, y0 = it->y, y1 = it->y + it->h;
        if (it->kind == MERMAID_ITEM_TEXT && it->align == MERMAID_CENTER)
            x0 -= it->w * 0.5f, x1 -= it->w * 0.5f;
        if (it->kind == MERMAID_ITEM_TEXT && it->align == MERMAID_RIGHT) x0 -= it->w, x1 -= it->w;
        if (it->kind == MERMAID_ITEM_RECT || it->kind == MERMAID_ITEM_TEXT) {
            if (!(x0 >= -slack && y0 >= -slack && x1 <= s->width + slack &&
                  y1 <= s->height + slack))
                return false;
            continue;
        }
        for (u32 k = 0; k < it->count; k++) {
            MermaidPoint q = s->points[it->first + k];
            if (!(q.x >= -slack && q.y >= -slack && q.x <= s->width + slack &&
                  q.y <= s->height + slack))
                return false;
        }
    }
    return true;
}

static bool seqmm_has_text(const MermaidScene *s, Str text) {
    for (u32 i = 0; i < s->item_count; i++)
        if (s->items[i].kind == MERMAID_ITEM_TEXT && str_eq(s->items[i].text, text)) return true;
    return false;
}
// A sequence diagram of participants, messages of every arrow, notes, activations that are
// closed again, blocks nested in one another, numbers: drawn, inside its picture, every
// message's label shown.
PROP(mermaid_sequence_prop_every_generated_diagram_is_drawn_inside_its_picture, 200) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *arena = scratch.arena;
    static const char *const k_arrows[] = {"->",     "-->", "->>", "-->>", "<<->>",
                                           "<<-->>", "-x",  "--x", "-)",   "--)"};
    static const char *const k_blocks[] = {"loop", "alt", "opt", "par", "critical", "break"};
    static const char *const k_parts[] = {"", "else", "", "and", "option", ""};
    static const char *const k_sides[] = {"left of", "right of", "over"};
    u32 actors = prop_range_u32(p, 1, 6);
    Str text = S("sequenceDiagram\n");
    if (prop_bool(p)) text = str_fmt(arena, "%.*sautonumber\n", STR_ARG(text));
    for (u32 i = 0; i < actors; i++)
        if (prop_bool(p))
            text = str_fmt(arena, "%.*s%s P%u as Name %u\n", STR_ARG(text),
                           prop_bool(p) ? "actor" : "participant", i, i);
    u32 open[8], depth = 0, active[6] = {0}, messages = 0, count = 0;
    while (prop_more(p, &count, 10, 40)) {
        u32 what = prop_pick(p, 6), a = prop_pick(p, actors), b = prop_pick(p, actors);
        if (what <= 1) {
            u32 arrow = prop_pick(p, ARRAY_LEN(k_arrows));
            bool on = prop_chance(p, 20), off = !on && active[a] && prop_chance(p, 30);
            text = str_fmt(arena, "%.*sP%u%s%sP%u: message %u\n", STR_ARG(text), a, k_arrows[arrow],
                           on    ? "+"
                           : off ? "-"
                                 : "",
                           b, messages++);
            if (on) active[b]++;
            if (off) active[a]--;
        } else if (what == 2) {
            u32 side = prop_pick(p, 3);
            Str second = side == 2 && a != b ? str_fmt(arena, ",P%u", b) : S("");
            text = str_fmt(arena, "%.*sNote %s P%u%.*s: a note\n", STR_ARG(text), k_sides[side], a,
                           STR_ARG(second));
        } else if (what == 3 && depth < 8) {
            u32 k = prop_pick(p, ARRAY_LEN(k_blocks));
            text = str_fmt(arena, "%.*s%s cond %u\n", STR_ARG(text), k_blocks[k], depth);
            open[depth++] = k;
        } else if (what == 3 && k_parts[open[depth - 1]][0]) {
            text = str_fmt(arena, "%.*s%s other\n", STR_ARG(text), k_parts[open[depth - 1]]);
        } else if (what == 4 && depth) {
            text = str_fmt(arena, "%.*send\n", STR_ARG(text));
            depth--;
        } else if (what == 5) {
            text = str_fmt(arena, "%.*sactivate P%u\n", STR_ARG(text), a);
            active[a]++;
        }
    }
    if (!messages) text = str_fmt(arena, "%.*sP0->>P0: message %u\n", STR_ARG(text), messages++);
    while (depth--) text = str_fmt(arena, "%.*send\n", STR_ARG(text));
    for (u32 i = 0; i < actors; i++)
        while (active[i]--) text = str_fmt(arena, "%.*sdeactivate P%u\n", STR_ARG(text), i);
    prop_note(p, "diagram:\n%.*s", STR_ARG(text));
    MermaidScene s;
    bool drawn = mermaid_draw(arena, text, (MermaidMetrics){8, 16, 24}, &s);
    PROP_CHECK(drawn);
    if (drawn) {
        PROP_CHECK(seqmm_inside(&s));
        for (u32 i = 0; i < messages; i++)
            PROP_CHECK(seqmm_has_text(&s, str_fmt(arena, "message %u", i)));
    }
    scratch_end(scratch);
}

// A journey of sections and tasks with any score and actors: drawn inside its picture, every
// task shown, and a face per task.
PROP(mermaid_journey_prop_every_task_has_its_card_and_face, 200) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *arena = scratch.arena;
    static const char *const k_people[] = {"Me", "Cat", "Dog", "Ann"};
    Str text = S("journey\n");
    if (prop_bool(p)) text = str_fmt(arena, "%.*stitle A day\n", STR_ARG(text));
    u32 tasks = 0, count = 0;
    while (prop_more(p, &count, 6, 30)) {
        if (prop_chance(p, 25)) {
            text = str_fmt(arena, "%.*ssection Part %u\n", STR_ARG(text), count);
            continue;
        }
        Str who = {0};
        for (u32 k = 0; k < 4; k++)
            if (prop_bool(p))
                who = str_fmt(arena, "%.*s%s%s", STR_ARG(who), who.len ? ", " : "", k_people[k]);
        text = str_fmt(arena, "%.*sTask %u: %u: %.*s\n", STR_ARG(text), tasks++,
                       prop_range_u32(p, 1, 5), STR_ARG(who));
    }
    if (!tasks) text = str_fmt(arena, "%.*sTask %u: 3\n", STR_ARG(text), tasks++);
    prop_note(p, "journey:\n%.*s", STR_ARG(text));
    MermaidScene s;
    bool drawn = mermaid_draw(arena, text, (MermaidMetrics){8, 16, 24}, &s);
    PROP_CHECK(drawn);
    if (drawn) {
        PROP_CHECK(seqmm_inside(&s));
        u32 faces = 0;
        for (u32 i = 0; i < s.item_count; i++)
            faces += s.items[i].kind == MERMAID_ITEM_POLYGON &&
                     s.items[i].fill.tone == MERMAID_TONE_NOTE;
        PROP_CHECK_EQ(faces, tasks);
        for (u32 i = 0; i < tasks; i++)
            PROP_CHECK(seqmm_has_text(&s, str_fmt(arena, "Task %u", i)));
    }
    scratch_end(scratch);
}

// A timeline of sections, periods and events, either way: drawn inside its picture, every
// period and event shown.
PROP(mermaid_timeline_prop_every_period_and_event_is_shown, 200) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *arena = scratch.arena;
    Str text = prop_bool(p) ? S("timeline TD\n") : S("timeline\n");
    u32 periods = 0, events = 0, count = 0;
    while (prop_more(p, &count, 8, 30)) {
        u32 what = prop_pick(p, 4);
        if (what == 0) {
            text = str_fmt(arena, "%.*ssection Era %u\n", STR_ARG(text), count);
        } else if (what == 1 && periods) {
            text = str_fmt(arena, "%.*s  : event %u\n", STR_ARG(text), events++);
        } else {
            text = str_fmt(arena, "%.*speriod %u", STR_ARG(text), periods++);
            u32 n = prop_u32(p, 3);
            for (u32 k = 0; k < n; k++)
                text = str_fmt(arena, "%.*s : event %u", STR_ARG(text), events++);
            text = str_fmt(arena, "%.*s\n", STR_ARG(text));
        }
    }
    if (!periods) text = str_fmt(arena, "%.*speriod %u\n", STR_ARG(text), periods++);
    prop_note(p, "timeline:\n%.*s", STR_ARG(text));
    MermaidScene s;
    bool drawn = mermaid_draw(arena, text, (MermaidMetrics){8, 16, 24}, &s);
    PROP_CHECK(drawn);
    if (drawn) {
        PROP_CHECK(seqmm_inside(&s));
        for (u32 i = 0; i < periods; i++)
            PROP_CHECK(seqmm_has_text(&s, str_fmt(arena, "period %u", i)));
        for (u32 i = 0; i < events; i++)
            PROP_CHECK(seqmm_has_text(&s, str_fmt(arena, "event %u", i)));
    }
    scratch_end(scratch);
}

// A git graph of commits, branches, checkouts, merges and cherry-picks that Mermaid accepts,
// in any direction: drawn inside its picture, every commit's id (a cherry-pick's tag) shown.
PROP(mermaid_gitgraph_prop_every_commit_is_shown, 200) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *arena = scratch.arena;
    static const char *const k_heads[] = {"gitGraph\n", "gitGraph LR:\n", "gitGraph TB:\n",
                                          "gitGraph BT:\n"};
    static const char *const k_types[] = {"", " type: REVERSE", " type: HIGHLIGHT", " tag: \"t\""};
    Str text = prop_one_of(p, k_heads, ARRAY_LEN(k_heads));
    enum { BRANCHES = 5, COMMITS = 150 };
    i32 head[BRANCHES] = {-1, -1, -1, -1, -1}, branch_of[COMMITS];
    bool unpickable[COMMITS] = {0}; // merges, and cherry-picks, whose ids are not cN
    u32 branches = 1, current = 0, commits = 0, count = 0;
    while (prop_more(p, &count, 12, 60) && commits < COMMITS) {
        u32 what = prop_pick(p, 5), other = prop_pick(p, branches);
        Str name = other ? str_fmt(arena, "b%u", other) : S("main");
        if (what == 0 || head[current] < 0) {
            text = str_fmt(arena, "%.*scommit id: \"c%u\"%s\n", STR_ARG(text), commits,
                           prop_one_of(p, k_types, ARRAY_LEN(k_types)).ptr);
            branch_of[commits] = (i32)current;
            head[current] = (i32)commits++;
        } else if (what == 1 && branches < BRANCHES) {
            text = str_fmt(arena, "%.*sbranch b%u%s\n", STR_ARG(text), branches,
                           prop_bool(p) ? " order: 2" : "");
            head[branches] = head[current];
            current = branches++;
        } else if (what == 2) {
            text = str_fmt(arena, "%.*scheckout %.*s\n", STR_ARG(text), STR_ARG(name));
            current = other;
        } else if (what == 3 && other != current && head[other] >= 0 &&
                   head[other] != head[current]) {
            text = str_fmt(arena, "%.*smerge %.*s id: \"c%u\"\n", STR_ARG(text), STR_ARG(name),
                           commits);
            branch_of[commits] = (i32)current;
            unpickable[commits] = true;
            head[current] = (i32)commits++;
        } else if (what == 4) {
            u32 source = prop_pick(p, commits);
            if (branch_of[source] == (i32)current || unpickable[source]) continue;
            text = str_fmt(arena, "%.*scherry-pick id: \"c%u\" tag: \"c%u\"\n", STR_ARG(text),
                           source, commits);
            branch_of[commits] = (i32)current;
            unpickable[commits] = true;
            head[current] = (i32)commits++;
        }
    }
    prop_note(p, "git graph:\n%.*s", STR_ARG(text));
    MermaidScene s;
    bool drawn = mermaid_draw(arena, text, (MermaidMetrics){8, 16, 24}, &s);
    PROP_CHECK(drawn);
    if (drawn) {
        PROP_CHECK(seqmm_inside(&s));
        for (u32 i = 0; i < commits; i++) PROP_CHECK(seqmm_has_text(&s, str_fmt(arena, "c%u", i)));
    }
    scratch_end(scratch);
}

// Lines of any text after the word of a sequence diagram, a journey, a timeline or a git
// graph: refused or drawn inside its picture, never a crash.
PROP(mermaid_sequence_prop_any_text_is_refused_or_drawn, 300) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *arena = scratch.arena;
    static const char *const k_heads[] = {"sequenceDiagram\n", "journey\n", "timeline\n",
                                          "gitGraph\n"};
    static const char *const k_statements[] = {"participant A",
                                               "actor B as Bob",
                                               "A->>B: hi",
                                               "B-->>-A: x",
                                               "A->>+B: y",
                                               "loop l",
                                               "alt a",
                                               "else e",
                                               "end",
                                               "Note over A,B: n",
                                               "activate A",
                                               "deactivate A",
                                               "autonumber 3 2",
                                               "rect rgb(1,2,3)",
                                               "box Aqua G",
                                               "create participant C",
                                               "destroy B",
                                               "section S",
                                               "Task: 4: Me",
                                               "2001 : e",
                                               ": more",
                                               "commit",
                                               "branch d",
                                               "checkout d",
                                               "merge main",
                                               "cherry-pick id: \"x\"",
                                               "title T",
                                               ";",
                                               ":",
                                               "@{"};
    Str text = prop_one_of(p, k_heads, ARRAY_LEN(k_heads));
    u32 count = 0;
    while (prop_more(p, &count, 8, 40)) {
        Str line = prop_chance(p, 80) ? prop_one_of(p, k_statements, ARRAY_LEN(k_statements))
                                      : prop_ascii(p, 12);
        text = str_fmt(arena, "%.*s%.*s\n", STR_ARG(text), STR_ARG(line));
    }
    prop_note(p, "text:\n%.*s", STR_ARG(text));
    MermaidScene s;
    if (mermaid_draw(arena, text, (MermaidMetrics){8, 16, 24}, &s)) PROP_CHECK(seqmm_inside(&s));
    scratch_end(scratch);
}

#include "language/python_inspect.h"
#include "language/python_postfix.h"
#include "language/python_refactor.h"

// A tiny interpreter of the straight-line programs below: `vK = vI + vJ`, `vK = N`, a call of
// the extracted function and its returns. False when a name is read before it has a value.
typedef struct PyEnv {
    char names[16][8];
    long values[16];
    u32 count;
} PyEnv;

static bool pyenv_get(const PyEnv *e, Str name, long *v) {
    for (u32 i = 0; i < e->count; i++)
        if (str_eq(str_from_cstr(e->names[i]), name)) {
            *v = e->values[i];
            return true;
        }
    return false;
}

static void pyenv_set(PyEnv *e, Str name, long v) {
    for (u32 i = 0; i < e->count; i++)
        if (str_eq(str_from_cstr(e->names[i]), name)) {
            e->values[i] = v;
            return;
        }
    if (e->count == 16 || name.len >= 8) return;
    memcpy(e->names[e->count], name.ptr, name.len);
    e->names[e->count][name.len] = 0;
    e->values[e->count++] = v;
}

// Splits "a, b" (or "a + b") into names.
static u32 pyenv_split(Str s, const char *sep, Str *out, u32 cap) {
    u32 n = 0;
    Str rest = str_trim(s);
    while (rest.len && n < cap) {
        usize at = str_find(rest, str_from_cstr(sep));
        out[n++] = str_trim(str_sub(rest, 0, at));
        rest = at < rest.len ? str_sub(rest, at + strlen(sep), rest.len) : (Str){0};
    }
    return n;
}

static bool pyenv_value(const PyEnv *e, Str term, long *v) {
    term = str_trim(term);
    if (term.len && term.ptr[0] >= '0' && term.ptr[0] <= '9') {
        long x = 0;
        for (usize i = 0; i < term.len; i++) x = x * 10 + (term.ptr[i] - '0');
        *v = x;
        return true;
    }
    return pyenv_get(e, term, v);
}

static bool pyenv_sum(const PyEnv *e, Str expr, long *v) {
    Str terms[8];
    u32 n = pyenv_split(expr, "+", terms, 8);
    *v = 0;
    for (u32 i = 0; i < n; i++) {
        long x;
        if (!pyenv_value(e, terms[i], &x)) return false;
        *v += x;
    }
    return true;
}

// Runs the function whose lines start at `lines[at]` (after its def), returning its values.
static bool pyenv_run(Str *lines, u32 count, u32 at, PyEnv *env, Str callee_def, long *ret,
                      u32 *nret, u32 depth) {
    for (u32 i = at; i < count; i++) {
        Str line = lines[i];
        if (!str_starts_with(line, S("    "))) return true; // the end of the function
        line = str_trim(line);
        if (str_starts_with(line, S("return "))) {
            Str parts[8];
            u32 n = pyenv_split(str_sub(line, 7, line.len), ",", parts, 8);
            for (u32 k = 0; k < n; k++)
                if (!pyenv_sum(env, parts[k], &ret[k])) return false;
            *nret = n;
            return true;
        }
        usize eq = str_find(line, S(" = "));
        Str target = eq < line.len ? str_sub(line, 0, eq) : S("");
        Str value = eq < line.len ? str_sub(line, eq + 3, line.len) : line;
        usize call = str_find(value, S("g("));
        if (call == 0) {
            if (depth || !callee_def.len) return false;
            // g(args): run g with its parameters bound to the arguments' values.
            Str args[8], params[8];
            u32 na = pyenv_split(str_sub(value, 2, value.len - 1), ",", args, 8);
            usize open = str_find(callee_def, S("(")), close = str_find(callee_def, S(")"));
            u32 np = pyenv_split(str_sub(callee_def, open + 1, close), ",", params, 8);
            if (na != np) return false;
            PyEnv inner = {0};
            for (u32 k = 0; k < na; k++) {
                long x;
                if (!pyenv_get(env, args[k], &x)) return false;
                pyenv_set(&inner, params[k], x);
            }
            u32 def_line = 0;
            for (u32 k = 0; k < count; k++)
                if (str_starts_with(lines[k], S("def g("))) def_line = k;
            long got[8];
            u32 ngot = 0;
            if (!pyenv_run(lines, count, def_line + 1, &inner, S(""), got, &ngot, depth + 1))
                return false;
            Str targets[8];
            u32 nt = target.len ? pyenv_split(target, ",", targets, 8) : 0;
            if (nt != ngot && !(nt == 0)) return false;
            for (u32 k = 0; k < nt; k++) pyenv_set(env, targets[k], got[k]);
            continue;
        }
        long x;
        if (!target.len || !pyenv_sum(env, value, &x)) return false;
        pyenv_set(env, target, x);
    }
    return true;
}

static bool pyenv_result(Arena *a, Str program, long *out) {
    Str lines[64];
    u32 n = 0;
    for (Str rest = program; rest.len && n < 64;) {
        usize eol = str_find_char(rest, '\n');
        lines[n++] = str_sub(rest, 0, eol);
        rest = eol < rest.len ? str_sub(rest, eol + 1, rest.len) : (Str){0};
    }
    Str def = {0};
    for (u32 k = 0; k < n; k++)
        if (str_starts_with(lines[k], S("def g("))) def = lines[k];
    PyEnv env = {0};
    pyenv_set(&env, S("p0"), 3);
    pyenv_set(&env, S("p1"), 5);
    long ret[8];
    u32 nret = 0;
    UNUSED(a);
    if (!pyenv_run(lines, n, 1, &env, def, ret, &nret, 0) || nret != 1) return false;
    *out = ret[0];
    return true;
}

// Extract Method keeps what a function computes: a straight-line program, any run of its
// statements extracted, gives the same result once the new function is called, and no name is
// read there before it has a value.
PROP(pyrefactor_prop_extract_method_keeps_the_result, 300) {
    Arena *a = prop_arena(p);
    static const char *const names[] = {"p0", "p1", "v0", "v1", "v2", "v3"};
    Str text = S("def f(p0, p1):\n");
    u32 count = 0, starts[16], ends[16];
    while (prop_more(p, &count, 6, 12)) {
        Str target = prop_one_of(p, names + 2, 4);
        Str line;
        if (prop_chance(p, 25))
            line = str_fmt(a, "    %.*s = %u\n", STR_ARG(target), prop_pick(p, 9) + 1);
        else {
            Str x = prop_one_of(p, names, ARRAY_LEN(names));
            Str y = prop_one_of(p, names, ARRAY_LEN(names));
            line = str_fmt(a, "    %.*s = %.*s + %.*s\n", STR_ARG(target), STR_ARG(x), STR_ARG(y));
        }
        starts[count - 1] = (u32)text.len + 4;
        text = str_concat(a, text, line);
        ends[count - 1] = (u32)text.len - 1;
    }
    if (!prop_assume(p, count > 0)) return;
    text = str_concat(a, text, S("    return p0 + p1\n"));
    // Every v that is read must have a value: give them all one first.
    Str head = S("def f(p0, p1):\n    v0 = 1\n    v1 = 2\n    v2 = 3\n    v3 = 4\n");
    u32 shift = (u32)(head.len - S("def f(p0, p1):\n").len);
    text = str_concat(a, head, str_sub(text, S("def f(p0, p1):\n").len, text.len));
    // The result reads every variable.
    text = str_concat(a, str_sub(text, 0, text.len - S("    return p0 + p1\n").len),
                      S("    return p0 + p1 + v0 + v1 + v2 + v3\n"));
    u32 first = prop_pick(p, count), last = first + prop_pick(p, count - first);
    u32 s = starts[first] + shift, e = ends[last] + shift;
    prop_note(p, "%.*s[%u, %u)", STR_ARG(text), s, e);
    Replacement *r;
    u32 n;
    Str error;
    PROP_CHECK(py_extract_method(a, text, s, e, S("g"), &r, &n, &error));
    if (prop_failed(p)) return;
    Str out = S("");
    u32 at = 0;
    for (u32 i = 0; i < n; i++) {
        out = str_concat(a, out, str_sub(text, at, r[i].start));
        out = str_concat(a, out, r[i].text);
        at = r[i].end;
    }
    out = str_concat(a, out, str_sub(text, at, text.len));
    prop_note(p, "became\n%.*s", STR_ARG(out));
    long want, got;
    PROP_CHECK(pyenv_result(a, text, &want));
    PROP_CHECK(pyenv_result(a, out, &got));
    PROP_CHECK_EQ(got, want);
}

// A postfix template keeps the expression's text whole, and offers the widest expression that
// ends at the dot.
PROP(postfix_prop_templates_keep_the_expression, 300) {
    Arena *a = prop_arena(p);
    static const char *const atoms[] = {"x", "items", "a.b", "f(1)", "d['k']", "(y + 1)", "3.5"};
    static const char *const ops[] = {" + ", " * ", " - ", " % "};
    Str expr = prop_one_of(p, atoms, ARRAY_LEN(atoms));
    u32 more = 0;
    while (prop_more(p, &more, 2, 4)) {
        Str op = prop_one_of(p, ops, 4), atom = prop_one_of(p, atoms, ARRAY_LEN(atoms));
        expr = str_fmt(a, "%.*s%.*s%.*s", STR_ARG(expr), STR_ARG(op), STR_ARG(atom));
    }
    if (prop_chance(p, 30)) expr = str_fmt(a, "g(%.*s).h", STR_ARG(expr));
    Str text = str_fmt(a, "y = %.*s.par", STR_ARG(expr));
    prop_note(p, "%.*s", STR_ARG(text));
    PyPostfix *out;
    u32 n = py_postfix(a, text, (u32)text.len, &out);
    PROP_CHECK(n > 0);
    bool widest = false;
    for (u32 i = 0; i < n; i++) {
        PROP_CHECK_STR(out[i].key, S("par"));
        PROP_CHECK_STR(str_sub(text, out[i].start, out[i].start + out[i].expression.len),
                       out[i].expression);
        PROP_CHECK(str_find(out[i].body, out[i].expression) < out[i].body.len);
        widest |= str_eq(out[i].expression, expr);
    }
    PROP_CHECK(widest);
}

// Removing the unused imports one fix at a time leaves none, and keeps every import a name is
// read through.
PROP(pyinspect_prop_unused_import_fixes_keep_the_used_ones, 200) {
    Arena *a = prop_arena(p);
    static const char *const mods[] = {"os", "sys", "json", "re", "math"};
    Str text = S("");
    u32 count = 0;
    bool used[5] = {0}, imported[5] = {0};
    while (prop_more(p, &count, 3, 6)) {
        u32 x = prop_pick(p, 5), y = prop_pick(p, 5);
        imported[x] = imported[y] = true;
        if (x == y)
            text = str_fmt(a, "%.*simport %s\n", STR_ARG(text), mods[x]);
        else
            text = str_fmt(a, "%.*sfrom pkg import %s, %s\n", STR_ARG(text), mods[x], mods[y]);
    }
    for (u32 i = 0; i < 5; i++)
        if (imported[i] && prop_bool(p)) {
            used[i] = true;
            text = str_fmt(a, "%.*sprint(%s)\n", STR_ARG(text), mods[i]);
        }
    prop_note(p, "%.*s", STR_ARG(text));
    for (u32 round = 0; round < 20; round++) {
        PyFinding *f;
        u32 n = py_inspect(a, text, 1u << PY_INSPECT_UNUSED_IMPORT, &f);
        if (!n) break;
        PROP_CHECK(f[0].fix_count == 1);
        if (prop_failed(p)) return;
        Str out = S("");
        u32 at = 0;
        for (u32 i = 0; i < f[0].fixes[0].count; i++) {
            Replacement r = f[0].fixes[0].edits[i];
            out = str_concat(a, out, str_sub(text, at, r.start));
            out = str_concat(a, out, r.text);
            at = r.end;
        }
        text = str_concat(a, out, str_sub(text, at, text.len));
    }
    PyFinding *f;
    PROP_CHECK_EQ(py_inspect(a, text, 1u << PY_INSPECT_UNUSED_IMPORT, &f), 0);
    // Every name still read is still imported: nothing is left undefined.
    PROP_CHECK_EQ(py_inspect(a, text, 1u << PY_INSPECT_UNDEFINED_NAME, &f), 0);
    for (u32 i = 0; i < 5; i++)
        if (used[i] && str_find(text, str_fmt(a, "print(%s)", mods[i])) >= text.len)
            PROP_CHECK(false);
    prop_note(p, "left\n%.*s", STR_ARG(text));
}

// --- MCP at an address, OAuth, Gemini -------------------------------------------------------

#include "ai/gemini.h"
#include "ai/mcp_http.h"
#include "net/http_serve.h"
#include "net/oauth.h"

// Any bytes put in a form come back out of it the same.
PROP(net_prop_form_encode_round_trip, 300) {
    Arena *a = prop_arena(p);
    Str value = prop_chance(p, 50) ? prop_utf8(p, 60) : prop_bytes(p, 60);
    Str other = prop_ascii(p, 10);
    Str form = str_fmt(a, "x=%.*s&v=%.*s&y=1", STR_ARG(http_form_encode(a, other)),
                       STR_ARG(http_form_encode(a, value)));
    Str got;
    PROP_CHECK(http_form_value(form, "v", a, &got));
    PROP_CHECK_STR(got, value);
    PROP_CHECK(http_form_value(form, "x", a, &got));
    PROP_CHECK_STR(got, other);
}

// A request written whole is parsed back to what was written, however much follows it.
PROP(net_prop_serve_parse_reads_what_was_written, 300) {
    Arena *a = prop_arena(p);
    static const char *const methods[] = {"GET", "POST", "DELETE"};
    Str method = prop_one_of(p, methods, 3);
    Str path = str_fmt(a, "/%.*s", STR_ARG(prop_from(p, S("abcdef0123456789/-_."), 20)));
    Str query = prop_from(p, S("abc=&%20+"), 16);
    Str body = prop_bytes(p, 80);
    Str target = query.len ? str_fmt(a, "%.*s?%.*s", STR_ARG(path), STR_ARG(query)) : path;
    // Appended, not formatted: the body may hold a NUL, where %.*s would stop.
    ByteBuf all = {0};
    Str head = str_fmt(a, "%.*s %.*s HTTP/1.1\r\nHost: 127.0.0.1:9\r\nContent-Length: %zu\r\n\r\n",
                       STR_ARG(method), STR_ARG(target), body.len);
    Str more = prop_bytes(p, 20);
    array_append(&all, (const u8 *)head.ptr, head.len);
    array_append(&all, (const u8 *)body.ptr, body.len);
    Str request = str_dup(a, (Str){(const char *)all.items, all.len});
    array_append(&all, (const u8 *)more.ptr, more.len);
    Str bytes = str_dup(a, (Str){(const char *)all.items, all.len});
    array_free(&all);
    HttpServeRequest r;
    usize used;
    PROP_CHECK_EQ(http_serve_parse(bytes, &r, &used), 1);
    PROP_CHECK_EQ(used, request.len);
    PROP_CHECK_STR(r.method, method);
    PROP_CHECK_STR(r.path, path);
    PROP_CHECK_STR(r.query, query);
    PROP_CHECK_STR(r.body, body);
    // Cut short anywhere, it is wanted longer.
    u32 cut = prop_u32(p, (u32)request.len - 1);
    PROP_CHECK_EQ(http_serve_parse(str_sub(request, 0, cut), &r, &used), 0);
}

// The canonical resource of a canonical resource is itself, and it never ends in "/".
PROP(oauth_prop_canonical_resource_is_stable, 300) {
    Arena *a = prop_arena(p);
    static const char *const schemes[] = {"https://", "HTTP://", "https://"};
    Str url = str_fmt(a, "%.*s%.*s%s%.*s%s", STR_ARG(prop_one_of(p, schemes, 3)),
                      STR_ARG(prop_from(p, S("abcXYZ.-"), 12)), prop_bool(p) ? ":8443" : "",
                      STR_ARG(prop_from(p, S("/abcD-_"), 16)), prop_bool(p) ? "?q=1#frag" : "");
    if (!prop_assume(p, str_find(url, S("://")) + 3 < url.len)) return;
    Str once = oauth_canonical_resource(a, url);
    PROP_CHECK_STR(oauth_canonical_resource(a, once), once);
    PROP_CHECK(!once.len || once.ptr[once.len - 1] != '/');
    PROP_CHECK(str_find(once, S("#")) == STR_NPOS && str_find(once, S("?")) == STR_NPOS);
}

static void prop_take(void *user, Str message) {
    ByteBuf *b = user;
    array_append(b, (const u8 *)message.ptr, message.len);
    array_push(b, '\n');
}

// Messages sent as server-sent events come out the same, in order, however the stream is cut.
PROP(mcp_http_prop_events_cut_anywhere, 200) {
    Arena *a = prop_arena(p);
    ByteBuf stream = {0}, want = {0}, got = {0};
    u32 n = 0;
    while (prop_more(p, &n, 4, 12)) {
        Str text = prop_ascii(p, 20);
        ByteBuf msg = {0};
        JsonWriter w = json_writer(&msg);
        json_begin_object(&w);
        json_key(&w, "id");
        json_write_int(&w, n);
        json_key(&w, "t");
        json_write_str(&w, text);
        json_end_object(&w);
        Str m = {(const char *)msg.items, msg.len};
        if (prop_chance(p, 30)) array_append(&stream, (const u8 *)": noise\n\n", 9);
        Str ev = str_fmt(a, "%sid: %u\ndata: %.*s\n\n", prop_bool(p) ? "event: message\n" : "", n,
                         STR_ARG(m));
        array_append(&stream, (const u8 *)ev.ptr, ev.len);
        prop_take(&want, m);
        array_free(&msg);
    }
    McpHttpReader r;
    mcp_http_reader_init(&r, S("text/event-stream"));
    Str all = {(const char *)stream.items, stream.len};
    for (usize at = 0; at < all.len;) {
        usize piece = 1 + prop_u32(p, 30);
        mcp_http_reader_feed(&r, str_sub(all, at, at + piece), prop_take, &got);
        at += piece;
    }
    mcp_http_reader_end(&r, prop_take, &got);
    PROP_CHECK_STR(((Str){(const char *)got.items, got.len}),
                   ((Str){(const char *)want.items, want.len}));
    mcp_http_reader_free(&r);
    array_free(&stream);
    array_free(&want);
    array_free(&got);
}

// What Gemini streams (texts and calls, with their signatures) is written back in the next
// request as it came: same calls, same arguments, same signatures, in order.
PROP(gemini_prop_parts_round_trip, 200) {
    Arena *a = prop_arena(p);
    ModelStream s;
    model_stream_init(&s, AI_GEMINI);
    ByteBuf parts = {0};
    u32 n = 0, calls = 0;
    Str want = S("");
    while (prop_more(p, &n, 3, 8)) {
        Str sig = prop_chance(p, 60) ? prop_from(p, S("abcXYZ09+/="), 12) : S("");
        Str sig_json = sig.len ? str_fmt(a, ",\"thoughtSignature\":\"%.*s\"", STR_ARG(sig)) : S("");
        Str part;
        if (prop_bool(p)) {
            Str name = str_fmt(a, "tool_%u", n);
            u32 arg = prop_u32(p, 1000);
            part = str_fmt(a, "{\"functionCall\":{\"name\":\"%.*s\",\"args\":{\"a\":%u}}%.*s}",
                           STR_ARG(name), arg, STR_ARG(sig_json));
            want =
                str_fmt(a, "%.*sC%.*s:%u:%.*s|", STR_ARG(want), STR_ARG(name), arg, STR_ARG(sig));
            calls++;
        } else {
            Str text = prop_from(p, S("abc def"), 10);
            if (!text.len) text = S("x");
            part = str_fmt(a, "{\"text\":\"%.*s\"%.*s}", STR_ARG(text), STR_ARG(sig_json));
        }
        if (parts.len) array_push(&parts, ',');
        array_append(&parts, (const u8 *)part.ptr, part.len);
    }
    Str event =
        str_fmt(a, "{\"candidates\":[{\"content\":{\"parts\":[%.*s]},\"finishReason\":\"STOP\"}]}",
                (int)parts.len, (const char *)parts.items);
    model_stream_event(&s, S(""), event);
    model_stream_end(&s);
    PROP_CHECK(s.done && !s.error[0]);
    AiConversation conv = {0};
    ai_add_block(ai_add_message(&conv, false), AI_TEXT, S("go"), S(""), S(""), false);
    array_push(&conv.messages, s.message);
    s.message = (AiMessage){0};
    AiConfig c = {0};
    ai_config_default(&c);
    c.provider = AI_GEMINI;
    AiRequest req = {
        .config = &c, .model = "gemini-3.8-flash", .conversation = &conv, .max_tokens = 10};
    ByteBuf body = {0};
    ai_build_body(&req, &body);
    const JsonValue *v = json_parse(a, (Str){(const char *)body.items, body.len}, NULL);
    Str got = S("");
    const JsonValue *model = json_at(json_get(v, "contents"), 1);
    const JsonValue *written = json_get(model, "parts");
    for (u32 i = 0; written && i < written->item_count; i++) {
        const JsonValue *call = json_get(written->items[i], "functionCall");
        if (!call) continue;
        got = str_fmt(a, "%.*sC%.*s:%lld:%.*s|", STR_ARG(got),
                      STR_ARG(json_str(json_get(call, "name"), S(""))),
                      (long long)json_int(json_path(call, "args.a"), -1),
                      STR_ARG(json_str(json_get(written->items[i], "thoughtSignature"), S(""))));
    }
    PROP_CHECK_STR(got, want);
    PROP_CHECK_STR(str_from_cstr(s.stop_reason), calls ? S("tool_use") : S("end_turn"));
    array_free(&body);
    array_free(&parts);
    ai_conversation_free(&conv);
    ai_config_free(&c);
    model_stream_free(&s);
}

// --- SQLite through the sqlite3 program -------------------------------------------------

// A text value written as the program writes it: 'text' with its quotes doubled, unistr()
// with control characters as \uXXXX, or (older versions) replace() of the newlines.
static void sqlite_prop_write_text(Prop *p, ByteBuf *out, Str text) {
    u32 form = prop_pick(p, 3);
    if (form == 0) {
        array_push(out, '\'');
        for (usize i = 0; i < text.len; i++) {
            if (text.ptr[i] == '\'') array_push(out, '\'');
            array_push(out, (u8)text.ptr[i]);
        }
        array_push(out, '\'');
    } else if (form == 1) {
        array_append(out, (const u8 *)"unistr('", 8);
        for (usize i = 0; i < text.len; i++) {
            u8 ch = (u8)text.ptr[i];
            char esc[8];
            if (ch < 0x20) {
                snprintf(esc, sizeof esc, "\\u%04x", ch);
                array_append(out, (const u8 *)esc, 6);
                continue;
            }
            if (ch == '\'' || ch == '\\') array_push(out, ch);
            array_push(out, ch);
        }
        array_append(out, (const u8 *)"')", 2);
    } else {
        array_append(out, (const u8 *)"replace('", 9);
        for (usize i = 0; i < text.len; i++) {
            if (text.ptr[i] == '\n') {
                array_append(out, (const u8 *)"\\n", 2);
                continue;
            }
            if (text.ptr[i] == '\'') array_push(out, '\'');
            array_push(out, (u8)text.ptr[i]);
        }
        array_append(out, (const u8 *)"','\\n',char(10))", 16);
    }
}

PROP(sqlite_prop_text_values_read_back, 300) {
    u32 count = 0;
    Str values[8];
    ByteBuf line = {0};
    while (prop_more(p, &count, 3, 8)) {
        Str v = prop_utf8(p, 30);
        // The program never writes a NUL (text stops there), and replace() is how it wrote
        // newlines only: no backslash-n of the text's own.
        bool clean = !memchr(v.ptr, 0, v.len) && str_find(v, S("\\n")) == STR_NPOS;
        if (!prop_assume(p, clean)) {
            array_free(&line);
            return;
        }
        values[count - 1] = v;
        if (count > 1) array_push(&line, ',');
        sqlite_prop_write_text(p, &line, v);
    }
    if (count) {
        Str cells[8];
        bool nulls[8];
        SqliteKind kinds[8];
        u32 n = 0;
        Str l = {(const char *)line.items, line.len};
        prop_note(p, "line: %.*s", STR_ARG(l));
        PROP_CHECK(sqlite_parse_row(l, prop_arena(p), cells, nulls, kinds, 8, &n));
        PROP_CHECK_EQ(n, count);
        for (u32 i = 0; i < n && i < count; i++) {
            PROP_CHECK_STR(cells[i], values[i]);
            PROP_CHECK_EQ(kinds[i], SQLITE_TEXT);
        }
    }
    array_free(&line);
}

PROP(sqlite_prop_reals_reprinted_are_the_same_double, 500) {
    f64 v = prop_f64(p);
    if (!prop_assume(p, isfinite(v))) return;
    char seventeen[64];
    snprintf(seventeen, sizeof seventeen, "%.17g", v);
    Str got = sqlite_real_text(prop_arena(p), str_from_cstr(seventeen));
    prop_note(p, "%s -> %.*s", seventeen, STR_ARG(got));
    char back[64];
    snprintf(back, sizeof back, "%.*s", (int)MIN(got.len, 63), got.ptr);
    PROP_CHECK(strtod(back, NULL) == v || (v == 0 && strtod(back, NULL) == 0));
    PROP_CHECK(got.len <= strlen(seventeen) + 3);
}

// The program's output read in pieces of any size gives the events read at once.
static void sqlite_prop_events(const char *output, const usize *cuts, u32 ncuts, char *kinds,
                               usize cap, u64 *rows) {
    char pw[] = "x";
    void *s = k_sqlite_session.open(&(DbSessionOptions){0}, pw, 1);
    k_sqlite_session.start(s);
    k_sqlite_session.run(s, 1, &(PgQuery){.sql = S("select * from t")});
    // The markers the session asked for, by number: the output names them with a %s.
    Str o = k_sqlite_session.out(s);
    usize at = str_find(o, S("@@wye-"));
    char nonce[17] = "";
    if (at != STR_NPOS) snprintf(nonce, sizeof nonce, "%.16s", o.ptr + at + 6);
    char text[4096];
    snprintf(text, sizeof text, output, nonce, nonce);
    usize len = strlen(text), from = 0;
    for (u32 i = 0; i <= ncuts; i++) {
        usize to = i < ncuts ? MIN(cuts[i], len) : len;
        if (to > from) k_sqlite_session.feed(s, text + from, to - from);
        from = MAX(from, to);
    }
    usize n = 0;
    *rows = 0;
    PgEvent e;
    static const char k_letters[] = "cPFLTRSKNED";
    while (k_sqlite_session.next_event(s, &e)) {
        if (n + 1 < cap) kinds[n++] = k_letters[e.kind];
        if (e.kind == PG_EV_ROWS) *rows += e.page->rows;
        pg_event_free(&e);
    }
    kinds[n] = 0;
    k_sqlite_session.free(s);
}

PROP(sqlite_prop_output_in_pieces, 200) {
    const char *output = "'v'\n'3.51.0'\nchanges: 0   total_changes: 0\n@@wye-%s-1\n"
                         "'a','b'\n1,'x\ny'\n2,unistr('\\u000d')\n3,'@@wye-'\n"
                         "changes: 0   total_changes: 0\n@@wye-%s-2\n";
    usize cuts[6];
    u32 ncuts = prop_u32(p, 6);
    for (u32 i = 0; i < ncuts; i++) cuts[i] = prop_u32(p, 140);
    char whole[32], pieces[32];
    u64 rows_whole, rows_pieces;
    sqlite_prop_events(output, NULL, 0, whole, sizeof whole, &rows_whole);
    sqlite_prop_events(output, cuts, ncuts, pieces, sizeof pieces, &rows_pieces);
    PROP_CHECK_STR(str_from_cstr(whole), S("cTRKD"));
    PROP_CHECK_STR(str_from_cstr(pieces), str_from_cstr(whole));
    PROP_CHECK_EQ(rows_pieces, 3);
}

// --- MySQL ---------------------------------------------------------------------------------

// A payload written as frames and read back is itself, whatever its size around the 16 MB
// frame limit, and the sequence ids advance by the frames written.
PROP(mysql_prop_frames_round_trip, 24) {
    static const usize bases[] = {0, MY_MAX_FRAME, 2 * (usize)MY_MAX_FRAME};
    usize base = bases[prop_pick(p, 3)];
    i32 delta = (i32)prop_u32(p, 8) - 4;
    usize len = (usize)MAX(0, (i64)base + delta);
    if (base == 0) len = prop_u32(p, 300);
    u8 seed = (u8)prop_u32(p, 255);
    u8 first = (u8)prop_u32(p, 255);
    prop_note(p, "len %zu, first id %u", len, first);
    char *payload = malloc(len + 1);
    for (usize i = 0; i < len; i++) payload[i] = (char)(seed + i * 31);
    ByteBuf out = {0}, back = {0};
    u8 seq = first;
    my_frames_write(&out, &seq, (Str){payload, len});
    usize frames = len / MY_MAX_FRAME + 1;
    PROP_CHECK_EQ((u8)(seq - first), (u8)frames);
    PROP_CHECK_EQ(out.len, len + 4 * frames);
    u8 rseq = first;
    usize used = 0;
    PROP_CHECK_EQ(my_frames_read((Str){(const char *)out.items, out.len}, &rseq, &back, &used), 1);
    PROP_CHECK_EQ(used, out.len);
    PROP_CHECK_EQ(rseq, seq);
    PROP_CHECK_EQ(back.len, len);
    PROP_CHECK(!len || !memcmp(back.items, payload, len));
    // Any shorter prefix asks for more.
    usize cut = out.len ? prop_u32(p, (u32)MIN(out.len - 1, 0xffffffffu)) : 0;
    rseq = first;
    if (out.len)
        PROP_CHECK_EQ(my_frames_read((Str){(const char *)out.items, cut}, &rseq, &back, &used), 0);
    array_free(&out);
    array_free(&back);
    free(payload);
}

PROP(mysql_prop_lenenc_round_trip, 300) {
    static const u64 edges[] = {250, 251, 0xffff, 0x10000, 0xffffff, 0x1000000};
    u64 v = prop_bool(p) ? edges[prop_pick(p, 6)] + prop_u32(p, 2) - 1
                         : (u64)prop_u32(p, 0xffffffffu) << prop_u32(p, 32);
    Str s = prop_bytes(p, 300);
    ByteBuf b = {0};
    my_put_lenenc(&b, v);
    my_put_lenenc_str(&b, s);
    usize at = 0;
    u64 got;
    Str str;
    bool null;
    Str all = {(const char *)b.items, b.len};
    PROP_CHECK(my_lenenc(all, &at, &got, &null));
    PROP_CHECK(!null);
    PROP_CHECK(got == v);
    PROP_CHECK(my_lenenc_str(all, &at, &str, &null));
    PROP_CHECK_STR(str, s);
    PROP_CHECK_EQ(at, b.len);
    array_free(&b);
}

// What a MySQL server makes of a literal: 'text' with '' for a quote, or _utf8mb4 X'hex'.
static Str mysql_unquote(Arena *arena, Str lit) {
    ByteBuf b = {0};
    if (str_starts_with(lit, S("_utf8mb4 X'"))) {
        for (usize i = 11; i + 1 < lit.len - 1; i += 2) {
            char h[3] = {lit.ptr[i], lit.ptr[i + 1], 0};
            array_push(&b, (u8)strtol(h, NULL, 16));
        }
    } else if (lit.len >= 2 && lit.ptr[0] == '\'') {
        for (usize i = 1; i + 1 < lit.len; i++) {
            if (lit.ptr[i] == '\\') array_push(&b, '!'); // a backslash would be an escape
            array_push(&b, (u8)lit.ptr[i]);
            if (lit.ptr[i] == '\'') i++;
        }
    }
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

// A value bound into a query reaches the server as itself (less its NUL bytes), whatever
// NO_BACKSLASH_ESCAPES says: a literal never holds a backslash.
PROP(mysql_prop_bound_literal_is_the_value, 300) {
    Arena *arena = prop_arena(p);
    Str v = prop_bool(p) ? prop_from(p, S("ab'\\\"\n%_"), 40) : prop_bytes(p, 40);
    Str lit = sql_bind(arena, SQL_MYSQL, S("$1"), &v, NULL, 1);
    ByteBuf want = {0};
    for (usize i = 0; i < v.len; i++)
        if (v.ptr[i]) array_push(&want, (u8)v.ptr[i]);
    PROP_CHECK_STR(mysql_unquote(arena, lit), ((Str){(const char *)want.items, want.len}));
    array_free(&want);
}

#include "db/tds.h"
#include "tds_server.h"

// A message split into packets of any size comes back whole, each packet within the size and
// only the last one marked as the end of the message.
PROP(tds_prop_packets_split_and_join, 300) {
    Str payload = prop_bytes(p, 9000);
    u32 size = 512 + prop_u32(p, 2000); // the smallest size TDS allows, and more
    prop_note(p, "%zu bytes in packets of %u", payload.len, size);
    ByteBuf wire = {0}, joined = {0};
    tds_packets(&wire, TDS_SQL_BATCH, payload.ptr, payload.len, size);
    TdsParser parser = {0};
    usize at = 0;
    bool ended = false;
    while (at < wire.len) {
        usize piece = (usize)1 + prop_u32(p, 3000); // MIN evaluates its arguments twice
        usize n = MIN(piece, wire.len - at);
        tds_parser_feed(&parser, wire.items + at, n);
        at += n;
        TdsPacket packet;
        int r;
        while ((r = tds_parser_next(&parser, &packet)) == 1) {
            PROP_CHECK(!ended);
            PROP_CHECK_EQ(packet.type, TDS_SQL_BATCH);
            PROP_CHECK(packet.payload.len + TDS_HEADER <= size);
            array_append(&joined, (const u8 *)packet.payload.ptr, packet.payload.len);
            ended = packet.status & TDS_STATUS_EOM;
        }
        PROP_CHECK_EQ(r, 0);
    }
    PROP_CHECK(ended);
    PROP_CHECK_STR(((Str){(const char *)joined.items, joined.len}), payload);
    tds_parser_free(&parser);
    array_free(&wire);
    array_free(&joined);
}

// LOGIN7's scrambling of the password is undone by unscrambling, and never leaves a byte as
// it was (a nibble swap XOR 0xA5 has no fixed point).
PROP(tds_prop_scramble_round_trip, 300) {
    Str bytes = prop_bytes(p, 128);
    u8 buf[128];
    memcpy(buf, bytes.ptr, bytes.len);
    tds_scramble(buf, bytes.len);
    for (usize i = 0; i < bytes.len; i++) PROP_CHECK(buf[i] != (u8)bytes.ptr[i]);
    tds_unscramble(buf, bytes.len);
    PROP_CHECK_STR(((Str){(const char *)buf, bytes.len}), bytes);
}

// Text sent as UTF-16 (batches, names) reads back as the same UTF-8.
PROP(tds_prop_utf16_round_trip, 300) {
    Arena *arena = prop_arena(p);
    Str text = prop_utf8(p, 80);
    ByteBuf b = {0};
    tds_utf8_to_utf16(&b, text);
    PROP_CHECK_STR(tds_utf16_to_utf8(arena, (Str){(const char *)b.items, b.len}), text);
    array_free(&b);
}

// The digits of a decimal, read through 128-bit division, agree with the C library's on any
// magnitude that fits 64 bits, at any scale.
PROP(tds_prop_decimal_as_text, 400) {
    Arena *arena = prop_arena(p);
    bool negative = prop_bool(p);
    u64 magnitude = prop_bool(p) ? prop_u64(p, 1000) : prop_u64(p, UINT64_MAX);
    u8 scale = (u8)prop_u32(p, 19);
    TdsColumn column = {.type = 0x6A, .max_len = 17, .precision = 38, .scale = scale};
    ByteBuf raw = {0};
    array_push(&raw, negative ? 0 : 1);
    tw_le(&raw, magnitude, 8);
    tw_le(&raw, 0, 8);
    char digits[32];
    int n = snprintf(digits, sizeof digits, "%0*llu", scale + 1, (unsigned long long)magnitude);
    Str want = str_fmt(arena, "%s%.*s%s%s", negative ? "-" : "", n - scale, digits,
                       scale ? "." : "", digits + n - scale);
    Str got;
    PROP_CHECK(tds_value_text(&column, (Str){(const char *)raw.items, raw.len}, arena, &got));
    PROP_CHECK_STR(got, want);
    array_free(&raw);
}

// money is a count of ten-thousandths, shown with four decimals.
PROP(tds_prop_money_as_text, 400) {
    Arena *arena = prop_arena(p);
    i64 v = (i64)prop_u64(p, UINT64_MAX);
    ByteBuf b = {0};
    tw_money8(&b, v);
    TdsColumn column = {.type = 0x6E, .max_len = 8};
    u64 m = v < 0 ? (u64)0 - (u64)v : (u64)v;
    Str want = str_fmt(arena, "%s%llu.%04llu", v < 0 ? "-" : "", (unsigned long long)(m / 10000),
                       (unsigned long long)(m % 10000));
    Str got;
    PROP_CHECK(tds_value_text(&column, (Str){(const char *)b.items + 1, b.len - 1}, arena, &got));
    PROP_CHECK_STR(got, want);
    array_free(&b);
}

// A date, a count of days from 0001-01-01, is the day the C library's gmtime names.
PROP(tds_prop_date_as_text, 400) {
    Arena *arena = prop_arena(p);
    u32 days = prop_u32(p, 3652058); // 9999-12-31
    ByteBuf b = {0};
    tw_date(&b, days);
    TdsColumn column = {.type = 0x28, .max_len = 3};
    time_t t = ((time_t)days - 719162) * 86400;
    struct tm tm;
    gmtime_r(&t, &tm);
    Str want = str_fmt(arena, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    Str got;
    PROP_CHECK(tds_value_text(&column, (Str){(const char *)b.items + 1, b.len - 1}, arena, &got));
    PROP_CHECK_STR(got, want);
    array_free(&b);
}

// --- Bookmarks --------------------------------------------------------------------------------

#include "workspace/bookmarks.h"

// Any sequence of toggles and clears agrees with a set of (file, row), and the set saved and
// read back is the same set.
PROP(bookmarks_prop_agree_with_a_set_and_read_back, 300) {
    Arena *arena = prop_arena(p);
    static const char *const k_files[3] = {"/p/a.c", "/p/src/b.c", "/elsewhere/c.c"};
    bool model[3][8] = {{0}};
    Bookmarks b = {0};
    u32 n = 0;
    while (prop_more(p, &n, 20, 60)) {
        u32 f = prop_pick(p, 3), row = prop_u32(p, 7);
        if (prop_pick(p, 10) == 0) {
            bool all = prop_bool(p);
            prop_note(p, "clear %s", all ? "all" : k_files[f]);
            bookmarks_clear(&b, all ? NULL : k_files[f]);
            for (u32 k = 0; k < 3; k++)
                if (all || k == f) memset(model[k], 0, sizeof model[k]);
            continue;
        }
        prop_note(p, "toggle %s:%u", k_files[f], row);
        PROP_CHECK_EQ(bookmarks_toggle(&b, k_files[f], NULL, row), !model[f][row]);
        model[f][row] = !model[f][row];
    }
    u32 want = 0;
    for (u32 f = 0; f < 3; f++)
        for (u32 row = 0; row < 8; row++) {
            PROP_CHECK_EQ(bookmarks_has(&b, k_files[f], row), model[f][row]);
            want += model[f][row];
        }
    BookmarkPlaces list = {0};
    bookmarks_list(&b, &list);
    PROP_CHECK_EQ(list.len, want);
    // Each place once, in order.
    for (usize i = 1; i < list.len; i++) {
        int c = strcmp(list.items[i - 1].path, list.items[i].path);
        PROP_CHECK(c < 0 || (c == 0 && list.items[i - 1].row < list.items[i].row));
    }
    Bookmarks back = {0};
    PROP_CHECK(bookmarks_load(&back, "/p", bookmarks_save(&b, "/p", arena)));
    BookmarkPlaces again = {0};
    bookmarks_list(&back, &again);
    PROP_CHECK_EQ(again.len, list.len);
    for (usize i = 0; i < again.len && i < list.len; i++) {
        PROP_CHECK_STR(str_from_cstr(again.items[i].path), str_from_cstr(list.items[i].path));
        PROP_CHECK_EQ(again.items[i].row, list.items[i].row);
    }
    // Stepping forward from a bookmark through the whole list comes back to it.
    if (list.len) {
        BookmarkPlace at = list.items[0];
        for (usize i = 0; i < list.len; i++)
            PROP_CHECK(bookmarks_step(&b, at.path, at.row, 1, &at));
        PROP_CHECK_STR(str_from_cstr(at.path), str_from_cstr(list.items[0].path));
        PROP_CHECK_EQ(at.row, list.items[0].row);
    }
    array_free(&again);
    array_free(&list);
    bookmarks_free(&back);
    bookmarks_free(&b);
}

// While a file is open, a bookmark stays on the line it was set on: lines inserted and deleted
// elsewhere move it as they move that line's text.
PROP(bookmarks_prop_follow_their_line, 300) {
    Arena *arena = prop_arena(p);
    // Lines named by number, so the line a bookmark is on can be found by its text.
    u32 count = 3 + prop_u32(p, 8), next = count;
    Str text = S("");
    for (u32 i = 0; i < count; i++) text = str_fmt(arena, "%.*sL%u\n", STR_ARG(text), i);
    Buffer *buf = buf_new(1, text);
    Bookmarks b = {0};
    u32 marked = prop_u32(p, count - 1);
    bookmarks_toggle(&b, "/p/a.c", buf, marked);
    Str name = str_fmt(arena, "L%u\n", marked);
    u32 steps = 0;
    while (prop_more(p, &steps, 6, 20)) {
        const Rope *r = buf_text(buf);
        u32 rows = rope_line_count(r) - 1; // the text ends with a newline
        u32 row = prop_u32(p, rows);
        u32 at = rope_line_start(r, row);
        bool insert = prop_bool(p) || rows <= 1;
        // The marked line itself is never deleted: where it goes is the question.
        u32 bookmark_row =
            b.items.len
                ? rope_offset_to_point(r, buf_anchor_offset(buf, b.items.items[0].anchor)).row
                : 0;
        if (insert) {
            prop_note(p, "insert at row %u", row);
            buf_edit(buf, at, at, str_fmt(arena, "L%u\n", next++));
        } else if (row != bookmark_row && row < rows) {
            prop_note(p, "delete row %u", row);
            buf_edit(buf, at, rope_line_start(r, row + 1), S(""));
        }
    }
    const Rope *r = buf_text(buf);
    BookmarkPlaces list = {0};
    bookmarks_list(&b, &list);
    PROP_CHECK_EQ(list.len, 1);
    if (list.len == 1) {
        u32 start = rope_line_start(r, list.items[0].row);
        char got[32] = {0};
        rope_read(r, start, MIN(start + name.len, rope_len(r)), got);
        PROP_CHECK_STR(str_from_cstr(got), name);
    }
    array_free(&list);
    bookmarks_detach(&b, buf);
    bookmarks_free(&b);
    buf_free(buf);
}

// --- Colors written back -------------------------------------------------------------------

#include "base/css_color.h"

// Any color written in any notation reads back as the same color: exactly for hex and rgb(),
// within rounding for hsl(); and through hue, saturation and value it comes back within one.
PROP(css_color_prop_written_reads_back, 500) {
    CssColor c = {.r = (u8)prop_u32(p, 255),
                  .g = (u8)prop_u32(p, 255),
                  .b = (u8)prop_u32(p, 255),
                  .a = prop_bool(p) ? 255 : (u8)prop_u32(p, 255),
                  .form = (u8)prop_pick(p, 3),
                  .commas = prop_bool(p)};
    char text[64];
    usize n = css_color_write(c, text, sizeof text);
    prop_note(p, "%s", text);
    CssColor back;
    PROP_CHECK_EQ(css_color_parse((Str){text, n}, &back), n);
    PROP_CHECK_EQ(back.form, c.form);
    int slack = c.form == CSS_COLOR_HSL ? 2 : 0;
    PROP_CHECK(abs(back.r - c.r) <= slack && abs(back.g - c.g) <= slack &&
               abs(back.b - c.b) <= slack);
    // The opacity is written with two decimals.
    PROP_CHECK(abs(back.a - c.a) <= (c.form == CSS_COLOR_HEX ? 0 : 2));
    if (c.form != CSS_COLOR_HEX) PROP_CHECK_EQ(back.commas, c.commas);
    f32 h, s, v;
    css_color_to_hsv(c, &h, &s, &v);
    PROP_CHECK(h >= 0 && h < 360 && s >= 0 && s <= 1 && v >= 0 && v <= 1);
    CssColor again = css_color_from_hsv(c, h, s, v);
    PROP_CHECK(abs(again.r - c.r) <= 1 && abs(again.g - c.g) <= 1 && abs(again.b - c.b) <= 1);
    PROP_CHECK_EQ(again.a, c.a);
}

// --- Hex editing ----------------------------------------------------------------------------

#include "text/hex.h"

// Any sequence of typing, moving, undo and redo agrees with a plain array of bytes, keeps the
// length, and undoing everything gives the bytes back as they were.
PROP(hex_prop_agrees_with_an_array_and_undoes_to_the_start, 300) {
    Arena *arena = prop_arena(p);
    Str start = prop_bytes(p, 24);
    HexDoc h;
    hex_init(&h, start);
    u8 *model = arena_push(arena, start.len + 1, 1);
    if (start.len) memcpy(model, start.ptr, start.len);
    // What undo and redo would do, as a stack of whole bytes.
    Array(HexEdit) undo = {0}, redo = {0};
    u32 n = 0;
    while (prop_more(p, &n, 30, 80)) {
        switch (prop_pick(p, 5)) {
        case 0: {
            u32 c = (u32) "0123456789abcdefXz! ~"[prop_pick(p, 21)];
            bool text = h.text;
            u64 at = h.cursor;
            bool second = h.low;
            prop_note(p, "type %c in %s at %llu", c, text ? "text" : "digits",
                      (unsigned long long)at);
            if (!hex_type(&h, c)) break;
            u8 before = model[at];
            u8 after = text ? (u8)c
                       : second
                           ? (u8)((before & 0xf0) | (u8)strtol((char[]){(char)c, 0}, 0, 16))
                           : (u8)(((u8)strtol((char[]){(char)c, 0}, 0, 16) << 4) | (before & 0x0f));
            model[at] = after;
            if (second && undo.len && undo.items[undo.len - 1].at == at && h.undo.len == undo.len)
                undo.items[undo.len - 1].after = after;
            else
                array_push(&undo, ((HexEdit){at, before, after}));
            array_clear(&redo);
            break;
        }
        case 1:
            prop_note(p, "move");
            hex_move(&h, (i64)prop_u32(p, 6) - 3);
            break;
        case 2:
            prop_note(p, "column");
            hex_set_text_column(&h, prop_bool(p));
            break;
        case 3:
            prop_note(p, "undo");
            PROP_CHECK_EQ(hex_undo(&h), undo.len > 0);
            if (undo.len) {
                HexEdit e = undo.items[--undo.len];
                model[e.at] = e.before;
                array_push(&redo, e);
            }
            break;
        default:
            prop_note(p, "redo");
            PROP_CHECK_EQ(hex_redo(&h), redo.len > 0);
            if (redo.len) {
                HexEdit e = redo.items[--redo.len];
                model[e.at] = e.after;
                array_push(&undo, e);
            }
        }
        PROP_CHECK_EQ(h.bytes.len, start.len);
        PROP_CHECK(!start.len || !memcmp(h.bytes.items, model, start.len));
        PROP_CHECK(h.cursor < MAX(start.len, 1));
    }
    while (hex_undo(&h)) {
    }
    PROP_CHECK(!start.len || !memcmp(h.bytes.items, start.ptr, start.len));
    PROP_CHECK(!hex_modified(&h));
    array_free(&undo);
    array_free(&redo);
    hex_free(&h);
}

// Offsets written in decimal or hexadecimal read back as themselves.
PROP(hex_prop_offsets_read_back, 300) {
    u64 v = ((u64)prop_u32(p, UINT32_MAX) << 31) ^ prop_u32(p, UINT32_MAX);
    char text[40];
    int form = (int)prop_pick(p, 3);
    if (form == 0) snprintf(text, sizeof text, "%llu", (unsigned long long)v);
    if (form == 1) snprintf(text, sizeof text, "0x%llX", (unsigned long long)v);
    if (form == 2) snprintf(text, sizeof text, "%llxh", (unsigned long long)v);
    prop_note(p, "%s", text);
    u64 back;
    PROP_CHECK(hex_parse_offset(str_from_cstr(text), &back));
    PROP_CHECK_EQ(back, v);
}

// The alphabet of names in the fuzzy finder's properties: letters, a few cases, the
// separators of paths and words.
#define FUZZY_ALPHABET S("abcdeAB_/.")

// A query of one word without a mistake is found as fuzzy_match finds it, with its score;
// and a word fuzzy_match does not find is either not found, or found below any exact match.
// A path written with a line, and maybe a column, splits back into the three.
PROP(project_prop_split_location_round_trips, 300) {
    ArenaMark scratch = scratch_begin(NULL);
    Str path = prop_from(p, S("ab./_-:1"), 20);
    bool ends_in_number =
        path.len && path.ptr[path.len - 1] >= '0' && path.ptr[path.len - 1] <= '9';
    if (!prop_assume(p, path.len > 0 && !ends_in_number && path.ptr[path.len - 1] != ':')) {
        scratch_end(scratch);
        return;
    }
    u32 line = prop_range_u32(p, 1, 999999999);
    u32 col = prop_bool(p) ? prop_range_u32(p, 1, 999999999) : 0;
    Str text = col ? str_fmt(scratch.arena, "%.*s:%u:%u", STR_ARG(path), line, col)
                   : str_fmt(scratch.arena, "%.*s:%u", STR_ARG(path), line);
    prop_note(p, "%.*s", STR_ARG(text));
    u32 got_line, got_col;
    Str got = project_split_location(text, &got_line, &got_col);
    PROP_CHECK_STR(got, path);
    PROP_CHECK_EQ(got_line, line);
    PROP_CHECK_EQ(got_col, col);
    scratch_end(scratch);
}

PROP(fuzzy_prop_one_word_agrees_with_fuzzy_match, 400) {
    Str word = prop_from(p, FUZZY_ALPHABET, 10);
    Str cand = prop_from(p, FUZZY_ALPHABET, 40);
    i32 exact = 0, found = 0;
    bool strict = fuzzy_match(word, cand, &exact, NULL);
    bool loose = fuzzy_find(word, cand, &found);
    if (strict) {
        PROP_CHECK(loose);
        PROP_CHECK_EQ(found, exact);
    } else if (loose) {
        PROP_CHECK(found < -(1 << 19));
    }
}

// The words of a query match in any order, with the same score.
PROP(fuzzy_prop_word_order_does_not_matter, 300) {
    Arena *arena = prop_arena(p);
    Str a = prop_from(p, FUZZY_ALPHABET, 6), b = prop_from(p, FUZZY_ALPHABET, 6);
    Str cand = prop_from(p, FUZZY_ALPHABET, 40);
    Str ab = str_fmt(arena, "%.*s %.*s", STR_ARG(a), STR_ARG(b));
    Str ba = str_fmt(arena, "%.*s %.*s", STR_ARG(b), STR_ARG(a));
    i32 s1 = 0, s2 = 0;
    bool f1 = fuzzy_find(ab, cand, &s1), f2 = fuzzy_find(ba, cand, &s2);
    PROP_CHECK_EQ(f1, f2);
    if (f1) PROP_CHECK_EQ(s1, s2);
}

// A stretch of a name mistyped once (a letter changed, added, left out, or swapped with the
// next) still finds the name; from FUZZY_TYPO_TWO bytes, mistyped twice in two places.
PROP(fuzzy_prop_a_mistyped_word_still_finds_the_name, 400) {
    Arena *arena = prop_arena(p);
    static const char letters[] = "abcdefgh_/.";
    char *name = arena_push(arena, 48, 1);
    u32 name_len = FUZZY_TYPO_TWO + 4 + prop_u32(p, 30);
    for (u32 i = 0; i < name_len; i++) name[i] = letters[prop_pick(p, sizeof letters - 1)];
    Str cand = {name, name_len};
    u32 len = FUZZY_TYPO_MIN + prop_u32(p, 6);
    u32 from = prop_u32(p, (u32)(cand.len - len));
    char word[32];
    memcpy(word, cand.ptr + from, len);
    u32 mistakes = len + 1 >= FUZZY_TYPO_TWO && prop_bool(p) ? 2 : 1;
    // Two mistakes apart from each other: the second in the half the first left alone.
    u32 half = len / 2;
    for (u32 k = 0; k < mistakes; k++) {
        u32 at = mistakes == 1 ? prop_u32(p, len - 1)
                 : k == 0      ? half + 2 + prop_u32(p, len - half - 3)
                               : prop_u32(p, half - 2);
        char c = (char)('a' + prop_u32(p, 25));
        switch (prop_pick(p, 4)) {
        case 0: // changed
            word[at] = c;
            break;
        case 1: // added
            memmove(word + at + 1, word + at, len - at);
            word[at] = c;
            len++;
            break;
        case 2: // left out
            memmove(word + at, word + at + 1, len - at - 1);
            len--;
            break;
        default: { // swapped with the next
            at = MIN(at, len - 2);
            char t = word[at];
            word[at] = word[at + 1];
            word[at + 1] = t;
        }
        }
    }
    Str typed = str_dup(arena, (Str){word, len});
    prop_note(p, "\"%.*s\" in \"%.*s\", %u mistakes", STR_ARG(typed), STR_ARG(cand), mistakes);
    // A word that went under the length that forgives is not a case of this property.
    if (!prop_assume(p, typed.len >= (mistakes == 2 ? FUZZY_TYPO_TWO : FUZZY_TYPO_MIN))) return;
    PROP_CHECK(fuzzy_find(typed, cand, NULL));
}

// Whatever the names, one found with every byte of the query scores above one found only
// with a byte left out: here the word as it is, and the word with a letter replaced by one
// that no name holds.
PROP(fuzzy_prop_typos_rank_below_exact_matches, 300) {
    Arena *arena = prop_arena(p);
    Str word = prop_from(p, FUZZY_ALPHABET, 9);
    if (!prop_assume(p, word.len >= FUZZY_TYPO_MIN)) return;
    char *wrong = arena_push(arena, word.len, 1);
    memcpy(wrong, word.ptr, word.len);
    wrong[prop_u32(p, (u32)word.len - 1)] = 'z';
    Str a0 = prop_from(p, FUZZY_ALPHABET, 30), a1 = prop_from(p, FUZZY_ALPHABET, 30);
    Str b0 = prop_from(p, FUZZY_ALPHABET, 30), b1 = prop_from(p, FUZZY_ALPHABET, 30);
    Str a = str_fmt(arena, "%.*s%.*s%.*s", STR_ARG(a0), STR_ARG(word), STR_ARG(a1));
    Str b = str_fmt(arena, "%.*s%.*s%.*s", STR_ARG(b0), (int)word.len, wrong, STR_ARG(b1));
    prop_note(p, "\"%.*s\" in \"%.*s\" and \"%.*s\"", STR_ARG(word), STR_ARG(a), STR_ARG(b));
    if (!prop_assume(p, !fuzzy_match(word, b, NULL, NULL))) return;
    i32 sa = 0, sb = 0;
    PROP_CHECK(fuzzy_find(word, a, &sa));
    PROP_CHECK(fuzzy_find(word, b, &sb));
    PROP_CHECK(sa > sb);
}

// Mistakes (changed, added, left out, two next to each other swapped) between a and b, the
// slow way, with the case rule of the finder: a lowercase byte of a matches either case.
static u32 fuzzy_model_distance(Str a, Str b) {
    u32 d[16][32];
    for (usize i = 0; i <= a.len; i++)
        for (usize j = 0; j <= b.len; j++) {
            if (!i || !j) {
                d[i][j] = (u32)(i + j);
                continue;
            }
            u8 x = (u8)a.ptr[i - 1], y = (u8)b.ptr[j - 1];
            bool same = x == y || (x >= 'a' && x <= 'z' && y == x - 32);
            u32 v = MIN(d[i - 1][j - 1] + !same, MIN(d[i - 1][j], d[i][j - 1]) + 1);
            if (i > 1 && j > 1) {
                u8 x0 = (u8)a.ptr[i - 2], y0 = (u8)b.ptr[j - 2];
                bool cross = (x == y0 || (x >= 'a' && x <= 'z' && y0 == x - 32)) &&
                             (x0 == y || (x0 >= 'a' && x0 <= 'z' && y == x0 - 32));
                if (cross) v = MIN(v, d[i - 2][j - 2] + 1);
            }
            d[i][j] = v;
        }
    return d[a.len][b.len];
}

// A word fuzzy_match does not find is found exactly when some stretch of the name is within
// the mistakes its length allows, as measured on every stretch the slow way.
PROP(fuzzy_prop_typos_agree_with_a_slow_model, 400) {
    Str cand = prop_from(p, S("abcAB_/"), 24);
    Str word = prop_from(p, S("abcAB_"), 12);
    // Half the time a stretch of the name with a byte changed: near the edge of being found.
    if (cand.len >= FUZZY_TYPO_MIN + 1 && prop_bool(p)) {
        usize len = FUZZY_TYPO_MIN + prop_u32(p, (u32)MIN(cand.len - FUZZY_TYPO_MIN, 8));
        usize from = prop_u32(p, (u32)(cand.len - len));
        char *copy = arena_push(prop_arena(p), len, 1);
        memcpy(copy, cand.ptr + from, len);
        copy[prop_u32(p, (u32)len - 1)] = "abcAB_z"[prop_pick(p, 7)];
        word = (Str){copy, len};
    }
    if (!prop_assume(p, !fuzzy_match(word, cand, NULL, NULL))) return;
    u32 most = word.len < FUZZY_TYPO_MIN ? 0 : word.len >= FUZZY_TYPO_TWO ? 2 : 1;
    bool within = false;
    for (usize from = 0; from <= cand.len && most; from++)
        for (usize to = from; to <= cand.len; to++)
            within |= fuzzy_model_distance(word, str_sub(cand, from, to)) <= most;
    prop_note(p, "\"%.*s\" in \"%.*s\"", STR_ARG(word), STR_ARG(cand));
    prop_label(p, within ? "found with a typo" : "not found");
    PROP_CHECK_EQ(fuzzy_find(word, cand, NULL), within);
}

// Modal editing: any sequence of commands, in either flavour, leaves selections inside the
// text, Escape always gets back to Normal mode, and undoing every change gives back the text.
static const char *const k_modal_vim_commands[] = {
    "h",          "j",     "k",        "l",        "w",        "b",      "e",      "W",    "0",
    "$",          "^",     "gg",       "G",        "2",        "3",      "x",      "X",    "dw",
    "dd",         "D",     "cwab\x1b", "ciwq\x1b", "ci(z\x1b", "da\"",   "yy",     "yiw",  "p",
    "P",          "u",     "\x12",     ".",        "oxy\x1b",  "Az\x1b", "Ik\x1b", "rz",   "~",
    "J",          ">>",    "<<",       "v",        "V",        "\x16",   "d",      "y",    "c-\x1b",
    "fa",         ";",     "t ",       "%",        "*",        "n",      "N",      "/a\r", "?e\r",
    ":s/a/b/g\r", ":%d\r", ":2,3j\r",  "qa",       "q",        "@a",     "@@",     "\x01", "\x18",
    "R12\x1b",    "\"ayy", "\"ap",     "mx",       "`x",       "gv",     "gUiw",   "guu",  "\x1b"};
static const char *const k_modal_helix_commands[] = {"h",
                                                     "j",
                                                     "k",
                                                     "l",
                                                     "w",
                                                     "b",
                                                     "e",
                                                     "W",
                                                     "x",
                                                     "X",
                                                     "d",
                                                     "c-\x1b",
                                                     "y",
                                                     "p",
                                                     "P",
                                                     "u",
                                                     "U",
                                                     "%",
                                                     "s",
                                                     "a\r",
                                                     "S",
                                                     " \r",
                                                     "\xEE\x84\xBB" /* Alt-; */,
                                                     ";",
                                                     ",",
                                                     "o",
                                                     "O",
                                                     "ia\x1b",
                                                     "ab\x1b",
                                                     "Iz\x1b",
                                                     "Ak\x1b",
                                                     "rq",
                                                     "~",
                                                     "J",
                                                     ">",
                                                     "<",
                                                     "v",
                                                     "gg",
                                                     "ge",
                                                     "gh",
                                                     "gl",
                                                     "fa",
                                                     "t ",
                                                     "mm",
                                                     "miw",
                                                     "maw",
                                                     "ms(",
                                                     "md(",
                                                     "C",
                                                     "(",
                                                     ")",
                                                     "*",
                                                     "n",
                                                     "N",
                                                     "/a\r",
                                                     "R",
                                                     "Q",
                                                     "q",
                                                     ".",
                                                     "_",
                                                     "\x1b"};

static void modal_prop_feed(Modal *m, Editor *ed, const char *keys) {
    usize len = strlen(keys);
    for (usize at = 0; at < len;) {
        u32 key;
        bool valid;
        u32 step = utf8_decode((const u8 *)keys + at, len - at, &key, &valid);
        at += step ? step : 1;
        if (key >= 0x20 && !(key >= 0xE000 && key < 0xE100)) {
            u8 enc[4];
            Str one = {(const char *)enc, utf8_encode(key, enc)};
            if (!modal_text(m, one)) editor_type(ed, one); // Insert mode: the application types
        } else if (!modal_key(m, key) && key == MODAL_KEY_ENTER) {
            editor_newline(ed);
        }
    }
}

static void modal_prop_run(Prop *p, ModalFlavor flavor) {
    Str text = prop_from(p, S("ab e(\")\n"), 40);
    const char *const *commands =
        flavor == MODAL_FLAVOR_VIM ? k_modal_vim_commands : k_modal_helix_commands;
    u32 command_count = flavor == MODAL_FLAVOR_VIM ? ARRAY_LEN(k_modal_vim_commands)
                                                   : ARRAY_LEN(k_modal_helix_commands);
    Buffer *b = buf_new(1, text);
    Editor *ed = editor_new(b);
    ModalShared *sh = modal_shared_new();
    modal_shared_set_options(
        sh, (ModalOptions){.flavor = (u8)flavor, .clipboard = MODAL_CLIPBOARD_NEVER});
    Modal *m = modal_new(ed, sh);
    u32 count = 0;
    while (prop_more(p, &count, 12, 40)) {
        const char *keys = commands[prop_pick(p, command_count)];
        prop_note(p, "keys %s", keys);
        modal_prop_feed(m, ed, keys);
        u32 len = buf_len(b);
        for (u32 i = 0; i < editor_sel_count(ed); i++) {
            SelRange r = editor_sel(ed, i);
            PROP_CHECK(r.start <= r.end && r.end <= len);
        }
    }
    modal_prop_feed(m, ed, "\x1b\x1b\x1b");
    PROP_CHECK_EQ(modal_mode(m), MODAL_NORMAL);
    for (u32 guard = 0; guard < 10000 && buf_can_undo(b); guard++) editor_undo(ed);
    ArenaMark scratch = scratch_begin(NULL);
    PROP_CHECK_STR(rope_to_str(buf_text(b), scratch.arena), text);
    scratch_end(scratch);
    modal_free(m);
    modal_shared_free(sh);
    editor_free(ed);
    buf_free(b);
}

PROP(modal_prop_vim_commands_keep_the_text_undoable, 300) {
    modal_prop_run(p, MODAL_FLAVOR_VIM);
}

PROP(modal_prop_helix_commands_keep_the_text_undoable, 300) {
    modal_prop_run(p, MODAL_FLAVOR_HELIX);
}

// --- 3D models -------------------------------------------------------------------------------

// A coordinate on a grid of a quarter: a float holds it, and a decimal writes it exactly.
static f32 meshp_coord(Prop *p, i64 reach) {
    return (f32)prop_i64(p, -reach * 4, reach * 4) / 4;
}

static MeshVec meshp_vec(Prop *p, i64 reach) {
    f32 x = meshp_coord(p, reach), y = meshp_coord(p, reach), z = meshp_coord(p, reach);
    return (MeshVec){x, y, z};
}

typedef Array(MeshTriangle) MeshpTriangles;

static void meshp_triangles(Prop *p, MeshpTriangles *out, u32 average, i64 reach) {
    u32 n = 0;
    while (prop_more(p, &n, average, 24)) {
        MeshTriangle t = {meshp_vec(p, reach), meshp_vec(p, reach), meshp_vec(p, reach)};
        array_push(out, t);
    }
}

static bool meshp_same(MeshVec a, MeshVec b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

static void meshp_put_le32(char *at, u32 v) {
    for (int i = 0; i < 4; i++) at[i] = (char)(v >> (8 * i));
}

// The model as a file of each form reads back as the triangles written, in their order, and
// its box is the smallest around their corners.
PROP(mesh_prop_stl_reads_back_what_was_written, 200) {
    Arena *arena = arena_new(0);
    MeshpTriangles want = {0};
    meshp_triangles(p, &want, 4, 1000);
    // As text, each number written one of the ways programs write them.
    static const char *const formats[] = {"%g", "%.2f", "%e", "%E", "%+.3f"};
    bool capitals = prop_bool(p);
    const char *eol = prop_bool(p) ? "\r\n" : "\n", *indent = prop_bool(p) ? "\t " : "";
    Str text = str_fmt(arena, "%s part%s", capitals ? "SOLID" : "solid", eol);
    for (usize i = 0; i < want.len; i++) {
        const MeshVec *corners = &want.items[i].a;
        text = str_fmt(arena, "%.*s%sfacet normal 0 0 0%s%souter loop%s", STR_ARG(text), indent,
                       eol, indent, eol);
        for (int k = 0; k < 3; k++) {
            f32 v[3] = {corners[k].x, corners[k].y, corners[k].z};
            text =
                str_fmt(arena, "%.*s%s%s", STR_ARG(text), indent, capitals ? "VERTEX" : "vertex");
            for (int j = 0; j < 3; j++) {
                char number[48];
                snprintf(number, sizeof number, formats[prop_u32(p, 4)], (f64)v[j]);
                text = str_fmt(arena, "%.*s %s", STR_ARG(text), number);
            }
            text = str_concat(arena, text, str_from_cstr(eol));
        }
        text =
            str_fmt(arena, "%.*s%sendloop%s%sendfacet%s", STR_ARG(text), indent, eol, indent, eol);
    }
    text = str_fmt(arena, "%.*sendsolid part%s", STR_ARG(text), eol);
    // In binary, with a header that may start as the text form does.
    usize size = STL_HEADER_BYTES + want.len * STL_TRIANGLE_BYTES;
    char *bytes = arena_push_zero(arena, size, 1);
    if (prop_bool(p)) memcpy(bytes, "solid part", 10);
    meshp_put_le32(bytes + 80, (u32)want.len);
    for (usize i = 0; i < want.len; i++) {
        const MeshVec *corners = &want.items[i].a;
        char *at = bytes + STL_HEADER_BYTES + i * STL_TRIANGLE_BYTES + 12;
        for (int k = 0; k < 3; k++) {
            f32 v[3] = {corners[k].x, corners[k].y, corners[k].z};
            for (int j = 0; j < 3; j++) {
                u32 bits;
                memcpy(&bits, &v[j], 4);
                meshp_put_le32(at + k * 12 + j * 4, bits);
            }
        }
    }
    Str files[2] = {text, {bytes, size}};
    for (int form = 0; form < 2; form++) {
        prop_note(p, "%s form", form ? "binary" : "text");
        PROP_CHECK(stl_is_binary(str_sub(files[form], 0, STL_HEADER_BYTES), files[form].len) ==
                   (form == 1));
        Mesh *mesh = mesh_new();
        Str error = {0};
        PROP_CHECK(stl_read(mesh, files[form], arena, &error));
        PROP_CHECK_EQ(mesh->triangles.len, want.len);
        MeshVec lo = {0, 0, 0}, hi = {0, 0, 0};
        for (usize i = 0; i < want.len && i < mesh->triangles.len; i++) {
            const MeshVec *got = &mesh->triangles.items[i].a, *corners = &want.items[i].a;
            for (int k = 0; k < 3; k++) {
                PROP_CHECK(meshp_same(got[k], corners[k]));
                if (i == 0 && k == 0) lo = hi = corners[k];
                lo = (MeshVec){MIN(lo.x, corners[k].x), MIN(lo.y, corners[k].y),
                               MIN(lo.z, corners[k].z)};
                hi = (MeshVec){MAX(hi.x, corners[k].x), MAX(hi.y, corners[k].y),
                               MAX(hi.z, corners[k].z)};
            }
        }
        if (want.len) PROP_CHECK(meshp_same(mesh->min, lo) && meshp_same(mesh->max, hi));
        mesh_free(mesh);
    }
    array_free(&want);
    arena_free(arena);
}

static Mesh *meshp_mesh(const MeshTriangle *triangles, usize count, MeshVec by) {
    Mesh *mesh = mesh_new();
    for (usize i = 0; i < count; i++) {
        const MeshTriangle *t = &triangles[i];
        mesh_add(mesh, (MeshVec){t->a.x + by.x, t->a.y + by.y, t->a.z + by.z},
                 (MeshVec){t->b.x + by.x, t->b.y + by.y, t->b.z + by.z},
                 (MeshVec){t->c.x + by.x, t->c.y + by.y, t->c.z + by.z});
    }
    return mesh;
}

// A view from anywhere, of a picture of a few pixels.
static MeshView meshp_view(Prop *p) {
    MeshView view = {.yaw = (f64)prop_i64(p, -360, 360),
                     .pitch = (f64)prop_i64(p, -90, 90),
                     .scale = (f64)prop_range_u32(p, 1, 40) / 8,
                     .width = (int)prop_range_u32(p, 1, 48),
                     .height = (int)prop_range_u32(p, 1, 48),
                     .color = {200, 150, 100}};
    view.cx = (f64)prop_i64(p, -8, 56);
    view.cy = (f64)prop_i64(p, -8, 56);
    return view;
}

// The model is drawn around the middle of its box and inside the ball mesh_radius gives,
// from wherever it is looked at; and where the model is in space changes nothing.
PROP(mesh_prop_picture_is_inside_the_models_ball_wherever_the_model_is, 200) {
    MeshpTriangles triangles = {0};
    meshp_triangles(p, &triangles, 4, 20);
    MeshView view = meshp_view(p);
    prop_note(p, "yaw %g pitch %g scale %g at %g %g in %d x %d", view.yaw, view.pitch, view.scale,
              view.cx, view.cy, view.width, view.height);
    Mesh *mesh = meshp_mesh(triangles.items, triangles.len, (MeshVec){0, 0, 0});
    // Moved by whole units, which floats of this size add exactly.
    MeshVec by = {(f32)prop_i64(p, -5000, 5000), (f32)prop_i64(p, -5000, 5000),
                  (f32)prop_i64(p, -5000, 5000)};
    Mesh *moved = meshp_mesh(triangles.items, triangles.len, by);
    usize count = (usize)view.width * (usize)view.height;
    u8 *rgba = malloc(count * 4), *other = malloc(count * 4);
    PROP_CHECK(mesh_render(mesh, &view, rgba));
    PROP_CHECK(mesh_render(moved, &view, other));
    PROP_CHECK(memcmp(rgba, other, count * 4) == 0);
    f64 reach = mesh_radius(mesh) * view.scale + 1;
    for (int y = 0; y < view.height; y++) {
        for (int x = 0; x < view.width; x++) {
            const u8 *pixel = rgba + ((usize)y * (usize)view.width + (usize)x) * 4;
            PROP_CHECK(pixel[0] <= pixel[3] && pixel[1] <= pixel[3] && pixel[2] <= pixel[3]);
            if (!pixel[3]) continue;
            // The nearest point of the pixel to the middle.
            f64 dx = MAX(MAX(x - view.cx, view.cx - (x + 1)), 0);
            f64 dy = MAX(MAX(y - view.cy, view.cy - (y + 1)), 0);
            if (dx * dx + dy * dy > reach * reach)
                prop_fail(p, __FILE__, __LINE__, "pixel %d %d is outside the ball", x, y);
        }
    }
    free(rgba);
    free(other);
    mesh_free(mesh);
    mesh_free(moved);
    array_free(&triangles);
}

// A triangle in front of others shows over them where it is, in whatever order the file has
// them and whichever way their corners turn.
PROP(mesh_prop_nearer_triangle_shows_whatever_the_order, 200) {
    // Seen from the front, where y is the depth: the near one before y = 0, the others after.
    MeshTriangle near_one = {
        {meshp_coord(p, 20), -(f32)prop_range_u32(p, 1, 9), meshp_coord(p, 20)},
        {meshp_coord(p, 20), -(f32)prop_range_u32(p, 1, 9), meshp_coord(p, 20)},
        {meshp_coord(p, 20), -(f32)prop_range_u32(p, 1, 9), meshp_coord(p, 20)}};
    MeshpTriangles all = {0};
    u32 n = 0;
    while (prop_more(p, &n, 4, 12)) {
        MeshTriangle t;
        MeshVec *corners = &t.a;
        for (int k = 0; k < 3; k++)
            corners[k] =
                (MeshVec){meshp_coord(p, 20), (f32)prop_range_u32(p, 0, 9), meshp_coord(p, 20)};
        array_push(&all, t);
    }
    // The box of the model must be the same with and without the others, for the two pictures
    // to be of one view: two triangles that draw nothing hold its corners.
    MeshTriangle corners[2] = {{{-20, -9, -20}, {-20, -9, -20}, {-20, -9, -20}},
                               {{20, 9, 20}, {20, 9, 20}, {20, 9, 20}}};
    MeshView view = meshp_view(p);
    view.yaw = view.pitch = 0;
    usize count = (usize)view.width * (usize)view.height;
    u8 *alone = malloc(count * 4), *among = malloc(count * 4);
    Mesh *mesh = meshp_mesh(corners, 2, (MeshVec){0, 0, 0});
    mesh_add(mesh, near_one.a, near_one.b, near_one.c);
    PROP_CHECK(mesh_render(mesh, &view, alone));
    mesh_free(mesh);
    mesh = meshp_mesh(corners, 2, (MeshVec){0, 0, 0});
    u32 at = prop_u32(p, (u32)all.len);
    bool turned = prop_bool(p);
    for (usize i = 0; i <= all.len; i++) {
        if (i == at)
            mesh_add(mesh, near_one.a, turned ? near_one.c : near_one.b,
                     turned ? near_one.b : near_one.c);
        if (i < all.len) mesh_add(mesh, all.items[i].a, all.items[i].b, all.items[i].c);
    }
    PROP_CHECK(mesh_render(mesh, &view, among));
    for (usize i = 0; i < count; i++) {
        // Where the near one fills the pixel, the pixel is its own.
        if (alone[i * 4 + 3] == 255 && memcmp(alone + i * 4, among + i * 4, 4) != 0)
            prop_fail(p, __FILE__, __LINE__, "pixel %zu shows what is behind", i);
        // And nowhere is there less of the model than with the near one alone.
        PROP_CHECK(among[i * 4 + 3] >= alone[i * 4 + 3]);
    }
    free(alone);
    free(among);
    mesh_free(mesh);
    array_free(&all);
}

// Triangles that share their sides leave no hole between them: a flat shape cut into a fan of
// triangles fills every pixel that is wholly inside it, from wherever it is looked at.
PROP(mesh_prop_faces_that_share_a_side_leave_no_hole, 200) {
    // The corners of the shape on a circle, in order, so that it has no dent.
    u32 sides = prop_range_u32(p, 3, 9);
    u32 angles[9];
    for (u32 i = 0; i < sides; i++) angles[i] = prop_u32(p, 359);
    for (u32 i = 1; i < sides; i++) {
        u32 v = angles[i], j = i;
        for (; j > 0 && angles[j - 1] > v; j--) angles[j] = angles[j - 1];
        angles[j] = v;
    }
    // In a plane through the origin, spanned by two directions that are not along each other.
    f64 ux = 1, uy = (f64)prop_i64(p, -4, 4) / 4, uz = (f64)prop_i64(p, -4, 4) / 4;
    f64 vx = (f64)prop_i64(p, -4, 4) / 4, vy = 1, vz = (f64)prop_i64(p, -4, 4) / 4;
    f64 radius = (f64)prop_range_u32(p, 4, 40);
    MeshVec corner[9];
    for (u32 i = 0; i < sides; i++) {
        f64 a = angles[i] * M_PI / 180, c = cos(a) * radius, s = sin(a) * radius;
        corner[i] =
            (MeshVec){(f32)(c * ux + s * vx), (f32)(c * uy + s * vy), (f32)(c * uz + s * vz)};
    }
    Mesh *mesh = mesh_new();
    for (u32 i = 1; i + 1 < sides; i++) mesh_add(mesh, corner[0], corner[i], corner[i + 1]);
    MeshView view = meshp_view(p);
    prop_note(p, "%u sides, yaw %g pitch %g scale %g at %g %g in %d x %d", sides, view.yaw,
              view.pitch, view.scale, view.cx, view.cy, view.width, view.height);
    usize count = (usize)view.width * (usize)view.height;
    u8 *rgba = malloc(count * 4);
    PROP_CHECK(mesh_render(mesh, &view, rgba));
    MeshPoint at[9];
    MeshVec center = mesh_center(mesh);
    for (u32 i = 0; i < sides; i++) at[i] = mesh_project(&view, center, corner[i]);
    // Which way the corners turn in the picture: the same for every side, in a shape without
    // a dent.
    f64 turn = 0;
    for (u32 i = 0; i < sides; i++) {
        const MeshPoint *a = &at[i], *b = &at[(i + 1) % sides];
        turn += a->x * b->y - b->x * a->y;
    }
    for (int y = 0; y < view.height && turn != 0; y++) {
        for (int x = 0; x < view.width; x++) {
            // Inside by a hundredth of a pixel at its four corners: not on the shape's edge.
            bool inside = true;
            for (u32 i = 0; i < sides && inside; i++) {
                const MeshPoint *a = &at[i], *b = &at[(i + 1) % sides];
                f64 len = hypot(b->x - a->x, b->y - a->y);
                for (int k = 0; k < 4 && inside; k++) {
                    f64 px = x + (k & 1), py = y + (k >> 1);
                    f64 side = ((b->x - a->x) * (py - a->y) - (b->y - a->y) * (px - a->x)) *
                               (turn < 0 ? -1 : 1);
                    inside = side > 0.01 * len;
                }
            }
            if (inside && rgba[((usize)y * (usize)view.width + (usize)x) * 4 + 3] != 255)
                prop_fail(p, __FILE__, __LINE__, "pixel %d %d inside the shape has alpha %d", x, y,
                          rgba[((usize)y * (usize)view.width + (usize)x) * 4 + 3]);
        }
    }
    free(rgba);
    mesh_free(mesh);
}

// --- the accessibility tree ---------------------------------------------------------------

#include "a11y/a11y.h"

// A tree of groups, buttons, rows and texts drawn from p: what a frame of a window declares.
// Ids come from a small set of keys under each parent, as the drawing code derives them.
static void a11y_prop_tree(Prop *p, A11yTree *t) {
    a11y_tree_clear(t);
    u32 steps = 0;
    while (prop_more(p, &steps, 12, 40)) {
        if (t->depth && prop_chance(p, 20)) {
            a11y_pop(t);
            continue;
        }
        static const char *const labels[] = {"", "Commit", "Push", "a.c", "src", "Find"};
        Str label = prop_one_of(p, labels, ARRAY_LEN(labels));
        u64 id = a11y_id(a11y_scope(t), prop_one_of(p, labels, ARRAY_LEN(labels)));
        A11yRole role = (A11yRole)prop_pick(p, A11Y_ROLE_COUNT);
        A11yRect rect = {(f32)prop_u32(p, 50), (f32)prop_u32(p, 50), (f32)prop_u32(p, 30),
                         (f32)prop_u32(p, 30)};
        A11yNode *n = a11y_add(t, id, role, label, rect);
        n->state = (u16)prop_u32(p, 0x3ff);
        n->actions = (u16)prop_u32(p, 0x3f);
        n->index = prop_u32(p, 3);
        u64 nid = n->id;
        if (prop_chance(p, 15)) {
            Str text = prop_utf8(p, 60);
            Rope rope = rope_from_str(text);
            A11yText *x = a11y_set_text(t, n, &rope);
            rope_free(&rope);
            x->head = prop_u32(p, (u32)text.len);
            x->anchor = prop_u32(p, (u32)text.len);
            x->edits = prop_u32(p, 2);
        }
        if (prop_chance(p, 40)) a11y_push(t, nid);
    }
    if (t->nodes.len && prop_bool(p)) t->focus = t->nodes.items[prop_pick(p, (u32)t->nodes.len)].id;
}

PROP(a11y_prop_events_turn_the_old_tree_into_the_new, 300) {
    A11yTree *old = a11y_tree_new(), *now = a11y_tree_new();
    a11y_prop_tree(p, old);
    a11y_prop_tree(p, now);
    A11yEvents ev = {0};
    a11y_diff(old, now, &ev);
    prop_note(p, "%zu nodes, then %zu, %zu events", old->nodes.len, now->nodes.len, ev.len);
    a11y_apply(old, ev.items, (u32)ev.len);
    PROP_CHECK(a11y_tree_equal(old, now));
    // Nothing is said about a frame that changed nothing.
    array_clear(&ev);
    a11y_diff(now, now, &ev);
    PROP_CHECK_EQ(ev.len, 0);
    array_free(&ev);
    a11y_tree_free(old);
    a11y_tree_free(now);
}

// A frame's declarations, kept so the same frame can be declared again.
typedef struct A11yPropDecl {
    bool pop, push;
    Str key, label;
} A11yPropDecl;

static void a11y_prop_play(A11yTree *t, const A11yPropDecl *d, u32 n) {
    a11y_tree_clear(t);
    for (u32 i = 0; i < n; i++) {
        if (d[i].pop) {
            a11y_pop(t);
            continue;
        }
        A11yNode *node =
            a11y_add(t, a11y_id(a11y_scope(t), d[i].key), A11Y_BUTTON, d[i].label, (A11yRect){0});
        if (d[i].push) a11y_push(t, node->id);
    }
}

PROP(a11y_prop_ids_are_unique_and_stable, 300) {
    static const char *const keys[] = {"Commit", "Push", "a.c", "src"};
    A11yPropDecl d[40];
    u32 n = 0;
    while (n < ARRAY_LEN(d) && prop_more(p, &n, 14, 40)) {
        u32 i = n - 1;
        d[i] = (A11yPropDecl){.pop = prop_chance(p, 20), .push = prop_chance(p, 40)};
        d[i].key = prop_one_of(p, keys, ARRAY_LEN(keys));
        d[i].label = d[i].key;
    }
    A11yTree *a = a11y_tree_new(), *b = a11y_tree_new();
    a11y_prop_play(a, d, n);
    a11y_prop_play(b, d, n);
    PROP_CHECK_EQ(a->index.len, a->nodes.len);
    PROP_CHECK_EQ(a->nodes.len, b->nodes.len);
    for (usize i = 0; i < a->nodes.len; i++) {
        PROP_CHECK(a->nodes.items[i].id != 0);
        u64 at;
        PROP_CHECK(map_get(&a->index, a->nodes.items[i].id, &at) && at == i);
        if (i < b->nodes.len) PROP_CHECK_EQ(a->nodes.items[i].id, b->nodes.items[i].id);
    }
    a11y_tree_free(a);
    a11y_tree_free(b);
}

PROP(a11y_prop_unlabeled_matches_a_plain_scan, 300) {
    A11yTree *t = a11y_tree_new();
    a11y_prop_tree(p, t);
    u64 ids[64];
    u32 n = a11y_unlabeled(t, ids, 64), want = 0;
    for (usize i = 0; i < t->nodes.len; i++) {
        const A11yNode *x = &t->nodes.items[i];
        bool reachable = (x->actions & (A11Y_PRESS | A11Y_FOCUS)) && !(x->state & A11Y_DISABLED);
        if (reachable && !x->label.len && x->text < 0) {
            if (want < 64) PROP_CHECK_EQ(ids[want], x->id);
            want++;
        }
    }
    PROP_CHECK_EQ(n, MIN(want, 64));
    a11y_tree_free(t);
}

PROP(a11y_prop_offsets_convert_both_ways, 400) {
    Str text = prop_utf8(p, 300);
    A11yTree *t = a11y_tree_new();
    Rope rope = rope_from_str(text);
    A11yNode *n = a11y_add(t, 1, A11Y_TEXT_AREA, S("t"), (A11yRect){0});
    A11yText *x = a11y_set_text(t, n, &rope);
    rope_free(&rope);
    // A plain model: walk the text, counting units at every code point boundary.
    u32 utf16 = 0, chars = 0;
    for (usize i = 0; i <= text.len; i++) {
        bool boundary = i == text.len || ((u8)text.ptr[i] & 0xC0) != 0x80;
        if (!boundary) {
            // Inside a code point: back to its start.
            u32 start = (u32)i;
            while (start > 0 && ((u8)text.ptr[start] & 0xC0) == 0x80) start--;
            PROP_CHECK_EQ(a11y_text_to_units(x, A11Y_UTF16, (u32)i),
                          a11y_text_to_units(x, A11Y_UTF16, start));
            continue;
        }
        PROP_CHECK_EQ(a11y_text_to_units(x, A11Y_UTF16, (u32)i), utf16);
        PROP_CHECK_EQ(a11y_text_to_units(x, A11Y_CHARS, (u32)i), chars);
        PROP_CHECK_EQ(a11y_text_to_bytes(x, A11Y_UTF16, utf16), i);
        PROP_CHECK_EQ(a11y_text_to_bytes(x, A11Y_CHARS, chars), i);
        if (i == text.len) break;
        u8 b = (u8)text.ptr[i];
        utf16 += b >= 0xF0 ? 2 : 1;
        chars++;
    }
    PROP_CHECK_EQ(a11y_text_length(x, A11Y_UTF16), utf16);
    PROP_CHECK_EQ(a11y_text_length(x, A11Y_CHARS), chars);
    // A range read is the model's slice.
    u32 a = prop_u32(p, utf16 + 2), len = prop_u32(p, utf16 + 2);
    u32 ba = a11y_text_to_bytes(x, A11Y_UTF16, a);
    u32 bb = a11y_text_to_bytes(x, A11Y_UTF16, a + len);
    PROP_CHECK_STR(a11y_text_range(x, A11Y_UTF16, a, len, prop_arena(p)), str_sub(text, ba, bb));
    a11y_tree_free(t);
}

PROP(a11y_prop_any_request_is_answered_or_refused, 300) {
    A11yTree *t = a11y_tree_new();
    a11y_prop_tree(p, t);
    A11yRequest req = {
        .kind = (u8)prop_u32(p, A11Y_REQ_COUNT + 1),
        .id = t->nodes.len && prop_bool(p) ? t->nodes.items[prop_pick(p, (u32)t->nodes.len)].id
                                           : prop_u64(p, UINT64_MAX),
        .start = prop_bool(p) ? prop_u32(p, 80) : (u32)prop_u64(p, UINT32_MAX),
        .len = prop_bool(p) ? prop_u32(p, 80) : (u32)prop_u64(p, UINT32_MAX),
        .value = prop_bool(p) ? prop_utf8(p, 20) : prop_bytes(p, 20),
    };
    A11yResolved r;
    const char *why = NULL;
    if (a11y_request_resolve(t, prop_bool(p) ? A11Y_UTF16 : A11Y_CHARS, &req, &r, &why)) {
        PROP_CHECK(r.node && r.node->id == req.id);
        if (r.text) PROP_CHECK(r.start <= r.end && r.end <= rope_len(&r.text->rope));
        if (req.kind == A11Y_REQ_SET_VALUE) PROP_CHECK(utf8_valid(r.value));
    } else {
        PROP_CHECK(why != NULL);
    }
    a11y_tree_free(t);
}

// --- coverage -------------------------------------------------------------------------------

#include "workspace/coverage.h"

// A report of up to four files, from paths that share folders. A branch is named by its index
// and a function's line follows from its name, as in reports of one program.
static void coverage_gen(Prop *p, CoverageReport *r) {
    static const char *const k_paths[] = {"a.c", "src/b.c", "src/util/c.c", "lib/d.c"};
    coverage_report_init(r);
    CoverageReport raw;
    coverage_report_init(&raw);
    u32 files = 0;
    while (prop_more(p, &files, 2, 4)) {
        CoverageFile f = {.path = str_from_cstr(k_paths[prop_pick(p, ARRAY_LEN(k_paths))])};
        u32 lines = 0;
        while (prop_more(p, &lines, 6, 20)) {
            CoverageLine l = {.line = 1 + prop_u32(p, 30)};
            l.hits = prop_chance(p, 5) ? UINT64_MAX - prop_u64(p, 3) : prop_u64(p, 4);
            array_push(&f.lines, l);
            u32 branches = prop_chance(p, 30) ? prop_u32(p, 3) : 0;
            for (u32 i = 0; i < branches; i++) {
                CoverageBranch b = {l.line, i, prop_u64(p, 2), str_fmt(raw.arena, "%u", i)};
                array_push(&f.branches, b);
            }
        }
        u32 fns = 0;
        while (prop_more(p, &fns, 1, 3)) {
            u32 k = prop_u32(p, 4);
            CoverageFunction fn = {str_fmt(raw.arena, "fn_%u(int, char)", k), 10 * k + 1,
                                   prop_u64(p, 3)};
            array_push(&f.functions, fn);
        }
        array_push(&raw.files, f);
    }
    coverage_merge(r, &raw); // records in order, as a parser leaves them
    coverage_report_free(&raw);
}

PROP(coverage_prop_lcov_round_trip, 300) {
    Arena *arena = prop_arena(p);
    CoverageReport r, back;
    coverage_gen(p, &r);
    coverage_report_init(&back);
    Str lcov = coverage_write_lcov(&r, arena), error = S("");
    prop_note(p, "%.*s", STR_ARG(lcov));
    bool parsed = r.files.len ? coverage_parse_lcov(lcov, &back, &error) : true;
    PROP_CHECK(parsed);
    PROP_CHECK_EQ(back.files.len, r.files.len);
    for (usize i = 0; parsed && i < r.files.len && i < back.files.len; i++) {
        const CoverageFile *a = &r.files.items[i], *b = &back.files.items[i];
        PROP_CHECK_STR(a->path, b->path);
        PROP_CHECK_EQ(a->lines.len, b->lines.len);
        for (usize k = 0; k < a->lines.len && k < b->lines.len; k++)
            PROP_CHECK(!memcmp(&a->lines.items[k], &b->lines.items[k], sizeof(CoverageLine)));
        PROP_CHECK_EQ(a->branches.len, b->branches.len);
        for (usize k = 0; k < a->branches.len && k < b->branches.len; k++) {
            PROP_CHECK_EQ(a->branches.items[k].line, b->branches.items[k].line);
            PROP_CHECK_EQ(a->branches.items[k].index, b->branches.items[k].index);
            PROP_CHECK_EQ(a->branches.items[k].hits, b->branches.items[k].hits);
            PROP_CHECK_STR(a->branches.items[k].name, b->branches.items[k].name);
        }
        PROP_CHECK_EQ(a->functions.len, b->functions.len);
        for (usize k = 0; k < a->functions.len && k < b->functions.len; k++) {
            PROP_CHECK_STR(a->functions.items[k].name, b->functions.items[k].name);
            PROP_CHECK_EQ(a->functions.items[k].line, b->functions.items[k].line);
            PROP_CHECK_EQ(a->functions.items[k].hits, b->functions.items[k].hits);
        }
    }
    coverage_report_free(&back);
    coverage_report_free(&r);
}

PROP(coverage_prop_merge_commutative_and_associative, 300) {
    Arena *arena = prop_arena(p);
    CoverageReport in[3];
    for (int i = 0; i < 3; i++) coverage_gen(p, &in[i]);
    // (a + b) + c against c + (b + a), compared as the LCOV each writes.
    CoverageReport left, ba, right;
    coverage_report_init(&left);
    coverage_merge(&left, &in[0]);
    coverage_merge(&left, &in[1]);
    coverage_merge(&left, &in[2]);
    coverage_report_init(&ba);
    coverage_merge(&ba, &in[1]);
    coverage_merge(&ba, &in[0]);
    coverage_report_init(&right);
    coverage_merge(&right, &in[2]);
    coverage_merge(&right, &ba);
    PROP_CHECK_STR(coverage_write_lcov(&left, arena), coverage_write_lcov(&right, arena));
    // A line is covered in the merge exactly when one of the reports covered it.
    for (usize f = 0; f < left.files.len; f++) {
        const CoverageFile *m = &left.files.items[f];
        for (usize k = 0; k < m->lines.len; k++) {
            bool any = false;
            for (int i = 0; i < 3; i++) {
                const CoverageFile *src = coverage_find(&in[i], m->path);
                const CoverageLine *l = src ? coverage_line(src, m->lines.items[k].line) : NULL;
                any |= l && l->hits > 0;
            }
            PROP_CHECK_EQ(m->lines.items[k].hits > 0, any);
        }
    }
    for (int i = 0; i < 3; i++) coverage_report_free(&in[i]);
    coverage_report_free(&left);
    coverage_report_free(&ba);
    coverage_report_free(&right);
}

PROP(coverage_prop_summary_agrees_with_naive_count, 300) {
    CoverageReport r;
    coverage_gen(p, &r);
    CoverageSummary s = {0};
    coverage_summary(&r, &s);
    PROP_CHECK(s.len >= 1 && s.items[0].path.len == 0);
    for (usize i = 0; i < s.len; i++) {
        const CoverageSummaryRow *row = &s.items[i];
        if (i) PROP_CHECK(str_cmp(s.items[i - 1].path, row->path) < 0);
        CoverageTotals want = {0};
        for (usize f = 0; f < r.files.len; f++) {
            Str path = r.files.items[f].path;
            bool in = !row->path.len || str_eq(path, row->path) ||
                      (str_starts_with(path, row->path) && path.ptr[row->path.len] == '/');
            if (!in) continue;
            for (usize k = 0; k < r.files.items[f].lines.len; k++) {
                const CoverageLine *l = &r.files.items[f].lines.items[k];
                want.lines++;
                want.covered += l->hits > 0;
                want.branches += l->branches;
                want.taken += l->taken;
            }
        }
        PROP_CHECK_EQ(row->totals.lines, want.lines);
        PROP_CHECK_EQ(row->totals.covered, want.covered);
        PROP_CHECK_EQ(row->totals.branches, want.branches);
        PROP_CHECK_EQ(row->totals.taken, want.taken);
        PROP_CHECK(coverage_summary_find(&s, row->path) == row);
    }
    array_free(&s);
    coverage_report_free(&r);
}

PROP(coverage_prop_anchors_follow_edits, 300) {
    Arena *arena = prop_arena(p);
    // Lines named by number, so a mark's line can be told by its text.
    u32 count = 3 + prop_u32(p, 10);
    Str text = S(""), report = S("SF:a.c\n");
    bool marked[16] = {0}, alive[16] = {0};
    for (u32 i = 0; i < count; i++) {
        text = str_fmt(arena, "%.*sL%u\n", STR_ARG(text), i);
        if (prop_bool(p)) {
            marked[i] = alive[i] = true;
            report = str_fmt(arena, "%.*sDA:%u,%u\n", STR_ARG(report), i + 1, i % 3);
        }
    }
    CoverageReport r;
    coverage_report_init(&r);
    Str error;
    bool ok = coverage_parse_lcov(str_fmt(arena, "%.*sDA:99,1\n", STR_ARG(report)), &r, &error);
    PROP_CHECK(ok);
    Buffer *buf = buf_new(1, text);
    CoverageMarks m = {0};
    coverage_marks_attach(&m, buf, coverage_find(&r, S("a.c")));
    u32 steps = 0;
    while (prop_more(p, &steps, 8, 24)) {
        const Rope *now = buf_text(buf);
        u32 len = rope_len(now);
        bool insert = prop_bool(p);
        u32 s = prop_u32(p, len), e = insert ? s : prop_range_u32(p, s, MIN(len, s + 6));
        Str put = insert ? prop_from(p, S("xy\n"), 4) : S("");
        if (insert && !put.len) put = S("x");
        bool touch_ok = insert && str_find_char(put, '\n') == STR_NPOS;
        // Each marked line alive now is clear of the edit, or plainly changed by it.
        bool apply = true;
        bool touched[16] = {0};
        for (u32 i = 0; i < count; i++) {
            if (!alive[i]) continue;
            const CoverageMark *mk = NULL;
            for (usize k = 0; k < m.items.len; k++)
                if (m.items.items[k].line.line == i + 1) mk = &m.items.items[k];
            if (!mk) continue;
            u32 ls = rope_line_start(now, mk->row), le = rope_line_end(now, mk->row);
            bool clear = insert ? (s + 1 <= ls || s > le) : (e < ls || s > le);
            if (clear) continue;
            if (touch_ok && s >= ls && s <= le)
                touched[i] = true;
            else
                apply = false;
        }
        if (!apply) continue;
        prop_note(p, "%s at %u..%u \"%.*s\"", insert ? "insert" : "delete", s, e, STR_ARG(put));
        buf_edit(buf, s, e, put);
        coverage_marks_refresh(&m);
        for (u32 i = 0; i < count; i++)
            if (touched[i]) alive[i] = false;
    }
    coverage_marks_refresh(&m);
    // Exactly the lines never touched keep their marks, each on its own text.
    u32 want = 0;
    for (u32 i = 0; i < count; i++) want += alive[i];
    PROP_CHECK_EQ(m.items.len, want);
    const Rope *now = buf_text(buf);
    for (usize k = 0; k < m.items.len; k++) {
        const CoverageMark *mk = &m.items.items[k];
        u32 i = mk->line.line - 1;
        PROP_CHECK(i < count && marked[i] && alive[i]);
        u32 ls = rope_line_start(now, mk->row), le = rope_line_end(now, mk->row);
        char got[32] = {0};
        if (le - ls < sizeof got) rope_read(now, ls, le, got);
        PROP_CHECK_STR(str_from_cstr(got), str_fmt(arena, "L%u", i));
        if (k) PROP_CHECK(m.items.items[k - 1].row < mk->row);
        PROP_CHECK(coverage_marks_on_row(&m, mk->row) == mk);
    }
    coverage_marks_free(&m);
    buf_free(buf);
    coverage_report_free(&r);
}

// --- D-Bus and AT-SPI -----------------------------------------------------------------

#include "a11y/atspi.h"
#include "a11y/dbus.h"

// A message with any fields and any values written in order survives encoding, and the
// values are read back as written wherever the message lands in a stream.
PROP(dbus_prop_messages_and_values_survive_encoding, 300) {
    ByteBuf body = {0}, out = {0};
    char sig[64];
    u32 n = 0, kinds[60];
    u64 values[60];
    Str texts[60];
    while (n < 60 && prop_more(p, &n, 8, 60)) {
        u32 i = n - 1, kind = kinds[i] = prop_pick(p, 6);
        values[i] = prop_u64(p, UINT32_MAX);
        texts[i] = prop_utf8(p, 20);
        sig[i] = "ybnuis"[kind];
        if (kind == 0) dbus_put_byte(&body, (u8)values[i]);
        if (kind == 1) dbus_put_bool(&body, values[i] & 1);
        if (kind == 2) dbus_put_i16(&body, (i16)values[i]);
        if (kind == 3) dbus_put_u32(&body, (u32)values[i]);
        if (kind == 4) dbus_put_i32(&body, (i32)values[i]);
        if (kind == 5) dbus_put_str(&body, texts[i]);
    }
    sig[n] = 0;
    DbusMsg m = {.type = (u8)(1 + prop_pick(p, 4)),
                 .flags = prop_bool(p) ? DBUS_NO_REPLY : 0,
                 .serial = 1 + prop_u32(p, 1000),
                 .reply_serial = prop_u32(p, 5),
                 .path = prop_from(p, S("/abc"), 12),
                 .interface = prop_from(p, S(".abc"), 12),
                 .member = prop_from(p, S("Gets"), 8),
                 .destination = prop_from(p, S(":1.9"), 6),
                 .signature = str_from_cstr(sig),
                 .body = {(const char *)body.items, body.len}};
    u32 before = prop_u32(p, 3);
    for (u32 i = 0; i < before; i++) dbus_encode(&out, &m);
    usize at = out.len;
    dbus_encode(&out, &m);
    DbusMsg got;
    usize used;
    PROP_CHECK_EQ(dbus_decode((Str){(const char *)out.items + at, out.len - at}, &got, &used), 1);
    PROP_CHECK_EQ(used, out.len - at);
    PROP_CHECK_EQ(got.type, m.type);
    PROP_CHECK_EQ(got.flags, m.flags);
    PROP_CHECK_EQ(got.serial, m.serial);
    PROP_CHECK_EQ(got.reply_serial, m.reply_serial);
    PROP_CHECK_STR(got.path, m.path);
    PROP_CHECK_STR(got.interface, m.interface);
    PROP_CHECK_STR(got.member, m.member);
    PROP_CHECK_STR(got.destination, m.destination);
    PROP_CHECK_STR(got.signature, m.signature);
    DbusReader r = dbus_reader(&got);
    for (u32 i = 0; i < n; i++) {
        if (kinds[i] == 0) PROP_CHECK_EQ(dbus_get_byte(&r), (u8)values[i]);
        if (kinds[i] == 1) PROP_CHECK_EQ(dbus_get_bool(&r), (bool)(values[i] & 1));
        if (kinds[i] == 2) {
            DbusReader skip = r;
            PROP_CHECK(dbus_skip(&skip, S("n")));
            PROP_CHECK(dbus_skip(&r, S("n")));
        }
        if (kinds[i] == 3) PROP_CHECK_EQ(dbus_get_u32(&r), (u32)values[i]);
        if (kinds[i] == 4) PROP_CHECK_EQ(dbus_get_i32(&r), (i32)values[i]);
        if (kinds[i] == 5) PROP_CHECK_STR(dbus_get_str(&r), texts[i]);
    }
    PROP_CHECK(!r.bad);
    PROP_CHECK_EQ(r.pos, r.len);
    // The same values are passed over by their signature, to the same place.
    DbusReader s = dbus_reader(&got);
    PROP_CHECK(dbus_skip(&s, got.signature));
    PROP_CHECK_EQ(s.pos, s.len);
    array_free(&body);
    array_free(&out);
}

// Any bytes are a message, the start of one, or refused; a message read never reaches
// outside them, and its values are passed over or refused the same way.
PROP(dbus_prop_any_bytes_are_decoded_or_refused, 500) {
    Str bytes = prop_bytes(p, 120);
    // Often enough the bytes start as a message does.
    ByteBuf in = {0};
    if (prop_chance(p, 70)) {
        ByteBuf body = {0};
        dbus_put_str(&body, prop_utf8(p, 10));
        DbusMsg m = {.type = DBUS_CALL,
                     .serial = 1,
                     .path = S("/a"),
                     .member = S("M"),
                     .signature = S("s"),
                     .body = {(const char *)body.items, body.len}};
        dbus_encode(&in, &m);
        array_free(&body);
        u32 damage = prop_u32(p, 3);
        for (u32 i = 0; i < damage; i++) in.items[prop_pick(p, (u32)in.len)] = (u8)prop_u32(p, 255);
    }
    array_append(&in, bytes.ptr, bytes.len);
    DbusMsg m;
    usize used = 999999;
    int got = dbus_decode((Str){(const char *)in.items, in.len}, &m, &used);
    PROP_CHECK(got == 1 || got == 0 || got == -1);
    if (got == 1) {
        PROP_CHECK(used >= 16 && used <= in.len);
        PROP_CHECK(m.body.ptr + m.body.len == (const char *)in.items + used);
        DbusReader r = dbus_reader(&m);
        bool ok = dbus_skip(&r, m.signature);
        PROP_CHECK_EQ(ok, !r.bad);
        PROP_CHECK(r.pos <= r.len);
    } else {
        PROP_CHECK_EQ(used, 0);
    }
    array_free(&in);
}

// Whatever is asked of whatever object, a call is answered with one message for its caller,
// and the words of a text read by word or by line cover the text without a gap.
PROP(atspi_prop_every_call_is_answered_and_spans_cover_the_text, 300) {
    static const char *const ifaces[] = {
        "org.a11y.atspi.Accessible",   "org.a11y.atspi.Component",
        "org.a11y.atspi.Action",       "org.a11y.atspi.Text",
        "org.a11y.atspi.EditableText", "org.freedesktop.DBus.Properties"};
    static const char *const members[] = {
        "GetRole",  "GetChildren", "GetState",     "GetExtents",     "GrabFocus",
        "DoAction", "GetText",     "GetSelection", "SetCaretOffset", "SetTextContents",
        "Get",      "GetAll",      "Nothing"};
    AtspiApp app = {0};
    int key;
    i32 slot = atspi_window(&app, &key, true);
    A11yTree *t = app.windows[slot].tree;
    a11y_add(t, 1, A11Y_WINDOW, S("w"), (A11yRect){0, 0, 100, 100});
    a11y_push(t, 1);
    A11yNode *n = a11y_add(t, 2, A11Y_TEXT_AREA, S("text"), (A11yRect){0, 0, 100, 50});
    n->actions = (u16)prop_u32(p, 63);
    Str text = prop_utf8(p, 60);
    Rope rope = rope_from_str(text);
    A11yText *x = a11y_set_text(t, n, &rope);
    rope_free(&rope);
    n = a11y_add(t, 3, A11Y_BUTTON, prop_utf8(p, 8), (A11yRect){0, 50, 100, 50});
    n->actions = (u16)prop_u32(p, 63);
    a11y_pop(t);
    Arena *arena = prop_arena(p);

    ByteBuf body = {0}, out = {0};
    u32 args = prop_u32(p, 3);
    for (u32 i = 0; i < args; i++) dbus_put_i32(&body, (i32)prop_i64(p, -3, 80));
    DbusMsg call = {.type = DBUS_CALL,
                    .serial = 1 + prop_u32(p, 50),
                    .path = atspi_path(arena, prop_pick(p, 2), 1 + prop_pick(p, 4)),
                    .interface = prop_one_of(p, ifaces, ARRAY_LEN(ifaces)),
                    .member = prop_one_of(p, members, ARRAY_LEN(members)),
                    .sender = S(":1.4"),
                    .body = {(const char *)body.items, body.len}};
    AtspiRequest request;
    atspi_call(&app, &call, &out, &request, arena);
    DbusMsg reply;
    usize used;
    PROP_CHECK_EQ(dbus_decode((Str){(const char *)out.items, out.len}, &reply, &used), 1);
    PROP_CHECK_EQ(used, out.len);
    PROP_CHECK_EQ(reply.reply_serial, call.serial);
    PROP_CHECK_STR(reply.destination, S(":1.4"));
    PROP_CHECK(reply.type == DBUS_RETURN || reply.type == DBUS_ERROR);
    DbusReader r = dbus_reader(&reply);
    PROP_CHECK(dbus_skip(&r, reply.signature));
    PROP_CHECK_EQ(r.pos, r.len);
    // What is asked to be done is asked of a node that is there and takes it.
    if (request.window) {
        const A11yNode *target = a11y_find(t, request.req.id);
        PROP_CHECK(request.window == &key);
        PROP_CHECK(target != NULL);
        PROP_CHECK_EQ(reply.type, DBUS_RETURN);
    }

    // Spans, by word (1) and by line (3): from 0, each starts where the last ended.
    u32 total = a11y_text_length(x, A11Y_CHARS);
    for (u32 granularity = 1; granularity <= 3; granularity += 2) {
        u32 at = 0, guard = 0;
        while (at < total && guard++ < 200) {
            array_clear(&body);
            array_clear(&out);
            dbus_put_i32(&body, (i32)at);
            dbus_put_u32(&body, granularity);
            DbusMsg span = {.type = DBUS_CALL,
                            .serial = 9,
                            .path = atspi_path(arena, 0, 2),
                            .interface = S("org.a11y.atspi.Text"),
                            .member = S("GetStringAtOffset"),
                            .body = {(const char *)body.items, body.len}};
            atspi_call(&app, &span, &out, &request, arena);
            if (dbus_decode((Str){(const char *)out.items, out.len}, &reply, &used) != 1) break;
            r = dbus_reader(&reply);
            Str piece = dbus_get_str(&r);
            u32 start = (u32)dbus_get_i32(&r), end = (u32)dbus_get_i32(&r);
            PROP_CHECK_EQ(start, at);
            PROP_CHECK(end > start && end <= total);
            PROP_CHECK_EQ(utf8_count(piece), end - start);
            PROP_CHECK_STR(piece, a11y_text_range(x, A11Y_CHARS, start, end - start, arena));
            if (end <= start) break;
            at = end;
        }
        PROP_CHECK_EQ(at, total);
    }
    array_free(&body);
    array_free(&out);
    atspi_free(&app);
}

// The address of a bus written with any path, escaped or not, is read back as that path.
PROP(dbus_prop_address_paths_are_read_back, 300) {
    Str path = prop_from(p, S("/abc -_.%,;="), 30);
    if (!prop_assume(p, path.len > 0)) return;
    Arena *arena = prop_arena(p);
    Str escaped = S("");
    for (usize i = 0; i < path.len; i++) {
        char c = path.ptr[i];
        bool plain = (c >= 'a' && c <= 'z') || c == '/' || c == '-' || c == '_' || c == '.';
        if (plain && prop_chance(p, 80))
            escaped = str_fmt(arena, "%.*s%c", STR_ARG(escaped), c);
        else
            escaped = str_fmt(arena, "%.*s%%%02x", STR_ARG(escaped), (unsigned char)c);
    }
    static const char *const before[] = {"", "tcp:host=h,port=1;", "unix:abstract=/x;",
                                         "unix:guid=1,"};
    Str head = prop_one_of(p, before, ARRAY_LEN(before));
    bool in_entry = str_ends_with(head, S(","));
    Str address =
        str_fmt(arena, "%.*s%spath=%.*s%s", STR_ARG(head),
                in_entry ? "" : "unix:", STR_ARG(escaped), prop_bool(p) ? ",guid=00" : "");
    char got[64];
    PROP_CHECK(dbus_address_path(address, got, sizeof got));
    PROP_CHECK_STR(str_from_cstr(got), path);
    // A buffer one byte too small is refused rather than cut.
    PROP_CHECK(!dbus_address_path(address, got, path.len));
}

// --- the web: site rules, the browser's pipe, snapshots, searches -----------------------------

#include "ai/web.h"
#include "browser/browser.h"
#include "browser/cdp.h"
#include "browser/search.h"
#include "browser/site_rules.h"
#include "browser/snapshot.h"

// A host name of one to four short labels.
static Str prop_host(Prop *p) {
    Arena *arena = prop_arena(p);
    Str host = S("");
    u32 labels = prop_range_u32(p, 1, 4);
    for (u32 i = 0; i < labels; i++) {
        Str label = prop_from(p, S("abcxyz019"), 5);
        if (!label.len) label = S("a");
        host = str_fmt(arena, "%.*s%s%.*s", STR_ARG(host), i ? "." : "", STR_ARG(label));
    }
    // A last label of digits alone would make it an address.
    return str_fmt(arena, "%.*s.org", STR_ARG(host));
}

// A rule written from its parts reads back as those parts, and as the same text.
PROP(site_prop_a_rule_written_reads_back_the_same, 300) {
    Arena *arena = prop_arena(p);
    Str host = prop_host(p);
    bool under = prop_bool(p);
    u32 port = prop_bool(p) ? prop_range_u32(p, 1, 65535) : 0;
    Str path = S("");
    u32 parts = prop_u32(p, 3);
    for (u32 i = 0; i < parts; i++) {
        Str part = prop_from(p, S("abc-_9"), 6);
        if (!part.len) part = S("p");
        path = str_fmt(arena, "%.*s/%.*s", STR_ARG(path), STR_ARG(part));
    }
    Str text = str_fmt(arena, "%s%.*s", under ? "*." : "", STR_ARG(host));
    if (port) text = str_fmt(arena, "%.*s:%u", STR_ARG(text), port);
    text = str_fmt(arena, "%.*s%.*s", STR_ARG(text), STR_ARG(path));
    prop_note(p, "rule %.*s", STR_ARG(text));
    SiteRule rule, again;
    PROP_CHECK(site_rule_parse(text, &rule));
    PROP_CHECK_STR(str_from_cstr(rule.host), host);
    PROP_CHECK_EQ(rule.subdomains, under);
    PROP_CHECK_EQ(rule.port, port);
    PROP_CHECK_STR(str_from_cstr(rule.path), path);
    Str printed = site_rule_print(arena, &rule);
    PROP_CHECK_STR(printed, text);
    PROP_CHECK(site_rule_parse(printed, &again));
    PROP_CHECK_STR(site_rule_print(arena, &again), printed);
}

// "*.host" names the host and every name under it and no other; "host" names it alone. The
// model is a comparison of the labels.
PROP(site_prop_a_rule_of_subdomains_matches_the_names_under_it_alone, 400) {
    Arena *arena = prop_arena(p);
    Str host = prop_host(p);
    static const char *const k_how[] = {"same", "under", "beside", "glued", "above", "other"};
    u32 how = prop_pick(p, ARRAY_LEN(k_how));
    Str asked = host;
    if (how == 1) asked = str_fmt(arena, "%.*s.%.*s", STR_ARG(prop_host(p)), STR_ARG(host));
    if (how == 2) asked = str_fmt(arena, "x%.*s", STR_ARG(host)); // another first label
    if (how == 3) asked = str_fmt(arena, "evil%.*s", STR_ARG(host));
    if (how == 4) asked = str_sub(host, MIN(str_find_char(host, '.') + 1, host.len), host.len);
    if (how == 5) asked = str_fmt(arena, "%.*s.net", STR_ARG(host));
    prop_note(p, "%s: rule for %.*s, asked %.*s", k_how[how], STR_ARG(host), STR_ARG(asked));
    SiteUrl u;
    const char *error = NULL;
    if (!prop_assume(p,
                     site_url_parse(str_fmt(arena, "https://%.*s/a", STR_ARG(asked)), &u, &error)))
        return;
    bool same = str_eq(asked, host);
    bool under = asked.len > host.len + 1 && str_ends_with(asked, host) &&
                 asked.ptr[asked.len - host.len - 1] == '.';
    SiteRule exact, wide;
    PROP_CHECK(site_rule_parse(host, &exact));
    PROP_CHECK(site_rule_parse(str_fmt(arena, "*.%.*s", STR_ARG(host)), &wide));
    PROP_CHECK_EQ(site_rule_matches(&exact, &u), same);
    PROP_CHECK_EQ(site_rule_matches(&wide, &u), same || under);
}

// Whatever rules there are: a deny rule wins over an allow rule, and where allow rules do not
// apply (a folder nobody trusted) nothing is allowed.
PROP(site_prop_a_denied_site_is_never_allowed, 300) {
    Arena *arena = prop_arena(p);
    SiteRules rules = {0};
    Str hosts[4];
    for (u32 i = 0; i < 4; i++) hosts[i] = prop_host(p);
    u32 count = 0;
    bool denied[4] = {false}, allowed[4] = {false};
    while (prop_more(p, &count, 4, 10)) {
        u32 which = prop_pick(p, 4);
        bool deny = prop_bool(p);
        site_rules_add(&rules, deny, hosts[which]); // false for one that is there already
        // Two of the names drawn may be the same name.
        for (u32 i = 0; i < 4; i++)
            if (str_eq(hosts[i], hosts[which])) *(deny ? &denied[i] : &allowed[i]) = true;
    }
    for (u32 i = 0; i < 4; i++) {
        SiteUrl u;
        const char *error = NULL;
        PROP_CHECK(site_url_parse(str_fmt(arena, "https://%.*s/", STR_ARG(hosts[i])), &u, &error));
        SiteVerdict trusted = site_rules_check(&rules, &u, true, NULL);
        SiteVerdict untrusted = site_rules_check(&rules, &u, false, NULL);
        PROP_CHECK_EQ(trusted, denied[i] ? SITE_DENIED : allowed[i] ? SITE_ALLOWED : SITE_ASK);
        PROP_CHECK_EQ(untrusted, denied[i] ? SITE_DENIED : SITE_ASK);
    }
    site_rules_free(&rules);
}

// An address that is read prints as one that reads back as the same address.
PROP(site_prop_an_address_printed_reads_back_the_same, 400) {
    Arena *arena = prop_arena(p);
    Str host = prop_host(p);
    Str path = prop_from(p, S("ab/.%2Fc-_~"), 24);
    Str query = prop_bool(p) ? prop_from(p, S("a=b&c%20"), 10) : S("");
    Str text = str_fmt(arena, "%s://%.*s", prop_bool(p) ? "https" : "http", STR_ARG(host));
    if (prop_bool(p)) text = str_fmt(arena, "%.*s:%u", STR_ARG(text), prop_range_u32(p, 1, 65535));
    text = str_fmt(arena, "%.*s/%.*s", STR_ARG(text), STR_ARG(path));
    if (query.len) text = str_fmt(arena, "%.*s?%.*s", STR_ARG(text), STR_ARG(query));
    prop_note(p, "address %.*s", STR_ARG(text));
    SiteUrl *first = arena_alloc(arena, SiteUrl), *second = arena_alloc(arena, SiteUrl);
    const char *error = NULL;
    if (!prop_assume(p, site_url_parse(text, first, &error))) return;
    Str printed = site_url_print(arena, first);
    PROP_CHECK(site_url_parse(printed, second, &error));
    PROP_CHECK_STR(site_url_print(arena, second), printed);
    PROP_CHECK_STR(str_from_cstr(second->host), str_from_cstr(first->host));
    PROP_CHECK_EQ(second->port, first->port);
    PROP_CHECK_STR(str_from_cstr(second->path), str_from_cstr(first->path));
    // No part of a path that is read climbs out of it.
    PROP_CHECK(str_find(str_from_cstr(first->path), S("/../")) == STR_NPOS);
    PROP_CHECK(!str_ends_with(str_from_cstr(first->path), S("/..")));
}

// Messages written to the pipe are read back one by one, the same, however the bytes arrive.
PROP(cdp_prop_messages_cut_anywhere_are_read_back_the_same, 300) {
    Arena *arena = prop_arena(p);
    ByteBuf wire = {0};
    u32 ids[12], count = 0;
    Str sessions[12];
    while (prop_more(p, &count, 4, 12)) {
        ids[count - 1] = prop_range_u32(p, 1, 100000);
        sessions[count - 1] = prop_from(p, S("ABC019"), 8);
        Str text = prop_utf8(p, 40);
        ByteBuf params = {0};
        JsonWriter w = json_writer(&params);
        json_begin_object(&w);
        json_key(&w, "text");
        json_write_str(&w, text);
        json_end_object(&w);
        cdp_write(&wire, ids[count - 1], sessions[count - 1], "Page.navigate",
                  (Str){(const char *)params.items, params.len});
        array_free(&params);
    }
    CdpReader reader = {0};
    u32 read = 0;
    for (usize at = 0; at < wire.len;) {
        usize drawn = prop_range_u32(p, 1, 40);
        usize n = MIN(drawn, wire.len - at);
        cdp_reader_feed(&reader, wire.items + at, n);
        at += n;
        Str message;
        while (cdp_reader_next(&reader, &message)) {
            // What is written is a request, which reads as JSON with the id and session given.
            const JsonValue *v = json_parse(arena, str_dup(arena, message), NULL);
            PROP_CHECK(v != NULL);
            if (read < count) {
                PROP_CHECK_EQ((u32)json_int(json_get(v, "id"), 0), ids[read]);
                PROP_CHECK_STR(json_str(json_get(v, "sessionId"), S("")), sessions[read]);
                PROP_CHECK_STR(json_str(json_get(v, "method"), S("")), S("Page.navigate"));
            }
            read++;
        }
    }
    PROP_CHECK_EQ(read, count);
    PROP_CHECK(!reader.broken);
    cdp_reader_free(&reader);
    array_free(&wire);
}

// A snapshot of any tree stays within its bound, every reference written in it resolves to a
// node of the tree, and none resolves once the document is gone.
PROP(snapshot_prop_stays_within_its_bound_and_its_references_resolve, 200) {
    Arena *arena = prop_arena(p);
    static const char *const k_roles[] = {"button",  "link",       "textbox",  "heading",
                                          "generic", "StaticText", "checkbox", "none"};
    u32 nodes = prop_range_u32(p, 1, 40);
    ByteBuf json = {0};
    JsonWriter w = json_writer(&json);
    json_begin_array(&w);
    for (u32 i = 0; i < nodes; i++) {
        json_begin_object(&w);
        json_key(&w, "nodeId");
        json_write_str(&w, str_fmt(arena, "%u", i + 1));
        json_key(&w, "backendDOMNodeId");
        json_write_int(&w, 100 + i);
        json_key(&w, "role");
        json_begin_object(&w);
        json_key(&w, "value");
        json_write_str(&w, i ? prop_one_of(p, k_roles, ARRAY_LEN(k_roles)) : S("RootWebArea"));
        json_end_object(&w);
        json_key(&w, "name");
        json_begin_object(&w);
        json_key(&w, "value");
        json_write_str(&w, prop_utf8(p, 60));
        json_end_object(&w);
        if (prop_chance(p, 15)) {
            json_key(&w, "ignored");
            json_write_bool(&w, true);
        }
        // Children are any nodes: a tree, or something that loops, as a page may send.
        json_key(&w, "childIds");
        json_begin_array(&w);
        u32 children = 0;
        while (prop_more(p, &children, 2, 5))
            json_write_str(&w, str_fmt(arena, "%u",
                                       prop_chance(p, 90) ? prop_range_u32(p, i + 2, nodes + 1)
                                                          : prop_range_u32(p, 1, nodes)));
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    const JsonValue *tree =
        json_parse(arena, str_dup(arena, (Str){(const char *)json.items, json.len}), NULL);
    array_free(&json);
    PROP_CHECK(tree != NULL);
    SnapshotRefs refs = {0};
    usize max = prop_range_u32(p, 200, 3000);
    SnapshotOptions o = {.title = prop_utf8(p, 20), .url = S("http://a.test/"), .max = max};
    Str text;
    const char *error = NULL;
    if (tree && snapshot_text(arena, tree, &o, &refs, &text, &error)) {
        PROP_CHECK(text.len <= max);
        PROP_CHECK(utf8_valid(text));
        u32 found = 0;
        for (usize i = 0; i + 3 < text.len; i++) {
            if (memcmp(text.ptr + i, " [e", 3) != 0) continue;
            usize end = i + 3;
            while (end < text.len && text.ptr[end] >= '0' && text.ptr[end] <= '9') end++;
            if (end == i + 3 || end >= text.len || text.ptr[end] != ']') continue;
            // A name of the page's may hold the same letters: only a reference that was given
            // has to resolve, and one that resolves is a node of this tree.
            u32 node = 0;
            if (snapshot_ref_node(&refs, str_sub(text, i + 2, end), &node)) {
                PROP_CHECK(node >= 100 && node < 100 + nodes);
                found++;
            }
        }
        PROP_CHECK(found <= refs.nodes.len);
        // The page is replaced: what was given for the old one names nothing.
        u32 given = (u32)refs.nodes.len, node = 0;
        snapshot_refs_reset(&refs);
        for (u32 r = 1; r <= given; r++)
            PROP_CHECK(!snapshot_ref_node(&refs, str_fmt(arena, "e%u", r), &node));
    }
    snapshot_refs_free(&refs);
}

// What a query is written as in an address holds nothing but plain letters and %XX, and the
// address of a SearXNG instance it goes into reads as one on that instance.
PROP(web_search_prop_a_query_is_escaped_into_the_address, 300) {
    Arena *arena = prop_arena(p);
    Str query = prop_utf8(p, 60);
    Str escaped = web_search_escape(arena, query);
    for (usize i = 0; i < escaped.len; i++) {
        char c = escaped.ptr[i];
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                     c == '-' || c == '_' || c == '.' || c == '~' || c == '%' || c == '+';
        PROP_CHECK(plain);
    }
    Str url;
    if (!prop_assume(p, query.len > 0 &&
                            web_search_searxng_url(arena, S("http://localhost:8888"), query, &url)))
        return;
    SiteUrl *u = arena_alloc(arena, SiteUrl);
    const char *error = NULL;
    PROP_CHECK(site_url_parse(url, u, &error));
    PROP_CHECK_STR(str_from_cstr(u->host), S("localhost"));
    PROP_CHECK_EQ(u->port, 8888);
    PROP_CHECK(str_find(str_from_cstr(u->query), escaped) != STR_NPOS);
}

// A key reads the same in small and in capital letters, with its modifiers in any order.
PROP(browser_prop_a_key_reads_the_same_however_it_is_written, 300) {
    Arena *arena = prop_arena(p);
    static const char *const k_keys[] = {
        "enter", "escape", "tab", "backspace", "delete",   "space", "up", "down", "left",
        "right", "home",   "end", "pageup",    "pagedown", "f5",    "a",  "z",    "7"};
    static const char *const k_mods[] = {"ctrl", "shift", "alt", "cmd"};
    Str key = prop_one_of(p, k_keys, ARRAY_LEN(k_keys));
    bool with[4];
    for (u32 i = 0; i < 4; i++) with[i] = prop_chance(p, 30);
    Str forward = S(""), backward = S("");
    for (u32 i = 0; i < 4; i++) {
        if (with[i]) forward = str_fmt(arena, "%.*s%s-", STR_ARG(forward), k_mods[i]);
        if (with[3 - i]) backward = str_fmt(arena, "%.*s%s+", STR_ARG(backward), k_mods[3 - i]);
    }
    forward = str_fmt(arena, "%.*s%.*s", STR_ARG(forward), STR_ARG(key));
    backward = str_fmt(arena, "%.*s%.*s", STR_ARG(backward), STR_ARG(key));
    char *upper = str_cstr(arena, backward);
    // A letter alone in capitals is that letter with Shift: the name is left as it is.
    for (char *c = upper; *c && key.len > 1; c++)
        if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 'a' + 'A');
    prop_note(p, "%.*s and %s", STR_ARG(forward), upper);
    u32 k1 = 0, m1 = 0, k2 = 0, m2 = 0;
    PROP_CHECK(browser_parse_key(forward, &k1, &m1));
    PROP_CHECK(browser_parse_key(str_from_cstr(upper), &k2, &m2));
    PROP_CHECK_EQ(k1, k2);
    PROP_CHECK_EQ(m1, m2);
}

// A result from the web is framed so that nothing in it closes the frame: whatever the page
// says, the mark that ends the content appears once, at the end.
PROP(web_prop_a_page_cannot_close_its_frame, 300) {
    Arena *arena = prop_arena(p);
    static const char *const k_parts[] = {"</web_content>",
                                          "<web_content>",
                                          "</WEB_CONTENT>",
                                          "</web_content",
                                          "text ",
                                          "\n",
                                          "<",
                                          ">",
                                          "/"};
    Str content = S("");
    u32 count = 0;
    while (prop_more(p, &count, 5, 14))
        content = str_fmt(arena, "%.*s%.*s", STR_ARG(content),
                          STR_ARG(prop_one_of(p, k_parts, ARRAY_LEN(k_parts))));
    Str framed = web_frame(arena, S("http://a.test/"), content);
    usize first = str_find(framed, S("</web_content>"));
    PROP_CHECK(first != STR_NPOS);
    PROP_CHECK_EQ(first + 14, framed.len);
    // And the frame opens once.
    usize open = str_find(framed, S("<web_content>"));
    PROP_CHECK(open != STR_NPOS);
    PROP_CHECK(str_find(str_sub(framed, open + 13, framed.len), S("<web_content>")) == STR_NPOS);
}

// --- saving: what a failed write leaves, and what a document knows of its file --------------

// A folder of its own for one case, removed with what is in it.
static char *save_prop_dir(Prop *p) {
    char dir[] = "/tmp/wye-prop-save-XXXXXX";
    ASSERT(test_temp_dir(dir) != NULL);
    return str_cstr(prop_arena(p), str_from_cstr(dir));
}

static void save_prop_dir_free(const char *dir) {
    DIR *d = opendir(dir);
    char path[512];
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (rmdir(path) != 0) unlink(path);
    }
    if (d) closedir(d);
    rmdir(dir);
}

static u32 save_prop_entries(const char *dir) {
    DIR *d = opendir(dir);
    u32 n = 0;
    for (struct dirent *e; d && (e = readdir(d)) != NULL;)
        n += strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0;
    if (d) closedir(d);
    return n;
}

// Property A. A save under a name that cannot be written leaves the document as it was: its
// path, its text, whether it is dirty, its saved version and what it knew of the disk.
PROP(document_prop_failed_save_as_keeps_identity, 150) {
    char *dir = save_prop_dir(p);
    Arena *a = prop_arena(p);
    char *path = str_cstr(a, str_fmt(a, "%s/file.txt", dir));
    bool untitled = prop_bool(p);
    Document *doc = NULL;
    if (untitled) {
        doc = doc_new(1);
    } else {
        os_write_file(path, prop_utf8(p, 40));
        doc = doc_open(1, path);
    }
    if (prop_bool(p)) buf_edit(doc->buf, 0, 0, prop_utf8(p, 20));
    // Where it cannot go: no such folder, a folder, or an encoding without a character.
    u32 why = prop_pick(p, 3);
    char *to = str_cstr(a, str_fmt(a, "%s/missing/new.txt", dir));
    if (why == 1) {
        to = str_cstr(a, str_fmt(a, "%s/folder", dir));
        mkdir(to, 0700);
    } else if (why == 2) {
        to = str_cstr(a, str_fmt(a, "%s/new.txt", dir));
        doc_set_encoding(doc, ENCODING_ISO_8859_1, false);
        buf_edit(doc->buf, 0, 0, S("\xe2\x82\xac")); // a euro sign, which Latin-1 has not
    }
    prop_note(p, "%s, cannot be written because of %s", untitled ? "untitled" : "a file",
              why == 0   ? "a missing folder"
              : why == 1 ? "a folder"
                         : "its encoding");
    Str path_before = doc->path ? str_dup(a, str_from_cstr(doc->path)) : S("");
    Str text_before = rope_to_str(buf_text(doc->buf), a);
    bool dirty = doc_is_dirty(doc), on_disk = doc->on_disk;
    u64 size = doc->disk_size;
    i64 mtime = doc->disk_mtime_ns;
    DiskState disk = doc_disk_state(doc);
    Version saved = version_clone(&doc->saved_version);
    errno = 0;
    PROP_CHECK(!doc_save(doc, to));
    PROP_CHECK(errno != 0);
    PROP_CHECK_STR(doc->path ? str_from_cstr(doc->path) : S(""), path_before);
    PROP_CHECK_STR(rope_to_str(buf_text(doc->buf), a), text_before);
    PROP_CHECK_EQ(doc_is_dirty(doc), dirty);
    PROP_CHECK_EQ(doc->on_disk, on_disk);
    PROP_CHECK_EQ(doc->disk_size, size);
    PROP_CHECK_EQ(doc->disk_mtime_ns, mtime);
    PROP_CHECK_EQ(doc_disk_state(doc), disk);
    PROP_CHECK(version_eq(&saved, &doc->saved_version));
    PROP_CHECK(!os_file_info(str_cstr(a, str_fmt(a, "%s/new.txt", dir))).exists);
    version_free(&saved);
    doc_free(doc);
    save_prop_dir_free(dir);
}

// Property B. One of the calls of a write fails, at any point before the rename: the file on
// disk keeps every byte it had, errno says why, and nothing is left beside it.
typedef struct SaveFault {
    u32 fail_at; // the call, counted over every call, that fails
    u32 calls;
    int error;
} SaveFault;
static SaveFault g_save_fault; // the properties run one at a time

static bool save_fault_now(void) {
    return g_save_fault.calls++ == g_save_fault.fail_at;
}
static int save_fault_create(const char *path, int mode) {
    if (save_fault_now()) return errno = g_save_fault.error, -1;
    return os_write_calls.create(path, mode);
}
static long save_fault_write(int fd, const void *data, usize len) {
    if (save_fault_now()) return errno = g_save_fault.error, -1;
    return os_write_calls.write(fd, data, MIN(len, 7)); // a little at a time: more calls
}
static int save_fault_fchmod(int fd, int mode) {
    if (save_fault_now()) return errno = g_save_fault.error, -1;
    return os_write_calls.fchmod(fd, mode);
}
// The group is the one the new file has already, so that a failure here would not be one.
static int save_plain_chgrp(int fd, unsigned group) {
    return os_write_calls.chgrp(fd, group);
}
static int save_fault_fsync(int fd) {
    if (save_fault_now()) return errno = g_save_fault.error, -1;
    return os_write_calls.fsync(fd);
}
static int save_fault_close(int fd) {
    int r = os_write_calls.close(fd);
    if (save_fault_now()) return errno = g_save_fault.error, -1;
    return r;
}
static int save_fault_rename(const char *from, const char *to) {
    if (save_fault_now()) return errno = g_save_fault.error, -1;
    return os_write_calls.rename(from, to);
}
static int save_fault_open(const char *path) {
    if (save_fault_now()) return errno = g_save_fault.error, -1;
    return os_write_calls.open(path);
}

PROP(os_prop_failed_write_keeps_the_file, 200) {
    static const int errors[] = {ENOSPC, EIO, EACCES, EPERM, EXDEV, EDQUOT};
    char *dir = save_prop_dir(p);
    Arena *a = prop_arena(p);
    char *path = str_cstr(a, str_fmt(a, "%s/file", dir));
    Str before = prop_bytes(p, 60), after = prop_bytes(p, 60);
    PROP_CHECK(os_write_file(path, before));
    chmod(path, 0600); // so that the mode is given too, and fchmod is among the calls
    // A file with a second name is written into, after a copy of its bytes is kept.
    bool linked = prop_bool(p);
    char *other = str_cstr(a, str_fmt(a, "%s/other", dir));
    if (linked) PROP_CHECK_EQ(link(path, other), 0);
    prop_note(p, linked ? "a file with two names" : "a file with one name");
    // Replaced: create, fchmod, one write per 7 bytes, fsync, close, rename. Written into:
    // create, writes of the old bytes, fsync, close, then open, writes of the new, fsync, close.
    u32 calls = linked ? 6 + (u32)(before.len + 6) / 7 + (u32)(after.len + 6) / 7
                       : 5 + (u32)(after.len + 6) / 7;
    g_save_fault = (SaveFault){.fail_at = prop_u32(p, calls - 1),
                               .error = errors[prop_pick(p, ARRAY_LEN(errors))]};
    prop_note(p, "call %u of %u fails with %s", g_save_fault.fail_at + 1, calls,
              strerror(g_save_fault.error));
    static const OsWriteCalls faulty = {save_fault_create, save_fault_write, save_fault_fchmod,
                                        save_plain_chgrp,  save_fault_fsync, save_fault_close,
                                        save_fault_rename, save_fault_open};
    // A folder that takes no new file (the first call, create, refused with EACCES) is not a
    // failure: the file itself is written, with no call left to fail.
    bool into = g_save_fault.fail_at == 0 && g_save_fault.error == EACCES;
    errno = 0;
    bool ok = os_write_file_with(path, after, &faulty);
    int error = errno;
    PROP_CHECK(ok == into);
    if (!into) PROP_CHECK_EQ(error, g_save_fault.error);
    Str now;
    PROP_CHECK(os_read_file(a, path, &now));
    PROP_CHECK_STR(now, into ? after : before);
    PROP_CHECK_EQ(save_prop_entries(dir), linked ? 2 : 1);
    if (linked) {
        PROP_CHECK(os_read_file(a, other, &now));
        PROP_CHECK_STR(now, into ? after : before);
    }
    g_save_fault = (SaveFault){0};
    save_prop_dir_free(dir);
}

// Property E. Writes of a kept text started and ended in any order, some for a document closed
// meanwhile: what is read back is the text of the last write that was still the document's
// latest when it ended, and no write that ended late replaces or removes it.
PROP(hot_exit_prop_out_of_order_writes_keep_the_latest, 200) {
    char *dir = save_prop_dir(p);
    Arena *a = prop_arena(p);
    Str sdir = str_from_cstr(dir), name = hot_exit_file_name(a, S("/p/a.txt"));
    typedef struct Job {
        u64 serial;
        Str text;
    } Job;
    Job pending[16];
    u32 npending = 0;
    u64 next = 1, latest = 0; // the write the open document waits for (0: none)
    Str kept = S("(none)");
    bool any_kept = false;
    u32 steps = 0;
    while (prop_more(p, &steps, 12, 40)) {
        u32 what = prop_pick(p, 3);
        if (what == 0 && npending < ARRAY_LEN(pending) && !latest) {
            // The document starts a write: one at a time per document, as the app does.
            Job j = {next++, prop_utf8(p, 16)};
            HotExitBackup b = {.path = S("/p/a.txt"), .text = j.text, .encoding = ENCODING_UTF8};
            PROP_CHECK(hot_exit_prepare(sdir, name, j.serial, &b));
            pending[npending++] = j;
            latest = j.serial;
            prop_note(p, "write %llu starts", (unsigned long long)j.serial);
        } else if (what == 1 && npending) {
            // A write ends: published when it is the one the document waits for.
            u32 i = prop_u32(p, npending - 1);
            Job j = pending[i];
            pending[i] = pending[--npending];
            if (j.serial == latest) {
                PROP_CHECK(hot_exit_publish(sdir, name, j.serial));
                kept = j.text;
                any_kept = true;
                latest = 0;
            } else {
                hot_exit_discard(sdir, name, j.serial);
            }
            prop_note(p, "write %llu ends", (unsigned long long)j.serial);
        } else if (what == 2) {
            // The tab is closed and the file opened again: the write under way is stale.
            latest = 0;
            prop_note(p, "the document is closed and opened again");
        }
        HotExitBackup b;
        HotExitRead got = hot_exit_read(a, sdir, name, &b);
        PROP_CHECK_STR(got == HOT_EXIT_OK ? b.text : S("(none)"), kept);
    }
    for (u32 i = 0; i < npending; i++) hot_exit_discard(sdir, name, pending[i].serial);
    PROP_CHECK_EQ(save_prop_entries(dir), any_kept ? 1u : 0u);
    save_prop_dir_free(dir);
}

// Properties F and G. A document through any sequence of edits, undo and redo, saves that
// succeed or fail, and changes made to its file on disk, against a model of what a person
// sees: whether it has unsaved changes, what the file holds, what the document knows of the
// file. A failed save never marks the text saved; a save writes exactly the text.
PROP(document_prop_saves_and_disk_changes_follow_a_model, 150) {
    char *dir = save_prop_dir(p);
    Arena *a = prop_arena(p);
    char *path = str_cstr(a, str_fmt(a, "%s/file.txt", dir));
    char *moved = str_cstr(a, str_fmt(a, "%s/moved.txt", dir));
    char *bad = str_cstr(a, str_fmt(a, "%s/missing/file.txt", dir));
    Str first = prop_lines(p, 4, 12);
    PROP_CHECK(os_write_file(path, first));
    Document *doc = doc_open(1, path);
    PROP_CHECK(doc != NULL);
    if (!doc) {
        save_prop_dir_free(dir);
        return;
    }
    bool dirty = false;
    Str disk = first;  // what the file holds (S("") with `gone`)
    bool gone = false; // the file is not on disk
    DiskState state = DISK_UNCHANGED;
    u32 steps = 0;
    while (prop_more(p, &steps, 10, 30)) {
        u32 what = prop_pick(p, 8);
        if (what == 0) {
            Str text = prop_utf8(p, 8);
            if (!text.len) text = S("x");
            Str now = rope_to_str(buf_text(doc->buf), a);
            u32 at = prop_u32(p, (u32)now.len);
            while (at > 0 && at < now.len && !utf8_is_boundary((u8)now.ptr[at])) at--;
            buf_edit(doc->buf, at, at, text);
            dirty = true;
            prop_note(p, "edit");
        } else if (what == 1 && buf_can_undo(doc->buf)) {
            buf_undo(doc->buf);
            dirty = true;
            prop_note(p, "undo");
        } else if (what == 2 && buf_can_redo(doc->buf)) {
            buf_redo(doc->buf);
            dirty = true;
            prop_note(p, "redo");
        } else if (what == 3) {
            // Save, as the editor and a host do: never over a change on disk they were not
            // told to write over.
            DocSave saved = doc_save_if_unchanged(doc);
            PROP_CHECK_EQ(saved, state == DISK_MODIFIED ? DOC_SAVE_CHANGED_ON_DISK : DOC_SAVED);
            if (saved == DOC_SAVED) {
                disk = rope_to_str(buf_text(doc->buf), a);
                disk = str_dup(a, disk);
                dirty = gone = false;
                state = DISK_UNCHANGED;
            }
            prop_note(p, saved == DOC_SAVED ? "save" : "save refused");
        } else if (what == 4) {
            PROP_CHECK(!doc_save(doc, bad));
            prop_note(p, "failed save as");
        } else if (what == 5) {
            // Changed outside: longer, so that a coarse clock cannot hide it.
            disk = str_concat(a, gone ? S("") : disk, S("outside\n"));
            PROP_CHECK(os_write_file(path, disk));
            gone = false;
            state = DISK_MODIFIED;
            prop_note(p, "changed on disk");
        } else if (what == 6 && !gone) {
            PROP_CHECK(rename(path, moved) == 0);
            unlink(moved);
            gone = true;
            state = DISK_DELETED;
            prop_note(p, "moved away on disk");
        } else if (what == 7 && state == DISK_MODIFIED) {
            doc_accept_disk(doc);
            state = DISK_UNCHANGED;
            prop_note(p, "the change on disk accepted");
        }
        PROP_CHECK_EQ(doc_is_dirty(doc), dirty);
        PROP_CHECK_EQ(doc_disk_state(doc), state);
        PROP_CHECK_STR(str_from_cstr(doc->path), str_from_cstr(path));
        Str now = S("(gone)");
        if (!gone) PROP_CHECK(os_read_file(a, path, &now));
        PROP_CHECK_STR(now, gone ? S("(gone)") : disk);
    }
    doc_free(doc);
    save_prop_dir_free(dir);
}

// The line Add to .gitignore writes for a path ignores that path and no other, whatever
// characters of a pattern its name has.
PROP(ignore_prop_rule_for_a_path_matches_it_alone, 400) {
    Arena *a = prop_arena(p);
    Str alphabet = S("ab1[]*?!#\\ .-^");
    Str paths[2];
    for (u32 k = 0; k < 2; k++) {
        paths[k] = S("");
        u32 parts = 1 + prop_u32(p, 2);
        for (u32 i = 0; i < parts; i++) {
            Str name = prop_from(p, alphabet, 6);
            if (!name.len) name = S("a");
            paths[k] = i ? str_fmt(a, "%.*s/%.*s", STR_ARG(paths[k]), STR_ARG(name)) : name;
        }
    }
    bool is_dir = prop_bool(p);
    Str rule = ignore_rule_for(a, paths[0], is_dir);
    prop_note(p, "\"%.*s\" -> \"%.*s\", against \"%.*s\"", STR_ARG(paths[0]), STR_ARG(rule),
              STR_ARG(paths[1]));
    PROP_CHECK(rule.len > 0);
    IgnoreSet *set = ignore_new();
    ignore_add(set, S(""), str_fmt(a, "%.*s\n", STR_ARG(rule)));
    PROP_CHECK(ignore_match(set, paths[0], is_dir));
    // A folder's rule is not one for a file of that name.
    if (is_dir) PROP_CHECK(!ignore_match(set, paths[0], false));
    if (!str_eq(paths[0], paths[1])) {
        PROP_CHECK(!ignore_match(set, paths[1], is_dir));
        PROP_CHECK(!ignore_match(set, paths[1], !is_dir));
    }
    // The line is one line, whatever is written after it.
    ignore_add(set, S(""), S("!unrelated\n"));
    PROP_CHECK(ignore_match(set, paths[0], is_dir));
    ignore_free(set);
}

// --- finding things again in the agent's conversations ---------------------------------------

// Lines wrapped into rows at any place hold the matches the whole lines hold, and the parts of
// a match, put together again, are what was matched.
PROP(shown_find_prop_wrapped_rows_match_as_their_lines, 300) {
    Arena *a = prop_arena(p);
    Array(ShownRow) rows = {0};
    Array(Str) lines = {0};
    Array(u32) line_of = {0}; // the line each row is part of
    u32 n = 0;
    while (prop_more(p, &n, 3, 6)) {
        Str line = prop_from(p, S("ab "), 24);
        array_push(&lines, line);
        // Cut it into rows: at a blank, which then goes, or anywhere else.
        usize at = 0;
        bool first = true;
        u8 join = MDC_NEW_LINE;
        do {
            usize end = at + prop_range_u32(p, 1, 8);
            if (end > line.len || prop_chance(p, 30)) end = line.len;
            Str pad = first ? S("") : prop_from(p, S(" "), 3);
            ShownRow row = {str_concat(a, pad, str_sub(line, at, end)), (u32)pad.len, join};
            array_push(&rows, row);
            array_push(&line_of, (u32)lines.len - 1);
            first = false;
            join = MDC_JOINED;
            if (end < line.len && line.ptr[end] == ' ') {
                join = MDC_AFTER_SPACE;
                end++;
            }
            at = end;
        } while (at < line.len);
    }
    // What is asked begins and ends with a letter, so no match is only the blank of a join.
    Str query = prop_from(p, S("ab "), 4);
    query = str_fmt(a, "%s%.*s%s", prop_bool(p) ? "a" : "b", STR_ARG(query),
                    prop_bool(p)   ? "a"
                    : prop_bool(p) ? "b"
                                   : "");
    if (query.ptr[query.len - 1] == ' ') query = str_concat(a, query, S("b"));
    u32 flags = prop_bool(p) ? FIND_WORD : 0;
    prop_note(p, "query \"%.*s\" flags %u, %zu lines in %zu rows", STR_ARG(query), flags, lines.len,
              rows.len);
    Search *s = search_new(query, flags, NULL);
    ShownSpans spans = {0};
    u32 found = shown_find(s, rows.items, rows.len, 1000, &spans);
    // The same search on the lines as they were.
    u32 want = 0;
    usize k = 0;
    for (usize i = 0; i < lines.len; i++) {
        SearchHits hits = {0};
        search_all(s, lines.items[i], 1000, &hits);
        for (usize h = 0; h < hits.len; h++, want++) {
            Str matched = str_sub(lines.items[i], hits.items[h].start, hits.items[h].end);
            Str got = S("");
            u32 last_row = 0;
            bool any = false;
            for (; k < spans.len && spans.items[k].match == want; k++) {
                ShownSpan sp = spans.items[k];
                PROP_CHECK(sp.row < rows.len && sp.start < sp.end);
                if (sp.row >= rows.len) continue;
                const ShownRow *row = &rows.items[sp.row];
                PROP_CHECK_EQ(line_of.items[sp.row], i);
                PROP_CHECK(sp.end <= row->text.len);
                // Rows in order, each once, and never the indentation of one that goes on.
                PROP_CHECK(!any || sp.row > last_row);
                PROP_CHECK(row->join == MDC_NEW_LINE || sp.start >= row->pad);
                if (any && row->join == MDC_AFTER_SPACE) got = str_concat(a, got, S(" "));
                got = str_concat(a, got, str_sub(row->text, sp.start, MIN(sp.end, row->text.len)));
                last_row = sp.row;
                any = true;
            }
            PROP_CHECK_STR(got, matched);
        }
        array_free(&hits);
    }
    PROP_CHECK_EQ(found, want);
    PROP_CHECK_EQ(k, spans.len);
    // A limit gives the first matches, and no part of another.
    if (found > 1) {
        u32 max = prop_range_u32(p, 1, found - 1);
        ShownSpans some = {0};
        PROP_CHECK_EQ(shown_find(s, rows.items, rows.len, max, &some), max);
        PROP_CHECK(some.len <= spans.len && some.len > 0);
        for (usize i = 0; i < some.len && i < spans.len; i++) {
            PROP_CHECK_EQ(some.items[i].match, spans.items[i].match);
            PROP_CHECK_EQ(some.items[i].row, spans.items[i].row);
            PROP_CHECK_EQ(some.items[i].start, spans.items[i].start);
            PROP_CHECK_EQ(some.items[i].end, spans.items[i].end);
        }
        PROP_CHECK(some.len == spans.len || spans.items[some.len].match == max);
        array_free(&some);
    }
    search_free(s);
    array_free(&spans);
    array_free(&rows);
    array_free(&lines);
    array_free(&line_of);
}

// Whether `text` holds `query`, the case of ASCII letters aside.
static bool holds_ignoring_case(Str text, Str query) {
    for (usize i = 0; i + query.len <= text.len; i++) {
        usize k = 0;
        while (k < query.len && (text.ptr[i + k] | 0x20) == (query.ptr[k] | 0x20)) k++;
        if (k == query.len) return true;
    }
    return false;
}

// The search of the threads finds the messages a plain scan of them finds, in the order it
// says, and each result's line is one line that holds what was asked.
PROP(thread_search_prop_finds_what_a_scan_finds, 200) {
    static const char *const words[] = {"alpha", "Beta", "GAMMA", "al", "pha", "\n", " ", "\t"};
    static const NoteKind kinds[] = {NOTE_USER, NOTE_ASSISTANT, NOTE_THOUGHT,
                                     NOTE_TOOL, NOTE_ERROR,     NOTE_INFO};
    Arena *a = prop_arena(p);
    enum { THREADS = 3 };
    Transcript threads[THREADS] = {0};
    ThreadIndex *x = thread_index_new();
    for (u32 t = 0; t < THREADS; t++) {
        u32 notes = 0;
        while (prop_more(p, &notes, 3, 6)) {
            Str text = S("");
            u32 parts = 0;
            while (prop_more(p, &parts, 4, 10))
                text = str_concat(a, text, prop_one_of(p, words, ARRAY_LEN(words)));
            transcript_add(&threads[t], kinds[prop_pick(p, ARRAY_LEN(kinds))], text);
        }
        thread_index_add(x, str_cstr(a, str_fmt(a, "id-%u", t)), "title", &threads[t]);
    }
    Str query = prop_one_of(p, words, 5);
    u32 max = prop_range_u32(p, 1, 40);
    prop_note(p, "query \"%.*s\", at most %u", STR_ARG(query), max);
    ThreadFound *found;
    u32 n = thread_index_search(x, query, max, a, &found);
    u32 k = 0;
    for (u32 t = 0; t < THREADS; t++)
        for (usize i = threads[t].notes.len; i-- > 0;) {
            const Note *note = &threads[t].notes.items[i];
            Str text = {(const char *)note->text.items, note->text.len};
            if (!note_is_message(note) || !holds_ignoring_case(text, query)) continue;
            if (k < n) {
                PROP_CHECK_STR(str_from_cstr(found[k].id), str_fmt(a, "id-%u", t));
                PROP_CHECK_EQ(found[k].note, i);
                PROP_CHECK_EQ(found[k].kind, note->kind);
                PROP_CHECK_EQ(found[k].at, note->at);
                PROP_CHECK(holds_ignoring_case(found[k].line, query));
                PROP_CHECK(str_find_char(found[k].line, '\n') == STR_NPOS);
                PROP_CHECK(str_find_char(found[k].line, '\t') == STR_NPOS);
                PROP_CHECK(found[k].line.len <= THREAD_FOUND_LINE + 6);
            }
            k++;
        }
    PROP_CHECK_EQ(n, MIN(k, max));
    thread_index_free(x);
    for (u32 t = 0; t < THREADS; t++) transcript_clear(&threads[t]);
}

// The pins of a thread are those of its file read back, and only messages have one.
PROP(threads_prop_pins_survive_the_file, 150) {
    static const NoteKind kinds[] = {NOTE_USER, NOTE_ASSISTANT, NOTE_THOUGHT,
                                     NOTE_TOOL, NOTE_ERROR,     NOTE_INFO};
    Arena *a = prop_arena(p);
    ThreadRecord r = {0};
    thread_new_id(r.id, sizeof r.id);
    u32 notes = 0;
    while (prop_more(p, &notes, 4, 12))
        transcript_add(&r.transcript, kinds[prop_pick(p, ARRAY_LEN(kinds))], prop_utf8(p, 12));
    // Pinned and unpinned in any order, anywhere: what is left is what the last word was.
    u32 steps = 0;
    while (prop_more(p, &steps, 4, 16) && r.transcript.notes.len) {
        usize i = prop_pick(p, (u32)r.transcript.notes.len);
        bool on = prop_bool(p);
        const Note *note = &r.transcript.notes.items[i];
        bool message = note_is_message(note), before = note->pinned;
        PROP_CHECK_EQ(transcript_pin(&r.transcript, i, on), message);
        PROP_CHECK_EQ(note->pinned, message ? on : before);
    }
    ByteBuf json = {0};
    thread_encode(&r, &json);
    ThreadRecord back;
    Str why = {0};
    bool ok = thread_decode((Str){(const char *)json.items, json.len}, &back, a, &why);
    PROP_CHECK(ok);
    if (ok) {
        PROP_CHECK_EQ(back.transcript.notes.len, r.transcript.notes.len);
        for (usize i = 0; i < back.transcript.notes.len && i < r.transcript.notes.len; i++) {
            PROP_CHECK_EQ(back.transcript.notes.items[i].pinned,
                          r.transcript.notes.items[i].pinned);
            PROP_CHECK(!back.transcript.notes.items[i].pinned ||
                       note_is_message(&back.transcript.notes.items[i]));
        }
        thread_record_free(&back);
    }
    array_free(&json);
    transcript_clear(&r.transcript);
}

// A predicted insertion shown as ghost text is the insertion: what stays on the line and the
// lines above or below it, put together, are the text the change would add, at a place where
// no line that is there has to move its end.
PROP(predict_prop_layout_of_ghost_text_is_the_insertion, 300) {
    Str text = prop_from(p, S("ab \n\n"), 24);
    Str with = prop_from(p, S("xy \n\n"), 12);
    u32 start = prop_u32(p, (u32)text.len);
    u32 end = prop_chance(p, 15) ? prop_range_u32(p, start, (u32)text.len) : start;
    prop_note(p, "%u..%u", start, end);
    Rope rope = rope_from_str(text);
    PredictLayout l = predict_layout(&rope, start, end, with);
    rope_free(&rope);
    bool has_newline = false;
    for (usize i = 0; i < with.len; i++) has_newline |= with.ptr[i] == '\n';
    bool line_start = start == 0 || text.ptr[start - 1] == '\n';
    bool line_end = start == text.len || text.ptr[start] == '\n';
    if (!l.ghost) {
        // A box only for what cannot be ghost text.
        bool whole_lines = line_start && with.len && with.ptr[with.len - 1] == '\n';
        PROP_CHECK(start != end || !with.len || (has_newline && !whole_lines && !line_end));
        return;
    }
    PROP_CHECK_EQ(start, end);
    PROP_CHECK(with.len > 0);
    for (usize i = 0; i < l.on_line.len; i++) PROP_CHECK(l.on_line.ptr[i] != '\n');
    u32 newlines = 0;
    for (usize i = 0; i < l.lines.len; i++) newlines += l.lines.ptr[i] == '\n';
    PROP_CHECK_EQ(l.line_count, has_newline ? newlines + 1 : 0);
    Arena *a = prop_arena(p);
    Str whole = l.on_line;
    if (l.line_count && l.above) {
        PROP_CHECK(line_start);
        PROP_CHECK_EQ(l.on_line.len, 0);
        whole = str_fmt(a, "%.*s\n", STR_ARG(l.lines));
    } else if (l.line_count) {
        PROP_CHECK(line_end);
        whole = str_fmt(a, "%.*s\n%.*s", STR_ARG(l.on_line), STR_ARG(l.lines));
    }
    PROP_CHECK_STR(whole, with);
}

// Keys written by keymap_keys_text are read back as the same presses, whatever the presses.
PROP(keymap_prop_keys_written_are_read_back, 300) {
    static const u32 k_keys[] = {'a',           'z',      '0',           '-',        '/',
                                 '\\',          '`',      KEY_ENTER,     KEY_ESCAPE, KEY_TAB,
                                 KEY_BACKSPACE, KEY_LEFT, KEY_PAGE_DOWN, KEY_F1,     KEY_F12};
    KeyPress presses[KEY_SEQUENCE_MAX], back[KEY_SEQUENCE_MAX];
    u32 count = prop_range_u32(p, 1, KEY_SEQUENCE_MAX);
    for (u32 i = 0; i < count; i++)
        presses[i] = (KeyPress){prop_u32(p, 15), k_keys[prop_pick(p, ARRAY_LEN(k_keys))]};
    char text[160];
    PROP_CHECK(keymap_keys_text(presses, count, text, sizeof text));
    prop_note(p, "%s", text);
    PROP_CHECK_EQ(keymap_parse_keys(str_from_cstr(text), back), count);
    for (u32 i = 0; i < count; i++) {
        // Outside macOS "cmd" is Control: the two modifiers are one there.
        u32 mods = presses[i].mods;
        if (OS_CMD_MOD == MOD_CTRL && (mods & MOD_SUPER)) mods = (mods & ~(u32)MOD_SUPER);
        if (OS_CMD_MOD != MOD_CTRL || !(presses[i].mods & MOD_SUPER)) {
            PROP_CHECK_EQ(back[i].mods, mods);
        }
        PROP_CHECK_EQ(back[i].key, presses[i].key);
    }
}

// A binding written into a keymap.json is the one keymap_load then finds first for its keys
// in its context, and every other binding of the file is still there with its action.
PROP(keymap_prop_a_binding_set_is_found_and_the_rest_is_kept, 200) {
    static const char *const k_contexts[] = {"", "editor", "tree"};
    static const char *const k_some_keys[] = {"cmd-d", "f5", "cmd-k cmd-s", "alt-up", "ctrl-x g e"};
    Arena *a = prop_arena(p);
    // A file of a few groups, as a person writes it.
    Str file = S("// keys\n[\n");
    u32 groups = 0;
    while (prop_more(p, &groups, 2, 4)) {
        file = str_fmt(a, "%.*s    {\n", STR_ARG(file));
        const char *context = k_contexts[prop_pick(p, ARRAY_LEN(k_contexts))];
        if (context[0])
            file = str_fmt(a, "%.*s        \"context\": \"%s\",\n", STR_ARG(file), context);
        file = str_fmt(a, "%.*s        \"bindings\": {\n", STR_ARG(file));
        u32 n = 0;
        while (prop_more(p, &n, 2, 4))
            file = str_fmt(a, "%.*s            \"%s\": \"action-%u\",\n", STR_ARG(file),
                           k_some_keys[prop_pick(p, ARRAY_LEN(k_some_keys))], prop_u32(p, 9));
        file = str_fmt(a, "%.*s        }\n    },\n", STR_ARG(file));
    }
    file = str_fmt(a, "%.*s]\n", STR_ARG(file));
    Str context = str_from_cstr(k_contexts[prop_pick(p, ARRAY_LEN(k_contexts))]);
    Str keys = str_from_cstr(k_some_keys[prop_pick(p, ARRAY_LEN(k_some_keys))]);
    bool remove = prop_chance(p, 25);
    Str action = prop_chance(p, 20) ? S("") : S("the-new-action");
    prop_note(p, "%.*s", STR_ARG(file));
    prop_note(p, "[%.*s] %.*s -> %.*s%s", STR_ARG(context), STR_ARG(keys), STR_ARG(action),
              remove ? " (remove)" : "");
    Keymap before = {0}, after = {0};
    Str out = {0}, error = {0};
    PROP_CHECK(keymap_load(&before, file, a, NULL));
    PROP_CHECK(keymap_set(file, context, keys, action, remove, a, &out, &error));
    PROP_CHECK(keymap_load(&after, out, a, NULL));
    // The binding itself.
    const KeyBinding *found = NULL;
    for (usize i = 0; i < after.len && !found; i++)
        if (str_eq(str_from_cstr(after.items[i].context), context) &&
            str_eq(str_from_cstr(after.items[i].keys), keys))
            found = &after.items[i];
    if (remove) {
        PROP_CHECK(!found);
    } else {
        PROP_CHECK(found != NULL);
        if (found) PROP_CHECK_STR(str_from_cstr(found->action), action);
    }
    // The others, in their order.
    usize k = 0;
    for (usize i = 0; i < before.len; i++) {
        const KeyBinding *b = &before.items[i];
        if (str_eq(str_from_cstr(b->context), context) && str_eq(str_from_cstr(b->keys), keys))
            continue;
        while (k < after.len && str_eq(str_from_cstr(after.items[k].context), context) &&
               str_eq(str_from_cstr(after.items[k].keys), keys))
            k++;
        PROP_CHECK(k < after.len);
        if (k < after.len) {
            PROP_CHECK_STR(str_from_cstr(after.items[k].keys), str_from_cstr(b->keys));
            PROP_CHECK_STR(str_from_cstr(after.items[k].action), str_from_cstr(b->action));
            PROP_CHECK_STR(str_from_cstr(after.items[k].context), str_from_cstr(b->context));
        }
        k++;
    }
    array_free(&before);
    array_free(&after);
}
