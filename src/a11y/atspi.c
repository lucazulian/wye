#include "a11y/atspi.h"

#include "base/utf8.h"

#include <stdio.h>
#include <string.h>

#define NODE_PREFIX "/org/wye/a11y/"
#define I_ACCESSIBLE "org.a11y.atspi.Accessible"
#define I_APPLICATION "org.a11y.atspi.Application"
#define I_COMPONENT "org.a11y.atspi.Component"
#define I_ACTION "org.a11y.atspi.Action"
#define I_TEXT "org.a11y.atspi.Text"
#define I_EDITABLE "org.a11y.atspi.EditableText"
#define I_CACHE "org.a11y.atspi.Cache"
#define I_EVENT_OBJECT "org.a11y.atspi.Event.Object"
#define I_EVENT_WINDOW "org.a11y.atspi.Event.Window"
#define I_PROPERTIES "org.freedesktop.DBus.Properties"
#define I_PEER "org.freedesktop.DBus.Peer"
#define I_INTROSPECTABLE "org.freedesktop.DBus.Introspectable"
#define E_UNKNOWN_METHOD "org.freedesktop.DBus.Error.UnknownMethod"
#define E_UNKNOWN_OBJECT "org.freedesktop.DBus.Error.UnknownObject"
#define E_INVALID_ARGS "org.freedesktop.DBus.Error.InvalidArgs"

// AT-SPI's numbers (atspi-constants.h).
enum { ROLE_APPLICATION = 75 };
static const u8 k_roles[A11Y_ROLE_COUNT] = {
    [A11Y_GROUP] = 39,      [A11Y_WINDOW] = 23,    [A11Y_BUTTON] = 43,      [A11Y_CHECKBOX] = 7,
    [A11Y_TEXT_FIELD] = 79, [A11Y_TEXT_AREA] = 61, [A11Y_LIST] = 31,        [A11Y_LIST_ITEM] = 32,
    [A11Y_TREE] = 65,       [A11Y_TREE_ITEM] = 91, [A11Y_TAB] = 37,         [A11Y_TAB_LIST] = 38,
    [A11Y_TABLE] = 55,      [A11Y_ROW] = 90,       [A11Y_CELL] = 56,        [A11Y_MENU] = 33,
    [A11Y_MENU_ITEM] = 35,  [A11Y_DIALOG] = 16,    [A11Y_STATIC_TEXT] = 29, [A11Y_IMAGE] = 27,
};
enum {
    ST_ACTIVE = 1,
    ST_BUSY = 3,
    ST_CHECKED = 4,
    ST_EDITABLE = 7,
    ST_ENABLED = 8,
    ST_EXPANDABLE = 9,
    ST_EXPANDED = 10,
    ST_FOCUSABLE = 11,
    ST_FOCUSED = 12,
    ST_MODAL = 16,
    ST_MULTI_LINE = 17,
    ST_SELECTABLE = 22,
    ST_SELECTED = 23,
    ST_SENSITIVE = 24,
    ST_SHOWING = 25,
    ST_SINGLE_LINE = 26,
    ST_VISIBLE = 30,
    ST_INDETERMINATE = 32,
    ST_CHECKABLE = 41,
    ST_READ_ONLY = 43,
};
enum { COORD_SCREEN = 0, COORD_WINDOW = 1, COORD_PARENT = 2 };
enum { SPAN_CHAR, SPAN_WORD, SPAN_LINE };
// A line longer than this is not searched for words: a word is then a character.
#define WORD_LINE_MAX 4096

// --- windows ---

i32 atspi_window(AtspiApp *app, void *key, bool create) {
    i32 free_slot = -1;
    for (i32 i = 0; i < ATSPI_WINDOWS; i++) {
        if (app->windows[i].key == key) return i;
        if (!app->windows[i].key && free_slot < 0) free_slot = i;
    }
    if (!create || free_slot < 0) return -1;
    app->windows[free_slot] = (AtspiWindow){.key = key, .tree = a11y_tree_new()};
    return free_slot;
}

void atspi_window_remove(AtspiApp *app, u32 slot) {
    a11y_tree_free(app->windows[slot].tree);
    app->windows[slot] = (AtspiWindow){0};
}

void atspi_free(AtspiApp *app) {
    for (u32 i = 0; i < ATSPI_WINDOWS; i++)
        if (app->windows[i].key) atspi_window_remove(app, i);
}

// --- objects ---

typedef struct Obj {
    bool root;
    u32 slot;
    const A11yTree *tree;
    const A11yNode *node;
    const A11yText *text;
} Obj;

Str atspi_path(Arena *arena, u32 slot, u64 id) {
    return str_fmt(arena, NODE_PREFIX "%u/%016llx", slot, (unsigned long long)id);
}

static const A11yText *text_of(const A11yTree *t, const A11yNode *n) {
    return n->text >= 0 && (usize)n->text < t->texts.len ? &t->texts.items[n->text] : NULL;
}

static bool obj_of(const AtspiApp *app, u32 slot, u64 id, Obj *o) {
    if (slot >= ATSPI_WINDOWS || !app->windows[slot].key) return false;
    const A11yTree *t = app->windows[slot].tree;
    const A11yNode *n = a11y_find(t, id);
    if (!n) return false;
    *o = (Obj){.slot = slot, .tree = t, .node = n, .text = text_of(t, n)};
    return true;
}

static bool resolve(const AtspiApp *app, Str path, Obj *o) {
    *o = (Obj){0};
    if (str_eq(path, S(ATSPI_ROOT))) {
        o->root = true;
        return true;
    }
    if (!str_starts_with(path, S(NODE_PREFIX))) return false;
    Str rest = str_sub(path, sizeof NODE_PREFIX - 1, path.len);
    usize slash = str_find_char(rest, '/');
    if (slash == 0 || slash > 2 || rest.len != slash + 17) return false;
    u32 slot = 0;
    for (usize i = 0; i < slash; i++) {
        if (rest.ptr[i] < '0' || rest.ptr[i] > '9') return false;
        slot = slot * 10 + (u32)(rest.ptr[i] - '0');
    }
    u64 id = 0;
    for (usize i = slash + 1; i < rest.len; i++) {
        char c = rest.ptr[i];
        u32 digit = c >= '0' && c <= '9'   ? (u32)(c - '0')
                    : c >= 'a' && c <= 'f' ? (u32)(c - 'a') + 10
                                           : 16;
        if (digit > 15) return false;
        id = id << 4 | digit;
    }
    return obj_of(app, slot, id, o);
}

static void put_ref(ByteBuf *b, const AtspiApp *app, Str path) {
    dbus_pad(b, 8);
    dbus_put_str(b, str_from_cstr(app->name));
    dbus_put_str(b, path);
}

static void put_null(ByteBuf *b) {
    dbus_pad(b, 8);
    dbus_put_str(b, S(""));
    dbus_put_str(b, S(ATSPI_NULL));
}

static void put_node_ref(ByteBuf *b, const AtspiApp *app, u32 slot, u64 id, Arena *arena) {
    put_ref(b, app, atspi_path(arena, slot, id));
}

static void put_parent(ByteBuf *b, const AtspiApp *app, const Obj *o, Arena *arena) {
    if (o->root) {
        if (!app->parent_path[0]) {
            put_null(b);
            return;
        }
        dbus_pad(b, 8);
        dbus_put_str(b, str_from_cstr(app->parent_name));
        dbus_put_str(b, str_from_cstr(app->parent_path));
    } else if (o->node->parent) {
        put_node_ref(b, app, o->slot, o->node->parent, arena);
    } else {
        put_ref(b, app, S(ATSPI_ROOT));
    }
}

static u32 roots_of(const A11yTree *t) {
    u32 n = 0;
    for (usize i = 0; i < t->nodes.len; i++) n += t->nodes.items[i].parent == 0;
    return n;
}

static u32 child_count(const AtspiApp *app, const Obj *o) {
    u32 n = 0;
    if (o->root) {
        for (u32 s = 0; s < ATSPI_WINDOWS; s++)
            if (app->windows[s].key) n += roots_of(app->windows[s].tree);
        return n;
    }
    for (usize i = 0; i < o->tree->nodes.len; i++)
        n += o->tree->nodes.items[i].parent == o->node->id;
    return n;
}

// The children in order, each handed to `each`; stops when it returns false.
typedef bool (*ChildFn)(void *user, u32 slot, const A11yNode *child);

static void children(const AtspiApp *app, const Obj *o, ChildFn each, void *user) {
    for (u32 s = 0; s < ATSPI_WINDOWS; s++) {
        if (o->root ? !app->windows[s].key : s != o->slot) continue;
        const A11yTree *t = app->windows[s].tree;
        u64 parent = o->root ? 0 : o->node->id;
        u32 count = 0;
        for (usize i = 0; i < t->nodes.len; i++) count += t->nodes.items[i].parent == parent;
        // Children are declared in order, but a tree put together from events is not kept so.
        for (u32 order = 0; order < count; order++)
            for (usize i = 0; i < t->nodes.len; i++) {
                const A11yNode *n = &t->nodes.items[i];
                if (n->parent != parent || n->order != order) continue;
                if (!each(user, s, n)) return;
                break;
            }
    }
}

typedef struct ChildAt {
    u32 want, seen;
    u32 slot;
    const A11yNode *found;
} ChildAt;

static bool child_at_each(void *user, u32 slot, const A11yNode *child) {
    ChildAt *c = user;
    if (c->seen++ != c->want) return true;
    c->slot = slot;
    c->found = child;
    return false;
}

typedef struct RefList {
    ByteBuf *b;
    const AtspiApp *app;
    Arena *arena;
} RefList;

static bool ref_each(void *user, u32 slot, const A11yNode *child) {
    RefList *l = user;
    put_node_ref(l->b, l->app, slot, child->id, l->arena);
    return true;
}

static u32 index_in_parent(const AtspiApp *app, const Obj *o) {
    if (o->root) return 0;
    u32 before = 0;
    if (!o->node->parent)
        for (u32 s = 0; s < o->slot; s++)
            if (app->windows[s].key) before += roots_of(app->windows[s].tree);
    return before + o->node->order;
}

static Str name_of(const Obj *o, Arena *arena) {
    if (o->root) return S("Wye");
    const A11yNode *n = o->node;
    if (o->text || !n->value.len) return n->label;
    // A cell is its content; its label is the column's name, which the description keeps.
    if (n->role == A11Y_CELL || !n->label.len) return n->value;
    return str_fmt(arena, "%.*s, %.*s", STR_ARG(n->label), STR_ARG(n->value));
}

static Str description_of(const Obj *o, Arena *arena) {
    if (o->root) return S("");
    const A11yNode *n = o->node;
    if (n->role != A11Y_CELL || o->text || !n->value.len || !n->label.len) return n->description;
    if (!n->description.len) return n->label;
    return str_fmt(arena, "%.*s, %.*s", STR_ARG(n->label), STR_ARG(n->description));
}

static void set_state(u32 st[2], u32 bit) {
    st[bit / 32] |= 1u << (bit % 32);
}

static void states_of(const Obj *o, u32 st[2]) {
    st[0] = st[1] = 0;
    set_state(st, ST_VISIBLE);
    set_state(st, ST_SHOWING);
    if (o->root) {
        set_state(st, ST_ENABLED);
        set_state(st, ST_SENSITIVE);
        return;
    }
    const A11yNode *n = o->node;
    if (!(n->state & A11Y_DISABLED)) {
        set_state(st, ST_ENABLED);
        set_state(st, ST_SENSITIVE);
    }
    if (n->role == A11Y_WINDOW) set_state(st, ST_ACTIVE);
    if (n->actions & A11Y_FOCUS) set_state(st, ST_FOCUSABLE);
    if (o->tree->focus == n->id) set_state(st, ST_FOCUSED);
    if (n->state & A11Y_SELECTED) set_state(st, ST_SELECTED);
    if (n->state & A11Y_SELECTED || n->role == A11Y_LIST_ITEM || n->role == A11Y_TREE_ITEM ||
        n->role == A11Y_TAB)
        set_state(st, ST_SELECTABLE);
    if (n->state & (A11Y_EXPANDED | A11Y_COLLAPSED)) set_state(st, ST_EXPANDABLE);
    if (n->state & A11Y_EXPANDED) set_state(st, ST_EXPANDED);
    if (n->role == A11Y_CHECKBOX) set_state(st, ST_CHECKABLE);
    if (n->state & A11Y_CHECKED) set_state(st, ST_CHECKED);
    if (n->state & A11Y_MIXED) set_state(st, ST_INDETERMINATE);
    if (n->state & A11Y_BUSY) set_state(st, ST_BUSY);
    if (n->state & A11Y_MODAL) set_state(st, ST_MODAL);
    if (n->state & A11Y_READ_ONLY) set_state(st, ST_READ_ONLY);
    if (o->text) {
        if (!(n->state & A11Y_READ_ONLY)) set_state(st, ST_EDITABLE);
        set_state(st, n->role == A11Y_TEXT_FIELD ? ST_SINGLE_LINE : ST_MULTI_LINE);
    }
}

// The actions a node takes, in the order AT-SPI numbers them.
static u32 actions_of(const Obj *o, u16 flags[2]) {
    u32 n = 0;
    if (o->root) return 0;
    if (o->node->actions & A11Y_PRESS) flags[n++] = A11Y_PRESS;
    if (o->node->actions & A11Y_SHOW_MENU) flags[n++] = A11Y_SHOW_MENU;
    return n;
}

static bool has_interface(const Obj *o, Str iface) {
    u16 flags[2];
    if (str_eq(iface, S(I_ACCESSIBLE)) || str_eq(iface, S(I_COMPONENT))) return true;
    if (str_eq(iface, S(I_APPLICATION))) return o->root;
    if (str_eq(iface, S(I_ACTION))) return actions_of(o, flags) > 0;
    if (str_eq(iface, S(I_TEXT))) return o->text != NULL;
    if (str_eq(iface, S(I_EDITABLE))) return o->text && (o->node->actions & A11Y_SET_VALUE);
    return false;
}

static const char *const k_interfaces[] = {I_ACCESSIBLE, I_APPLICATION, I_COMPONENT,
                                           I_ACTION,     I_TEXT,        I_EDITABLE};

// --- replies ---

typedef struct Reply {
    AtspiApp *app;
    const DbusMsg *call;
    ByteBuf *out;
    ByteBuf body;
    Arena *arena;
    DbusReader args;
} Reply;

static void send_reply(Reply *r, u8 type, const char *sig, const char *error) {
    if (!(r->call->flags & DBUS_NO_REPLY)) {
        DbusMsg m = {.type = type,
                     .serial = ++r->app->serial,
                     .reply_serial = r->call->serial,
                     .destination = r->call->sender,
                     .signature = str_from_cstr(sig),
                     .error_name = error ? str_from_cstr(error) : (Str){0},
                     .body = {(const char *)r->body.items, r->body.len}};
        dbus_encode(r->out, &m);
    }
    array_free(&r->body);
}

static void finish(Reply *r, const char *sig) {
    send_reply(r, DBUS_RETURN, sig, NULL);
}

static void fail(Reply *r, const char *error, const char *text) {
    array_clear(&r->body);
    dbus_put_str(&r->body, str_from_cstr(text));
    send_reply(r, DBUS_ERROR, "s", error);
}

static void reply_bool(Reply *r, bool v) {
    dbus_put_bool(&r->body, v);
    finish(r, "b");
}

static void reply_i32(Reply *r, i32 v) {
    dbus_put_i32(&r->body, v);
    finish(r, "i");
}

static void reply_str(Reply *r, Str s) {
    dbus_put_str(&r->body, s);
    finish(r, "s");
}

static bool is(const Reply *r, const char *member) {
    return str_eq(r->call->member, str_from_cstr(member));
}

// What a screen reader asked to be done, for the window's thread.
static void ask(AtspiApp *app, AtspiRequest *request, const Obj *o, u8 kind, u32 start, u32 len,
                Str value) {
    request->window = app->windows[o->slot].key;
    request->req =
        (A11yRequest){.kind = kind, .id = o->node->id, .start = start, .len = len, .value = value};
}

static u32 at_least_0(i32 v) {
    return v < 0 ? 0 : (u32)v;
}

// --- properties ---

static const struct {
    const char *iface, *name;
} k_properties[] = {
    {I_ACCESSIBLE, "Name"},          {I_ACCESSIBLE, "Description"},
    {I_ACCESSIBLE, "Parent"},        {I_ACCESSIBLE, "ChildCount"},
    {I_ACCESSIBLE, "Locale"},        {I_ACCESSIBLE, "AccessibleId"},
    {I_ACCESSIBLE, "HelpText"},      {I_APPLICATION, "ToolkitName"},
    {I_APPLICATION, "Version"},      {I_APPLICATION, "ToolkitVersion"},
    {I_APPLICATION, "AtspiVersion"}, {I_APPLICATION, "Id"},
    {I_ACTION, "NActions"},          {I_TEXT, "CharacterCount"},
    {I_TEXT, "CaretOffset"},
};

static void put_variant_str(ByteBuf *b, Str s) {
    dbus_put_sig(b, "s");
    dbus_put_str(b, s);
}

static void put_variant_i32(ByteBuf *b, i32 v) {
    dbus_put_sig(b, "i");
    dbus_put_i32(b, v);
}

// The value of a property as a variant; false when the object has no such property.
static bool put_property(Reply *r, const Obj *o, Str iface, Str name, ByteBuf *b) {
    AtspiApp *app = r->app;
    if (!has_interface(o, iface)) return false;
    u16 flags[2];
    if (str_eq(iface, S(I_ACCESSIBLE))) {
        if (str_eq(name, S("Name"))) {
            put_variant_str(b, name_of(o, r->arena));
        } else if (str_eq(name, S("Description"))) {
            put_variant_str(b, description_of(o, r->arena));
        } else if (str_eq(name, S("Parent"))) {
            dbus_put_sig(b, "(so)");
            put_parent(b, app, o, r->arena);
        } else if (str_eq(name, S("ChildCount"))) {
            put_variant_i32(b, (i32)child_count(app, o));
        } else if (str_eq(name, S("Locale"))) {
            put_variant_str(b, S("en_US"));
        } else if (str_eq(name, S("AccessibleId"))) {
            put_variant_str(b, o->root
                                   ? S("wye")
                                   : str_fmt(r->arena, "%016llx", (unsigned long long)o->node->id));
        } else if (str_eq(name, S("HelpText"))) {
            put_variant_str(b, S(""));
        } else {
            return false;
        }
        return true;
    }
    if (str_eq(iface, S(I_APPLICATION))) {
        if (str_eq(name, S("ToolkitName"))) {
            put_variant_str(b, S("Wye"));
        } else if (str_eq(name, S("Version")) || str_eq(name, S("ToolkitVersion"))) {
            put_variant_str(b, S(""));
        } else if (str_eq(name, S("AtspiVersion"))) {
            put_variant_str(b, S("2.1"));
        } else if (str_eq(name, S("Id"))) {
            put_variant_i32(b, app->id);
        } else {
            return false;
        }
        return true;
    }
    if (str_eq(iface, S(I_ACTION)) && str_eq(name, S("NActions"))) {
        put_variant_i32(b, (i32)actions_of(o, flags));
        return true;
    }
    if (str_eq(iface, S(I_TEXT)) && str_eq(name, S("CharacterCount"))) {
        put_variant_i32(b, (i32)a11y_text_length(o->text, A11Y_CHARS));
        return true;
    }
    if (str_eq(iface, S(I_TEXT)) && str_eq(name, S("CaretOffset"))) {
        put_variant_i32(b, (i32)a11y_text_to_units(o->text, A11Y_CHARS, o->text->head));
        return true;
    }
    return false;
}

static void call_properties(Reply *r, const Obj *o) {
    Str iface = dbus_get_str(&r->args);
    if (is(r, "GetAll")) {
        if (r->args.bad) {
            fail(r, E_INVALID_ARGS, "an interface is expected");
            return;
        }
        usize mark = dbus_array_begin(&r->body, 8);
        for (usize i = 0; i < ARRAY_LEN(k_properties); i++) {
            if (!str_eq(iface, str_from_cstr(k_properties[i].iface)) || !has_interface(o, iface))
                continue;
            dbus_pad(&r->body, 8);
            dbus_put_str(&r->body, str_from_cstr(k_properties[i].name));
            put_property(r, o, iface, str_from_cstr(k_properties[i].name), &r->body);
        }
        dbus_array_end(&r->body, mark, 8);
        finish(r, "a{sv}");
        return;
    }
    Str name = dbus_get_str(&r->args);
    if (r->args.bad) {
        fail(r, E_INVALID_ARGS, "an interface and a property are expected");
    } else if (is(r, "Get")) {
        if (put_property(r, o, iface, name, &r->body))
            finish(r, "v");
        else
            fail(r, E_INVALID_ARGS, "no such property");
    } else if (is(r, "Set")) {
        // The registry numbers the application; nothing else can be set.
        Str sig = dbus_get_sig(&r->args);
        i32 v = dbus_get_i32(&r->args);
        if (!o->root || !str_eq(iface, S(I_APPLICATION)) || !str_eq(name, S("Id")) ||
            !str_eq(sig, S("i")) || r->args.bad) {
            fail(r, E_INVALID_ARGS, "the property cannot be set");
            return;
        }
        r->app->id = v;
        finish(r, "");
    } else {
        fail(r, E_UNKNOWN_METHOD, "no such method");
    }
}

// --- Accessible ---

static void call_accessible(Reply *r, const Obj *o) {
    AtspiApp *app = r->app;
    ByteBuf *b = &r->body;
    if (is(r, "GetChildAtIndex")) {
        ChildAt at = {.want = at_least_0(dbus_get_i32(&r->args))};
        children(app, o, child_at_each, &at);
        if (at.found)
            put_node_ref(b, app, at.slot, at.found->id, r->arena);
        else
            put_null(b);
        finish(r, "(so)");
    } else if (is(r, "GetChildren")) {
        usize mark = dbus_array_begin(b, 8);
        RefList list = {b, app, r->arena};
        children(app, o, ref_each, &list);
        dbus_array_end(b, mark, 8);
        finish(r, "a(so)");
    } else if (is(r, "GetIndexInParent")) {
        reply_i32(r, o->root ? -1 : (i32)index_in_parent(app, o));
    } else if (is(r, "GetRelationSet")) {
        dbus_array_end(b, dbus_array_begin(b, 8), 8);
        finish(r, "a(ua(so))");
    } else if (is(r, "GetRole")) {
        dbus_put_u32(b, o->root ? ROLE_APPLICATION : k_roles[o->node->role]);
        finish(r, "u");
    } else if (is(r, "GetRoleName") || is(r, "GetLocalizedRoleName")) {
        reply_str(r, o->root ? S("application") : str_from_cstr(k_a11y_roles[o->node->role]));
    } else if (is(r, "GetState")) {
        u32 st[2];
        states_of(o, st);
        usize mark = dbus_array_begin(b, 4);
        dbus_put_u32(b, st[0]);
        dbus_put_u32(b, st[1]);
        dbus_array_end(b, mark, 4);
        finish(r, "au");
    } else if (is(r, "GetAttributes")) {
        usize mark = dbus_array_begin(b, 8);
        const A11yNode *n = o->node;
        struct {
            const char *key;
            u32 value;
        } numbers[] = {{"level", n ? n->level : 0},
                       {"posinset", n ? n->index : 0},
                       {"setsize", n ? n->count : 0},
                       {"rowindex", n ? n->row : 0},
                       {"colindex", n ? n->column : 0}};
        for (usize i = 0; i < ARRAY_LEN(numbers); i++) {
            if (!numbers[i].value) continue;
            dbus_pad(b, 8);
            dbus_put_str(b, str_from_cstr(numbers[i].key));
            dbus_put_str(b, str_fmt(r->arena, "%u", numbers[i].value));
        }
        if (n && n->shortcut.len) {
            dbus_pad(b, 8);
            dbus_put_str(b, S("keyshortcuts"));
            dbus_put_str(b, n->shortcut);
        }
        dbus_array_end(b, mark, 8);
        finish(r, "a{ss}");
    } else if (is(r, "GetApplication")) {
        put_ref(b, app, S(ATSPI_ROOT));
        finish(r, "(so)");
    } else if (is(r, "GetInterfaces")) {
        usize mark = dbus_array_begin(b, 4);
        for (usize i = 0; i < ARRAY_LEN(k_interfaces); i++)
            if (has_interface(o, str_from_cstr(k_interfaces[i])))
                dbus_put_str(b, str_from_cstr(k_interfaces[i]));
        dbus_array_end(b, mark, 4);
        finish(r, "as");
    } else {
        fail(r, E_UNKNOWN_METHOD, "no such method");
    }
}

// --- Component ---

// A node's rectangle in the coordinates a call names.
static A11yRect placed(const AtspiApp *app, const Obj *o, A11yRect rect, u32 coord) {
    if (coord == COORD_SCREEN) {
        rect.x += (f32)app->windows[o->slot].x;
        rect.y += (f32)app->windows[o->slot].y;
    } else if (coord == COORD_PARENT) {
        const A11yNode *parent = a11y_find(o->tree, o->node->parent);
        if (parent) rect.x -= parent->rect.x, rect.y -= parent->rect.y;
    }
    return rect;
}

static void put_rect(ByteBuf *b, A11yRect rect) {
    dbus_put_i32(b, (i32)rect.x);
    dbus_put_i32(b, (i32)rect.y);
    dbus_put_i32(b, (i32)rect.w);
    dbus_put_i32(b, (i32)rect.h);
}

// A point a call gave, in the window's own coordinates.
static void to_window(const AtspiApp *app, const Obj *o, u32 coord, f32 *x, f32 *y) {
    if (coord == COORD_SCREEN) {
        *x -= (f32)app->windows[o->slot].x;
        *y -= (f32)app->windows[o->slot].y;
    } else if (coord == COORD_PARENT) {
        const A11yNode *parent = a11y_find(o->tree, o->node->parent);
        if (parent) *x += parent->rect.x, *y += parent->rect.y;
    }
}

static void call_component(Reply *r, const Obj *o, AtspiRequest *request) {
    AtspiApp *app = r->app;
    ByteBuf *b = &r->body;
    // The application has no place of its own: it answers for its first window.
    Obj first = *o;
    if (o->root) {
        ChildAt at = {0};
        children(app, o, child_at_each, &at);
        if (at.found) obj_of(app, at.slot, at.found->id, &first);
    }
    const A11yNode *n = first.node;
    A11yRect rect = n ? n->rect : (A11yRect){0};
    if (is(r, "GetExtents")) {
        u32 coord = dbus_get_u32(&r->args);
        dbus_pad(b, 8);
        put_rect(b, n ? placed(app, &first, rect, coord) : rect);
        finish(r, "(iiii)");
    } else if (is(r, "GetPosition")) {
        u32 coord = dbus_get_u32(&r->args);
        if (n) rect = placed(app, &first, rect, coord);
        dbus_put_i32(b, (i32)rect.x);
        dbus_put_i32(b, (i32)rect.y);
        finish(r, "ii");
    } else if (is(r, "GetSize")) {
        dbus_put_i32(b, (i32)rect.w);
        dbus_put_i32(b, (i32)rect.h);
        finish(r, "ii");
    } else if (is(r, "Contains") || is(r, "GetAccessibleAtPoint")) {
        f32 x = (f32)dbus_get_i32(&r->args), y = (f32)dbus_get_i32(&r->args);
        u32 coord = dbus_get_u32(&r->args);
        const A11yNode *hit = NULL;
        if (n && !r->args.bad) {
            to_window(app, &first, coord, &x, &y);
            hit = a11y_hit(first.tree, x, y);
            if (hit && !a11y_is_below(first.tree, hit->id, n->id)) hit = NULL;
        }
        if (is(r, "Contains")) {
            reply_bool(r, hit != NULL);
            return;
        }
        if (hit)
            put_node_ref(b, app, first.slot, hit->id, r->arena);
        else
            put_null(b);
        finish(r, "(so)");
    } else if (is(r, "GetLayer")) {
        dbus_put_u32(b, n && n->role == A11Y_WINDOW ? 7 : 3); // window, widget
        finish(r, "u");
    } else if (is(r, "GetMDIZOrder")) {
        dbus_put_i16(b, 0);
        finish(r, "n");
    } else if (is(r, "GetAlpha")) {
        dbus_put_f64(b, 1.0);
        finish(r, "d");
    } else if (is(r, "GrabFocus")) {
        bool can = !o->root && (o->node->actions & A11Y_FOCUS);
        if (can) ask(app, request, o, A11Y_REQ_FOCUS, 0, 0, (Str){0});
        reply_bool(r, can);
    } else if (is(r, "ScrollTo")) {
        bool can = !o->root && (o->node->actions & A11Y_SCROLL_TO);
        if (can) ask(app, request, o, A11Y_REQ_SCROLL_TO, 0, 0, (Str){0});
        reply_bool(r, can);
    } else if (is(r, "SetExtents") || is(r, "SetPosition") || is(r, "SetSize") ||
               is(r, "ScrollToPoint")) {
        reply_bool(r, false);
    } else {
        fail(r, E_UNKNOWN_METHOD, "no such method");
    }
}

// --- Action ---

static const char *action_name(u16 flag) {
    return flag == A11Y_PRESS ? "click" : "menu";
}

static void call_action(Reply *r, const Obj *o, AtspiRequest *request) {
    ByteBuf *b = &r->body;
    u16 flags[2];
    u32 count = actions_of(o, flags);
    if (is(r, "GetActions")) {
        usize mark = dbus_array_begin(b, 8);
        for (u32 i = 0; i < count; i++) {
            dbus_pad(b, 8);
            dbus_put_str(b, str_from_cstr(action_name(flags[i])));
            dbus_put_str(b, S(""));
            dbus_put_str(b, flags[i] == A11Y_PRESS ? o->node->shortcut : S(""));
        }
        dbus_array_end(b, mark, 8);
        finish(r, "a(sss)");
        return;
    }
    u32 index = at_least_0(dbus_get_i32(&r->args));
    bool known = !r->args.bad && index < count;
    if (is(r, "DoAction")) {
        if (known)
            ask(r->app, request, o,
                flags[index] == A11Y_PRESS ? A11Y_REQ_PRESS : A11Y_REQ_SHOW_MENU, 0, 0, (Str){0});
        reply_bool(r, known);
    } else if (is(r, "GetName") || is(r, "GetLocalizedName")) {
        reply_str(r, known ? str_from_cstr(action_name(flags[index])) : S(""));
    } else if (is(r, "GetDescription")) {
        reply_str(r, S(""));
    } else if (is(r, "GetKeyBinding")) {
        reply_str(r, known && flags[index] == A11Y_PRESS ? o->node->shortcut : S(""));
    } else {
        fail(r, E_UNKNOWN_METHOD, "no such method");
    }
}

// --- Text ---

static bool word_char(u32 cp) {
    return (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
           cp == '_' || cp >= 0x80;
}

// The character, word or line that holds `offset`: [*start, *end), in code points. A word
// runs from where it starts to where the next one does, as ATK's does.
static void span_at(const A11yText *x, u32 offset, u32 span, Arena *arena, u32 *start, u32 *end) {
    u32 total = a11y_text_length(x, A11Y_CHARS);
    offset = MIN(offset, total);
    *start = offset;
    *end = MIN(offset + 1, total);
    if (span == SPAN_CHAR) return;
    u32 line_start, line_len;
    a11y_text_line_range(x, A11Y_CHARS, a11y_text_line_of(x, A11Y_CHARS, offset), &line_start,
                         &line_len);
    if (span == SPAN_LINE) {
        *start = line_start;
        *end = line_start + line_len;
        return;
    }
    if (line_len > WORD_LINE_MAX) return;
    Str line = a11y_text_range(x, A11Y_CHARS, line_start, line_len, arena);
    u32 at = offset - line_start, index = 0, word_start = 0, word_end = line_len;
    bool before = false;
    for (usize i = 0; i < line.len; index++) {
        u32 cp;
        i += utf8_decode((const u8 *)line.ptr + i, line.len - i, &cp, NULL);
        bool in_word = word_char(cp);
        if (in_word && !before && index) {
            if (index <= at) {
                word_start = index;
            } else {
                word_end = index;
                break;
            }
        }
        before = in_word;
    }
    *start = line_start + word_start;
    *end = line_start + word_end;
}

static u32 span_of_boundary(u32 boundary) {
    return boundary == 0 ? SPAN_CHAR : boundary <= 2 ? SPAN_WORD : SPAN_LINE;
}

static u32 span_of_granularity(u32 granularity) {
    return granularity == 0 ? SPAN_CHAR : granularity == 1 ? SPAN_WORD : SPAN_LINE;
}

static void reply_span(Reply *r, const A11yText *x, u32 start, u32 end) {
    dbus_put_str(&r->body, a11y_text_range(x, A11Y_CHARS, start, end - start, r->arena));
    dbus_put_i32(&r->body, (i32)start);
    dbus_put_i32(&r->body, (i32)end);
    finish(r, "sii");
}

static void reply_no_attributes(Reply *r, const A11yText *x, bool with_range) {
    dbus_array_end(&r->body, dbus_array_begin(&r->body, 8), 8);
    if (with_range) {
        dbus_put_i32(&r->body, 0);
        dbus_put_i32(&r->body, (i32)a11y_text_length(x, A11Y_CHARS));
    }
    finish(r, with_range ? "a{ss}ii" : "a{ss}");
}

static void call_text(Reply *r, const Obj *o, AtspiRequest *request) {
    AtspiApp *app = r->app;
    ByteBuf *b = &r->body;
    const A11yText *x = o->text;
    DbusReader *a = &r->args;
    u32 total = a11y_text_length(x, A11Y_CHARS);
    bool selects = (o->node->actions & A11Y_SET_SELECTION) != 0;
    if (is(r, "GetText")) {
        i32 start = dbus_get_i32(a), end = dbus_get_i32(a);
        u32 from = MIN(at_least_0(start), total), to = end < 0 ? total : MIN((u32)end, total);
        reply_str(r, a11y_text_range(x, A11Y_CHARS, from, to > from ? to - from : 0, r->arena));
    } else if (is(r, "GetStringAtOffset") || is(r, "GetTextAtOffset") ||
               is(r, "GetTextBeforeOffset") || is(r, "GetTextAfterOffset")) {
        u32 offset = at_least_0(dbus_get_i32(a)), kind = dbus_get_u32(a);
        u32 span = is(r, "GetStringAtOffset") ? span_of_granularity(kind) : span_of_boundary(kind);
        u32 start, end;
        span_at(x, offset, span, r->arena, &start, &end);
        if (is(r, "GetTextBeforeOffset")) {
            if (start == 0)
                end = 0;
            else
                span_at(x, start - 1, span, r->arena, &start, &end);
        } else if (is(r, "GetTextAfterOffset")) {
            if (end >= total)
                start = end = total;
            else
                span_at(x, end, span, r->arena, &start, &end);
        }
        reply_span(r, x, start, end);
    } else if (is(r, "GetCharacterAtOffset")) {
        Str one = a11y_text_range(x, A11Y_CHARS, at_least_0(dbus_get_i32(a)), 1, r->arena);
        u32 cp = 0;
        if (one.len) utf8_decode((const u8 *)one.ptr, one.len, &cp, NULL);
        reply_i32(r, (i32)cp);
    } else if (is(r, "GetCharacterExtents") || is(r, "GetRangeExtents")) {
        u32 start = at_least_0(dbus_get_i32(a)), len = 1;
        if (is(r, "GetRangeExtents")) {
            u32 end = at_least_0(dbus_get_i32(a));
            len = end > start ? end - start : 0;
        }
        u32 coord = dbus_get_u32(a);
        A11yRect rect = a11y_text_range_rect(x, A11Y_CHARS, start, len);
        if (rect.w > 0 && coord == COORD_SCREEN) {
            rect.x += (f32)app->windows[o->slot].x;
            rect.y += (f32)app->windows[o->slot].y;
        }
        put_rect(b, rect);
        finish(r, "iiii");
    } else if (is(r, "GetOffsetAtPoint")) {
        f32 px = (f32)dbus_get_i32(a), py = (f32)dbus_get_i32(a);
        to_window(app, o, dbus_get_u32(a), &px, &py);
        reply_i32(r, (i32)a11y_text_index_at(x, A11Y_CHARS, px, py));
    } else if (is(r, "GetNSelections") || is(r, "GetSelection")) {
        u32 start, len;
        a11y_text_selection(x, A11Y_CHARS, &start, &len);
        if (is(r, "GetNSelections")) {
            reply_i32(r, len ? 1 : 0);
            return;
        }
        bool first = dbus_get_i32(a) == 0 && len;
        dbus_put_i32(b, first ? (i32)start : 0);
        dbus_put_i32(b, first ? (i32)(start + len) : 0);
        finish(r, "ii");
    } else if (is(r, "SetCaretOffset")) {
        u32 offset = at_least_0(dbus_get_i32(a));
        if (selects) ask(app, request, o, A11Y_REQ_SET_SELECTION, offset, 0, (Str){0});
        reply_bool(r, selects);
    } else if (is(r, "SetSelection") || is(r, "AddSelection")) {
        if (is(r, "SetSelection")) dbus_get_i32(a); // which one: there is one
        u32 start = at_least_0(dbus_get_i32(a)), end = at_least_0(dbus_get_i32(a));
        if (selects)
            ask(app, request, o, A11Y_REQ_SET_SELECTION, MIN(start, end),
                MAX(start, end) - MIN(start, end), (Str){0});
        reply_bool(r, selects);
    } else if (is(r, "RemoveSelection")) {
        u32 caret = a11y_text_to_units(x, A11Y_CHARS, x->head);
        if (selects) ask(app, request, o, A11Y_REQ_SET_SELECTION, caret, 0, (Str){0});
        reply_bool(r, selects);
    } else if (is(r, "ScrollSubstringTo")) {
        bool can = (o->node->actions & A11Y_SCROLL_TO) != 0;
        if (can) ask(app, request, o, A11Y_REQ_SCROLL_TO, 0, 0, (Str){0});
        reply_bool(r, can);
    } else if (is(r, "ScrollSubstringToPoint")) {
        reply_bool(r, false);
    } else if (is(r, "GetAttributes") || is(r, "GetAttributeRun")) {
        reply_no_attributes(r, x, true);
    } else if (is(r, "GetDefaultAttributes") || is(r, "GetDefaultAttributeSet")) {
        reply_no_attributes(r, x, false);
    } else if (is(r, "GetAttributeValue")) {
        reply_str(r, S(""));
    } else if (is(r, "GetBoundedRanges")) {
        dbus_array_end(b, dbus_array_begin(b, 8), 8);
        finish(r, "a(iisv)");
    } else {
        fail(r, E_UNKNOWN_METHOD, "no such method");
    }
}

static void call_editable(Reply *r, const Obj *o, AtspiRequest *request) {
    if (is(r, "SetTextContents")) {
        Str value = dbus_get_str(&r->args);
        bool ok = !r->args.bad && utf8_valid(value);
        if (ok) ask(r->app, request, o, A11Y_REQ_SET_VALUE, 0, 0, str_dup(r->arena, value));
        reply_bool(r, ok);
    } else if (is(r, "InsertText") || is(r, "CutText") || is(r, "DeleteText") ||
               is(r, "PasteText")) {
        // Edits are typed or pasted with the keyboard; only a whole value is set from here.
        reply_bool(r, false);
    } else if (is(r, "CopyText")) {
        finish(r, "");
    } else {
        fail(r, E_UNKNOWN_METHOD, "no such method");
    }
}

void atspi_call(AtspiApp *app, const DbusMsg *call, ByteBuf *out, AtspiRequest *request,
                Arena *arena) {
    *request = (AtspiRequest){0};
    Reply r = {.app = app, .call = call, .out = out, .arena = arena, .args = dbus_reader(call)};
    Str iface = call->interface;
    if (str_eq(iface, S(I_PEER))) {
        if (is(&r, "Ping"))
            finish(&r, "");
        else
            fail(&r, E_UNKNOWN_METHOD, "no such method");
        return;
    }
    if (str_eq(call->path, S(ATSPI_CACHE)) && str_eq(iface, S(I_CACHE)) && is(&r, "GetItems")) {
        // Nothing is cached on the other side: every question comes here.
        dbus_array_end(&r.body, dbus_array_begin(&r.body, 8), 8);
        finish(&r, "a((so)(so)(so)iiassusau)");
        return;
    }
    Obj o;
    if (!resolve(app, call->path, &o)) {
        fail(&r, E_UNKNOWN_OBJECT, "no such object");
        return;
    }
    if (str_eq(iface, S(I_INTROSPECTABLE)) && is(&r, "Introspect")) {
        reply_str(&r, S("<node/>"));
    } else if (str_eq(iface, S(I_PROPERTIES))) {
        call_properties(&r, &o);
    } else if (!has_interface(&o, iface)) {
        fail(&r, E_UNKNOWN_METHOD, "no such interface on this object");
    } else if (str_eq(iface, S(I_ACCESSIBLE))) {
        call_accessible(&r, &o);
    } else if (str_eq(iface, S(I_APPLICATION))) {
        if (is(&r, "GetLocale"))
            reply_str(&r, S("en_US"));
        else
            fail(&r, E_UNKNOWN_METHOD, "no such method");
    } else if (str_eq(iface, S(I_COMPONENT))) {
        call_component(&r, &o, request);
    } else if (str_eq(iface, S(I_ACTION))) {
        call_action(&r, &o, request);
    } else if (str_eq(iface, S(I_TEXT))) {
        call_text(&r, &o, request);
    } else {
        call_editable(&r, &o, request);
    }
}

// --- signals ---

typedef enum Any { ANY_NONE, ANY_STR, ANY_REF } Any;

typedef struct Signal {
    const char *iface, *member;
    Str path;
    Str detail;
    i32 detail1, detail2;
    Any any;
    Str text; // ANY_STR: the string; ANY_REF: the object's path
} Signal;

static void emit(AtspiApp *app, ByteBuf *out, const Signal *s) {
    ByteBuf b = {0};
    dbus_put_str(&b, s->detail);
    dbus_put_i32(&b, s->detail1);
    dbus_put_i32(&b, s->detail2);
    if (s->any == ANY_STR) {
        put_variant_str(&b, s->text);
    } else if (s->any == ANY_REF) {
        dbus_put_sig(&b, "(so)");
        put_ref(&b, app, s->text);
    } else {
        put_variant_i32(&b, 0);
    }
    dbus_array_end(&b, dbus_array_begin(&b, 8), 8);
    DbusMsg m = {.type = DBUS_SIGNAL,
                 .flags = DBUS_NO_REPLY,
                 .serial = ++app->serial,
                 .path = s->path,
                 .interface = str_from_cstr(s->iface),
                 .member = str_from_cstr(s->member),
                 .signature = S("siiva{sv}"),
                 .body = {(const char *)b.items, b.len}};
    dbus_encode(out, &m);
    array_free(&b);
}

static Str parent_path(Arena *arena, u32 slot, const A11yNode *n) {
    return n->parent ? atspi_path(arena, slot, n->parent) : S(ATSPI_ROOT);
}

static void emit_state(AtspiApp *app, ByteBuf *out, Str path, const char *state, bool on) {
    emit(app, out,
         &(Signal){.iface = I_EVENT_OBJECT,
                   .member = "StateChanged",
                   .path = path,
                   .detail = str_from_cstr(state),
                   .detail1 = on});
}

static void emit_child(AtspiApp *app, ByteBuf *out, u32 slot, const A11yNode *n, bool added,
                       Arena *arena) {
    emit(app, out,
         &(Signal){.iface = I_EVENT_OBJECT,
                   .member = "ChildrenChanged",
                   .path = parent_path(arena, slot, n),
                   .detail = added ? S("add") : S("remove"),
                   .detail1 = (i32)n->order,
                   .any = ANY_REF,
                   .text = atspi_path(arena, slot, n->id)});
}

static void emit_text_change(AtspiApp *app, ByteBuf *out, Str path, const A11yText *x,
                             bool inserted, u32 at_byte, u32 bytes, Arena *arena) {
    u32 start = a11y_text_to_units(x, A11Y_CHARS, at_byte);
    u32 len = a11y_text_to_units(x, A11Y_CHARS, at_byte + bytes) - start;
    if (!len) return;
    emit(app, out,
         &(Signal){.iface = I_EVENT_OBJECT,
                   .member = "TextChanged",
                   .path = path,
                   .detail = inserted ? S("insert") : S("delete"),
                   .detail1 = (i32)start,
                   .detail2 = (i32)len,
                   .any = ANY_STR,
                   .text = a11y_text_range(x, A11Y_CHARS, start, len, arena)});
}

static void changed(AtspiApp *app, u32 slot, const A11yTree *old, const A11yEvent *e, ByteBuf *out,
                    Arena *arena) {
    const A11yNode *n = e->node, *was = a11y_find(old, e->id);
    Str path = atspi_path(arena, slot, e->id);
    Obj now = {.slot = slot, .node = n, .text = e->text};
    if (e->changes & (A11Y_CH_LABEL | A11Y_CH_VALUE) && !(e->text && !(e->changes & A11Y_CH_LABEL)))
        emit(app, out,
             &(Signal){.iface = I_EVENT_OBJECT,
                       .member = "PropertyChange",
                       .path = path,
                       .detail = S("accessible-name"),
                       .any = ANY_STR,
                       .text = name_of(&now, arena)});
    if (was && (e->changes & A11Y_CH_STATE)) {
        static const struct {
            u16 bit;
            const char *name;
            bool inverted;
        } k_states[] = {
            {A11Y_SELECTED, "selected", false}, {A11Y_CHECKED, "checked", false},
            {A11Y_EXPANDED, "expanded", false}, {A11Y_MIXED, "indeterminate", false},
            {A11Y_BUSY, "busy", false},         {A11Y_DISABLED, "enabled", true},
            {A11Y_DISABLED, "sensitive", true},
        };
        for (usize i = 0; i < ARRAY_LEN(k_states); i++) {
            bool on = (n->state & k_states[i].bit) != 0;
            if (on == ((was->state & k_states[i].bit) != 0)) continue;
            emit_state(app, out, path, k_states[i].name, on != k_states[i].inverted);
        }
    }
    const A11yText *x = e->text, *old_x = was ? text_of(old, was) : NULL;
    if (x && (e->changes & A11Y_CH_TEXT)) {
        if (old_x && x->edits == old_x->edits + 1) {
            emit_text_change(app, out, path, old_x, false, x->edit_at, x->edit_removed, arena);
            emit_text_change(app, out, path, x, true, x->edit_at, x->edit_inserted, arena);
        } else {
            // Not one edit: the whole text went and another came.
            if (old_x) emit_text_change(app, out, path, old_x, false, 0, UINT32_MAX / 2, arena);
            emit_text_change(app, out, path, x, true, 0, UINT32_MAX / 2, arena);
        }
    }
    if (x && (e->changes & (A11Y_CH_SELECTION | A11Y_CH_TEXT))) {
        emit(app, out,
             &(Signal){.iface = I_EVENT_OBJECT,
                       .member = "TextCaretMoved",
                       .path = path,
                       .detail1 = (i32)a11y_text_to_units(x, A11Y_CHARS, x->head)});
        if (x->anchor != x->head || (old_x && old_x->anchor != old_x->head))
            emit(
                app, out,
                &(Signal){.iface = I_EVENT_OBJECT, .member = "TextSelectionChanged", .path = path});
    }
}

void atspi_events(AtspiApp *app, u32 slot, const A11yTree *old, const A11yTree *now,
                  const A11yEvent *events, u32 count, ByteBuf *out, Arena *arena) {
    for (u32 i = 0; i < count; i++) {
        const A11yEvent *e = &events[i];
        if (e->kind == A11Y_EV_REMOVED) {
            const A11yNode *was = a11y_find(old, e->id);
            if (!was) continue;
            emit_child(app, out, slot, was, false, arena);
            emit_state(app, out, atspi_path(arena, slot, e->id), "defunct", true);
        } else if (e->kind == A11Y_EV_ADDED) {
            emit_child(app, out, slot, e->node, true, arena);
        } else if (e->kind == A11Y_EV_CHANGED) {
            changed(app, slot, old, e, out, arena);
        } else {
            if (old->focus && a11y_find(now, old->focus))
                emit_state(app, out, atspi_path(arena, slot, old->focus), "focused", false);
            if (e->id) emit_state(app, out, atspi_path(arena, slot, e->id), "focused", true);
        }
    }
}

// The node a window's tree starts with.
static const A11yNode *window_node(const AtspiApp *app, u32 slot) {
    const A11yTree *t = app->windows[slot].tree;
    for (usize i = 0; i < t->nodes.len; i++)
        if (!t->nodes.items[i].parent) return &t->nodes.items[i];
    return NULL;
}

void atspi_window_event(AtspiApp *app, u32 slot, bool added, ByteBuf *out, Arena *arena) {
    const A11yNode *n = window_node(app, slot);
    if (!n) return;
    Str path = atspi_path(arena, slot, n->id);
    if (added) emit_child(app, out, slot, n, true, arena);
    emit(app, out,
         &(Signal){.iface = I_EVENT_WINDOW,
                   .member = added ? "Activate" : "Destroy",
                   .path = path,
                   .detail = n->label});
    if (!added) emit_child(app, out, slot, n, false, arena);
}

void atspi_announce(AtspiApp *app, u32 slot, Str text, ByteBuf *out, Arena *arena) {
    const A11yNode *n = window_node(app, slot);
    if (!n || !text.len) return;
    emit(app, out,
         &(Signal){.iface = I_EVENT_OBJECT,
                   .member = "Announcement",
                   .path = atspi_path(arena, slot, n->id),
                   .detail1 = 1, // polite: after what is being said
                   .any = ANY_STR,
                   .text = text});
}
