// ZMTP and the Jupyter protocol: the bytes, the signatures, what messages mean, and a client
// talking to the scripted kernel (tests/fake_kernel.c) over real sockets.
#include "test.h"

#include "net/jupyter.h"
#include "net/zmtp.h"
#include "platform/os.h"
#include "platform/process.h"
#include "platform/socket.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

static Str bytes(const ByteBuf *b) {
    return (Str){(const char *)b->items, b->len};
}

TEST(zmtp_greeting_is_version_3_with_the_null_mechanism) {
    ByteBuf b = {0};
    zmtp_greeting(&b);
    CHECK_EQ(b.len, 64);
    CHECK_EQ(b.items[0], 0xFF);
    CHECK_EQ(b.items[9], 0x7F);
    CHECK_EQ(b.items[10], 3);
    CHECK_EQ(b.items[11], 0);
    CHECK(!memcmp(b.items + 12, "NULL\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 20));
    for (u32 i = 32; i < 64; i++) CHECK_EQ(b.items[i], 0);
    array_free(&b);
}

TEST(zmtp_frames_are_the_bytes_of_the_protocol) {
    ByteBuf b = {0};
    zmtp_frame(&b, S("hi"), true, false);
    CHECK_STR(bytes(&b), S("\x01\x02hi"));
    array_clear(&b);
    zmtp_frame(&b, S(""), false, false);
    CHECK_EQ(b.len, 2);
    CHECK_EQ(b.items[0], 0);
    CHECK_EQ(b.items[1], 0);
    array_clear(&b);
    // 255 bytes still fit a short frame; 256 take the long form, its size in eight bytes.
    char big[300];
    memset(big, 'x', sizeof big);
    zmtp_frame(&b, (Str){big, 255}, false, false);
    CHECK_EQ(b.len, 257);
    CHECK_EQ(b.items[0], 0);
    CHECK_EQ(b.items[1], 255);
    array_clear(&b);
    zmtp_frame(&b, (Str){big, 256}, true, false);
    CHECK_EQ(b.len, 265);
    CHECK_EQ(b.items[0], 3);
    for (u32 i = 1; i < 7; i++) CHECK_EQ(b.items[i], 0);
    CHECK_EQ(b.items[7], 1);
    CHECK_EQ(b.items[8], 0);
    array_clear(&b);
    zmtp_subscribe(&b, S(""));
    CHECK_STR(bytes(&b), ((Str){"\x00\x01\x01", 3}));
    array_clear(&b);
    zmtp_subscribe(&b, S("ab"));
    CHECK_STR(bytes(&b), ((Str){"\x00\x03\x01"
                                "ab",
                                5}));
    array_clear(&b);
    zmtp_ready(&b, "DEALER", S("me"));
    CHECK_STR(bytes(&b), ((Str){"\x04\x2b\x05READY\x0bSocket-Type\0\0\0\x06"
                                "DEALER"
                                "\x08Identity\0\0\0\x02me",
                                45}));
    array_clear(&b);
    zmtp_ready(&b, "SUB", S(""));
    CHECK_STR(bytes(&b), ((Str){"\x04\x19\x05READY\x0bSocket-Type\0\0\0\x03SUB", 27}));
    array_free(&b);
}

TEST(zmtp_reader_takes_a_conversation_a_byte_at_a_time) {
    Arena *a = arena_new(0);
    ByteBuf b = {0};
    char big[700];
    for (u32 i = 0; i < sizeof big; i++) big[i] = (char)('a' + i % 26);
    Str first[3] = {S("one"), S(""), {big, sizeof big}};
    Str second[1] = {S("alone")};
    zmtp_greeting(&b);
    zmtp_ready(&b, "ROUTER", S(""));
    zmtp_message(&b, first, 3);
    zmtp_frame(&b, (Str){"\x04PING\0\0", 7}, false, true);
    zmtp_message(&b, second, 1);

    ZmtpReader r = {0};
    Str *parts;
    u32 count;
    u32 seen[6] = {0};
    u32 messages = 0;
    for (usize i = 0; i < b.len; i++) {
        zmtp_feed(&r, b.items + i, 1);
        for (;;) {
            ZmtpEvent ev = zmtp_next(&r, a, &parts, &count);
            if (ev == ZMTP_WAIT) break;
            seen[ev]++;
            if (ev == ZMTP_READY) CHECK(!strcmp(zmtp_peer_type(&r), "ROUTER"));
            if (ev == ZMTP_COMMAND) {
                CHECK_EQ(count, 1);
                CHECK_STR(parts[0], S("PING"));
            }
            if (ev == ZMTP_MESSAGE && messages++ == 0) {
                CHECK_EQ(count, 3);
                CHECK_STR(parts[0], S("one"));
                CHECK_STR(parts[1], S(""));
                CHECK_STR(parts[2], ((Str){big, sizeof big}));
            } else if (ev == ZMTP_MESSAGE) {
                CHECK_EQ(count, 1);
                CHECK_STR(parts[0], S("alone"));
            }
        }
    }
    CHECK_EQ(seen[ZMTP_PEER], 1);
    CHECK_EQ(seen[ZMTP_READY], 1);
    CHECK_EQ(seen[ZMTP_MESSAGE], 2);
    CHECK_EQ(seen[ZMTP_COMMAND], 1);
    CHECK_EQ(seen[ZMTP_FAILED], 0);
    CHECK_STR(str_from_cstr(zmtp_error(&r)), S(""));
    zmtp_reader_free(&r);
    array_free(&b);
    arena_free(a);
}

// What the reader says of a conversation: the last event that is not ZMTP_WAIT.
static ZmtpEvent last_event(const u8 *data, usize len, char *error, usize cap) {
    Arena *a = arena_new(0);
    ZmtpReader r = {0};
    zmtp_feed(&r, data, len);
    ZmtpEvent last = ZMTP_WAIT;
    for (;;) {
        Str *parts;
        u32 count;
        ZmtpEvent ev = zmtp_next(&r, a, &parts, &count);
        if (ev == ZMTP_WAIT) break;
        last = ev;
        if (ev == ZMTP_FAILED) break;
    }
    snprintf(error, cap, "%s", zmtp_error(&r));
    // After a failure nothing more is read.
    if (last == ZMTP_FAILED) {
        Str *parts;
        u32 count;
        zmtp_feed(&r, data, len);
        CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_FAILED);
    }
    zmtp_reader_free(&r);
    arena_free(a);
    return last;
}

TEST(zmtp_reader_refuses_what_is_not_the_protocol) {
    char why[64];
    ByteBuf hello = {0}, b = {0};
    zmtp_greeting(&hello);
    CHECK_EQ(last_event(hello.items, hello.len, why, sizeof why), ZMTP_PEER);
    CHECK_EQ(last_event(hello.items, 63, why, sizeof why), ZMTP_WAIT);

    CHECK_EQ(last_event((const u8 *)"GET / HTTP/1.1", 14, why, sizeof why), ZMTP_FAILED);
    CHECK(!strcmp(why, "not a ZeroMQ peer"));
    // The signature's last byte, the version and the mechanism.
    array_append(&b, hello.items, hello.len);
    b.items[9] = 0x7E;
    CHECK_EQ(last_event(b.items, 10, why, sizeof why), ZMTP_FAILED);
    CHECK(!strcmp(why, "not a ZeroMQ peer"));
    b.items[9] = 0x7F;
    b.items[10] = 2;
    CHECK_EQ(last_event(b.items, 11, why, sizeof why), ZMTP_FAILED);
    CHECK(!strcmp(why, "the peer speaks an older ZMTP"));
    b.items[10] = 4; // a later version still greets the same way
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_PEER);
    b.items[10] = 3;
    memcpy(b.items + 12, "PLAIN", 5);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED);
    CHECK(!strcmp(why, "the peer wants a security mechanism"));
    memcpy(b.items + 12, "NULL\0", 5);
    b.items[31] = 'X'; // the mechanism's name is all twenty bytes
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED);
    b.items[31] = 0;

    // After the greeting: a message before READY, an ERROR for READY, a READY of no type.
    usize base = b.len;
    zmtp_frame(&b, S("early"), false, false);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED);
    CHECK(!strcmp(why, "a message before the handshake ended"));
    b.len = base;
    zmtp_frame(&b,
               (Str){"\x05"
                     "ERROR\x03no!",
                     10},
               false, true);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED);
    CHECK(!strcmp(why, "the peer refused the connection"));
    b.len = base;
    zmtp_frame(&b, (Str){"\x05READY", 6}, false, true);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED);
    CHECK(!strcmp(why, "a READY without a socket type"));
    b.len = base;
    zmtp_frame(&b, (Str){"\x05READY\x0bsocket-type\0\0\0\x03pub", 25}, false, true);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED); // not a type's letters
    b.len = base;
    zmtp_frame(&b, (Str){"\x05READY\x0bsocket-type\0\0\0\x03PUB", 25}, false, true);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_READY);
    b.len = base;
    zmtp_frame(&b, (Str){"\x05READY\x0bSocket-Type\0\0\0\x09PUB", 25}, false, true);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED); // a value past the end

    // After READY.
    b.len = base;
    zmtp_ready(&b, "PUB", S(""));
    base = b.len;
    array_push(&b, 0x08);
    array_push(&b, 0x00);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED);
    CHECK(!strcmp(why, "a frame with unknown flags"));
    b.len = base;
    array_push(&b, 0x05); // a command that says more follows
    array_push(&b, 0x00);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED);
    CHECK(!strcmp(why, "a command in parts"));
    b.len = base;
    zmtp_frame(&b, S(""), false, true);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED);
    CHECK(!strcmp(why, "a command without a name"));
    b.len = base;
    zmtp_frame(&b, (Str){"\x09PING", 5}, false, true);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED);
    b.len = base;
    zmtp_frame(&b, (Str){"\x04PING", 5}, false, true); // the name is the whole frame
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_COMMAND);
    b.len = base;
    zmtp_frame(&b, S("part"), true, false);
    zmtp_frame(&b, (Str){"\x04PING", 5}, false, true);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED);
    CHECK(!strcmp(why, "a command inside a message"));
    // A frame that says it is larger than any allowed, before its bytes arrive.
    b.len = base;
    u8 huge[9] = {0x02, 0, 0, 0, 0, 0x04, 0, 0, 0x01};
    array_append(&b, huge, 9);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED);
    CHECK(!strcmp(why, "a frame that is too large"));
    b.len = base;
    u8 most[9] = {0x02, 0, 0, 0, 0, 0x04, 0, 0, 0}; // the limit itself only waits
    array_append(&b, most, 9);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_READY);
    // As many parts as allowed, and one more.
    b.len = base;
    for (u32 i = 0; i < ZMTP_MAX_PARTS; i++) zmtp_frame(&b, S("p"), i + 1 < ZMTP_MAX_PARTS, false);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_MESSAGE);
    b.len = base;
    for (u32 i = 0; i <= ZMTP_MAX_PARTS; i++) zmtp_frame(&b, S("p"), i < ZMTP_MAX_PARTS, false);
    CHECK_EQ(last_event(b.items, b.len, why, sizeof why), ZMTP_FAILED);
    CHECK(!strcmp(why, "a message of too many parts"));
    array_free(&b);
    array_free(&hello);
}

// What the reader says of a READY command with these properties after the greeting, and the
// type it then names.
static ZmtpEvent ready_with(const char *props, usize len, char *type, usize cap) {
    Arena *a = arena_new(0);
    ByteBuf b = {0}, body = {0};
    zmtp_greeting(&b);
    array_append(&body, (const u8 *)"\x05READY", 6);
    array_append(&body, (const u8 *)props, len);
    zmtp_frame(&b, (Str){(char *)body.items, body.len}, false, true);
    // Two empty messages after it: zeros, which a length read past the command would find.
    zmtp_frame(&b, S(""), false, false);
    zmtp_frame(&b, S(""), false, false);
    ZmtpReader r = {0};
    zmtp_feed(&r, b.items, b.len);
    Str *parts;
    u32 count;
    CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_PEER);
    ZmtpEvent ev = zmtp_next(&r, a, &parts, &count);
    snprintf(type, cap, "%s", zmtp_peer_type(&r));
    zmtp_reader_free(&r);
    array_free(&b);
    array_free(&body);
    arena_free(a);
    return ev;
}

#define READY_WITH(literal) ready_with(literal, sizeof(literal) - 1, type, sizeof type)

TEST(zmtp_ready_properties_are_read_to_their_last_byte) {
    char type[32];
    // Any capital letters are a type, from one letter to fifteen.
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x01X"), ZMTP_READY);
    CHECK(!strcmp(type, "X"));
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x02"
                        "AZ"),
             ZMTP_READY);
    CHECK(!strcmp(type, "AZ"));
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x0f"
                        "ABCDEFGHIJKLMNO"),
             ZMTP_READY);
    CHECK(!strcmp(type, "ABCDEFGHIJKLMNO"));
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x10"
                        "ABCDEFGHIJKLMNOP"),
             ZMTP_FAILED);
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x02"
                        "A@"),
             ZMTP_FAILED);
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x02"
                        "A["),
             ZMTP_FAILED);
    // Another name of eleven letters is another property.
    CHECK_EQ(READY_WITH("\x0bSocket-Typo\0\0\0\x03PUB"), ZMTP_FAILED);
    CHECK_EQ(READY_WITH("\x0bSocket-Typo\0\0\0\x03PUB\x0bSocket-Type\0\0\0\x03SUB"), ZMTP_READY);
    CHECK(!strcmp(type, "SUB"));
    // Said twice, the last one counts, whole; one that is empty or too long spoils the first.
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x06ROUTER\x0bSocket-Type\0\0\0\x03PUB"), ZMTP_READY);
    CHECK(!strcmp(type, "PUB"));
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x03PUB\x0bSocket-Type\0\0\0\0"), ZMTP_FAILED);
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x03PUB\x0bSocket-Type\0\0\0\x10"
                        "ABCDEFGHIJKLMNOP"),
             ZMTP_FAILED);
    // A property with an empty value that ends the command is whole.
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x03PUB\x01X\0\0\0\0"), ZMTP_READY);
    CHECK(!strcmp(type, "PUB"));
    // A name of no letters, and a property cut before or inside its length.
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x03PUB\0"), ZMTP_FAILED);
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x03PUB\x01X"), ZMTP_FAILED);
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x03PUB\x01X\0\0\0"), ZMTP_FAILED);
    // A length that lies in any of its first three bytes.
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x03PUB\x01X\x01\0\0\0"), ZMTP_FAILED);
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x03PUB\x01X\0\x01\0\0"), ZMTP_FAILED);
    CHECK_EQ(READY_WITH("\x0bSocket-Type\0\0\0\x03PUB\x01X\0\0\x01\0"), ZMTP_FAILED);

    // Values of 256, 65536 and 16777216 bytes: each byte of the length is read in its place.
    for (u32 shift = 8; shift <= 24; shift += 8) {
        usize value = (usize)1 << shift;
        static const char head[] = "\x0bSocket-Type\0\0\0\x03PUB\x01X";
        usize len = sizeof head - 1 + 4 + value;
        char *props = calloc(len, 1);
        memcpy(props, head, sizeof head - 1);
        props[sizeof head - 1 + (3 - shift / 8)] = 1;
        CHECK_EQ(ready_with(props, len, type, sizeof type), ZMTP_READY);
        CHECK_EQ(ready_with(props, len - 1, type, sizeof type), ZMTP_FAILED);
        free(props);
    }
}

TEST(zmtp_reader_says_nothing_while_it_waits_and_after_it_failed) {
    Arena *a = arena_new(0);
    ZmtpReader r = {0};
    Str *parts = (Str *)a;
    u32 count = 7;
    // Nothing fed, and a greeting not whole: nothing to give.
    CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_WAIT);
    CHECK(parts == NULL);
    CHECK_EQ(count, 0);
    // One byte is enough to know it is not the protocol.
    zmtp_feed(&r, (const u8 *)"G", 1);
    CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_FAILED);
    zmtp_reader_free(&r);

    // After a failure the reader stays failed, whatever follows: here a message that would
    // have been read.
    ByteBuf b = {0};
    zmtp_greeting(&b);
    zmtp_ready(&b, "PUB", S(""));
    array_push(&b, 0x08);
    array_push(&b, 0x00);
    zmtp_feed(&r, b.items, b.len);
    CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_PEER);
    CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_READY);
    CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_FAILED);
    array_clear(&b);
    zmtp_frame(&b, S("late"), false, false);
    zmtp_feed(&r, b.items, b.len);
    count = 7;
    CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_FAILED);
    CHECK_EQ(count, 0);
    CHECK(!strcmp(zmtp_error(&r), "a frame with unknown flags"));
    zmtp_reader_free(&r);

    // A command whose name is said to be as long as the frame, and a long frame whose size
    // has its first byte set.
    array_clear(&b);
    zmtp_greeting(&b);
    zmtp_ready(&b, "PUB", S(""));
    usize base = b.len;
    zmtp_frame(&b, (Str){"\x05PING", 5}, false, true);
    zmtp_feed(&r, b.items, b.len);
    CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_PEER);
    CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_READY);
    CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_FAILED);
    CHECK(!strcmp(zmtp_error(&r), "a command without a name"));
    zmtp_reader_free(&r);
    b.len = base;
    u8 huge[9] = {0x02, 1, 0, 0, 0, 0, 0, 0, 0};
    array_append(&b, huge, 9);
    zmtp_feed(&r, b.items, b.len);
    CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_PEER);
    CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_READY);
    CHECK_EQ(zmtp_next(&r, a, &parts, &count), ZMTP_FAILED);
    CHECK(!strcmp(zmtp_error(&r), "a frame that is too large"));
    zmtp_reader_free(&r);

    // An identity of 255 bytes is sent; a longer one is left out.
    char id[256];
    memset(id, 'i', sizeof id);
    array_clear(&b);
    zmtp_ready(&b, "DEALER", (Str){id, 255});
    CHECK_EQ(b.len, 9 + 6 + 16 + 6 + 13 + 255);
    array_clear(&b);
    zmtp_ready(&b, "DEALER", (Str){id, 256});
    CHECK_EQ(b.len, 2 + 6 + 16 + 6);
    array_free(&b);
    arena_free(a);
}

TEST(jupyter_connection_file_round_trip) {
    Arena *a = arena_new(0);
    JupyterConnection c = {.shell_port = 5001,
                           .iopub_port = 5002,
                           .stdin_port = 5003,
                           .control_port = 5004,
                           .hb_port = 65535};
    snprintf(c.ip, sizeof c.ip, "127.0.0.1");
    snprintf(c.key, sizeof c.key, "a0b1-c2");
    Str text = jupyter_connection_write(a, &c);
    CHECK(str_find(text, S("\"transport\": \"tcp\"")) != STR_NPOS);
    CHECK(str_find(text, S("\"signature_scheme\": \"hmac-sha256\"")) != STR_NPOS);
    JupyterConnection back;
    CHECK(jupyter_connection_parse(a, text, &back));
    CHECK(!memcmp(&c, &back, sizeof c));

    // What Jupyter itself writes, with more members than are read.
    Str theirs = S("{\"shell_port\": 1, \"iopub_port\": 2, \"stdin_port\": 3, \"control_port\": 4,"
                   "\"hb_port\": 5, \"ip\": \"::1\", \"key\": \"\", \"transport\": \"tcp\","
                   "\"signature_scheme\": \"hmac-sha256\", \"kernel_name\": \"python3\"}");
    CHECK(jupyter_connection_parse(a, theirs, &back));
    CHECK(!strcmp(back.ip, "::1"));
    CHECK_EQ(back.shell_port, 1);
    CHECK_EQ(back.iopub_port, 2);
    CHECK_EQ(back.stdin_port, 3);
    CHECK_EQ(back.control_port, 4);
    CHECK_EQ(back.hb_port, 5);
    CHECK(!strcmp(back.key, ""));

    const char *bad[] = {
        "",
        "[]",
        "{\"shell_port\":1,\"iopub_port\":2,\"stdin_port\":3,\"control_port\":4}",
        "{\"shell_port\":0,\"iopub_port\":2,\"stdin_port\":3,\"control_port\":4,\"hb_port\":5}",
        "{\"shell_port\":65536,\"iopub_port\":2,\"stdin_port\":3,\"control_port\":4,\"hb_port\":5}",
        "{\"shell_port\":1.5,\"iopub_port\":2,\"stdin_port\":3,\"control_port\":4,\"hb_port\":5}",
        "{\"shell_port\":\"1\",\"iopub_port\":2,\"stdin_port\":3,\"control_port\":4,\"hb_port\":5}",
        "{\"shell_port\":1,\"iopub_port\":2,\"stdin_port\":3,\"control_port\":4,\"hb_port\":5,"
        "\"transport\":\"ipc\"}",
        "{\"shell_port\":1,\"iopub_port\":2,\"stdin_port\":3,\"control_port\":4,\"hb_port\":5,"
        "\"key\":\"k\",\"signature_scheme\":\"hmac-md5\"}",
        "{\"shell_port\":1,\"iopub_port\":2,\"stdin_port\":3,\"control_port\":4,\"hb_port\":5,"
        "\"ip\":\"a b\"}",
        "{\"shell_port\":1,\"iopub_port\":2,\"stdin_port\":3,\"control_port\":4,\"hb_port\":5,"
        "\"ip\":\"\"}",
        "{\"shell_port\":1,\"iopub_port\":2,\"stdin_port\":3,\"control_port\":4,\"hb_port\":5,"
        "\"key\":\"a\\nb\"}",
    };
    for (u32 i = 0; i < ARRAY_LEN(bad); i++) {
        memset(&back, 0xAA, sizeof back);
        CHECK(!jupyter_connection_parse(a, str_from_cstr(bad[i]), &back));
        JupyterConnection zero = {0};
        CHECK(!memcmp(&back, &zero, sizeof zero));
    }
    // Without a key the scheme does not matter; 65535 and 1 are ports.
    CHECK(jupyter_connection_parse(a,
                                   S("{\"shell_port\":1,\"iopub_port\":2,\"stdin_port\":3,"
                                     "\"control_port\":4,\"hb_port\":65535,"
                                     "\"signature_scheme\":\"hmac-md5\"}"),
                                   &back));
    CHECK(!strcmp(back.ip, "127.0.0.1"));
    arena_free(a);
}

TEST(jupyter_connection_new_has_ports_and_a_key) {
    JupyterConnection c;
    CHECK(jupyter_connection_new(&c));
    u16 ports[5] = {c.shell_port, c.iopub_port, c.stdin_port, c.control_port, c.hb_port};
    for (u32 i = 0; i < 5; i++) {
        CHECK(ports[i] != 0);
        for (u32 k = 0; k < i; k++) CHECK(ports[i] != ports[k]);
    }
    CHECK(!strcmp(c.ip, "127.0.0.1"));
    CHECK_EQ(strlen(c.key), 64);
    for (u32 i = 0; i < 64; i++)
        CHECK((c.key[i] >= '0' && c.key[i] <= '9') || (c.key[i] >= 'a' && c.key[i] <= 'f'));
    JupyterConnection d;
    CHECK(jupyter_connection_new(&d));
    CHECK(strcmp(c.key, d.key) != 0);
}

#define HEADER "{\"msg_id\":\"m1\",\"msg_type\":\"stream\",\"session\":\"s\"}"
#define PARENT "{\"msg_id\":\"p1\"}"
#define CONTENT "{\"name\":\"stdout\",\"text\":\"hi\\n\"}"
// HMAC-SHA256 of the four parts under "secret-key", from Python's hmac.
#define SIGNATURE "cc778ce245d66f33a0827273658be52aedfd380a36c7aee1072611bc827044a1"

TEST(jupyter_parse_checks_the_signature) {
    Arena *a = arena_new(0);
    Str key = S("secret-key");
    Str parts[8] = {
        S("kernel.x.stream"), S("<IDS|MSG>"),   S(SIGNATURE), S(HEADER), S(PARENT), S("{}"),
        S(CONTENT),           S("extra buffer")};
    JupyterMsg m;
    CHECK(jupyter_parse(a, parts, 7, key, &m));
    CHECK_STR(m.type, S("stream"));
    CHECK_STR(m.id, S("m1"));
    CHECK_STR(m.parent_id, S("p1"));
    CHECK_STR(json_str(json_get(m.content, "text"), S("")), S("hi\n"));
    // Buffers after the four parts are not signed and are let be; no topic is fine too.
    CHECK(jupyter_parse(a, parts, 8, key, &m));
    CHECK(jupyter_parse(a, parts + 1, 6, key, &m));
    // Another key, a signature of another length or case, a changed part.
    CHECK(!jupyter_parse(a, parts, 7, S("secret-kez"), &m));
    CHECK(m.type.len == 0 && m.content == NULL);
    Str wrong[7];
    memcpy(wrong, parts, sizeof wrong);
    wrong[2] = S("cc778ce245d66f33a0827273658be52aedfd380a36c7aee1072611bc827044a");
    CHECK(!jupyter_parse(a, wrong, 7, key, &m));
    wrong[2] = S("CC778CE245D66F33A0827273658BE52AEDFD380A36C7AEE1072611BC827044A1");
    CHECK(!jupyter_parse(a, wrong, 7, key, &m));
    wrong[2] = S("cc778ce245d66f33a0827273658be52aedfd380a36c7aee1072611bc827044a0");
    CHECK(!jupyter_parse(a, wrong, 7, key, &m));
    wrong[2] = S("");
    CHECK(!jupyter_parse(a, wrong, 7, key, &m));
    wrong[2] = parts[2];
    wrong[5] = S("{ }");
    CHECK(!jupyter_parse(a, wrong, 7, key, &m));
    // Without a key nothing is checked.
    CHECK(jupyter_parse(a, wrong, 7, S(""), &m));
    // No delimiter, or too little after it.
    CHECK(!jupyter_parse(a, parts + 2, 5, S(""), &m));
    CHECK(!jupyter_parse(a, parts, 6, S(""), &m));
    CHECK(!jupyter_parse(a, parts, 0, S(""), &m));
    CHECK(!jupyter_parse(a, parts + 1, 5, S(""), &m));
    CHECK(jupyter_parse(a, parts + 1, 6, S(""), &m));
    // JSON that is not what the protocol says.
    Str odd[6] = {S("<IDS|MSG>"), S(""), S("[1]"), S("{}"), S("{}"), S("{}")};
    CHECK(!jupyter_parse(a, odd, 6, S(""), &m));
    odd[2] = S("{\"msg_type\":\"x\"}");
    odd[5] = S("[]");
    CHECK(!jupyter_parse(a, odd, 6, S(""), &m));
    odd[5] = S("{");
    CHECK(!jupyter_parse(a, odd, 6, S(""), &m));
    odd[5] = S("{}");
    odd[3] = S("not json"); // a parent that cannot be read is no parent
    CHECK(jupyter_parse(a, odd, 6, S(""), &m));
    CHECK_STR(m.parent_id, S(""));
    CHECK_STR(m.id, S(""));
    odd[2] = S("{\"msg_type\":\"\"}");
    CHECK(!jupyter_parse(a, odd, 6, S(""), &m));
    odd[2] =
        S("{\"msg_type\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}");
    CHECK(!jupyter_parse(a, odd, 6, S(""), &m));
    odd[2] =
        S("{\"msg_type\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}");
    CHECK(jupyter_parse(a, odd, 6, S(""), &m));
    arena_free(a);
}

TEST(jupyter_message_is_signed_and_read_back) {
    Arena *a = arena_new(0);
    Str parts[6];
    char id[JUPYTER_ID_LEN + 1], other[JUPYTER_ID_LEN + 1];
    Str content = jupyter_execute_content(a, S("print(\"\\\\\")\n"), false);
    jupyter_message(a, S("k1"), S("session-1"), "execute_request", content, id, parts);
    CHECK_STR(parts[0], S("<IDS|MSG>"));
    CHECK_EQ(parts[1].len, 64);
    CHECK_STR(parts[3], S("{}"));
    CHECK_STR(parts[4], S("{}"));
    CHECK_STR(parts[5], content);
    CHECK_EQ(strlen(id), JUPYTER_ID_LEN);
    JupyterMsg m;
    CHECK(jupyter_parse(a, parts, 6, S("k1"), &m));
    CHECK(!jupyter_parse(a, parts, 6, S("k2"), &m));
    CHECK(jupyter_parse(a, parts, 6, S("k1"), &m));
    CHECK_STR(m.type, S("execute_request"));
    CHECK_STR(m.id, str_from_cstr(id));
    CHECK_STR(json_str(json_get(m.content, "code"), S("")), S("print(\"\\\\\")\n"));
    CHECK(!json_bool(json_get(m.content, "silent"), true));
    CHECK(json_bool(json_get(m.content, "store_history"), false));
    CHECK(json_bool(json_get(m.content, "allow_stdin"), false));
    CHECK(json_bool(json_get(m.content, "stop_on_error"), false));
    const JsonValue *header = json_parse(a, parts[2], NULL);
    CHECK_STR(json_str(json_get(header, "session"), S("")), S("session-1"));
    CHECK_STR(json_str(json_get(header, "version"), S("")), S("5.3"));
    CHECK_STR(json_str(json_get(header, "username"), S("")), S("wye"));
    Str date = json_str(json_get(header, "date"), S(""));
    CHECK_EQ(date.len, 27);
    CHECK(date.len == 27 && date.ptr[10] == 'T' && date.ptr[26] == 'Z');

    // No key: no signature. No content: an empty object. Each message has its own id.
    jupyter_message(a, S(""), S("s"), "kernel_info_request", S(""), other, parts);
    CHECK_STR(parts[1], S(""));
    CHECK_STR(parts[5], S("{}"));
    CHECK(strcmp(id, other) != 0);
    jupyter_message(a, S(""), S("s"), "kernel_info_request", S(""), NULL, parts);

    Str silent = jupyter_execute_content(a, S("x"), true);
    const JsonValue *v = json_parse(a, silent, NULL);
    CHECK(json_bool(json_get(v, "silent"), false));
    CHECK(!json_bool(json_get(v, "store_history"), true));
    CHECK(!json_bool(json_get(v, "allow_stdin"), true));
    CHECK_STR(jupyter_input_content(a, S("a\"b")), S("{\"value\":\"a\\\"b\"}"));
    CHECK_STR(jupyter_shutdown_content(a, true), S("{\"restart\":true}"));
    CHECK_STR(jupyter_shutdown_content(a, false), S("{\"restart\":false}"));
    arena_free(a);
}

static JupyterEvent event_of(Arena *a, const char *type, const char *content) {
    Str parts[6] = {S("<IDS|MSG>"),
                    S(""),
                    str_fmt(a, "{\"msg_type\":\"%s\",\"msg_id\":\"m\"}", type),
                    S("{\"msg_id\":\"parent\"}"),
                    S("{}"),
                    str_from_cstr(content)};
    JupyterMsg m;
    JupyterEvent ev = {0};
    bool ok = jupyter_parse(a, parts, 6, S(""), &m);
    CHECK(ok);
    if (ok) jupyter_event(a, &m, &ev);
    return ev;
}

TEST(jupyter_events_say_what_messages_mean) {
    Arena *a = arena_new(0);
    JupyterEvent e = event_of(a, "status", "{\"execution_state\":\"busy\"}");
    CHECK_EQ(e.kind, JUPYTER_STATUS);
    CHECK_STR(e.state, S("busy"));
    CHECK_STR(e.parent_id, S("parent"));
    CHECK_EQ(e.count, -1);

    e = event_of(a, "stream", "{\"name\":\"stdout\",\"text\":\"a\\nb\"}");
    CHECK_EQ(e.kind, JUPYTER_STREAM);
    CHECK(!e.is_stderr);
    CHECK_STR(e.text, S("a\nb"));
    e = event_of(a, "stream", "{\"name\":\"stderr\",\"text\":[\"a\\n\",\"b\",7]}");
    CHECK(e.is_stderr);
    CHECK_STR(e.text, S("a\nb"));
    e = event_of(a, "stream", "{\"text\":5}");
    CHECK_EQ(e.kind, JUPYTER_STREAM);
    CHECK_STR(e.text, S(""));

    e = event_of(a, "execute_result",
                 "{\"data\":{\"text/plain\":\"42\"},\"metadata\":{\"k\":1},\"execution_count\":3,"
                 "\"transient\":{}}");
    CHECK_EQ(e.kind, JUPYTER_OUTPUT);
    CHECK_EQ(e.count, 3);
    CHECK_STR(e.output, S("{\"data\":{\"text/plain\":\"42\"},\"execution_count\":3,"
                          "\"metadata\":{\"k\":1},\"output_type\":\"execute_result\"}"));
    e = event_of(a, "execute_result", "{\"data\":[],\"metadata\":7}");
    CHECK_STR(e.output, S("{\"data\":{},\"execution_count\":null,\"metadata\":{},"
                          "\"output_type\":\"execute_result\"}"));
    e = event_of(a, "display_data", "{\"data\":{\"image/png\":\"AAAA\"},\"execution_count\":3}");
    CHECK_EQ(e.kind, JUPYTER_OUTPUT);
    CHECK_STR(e.output, S("{\"data\":{\"image/png\":\"AAAA\"},\"metadata\":{},"
                          "\"output_type\":\"display_data\"}"));
    e = event_of(a, "update_display_data", "{\"data\":{}}");
    CHECK_STR(e.output, S("{\"data\":{},\"metadata\":{},\"output_type\":\"display_data\"}"));
    e = event_of(a, "error",
                 "{\"ename\":\"ValueError\",\"evalue\":\"bad\",\"traceback\":[\"l1\",\"l2\"]}");
    CHECK_EQ(e.kind, JUPYTER_OUTPUT);
    CHECK_STR(e.output, S("{\"ename\":\"ValueError\",\"evalue\":\"bad\",\"output_type\":\"error\","
                          "\"traceback\":[\"l1\",\"l2\"]}"));
    e = event_of(a, "error", "{\"ename\":1,\"traceback\":\"x\"}");
    CHECK_STR(e.output,
              S("{\"ename\":\"\",\"evalue\":\"\",\"output_type\":\"error\",\"traceback\":[]}"));

    CHECK_EQ(event_of(a, "clear_output", "{\"wait\":false}").kind, JUPYTER_CLEAR);
    e = event_of(a, "execute_input", "{\"code\":\"x\",\"execution_count\":12}");
    CHECK_EQ(e.kind, JUPYTER_INPUT);
    CHECK_EQ(e.count, 12);
    e = event_of(a, "execute_reply", "{\"status\":\"ok\",\"execution_count\":0}");
    CHECK_EQ(e.kind, JUPYTER_REPLY);
    CHECK(e.ok);
    CHECK_EQ(e.count, 0);
    e = event_of(a, "execute_reply", "{\"status\":\"error\",\"execution_count\":-1}");
    CHECK(!e.ok);
    CHECK_EQ(e.count, -1);
    e = event_of(a, "execute_reply", "{\"status\":\"aborted\",\"execution_count\":1e15}");
    CHECK(!e.ok);
    CHECK_EQ(e.count, -1);
    e = event_of(a, "execute_reply", "{\"execution_count\":\"4\"}");
    CHECK_EQ(e.count, -1);
    e = event_of(a, "kernel_info_reply",
                 "{\"banner\":\"Python 3\",\"language_info\":{\"name\":\"python\"}}");
    CHECK_EQ(e.kind, JUPYTER_INFO);
    CHECK_STR(e.text, S("Python 3"));
    CHECK_STR(e.state, S("python"));
    e = event_of(a, "input_request", "{\"prompt\":\"Name: \",\"password\":true}");
    CHECK_EQ(e.kind, JUPYTER_ASKS);
    CHECK_STR(e.text, S("Name: "));
    CHECK(e.password);
    CHECK(!event_of(a, "input_request", "{}").password);
    e = event_of(a, "shutdown_reply", "{\"restart\":true}");
    CHECK_EQ(e.kind, JUPYTER_DONE);
    CHECK(e.restart);
    e = event_of(a, "interrupt_reply", "{}");
    CHECK_EQ(e.kind, JUPYTER_DONE);
    CHECK(!e.restart);
    e = event_of(a, "comm_open", "{\"execution_count\":2}");
    CHECK_EQ(e.kind, JUPYTER_NONE);
    CHECK_STR(e.parent_id, S("parent"));
    arena_free(a);
}

// --- a client and the scripted kernel -------------------------------------------------------

typedef struct Kernel {
    Arena *arena;
    Process *process;
    JupyterClient *client;
    char file[64];
    JupyterEvent ev;
} Kernel;

static bool kernel_start(Kernel *k, bool wrong_key) {
    *k = (Kernel){.arena = arena_new(0)};
    JupyterConnection conn;
    if (!jupyter_connection_new(&conn)) return false;
    snprintf(k->file, sizeof k->file, "/tmp/wye-test-kernel-XXXXXX");
    if (!test_temp_file(k->file)) return false;
    os_write_file(k->file, jupyter_connection_write(k->arena, &conn));
    char *argv[] = {WYE_FAKE_KERNEL, "-m", "ipykernel_launcher", "-f", k->file, NULL};
    k->process = process_start(argv, NULL, NULL, NULL, NULL);
    if (wrong_key) conn.key[0] = conn.key[0] == '0' ? '1' : '0';
    k->client = jupyter_client_new(&conn, NULL, NULL);
    return k->process != NULL;
}

static void kernel_stop(Kernel *k) {
    jupyter_client_free(k->client);
    if (k->process) process_stop(k->process, 0);
    os_remove_file(k->file);
    arena_free(k->arena);
}

// Waits for the next event of a kind (others are let go); false after ten seconds.
static bool kernel_next(Kernel *k, JupyterEventKind kind) {
    for (u32 i = 0; i < 10000; i++) {
        while (jupyter_poll(k->client, k->arena, &k->ev))
            if (k->ev.kind == kind) return true;
        if (jupyter_failure(k->client)[0]) return false;
        os_sleep_ms(1);
    }
    return false;
}

// What a request brought, in the order of each channel. The channels are separate
// connections: the reply on shell may come before or after what iopub still holds.
typedef struct Seen {
    JupyterEvent events[32];
    u32 count;
} Seen;

// Sends code and gathers what answers it, until `until` came (JUPYTER_REPLY: the reply and
// the kernel idle again).
static Seen kernel_run(Kernel *k, const char *code, JupyterEventKind until,
                       char id[JUPYTER_ID_LEN + 1]) {
    Seen seen = {0};
    if (code)
        jupyter_send(k->client, JUPYTER_SHELL, "execute_request",
                     jupyter_execute_content(k->arena, str_from_cstr(code), false), id);
    bool reply = false, idle = false;
    for (u32 i = 0; i < 10000; i++) {
        while (jupyter_poll(k->client, k->arena, &k->ev)) {
            if (!str_eq(k->ev.parent_id, str_from_cstr(id))) continue;
            if (seen.count < ARRAY_LEN(seen.events)) seen.events[seen.count++] = k->ev;
            reply |= k->ev.kind == JUPYTER_REPLY;
            idle |= k->ev.kind == JUPYTER_STATUS && str_eq(k->ev.state, S("idle"));
            if (until != JUPYTER_REPLY && k->ev.kind == until) return seen;
        }
        if (reply && idle) return seen;
        if (jupyter_failure(k->client)[0]) break;
        os_sleep_ms(1);
    }
    CHECK(!"the kernel did not answer");
    return seen;
}

// The n-th event of a channel among those seen, or one of kind JUPYTER_NONE.
static JupyterEvent on_channel(const Seen *seen, JupyterChannel channel, u32 n) {
    for (u32 i = 0; i < seen->count; i++)
        if (seen->events[i].channel == channel && n-- == 0) return seen->events[i];
    return (JupyterEvent){0};
}

TEST(jupyter_client_runs_code_in_a_kernel) {
    Kernel k;
    CHECK(kernel_start(&k, false));
    // Sent before the connection is there: it waits for the handshake.
    char info[JUPYTER_ID_LEN + 1], id[JUPYTER_ID_LEN + 1];
    CHECK(!jupyter_connected(k.client));
    jupyter_send(k.client, JUPYTER_SHELL, "kernel_info_request", S("{}"), info);
    CHECK(kernel_next(&k, JUPYTER_INFO));
    CHECK_EQ(k.ev.channel, JUPYTER_SHELL);
    CHECK_STR(k.ev.parent_id, str_from_cstr(info));
    CHECK_STR(k.ev.text, S("A scripted kernel"));
    CHECK_STR(k.ev.state, S("python"));
    for (u32 i = 0; i < 5000 && !jupyter_connected(k.client); i++) {
        jupyter_poll(k.client, k.arena, &k.ev);
        os_sleep_ms(1);
    }
    CHECK(jupyter_connected(k.client));
    // The subscription was sent with the handshake; a status shows that it has arrived.
    for (u32 i = 0; i < 100; i++) {
        jupyter_send(k.client, JUPYTER_SHELL, "kernel_info_request", S("{}"), info);
        CHECK(kernel_next(&k, JUPYTER_INFO));
        if (k.ev.channel == JUPYTER_IOPUB) break;
        bool status = false;
        for (u32 n = 0; n < 20 && !status; n++) {
            while (jupyter_poll(k.client, k.arena, &k.ev)) status |= k.ev.kind == JUPYTER_STATUS;
            os_sleep_ms(1);
        }
        if (status) break;
    }

    Seen s = kernel_run(&k, "x = 41\nprint(\"hi\")\nprint(\"there\", file=sys.stderr)\nx + 1\n",
                        JUPYTER_REPLY, id);
    JupyterEvent e = on_channel(&s, JUPYTER_IOPUB, 0);
    CHECK_EQ(e.kind, JUPYTER_STATUS);
    CHECK_STR(e.state, S("busy"));
    e = on_channel(&s, JUPYTER_IOPUB, 1);
    CHECK_EQ(e.kind, JUPYTER_INPUT);
    CHECK_EQ(e.count, 1);
    e = on_channel(&s, JUPYTER_IOPUB, 2);
    CHECK_EQ(e.kind, JUPYTER_STREAM);
    CHECK_STR(e.text, S("hi\n"));
    CHECK(!e.is_stderr);
    e = on_channel(&s, JUPYTER_IOPUB, 3);
    CHECK_EQ(e.kind, JUPYTER_STREAM);
    CHECK_STR(e.text, S("there\n"));
    CHECK(e.is_stderr);
    e = on_channel(&s, JUPYTER_IOPUB, 4);
    CHECK_EQ(e.kind, JUPYTER_OUTPUT);
    CHECK_STR(e.output, S("{\"data\":{\"text/plain\":\"42\"},\"execution_count\":1,"
                          "\"metadata\":{},\"output_type\":\"execute_result\"}"));
    e = on_channel(&s, JUPYTER_IOPUB, 5);
    CHECK_EQ(e.kind, JUPYTER_STATUS);
    CHECK_STR(e.state, S("idle"));
    e = on_channel(&s, JUPYTER_SHELL, 0);
    CHECK_EQ(e.kind, JUPYTER_REPLY);
    CHECK(e.ok);
    CHECK_EQ(e.count, 1);
    CHECK_EQ(s.count, 7);

    // What a cell left is there for the next; an error ends a cell.
    s = kernel_run(&k, "print(x)\nraise ValueError(\"bad\")\nprint(\"never\")\n", JUPYTER_REPLY,
                   id);
    e = on_channel(&s, JUPYTER_IOPUB, 2);
    CHECK_STR(e.text, S("41\n"));
    e = on_channel(&s, JUPYTER_IOPUB, 3);
    CHECK_EQ(e.kind, JUPYTER_OUTPUT);
    CHECK(str_find(e.output, S("\"ename\":\"ValueError\",\"evalue\":\"bad\"")) != STR_NPOS);
    CHECK_EQ(on_channel(&s, JUPYTER_IOPUB, 4).kind, JUPYTER_STATUS);
    e = on_channel(&s, JUPYTER_SHELL, 0);
    CHECK_EQ(e.kind, JUPYTER_REPLY);
    CHECK(!e.ok);
    CHECK_EQ(e.count, 2);

    // A line asked on the stdin channel.
    s = kernel_run(&k, "name = input(\"Who? \")\nprint(name)\n", JUPYTER_ASKS, id);
    e = on_channel(&s, JUPYTER_STDIN, 0);
    CHECK_EQ(e.kind, JUPYTER_ASKS);
    CHECK_STR(e.text, S("Who? "));
    CHECK(!e.password);
    jupyter_send(k.client, JUPYTER_STDIN, "input_reply", jupyter_input_content(k.arena, S("Ada")),
                 NULL);
    s = kernel_run(&k, NULL, JUPYTER_REPLY, id);
    bool printed = false;
    for (u32 i = 0; i < s.count; i++)
        printed |= s.events[i].kind == JUPYTER_STREAM && str_eq(s.events[i].text, S("Ada\n"));
    CHECK(printed);
    CHECK(on_channel(&s, JUPYTER_SHELL, 0).ok);

    // A cell that would take a minute, interrupted as Ctrl-C would.
    s = kernel_run(&k, "time.sleep(60)\n", JUPYTER_INPUT, id);
    process_interrupt(k.process);
    s = kernel_run(&k, NULL, JUPYTER_REPLY, id);
    e = on_channel(&s, JUPYTER_IOPUB, 0);
    CHECK_EQ(e.kind, JUPYTER_OUTPUT);
    CHECK(str_find(e.output, S("KeyboardInterrupt")) != STR_NPOS);
    CHECK(!on_channel(&s, JUPYTER_SHELL, 0).ok);

    // Asked to leave on the control channel, it answers and goes.
    jupyter_send(k.client, JUPYTER_CONTROL, "shutdown_request",
                 jupyter_shutdown_content(k.arena, false), NULL);
    CHECK(kernel_next(&k, JUPYTER_DONE));
    CHECK_EQ(k.ev.channel, JUPYTER_CONTROL);
    CHECK(!kernel_next(&k, JUPYTER_INFO));
    CHECK(!strcmp(jupyter_failure(k.client), "the kernel closed the connection"));
    kernel_stop(&k);
}

TEST(jupyter_client_with_another_key_is_not_answered) {
    Kernel k;
    CHECK(kernel_start(&k, true));
    jupyter_send(k.client, JUPYTER_SHELL, "kernel_info_request", S("{}"), NULL);
    CHECK(!kernel_next(&k, JUPYTER_INFO));
    CHECK(jupyter_failure(k.client)[0] != 0);
    kernel_stop(&k);
}

TEST(jupyter_client_without_a_kernel_fails_in_the_end) {
    // Nothing listens on a port just let go.
    JupyterConnection conn;
    CHECK(jupyter_connection_new(&conn));
    JupyterClient *c = jupyter_client_new(&conn, NULL, NULL);
    Arena *a = arena_new(0);
    JupyterEvent ev;
    CHECK(!jupyter_poll(c, a, &ev));
    CHECK(!jupyter_connected(c));
    CHECK_STR(str_from_cstr(jupyter_failure(c)), S("")); // still patient
    jupyter_client_free(c);
    arena_free(a);
}

// --- what the tests above leave open --------------------------------------------------------

// How many of the first descriptors are open: it grows when one is left behind.
static u32 open_descriptors(void) {
    u32 count = 0;
    for (int fd = 0; fd < 256; fd++) count += fcntl(fd, F_GETFD) != -1;
    return count;
}

TEST(jupyter_connection_new_leaves_no_descriptor_open) {
    u32 before = open_descriptors();
    JupyterConnection c;
    CHECK(jupyter_connection_new(&c));
    // Not equal: a thread an earlier test left ending may close one of its own meanwhile.
    CHECK(open_descriptors() <= before);
    // What follows the address and the key is zero, so two connections compare as bytes.
    for (usize i = strlen(c.ip); i < sizeof c.ip; i++) CHECK_EQ(c.ip[i], 0);
    for (usize i = strlen(c.key); i < sizeof c.key; i++) CHECK_EQ(c.key[i], 0);

    // A program started without a standard input gets descriptor 0 for its first socket.
    int saved = dup(0);
    close(0);
    bool ok = jupyter_connection_new(&c);
    bool let_go = fcntl(0, F_GETFD) == -1;
    if (saved >= 0) {
        dup2(saved, 0);
        close(saved);
    }
    CHECK(ok);
    CHECK(let_go);
    CHECK(c.shell_port != 0 && c.hb_port != 0);
}

TEST(jupyter_connection_new_fails_when_no_port_can_be_had) {
    // No descriptor may be opened: no socket, so no port.
    struct rlimit old, none;
    CHECK(getrlimit(RLIMIT_NOFILE, &old) == 0);
    none = old;
    none.rlim_cur = 0;
    CHECK(setrlimit(RLIMIT_NOFILE, &none) == 0);
    JupyterConnection c;
    bool ok = jupyter_connection_new(&c);
    CHECK(setrlimit(RLIMIT_NOFILE, &old) == 0);
    CHECK(!ok);
    CHECK_EQ(c.shell_port, 0);
    CHECK(jupyter_connection_new(&c));
}

TEST(jupyter_connection_file_is_written_as_jupyter_writes_it) {
    Arena *a = arena_new(0);
    JupyterConnection c = {
        .shell_port = 1, .iopub_port = 22, .stdin_port = 333, .control_port = 4444, .hb_port = 5};
    snprintf(c.ip, sizeof c.ip, "::1");
    snprintf(c.key, sizeof c.key, "k \"1\"");
    CHECK_STR(jupyter_connection_write(a, &c), S("{\n"
                                                 "  \"shell_port\": 1,\n"
                                                 "  \"iopub_port\": 22,\n"
                                                 "  \"stdin_port\": 333,\n"
                                                 "  \"control_port\": 4444,\n"
                                                 "  \"hb_port\": 5,\n"
                                                 "  \"ip\": \"::1\",\n"
                                                 "  \"key\": \"k \\\"1\\\"\",\n"
                                                 "  \"transport\": \"tcp\",\n"
                                                 "  \"signature_scheme\": \"hmac-sha256\"\n"
                                                 "}"));
    arena_free(a);
}

// A connection file with this address and key, both as they stand between JSON's quotes.
static bool connection_with(Arena *a, const char *ip, const char *key, JupyterConnection *out) {
    Str text = str_fmt(a,
                       "{\"shell_port\":1,\"iopub_port\":2,\"stdin_port\":3,\"control_port\":4,"
                       "\"hb_port\":5,\"ip\":\"%s\",\"key\":\"%s\"}",
                       ip, key);
    return jupyter_connection_parse(a, text, out);
}

TEST(jupyter_connection_file_address_and_key_have_limits) {
    Arena *a = arena_new(0);
    JupyterConnection c;
    // An address of 63 characters and a key of 127 fit with their terminators; one more
    // of either does not.
    char ip[65], key[129];
    memset(ip, 'a', sizeof ip);
    memset(key, 'k', sizeof key);
    ip[63] = 0, key[127] = 0;
    CHECK(connection_with(a, ip, key, &c));
    CHECK_EQ(strlen(c.ip), 63);
    CHECK(!strcmp(c.ip, ip));
    CHECK_EQ(strlen(c.key), 127);
    CHECK(!strcmp(c.key, key));
    CHECK_EQ(c.shell_port, 1);
    CHECK_EQ(c.hb_port, 5);
    ip[63] = 'a', ip[64] = 0;
    CHECK(!connection_with(a, ip, "k", &c));
    CHECK(!connection_with(a, ip, "", &c));
    key[127] = 'k', key[128] = 0;
    CHECK(!connection_with(a, "127.0.0.1", key, &c));

    // Letters, digits, dots, colons and hyphens make an address, to the ends of each range.
    const char *addresses[] = {"0",       "9",  "09", "a", "z", "az",      "A",
                               "Z",       "AZ", ".",  ":", "-", "fe80::1", "my-host.local",
                               "10.0.0.9"};
    for (u32 i = 0; i < ARRAY_LEN(addresses); i++) {
        CHECK(connection_with(a, addresses[i], "", &c));
        CHECK(!strcmp(c.ip, addresses[i]));
    }
    // The characters beside those ranges, at the start too, do not.
    const char *others[] = {"/",     "/1",  "1/", "@",   "@a",    "[",       "[::1]", "`",
                            "`a",    "{",   "{a", " 1",  "1 ",    "a_b",     "a,b",   "1;2",
                            "a\\\\", "a%b", "é",  "a+b", "a\\tb", "\\u0000a"};
    for (u32 i = 0; i < ARRAY_LEN(others); i++) CHECK(!connection_with(a, others[i], "", &c));

    // A key is printable ASCII, space and tilde included.
    CHECK(connection_with(a, "::1", " ~", &c));
    CHECK(!strcmp(c.key, " ~"));
    CHECK(connection_with(a, "::1", "~ ", &c));
    CHECK(connection_with(a, "::1", "!}", &c));
    const char *keys[] = {"\\u001f",    "\\u001fabc", "abc\\u001f", "\\u007f", "\\u007fabc",
                          "abc\\u007f", "\\u0001bc",  "a\\tb",      "é",       "\\u0080"};
    for (u32 i = 0; i < ARRAY_LEN(keys); i++) CHECK(!connection_with(a, "::1", keys[i], &c));
    arena_free(a);
}

TEST(jupyter_parse_reads_no_further_than_it_was_given) {
    Arena *a = arena_new(0);
    JupyterMsg m;
    // A signature that is not followed by a terminator is compared over its own length.
    char signature[65];
    memcpy(signature, SIGNATURE, 64);
    signature[64] = 'x';
    Str parts[6] = {S("<IDS|MSG>"), {signature, 64}, S(HEADER), S(PARENT), S("{}"), S(CONTENT)};
    CHECK(jupyter_parse(a, parts, 6, S("secret-key"), &m));
    CHECK_STR(m.type, S("stream"));
    signature[63] = '0';
    CHECK(!jupyter_parse(a, parts, 6, S("secret-key"), &m));
    signature[63] = '1', signature[0] = 'd';
    CHECK(!jupyter_parse(a, parts, 6, S("secret-key"), &m));

    // Six parts with no delimiter among them: nothing after the sixth is looked at.
    Str *six = malloc(6 * sizeof *six);
    for (u32 i = 0; i < 6; i++) six[i] = S("{}");
    CHECK(!jupyter_parse(a, six, 6, S(""), &m));
    CHECK(!jupyter_parse(a, six, 6, S("secret-key"), &m));
    free(six);

    // Signed parts that are all empty are still not a message.
    Str empty[6] = {S("<IDS|MSG>"), S(""), S(""), S(""), S(""), S("")};
    CHECK(!jupyter_parse(a, empty, 6, S("secret-key"), &m));
    CHECK(!jupyter_parse(a, empty, 6, S(""), &m));

    // A header that is not JSON, or not an object, names no type.
    const char *headers[] = {
        "not json", "", "\"stream\"", "[\"msg_type\",\"stream\"]", "null", "{\"msg_type\":7}"};
    for (u32 i = 0; i < ARRAY_LEN(headers); i++) {
        Str odd[6] = {S("<IDS|MSG>"),          S(""),   str_from_cstr(headers[i]),
                      S("{\"msg_id\":\"p\"}"), S("{}"), S("{}")};
        CHECK(!jupyter_parse(a, odd, 6, S(""), &m));
        CHECK_STR(m.type, S(""));
        CHECK_STR(m.id, S(""));
    }
    arena_free(a);
}

TEST(jupyter_message_ids_are_new_each_time) {
    Arena *a = arena_new(0);
    char ids[4][JUPYTER_ID_LEN + 1];
    for (u32 i = 0; i < 4; i++) {
        Str parts[6];
        memset(ids[i], 'x', sizeof ids[i]);
        jupyter_message(a, S("k"), S("s"), "kernel_info_request", S("{}"), ids[i], parts);
        CHECK_EQ(strlen(ids[i]), JUPYTER_ID_LEN);
        for (u32 k = 0; k < JUPYTER_ID_LEN; k++)
            CHECK((ids[i][k] >= '0' && ids[i][k] <= '9') || (ids[i][k] >= 'a' && ids[i][k] <= 'f'));
        for (u32 k = 0; k < i; k++) CHECK(strcmp(ids[i], ids[k]) != 0);
    }
    arena_free(a);
}

TEST(jupyter_event_keeps_a_count_of_zero) {
    Arena *a = arena_new(0);
    JupyterEvent e = event_of(a, "execute_result", "{\"data\":{},\"execution_count\":0}");
    CHECK_EQ(e.count, 0);
    CHECK_STR(e.output, S("{\"data\":{},\"execution_count\":0,\"metadata\":{},"
                          "\"output_type\":\"execute_result\"}"));
    e = event_of(a, "execute_result", "{\"data\":{},\"execution_count\":-1}");
    CHECK_STR(e.output, S("{\"data\":{},\"execution_count\":null,\"metadata\":{},"
                          "\"output_type\":\"execute_result\"}"));
    arena_free(a);
}

// --- a client and a peer scripted here ------------------------------------------------------

// The kernel's side of the four connections, a step at a time, so a test says what the
// kernel does and when.
typedef struct Peer {
    Arena *arena;
    JupyterConnection conn;
    JupyterClient *client;
    int listening[JUPYTER_CHANNELS], fd[JUPYTER_CHANNELS];
    ZmtpReader reader[JUPYTER_CHANNELS];
    ByteBuf raw[JUPYTER_CHANNELS]; // every byte the client sent
    bool ended[JUPYTER_CHANNELS];  // the client closed the connection
    JupyterEvent events[8];        // what the client made of the peer's messages
    u32 event_count;
} Peer;

static atomic_uint g_peer_wakes, g_peer_wakes_astray;

static void peer_wake(void *user) {
    atomic_fetch_add(user == &g_peer_wakes ? &g_peer_wakes : &g_peer_wakes_astray, 1);
}

static bool peer_start(Peer *p) {
    *p = (Peer){.arena = arena_new(0)};
    snprintf(p->conn.ip, sizeof p->conn.ip, "127.0.0.1");
    snprintf(p->conn.key, sizeof p->conn.key, "peer-key");
    u16 *ports[JUPYTER_CHANNELS] = {&p->conn.shell_port, &p->conn.iopub_port, &p->conn.stdin_port,
                                    &p->conn.control_port};
    bool ok = true;
    for (u32 i = 0; i < JUPYTER_CHANNELS; i++) {
        p->fd[i] = -1;
        p->listening[i] = socket_listen("127.0.0.1", 0, ports[i]);
        ok &= p->listening[i] >= 0;
    }
    p->conn.hb_port = 1;
    if (ok) p->client = jupyter_client_new(&p->conn, peer_wake, &g_peer_wakes);
    return ok;
}

static void peer_stop(Peer *p) {
    jupyter_client_free(p->client);
    for (u32 i = 0; i < JUPYTER_CHANNELS; i++) {
        if (p->fd[i] >= 0) close(p->fd[i]);
        if (p->listening[i] >= 0) close(p->listening[i]);
        zmtp_reader_free(&p->reader[i]);
        array_free(&p->raw[i]);
    }
    arena_free(p->arena);
}

// One step: the client looks at its connections, the peer takes what was sent to it.
static void peer_pump(Peer *p) {
    JupyterEvent ev;
    while (p->client && jupyter_poll(p->client, p->arena, &ev))
        if (p->event_count < ARRAY_LEN(p->events)) p->events[p->event_count++] = ev;
    for (u32 i = 0; i < JUPYTER_CHANNELS; i++) {
        if (p->fd[i] < 0 && p->listening[i] >= 0) p->fd[i] = socket_accept(p->listening[i]);
        while (p->fd[i] >= 0 && !p->ended[i]) {
            u8 buf[4096];
            ssize_t n = read(p->fd[i], buf, sizeof buf);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) break;
            if (n == 0) {
                p->ended[i] = true;
                break;
            }
            array_append(&p->raw[i], buf, (usize)n);
            zmtp_feed(&p->reader[i], buf, (usize)n);
        }
    }
}

// The next thing the client sent on a channel; ZMTP_WAIT when nothing came in five seconds.
static ZmtpEvent peer_next(Peer *p, u32 i, Str **parts, u32 *count) {
    Str *unused_parts;
    u32 unused_count;
    for (u32 n = 0; n < 5000; n++) {
        ZmtpEvent ev = zmtp_next(&p->reader[i], p->arena, parts ? parts : &unused_parts,
                                 count ? count : &unused_count);
        if (ev != ZMTP_WAIT) return ev;
        peer_pump(p);
        os_sleep_ms(1);
    }
    return ZMTP_WAIT;
}

// Whether the client sends nothing on a channel for a while.
static bool peer_quiet(Peer *p, u32 i) {
    Str *parts;
    u32 count;
    for (u32 n = 0; n < 40; n++) {
        peer_pump(p);
        os_sleep_ms(1);
    }
    return zmtp_next(&p->reader[i], p->arena, &parts, &count) == ZMTP_WAIT;
}

static void peer_write(Peer *p, u32 i, const void *data, usize len) {
    const u8 *at = data;
    for (u32 n = 0; len && n < 5000; n++) {
        ssize_t did = write(p->fd[i], at, len);
        if (did > 0) {
            at += did, len -= (usize)did;
        } else {
            os_sleep_ms(1);
        }
    }
    CHECK_EQ(len, 0);
}

// A message as a kernel sends it, signed with `key`; on iopub a topic comes first.
static void peer_say(Peer *p, u32 i, const char *key, const char *type, const char *content) {
    Str parts[7] = {S("kernel.topic")};
    jupyter_message(p->arena, str_from_cstr(key), S("peer"), type, str_from_cstr(content), NULL,
                    parts + 1);
    ByteBuf out = {0};
    if (i == JUPYTER_IOPUB)
        zmtp_message(&out, parts, 7);
    else
        zmtp_message(&out, parts + 1, 6);
    peer_write(p, i, out.items, out.len);
    array_free(&out);
}

// The identity the client gave in its READY, "" when it gave none.
static Str peer_identity(Peer *p, u32 i) {
    Str raw = {(char *)p->raw[i].items, p->raw[i].len};
    usize at = str_find(raw, S("\x08Identity"));
    if (at == STR_NPOS || at + 13 > raw.len) return S("");
    const u8 *size = (const u8 *)raw.ptr + at + 9;
    usize len = ((usize)size[0] << 24) | ((usize)size[1] << 16) | ((usize)size[2] << 8) | size[3];
    if (len > raw.len - at - 13) return S("");
    return str_dup(p->arena, (Str){raw.ptr + at + 13, len});
}

// The type and the session of a request the client sent, checked against the key.
static Str peer_request(Peer *p, u32 i, Str *session, Str *id) {
    Str *parts;
    u32 count;
    JupyterMsg m;
    if (peer_next(p, i, &parts, &count) != ZMTP_MESSAGE) return S("");
    if (count != 6 || !jupyter_parse(p->arena, parts, count, S("peer-key"), &m)) return S("");
    if (session)
        *session = json_str(json_get(json_parse(p->arena, parts[2], NULL), "session"), S(""));
    if (id) *id = m.id;
    return m.type;
}

// Shakes hands on the four channels in this order, checking what the client says of itself
// and that it is not connected while a channel is still to shake.
static void peer_handshake(Peer *p, const u32 order[JUPYTER_CHANNELS]) {
    for (u32 n = 0; n < JUPYTER_CHANNELS; n++) {
        u32 i = order[n];
        // Its greeting, and nothing more until it is greeted.
        CHECK_EQ(peer_next(p, i, NULL, NULL), ZMTP_PEER);
        CHECK(peer_quiet(p, i));
        CHECK_EQ(p->raw[i].len, ZMTP_GREETING_LEN);
        ByteBuf out = {0};
        zmtp_greeting(&out);
        peer_write(p, i, out.items, out.len);
        // A SUB socket for what the kernel publishes, a DEALER with an identity for the rest.
        CHECK_EQ(peer_next(p, i, NULL, NULL), ZMTP_READY);
        bool iopub = i == JUPYTER_IOPUB;
        CHECK(!strcmp(zmtp_peer_type(&p->reader[i]), iopub ? "SUB" : "DEALER"));
        CHECK_EQ(peer_identity(p, i).len, iopub ? 0 : JUPYTER_ID_LEN);
        // What was sent to it waits for the peer's READY.
        CHECK(peer_quiet(p, i));
        CHECK(!jupyter_connected(p->client));
        array_clear(&out);
        zmtp_ready(&out, iopub ? "PUB" : "ROUTER", S(""));
        peer_write(p, i, out.items, out.len);
        array_free(&out);
        // The subscription to everything follows at once.
        if (iopub) {
            Str *parts;
            u32 count = 0;
            CHECK_EQ(peer_next(p, i, &parts, &count), ZMTP_MESSAGE);
            CHECK_EQ(count, 1);
            if (count == 1) CHECK_STR(parts[0], S("\x01"));
        }
    }
    for (u32 n = 0; n < 5000 && !jupyter_connected(p->client); n++) {
        peer_pump(p);
        os_sleep_ms(1);
    }
    CHECK(jupyter_connected(p->client));
}

TEST(jupyter_client_shakes_hands_and_sends_what_waited) {
    Peer p;
    CHECK(peer_start(&p));
    char first[JUPYTER_ID_LEN + 1], second[JUPYTER_ID_LEN + 1];
    jupyter_send(p.client, JUPYTER_SHELL, "kernel_info_request", S(""), first);
    jupyter_send(p.client, JUPYTER_SHELL, "execute_request",
                 jupyter_execute_content(p.arena, S("1"), false), second);
    jupyter_send(p.client, JUPYTER_CONTROL, "interrupt_request", S("{}"), NULL);
    CHECK(!jupyter_connected(p.client));
    const u32 order[JUPYTER_CHANNELS] = {JUPYTER_SHELL, JUPYTER_IOPUB, JUPYTER_STDIN,
                                         JUPYTER_CONTROL};
    peer_handshake(&p, order);
    CHECK_STR(str_from_cstr(jupyter_failure(p.client)), S(""));

    // One identity on every channel, which is the session its messages name.
    Str identity = peer_identity(&p, JUPYTER_SHELL);
    CHECK_EQ(identity.len, JUPYTER_ID_LEN);
    for (usize i = 0; i < identity.len; i++) {
        char c = identity.ptr[i];
        CHECK((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
    }
    CHECK_STR(peer_identity(&p, JUPYTER_STDIN), identity);
    CHECK_STR(peer_identity(&p, JUPYTER_CONTROL), identity);
    // What waited was sent in its order, each on its channel, once.
    Str session, id;
    CHECK_STR(peer_request(&p, JUPYTER_SHELL, &session, &id), S("kernel_info_request"));
    CHECK_STR(session, identity);
    CHECK_STR(id, str_from_cstr(first));
    CHECK_STR(peer_request(&p, JUPYTER_SHELL, &session, &id), S("execute_request"));
    CHECK_STR(session, identity);
    CHECK_STR(id, str_from_cstr(second));
    CHECK_STR(peer_request(&p, JUPYTER_CONTROL, &session, NULL), S("interrupt_request"));
    CHECK_STR(session, identity);
    CHECK(peer_quiet(&p, JUPYTER_SHELL));
    CHECK(peer_quiet(&p, JUPYTER_STDIN));
    CHECK(peer_quiet(&p, JUPYTER_CONTROL));
    CHECK(peer_quiet(&p, JUPYTER_IOPUB));

    // The client is woken when the kernel says something, with what it was given for that.
    os_sleep_ms(50);
    u32 wakes = atomic_load(&g_peer_wakes);
    CHECK_EQ(p.event_count, 0);
    peer_say(&p, JUPYTER_IOPUB, "another-key", "status", "{\"execution_state\":\"busy\"}");
    for (u32 n = 0; n < 5000 && atomic_load(&g_peer_wakes) == wakes; n++) os_sleep_ms(1);
    CHECK(atomic_load(&g_peer_wakes) > wakes);
    CHECK_EQ(atomic_load(&g_peer_wakes_astray), 0);
    // A message signed with another key is dropped, one that means nothing is passed over.
    peer_say(&p, JUPYTER_IOPUB, "peer-key", "comm_open", "{}");
    peer_say(&p, JUPYTER_IOPUB, "peer-key", "status", "{\"execution_state\":\"idle\"}");
    peer_say(&p, JUPYTER_STDIN, "peer-key", "input_request", "{\"prompt\":\"? \"}");
    for (u32 n = 0; n < 5000 && p.event_count < 2; n++) {
        peer_pump(&p);
        os_sleep_ms(1);
    }
    CHECK(peer_quiet(&p, JUPYTER_SHELL));
    CHECK_EQ(p.event_count, 2);
    for (u32 n = 0; n < p.event_count; n++) {
        JupyterEvent e = p.events[n];
        if (e.channel == JUPYTER_IOPUB) {
            CHECK_EQ(e.kind, JUPYTER_STATUS);
            CHECK_STR(e.state, S("idle"));
        } else {
            CHECK_EQ(e.channel, JUPYTER_STDIN);
            CHECK_EQ(e.kind, JUPYTER_ASKS);
            CHECK_STR(e.text, S("? "));
        }
    }
    CHECK(p.events[0].channel != p.events[1].channel);

    // Connected, a request leaves at once; one sent just before the client goes still
    // leaves, and then every connection is closed.
    jupyter_send(p.client, JUPYTER_STDIN, "input_reply", jupyter_input_content(p.arena, S("x")),
                 NULL);
    CHECK_STR(peer_request(&p, JUPYTER_STDIN, &session, NULL), S("input_reply"));
    CHECK_STR(session, identity);
    char last[JUPYTER_ID_LEN + 1];
    jupyter_send(p.client, JUPYTER_CONTROL, "shutdown_request",
                 jupyter_shutdown_content(p.arena, false), last);
    jupyter_client_free(p.client);
    p.client = NULL;
    CHECK_STR(peer_request(&p, JUPYTER_CONTROL, NULL, &id), S("shutdown_request"));
    CHECK_STR(id, str_from_cstr(last));
    for (u32 n = 0; n < 5000; n++) {
        bool all = true;
        for (u32 i = 0; i < JUPYTER_CHANNELS; i++) all &= p.ended[i];
        if (all) break;
        peer_pump(&p);
        os_sleep_ms(1);
    }
    for (u32 i = 0; i < JUPYTER_CHANNELS; i++) {
        CHECK(p.ended[i]);
        CHECK(peer_quiet(&p, i));
    }
    char seen[JUPYTER_ID_LEN + 1] = "";
    if (identity.len == JUPYTER_ID_LEN) memcpy(seen, identity.ptr, identity.len);
    peer_stop(&p);

    // Another client is another session. The channels may shake hands in any order, and
    // the first counts as much as the last.
    CHECK(peer_start(&p));
    const u32 back[JUPYTER_CHANNELS] = {JUPYTER_CONTROL, JUPYTER_STDIN, JUPYTER_IOPUB,
                                        JUPYTER_SHELL};
    peer_handshake(&p, back);
    identity = peer_identity(&p, JUPYTER_SHELL);
    CHECK_EQ(identity.len, JUPYTER_ID_LEN);
    CHECK(!str_eq(identity, str_from_cstr(seen)));
    peer_stop(&p);
    jupyter_client_free(NULL);
}

TEST(jupyter_client_keeps_the_first_failure) {
    Peer p;
    CHECK(peer_start(&p));
    CHECK_EQ(peer_next(&p, JUPYTER_SHELL, NULL, NULL), ZMTP_PEER);
    CHECK_EQ(peer_next(&p, JUPYTER_CONTROL, NULL, NULL), ZMTP_PEER);
    CHECK_STR(str_from_cstr(jupyter_failure(p.client)), S(""));
    // Something that is not a kernel answers on the shell port.
    const char *http = "HTTP/1.1 400 Bad Request\r\n\r\n";
    peer_write(&p, JUPYTER_SHELL, http, strlen(http));
    for (u32 n = 0; n < 5000 && !jupyter_failure(p.client)[0]; n++) {
        peer_pump(&p);
        os_sleep_ms(1);
    }
    CHECK_STR(str_from_cstr(jupyter_failure(p.client)), S("not a ZeroMQ peer"));
    JupyterEvent ev;
    CHECK(!jupyter_poll(p.client, p.arena, &ev));
    CHECK(!jupyter_connected(p.client));
    // Then every connection is closed: the reason stays the first.
    for (u32 i = 0; i < JUPYTER_CHANNELS; i++) {
        CHECK(p.fd[i] >= 0);
        if (p.fd[i] >= 0) close(p.fd[i]);
        p.fd[i] = -1;
        close(p.listening[i]);
        p.listening[i] = -1;
    }
    CHECK(peer_quiet(&p, JUPYTER_SHELL));
    CHECK_STR(str_from_cstr(jupyter_failure(p.client)), S("not a ZeroMQ peer"));
    // A request to a kernel that is gone is nothing.
    jupyter_send(p.client, JUPYTER_SHELL, "kernel_info_request", S("{}"), NULL);
    jupyter_send(p.client, JUPYTER_CONTROL, "interrupt_request", S("{}"), NULL);
    CHECK(!jupyter_poll(p.client, p.arena, &ev));
    peer_stop(&p);
}

TEST(jupyter_client_tries_again_until_the_kernel_listens) {
    // Five ports nothing listens on yet, as when a kernel has just been started.
    JupyterConnection conn;
    CHECK(jupyter_connection_new(&conn));
    JupyterClient *c = jupyter_client_new(&conn, NULL, NULL);
    Arena *a = arena_new(0);
    JupyterEvent ev;
    // Looked at now and then, as an idle application does: refused, and the time to try
    // again long past when it next looks.
    for (u32 n = 0; n < 2; n++) {
        CHECK(!jupyter_poll(c, a, &ev));
        os_sleep_ms(100);
    }
    u16 ports[JUPYTER_CHANNELS] = {conn.shell_port, conn.iopub_port, conn.stdin_port,
                                   conn.control_port};
    int listening[JUPYTER_CHANNELS], fd[JUPYTER_CHANNELS];
    for (u32 i = 0; i < JUPYTER_CHANNELS; i++) {
        listening[i] = socket_listen("127.0.0.1", ports[i], NULL);
        fd[i] = -1;
        CHECK(listening[i] >= 0);
    }
    u32 accepted = 0;
    for (u32 n = 0; n < 50 && accepted < JUPYTER_CHANNELS; n++) {
        CHECK(!jupyter_poll(c, a, &ev));
        os_sleep_ms(100);
        for (u32 i = 0; i < JUPYTER_CHANNELS; i++) {
            if (fd[i] >= 0 || listening[i] < 0) continue;
            fd[i] = socket_accept(listening[i]);
            if (fd[i] >= 0) accepted++;
        }
    }
    CHECK_EQ(accepted, JUPYTER_CHANNELS);
    CHECK_STR(str_from_cstr(jupyter_failure(c)), S(""));
    CHECK(!jupyter_connected(c));
    jupyter_client_free(c);
    for (u32 i = 0; i < JUPYTER_CHANNELS; i++) {
        if (fd[i] >= 0) close(fd[i]);
        if (listening[i] >= 0) close(listening[i]);
    }
    arena_free(a);
}
