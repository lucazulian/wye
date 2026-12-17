// ZMTP 3.0, the wire protocol of ZeroMQ, as much of it as talking to a Jupyter kernel takes:
// the greeting, the NULL security mechanism (no encryption, as kernels on this machine use),
// frames and messages of several parts, and a subscription. Written by hand: no ZeroMQ
// library is linked.
//
// This file is the encoding and an incremental decoder; it opens no socket. What comes from
// the other side is untrusted: a frame larger than ZMTP_MAX_FRAME, a message of more than
// ZMTP_MAX_PARTS parts or anything that is not the protocol makes the reader fail for good.
#ifndef WYE_ZMTP_H
#define WYE_ZMTP_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"

#define ZMTP_GREETING_LEN 64
#define ZMTP_MAX_FRAME (64u * 1024 * 1024)
#define ZMTP_MAX_MESSAGE (128u * 1024 * 1024)
#define ZMTP_MAX_PARTS 64

// The 64 bytes each side sends first: version 3.0, mechanism NULL.
void zmtp_greeting(ByteBuf *out);
// The READY command that ends the handshake: the kind of socket ("DEALER", "SUB", "ROUTER",
// "PUB") and, when not empty, an identity.
void zmtp_ready(ByteBuf *out, const char *socket_type, Str identity);
// One frame. A command frame is never part of a message.
void zmtp_frame(ByteBuf *out, Str data, bool more, bool command);
// A message: its parts as frames, all but the last marked as followed by more.
void zmtp_message(ByteBuf *out, const Str *parts, u32 count);
// What a SUB socket sends to receive the messages whose first part starts with `prefix`
// (all of them for an empty one).
void zmtp_subscribe(ByteBuf *out, Str prefix);

typedef enum ZmtpEvent {
    ZMTP_WAIT,    // nothing whole has arrived yet
    ZMTP_PEER,    // the greeting: the other side speaks ZMTP 3 with the NULL mechanism
    ZMTP_READY,   // its READY: zmtp_peer_type says what it is; messages may follow
    ZMTP_MESSAGE, // a message, its parts in the arena
    ZMTP_COMMAND, // another command (ERROR, PING...): its name is the only part
    ZMTP_FAILED,  // not the protocol, or over a limit: zmtp_error says which; nothing more is read
} ZmtpEvent;

typedef struct ZmtpReader {
    ByteBuf in;
    usize at; // bytes of `in` already taken
    u8 stage; // 0: before the greeting, 1: before READY, 2: after it
    bool failed;
    char error[64];
    char peer_type[16];
    // The parts of the message being received, as places in `in`.
    u32 part_count;
    usize part_start[ZMTP_MAX_PARTS], part_len[ZMTP_MAX_PARTS];
    usize message_bytes;
} ZmtpReader;

void zmtp_reader_free(ZmtpReader *r);
// Bytes from the other side.
void zmtp_feed(ZmtpReader *r, const u8 *data, usize len);
// The next thing that has arrived whole. For ZMTP_MESSAGE and ZMTP_COMMAND, *parts are
// `*count` strings in the arena. Called until it says ZMTP_WAIT.
ZmtpEvent zmtp_next(ZmtpReader *r, Arena *arena, Str **parts, u32 *count);
const char *zmtp_error(const ZmtpReader *r);
const char *zmtp_peer_type(const ZmtpReader *r);

#endif
