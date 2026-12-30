// The D-Bus codec, the trees as AT-SPI objects, and the bridge against a bus played by the
// test itself over two Unix sockets: the session's and the accessibility one.
#include "test.h"

#include "a11y/atspi.h"
#include "a11y/atspi_bridge.h"
#include "a11y/dbus.h"
#include "platform/os.h"
#include "platform/socket.h"

#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define ACCESSIBLE "org.a11y.atspi.Accessible"
#define COMPONENT "org.a11y.atspi.Component"
#define ACTION "org.a11y.atspi.Action"
#define TEXT "org.a11y.atspi.Text"
#define EDITABLE_TEXT "org.a11y.atspi.EditableText"
#define PROPS "org.freedesktop.DBus.Properties"

// --- the codec ---

TEST(dbus_message_survives_encoding) {
    ByteBuf body = {0}, out = {0};
    dbus_put_str(&body, S("focused"));
    dbus_put_i32(&body, -7);
    dbus_put_bool(&body, true);
    DbusMsg m = {.type = DBUS_SIGNAL,
                 .flags = DBUS_NO_REPLY,
                 .serial = 9,
                 .reply_serial = 4,
                 .path = S("/org/wye/a11y/0/1"),
                 .interface = S("org.a11y.atspi.Event.Object"),
                 .member = S("StateChanged"),
                 .error_name = S("org.wye.Error"),
                 .destination = S(":1.5"),
                 .sender = S(":1.9"),
                 .signature = S("sib"),
                 .body = {(const char *)body.items, body.len}};
    dbus_encode(&out, &m);
    CHECK_EQ(out.len % 8, (body.len % 8));
    DbusMsg got;
    usize used;
    CHECK_EQ(dbus_decode((Str){(const char *)out.items, out.len}, &got, &used), 1);
    CHECK_EQ(used, out.len);
    CHECK_EQ(got.type, DBUS_SIGNAL);
    CHECK_EQ(got.flags, DBUS_NO_REPLY);
    CHECK_EQ(got.serial, 9);
    CHECK_EQ(got.reply_serial, 4);
    CHECK_STR(got.path, m.path);
    CHECK_STR(got.interface, m.interface);
    CHECK_STR(got.member, m.member);
    CHECK_STR(got.error_name, m.error_name);
    CHECK_STR(got.destination, m.destination);
    CHECK_STR(got.sender, m.sender);
    CHECK_STR(got.signature, m.signature);
    DbusReader r = dbus_reader(&got);
    CHECK_STR(dbus_get_str(&r), S("focused"));
    CHECK_EQ(dbus_get_i32(&r), -7);
    CHECK(dbus_get_bool(&r));
    CHECK(!r.bad);
    CHECK_EQ(r.pos, r.len);
    dbus_get_byte(&r); // one more than there is
    CHECK(r.bad);
    CHECK_EQ(dbus_get_u32(&r), 0);
    CHECK_EQ(dbus_get_str(&r).len, 0);
    // Every prefix is a message not yet whole; two in a row are taken one at a time.
    for (usize n = 0; n < out.len; n++)
        CHECK_EQ(dbus_decode((Str){(const char *)out.items, n}, &got, &used), 0);
    usize one = out.len;
    array_append(&out, out.items, one);
    CHECK_EQ(dbus_decode((Str){(const char *)out.items, out.len}, &got, &used), 1);
    CHECK_EQ(used, one);
    array_free(&body);
    array_free(&out);
}

TEST(dbus_decode_refuses_what_is_not_a_message) {
    DbusMsg m;
    usize used;
    CHECK_EQ(dbus_decode(S("x"), &m, &used), -1);
    CHECK_EQ(dbus_decode(S("l"), &m, &used), 0);
    CHECK_EQ(dbus_decode(S("l\1\0\2"), &m, &used), -1); // version 2
    ByteBuf out = {0};
    DbusMsg call = {.type = DBUS_CALL, .serial = 1, .path = S("/a"), .member = S("M")};
    dbus_encode(&out, &call);
    CHECK_EQ(dbus_decode((Str){(const char *)out.items, out.len}, &m, &used), 1);
    // A serial of 0, a type of 0, a body said to be enormous, a field cut short.
    ByteBuf bad = {0};
    array_append(&bad, out.items, out.len);
    memset(bad.items + 8, 0, 4);
    CHECK_EQ(dbus_decode((Str){(const char *)bad.items, bad.len}, &m, &used), -1);
    memcpy(bad.items, out.items, out.len);
    bad.items[1] = 0;
    CHECK_EQ(dbus_decode((Str){(const char *)bad.items, bad.len}, &m, &used), -1);
    memcpy(bad.items, out.items, out.len);
    bad.items[7] = 0x7f;
    CHECK_EQ(dbus_decode((Str){(const char *)bad.items, bad.len}, &m, &used), -1);
    memcpy(bad.items, out.items, out.len);
    bad.items[20] = 0xff; // the length of the path
    CHECK_EQ(dbus_decode((Str){(const char *)bad.items, bad.len}, &m, &used), -1);
    memcpy(bad.items, out.items, out.len);
    bad.items[18] = 's'; // a path that says it is a string
    CHECK_EQ(dbus_decode((Str){(const char *)bad.items, bad.len}, &m, &used), -1);
    array_free(&bad);
    array_free(&out);
}

TEST(dbus_reads_big_endian_numbers) {
    // A method return, serial 2, answering 1, with a body of one u32: 0x01020304.
    static const u8 k_msg[] = {'B', 2, 0, 1, 0, 0, 0, 4, 0,   0, 0, 2,   0, 0, 0, 15, 5, 1,
                               'u', 0, 0, 0, 0, 1, 8, 1, 'g', 0, 1, 'u', 0, 0, 1, 2,  3, 4};
    DbusMsg m;
    usize used;
    CHECK_EQ(dbus_decode((Str){(const char *)k_msg, sizeof k_msg}, &m, &used), 1);
    CHECK_EQ(used, sizeof k_msg);
    CHECK_EQ(m.serial, 2);
    CHECK_EQ(m.reply_serial, 1);
    CHECK_STR(m.signature, S("u"));
    DbusReader r = dbus_reader(&m);
    CHECK_EQ(dbus_get_u32(&r), 0x01020304);
    CHECK(!r.bad);
}

TEST(dbus_skip_passes_over_any_value) {
    ByteBuf b = {0};
    dbus_put_byte(&b, 1);
    dbus_put_sig(&b, "(si)"); // a variant holding a struct
    dbus_pad(&b, 8);
    dbus_put_str(&b, S("in"));
    dbus_put_i32(&b, 5);
    usize mark = dbus_array_begin(&b, 8); // a{sv}
    dbus_pad(&b, 8);
    dbus_put_str(&b, S("key"));
    dbus_put_sig(&b, "d");
    dbus_put_f64(&b, 1.5);
    dbus_array_end(&b, mark, 8);
    dbus_put_i16(&b, 3);
    dbus_put_u32(&b, 77);
    DbusMsg m = {.body = {(const char *)b.items, b.len}};
    DbusReader r = dbus_reader(&m);
    CHECK(dbus_skip(&r, S("yva{sv}n")));
    CHECK_EQ(dbus_get_u32(&r), 77);
    CHECK(!r.bad);
    // No signature is nothing to pass over, whatever the reader holds.
    r = dbus_reader(&m);
    CHECK(dbus_skip(&r, (Str){0}));
    CHECK_EQ(r.pos, 0);
    DbusMsg none = {0};
    r = dbus_reader(&none);
    CHECK(dbus_skip(&r, (Str){0}));
    // A variant must say what it holds.
    ByteBuf v = {0};
    dbus_put_sig(&v, "");
    DbusMsg mv = {.body = {(const char *)v.items, v.len}};
    r = dbus_reader(&mv);
    CHECK(!dbus_skip(&r, S("v")));
    array_free(&v);
    // A signature that is not one, a struct left open, an empty struct.
    r = dbus_reader(&m);
    CHECK(!dbus_skip(&r, S("z")));
    CHECK(r.bad);
    r = dbus_reader(&m);
    CHECK(!dbus_skip(&r, S("(y")));
    r = dbus_reader(&m);
    CHECK(!dbus_skip(&r, S("()")));
    // An array said to be longer than the message.
    r = dbus_reader(&m);
    r.pos = 0;
    ByteBuf lie = {0};
    dbus_put_u32(&lie, 1000);
    DbusMsg m2 = {.body = {(const char *)lie.items, lie.len}};
    r = dbus_reader(&m2);
    CHECK(!dbus_skip(&r, S("ai")));
    array_free(&lie);
    array_free(&b);
}

TEST(dbus_put_str_never_writes_what_the_bus_refuses) {
    ByteBuf b = {0};
    dbus_put_str(&b, (Str){"a\xff"
                           "b\0c\xc3\xa9",
                           7});
    DbusMsg m = {.body = {(const char *)b.items, b.len}};
    DbusReader r = dbus_reader(&m);
    CHECK_STR(dbus_get_str(&r), S("a?b?c\xc3\xa9"));
    CHECK(!r.bad);
    array_free(&b);
}

TEST(dbus_address_names_the_first_unix_path) {
    char path[64];
    CHECK(dbus_address_path(S("unix:path=/run/user/1000/bus"), path, sizeof path));
    CHECK_STR(str_from_cstr(path), S("/run/user/1000/bus"));
    CHECK(dbus_address_path(S("tcp:host=x,port=1;unix:guid=ab,path=/tmp/a%20b%2Fc;unix:path=/z"),
                            path, sizeof path));
    CHECK_STR(str_from_cstr(path), S("/tmp/a b/c"));
    CHECK(!dbus_address_path(S(""), path, sizeof path));
    CHECK(!dbus_address_path(S("unix:abstract=/tmp/dbus-x"), path, sizeof path));
    CHECK(!dbus_address_path(S("unix:path="), path, sizeof path));
    CHECK(!dbus_address_path(S("unix:path=/a%2"), path, sizeof path));
    CHECK(!dbus_address_path(S("unix:path=/a%zz"), path, sizeof path));
    CHECK(!dbus_address_path(S("unix:path=/a%00b"), path, sizeof path));
    CHECK(!dbus_address_path(S("unix:path=/a/long/path"), path, 8));
    CHECK(dbus_address_path(S("unix:path=/abcdef"), path, 8));
    CHECK(!dbus_address_path(S("unix:path=/abcdefg"), path, 8));
}

// --- the objects ---

enum { ID_WINDOW = 1, ID_BUTTON, ID_LIST, ID_ROW_A, ID_ROW_B, ID_TEXT, ID_FIELD, ID_CELL };

static A11yRect box(f32 x, f32 y, f32 w, f32 h) {
    return (A11yRect){x, y, w, h};
}

static void build(A11yTree *t, const char *text, const char *button) {
    a11y_tree_clear(t);
    a11y_add(t, ID_WINDOW, A11Y_WINDOW, S("project"), box(0, 0, 800, 600));
    a11y_push(t, ID_WINDOW);
    A11yNode *n = a11y_add(t, ID_BUTTON, A11Y_BUTTON, str_from_cstr(button), box(10, 10, 60, 20));
    n->actions = A11Y_PRESS | A11Y_FOCUS | A11Y_SHOW_MENU;
    n->shortcut = a11y_str(t, S("cmd-k"));
    a11y_add(t, ID_LIST, A11Y_LIST, S("Changes"), box(0, 40, 200, 100));
    a11y_push(t, ID_LIST);
    n = a11y_add(t, ID_ROW_A, A11Y_LIST_ITEM, S("a.c"), box(0, 40, 200, 20));
    n->index = 1, n->count = 17, n->level = 2;
    n->value = a11y_str(t, S("modified"));
    n = a11y_add(t, ID_ROW_B, A11Y_LIST_ITEM, S("b.c"), box(0, 60, 200, 20));
    n->state = A11Y_SELECTED;
    a11y_pop(t);
    n = a11y_add(t, ID_TEXT, A11Y_TEXT_AREA, S("main.c"), box(200, 0, 600, 600));
    n->actions = A11Y_FOCUS | A11Y_SET_SELECTION | A11Y_SCROLL_TO;
    Rope rope = rope_from_str(str_from_cstr(text));
    A11yText *x = a11y_set_text(t, n, &rope);
    rope_free(&rope);
    x->anchor = x->head = 2;
    x->cell_w = 10, x->line_h = 20;
    n = a11y_add(t, ID_FIELD, A11Y_TEXT_FIELD, S("Find"), box(0, 200, 100, 20));
    n->actions = A11Y_FOCUS | A11Y_SET_SELECTION | A11Y_SET_VALUE;
    rope = rope_from_str(S("needle"));
    a11y_set_text(t, n, &rope);
    rope_free(&rope);
    n = a11y_add(t, ID_CELL, A11Y_CELL, S("price"), box(0, 300, 50, 20));
    n->value = a11y_str(t, S("42"));
    n->row = 3, n->column = 2;
    a11y_pop(t);
    t->focus = ID_TEXT;
}

#define SAMPLE "hello w\xc3\xb6rld, x\nsecond line\n"

static void app_with_window(AtspiApp *app, void *key) {
    *app = (AtspiApp){0};
    snprintf(app->name, sizeof app->name, ":1.7");
    i32 slot = atspi_window(app, key, true);
    build(app->windows[slot].tree, SAMPLE, "Commit");
    app->windows[slot].x = 100;
    app->windows[slot].y = 50;
}

typedef struct Answer {
    ByteBuf bytes, body;
    DbusMsg m;
    DbusReader r;
    AtspiRequest request;
    Arena *arena;
} Answer;

static void answer_free(Answer *a) {
    array_free(&a->bytes);
    array_free(&a->body);
    if (a->arena) arena_free(a->arena);
    *a = (Answer){0};
}

// Calls a method whose arguments are in a->body, and reads the reply's header.
static void ask(AtspiApp *app, Answer *a, Str path, const char *iface, const char *member,
                const char *sig) {
    array_clear(&a->bytes);
    if (!a->arena) a->arena = arena_new(0);
    DbusMsg call = {.type = DBUS_CALL,
                    .serial = 41,
                    .path = path,
                    .interface = str_from_cstr(iface),
                    .member = str_from_cstr(member),
                    .sender = S(":1.99"),
                    .signature = str_from_cstr(sig),
                    .body = {(const char *)a->body.items, a->body.len}};
    atspi_call(app, &call, &a->bytes, &a->request, a->arena);
    usize used = 0;
    int got = dbus_decode((Str){(const char *)a->bytes.items, a->bytes.len}, &a->m, &used);
    CHECK_EQ(got, 1);
    CHECK_EQ(used, a->bytes.len);
    CHECK_EQ(a->m.reply_serial, 41);
    CHECK_STR(a->m.destination, S(":1.99"));
    a->r = dbus_reader(&a->m);
    array_clear(&a->body);
}

static Str node_path(Answer *a, u64 id) {
    if (!a->arena) a->arena = arena_new(0);
    return atspi_path(a->arena, 0, id);
}

static void ask_i(AtspiApp *app, Answer *a, u64 id, const char *iface, const char *member, i32 v) {
    dbus_put_i32(&a->body, v);
    ask(app, a, node_path(a, id), iface, member, "i");
}

static void ask_iu(AtspiApp *app, Answer *a, u64 id, const char *iface, const char *member, i32 v,
                   u32 u) {
    dbus_put_i32(&a->body, v);
    dbus_put_u32(&a->body, u);
    ask(app, a, node_path(a, id), iface, member, "iu");
}

static void get(AtspiApp *app, Answer *a, Str path, const char *iface, const char *name) {
    dbus_put_str(&a->body, str_from_cstr(iface));
    dbus_put_str(&a->body, str_from_cstr(name));
    ask(app, a, path, PROPS, "Get", "ss");
}

// A reference: the struct (so).
static Str get_ref(DbusReader *r, Str *name) {
    dbus_get_pad(r, 8);
    *name = dbus_get_str(r);
    return dbus_get_str(r);
}

TEST(atspi_window_slots_are_found_made_and_freed) {
    AtspiApp app = {0};
    int a, b;
    CHECK_EQ(atspi_window(&app, &a, false), -1);
    CHECK_EQ(atspi_window(&app, &a, true), 0);
    CHECK_EQ(atspi_window(&app, &b, true), 1);
    CHECK_EQ(atspi_window(&app, &a, true), 0);
    atspi_window_remove(&app, 0);
    CHECK_EQ(atspi_window(&app, &a, false), -1);
    CHECK_EQ(atspi_window(&app, &b, false), 1);
    CHECK_EQ(atspi_window(&app, &a, true), 0); // the first free slot again
    int keys[ATSPI_WINDOWS];
    for (u32 i = 2; i < ATSPI_WINDOWS; i++) CHECK_EQ(atspi_window(&app, &keys[i], true), (i32)i);
    CHECK_EQ(atspi_window(&app, &keys[0], true), -1); // no room
    atspi_free(&app);
    CHECK_EQ(atspi_window(&app, &b, false), -1);
}

TEST(atspi_the_application_holds_its_windows) {
    AtspiApp app;
    int key, key2;
    app_with_window(&app, &key);
    Answer a = {0};
    Str name;
    ask(&app, &a, S(ATSPI_ROOT), ACCESSIBLE, "GetRole", "");
    CHECK_STR(a.m.signature, S("u"));
    CHECK_EQ(dbus_get_u32(&a.r), 75);
    ask(&app, &a, S(ATSPI_ROOT), ACCESSIBLE, "GetRoleName", "");
    CHECK_STR(dbus_get_str(&a.r), S("application"));
    get(&app, &a, S(ATSPI_ROOT), ACCESSIBLE, "Name");
    CHECK_STR(a.m.signature, S("v"));
    CHECK_STR(dbus_get_sig(&a.r), S("s"));
    CHECK_STR(dbus_get_str(&a.r), S("Wye"));
    get(&app, &a, S(ATSPI_ROOT), ACCESSIBLE, "ChildCount");
    CHECK_STR(dbus_get_sig(&a.r), S("i"));
    CHECK_EQ(dbus_get_i32(&a.r), 1);
    // Before the registry has answered there is no desktop above; then there is.
    get(&app, &a, S(ATSPI_ROOT), ACCESSIBLE, "Parent");
    CHECK_STR(dbus_get_sig(&a.r), S("(so)"));
    CHECK_STR(get_ref(&a.r, &name), S(ATSPI_NULL));
    snprintf(app.parent_name, sizeof app.parent_name, ":1.0");
    snprintf(app.parent_path, sizeof app.parent_path, "/org/a11y/atspi/accessible/root");
    get(&app, &a, S(ATSPI_ROOT), ACCESSIBLE, "Parent");
    dbus_get_sig(&a.r);
    CHECK_STR(get_ref(&a.r, &name), S("/org/a11y/atspi/accessible/root"));
    CHECK_STR(name, S(":1.0"));
    // A second window is a second child; each knows its place.
    i32 slot = atspi_window(&app, &key2, true);
    build(app.windows[slot].tree, "x", "Push");
    ask(&app, &a, S(ATSPI_ROOT), ACCESSIBLE, "GetChildren", "");
    CHECK_STR(a.m.signature, S("a(so)"));
    dbus_get_u32(&a.r);
    CHECK_STR(get_ref(&a.r, &name), node_path(&a, ID_WINDOW));
    CHECK_STR(name, S(":1.7"));
    CHECK_STR(get_ref(&a.r, &name), atspi_path(a.arena, 1, ID_WINDOW));
    CHECK_EQ(a.r.pos, a.r.len);
    ask(&app, &a, atspi_path(a.arena, 1, ID_WINDOW), ACCESSIBLE, "GetIndexInParent", "");
    CHECK_EQ(dbus_get_i32(&a.r), 1);
    ask(&app, &a, S(ATSPI_ROOT), ACCESSIBLE, "GetIndexInParent", "");
    CHECK_EQ(dbus_get_i32(&a.r), -1);
    dbus_put_i32(&a.body, 1);
    ask(&app, &a, S(ATSPI_ROOT), ACCESSIBLE, "GetChildAtIndex", "i");
    CHECK_STR(get_ref(&a.r, &name), atspi_path(a.arena, 1, ID_WINDOW));
    get(&app, &a, node_path(&a, ID_WINDOW), ACCESSIBLE, "Parent");
    dbus_get_sig(&a.r);
    CHECK_STR(get_ref(&a.r, &name), S(ATSPI_ROOT));
    ask(&app, &a, S(ATSPI_ROOT), ACCESSIBLE, "GetInterfaces", "");
    dbus_get_u32(&a.r);
    CHECK_STR(dbus_get_str(&a.r), S(ACCESSIBLE));
    CHECK_STR(dbus_get_str(&a.r), S("org.a11y.atspi.Application"));
    CHECK_STR(dbus_get_str(&a.r), S(COMPONENT));
    CHECK_EQ(a.r.pos, a.r.len);
    // The registry numbers the application.
    dbus_put_str(&a.body, S("org.a11y.atspi.Application"));
    dbus_put_str(&a.body, S("Id"));
    dbus_put_sig(&a.body, "i");
    dbus_put_i32(&a.body, 12);
    ask(&app, &a, S(ATSPI_ROOT), PROPS, "Set", "ssv");
    CHECK_EQ(a.m.type, DBUS_RETURN);
    get(&app, &a, S(ATSPI_ROOT), "org.a11y.atspi.Application", "Id");
    dbus_get_sig(&a.r);
    CHECK_EQ(dbus_get_i32(&a.r), 12);
    get(&app, &a, S(ATSPI_ROOT), "org.a11y.atspi.Application", "ToolkitName");
    dbus_get_sig(&a.r);
    CHECK_STR(dbus_get_str(&a.r), S("Wye"));
    // Nothing else can be set, and not on a node.
    dbus_put_str(&a.body, S("org.a11y.atspi.Application"));
    dbus_put_str(&a.body, S("Id"));
    dbus_put_sig(&a.body, "i");
    dbus_put_i32(&a.body, 13);
    ask(&app, &a, node_path(&a, ID_WINDOW), PROPS, "Set", "ssv");
    CHECK_EQ(a.m.type, DBUS_ERROR);
    CHECK_EQ(app.id, 12);
    answer_free(&a);
    atspi_free(&app);
}

TEST(atspi_a_node_says_what_it_is) {
    AtspiApp app;
    int key;
    app_with_window(&app, &key);
    Answer a = {0};
    Str name;
    static const struct {
        u64 id;
        u32 role;
        const char *role_name;
    } k_roles[] = {{ID_WINDOW, 23, "window"},  {ID_BUTTON, 43, "button"},
                   {ID_LIST, 31, "list"},      {ID_ROW_A, 32, "list item"},
                   {ID_TEXT, 61, "text area"}, {ID_FIELD, 79, "text field"},
                   {ID_CELL, 56, "cell"}};
    for (usize i = 0; i < ARRAY_LEN(k_roles); i++) {
        ask(&app, &a, node_path(&a, k_roles[i].id), ACCESSIBLE, "GetRole", "");
        CHECK_EQ(dbus_get_u32(&a.r), k_roles[i].role);
        ask(&app, &a, node_path(&a, k_roles[i].id), ACCESSIBLE, "GetRoleName", "");
        CHECK_STR(dbus_get_str(&a.r), str_from_cstr(k_roles[i].role_name));
    }
    // A name is the label, with the value where there is one; a cell is its content.
    static const struct {
        u64 id;
        const char *name, *description;
    } k_names[] = {{ID_BUTTON, "Commit", ""},
                   {ID_ROW_A, "a.c, modified", ""},
                   {ID_TEXT, "main.c", ""},
                   {ID_CELL, "42", "price"}};
    for (usize i = 0; i < ARRAY_LEN(k_names); i++) {
        get(&app, &a, node_path(&a, k_names[i].id), ACCESSIBLE, "Name");
        dbus_get_sig(&a.r);
        CHECK_STR(dbus_get_str(&a.r), str_from_cstr(k_names[i].name));
        get(&app, &a, node_path(&a, k_names[i].id), ACCESSIBLE, "Description");
        dbus_get_sig(&a.r);
        CHECK_STR(dbus_get_str(&a.r), str_from_cstr(k_names[i].description));
    }
    get(&app, &a, node_path(&a, ID_ROW_B), ACCESSIBLE, "Parent");
    dbus_get_sig(&a.r);
    CHECK_STR(get_ref(&a.r, &name), node_path(&a, ID_LIST));
    get(&app, &a, node_path(&a, ID_WINDOW), ACCESSIBLE, "ChildCount");
    dbus_get_sig(&a.r);
    CHECK_EQ(dbus_get_i32(&a.r), 5);
    ask(&app, &a, node_path(&a, ID_ROW_B), ACCESSIBLE, "GetIndexInParent", "");
    CHECK_EQ(dbus_get_i32(&a.r), 1);
    ask_i(&app, &a, ID_LIST, ACCESSIBLE, "GetChildAtIndex", 1);
    CHECK_STR(get_ref(&a.r, &name), node_path(&a, ID_ROW_B));
    ask_i(&app, &a, ID_LIST, ACCESSIBLE, "GetChildAtIndex", 2);
    CHECK_STR(get_ref(&a.r, &name), S(ATSPI_NULL));
    CHECK_STR(name, S(""));
    ask_i(&app, &a, ID_LIST, ACCESSIBLE, "GetChildAtIndex", -1);
    CHECK_STR(get_ref(&a.r, &name), node_path(&a, ID_ROW_A));
    ask(&app, &a, node_path(&a, ID_LIST), ACCESSIBLE, "GetChildren", "");
    dbus_get_u32(&a.r);
    CHECK_STR(get_ref(&a.r, &name), node_path(&a, ID_ROW_A));
    CHECK_STR(get_ref(&a.r, &name), node_path(&a, ID_ROW_B));
    ask(&app, &a, node_path(&a, ID_ROW_A), ACCESSIBLE, "GetApplication", "");
    CHECK_STR(get_ref(&a.r, &name), S(ATSPI_ROOT));
    // Position in a list and depth, as attributes.
    ask(&app, &a, node_path(&a, ID_ROW_A), ACCESSIBLE, "GetAttributes", "");
    CHECK_STR(a.m.signature, S("a{ss}"));
    dbus_get_u32(&a.r);
    static const char *const k_pairs[] = {"level", "2", "posinset", "1", "setsize", "17"};
    for (usize i = 0; i < ARRAY_LEN(k_pairs); i += 2) {
        dbus_get_pad(&a.r, 8);
        CHECK_STR(dbus_get_str(&a.r), str_from_cstr(k_pairs[i]));
        CHECK_STR(dbus_get_str(&a.r), str_from_cstr(k_pairs[i + 1]));
    }
    CHECK_EQ(a.r.pos, a.r.len);
    ask(&app, &a, node_path(&a, ID_CELL), ACCESSIBLE, "GetAttributes", "");
    dbus_get_u32(&a.r);
    dbus_get_pad(&a.r, 8);
    CHECK_STR(dbus_get_str(&a.r), S("rowindex"));
    CHECK_STR(dbus_get_str(&a.r), S("3"));
    dbus_get_pad(&a.r, 8);
    CHECK_STR(dbus_get_str(&a.r), S("colindex"));
    CHECK_STR(dbus_get_str(&a.r), S("2"));
    ask(&app, &a, node_path(&a, ID_BUTTON), ACCESSIBLE, "GetAttributes", "");
    dbus_get_u32(&a.r);
    dbus_get_pad(&a.r, 8);
    CHECK_STR(dbus_get_str(&a.r), S("keyshortcuts"));
    CHECK_STR(dbus_get_str(&a.r), S("cmd-k"));
    ask(&app, &a, node_path(&a, ID_FIELD), ACCESSIBLE, "GetInterfaces", "");
    dbus_get_u32(&a.r);
    CHECK_STR(dbus_get_str(&a.r), S(ACCESSIBLE));
    CHECK_STR(dbus_get_str(&a.r), S(COMPONENT));
    CHECK_STR(dbus_get_str(&a.r), S(TEXT));
    CHECK_STR(dbus_get_str(&a.r), S(EDITABLE_TEXT));
    CHECK_EQ(a.r.pos, a.r.len);
    ask(&app, &a, node_path(&a, ID_BUTTON), ACCESSIBLE, "GetInterfaces", "");
    dbus_get_u32(&a.r);
    dbus_get_str(&a.r);
    dbus_get_str(&a.r);
    CHECK_STR(dbus_get_str(&a.r), S(ACTION));
    CHECK_EQ(a.r.pos, a.r.len);
    // Every property of an interface at once.
    dbus_put_str(&a.body, S(TEXT));
    ask(&app, &a, node_path(&a, ID_TEXT), PROPS, "GetAll", "s");
    CHECK_STR(a.m.signature, S("a{sv}"));
    dbus_get_u32(&a.r);
    dbus_get_pad(&a.r, 8);
    CHECK_STR(dbus_get_str(&a.r), S("CharacterCount"));
    CHECK_STR(dbus_get_sig(&a.r), S("i"));
    CHECK_EQ(dbus_get_i32(&a.r), 27);
    dbus_get_pad(&a.r, 8);
    CHECK_STR(dbus_get_str(&a.r), S("CaretOffset"));
    CHECK_STR(dbus_get_sig(&a.r), S("i"));
    CHECK_EQ(dbus_get_i32(&a.r), 2);
    CHECK_EQ(a.r.pos, a.r.len);
    dbus_put_str(&a.body, S(TEXT));
    ask(&app, &a, node_path(&a, ID_BUTTON), PROPS, "GetAll", "s");
    CHECK_EQ(dbus_get_u32(&a.r), 0); // a button is no text
    answer_free(&a);
    atspi_free(&app);
}

static bool has_state(const u32 st[2], u32 bit) {
    return (st[bit / 32] >> (bit % 32)) & 1;
}

static void states(AtspiApp *app, Answer *a, u64 id, u32 st[2]) {
    ask(app, a, node_path(a, id), ACCESSIBLE, "GetState", "");
    CHECK_STR(a->m.signature, S("au"));
    CHECK_EQ(dbus_get_u32(&a->r), 8);
    st[0] = dbus_get_u32(&a->r);
    st[1] = dbus_get_u32(&a->r);
}

TEST(atspi_states_follow_the_tree) {
    enum {
        ACTIVE = 1,
        BUSY = 3,
        CHECKED = 4,
        ST_EDITABLE = 7,
        ENABLED = 8,
        EXPANDABLE = 9,
        EXPANDED = 10,
        FOCUSABLE = 11,
        FOCUSED = 12,
        MODAL = 16,
        MULTI_LINE = 17,
        SELECTABLE = 22,
        SELECTED = 23,
        SENSITIVE = 24,
        SHOWING = 25,
        SINGLE_LINE = 26,
        VISIBLE = 30,
        INDETERMINATE = 32,
        CHECKABLE = 41,
        READ_ONLY = 43
    };
    AtspiApp app;
    int key;
    app_with_window(&app, &key);
    Answer a = {0};
    u32 st[2];
    states(&app, &a, ID_TEXT, st);
    CHECK(has_state(st, FOCUSED) && has_state(st, FOCUSABLE) && has_state(st, ST_EDITABLE));
    CHECK(has_state(st, MULTI_LINE) && !has_state(st, SINGLE_LINE));
    CHECK(has_state(st, ENABLED) && has_state(st, SENSITIVE));
    CHECK(has_state(st, VISIBLE) && has_state(st, SHOWING));
    CHECK(!has_state(st, ACTIVE) && !has_state(st, SELECTED) && !has_state(st, READ_ONLY));
    CHECK(!has_state(st, SELECTABLE) && !has_state(st, CHECKABLE));
    states(&app, &a, ID_FIELD, st);
    CHECK(has_state(st, SINGLE_LINE) && !has_state(st, MULTI_LINE) && !has_state(st, FOCUSED));
    states(&app, &a, ID_WINDOW, st);
    CHECK(has_state(st, ACTIVE) && !has_state(st, FOCUSABLE) && !has_state(st, ST_EDITABLE));
    states(&app, &a, ID_ROW_B, st);
    CHECK(has_state(st, SELECTED) && has_state(st, SELECTABLE));
    states(&app, &a, ID_ROW_A, st);
    CHECK(!has_state(st, SELECTED) && has_state(st, SELECTABLE));
    CHECK(!has_state(st, EXPANDABLE) && !has_state(st, BUSY) && !has_state(st, MODAL));
    // Each state of the tree, one at a time, on a node of its own.
    static const struct {
        u16 state;
        u8 role;
        u32 on[3], off[2];
    } k_cases[] = {
        {A11Y_DISABLED, A11Y_BUTTON, {VISIBLE, SHOWING, VISIBLE}, {ENABLED, SENSITIVE}},
        {A11Y_EXPANDED, A11Y_TREE_ITEM, {EXPANDABLE, EXPANDED, SELECTABLE}, {SELECTED, CHECKED}},
        {A11Y_COLLAPSED, A11Y_TREE_ITEM, {EXPANDABLE, ENABLED, SENSITIVE}, {EXPANDED, BUSY}},
        {A11Y_CHECKED, A11Y_CHECKBOX, {CHECKED, CHECKABLE, ENABLED}, {INDETERMINATE, SELECTABLE}},
        {A11Y_MIXED, A11Y_CHECKBOX, {INDETERMINATE, CHECKABLE, VISIBLE}, {CHECKED, MODAL}},
        {A11Y_BUSY, A11Y_GROUP, {BUSY, ENABLED, VISIBLE}, {CHECKABLE, EXPANDABLE}},
        {A11Y_MODAL, A11Y_DIALOG, {MODAL, ENABLED, VISIBLE}, {BUSY, READ_ONLY}},
        {A11Y_READ_ONLY, A11Y_TAB, {READ_ONLY, SELECTABLE, VISIBLE}, {ST_EDITABLE, FOCUSED}},
    };
    A11yTree *t = app.windows[0].tree;
    for (usize i = 0; i < ARRAY_LEN(k_cases); i++) {
        a11y_push(t, ID_WINDOW);
        A11yNode *n = a11y_add(t, 100 + i, k_cases[i].role, S("x"), box(0, 0, 1, 1));
        n->state = k_cases[i].state;
        a11y_pop(t);
        states(&app, &a, 100 + i, st);
        for (u32 k = 0; k < 3; k++) CHECK(has_state(st, k_cases[i].on[k]));
        for (u32 k = 0; k < 2; k++) CHECK(!has_state(st, k_cases[i].off[k]));
    }
    // A text that cannot be changed is not editable.
    A11yNode *text = (A11yNode *)a11y_find(t, ID_TEXT);
    text->state |= A11Y_READ_ONLY;
    states(&app, &a, ID_TEXT, st);
    CHECK(!has_state(st, ST_EDITABLE) && has_state(st, READ_ONLY));
    ask(&app, &a, S(ATSPI_ROOT), ACCESSIBLE, "GetState", "");
    dbus_get_u32(&a.r);
    st[0] = dbus_get_u32(&a.r);
    CHECK(has_state(st, ENABLED) && has_state(st, VISIBLE) && !has_state(st, ACTIVE));
    answer_free(&a);
    atspi_free(&app);
}

TEST(atspi_component_places_and_finds) {
    AtspiApp app;
    int key;
    app_with_window(&app, &key);
    Answer a = {0};
    Str name;
    static const struct {
        u32 coord;
        i32 x, y;
    } k_places[] = {{1, 0, 60}, {0, 100, 110}, {2, 0, 20}};
    for (usize i = 0; i < ARRAY_LEN(k_places); i++) {
        dbus_put_u32(&a.body, k_places[i].coord);
        ask(&app, &a, node_path(&a, ID_ROW_B), COMPONENT, "GetExtents", "u");
        CHECK_STR(a.m.signature, S("(iiii)"));
        CHECK_EQ(dbus_get_i32(&a.r), k_places[i].x);
        CHECK_EQ(dbus_get_i32(&a.r), k_places[i].y);
        CHECK_EQ(dbus_get_i32(&a.r), 200);
        CHECK_EQ(dbus_get_i32(&a.r), 20);
        dbus_put_u32(&a.body, k_places[i].coord);
        ask(&app, &a, node_path(&a, ID_ROW_B), COMPONENT, "GetPosition", "u");
        CHECK_EQ(dbus_get_i32(&a.r), k_places[i].x);
        CHECK_EQ(dbus_get_i32(&a.r), k_places[i].y);
    }
    ask(&app, &a, node_path(&a, ID_BUTTON), COMPONENT, "GetSize", "");
    CHECK_EQ(dbus_get_i32(&a.r), 60);
    CHECK_EQ(dbus_get_i32(&a.r), 20);
    // The application answers for its first window.
    dbus_put_u32(&a.body, 0);
    ask(&app, &a, S(ATSPI_ROOT), COMPONENT, "GetExtents", "u");
    CHECK_EQ(dbus_get_i32(&a.r), 100);
    CHECK_EQ(dbus_get_i32(&a.r), 50);
    CHECK_EQ(dbus_get_i32(&a.r), 800);
    // A point, in the window's coordinates and in the screen's.
    dbus_put_i32(&a.body, 5), dbus_put_i32(&a.body, 65), dbus_put_u32(&a.body, 1);
    ask(&app, &a, node_path(&a, ID_WINDOW), COMPONENT, "GetAccessibleAtPoint", "iiu");
    CHECK_STR(get_ref(&a.r, &name), node_path(&a, ID_ROW_B));
    dbus_put_i32(&a.body, 105), dbus_put_i32(&a.body, 115), dbus_put_u32(&a.body, 0);
    ask(&app, &a, node_path(&a, ID_WINDOW), COMPONENT, "GetAccessibleAtPoint", "iiu");
    CHECK_STR(get_ref(&a.r, &name), node_path(&a, ID_ROW_B));
    dbus_put_i32(&a.body, 5), dbus_put_i32(&a.body, 25), dbus_put_u32(&a.body, 2);
    ask(&app, &a, node_path(&a, ID_ROW_B), COMPONENT, "GetAccessibleAtPoint", "iiu");
    CHECK_STR(get_ref(&a.r, &name), node_path(&a, ID_ROW_B));
    // A point of the window that is not in the list is not the list's.
    dbus_put_i32(&a.body, 15), dbus_put_i32(&a.body, 15), dbus_put_u32(&a.body, 1);
    ask(&app, &a, node_path(&a, ID_LIST), COMPONENT, "GetAccessibleAtPoint", "iiu");
    CHECK_STR(get_ref(&a.r, &name), S(ATSPI_NULL));
    dbus_put_i32(&a.body, 15), dbus_put_i32(&a.body, 15), dbus_put_u32(&a.body, 1);
    ask(&app, &a, node_path(&a, ID_LIST), COMPONENT, "Contains", "iiu");
    CHECK(!dbus_get_bool(&a.r));
    dbus_put_i32(&a.body, 15), dbus_put_i32(&a.body, 15), dbus_put_u32(&a.body, 1);
    ask(&app, &a, node_path(&a, ID_BUTTON), COMPONENT, "Contains", "iiu");
    CHECK(dbus_get_bool(&a.r));
    ask(&app, &a, node_path(&a, ID_WINDOW), COMPONENT, "GetLayer", "");
    CHECK_EQ(dbus_get_u32(&a.r), 7);
    ask(&app, &a, node_path(&a, ID_BUTTON), COMPONENT, "GetLayer", "");
    CHECK_EQ(dbus_get_u32(&a.r), 3);
    ask(&app, &a, node_path(&a, ID_BUTTON), COMPONENT, "GetAlpha", "");
    CHECK_STR(a.m.signature, S("d"));
    CHECK_EQ(a.m.body.len, 8);
    ask(&app, &a, node_path(&a, ID_BUTTON), COMPONENT, "GetMDIZOrder", "");
    CHECK_STR(a.m.signature, S("n"));
    CHECK_EQ(a.m.body.len, 2);
    // The focus is asked of the window's thread, for what can take it.
    ask(&app, &a, node_path(&a, ID_BUTTON), COMPONENT, "GrabFocus", "");
    CHECK(dbus_get_bool(&a.r));
    CHECK(a.request.window == &key);
    CHECK_EQ(a.request.req.kind, A11Y_REQ_FOCUS);
    CHECK_EQ(a.request.req.id, ID_BUTTON);
    ask(&app, &a, node_path(&a, ID_LIST), COMPONENT, "GrabFocus", "");
    CHECK(!dbus_get_bool(&a.r));
    CHECK(a.request.window == NULL);
    ask(&app, &a, S(ATSPI_ROOT), COMPONENT, "GrabFocus", "");
    CHECK(!dbus_get_bool(&a.r));
    dbus_put_u32(&a.body, 6);
    ask(&app, &a, node_path(&a, ID_TEXT), COMPONENT, "ScrollTo", "u");
    CHECK(dbus_get_bool(&a.r));
    CHECK_EQ(a.request.req.kind, A11Y_REQ_SCROLL_TO);
    dbus_put_u32(&a.body, 6);
    ask(&app, &a, node_path(&a, ID_BUTTON), COMPONENT, "ScrollTo", "u");
    CHECK(!dbus_get_bool(&a.r));
    CHECK(a.request.window == NULL);
    ask(&app, &a, node_path(&a, ID_BUTTON), COMPONENT, "SetSize", "ii");
    CHECK_EQ(a.m.type, DBUS_RETURN);
    CHECK(!dbus_get_bool(&a.r));
    answer_free(&a);
    atspi_free(&app);
}

TEST(atspi_actions_are_named_and_asked_of_the_window) {
    AtspiApp app;
    int key;
    app_with_window(&app, &key);
    Answer a = {0};
    get(&app, &a, node_path(&a, ID_BUTTON), ACTION, "NActions");
    dbus_get_sig(&a.r);
    CHECK_EQ(dbus_get_i32(&a.r), 2);
    ask(&app, &a, node_path(&a, ID_BUTTON), ACTION, "GetActions", "");
    CHECK_STR(a.m.signature, S("a(sss)"));
    dbus_get_u32(&a.r);
    dbus_get_pad(&a.r, 8);
    CHECK_STR(dbus_get_str(&a.r), S("click"));
    CHECK_STR(dbus_get_str(&a.r), S(""));
    CHECK_STR(dbus_get_str(&a.r), S("cmd-k"));
    dbus_get_pad(&a.r, 8);
    CHECK_STR(dbus_get_str(&a.r), S("menu"));
    CHECK_STR(dbus_get_str(&a.r), S(""));
    CHECK_STR(dbus_get_str(&a.r), S(""));
    CHECK_EQ(a.r.pos, a.r.len);
    ask_i(&app, &a, ID_BUTTON, ACTION, "GetName", 1);
    CHECK_STR(dbus_get_str(&a.r), S("menu"));
    ask_i(&app, &a, ID_BUTTON, ACTION, "GetName", 2);
    CHECK_STR(dbus_get_str(&a.r), S(""));
    ask_i(&app, &a, ID_BUTTON, ACTION, "GetKeyBinding", 0);
    CHECK_STR(dbus_get_str(&a.r), S("cmd-k"));
    ask_i(&app, &a, ID_BUTTON, ACTION, "GetKeyBinding", 1);
    CHECK_STR(dbus_get_str(&a.r), S(""));
    ask_i(&app, &a, ID_BUTTON, ACTION, "DoAction", 0);
    CHECK(dbus_get_bool(&a.r));
    CHECK(a.request.window == &key);
    CHECK_EQ(a.request.req.kind, A11Y_REQ_PRESS);
    CHECK_EQ(a.request.req.id, ID_BUTTON);
    ask_i(&app, &a, ID_BUTTON, ACTION, "DoAction", 1);
    CHECK(dbus_get_bool(&a.r));
    CHECK_EQ(a.request.req.kind, A11Y_REQ_SHOW_MENU);
    ask_i(&app, &a, ID_BUTTON, ACTION, "DoAction", 2);
    CHECK(!dbus_get_bool(&a.r));
    CHECK(a.request.window == NULL);
    // No argument at all is no action.
    ask(&app, &a, node_path(&a, ID_BUTTON), ACTION, "DoAction", "");
    CHECK(!dbus_get_bool(&a.r));
    CHECK(a.request.window == NULL);
    // A list takes none, and says so as a missing interface.
    ask_i(&app, &a, ID_LIST, ACTION, "DoAction", 0);
    CHECK_EQ(a.m.type, DBUS_ERROR);
    CHECK_STR(a.m.error_name, S("org.freedesktop.DBus.Error.UnknownMethod"));
    CHECK(a.request.window == NULL);
    answer_free(&a);
    atspi_free(&app);
}

static void expect_span(Answer *a, const char *text, i32 start, i32 end) {
    CHECK_STR(a->m.signature, S("sii"));
    CHECK_STR(dbus_get_str(&a->r), str_from_cstr(text));
    CHECK_EQ(dbus_get_i32(&a->r), start);
    CHECK_EQ(dbus_get_i32(&a->r), end);
}

TEST(atspi_text_is_read_by_character_word_and_line) {
    AtspiApp app;
    int key;
    app_with_window(&app, &key);
    Answer a = {0};
    // "hello wörld, x\nsecond line\n": 27 characters, the first line 15 with its end.
    dbus_put_i32(&a.body, 6), dbus_put_i32(&a.body, 11);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "GetText", "ii");
    CHECK_STR(dbus_get_str(&a.r), S("w\xc3\xb6rld"));
    dbus_put_i32(&a.body, 15), dbus_put_i32(&a.body, -1);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "GetText", "ii");
    CHECK_STR(dbus_get_str(&a.r), S("second line\n"));
    dbus_put_i32(&a.body, -5), dbus_put_i32(&a.body, 2);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "GetText", "ii");
    CHECK_STR(dbus_get_str(&a.r), S("he"));
    dbus_put_i32(&a.body, 9), dbus_put_i32(&a.body, 3);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "GetText", "ii");
    CHECK_STR(dbus_get_str(&a.r), S(""));
    dbus_put_i32(&a.body, 20), dbus_put_i32(&a.body, 900);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "GetText", "ii");
    CHECK_STR(dbus_get_str(&a.r), S("d line\n"));
    ask_i(&app, &a, ID_TEXT, TEXT, "GetCharacterAtOffset", 7);
    CHECK_EQ(dbus_get_i32(&a.r), 0xf6);
    ask_i(&app, &a, ID_TEXT, TEXT, "GetCharacterAtOffset", 99);
    CHECK_EQ(dbus_get_i32(&a.r), 0);
    // Granularity: 0 a character, 1 a word, 3 a line.
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 7, 0);
    expect_span(&a, "\xc3\xb6", 7, 8);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 27, 0);
    expect_span(&a, "", 27, 27);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 8, 1);
    expect_span(&a, "w\xc3\xb6rld, ", 6, 13);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 6, 1);
    expect_span(&a, "w\xc3\xb6rld, ", 6, 13);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 5, 1);
    expect_span(&a, "hello ", 0, 6);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 13, 1);
    expect_span(&a, "x\n", 13, 15);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 15, 1);
    expect_span(&a, "second ", 15, 22);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 3, 3);
    expect_span(&a, "hello w\xc3\xb6rld, x\n", 0, 15);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 15, 4);
    expect_span(&a, "second line\n", 15, 27);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 14, 2);
    expect_span(&a, "hello w\xc3\xb6rld, x\n", 0, 15);
    // Boundaries: 0 a character, 1 and 2 a word, 3 to 6 a line.
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetTextAtOffset", 16, 0);
    expect_span(&a, "e", 16, 17);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetTextAtOffset", 16, 2);
    expect_span(&a, "second ", 15, 22);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetTextAtOffset", 16, 3);
    expect_span(&a, "second line\n", 15, 27);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetTextAtOffset", 16, 6);
    expect_span(&a, "second line\n", 15, 27);
    // What comes before and after: the line, the word, the character, and nothing at the ends.
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetTextBeforeOffset", 16, 5);
    expect_span(&a, "hello w\xc3\xb6rld, x\n", 0, 15);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetTextBeforeOffset", 3, 5);
    expect_span(&a, "", 0, 0);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetTextAfterOffset", 3, 5);
    expect_span(&a, "second line\n", 15, 27);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetTextAfterOffset", 16, 5);
    expect_span(&a, "", 27, 27);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetTextBeforeOffset", 8, 1);
    expect_span(&a, "hello ", 0, 6);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetTextAfterOffset", 8, 1);
    expect_span(&a, "x\n", 13, 15);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetTextBeforeOffset", 8, 0);
    expect_span(&a, "\xc3\xb6", 7, 8);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetTextAfterOffset", 8, 0);
    expect_span(&a, "l", 9, 10);
    // The last line has no end of its own.
    A11yTree *t = app.windows[0].tree;
    build(t, "one two", "Commit");
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 5, 1);
    expect_span(&a, "two", 4, 7);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 7, 1);
    expect_span(&a, "two", 4, 7);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 0, 3);
    expect_span(&a, "one two", 0, 7);
    // Nothing is said of how the text looks.
    ask_i(&app, &a, ID_TEXT, TEXT, "GetAttributes", 0);
    CHECK_STR(a.m.signature, S("a{ss}ii"));
    CHECK_EQ(dbus_get_u32(&a.r), 0);
    dbus_get_pad(&a.r, 8);
    CHECK_EQ(dbus_get_i32(&a.r), 0);
    CHECK_EQ(dbus_get_i32(&a.r), 7);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "GetDefaultAttributes", "");
    CHECK_STR(a.m.signature, S("a{ss}"));
    CHECK_EQ(a.m.body.len, 8);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "GetBoundedRanges", "");
    CHECK_STR(a.m.signature, S("a(iisv)"));
    answer_free(&a);
    atspi_free(&app);
}

TEST(atspi_a_long_line_has_characters_for_words) {
    AtspiApp app;
    int key;
    app_with_window(&app, &key);
    char *line = malloc(5001);
    memset(line, 'a', 5000);
    line[2000] = ' ';
    line[5000] = 0;
    build(app.windows[0].tree, line, "Commit");
    Answer a = {0};
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 2500, 1);
    expect_span(&a, "a", 2500, 2501);
    line[4096] = 0; // a line of exactly the limit is still searched
    build(app.windows[0].tree, line, "Commit");
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetStringAtOffset", 2500, 1);
    CHECK_EQ(dbus_get_str(&a.r).len, 2095);
    CHECK_EQ(dbus_get_i32(&a.r), 2001);
    CHECK_EQ(dbus_get_i32(&a.r), 4096);
    free(line);
    answer_free(&a);
    atspi_free(&app);
}

TEST(atspi_text_selection_and_caret) {
    AtspiApp app;
    int key;
    app_with_window(&app, &key);
    A11yTree *t = app.windows[0].tree;
    A11yText *x = &t->texts.items[0];
    Answer a = {0};
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "GetNSelections", "");
    CHECK_EQ(dbus_get_i32(&a.r), 0);
    ask_i(&app, &a, ID_TEXT, TEXT, "GetSelection", 0);
    CHECK_EQ(dbus_get_i32(&a.r), 0);
    CHECK_EQ(dbus_get_i32(&a.r), 0);
    x->anchor = 12; // after "wörld", in bytes; the cursor is at 2
    get(&app, &a, node_path(&a, ID_TEXT), TEXT, "CaretOffset");
    dbus_get_sig(&a.r);
    CHECK_EQ(dbus_get_i32(&a.r), 2);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "GetNSelections", "");
    CHECK_EQ(dbus_get_i32(&a.r), 1);
    ask_i(&app, &a, ID_TEXT, TEXT, "GetSelection", 0);
    CHECK_STR(a.m.signature, S("ii"));
    CHECK_EQ(dbus_get_i32(&a.r), 2);
    CHECK_EQ(dbus_get_i32(&a.r), 11);
    ask_i(&app, &a, ID_TEXT, TEXT, "GetSelection", 1);
    CHECK_EQ(dbus_get_i32(&a.r), 0);
    CHECK_EQ(dbus_get_i32(&a.r), 0);
    ask_i(&app, &a, ID_TEXT, TEXT, "SetCaretOffset", 9);
    CHECK(dbus_get_bool(&a.r));
    CHECK_EQ(a.request.req.kind, A11Y_REQ_SET_SELECTION);
    CHECK_EQ(a.request.req.id, ID_TEXT);
    CHECK_EQ(a.request.req.start, 9);
    CHECK_EQ(a.request.req.len, 0);
    ask_i(&app, &a, ID_TEXT, TEXT, "SetCaretOffset", -4);
    CHECK_EQ(a.request.req.start, 0);
    // A selection is given by its ends, in either order.
    dbus_put_i32(&a.body, 0), dbus_put_i32(&a.body, 8), dbus_put_i32(&a.body, 3);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "SetSelection", "iii");
    CHECK(dbus_get_bool(&a.r));
    CHECK_EQ(a.request.req.start, 3);
    CHECK_EQ(a.request.req.len, 5);
    dbus_put_i32(&a.body, 4), dbus_put_i32(&a.body, 6);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "AddSelection", "ii");
    CHECK_EQ(a.request.req.start, 4);
    CHECK_EQ(a.request.req.len, 2);
    ask_i(&app, &a, ID_TEXT, TEXT, "RemoveSelection", 0);
    CHECK(dbus_get_bool(&a.r));
    CHECK_EQ(a.request.req.start, 2);
    CHECK_EQ(a.request.req.len, 0);
    dbus_put_i32(&a.body, 0), dbus_put_i32(&a.body, 4), dbus_put_u32(&a.body, 6);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "ScrollSubstringTo", "iiu");
    CHECK(dbus_get_bool(&a.r));
    CHECK_EQ(a.request.req.kind, A11Y_REQ_SCROLL_TO);
    // A text that does not take a selection says no and asks nothing.
    A11yNode *n = (A11yNode *)a11y_find(t, ID_TEXT);
    n->actions = A11Y_FOCUS;
    ask_i(&app, &a, ID_TEXT, TEXT, "SetCaretOffset", 9);
    CHECK(!dbus_get_bool(&a.r));
    CHECK(a.request.window == NULL);
    dbus_put_i32(&a.body, 0), dbus_put_i32(&a.body, 8), dbus_put_i32(&a.body, 3);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "SetSelection", "iii");
    CHECK(!dbus_get_bool(&a.r));
    CHECK(a.request.window == NULL);
    ask_i(&app, &a, ID_TEXT, TEXT, "RemoveSelection", 0);
    CHECK(!dbus_get_bool(&a.r));
    CHECK(a.request.window == NULL);
    dbus_put_i32(&a.body, 0), dbus_put_i32(&a.body, 4), dbus_put_u32(&a.body, 6);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "ScrollSubstringTo", "iiu");
    CHECK(!dbus_get_bool(&a.r));
    CHECK(a.request.window == NULL);
    answer_free(&a);
    atspi_free(&app);
}

TEST(atspi_text_has_a_place_on_screen) {
    AtspiApp app;
    int key;
    app_with_window(&app, &key);
    A11yTree *t = app.windows[0].tree;
    A11yText *x = &t->texts.items[0];
    A11yLineSpot spots[2] = {{0, 100, 200}, {1, 120, 200}};
    x->spots = spots;
    x->spot_count = 2;
    Answer a = {0};
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetCharacterExtents", 17, 1);
    CHECK_STR(a.m.signature, S("iiii"));
    CHECK_EQ(dbus_get_i32(&a.r), 220);
    CHECK_EQ(dbus_get_i32(&a.r), 120);
    CHECK_EQ(dbus_get_i32(&a.r), 10);
    CHECK_EQ(dbus_get_i32(&a.r), 20);
    ask_iu(&app, &a, ID_TEXT, TEXT, "GetCharacterExtents", 17, 0);
    CHECK_EQ(dbus_get_i32(&a.r), 320);
    CHECK_EQ(dbus_get_i32(&a.r), 170);
    dbus_put_i32(&a.body, 1), dbus_put_i32(&a.body, 4), dbus_put_u32(&a.body, 1);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "GetRangeExtents", "iiu");
    CHECK_EQ(dbus_get_i32(&a.r), 210);
    CHECK_EQ(dbus_get_i32(&a.r), 100);
    CHECK_EQ(dbus_get_i32(&a.r), 30);
    dbus_put_i32(&a.body, 231), dbus_put_i32(&a.body, 125), dbus_put_u32(&a.body, 1);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "GetOffsetAtPoint", "iiu");
    CHECK_EQ(dbus_get_i32(&a.r), 18);
    dbus_put_i32(&a.body, 331), dbus_put_i32(&a.body, 175), dbus_put_u32(&a.body, 0);
    ask(&app, &a, node_path(&a, ID_TEXT), TEXT, "GetOffsetAtPoint", "iiu");
    CHECK_EQ(dbus_get_i32(&a.r), 18);
    x->spots = NULL;
    x->spot_count = 0;
    answer_free(&a);
    atspi_free(&app);
}

TEST(atspi_a_field_takes_a_whole_value) {
    AtspiApp app;
    int key;
    app_with_window(&app, &key);
    Answer a = {0};
    dbus_put_str(&a.body, S("new text"));
    ask(&app, &a, node_path(&a, ID_FIELD), EDITABLE_TEXT, "SetTextContents", "s");
    CHECK(dbus_get_bool(&a.r));
    CHECK_EQ(a.request.req.kind, A11Y_REQ_SET_VALUE);
    CHECK_EQ(a.request.req.id, ID_FIELD);
    CHECK_STR(a.request.req.value, S("new text"));
    ask(&app, &a, node_path(&a, ID_FIELD), EDITABLE_TEXT, "SetTextContents", "");
    CHECK(!dbus_get_bool(&a.r));
    CHECK(a.request.window == NULL);
    // Text that is not UTF-8 is refused here, before the window sees it.
    dbus_put_u32(&a.body, 2);
    array_append(&a.body, "\xff\xfe", 3);
    ask(&app, &a, node_path(&a, ID_FIELD), EDITABLE_TEXT, "SetTextContents", "s");
    CHECK(!dbus_get_bool(&a.r));
    CHECK(a.request.window == NULL);
    dbus_put_i32(&a.body, 0), dbus_put_str(&a.body, S("x")), dbus_put_i32(&a.body, 1);
    ask(&app, &a, node_path(&a, ID_FIELD), EDITABLE_TEXT, "InsertText", "isi");
    CHECK(!dbus_get_bool(&a.r));
    CHECK(a.request.window == NULL);
    // The editor is edited with the keyboard: it has no such interface.
    dbus_put_str(&a.body, S("x"));
    ask(&app, &a, node_path(&a, ID_TEXT), EDITABLE_TEXT, "SetTextContents", "s");
    CHECK_EQ(a.m.type, DBUS_ERROR);
    CHECK(a.request.window == NULL);
    answer_free(&a);
    atspi_free(&app);
}

TEST(atspi_refuses_what_it_does_not_know) {
    AtspiApp app;
    int key;
    app_with_window(&app, &key);
    Answer a = {0};
    static const char *const k_gone[] = {
        "/org/wye/a11y/0/00000000000000ff",  "/org/wye/a11y/1/0000000000000001",
        "/org/wye/a11y/99/0000000000000001", "/org/wye/a11y/0/1",
        "/org/wye/a11y/0/000000000000000g",  "/org/wye/a11y//0000000000000001",
        "/org/wye/a11y/x/0000000000000001",  "/org/wye/a11y/0/0000000000000001/",
        "/org/wye/a11y/32/0000000000000001", "/somewhere/else",
        "/org/a11y/atspi/accessible"};
    for (usize i = 0; i < ARRAY_LEN(k_gone); i++) {
        ask(&app, &a, str_from_cstr(k_gone[i]), ACCESSIBLE, "GetRole", "");
        CHECK_EQ(a.m.type, DBUS_ERROR);
        CHECK_STR(a.m.error_name, S("org.freedesktop.DBus.Error.UnknownObject"));
        CHECK_STR(a.m.signature, S("s"));
    }
    ask(&app, &a, S("/org/wye/a11y/0/0000000000000001"), ACCESSIBLE, "GetRole", "");
    CHECK_EQ(a.m.type, DBUS_RETURN);
    static const char *const k_ifaces[] = {ACCESSIBLE,
                                           COMPONENT,
                                           ACTION,
                                           TEXT,
                                           EDITABLE_TEXT,
                                           PROPS,
                                           "org.a11y.atspi.Application",
                                           "org.a11y.atspi.Table",
                                           "org.freedesktop.DBus.Peer"};
    for (usize i = 0; i < ARRAY_LEN(k_ifaces); i++) {
        Str path = i == 6 ? S(ATSPI_ROOT) : node_path(&a, i == 4 ? ID_FIELD : ID_BUTTON);
        if (i == 3) path = node_path(&a, ID_TEXT);
        ask(&app, &a, path, k_ifaces[i], "NoSuchMethod", "");
        CHECK_EQ(a.m.type, DBUS_ERROR);
        CHECK_STR(a.m.error_name, i == 5 ? S("org.freedesktop.DBus.Error.InvalidArgs")
                                         : S("org.freedesktop.DBus.Error.UnknownMethod"));
    }
    dbus_put_str(&a.body, S(ACCESSIBLE));
    dbus_put_str(&a.body, S("Name"));
    ask(&app, &a, node_path(&a, ID_BUTTON), PROPS, "Forget", "ss");
    CHECK_STR(a.m.error_name, S("org.freedesktop.DBus.Error.UnknownMethod"));
    get(&app, &a, node_path(&a, ID_BUTTON), ACCESSIBLE, "Colour");
    CHECK_STR(a.m.error_name, S("org.freedesktop.DBus.Error.InvalidArgs"));
    get(&app, &a, node_path(&a, ID_BUTTON), TEXT, "CaretOffset");
    CHECK_EQ(a.m.type, DBUS_ERROR);
    get(&app, &a, node_path(&a, ID_BUTTON), "org.a11y.atspi.Application", "Id");
    CHECK_EQ(a.m.type, DBUS_ERROR);
    ask(&app, &a, node_path(&a, ID_BUTTON), PROPS, "GetAll", "");
    CHECK_EQ(a.m.type, DBUS_ERROR);
    // What every object on a bus answers.
    ask(&app, &a, S("/anything"), "org.freedesktop.DBus.Peer", "Ping", "");
    CHECK_EQ(a.m.type, DBUS_RETURN);
    CHECK_EQ(a.m.body.len, 0);
    ask(&app, &a, S(ATSPI_ROOT), "org.freedesktop.DBus.Introspectable", "Introspect", "");
    CHECK_STR(dbus_get_str(&a.r), S("<node/>"));
    ask(&app, &a, S(ATSPI_CACHE), "org.a11y.atspi.Cache", "GetItems", "");
    CHECK_STR(a.m.signature, S("a((so)(so)(so)iiassusau)"));
    CHECK_EQ(dbus_get_u32(&a.r), 0);
    ask(&app, &a, S(ATSPI_ROOT), "org.a11y.atspi.Application", "GetLocale", "u");
    CHECK_STR(dbus_get_str(&a.r), S("en_US"));
    // A caller that wants no answer gets none, and the action is still asked.
    ByteBuf out = {0}, body = {0};
    dbus_put_i32(&body, 0);
    DbusMsg quiet = {.type = DBUS_CALL,
                     .flags = DBUS_NO_REPLY,
                     .serial = 5,
                     .path = node_path(&a, ID_BUTTON),
                     .interface = S(ACTION),
                     .member = S("DoAction"),
                     .body = {(const char *)body.items, body.len}};
    AtspiRequest request;
    u32 serial = app.serial;
    atspi_call(&app, &quiet, &out, &request, a.arena);
    CHECK_EQ(out.len, 0);
    CHECK_EQ(app.serial, serial);
    CHECK(request.window == &key);
    quiet.path = S("/nowhere");
    atspi_call(&app, &quiet, &out, &request, a.arena);
    CHECK_EQ(out.len, 0);
    CHECK(request.window == NULL);
    array_free(&body);
    array_free(&out);
    answer_free(&a);
    atspi_free(&app);
}

// --- signals ---

typedef struct Seen {
    char member[32], detail[32], path[64], text[128];
    i32 detail1, detail2;
    char any; // the variant's type: 'i', 's' or '('
} Seen;

// Decodes the signals in `bytes`.
static u32 signals(const ByteBuf *bytes, Seen *out, u32 cap) {
    u32 n = 0;
    usize at = 0;
    while (at < bytes->len && n < cap) {
        DbusMsg m;
        usize used;
        if (dbus_decode((Str){(const char *)bytes->items + at, bytes->len - at}, &m, &used) != 1) {
            CHECK(false);
            break;
        }
        at += used;
        CHECK_EQ(m.type, DBUS_SIGNAL);
        CHECK_STR(m.signature, S("siiva{sv}"));
        CHECK(str_starts_with(m.interface, S("org.a11y.atspi.Event.")));
        Seen *s = &out[n++];
        *s = (Seen){0};
        DbusReader r = dbus_reader(&m);
        snprintf(s->member, sizeof s->member, "%.*s", STR_ARG(m.member));
        snprintf(s->path, sizeof s->path, "%.*s", STR_ARG(m.path));
        Str detail = dbus_get_str(&r);
        snprintf(s->detail, sizeof s->detail, "%.*s", STR_ARG(detail));
        s->detail1 = dbus_get_i32(&r);
        s->detail2 = dbus_get_i32(&r);
        Str sig = dbus_get_sig(&r);
        s->any = sig.len ? sig.ptr[0] : 0;
        if (s->any == 's') {
            Str text = dbus_get_str(&r);
            snprintf(s->text, sizeof s->text, "%.*s", STR_ARG(text));
        } else if (s->any == '(') {
            Str name, path = get_ref(&r, &name);
            snprintf(s->text, sizeof s->text, "%.*s", STR_ARG(path));
            CHECK_STR(name, S(":1.7"));
        } else {
            CHECK_EQ(dbus_get_i32(&r), 0);
        }
        CHECK_EQ(dbus_get_u32(&r), 0); // no properties sent along
        CHECK(!r.bad);
    }
    return n;
}

static bool seen(const Seen *list, u32 n, const char *member, const char *detail, u64 id,
                 const Seen **found) {
    char path[64];
    snprintf(path, sizeof path, "/org/wye/a11y/0/%016llx", (unsigned long long)id);
    for (u32 i = 0; i < n; i++)
        if (!strcmp(list[i].member, member) && !strcmp(list[i].detail, detail) &&
            (!id || !strcmp(list[i].path, path))) {
            if (found) *found = &list[i];
            return true;
        }
    return false;
}

// The signals that take the app's window from what it holds to a tree changed by `change`.
typedef void (*ChangeFn)(A11yTree *t);

static u32 signals_of(AtspiApp *app, ChangeFn change, Seen *out, u32 cap) {
    A11yTree *now = a11y_tree_new();
    build(now, SAMPLE, "Commit");
    A11yTree *old = app->windows[0].tree;
    change(now);
    A11yEvents ev = {0};
    a11y_diff(old, now, &ev);
    ByteBuf bytes = {0};
    Arena *arena = arena_new(0);
    atspi_events(app, 0, old, now, ev.items, (u32)ev.len, &bytes, arena);
    u32 n = signals(&bytes, out, cap);
    arena_free(arena);
    array_free(&bytes);
    array_free(&ev);
    a11y_tree_free(now);
    return n;
}

static void change_nothing(A11yTree *t) {
    UNUSED(t);
}

static void change_focus(A11yTree *t) {
    t->focus = ID_BUTTON;
}

static void change_focus_to_nothing(A11yTree *t) {
    t->focus = 0;
}

static void change_names_and_states(A11yTree *t) {
    A11yNode *n = (A11yNode *)a11y_find(t, ID_BUTTON);
    n->label = a11y_str(t, S("Push"));
    n->state = A11Y_DISABLED | A11Y_BUSY;
    n = (A11yNode *)a11y_find(t, ID_ROW_A);
    n->value = a11y_str(t, S("staged"));
    n->state = A11Y_SELECTED | A11Y_CHECKED | A11Y_EXPANDED | A11Y_MIXED;
    n = (A11yNode *)a11y_find(t, ID_ROW_B);
    n->state = 0;
}

static void change_rows(A11yTree *t) {
    // The second row goes and a third comes.
    build(t, SAMPLE, "Commit");
    A11yNode *n = (A11yNode *)a11y_find(t, ID_ROW_B);
    n->id = 77;
    map_clear(&t->index);
    for (usize i = 0; i < t->nodes.len; i++) map_put(&t->index, t->nodes.items[i].id, i);
}

static void change_caret(A11yTree *t) {
    t->texts.items[0].anchor = t->texts.items[0].head = 9; // after "hello wö": 8 characters
}

static void change_selection(A11yTree *t) {
    t->texts.items[0].anchor = 0;
    t->texts.items[0].head = 5;
}

// One edit: "wörld" (6 bytes at 6) became "you".
static void change_one_edit(A11yTree *t) {
    build(t, "hello you, x\nsecond line\n", "Commit");
    A11yText *x = &t->texts.items[0];
    x->edits = 1;
    x->edit_at = 6;
    x->edit_removed = 6;
    x->edit_inserted = 3;
    x->anchor = x->head = 9;
}

// Many edits at once: nothing says where.
static void change_whole_text(A11yTree *t) {
    build(t, "other", "Commit");
    t->texts.items[0].edits = 5;
}

TEST(atspi_changes_become_signals) {
    AtspiApp app;
    int key;
    app_with_window(&app, &key);
    Seen s[32];
    const Seen *f;
    CHECK_EQ(signals_of(&app, change_nothing, s, 32), 0);

    u32 n = signals_of(&app, change_focus, s, 32);
    CHECK_EQ(n, 2);
    CHECK(seen(s, n, "StateChanged", "focused", ID_TEXT, &f) && f->detail1 == 0 && f->any == 'i');
    CHECK(seen(s, n, "StateChanged", "focused", ID_BUTTON, &f) && f->detail1 == 1);
    n = signals_of(&app, change_focus_to_nothing, s, 32);
    CHECK_EQ(n, 1);
    CHECK(seen(s, n, "StateChanged", "focused", ID_TEXT, &f) && f->detail1 == 0);

    n = signals_of(&app, change_names_and_states, s, 32);
    CHECK_EQ(n, 10);
    CHECK(seen(s, n, "PropertyChange", "accessible-name", ID_BUTTON, &f));
    CHECK_STR(str_from_cstr(f->text), S("Push"));
    CHECK(seen(s, n, "PropertyChange", "accessible-name", ID_ROW_A, &f));
    CHECK_STR(str_from_cstr(f->text), S("a.c, staged"));
    CHECK(seen(s, n, "StateChanged", "enabled", ID_BUTTON, &f) && f->detail1 == 0);
    CHECK(seen(s, n, "StateChanged", "sensitive", ID_BUTTON, &f) && f->detail1 == 0);
    CHECK(seen(s, n, "StateChanged", "busy", ID_BUTTON, &f) && f->detail1 == 1);
    CHECK(seen(s, n, "StateChanged", "selected", ID_ROW_A, &f) && f->detail1 == 1);
    CHECK(seen(s, n, "StateChanged", "checked", ID_ROW_A, &f) && f->detail1 == 1);
    CHECK(seen(s, n, "StateChanged", "expanded", ID_ROW_A, &f) && f->detail1 == 1);
    CHECK(seen(s, n, "StateChanged", "indeterminate", ID_ROW_A, &f) && f->detail1 == 1);
    CHECK(seen(s, n, "StateChanged", "selected", ID_ROW_B, &f) && f->detail1 == 0);
    CHECK(!seen(s, n, "StateChanged", "busy", ID_ROW_B, NULL));

    n = signals_of(&app, change_rows, s, 32);
    CHECK_EQ(n, 3);
    CHECK(seen(s, n, "ChildrenChanged", "remove", ID_LIST, &f) && f->detail1 == 1 && f->any == '(');
    CHECK_STR(str_from_cstr(f->text), S("/org/wye/a11y/0/0000000000000005"));
    CHECK(seen(s, n, "StateChanged", "defunct", ID_ROW_B, &f) && f->detail1 == 1);
    CHECK(seen(s, n, "ChildrenChanged", "add", ID_LIST, &f) && f->detail1 == 1);
    CHECK_STR(str_from_cstr(f->text), S("/org/wye/a11y/0/000000000000004d"));

    n = signals_of(&app, change_caret, s, 32);
    CHECK_EQ(n, 1);
    CHECK(seen(s, n, "TextCaretMoved", "", ID_TEXT, &f) && f->detail1 == 8);
    n = signals_of(&app, change_selection, s, 32);
    CHECK_EQ(n, 2);
    CHECK(seen(s, n, "TextCaretMoved", "", ID_TEXT, &f) && f->detail1 == 5);
    CHECK(seen(s, n, "TextSelectionChanged", "", ID_TEXT, NULL));

    n = signals_of(&app, change_one_edit, s, 32);
    CHECK_EQ(n, 3);
    CHECK(seen(s, n, "TextChanged", "delete", ID_TEXT, &f) && f->detail1 == 6 && f->detail2 == 5);
    CHECK_STR(str_from_cstr(f->text), S("w\xc3\xb6rld"));
    CHECK(seen(s, n, "TextChanged", "insert", ID_TEXT, &f) && f->detail1 == 6 && f->detail2 == 3);
    CHECK_STR(str_from_cstr(f->text), S("you"));
    CHECK(seen(s, n, "TextCaretMoved", "", ID_TEXT, &f) && f->detail1 == 9);
    // The order is the one a reader needs: what went, what came, where the cursor is.
    CHECK_STR(str_from_cstr(s[0].detail), S("delete"));
    CHECK_STR(str_from_cstr(s[1].detail), S("insert"));

    n = signals_of(&app, change_whole_text, s, 32);
    CHECK_EQ(n, 3);
    CHECK(seen(s, n, "TextChanged", "delete", ID_TEXT, &f) && f->detail1 == 0 && f->detail2 == 27);
    CHECK(seen(s, n, "TextChanged", "insert", ID_TEXT, &f) && f->detail1 == 0 && f->detail2 == 5);
    CHECK_STR(str_from_cstr(f->text), S("other"));
    atspi_free(&app);
}

TEST(atspi_windows_and_announcements_are_signalled) {
    AtspiApp app;
    int key, key2;
    app_with_window(&app, &key);
    ByteBuf bytes = {0};
    Arena *arena = arena_new(0);
    Seen s[8];
    const Seen *f;
    atspi_window_event(&app, 0, true, &bytes, arena);
    u32 n = signals(&bytes, s, 8);
    CHECK_EQ(n, 2);
    CHECK_STR(str_from_cstr(s[0].member), S("ChildrenChanged"));
    CHECK_STR(str_from_cstr(s[0].detail), S("add"));
    CHECK_STR(str_from_cstr(s[0].path), S(ATSPI_ROOT));
    CHECK_STR(str_from_cstr(s[0].text), S("/org/wye/a11y/0/0000000000000001"));
    CHECK(seen(s, n, "Activate", "project", ID_WINDOW, NULL));
    array_clear(&bytes);
    atspi_window_event(&app, 0, false, &bytes, arena);
    n = signals(&bytes, s, 8);
    CHECK_EQ(n, 2);
    CHECK_STR(str_from_cstr(s[0].member), S("Destroy"));
    CHECK_STR(str_from_cstr(s[1].detail), S("remove"));
    array_clear(&bytes);
    atspi_announce(&app, 0, S("saved main.c"), &bytes, arena);
    n = signals(&bytes, s, 8);
    CHECK_EQ(n, 1);
    CHECK(seen(s, n, "Announcement", "", ID_WINDOW, &f) && f->detail1 == 1 && f->any == 's');
    CHECK_STR(str_from_cstr(f->text), S("saved main.c"));
    // Nothing to say, or a window with nothing in it, is no signal.
    array_clear(&bytes);
    atspi_announce(&app, 0, S(""), &bytes, arena);
    i32 empty = atspi_window(&app, &key2, true);
    atspi_announce(&app, (u32)empty, S("x"), &bytes, arena);
    atspi_window_event(&app, (u32)empty, true, &bytes, arena);
    CHECK_EQ(bytes.len, 0);
    arena_free(arena);
    array_free(&bytes);
    atspi_free(&app);
}

// --- the bridge, against a bus played here ---

typedef struct Peer {
    int fd;
    ByteBuf in;
    u32 serial;
} Peer;

static bool peer_wait(int fd) {
    struct pollfd p = {.fd = fd, .events = POLLIN};
    return poll(&p, 1, 10000) > 0;
}

static int accept_one(int listen_fd) {
    if (!peer_wait(listen_fd)) return -1;
    return socket_accept(listen_fd);
}

static bool peer_fill(Peer *p) {
    u8 buf[4096];
    if (!peer_wait(p->fd)) return false;
    ssize_t n = read(p->fd, buf, sizeof buf);
    if (n <= 0) return false;
    array_append(&p->in, buf, (usize)n);
    return true;
}

static void peer_drop(Peer *p, usize n) {
    memmove(p->in.items, p->in.items + n, p->in.len - n);
    p->in.len -= n;
}

// The server's side of the handshake: the NUL, AUTH EXTERNAL with the user's id, BEGIN.
static bool peer_auth(Peer *p) {
    char want[64], uid[32];
    snprintf(uid, sizeof uid, "%lu", (unsigned long)getuid());
    usize n = (usize)snprintf(want, sizeof want, "AUTH EXTERNAL ");
    for (const char *c = uid; *c; c++) n += (usize)snprintf(want + n, sizeof want - n, "%02x", *c);
    snprintf(want + n, sizeof want - n, "\r\n");
    while (p->in.len < 1 + strlen(want))
        if (!peer_fill(p)) return false;
    if (p->in.items[0] != 0 || memcmp(p->in.items + 1, want, strlen(want))) return false;
    peer_drop(p, 1 + strlen(want));
    if (write(p->fd, "OK 0123456789abcdef\r\n", 21) != 21) return false;
    while (p->in.len < 7)
        if (!peer_fill(p)) return false;
    if (memcmp(p->in.items, "BEGIN\r\n", 7)) return false;
    peer_drop(p, 7);
    return true;
}

// The next message; its strings are valid until the one after.
static bool peer_read(Peer *p, DbusMsg *m, ByteBuf *keep) {
    for (;;) {
        usize used;
        int got = dbus_decode((Str){(const char *)p->in.items, p->in.len}, m, &used);
        if (got < 0) return false;
        if (got == 1) {
            array_clear(keep);
            array_append(keep, p->in.items, used);
            peer_drop(p, used);
            return dbus_decode((Str){(const char *)keep->items, keep->len}, m, &used) == 1;
        }
        if (!peer_fill(p)) return false;
    }
}

static bool peer_send(Peer *p, DbusMsg *m, const ByteBuf *body) {
    ByteBuf out = {0};
    m->serial = ++p->serial;
    if (body) m->body = (Str){(const char *)body->items, body->len};
    dbus_encode(&out, m);
    bool ok = write(p->fd, out.items, out.len) == (ssize_t)out.len;
    array_free(&out);
    return ok;
}

// Reads a call to `member` and answers it with `body`.
static bool peer_serve(Peer *p, const char *member, const char *sig, const ByteBuf *body,
                       ByteBuf *keep, DbusMsg *call) {
    if (!peer_read(p, call, keep)) return false;
    if (call->type != DBUS_CALL || !str_eq(call->member, str_from_cstr(member))) return false;
    DbusMsg reply = {.type = DBUS_RETURN,
                     .reply_serial = call->serial,
                     .signature = str_from_cstr(sig),
                     .sender = S("org.freedesktop.DBus")};
    return peer_send(p, &reply, body);
}

static atomic_int g_request_kind;
static atomic_ullong g_request_id;
static atomic_uintptr_t g_request_window;
static atomic_int g_changes;

static void on_request(void *window, const A11yRequest *req) {
    atomic_store(&g_request_window, (uintptr_t)window);
    atomic_store(&g_request_id, req->id);
    atomic_store(&g_request_kind, req->kind + 1);
}

static void on_changed(void) {
    atomic_fetch_add(&g_changes, 1);
}

static bool until(const AtspiBridge *b, AtspiBridgeState state, bool screen_reader) {
    for (u32 i = 0; i < 2000; i++) {
        if (atspi_bridge_state(b) == state && atspi_bridge_screen_reader(b) == screen_reader)
            return true;
        os_sleep_ms(5);
    }
    return false;
}

TEST(atspi_bridge_registers_answers_and_signals) {
    char session_path[96], a11y_path[96];
    snprintf(session_path, sizeof session_path, "/tmp/wye-atspi-%d-s.sock", (int)getpid());
    snprintf(a11y_path, sizeof a11y_path, "/tmp/wye-atspi-%d-a.sock", (int)getpid());
    test_temp_path(session_path);
    test_temp_path(a11y_path);
    int session_listen = socket_listen_unix(session_path);
    int a11y_listen = socket_listen_unix(a11y_path);
    CHECK(session_listen >= 0 && a11y_listen >= 0);
    atomic_store(&g_request_kind, 0);
    atomic_store(&g_changes, 0);

    char address[160];
    snprintf(address, sizeof address, "unix:path=%s,guid=00", session_path);
    AtspiBridge *b = atspi_bridge_start(&(AtspiBridgeConfig){
        .address = str_from_cstr(address), .request = on_request, .changed = on_changed});
    CHECK_EQ(atspi_bridge_state(b), ATSPI_BRIDGE_CONNECTING);
    CHECK(!atspi_bridge_screen_reader(b));

    // A window published before there is a bus is told of once there is one.
    int window;
    A11yTree *tree = a11y_tree_new();
    build(tree, SAMPLE, "Commit");
    atspi_bridge_publish(b, &window, tree, true, 100, 50);

    // The session bus: a name, a match, the screen reader's state, the other bus's address.
    Peer session = {.fd = accept_one(session_listen)};
    ByteBuf keep = {0}, body = {0};
    DbusMsg call;
    CHECK(session.fd >= 0 && peer_auth(&session));
    dbus_put_str(&body, S(":1.3"));
    CHECK(peer_serve(&session, "Hello", "s", &body, &keep, &call));
    CHECK_STR(call.destination, S("org.freedesktop.DBus"));
    CHECK_STR(call.path, S("/org/freedesktop/DBus"));
    array_clear(&body);
    CHECK(peer_serve(&session, "AddMatch", "", &body, &keep, &call));
    DbusReader r = dbus_reader(&call);
    CHECK(str_find(dbus_get_str(&r), S("PropertiesChanged")) != STR_NPOS);
    dbus_put_sig(&body, "b");
    dbus_put_bool(&body, true);
    CHECK(peer_serve(&session, "Get", "v", &body, &keep, &call));
    CHECK_STR(call.destination, S("org.a11y.Bus"));
    CHECK_STR(call.path, S("/org/a11y/bus"));
    r = dbus_reader(&call);
    CHECK_STR(dbus_get_str(&r), S("org.a11y.Status"));
    CHECK_STR(dbus_get_str(&r), S("ScreenReaderEnabled"));
    array_clear(&body);
    char a11y_address[160];
    snprintf(a11y_address, sizeof a11y_address, "unix:path=%s", a11y_path);
    dbus_put_str(&body, str_from_cstr(a11y_address));
    CHECK(peer_serve(&session, "GetAddress", "s", &body, &keep, &call));
    CHECK_STR(call.interface, S("org.a11y.Bus"));

    // The accessibility bus: a name, and the application embedded under the desktop. The
    // registry asks a question of its own before it answers.
    Peer bus = {.fd = accept_one(a11y_listen)};
    CHECK(bus.fd >= 0 && peer_auth(&bus));
    array_clear(&body);
    dbus_put_str(&body, S(":1.7"));
    CHECK(peer_serve(&bus, "Hello", "s", &body, &keep, &call));
    CHECK(peer_read(&bus, &call, &keep));
    CHECK_STR(call.member, S("Embed"));
    CHECK_STR(call.destination, S("org.a11y.atspi.Registry"));
    CHECK_STR(call.path, S(ATSPI_ROOT));
    CHECK_STR(call.signature, S("(so)"));
    r = dbus_reader(&call);
    Str name;
    CHECK_STR(get_ref(&r, &name), S(ATSPI_ROOT));
    CHECK_STR(name, S(":1.7"));
    u32 embed_serial = call.serial;
    ByteBuf keep2 = {0};
    DbusMsg question = {.type = DBUS_CALL,
                        .path = S(ATSPI_ROOT),
                        .interface = S(ACCESSIBLE),
                        .member = S("GetRole"),
                        .sender = S(":1.0")};
    DbusMsg reply;
    CHECK(peer_send(&bus, &question, NULL));
    CHECK(peer_read(&bus, &reply, &keep2));
    CHECK_EQ(reply.type, DBUS_RETURN);
    CHECK_EQ(reply.reply_serial, question.serial);
    r = dbus_reader(&reply);
    CHECK_EQ(dbus_get_u32(&r), 75);
    array_clear(&body);
    dbus_pad(&body, 8);
    dbus_put_str(&body, S(":1.0"));
    dbus_put_str(&body, S("/org/a11y/atspi/accessible/root"));
    DbusMsg embedded = {.type = DBUS_RETURN, .reply_serial = embed_serial, .signature = S("(so)")};
    CHECK(peer_send(&bus, &embedded, &body));
    CHECK(until(b, ATSPI_BRIDGE_REGISTERED, true));
    CHECK(atomic_load(&g_changes) >= 1);

    // The window published earlier appears.
    CHECK(peer_read(&bus, &reply, &keep2));
    CHECK_EQ(reply.type, DBUS_SIGNAL);
    CHECK_STR(reply.member, S("ChildrenChanged"));
    CHECK_STR(reply.path, S(ATSPI_ROOT));
    CHECK(peer_read(&bus, &reply, &keep2));
    CHECK_STR(reply.member, S("Activate"));

    // A question about a node, answered from the bridge's copy; the desktop is its parent now.
    Arena *arena = arena_new(0);
    array_clear(&body);
    dbus_put_str(&body, S(ACCESSIBLE));
    dbus_put_str(&body, S("Parent"));
    DbusMsg get_parent = {.type = DBUS_CALL,
                          .path = S(ATSPI_ROOT),
                          .interface = S(PROPS),
                          .member = S("Get"),
                          .signature = S("ss"),
                          .sender = S(":1.9")};
    CHECK(peer_send(&bus, &get_parent, &body));
    CHECK(peer_read(&bus, &reply, &keep2));
    CHECK_STR(reply.destination, S(":1.9"));
    r = dbus_reader(&reply);
    dbus_get_sig(&r);
    CHECK_STR(get_ref(&r, &name), S("/org/a11y/atspi/accessible/root"));
    CHECK_STR(name, S(":1.0"));

    // The tree may be freed as soon as it is published: the bridge reads its own copy.
    a11y_tree_free(tree);
    array_clear(&body);
    dbus_put_i32(&body, 0), dbus_put_i32(&body, 5);
    DbusMsg get_text = {.type = DBUS_CALL,
                        .path = atspi_path(arena, 0, ID_TEXT),
                        .interface = S(TEXT),
                        .member = S("GetText"),
                        .signature = S("ii")};
    CHECK(peer_send(&bus, &get_text, &body));
    CHECK(peer_read(&bus, &reply, &keep2));
    r = dbus_reader(&reply);
    CHECK_STR(dbus_get_str(&r), S("hello"));

    // A press asked by the screen reader reaches the window's side before the answer does.
    array_clear(&body);
    dbus_put_i32(&body, 0);
    DbusMsg press = {.type = DBUS_CALL,
                     .path = atspi_path(arena, 0, ID_BUTTON),
                     .interface = S(ACTION),
                     .member = S("DoAction"),
                     .signature = S("i")};
    CHECK(peer_send(&bus, &press, &body));
    CHECK(peer_read(&bus, &reply, &keep2));
    r = dbus_reader(&reply);
    CHECK(dbus_get_bool(&r));
    CHECK_EQ(atomic_load(&g_request_kind), A11Y_REQ_PRESS + 1);
    CHECK_EQ(atomic_load(&g_request_id), ID_BUTTON);
    CHECK(atomic_load(&g_request_window) == (uintptr_t)&window);

    // A change of the tree is a signal; the same tree again, or one said not to have changed,
    // is none, so the announcement is the next thing read.
    tree = a11y_tree_new();
    build(tree, SAMPLE, "Push");
    atspi_bridge_publish(b, &window, tree, true, 100, 50);
    atspi_bridge_publish(b, &window, tree, true, 100, 50);
    build(tree, SAMPLE, "Never said");
    atspi_bridge_publish(b, &window, tree, false, 100, 50);
    atspi_bridge_announce(b, &window, S("3 of 17"));
    int other;
    atspi_bridge_announce(b, &other, S("from a window that is not there"));
    CHECK(peer_read(&bus, &reply, &keep2));
    CHECK_STR(reply.member, S("PropertyChange"));
    CHECK_STR(reply.path, atspi_path(arena, 0, ID_BUTTON));
    r = dbus_reader(&reply);
    CHECK_STR(dbus_get_str(&r), S("accessible-name"));
    dbus_get_i32(&r), dbus_get_i32(&r);
    dbus_get_sig(&r);
    CHECK_STR(dbus_get_str(&r), S("Push"));
    CHECK(peer_read(&bus, &reply, &keep2));
    CHECK_STR(reply.member, S("Announcement"));
    a11y_tree_free(tree);

    // The screen reader is turned off, and on again.
    for (int on = 0; on < 2; on++) {
        array_clear(&body);
        dbus_put_str(&body, S("org.a11y.Status"));
        usize mark = dbus_array_begin(&body, 8);
        dbus_pad(&body, 8);
        dbus_put_str(&body, S("IsEnabled"));
        dbus_put_sig(&body, "b");
        dbus_put_bool(&body, true);
        dbus_pad(&body, 8);
        dbus_put_str(&body, S("ScreenReaderEnabled"));
        dbus_put_sig(&body, "b");
        dbus_put_bool(&body, on);
        dbus_array_end(&body, mark, 8);
        dbus_array_end(&body, dbus_array_begin(&body, 4), 4);
        DbusMsg status = {.type = DBUS_SIGNAL,
                          .path = S("/org/a11y/bus"),
                          .interface = S(PROPS),
                          .member = S("PropertiesChanged"),
                          .signature = S("sa{sv}as")};
        int before = atomic_load(&g_changes);
        CHECK(peer_send(&session, &status, &body));
        CHECK(until(b, ATSPI_BRIDGE_REGISTERED, on));
        CHECK(atomic_load(&g_changes) > before);
    }

    // The window closes: it leaves the desktop's list, and a question about it finds nothing.
    atspi_bridge_publish(b, &window, NULL, false, 0, 0);
    atspi_bridge_publish(b, &window, NULL, false, 0, 0);
    CHECK(peer_read(&bus, &reply, &keep2));
    CHECK_STR(reply.member, S("Destroy"));
    CHECK(peer_read(&bus, &reply, &keep2));
    CHECK_STR(reply.member, S("ChildrenChanged"));
    array_clear(&body);
    CHECK(peer_send(&bus, &press, &body));
    CHECK(peer_read(&bus, &reply, &keep2));
    CHECK_EQ(reply.type, DBUS_ERROR);

    atspi_bridge_stop(b);
    atspi_bridge_stop(NULL);
    arena_free(arena);
    array_free(&keep);
    array_free(&keep2);
    array_free(&body);
    array_free(&session.in);
    array_free(&bus.in);
    close(session.fd);
    close(bus.fd);
    close(session_listen);
    close(a11y_listen);
    unlink(session_path);
    unlink(a11y_path);
}

TEST(atspi_bridge_without_a_bus_says_no_screen_reader) {
    static const char *const k_addresses[] = {"", "tcp:host=localhost,port=1",
                                              "unix:path=/tmp/wye-atspi-no-such-bus.sock"};
    for (usize i = 0; i < ARRAY_LEN(k_addresses); i++) {
        atomic_store(&g_changes, 0);
        AtspiBridge *b = atspi_bridge_start(
            &(AtspiBridgeConfig){.address = str_from_cstr(k_addresses[i]), .changed = on_changed});
        CHECK(until(b, ATSPI_BRIDGE_FAILED, false));
        CHECK_EQ(atomic_load(&g_changes), 1);
        // Publishing to it is harmless.
        int window;
        A11yTree *tree = a11y_tree_new();
        build(tree, "x", "Commit");
        atspi_bridge_publish(b, &window, tree, true, 0, 0);
        atspi_bridge_announce(b, &window, S("said to nobody"));
        atspi_bridge_publish(b, &window, NULL, false, 0, 0);
        a11y_tree_free(tree);
        atspi_bridge_stop(b);
    }
}

TEST(atspi_bridge_gives_up_on_a_bus_that_is_not_one) {
    char path[96];
    snprintf(path, sizeof path, "/tmp/wye-atspi-%d-x.sock", (int)getpid());
    test_temp_path(path);
    int listen_fd = socket_listen_unix(path);
    CHECK(listen_fd >= 0);
    char address[160];
    snprintf(address, sizeof address, "unix:path=%s", path);
    // It refuses who we are; then it lets us in and speaks something else.
    for (int round = 0; round < 2; round++) {
        AtspiBridge *b =
            atspi_bridge_start(&(AtspiBridgeConfig){.address = str_from_cstr(address)});
        Peer peer = {.fd = accept_one(listen_fd)};
        CHECK(peer.fd >= 0);
        if (round == 0) {
            CHECK(peer_fill(&peer));
            CHECK(write(peer.fd, "REJECTED EXTERNAL\r\n", 19) == 19);
        } else {
            CHECK(peer_auth(&peer));
            CHECK(write(peer.fd, "this is not a message", 21) == 21);
        }
        CHECK(until(b, ATSPI_BRIDGE_FAILED, false));
        atspi_bridge_stop(b);
        array_free(&peer.in);
        close(peer.fd);
    }
    close(listen_fd);
    unlink(path);
}
