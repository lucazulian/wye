#include "workspace/settings_schema.h"

#include "base/array.h"
#include "workspace/config.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const SettingRow k_rows[SETTING_COUNT] = {
#define X(id, key, kind, flags, group, min, max, values, description)                              \
    {key, group, values, description, min, max, SETTING_##kind, flags},
    SETTINGS_SCHEMA(X)
#undef X
};

static const char *const k_groups[] = {
    "Fonts",
    "Cursor",
    "Editing",
    "Display",
    "Layout",
    "Files and the session",
    "Parts of the window",
    "Theme",
    "Keys",
    "Keystrokes",
    "Modal editing",
    "Language servers",
    "Git",
    "Review",
    "Coverage",
    "Compare",
    "Terminal",
    "Boards",
    "Zen mode",
    "Accessibility",
    "Screen recording",
    "Spell checking",
    "Local history",
    "Telemetry",
    "Updates",
    "Storage",
    "Containers",
    "Podman",
    "Kubernetes",
    "HTTP client",
    "Remote development",
    "Python",
    "AI agent",
    "Edit predictions",
    "Voice input",
    "Collaboration",
    "Data sources",
    "Extensions",
};

const SettingRow *settings_schema(u32 *count) {
    *count = SETTING_COUNT;
    return k_rows;
}

const SettingRow *setting_row(SettingId id) {
    return &k_rows[id];
}

const char *const *settings_groups(u32 *count) {
    *count = ARRAY_LEN(k_groups);
    return k_groups;
}

f64 setting_clamp(const SettingRow *row, f64 value, bool *in_range) {
    if (row->flags & SETTING_INTEGER) value = trunc(value);
    bool zero = (row->flags & SETTING_ZERO) && value <= 0;
    if (zero) value = 0;
    bool inside = zero || (value >= row->min && value <= row->max);
    if (in_range) *in_range = inside;
    if (zero || (row->flags & SETTING_IGNORE)) return value;
    return CLAMP(value, row->min, row->max);
}

f64 setting_read(SettingId id, const JsonValue *v, f64 current) {
    if (!v || v->type != JSON_NUMBER) return current;
    return setting_clamp(&k_rows[id], v->number, NULL);
}

bool setting_value_at(const SettingRow *row, u32 index, Str *out) {
    if (!row->values) return false;
    Str rest = str_from_cstr(row->values);
    for (u32 i = 0;; i++) {
        usize bar = str_find_char(rest, '|');
        Str value = bar == STR_NPOS ? rest : str_sub(rest, 0, bar);
        if (i == index) {
            *out = value;
            return true;
        }
        if (bar == STR_NPOS) return false;
        rest = str_sub(rest, bar + 1, rest.len);
    }
}

static bool is_number_text(Str s) {
    if (!s.len) return false;
    for (usize i = 0; i < s.len; i++)
        if (!(s.ptr[i] >= '0' && s.ptr[i] <= '9') && !(i == 0 && s.ptr[i] == '-' && s.len > 1))
            return false;
    return true;
}

static Str json_string(Arena *arena, Str s) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_write_str(&w, s);
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

Str setting_value_json(Arena *arena, Str value) {
    if (str_eq(value, S("true")) || str_eq(value, S("false")) || is_number_text(value))
        return str_dup(arena, value);
    return json_string(arena, value);
}

// The shortest decimal that reads back as the same number.
static Str number_text(Arena *arena, f64 v) {
    char buf[40];
    if (v == floor(v) && fabs(v) < 1e15) {
        snprintf(buf, sizeof buf, "%lld", (long long)v);
    } else {
        for (int digits = 6; digits <= 17; digits++) {
            snprintf(buf, sizeof buf, "%.*g", digits, v);
            if (strtod(buf, NULL) == v) break;
        }
    }
    return str_dup(arena, str_from_cstr(buf));
}

// A number written in full, nothing after it.
static bool parse_number(Arena *arena, Str text, f64 *out) {
    text = str_trim(text);
    if (!text.len || text.len > 40) return false;
    char *c = str_cstr(arena, text), *end;
    *out = strtod(c, &end);
    return *end == 0 && isfinite(*out) && end != c;
}

static bool hex_digits(Str s) {
    for (usize i = 0; i < s.len; i++)
        if (!((s.ptr[i] >= '0' && s.ptr[i] <= '9') || (s.ptr[i] >= 'a' && s.ptr[i] <= 'f') ||
              (s.ptr[i] >= 'A' && s.ptr[i] <= 'F')))
            return false;
    return true;
}

// One value of a list a line; blank lines are left out.
static u32 split_lines(Str text, Str *items, u32 cap) {
    u32 n = 0;
    while (text.len) {
        usize nl = str_find_char(text, '\n');
        Str line = str_trim(nl == STR_NPOS ? text : str_sub(text, 0, nl));
        text = nl == STR_NPOS ? S("") : str_sub(text, nl + 1, text.len);
        if (!line.len) continue;
        if (n < cap) items[n] = line;
        n++;
    }
    return n;
}

static bool encode_number(Arena *arena, const SettingRow *row, Str typed, Str *json, Str *note) {
    Str word = str_trim(typed);
    Str value;
    for (u32 i = 0; setting_value_at(row, i, &value); i++)
        if (str_eq(value, word)) {
            *json = json_string(arena, word);
            return true;
        }
    f64 v;
    if (!parse_number(arena, typed, &v)) {
        *note = S("not a number");
        return false;
    }
    bool inside;
    f64 kept = setting_clamp(row, v, &inside);
    if ((row->flags & SETTING_IGNORE) && !inside) {
        *note = str_fmt(arena, "must be %.*s to %.*s", STR_ARG(number_text(arena, row->min)),
                        STR_ARG(number_text(arena, row->max)));
        return false;
    }
    *json = number_text(arena, kept);
    if (kept != v) *note = str_fmt(arena, "brought to %.*s", STR_ARG(*json));
    return true;
}

bool setting_encode(Arena *arena, const SettingRow *row, Str typed, Str *json, Str *note) {
    *note = S("");
    switch (row->kind) {
    case SETTING_BOOL:
        if (!str_eq(typed, S("true")) && !str_eq(typed, S("false"))) {
            *note = S("true or false");
            return false;
        }
        *json = str_dup(arena, typed);
        return true;
    case SETTING_ENUM: {
        Str value;
        for (u32 i = 0; setting_value_at(row, i, &value); i++)
            if (str_eq(value, typed)) {
                *json = setting_value_json(arena, value);
                return true;
            }
        *note = S("not one of the values");
        return false;
    }
    case SETTING_NUMBER:
        return encode_number(arena, row, typed, json, note);
    case SETTING_COLOR: {
        Str c = str_trim(typed);
        Str digits = c.len ? str_sub(c, 1, c.len) : S("");
        if (!c.len || c.ptr[0] != '#' || !hex_digits(digits) ||
            (digits.len != 3 && digits.len != 6 && digits.len != 8)) {
            *note = S("#rgb, #rrggbb or #rrggbbaa");
            return false;
        }
        *json = json_string(arena, c);
        return true;
    }
    case SETTING_STRING:
    case SETTING_FONT:
    case SETTING_THEME:
    case SETTING_ICON_THEME:
        if (str_find_char(typed, '\n') != STR_NPOS) {
            *note = S("one line");
            return false;
        }
        *json = json_string(arena, typed);
        return true;
    case SETTING_STRINGS:
    case SETTING_NUMBERS: {
        u32 n = split_lines(typed, NULL, 0);
        Str *items = arena_alloc_n(arena, Str, n + 1);
        split_lines(typed, items, n);
        ByteBuf b = {0};
        array_push(&b, '[');
        bool ok = true;
        for (u32 i = 0; i < n && ok; i++) {
            Str item;
            if (row->kind == SETTING_STRINGS) {
                item = json_string(arena, items[i]);
            } else {
                Str why = {0};
                ok = encode_number(arena, row, items[i], &item, &why);
                if (!ok) *note = str_fmt(arena, "%.*s: %.*s", STR_ARG(items[i]), STR_ARG(why));
            }
            if (!ok) break;
            if (i) array_append(&b, (const u8 *)", ", 2);
            array_append(&b, (const u8 *)item.ptr, item.len);
        }
        array_push(&b, ']');
        if (ok) *json = str_dup(arena, (Str){(const char *)b.items, b.len});
        array_free(&b);
        if (ok && row->max > 0 && row->kind == SETTING_STRINGS && n > row->max)
            *note = str_fmt(arena, "only the first %.0f are used", row->max);
        return ok;
    }
    default:
        *note = S("edited in settings.json");
        return false;
    }
}

Str setting_text(Arena *arena, const JsonValue *v) {
    if (!v) return S("");
    switch (v->type) {
    case JSON_NULL:
        return S("null");
    case JSON_BOOL:
        return v->boolean ? S("true") : S("false");
    case JSON_NUMBER:
        return number_text(arena, v->number);
    case JSON_STRING:
        return str_dup(arena, v->string);
    case JSON_ARRAY: {
        Str out = S("");
        for (u32 i = 0; i < v->item_count; i++) {
            Str item = setting_text(arena, v->items[i]);
            out = i ? str_fmt(arena, "%.*s\n%.*s", STR_ARG(out), STR_ARG(item)) : item;
        }
        return out;
    }
    case JSON_OBJECT: {
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        json_write_value(&w, v);
        Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
        array_free(&b);
        return out;
    }
    }
    return S("");
}

const SettingRow *settings_schema_find(const SettingRow *const *tables, const u32 *counts,
                                       u32 table_count, Str key) {
    for (u32 t = 0; t < table_count; t++)
        for (u32 i = 0; i < counts[t]; i++)
            if (str_eq(str_from_cstr(tables[t][i].key), key)) return &tables[t][i];
    return NULL;
}

typedef struct Walk {
    Arena *arena;
    const SettingRow *const *tables;
    const u32 *counts;
    u32 table_count;
    ByteBuf out;
} Walk;

static void walk(Walk *w, const JsonValue *object, Str prefix) {
    for (u32 i = 0; i < object->member_count; i++) {
        Str key = object->members[i].key;
        const JsonValue *v = object->members[i].value;
        Str path = prefix.len ? str_fmt(w->arena, "%.*s.%.*s", STR_ARG(prefix), STR_ARG(key)) : key;
        const SettingRow *row = settings_schema_find(w->tables, w->counts, w->table_count, path);
        bool inside = v->type == JSON_OBJECT && v->member_count > 0;
        if (row && (row->kind == SETTING_OBJECT || !inside)) continue;
        if (inside) {
            walk(w, v, path);
            continue;
        }
        array_append(&w->out, (const u8 *)path.ptr, path.len);
        array_push(&w->out, '\n');
    }
}

Str settings_schema_unlisted(Arena *arena, const JsonValue *doc, const SettingRow *const *tables,
                             const u32 *counts, u32 table_count) {
    if (!doc || doc->type != JSON_OBJECT) return S("");
    Walk w = {arena, tables, counts, table_count, {0}};
    walk(&w, doc, S(""));
    Str out = str_dup(arena, (Str){(const char *)w.out.items, w.out.len});
    array_free(&w.out);
    return out;
}

Str settings_schema_absent(Arena *arena, const JsonValue *const *docs, u32 doc_count,
                           const SettingRow *rows, u32 count) {
    ByteBuf b = {0};
    for (u32 i = 0; i < count; i++) {
        bool found = false;
        for (u32 d = 0; d < doc_count && !found; d++) found = json_path(docs[d], rows[i].key);
        if (found) continue;
        array_append(&b, (const u8 *)rows[i].key, strlen(rows[i].key));
        array_push(&b, '\n');
    }
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}
