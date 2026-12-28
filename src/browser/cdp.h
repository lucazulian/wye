// browser/cdp: the Chrome DevTools Protocol on a pipe. Headless.
//
// A browser started with --remote-debugging-pipe reads messages on its descriptor 3 and writes
// them on its descriptor 4, each a JSON text ended by a NUL byte. A request has an id, a method
// and params; its answer comes back with the same id and a result or an error; an event has a
// method and no id. With Target.setAutoAttach's `flatten`, what concerns one page carries that
// page's sessionId beside it, in both directions.
//
// Here are the framing (CdpReader), the reading of one message (cdp_parse) and the writing of
// a request (cdp_write), which are pure and what the fuzz target runs, and a connection (Cdp)
// that puts them on a Channel and numbers the requests. Pairing an answer with what asked for
// it is the caller's: it keeps the id cdp_send returned.
//
// Everything the browser sends is hostile input: a page decides much of it. A message is
// bounded (CDP_MESSAGE_MAX), one that is not JSON or not a message is counted and dropped, and
// nothing here asserts on what arrived.
#ifndef WYE_BROWSER_CDP_H
#define WYE_BROWSER_CDP_H

#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/str.h"

// A picture of a whole page comes as one message, in base64.
#define CDP_MESSAGE_MAX MB(48)

// The messages in a stream of bytes.
typedef struct CdpReader {
    ByteBuf bytes;
    usize start;   // where the message being read begins
    usize scanned; // how far a NUL was looked for
    bool broken;   // a message was longer than CDP_MESSAGE_MAX: the stream is given up
} CdpReader;

void cdp_reader_feed(CdpReader *r, const u8 *bytes, usize len);
// The next whole message, without its NUL: valid until the next feed or next. False when there
// is none yet, or when the stream is broken.
bool cdp_reader_next(CdpReader *r, Str *message);
void cdp_reader_free(CdpReader *r);

typedef struct CdpMessage {
    bool event; // an event; otherwise the answer to request `id`
    u32 id;
    Str session;             // the page's session; empty for the browser's own
    Str method;              // of an event
    const JsonValue *params; // of an event: an object, never NULL
    const JsonValue *result; // of an answer that is not an error: an object, never NULL
    bool failed;             // an answer that is an error
    Str error;               // its message
} CdpMessage;

// Reads one message. False for what is not one: not JSON, not an object, neither an id that is
// a number of ours nor a method.
bool cdp_parse(Arena *arena, Str text, CdpMessage *out);
// Appends a request and its NUL. `params` is the text of a JSON object, or empty for none.
void cdp_write(ByteBuf *out, u32 id, Str session, const char *method, Str params);

typedef struct Cdp Cdp;

// A connection on the two descriptors, which it takes. `wake` (may be NULL) is called from
// another thread when there is something to read. NULL when it cannot be made.
Cdp *cdp_open(int read_fd, int write_fd, void (*wake)(void *user), void *user);
// Sends a request and returns its id, which is never 0.
u32 cdp_send(Cdp *c, Str session, const char *method, Str params);
// The next message, in `arena`. False when there is none for now.
bool cdp_next(Cdp *c, Arena *arena, CdpMessage *out);
// The browser closed the pipe, or sent a message beyond the bound: nothing more will come.
bool cdp_closed(const Cdp *c);
// Messages that were not messages, dropped.
u32 cdp_dropped(const Cdp *c);
void cdp_close(Cdp *c);

#endif
