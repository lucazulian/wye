#include "net/zmtp.h"

#include <stdio.h>
#include <string.h>

enum { FLAG_MORE = 1, FLAG_LONG = 2, FLAG_COMMAND = 4 };

void zmtp_greeting(ByteBuf *out) {
    u8 g[ZMTP_GREETING_LEN] = {0}; // mutate: ignore (the first byte is set below)
    g[0] = 0xFF;                   // the signature: FF, eight bytes, 7F
    g[9] = 0x7F;
    g[10] = 3; // version 3.0; the minor version, g[11], is 0
    // The mechanism, padded with zeros to 20 bytes.
    memcpy(g + 12, "NULL", 4); // mutate: ignore (a fifth byte copied is the zero already there)
    // g[32] is as-server, 0 for NULL; the rest is filler.
    array_append(out, g, sizeof g);
}

void zmtp_frame(ByteBuf *out, Str data, bool more, bool command) {
    u8 flags = (u8)((more ? FLAG_MORE : 0) | (command ? FLAG_COMMAND : 0));
    if (data.len > 255) {
        u8 head[9] = {(u8)(flags | FLAG_LONG)};
        // Not mutated: skipping the first byte of the size leaves the zero it holds anyway.
        for (u32 i = 0; i < 8; i++) // mutate: ignore
            head[1 + i] = (u8)((u64)data.len >> (56 - 8 * i));
        array_append(out, head, sizeof head);
    } else {
        u8 head[2] = {flags, (u8)data.len};
        array_append(out, head, sizeof head);
    }
    if (data.len) array_append(out, (const u8 *)data.ptr, data.len);
}

static void property(ByteBuf *body, const char *name, Str value) {
    usize n = strlen(name);
    array_push(body, (u8)n);
    array_append(body, (const u8 *)name, n);
    // No value written here is longer than 255 bytes: a socket type, an identity.
    ASSERT(value.len <= 255);
    u8 len[4] = {0, 0, 0, (u8)value.len};
    array_append(body, len, 4);
    if (value.len) array_append(body, (const u8 *)value.ptr, value.len);
}

void zmtp_ready(ByteBuf *out, const char *socket_type, Str identity) {
    ByteBuf body = {0};
    array_push(&body, 5);
    array_append(&body, (const u8 *)"READY", 5);
    property(&body, "Socket-Type", str_from_cstr(socket_type));
    if (identity.len && identity.len <= 255) property(&body, "Identity", identity);
    zmtp_frame(out, (Str){(char *)body.items, body.len}, false, true);
    array_free(&body); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
}

void zmtp_message(ByteBuf *out, const Str *parts, u32 count) {
    for (u32 i = 0; i < count; i++) zmtp_frame(out, parts[i], i + 1 < count, false);
}

void zmtp_subscribe(ByteBuf *out, Str prefix) {
    // In ZMTP 3.0 a subscription is a message whose first byte is 1.
    ByteBuf body = {0};
    array_push(&body, 1);
    if (prefix.len) array_append(&body, (const u8 *)prefix.ptr, prefix.len);
    zmtp_frame(out, (Str){(char *)body.items, body.len}, false, false);
    array_free(&body); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
}

void zmtp_reader_free(ZmtpReader *r) {
    array_free(&r->in); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    *r = (ZmtpReader){0};
}

void zmtp_feed(ZmtpReader *r, const u8 *data, usize len) {
    // Not mutated: bytes fed after a failure are never read, and none fed appends none.
    if (r->failed || !len) return; // mutate: ignore
    // What was taken and is no part of a message still arriving can go.
    if (r->at && !r->part_count) {
        memmove(r->in.items, r->in.items + r->at, r->in.len - r->at);
        r->in.len -= r->at;
        r->at = 0;
    }
    array_append(&r->in, data, len);
}

static ZmtpEvent fail(ZmtpReader *r, const char *why) {
    r->failed = true;
    snprintf(r->error, sizeof r->error, "%s", why);
    // Nothing reads the bytes again once it has failed.
    array_free(&r->in); // mutate: ignore (memory given back early, nothing a caller sees)
    return ZMTP_FAILED;
}

// The Socket-Type of a READY command's properties.
static bool ready_type(Str body, char *out, usize cap) {
    usize at = 6; // past the name
    while (at < body.len) {
        usize name_len = (u8)body.ptr[at++];
        if (name_len == 0 || body.len - at < name_len + 4) return false;
        Str name = str_sub(body, at, at + name_len);
        at += name_len;
        const u8 *l = (const u8 *)body.ptr + at;
        usize value_len = (usize)l[0] << 24 | (usize)l[1] << 16 | (usize)l[2] << 8 | l[3];
        at += 4;
        if (body.len - at < value_len) return false;
        // Names of properties do not depend on case.
        if (name.len == 11 && !strncasecmp(name.ptr, "Socket-Type", name.len)) {
            if (value_len == 0 || value_len >= cap) return false;
            for (usize i = 0; i < value_len; i++) {
                char c = body.ptr[at + i];
                if (c < 'A' || c > 'Z') return false;
                out[i] = c;
            }
            out[value_len] = 0;
        }
        at += value_len;
    }
    return out[0] != 0;
}

ZmtpEvent zmtp_next(ZmtpReader *r, Arena *arena, Str **parts, u32 *count) {
    *parts = NULL;
    *count = 0;
    if (r->failed) return ZMTP_FAILED;
    const u8 *p = r->in.items;
    if (r->stage == 0) {
        // Nothing was taken yet: the greeting starts the bytes.
        usize have = r->in.len;
        // The first bytes say at once whether this is ZMTP at all.
        if (have >= 1 && p[0] != 0xFF) return fail(r, "not a ZeroMQ peer");
        if (have >= 10 && p[9] != 0x7F) return fail(r, "not a ZeroMQ peer");
        if (have >= 11 && p[10] < 3) return fail(r, "the peer speaks an older ZMTP");
        if (have < ZMTP_GREETING_LEN) return ZMTP_WAIT;
        static const u8 null_mechanism[20] = {'N', 'U', 'L', 'L'};
        if (memcmp(p + 12, null_mechanism, 20) != 0)
            return fail(r, "the peer wants a security mechanism");
        r->at = ZMTP_GREETING_LEN;
        r->stage = 1;
        return ZMTP_PEER;
    }
    for (;;) {
        usize have = r->in.len - r->at;
        if (!have) return ZMTP_WAIT;
        u8 flags = p[r->at];
        if (flags & ~(FLAG_MORE | FLAG_LONG | FLAG_COMMAND))
            return fail(r, "a frame with unknown flags");
        bool command = flags & FLAG_COMMAND;
        if (command && (flags & FLAG_MORE)) return fail(r, "a command in parts");
        usize head = flags & FLAG_LONG ? 9 : 2;
        if (have < head) return ZMTP_WAIT;
        u64 size = 0; // mutate: ignore (eight bytes shifted in leave nothing of it)
        if (flags & FLAG_LONG)
            for (u32 i = 0; i < 8; i++) size = size << 8 | p[r->at + 1 + i];
        else
            size = p[r->at + 1];
        if (size > ZMTP_MAX_FRAME) return fail(r, "a frame that is too large");
        if (have - head < size) return ZMTP_WAIT;
        usize start = r->at + head;
        r->at = start + (usize)size;
        Str body = {(const char *)p + start, (usize)size};
        if (command) {
            if (r->part_count) return fail(r, "a command inside a message");
            usize name_len = body.len ? (u8)body.ptr[0] : 0;
            if (!name_len || name_len > body.len - 1) return fail(r, "a command without a name");
            Str name = str_sub(body, 1, 1 + name_len);
            if (r->stage == 1) {
                if (!str_eq(name, S("READY"))) return fail(r, "the peer refused the connection");
                if (!ready_type(body, r->peer_type, sizeof r->peer_type))
                    return fail(r, "a READY without a socket type");
                r->stage = 2;
                return ZMTP_READY;
            }
            *parts = arena_alloc_n(arena, Str, 1);
            (*parts)[0] = str_dup(arena, name);
            *count = 1;
            return ZMTP_COMMAND;
        }
        if (r->stage != 2) return fail(r, "a message before the handshake ended");
        if (r->part_count >= ZMTP_MAX_PARTS) return fail(r, "a message of too many parts");
        // The whole message has a limit too. Only one past 128 MB tells whether it is kept:
        // too much for a test, so the three lines that count it are not mutated.
        r->message_bytes += body.len;            // mutate: ignore
        if (r->message_bytes > ZMTP_MAX_MESSAGE) // mutate: ignore
            return fail(r, "a message that is too large");
        r->part_start[r->part_count] = start;
        r->part_len[r->part_count] = body.len;
        r->part_count++;
        if (flags & FLAG_MORE) continue;
        *parts = arena_alloc_n(arena, Str, r->part_count);
        for (u32 i = 0; i < r->part_count; i++)
            (*parts)[i] = str_dup(arena, (Str){(const char *)p + r->part_start[i], r->part_len[i]});
        *count = r->part_count;
        r->part_count = 0;
        r->message_bytes = 0; // mutate: ignore
        return ZMTP_MESSAGE;
    }
}

const char *zmtp_error(const ZmtpReader *r) {
    return r->error;
}

const char *zmtp_peer_type(const ZmtpReader *r) {
    return r->peer_type;
}
