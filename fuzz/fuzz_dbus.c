// What the bus sends an application: bytes that may be messages, and calls on its objects.
// The decoder refuses or decodes without reading outside the input, and what it decodes
// survives being skipped by its own signature. Then calls are made against a small tree,
// first the input's own messages, then ones built from its bytes with real interface and
// method names so that every handler is reached with arbitrary arguments: each is answered
// with one whole message or, when no reply is wanted, with none.
#include "a11y/atspi.h"
#include "a11y/dbus.h"

#include <string.h>

static const char *const k_ifaces[] = {
    "org.a11y.atspi.Accessible", "org.a11y.atspi.Application",
    "org.a11y.atspi.Component",  "org.a11y.atspi.Action",
    "org.a11y.atspi.Text",       "org.a11y.atspi.EditableText",
    "org.a11y.atspi.Cache",      "org.freedesktop.DBus.Properties",
    "org.freedesktop.DBus.Peer", "org.freedesktop.DBus.Introspectable",
};
static const char *const k_members[] = {
    "GetChildAtIndex",
    "GetChildren",
    "GetIndexInParent",
    "GetRelationSet",
    "GetRole",
    "GetRoleName",
    "GetState",
    "GetAttributes",
    "GetApplication",
    "GetInterfaces",
    "GetLocale",
    "Contains",
    "GetAccessibleAtPoint",
    "GetExtents",
    "GetPosition",
    "GetSize",
    "GetLayer",
    "GetMDIZOrder",
    "GrabFocus",
    "GetAlpha",
    "ScrollTo",
    "SetExtents",
    "GetDescription",
    "GetName",
    "GetKeyBinding",
    "GetActions",
    "DoAction",
    "GetStringAtOffset",
    "GetText",
    "SetCaretOffset",
    "GetTextBeforeOffset",
    "GetTextAtOffset",
    "GetTextAfterOffset",
    "GetCharacterAtOffset",
    "GetAttributeValue",
    "GetDefaultAttributes",
    "GetCharacterExtents",
    "GetOffsetAtPoint",
    "GetNSelections",
    "GetSelection",
    "AddSelection",
    "RemoveSelection",
    "SetSelection",
    "GetRangeExtents",
    "GetBoundedRanges",
    "GetAttributeRun",
    "ScrollSubstringTo",
    "SetTextContents",
    "InsertText",
    "CopyText",
    "GetItems",
    "Get",
    "GetAll",
    "Set",
    "Ping",
    "Introspect",
};
static const char *const k_paths[] = {
    ATSPI_ROOT,
    ATSPI_CACHE,
    "/org/wye/a11y/0/0000000000000001",
    "/org/wye/a11y/0/0000000000000002",
    "/org/wye/a11y/0/0000000000000003",
    "/org/wye/a11y/0/0000000000000004",
    "/org/wye/a11y/1/0000000000000001",
};

static void build(A11yTree *t, Str text) {
    a11y_add(t, 1, A11Y_WINDOW, S("window"), (A11yRect){0, 0, 800, 600});
    a11y_push(t, 1);
    A11yNode *n = a11y_add(t, 2, A11Y_BUTTON, S("Commit"), (A11yRect){10, 10, 60, 20});
    n->actions = A11Y_PRESS | A11Y_FOCUS | A11Y_SHOW_MENU;
    n = a11y_add(t, 3, A11Y_TEXT_AREA, S("main.c"), (A11yRect){0, 40, 400, 300});
    n->actions = A11Y_FOCUS | A11Y_SET_SELECTION | A11Y_SCROLL_TO;
    Rope rope = rope_from_str(text);
    A11yText *x = a11y_set_text(t, n, &rope);
    x->head = (u32)(text.len / 2);
    x->anchor = (u32)(text.len / 3);
    x->cell_w = 8, x->line_h = 16;
    n = a11y_add(t, 4, A11Y_TEXT_FIELD, S("Find"), (A11yRect){0, 400, 100, 20});
    n->actions = A11Y_FOCUS | A11Y_SET_SELECTION | A11Y_SET_VALUE;
    a11y_set_text(t, n, &rope);
    rope_free(&rope);
    a11y_pop(t);
    t->focus = 3;
}

static void call(AtspiApp *app, const DbusMsg *m, Arena *arena) {
    ByteBuf out = {0};
    AtspiRequest request;
    atspi_call(app, m, &out, &request, arena);
    if (m->flags & DBUS_NO_REPLY) {
        ASSERT(out.len == 0);
    } else {
        DbusMsg reply;
        usize used;
        ASSERT(dbus_decode((Str){(const char *)out.items, out.len}, &reply, &used) == 1);
        ASSERT(used == out.len && reply.reply_serial == m->serial);
        ASSERT(reply.type == DBUS_RETURN || reply.type == DBUS_ERROR);
        DbusReader r = dbus_reader(&reply);
        ASSERT(dbus_skip(&r, reply.signature) && r.pos == r.len);
    }
    if (request.window) ASSERT(request.req.kind < A11Y_REQ_COUNT && request.req.id);
    array_free(&out);
    arena_clear(arena);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Str input = {(const char *)data, size};
    char path[64];
    if (dbus_address_path(input, path, sizeof path)) ASSERT(strlen(path) < sizeof path && path[0]);

    AtspiApp app = {0};
    int key;
    i32 slot = atspi_window(&app, &key, true);
    usize text_len = size > 4 ? MIN((usize)data[0], size - 4) : 0;
    build(app.windows[slot].tree, (Str){(const char *)data + size - text_len, text_len});
    Arena *arena = arena_new(0);

    // The input as a stream of messages.
    for (usize at = 0; at < size;) {
        DbusMsg m;
        usize used;
        if (dbus_decode((Str){input.ptr + at, size - at}, &m, &used) != 1) break;
        ASSERT(used >= 16 && used <= size - at);
        DbusReader r = dbus_reader(&m);
        dbus_skip(&r, m.signature);
        ASSERT(r.pos <= r.len);
        // Decoding what is encoded again gives the same message.
        ByteBuf again = {0};
        dbus_encode(&again, &m);
        DbusMsg m2;
        usize used2;
        ASSERT(dbus_decode((Str){(const char *)again.items, again.len}, &m2, &used2) == 1);
        ASSERT(m2.serial == m.serial && m2.type == m.type && str_eq(m2.body, m.body));
        ASSERT(m2.member.len == m.member.len && m2.path.len == m.path.len);
        array_free(&again);
        if (m.type == DBUS_CALL) call(&app, &m, arena);
        at += used;
    }

    // Calls with names that exist and the input's bytes as arguments.
    for (usize at = 0; at + 4 <= size;) {
        usize len = MIN((usize)data[at + 3], size - at - 4);
        DbusMsg m = {.type = DBUS_CALL,
                     .flags = data[at] & 0x80 ? DBUS_NO_REPLY : 0,
                     .big = (data[at] & 0x40) != 0,
                     .serial = 7,
                     .path = str_from_cstr(k_paths[data[at] % ARRAY_LEN(k_paths)]),
                     .interface = str_from_cstr(k_ifaces[data[at + 1] % ARRAY_LEN(k_ifaces)]),
                     .member = str_from_cstr(k_members[data[at + 2] % ARRAY_LEN(k_members)]),
                     .sender = S(":1.2"),
                     .body = {input.ptr + at + 4, len}};
        call(&app, &m, arena);
        at += 4 + len;
    }
    arena_free(arena);
    atspi_free(&app);
    return 0;
}
