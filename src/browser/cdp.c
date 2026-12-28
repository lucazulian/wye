#include "browser/cdp.h"

#include "platform/channel.h"

#include <stdlib.h>
#include <string.h>

void cdp_reader_feed(CdpReader *r, const u8 *bytes, usize len) {
    if (r->broken || !len) return;
    // What was handed out is behind `start`: make room there first.
    if (r->start) {
        memmove(r->bytes.items, r->bytes.items + r->start, r->bytes.len - r->start);
        r->bytes.len -= r->start;
        r->scanned -= r->start;
        r->start = 0;
    }
    array_append(&r->bytes, bytes, len);
}

bool cdp_reader_next(CdpReader *r, Str *message) {
    if (r->broken) return false;
    // Nothing new to look at may be no bytes at all, and no pointer to add to.
    usize fresh = r->bytes.len - r->scanned;
    const u8 *nul = fresh ? memchr(r->bytes.items + r->scanned, 0, fresh) : NULL;
    if (!nul) {
        r->scanned = r->bytes.len; // mutate: ignore (only saves scanning the same bytes again)
        if (r->bytes.len - r->start > CDP_MESSAGE_MAX) {
            r->broken = true;
            array_free(&r->bytes);
            r->start = r->scanned = 0; // mutate: ignore (a broken reader is not read again)
        }
        return false;
    }
    usize end = (usize)(nul - r->bytes.items);
    if (end - r->start > CDP_MESSAGE_MAX) {
        r->broken = true;
        array_free(&r->bytes);
        r->start = r->scanned = 0; // mutate: ignore (the same)
        return false;
    }
    *message = (Str){(const char *)r->bytes.items + r->start, end - r->start};
    r->start = r->scanned = end + 1;
    return true;
}

void cdp_reader_free(CdpReader *r) {
    array_free(&r->bytes); // mutate: ignore (a leak, which no test on macOS sees)
    *r = (CdpReader){0};
}

static const JsonValue *object_or_empty(Arena *arena, const JsonValue *v) {
    if (v && v->type == JSON_OBJECT) return v;
    JsonValue *empty = arena_alloc(arena, JsonValue);
    empty->type = JSON_OBJECT;
    return empty;
}

bool cdp_parse(Arena *arena, Str text, CdpMessage *out) {
    *out = (CdpMessage){0};
    const JsonValue *root = json_parse(arena, text, NULL);
    if (!root || root->type != JSON_OBJECT) return false;
    const JsonValue *id = json_get(root, "id"), *method = json_get(root, "method");
    const JsonValue *session = json_get(root, "sessionId");
    if (session && session->type != JSON_STRING) return false;
    out->session = session ? session->string : S("");
    if (id) {
        // An id is one this side made: a whole number that fits, and not 0.
        if (id->type != JSON_NUMBER || id->number < 1 || id->number > 4294967295.0 ||
            id->number != (f64)(u32)id->number)
            return false;
        out->id = (u32)id->number;
        const JsonValue *error = json_get(root, "error");
        if (error) {
            out->failed = true;
            out->error = json_str(json_get(error, "message"), S("the browser refused"));
        }
        out->result = object_or_empty(arena, json_get(root, "result"));
        out->params = out->result;
        return true;
    }
    if (!method || method->type != JSON_STRING || !method->string.len) return false;
    out->event = true;
    out->method = method->string;
    out->params = object_or_empty(arena, json_get(root, "params"));
    out->result = out->params;
    return true;
}

void cdp_write(ByteBuf *out, u32 id, Str session, const char *method, Str params) {
    JsonWriter w = json_writer(out);
    json_begin_object(&w);
    json_key(&w, "id");
    json_write_int(&w, id);
    json_key(&w, "method");
    json_write_str(&w, str_from_cstr(method));
    if (session.len) {
        json_key(&w, "sessionId");
        json_write_str(&w, session);
    }
    if (params.len) {
        json_key(&w, "params");
        json_write_raw(&w, params);
    }
    json_end_object(&w);
    array_push(out, 0);
}

struct Cdp {
    Channel *channel;
    CdpReader reader;
    ByteBuf incoming, outgoing;
    u32 next_id, dropped;
    bool closed;
};

Cdp *cdp_open(int read_fd, int write_fd, void (*wake)(void *user), void *user) {
    Channel *channel = channel_open(read_fd, write_fd, wake, user);
    if (!channel) return NULL;
    channel_set_limit(channel, CDP_MESSAGE_MAX + MB(1)); // mutate: ignore (a bound on waiting)
    Cdp *c = calloc(1, sizeof *c);
    ASSERT(c);
    c->channel = channel;
    return c;
}

u32 cdp_send(Cdp *c, Str session, const char *method, Str params) {
    // 0 is never an id, whatever the count comes to.
    if (++c->next_id == 0) c->next_id = 1;
    array_clear(&c->outgoing);
    cdp_write(&c->outgoing, c->next_id, session, method, params);
    channel_send(c->channel, c->outgoing.items, c->outgoing.len);
    return c->next_id;
}

bool cdp_next(Cdp *c, Arena *arena, CdpMessage *out) {
    for (;;) {
        Str text;
        while (cdp_reader_next(&c->reader, &text)) {
            // Parsed from a copy: the reader's bytes move at the next feed.
            if (cdp_parse(arena, str_dup(arena, text), out)) return true;
            c->dropped++;
        }
        if (c->reader.broken) c->closed = true;
        if (c->closed) return false;
        array_clear(&c->incoming);
        bool open = channel_receive(c->channel, &c->incoming);
        if (c->incoming.len) {
            cdp_reader_feed(&c->reader, c->incoming.items, c->incoming.len);
            continue;
        }
        if (!open) c->closed = true;
        return false;
    }
}

bool cdp_closed(const Cdp *c) {
    return c->closed;
}

u32 cdp_dropped(const Cdp *c) {
    return c->dropped;
}

void cdp_close(Cdp *c) {
    if (!c) return;
    channel_close(c->channel, 200); // mutate: ignore (how long the writer has to end, and a leak)
    cdp_reader_free(&c->reader);    // mutate: ignore (a leak, which no test on macOS sees)
    array_free(&c->incoming);       // mutate: ignore (the same)
    array_free(&c->outgoing);       // mutate: ignore (the same)
    free(c);                        // mutate: ignore (the same)
}
