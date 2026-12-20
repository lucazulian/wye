// What the scripted hosting services share (tests/fake_gitlab.c, tests/fake_bitbucket.c): an
// HTTP server on 127.0.0.1, one thread a connection, one request a connection.
//
//   NAME [--log PATH] [--port-file PATH] [--stay]
//
// It prints "PORT n" and serves until its stdin closes (--stay: until killed). Every request is
// appended to the --log file as one line, "METHOD PATH auth=yes|no BODY", where auth says
// whether an Authorization header came; its value is never written. The handler runs with a
// lock held, so a fake's state needs no lock of its own.
#ifndef WYE_TESTS_FAKE_SERVE_H
#define WYE_TESTS_FAKE_SERVE_H

#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/str.h"

typedef struct FakeRequest {
    int fd;
    Str method, path; // the path with its query
    Str body;
    Str token;             // after "Bearer ", or empty
    const JsonValue *json; // the body as JSON, or NULL
    Arena *arena;          // of this request
} FakeRequest;

typedef void (*FakeHandler)(const FakeRequest *r);

// Serves until stdin closes; returns only on a failure to start.
int fake_serve(int argc, char **argv, const char *name, FakeHandler handle);
int fake_port(void);

void fake_reply(int fd, int status, const char *type, Str body, const char *extra);
void fake_reply_json(int fd, int status, ByteBuf *b);
// {"message": message}, as GitLab answers a failure.
void fake_reply_message(int fd, int status, const char *message);

void fake_key_str(JsonWriter *w, const char *key, const char *value);
void fake_key_int(JsonWriter *w, const char *key, long long value);

// The value of a parameter of the query, or the fallback.
long long fake_query_int(Str path, const char *name, long long fallback);
Str fake_query_str(Str path, const char *name);
// The number at the start of s, and what follows it; -1 when there is none.
long long fake_leading_number(Str s, Str *rest);
// A copy of a Str, NUL-terminated, on the heap.
char *fake_strdup(Str s);

#endif
