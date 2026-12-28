#include "browser/snapshot.h"

#include "base/utf8.h"

#include <stdio.h>
#include <string.h>

// --- references ------------------------------------------------------------------------------

void snapshot_refs_reset(SnapshotRefs *refs) {
    refs->base += (u32)refs->nodes.len;
    array_clear(&refs->nodes);
    map_clear(&refs->by_node);
}

void snapshot_refs_free(SnapshotRefs *refs) {
    array_free(&refs->nodes); // mutate: ignore (a leak, which no test on macOS sees)
    map_free(&refs->by_node); // mutate: ignore (the same)
    *refs = (SnapshotRefs){0};
}

bool snapshot_ref_node(const SnapshotRefs *refs, Str ref, u32 *node) {
    ref = str_trim(ref);
    // As a snapshot writes it, "[e12]", or as it is said, "e12".
    if (str_starts_with(ref, S("[")) && str_ends_with(ref, S("]")))
        ref = str_sub(ref, 1, ref.len - 1);
    if (ref.len < 2 || ref.len > 11 || ref.ptr[0] != 'e') return false;
    u64 n = 0;
    for (usize i = 1; i < ref.len; i++) {
        if (ref.ptr[i] < '0' || ref.ptr[i] > '9') return false;
        n = n * 10 + (u64)(ref.ptr[i] - '0');
    }
    // "e01" is not what was written for e1.
    if (ref.ptr[1] == '0') return false;
    if (n <= refs->base || n > (u64)refs->base + refs->nodes.len) return false;
    *node = refs->nodes.items[n - refs->base - 1];
    return true;
}

u32 snapshot_ref_of(SnapshotRefs *refs, u32 node) {
    u64 index;
    if (map_get(&refs->by_node, node, &index)) return refs->base + (u32)index + 1;
    if (refs->nodes.len >= SNAPSHOT_REFS_MAX || refs->base > UINT32_MAX - 2 * SNAPSHOT_REFS_MAX)
        return 0;
    map_put(&refs->by_node, node, refs->nodes.len);
    array_push(&refs->nodes, node);
    return refs->base + (u32)refs->nodes.len;
}

// --- protected fields ------------------------------------------------------------------------

static bool same_word(Str a, const char *b) {
    usize n = strlen(b);
    if (a.len != n) return false;
    for (usize i = 0; i < n; i++) {
        char c = a.ptr[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32); // mutate: ignore (no word here has a z)
        if (c != b[i]) return false;
    }
    return true;
}

// Whether an input with these attributes holds what should not be read back.
static bool attributes_protect(const JsonValue *attributes) {
    static const char *const k_tokens[] = {"current-password", "new-password", "one-time-code",
                                           "cc-number",        "cc-csc",       "cc-exp",
                                           "cc-exp-month",     "cc-exp-year"};
    if (!attributes || attributes->type != JSON_ARRAY) return false;
    for (u32 i = 0; i + 1 < attributes->item_count; i += 2) {
        Str name = json_str(attributes->items[i], S(""));
        Str value = str_trim(json_str(attributes->items[i + 1], S("")));
        if (same_word(name, "type") && same_word(value, "password")) return true;
        if (!same_word(name, "autocomplete")) continue;
        // A list of words: "section-a billing cc-number".
        usize start = 0;
        for (usize k = 0; k <= value.len; k++) { // mutate: ignore (trimmed: no space at 0)
            if (k < value.len && value.ptr[k] != ' ' && value.ptr[k] != '\t') continue;
            Str word = str_sub(value, start, k);
            for (usize t = 0; t < ARRAY_LEN(k_tokens); t++)
                if (same_word(word, k_tokens[t])) return true;
            start = k + 1;
        }
    }
    return false;
}

u32 snapshot_protected(Arena *arena, const JsonValue *document, u32 **nodes) {
    static const char *const k_inside[] = {"children", "shadowRoots", "pseudoElements"};
    static const char *const k_one[] = {"contentDocument", "templateContent"};
    Array(const JsonValue *) stack = {0};
    Array(u32) found = {0};
    u32 seen = 0;
    if (document && document->type == JSON_OBJECT) array_push(&stack, document);
    // The answer is a tree of JSON, so it cannot loop; it is bounded all the same.
    while (stack.len && seen++ < SNAPSHOT_NODES_MAX) {
        const JsonValue *node = array_pop(&stack);
        Str tag = json_str(json_get(node, "nodeName"), S(""));
        i64 id = json_int(json_get(node, "backendNodeId"), 0);
        if ((same_word(tag, "input") || same_word(tag, "textarea")) && id > 0 && id <= UINT32_MAX &&
            attributes_protect(json_get(node, "attributes")))
            array_push(&found, (u32)id);
        for (usize k = 0; k < ARRAY_LEN(k_inside); k++) {
            const JsonValue *list = json_get(node, k_inside[k]);
            for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count; i++)
                if (list->items[i]->type == JSON_OBJECT) array_push(&stack, list->items[i]);
        }
        for (usize k = 0; k < ARRAY_LEN(k_one); k++) {
            const JsonValue *one = json_get(node, k_one[k]);
            if (one && one->type == JSON_OBJECT) array_push(&stack, one);
        }
    }
    *nodes = arena_alloc_n(arena, u32, found.len + 1); // mutate: ignore (none is an allocation)
    if (found.len) memcpy(*nodes, found.items, found.len * sizeof(u32));
    u32 count = (u32)found.len;
    array_free(&stack); // mutate: ignore (a leak, which no test on macOS sees)
    array_free(&found); // mutate: ignore (the same)
    return count;
}

// --- the text --------------------------------------------------------------------------------

Str snapshot_quote(Arena *arena, Str name) {
    name = utf8_sanitize(arena, str_sub(name, 0, 4 * (usize)SNAPSHOT_NAME_MAX));
    char *out = arena_alloc_n(arena, char, 2 * name.len + 8); // mutate: ignore (room to spare)
    usize len = 0, shown = 0;
    bool cut = false;
    out[len++] = '"';
    for (usize i = 0; i < name.len; i++) {
        bool blank = (u8)name.ptr[i] <= ' ' || name.ptr[i] == 0x7f;
        char c = blank ? ' ' : name.ptr[i];
        // Runs of spaces are one, and none at the ends.
        if (blank && (len == 1 || out[len - 1] == ' ')) continue;
        // Cut before a character, never inside one.
        if (shown >= SNAPSHOT_NAME_MAX && ((u8)c & 0xC0) != 0x80) {
            cut = true;
            break;
        }
        if (c == '"' || c == '\\') out[len++] = '\\';
        out[len++] = c;
        shown++;
    }
    while (len > 1 && out[len - 1] == ' ') len--; // mutate: ignore (out[0] is no space)
    if (cut) {
        memcpy(out + len, "\xe2\x80\xa6", 3); // mutate: ignore (a byte more is not counted)
        len += 3;
    }
    out[len++] = '"';
    return (Str){out, len};
}

typedef struct Node {
    const JsonValue *v;
    bool visited;
} Node;

typedef struct Walk {
    Arena *arena;
    const SnapshotOptions *o;
    SnapshotRefs *refs;
    Node *nodes;
    u32 count;
    StrMap by_id; // AX node id -> index
    Array(char) out;
    usize max;
    u32 cut; // lines that did not fit
} Walk;

static Str ax_text(const JsonValue *node, const char *field) {
    const JsonValue *v = json_get(json_get(node, field), "value");
    if (!v) return S("");
    if (v->type == JSON_STRING) return v->string;
    return S("");
}

static const JsonValue *property(const JsonValue *node, const char *name) {
    const JsonValue *list = json_get(node, "properties");
    for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count; i++)
        if (str_eq(json_str(json_get(list->items[i], "name"), S("")), str_from_cstr(name)))
            return json_get(json_get(list->items[i], "value"), "value");
    return NULL;
}

static bool role_in(Str role, const char *const *list, usize count) {
    for (usize i = 0; i < count; i++)
        if (str_eq(role, str_from_cstr(list[i]))) return true;
    return false;
}

// Roles that are what a person acts on: shown even with no name.
static bool acted_on(Str role) {
    static const char *const k_roles[] = {
        "button",   "link",   "textbox",  "searchbox",        "combobox",     "listbox",
        "checkbox", "radio",  "switch",   "slider",           "spinbutton",   "menuitem",
        "tab",      "option", "treeitem", "menuitemcheckbox", "menuitemradio"};
    return role_in(role, k_roles, ARRAY_LEN(k_roles));
}

// Roles whose value is part of what they are.
static bool has_value(Str role) {
    static const char *const k_roles[] = {"textbox",    "searchbox",   "combobox", "slider",
                                          "spinbutton", "progressbar", "meter"};
    return role_in(role, k_roles, ARRAY_LEN(k_roles));
}

static bool is_protected(const Walk *w, i64 backend) {
    for (u32 i = 0; i < w->o->protected_count; i++)
        if (w->o->protected[i] == backend) return true;
    return false;
}

// The address a link goes to, as short as it can be said: from '/' when it is on the page's
// own site.
static Str link_target(Arena *arena, Str url, Str page) {
    usize scheme = str_find(page, S("://"));
    if (scheme != STR_NPOS) {
        Str after = str_sub(page, scheme + 3, page.len);
        usize host_len = MIN(str_find_char(after, '/'), after.len);
        Str origin = str_sub(page, 0, scheme + 3 + host_len);
        if (url.len > origin.len && str_starts_with(url, origin) && url.ptr[origin.len] == '/')
            url = str_sub(url, origin.len, url.len);
    }
    Str quoted = snapshot_quote(arena, url);
    // Quoted only to be made one line and bounded: written bare when nothing in it needed it.
    Str bare = str_sub(quoted, 1, quoted.len - 1);
    return str_find_char(bare, ' ') == STR_NPOS && str_find_char(bare, '\\') == STR_NPOS ? bare
                                                                                         : quoted;
}

// One node's line without its indentation, or an empty string for a node that has none.
// `parent_name` is the name of the nearest line above it.
static Str node_line(Walk *w, const JsonValue *node, Str parent_name, Str *name_out) {
    Arena *a = w->arena;
    *name_out = S("");
    if (json_bool(json_get(node, "ignored"), false)) return S("");
    Str role = ax_text(node, "role"), name = str_trim(ax_text(node, "name"));
    i64 backend = json_int(json_get(node, "backendDOMNodeId"), 0);
    if (!role.len || str_eq(role, S("none")) || str_eq(role, S("InlineTextBox")) ||
        str_eq(role, S("LineBreak")) || str_eq(role, S("RootWebArea")))
        return S("");
    bool text = str_eq(role, S("StaticText"));
    if (text) {
        // What a line above already says is not said again.
        if (!name.len || (parent_name.len && str_find(parent_name, name) != STR_NPOS)) return S("");
        return str_fmt(a, "text %.*s", STR_ARG(snapshot_quote(a, name)));
    }
    bool secret = is_protected(w, backend);
    const JsonValue *raw_value = json_get(json_get(node, "value"), "value");
    Str value = raw_value && raw_value->type == JSON_STRING ? raw_value->string : S("");
    if (raw_value && raw_value->type == JSON_NUMBER) value = str_fmt(a, "%g", raw_value->number);
    bool show_value = !secret && (has_value(role) || value.len);
    if (!name.len && !show_value && !secret && !acted_on(role)) return S("");
    if (str_eq(role, S("generic")) && !name.len) return S("");

    // The role is the browser's word, but a page can give its own: letters only.
    char role_word[40];
    usize rn = 0;
    for (usize i = 0; i < role.len && rn + 1 < sizeof role_word; i++) {
        char c = role.ptr[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) role_word[rn++] = c;
    }
    role_word[rn] = 0;
    if (!rn) return S("");

    Str line = str_fmt(a, "%s %.*s", role_word, STR_ARG(snapshot_quote(a, name)));
    // A line that will not be written gives no reference: one names only what was shown.
    bool given = !w->cut && backend > 0 && backend <= UINT32_MAX;
    u32 ref = given ? snapshot_ref_of(w->refs, (u32)backend) : 0;
    if (ref) line = str_fmt(a, "%.*s [e%u]", STR_ARG(line), ref);
    if (secret)
        line = str_fmt(a, "%.*s protected", STR_ARG(line));
    else if (show_value)
        line = str_fmt(a, "%.*s value=%.*s", STR_ARG(line), STR_ARG(snapshot_quote(a, value)));

    const JsonValue *checked = property(node, "checked");
    if (checked) {
        Str state = json_str(checked, S(""));
        bool on = str_eq(state, S("true")) || (checked->type == JSON_BOOL && checked->boolean);
        line = str_fmt(a, "%.*s %s", STR_ARG(line),
                       str_eq(state, S("mixed")) ? "mixed"
                       : on                      ? "checked"
                                                 : "unchecked");
    }
    const JsonValue *expanded = property(node, "expanded");
    if (expanded && expanded->type == JSON_BOOL)
        line = str_fmt(a, "%.*s %s", STR_ARG(line), expanded->boolean ? "expanded" : "collapsed");
    static const char *const k_flags[] = {"disabled", "selected", "focused", "required",
                                          "readonly"};
    for (usize i = 0; i < ARRAY_LEN(k_flags); i++)
        if (json_bool(property(node, k_flags[i]), false))
            line = str_fmt(a, "%.*s %s", STR_ARG(line), k_flags[i]);
    const JsonValue *level = property(node, "level");
    if (level && level->type == JSON_NUMBER && level->number >= 1 && level->number <= 99)
        line = str_fmt(a, "%.*s level=%d", STR_ARG(line), (int)level->number);
    Str url = json_str(property(node, "url"), S(""));
    if (url.len && str_eq(role, S("link")))
        line = str_fmt(a, "%.*s -> %.*s", STR_ARG(line), STR_ARG(link_target(a, url, w->o->url)));
    *name_out = name;
    return line;
}

enum { CUT_LINE_MAX = 120 };

static void put_line(Walk *w, u32 depth, Str line) {
    usize indent = 2 * (usize)MIN(depth, SNAPSHOT_DEPTH_MAX);
    if (w->cut || w->out.len + indent + line.len + 1 > w->max) {
        w->cut++;
        return;
    }
    for (usize i = 0; i < indent; i++) array_push(&w->out, ' ');
    array_append(&w->out, line.ptr, line.len);
    array_push(&w->out, '\n');
}

typedef struct Frame {
    u32 node;
    u32 depth;
    Str parent_name;
} Frame;

bool snapshot_text(Arena *arena, const JsonValue *nodes, const SnapshotOptions *o,
                   SnapshotRefs *refs, Str *text, const char **error) {
    *text = S("");
    *error = NULL;
    if (!nodes || nodes->type != JSON_ARRAY) {
        *error = "the browser gave no accessibility tree for the page";
        return false;
    }
    Walk w = {.arena = arena, .o = o, .refs = refs, .max = o->max ? o->max : SNAPSHOT_MAX};
    // Room for the line that says where it was cut.
    w.max = w.max > CUT_LINE_MAX ? w.max - CUT_LINE_MAX : 0; // mutate: ignore (no room either way)
    w.count = MIN(nodes->item_count, (u32)SNAPSHOT_NODES_MAX);
    w.nodes = arena_alloc_n(arena, Node, w.count + 1); // mutate: ignore (none is an allocation)
    u32 root = UINT32_MAX;
    for (u32 i = 0; i < w.count; i++) {
        const JsonValue *v = nodes->items[i];
        w.nodes[i] = (Node){v, false};
        if (v->type != JSON_OBJECT) continue;
        Str id = json_str(json_get(v, "nodeId"), S(""));
        // The first of an id is the node; one that comes again is not walked into.
        u64 unused;
        if (id.len && !strmap_get(&w.by_id, id, &unused)) strmap_put(&w.by_id, id, i);
        if (o->root
                ? json_int(json_get(v, "backendDOMNodeId"), 0) == (i64)o->root && root == UINT32_MAX
                : root == UINT32_MAX && !json_get(v, "parentId"))
            root = i;
    }
    bool ok = root != UINT32_MAX;
    if (!ok) {
        *error = o->root ? "that element is no longer in the page: take a new snapshot"
                         : "the browser gave no accessibility tree for the page";
    } else {
        Str head = str_fmt(arena, "page %.*s %.*s", STR_ARG(snapshot_quote(arena, o->title)),
                           STR_ARG(link_target(arena, o->url, S(""))));
        put_line(&w, 0, head);
        Array(Frame) stack = {0};
        array_push(&stack, ((Frame){root, 1, S("")}));
        while (stack.len) {
            Frame f = array_pop(&stack);
            Node *n = &w.nodes[f.node];
            if (n->visited || n->v->type != JSON_OBJECT) continue;
            n->visited = true;
            Str name;
            usize refs_before = refs->nodes.len;
            Str line = node_line(&w, n->v, f.parent_name, &name);
            if (line.len) put_line(&w, f.depth, line);
            // The first line that did not fit: the reference made for it is taken back.
            if (w.cut && refs->nodes.len > refs_before)
                map_remove(&refs->by_node, array_pop(&refs->nodes));
            // A node with no line of its own does not indent what is inside it.
            u32 depth = line.len ? f.depth + 1 : f.depth;
            Str above = line.len && name.len ? name : f.parent_name;
            const JsonValue *kids = json_get(n->v, "childIds");
            for (u32 i = kids && kids->type == JSON_ARRAY ? kids->item_count : 0; i > 0; i--) {
                u64 index;
                Str id = json_str(kids->items[i - 1], S(""));
                if (id.len && strmap_get(&w.by_id, id, &index) && !w.nodes[index].visited)
                    array_push(&stack, ((Frame){(u32)index, depth, above}));
            }
        }
        array_free(&stack); // mutate: ignore (a leak, which no test on macOS sees)
        Str body = str_dup(arena, (Str){w.out.items, w.out.len});
        if (w.cut)
            body = str_fmt(arena,
                           "%.*s... the snapshot is cut here: %u more line%s. Give "
                           "browser_snapshot a ref for one part of the page.\n",
                           STR_ARG(body), w.cut, w.cut == 1 ? "" : "s");
        // Without the last line break: the first line is there, or the line that says it is cut.
        *text = str_sub(body, 0, body.len - 1);
    }
    strmap_free(&w.by_id); // mutate: ignore (a leak, which no test on macOS sees)
    array_free(&w.out);    // mutate: ignore (the same)
    return ok;
}
