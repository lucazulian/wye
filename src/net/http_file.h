// net/http_file: request files (.http, .rest). Headless;
// the application sends what this parses with net/http.
//
//   @host = http://localhost:8080          a variable of the file
//
//   ### Get a user                          a separator, and the request's name
//   GET {{host}}/users/1 HTTP/1.1            the request line (only a URL: GET)
//       ?verbose=true                        more of the query, on lines of their own
//   Accept: application/json                 headers, up to a blank line
//
//   {"body": "up to the next ###"}          or `< ./file.json`, the body read from a file
//
// Comments are lines that start with `#` or `//` outside a body; `# @name NAME` names the
// request. `{{name}}` is replaced by a variable of the file, then of the environment chosen in
// http-client.env.json (and http-client.private.env.json, which wins); `{{$env NAME}}` (also
// `{{$env.NAME}}` and `{{$processEnv NAME}}`) by the process's environment, so that secrets
// come from `op run` and are never written in the file; `{{$uuid}}`, `{{$timestamp}}` and
// `{{$randomInt}}` by what they say.
//
// The text is the person's file: anything is accepted, a request that cannot be sent says why.
#ifndef WYE_HTTP_FILE_H
#define WYE_HTTP_FILE_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"
#include "net/http.h"

#define HTTP_FILE_MAX_HEADERS 64
#define HTTP_FILE_MAX_VARS 256

typedef struct HttpFileVar {
    Str name, value;
} HttpFileVar;

typedef struct HttpFileRequest {
    Str name;   // from `### name` or `# @name name`; may be empty
    Str method; // upper case; "GET" when the line has only a URL
    Str url;    // as written, query lines appended, variables not replaced
    HttpHeader headers[HTTP_FILE_MAX_HEADERS];
    u32 header_count;
    Str body;      // without the blank lines around it
    Str body_file; // `< path`: the body is that file, relative to the request file
    u32 first_line, request_line, last_line; // 0-based lines: the block, its request line
    const char *error; // why it cannot be sent as written (no request line, a bad header)
} HttpFileRequest;

typedef struct HttpFile {
    HttpFileRequest *requests;
    u32 count;
    HttpFileVar vars[HTTP_FILE_MAX_VARS]; // `@name = value`; a later one with the same name wins
    u32 var_count;
} HttpFile;

// Everything points into `text` or `arena`.
HttpFile http_file_parse(Arena *arena, Str text);
// The request whose block holds the 0-based line, or NULL (a line above the first request
// that only defines variables).
const HttpFileRequest *http_file_request_at(const HttpFile *f, u32 line);

// Where the values of `{{...}}` come from, besides the file's own variables.
typedef struct HttpVarSource {
    const HttpFileVar *env; // the chosen environment of http-client.env.json
    u32 env_count;
    // The process's environment; NULL: getenv. Tests give their own.
    const char *(*getenv)(void *user, const char *name);
    void *user;
} HttpVarSource;

// Replaces every `{{...}}` in text. False, with the name in *error, for a variable nobody
// defines; variables may use variables, up to a depth that stops a loop.
bool http_file_expand(Arena *arena, const HttpFile *f, const HttpVarSource *src, Str text, Str *out,
                      Str *error);

// The environment `name` of an http-client.env.json file's text, added to *vars: a JSON
// object of objects of strings (numbers and booleans are written as text). False when the file
// does not parse or has no such environment.
bool http_file_env(Arena *arena, Str json, Str name, HttpFileVar *vars, u32 *count, u32 cap,
                   Str *error);
// The names of the environments of such a file, in order. Returns how many there are.
u32 http_file_env_names(Arena *arena, Str json, Str *names, u32 cap);

// The response, as the answer tab shows it: a line with the status, the time and the size,
// the request, the headers, a blank line, then the body (JSON pretty printed, other text as it
// is, binary as a count of bytes).
Str http_file_format_response(Arena *arena, Str method, Str url, int status, Str head, Str body,
                              u64 elapsed_ns, bool truncated);

#endif
