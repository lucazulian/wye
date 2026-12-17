// net/instance: what a second `wye PATH` says to the Wye that is already running. Headless.
//
// One process holds every window. A `wye` started while another runs hands it its arguments
// and leaves: the request "open" on the running one's instance socket, which is a control
// socket (net/control.h) at instance_socket_path, private to its user. The request's params
// are an InstanceRequest; what arrives there is hostile input, and instance_decode says no to
// anything that is not one.
#ifndef WYE_NET_INSTANCE_H
#define WYE_NET_INSTANCE_H

#include "base/arena.h"
#include "base/json.h"
#include "base/str.h"

#define INSTANCE_PATHS_MAX 256
#define INSTANCE_PATH_MAX 4096 // bytes of one path, as a C string holds it

typedef struct InstanceRequest {
    Str cwd;         // the folder the paths were written in: absolute
    Str *paths;      // absolute once decoded; relative ones are joined to cwd
    u32 path_count;  // none: a window is asked for, or brought to the front
    bool new_window; // --new-window: do not use a window that is open
    u32 line;        // --line: where the first file opens; 0 for none
} InstanceRequest;

// The request as the params of "open" (a JSON object).
Str instance_encode(Arena *arena, const InstanceRequest *request);
// Reads params. False, with why in *error (arena), when they are not a request: a folder or a
// path that is not absolute, is empty, is too long or holds a NUL, or too many paths.
bool instance_from_json(Arena *arena, const JsonValue *params, InstanceRequest *out, Str *error);
// The same from text.
bool instance_decode(Arena *arena, Str text, InstanceRequest *out, Str *error);

// Where the instance socket is, for the Wye whose configuration folder is `config_dir`: a
// run with a configuration of its own (a test) is an instance of its own. Empty when the
// runtime folder is not this user's private one (control_socket_path).
Str instance_socket_path(Arena *arena, Str config_dir, bool make);

#endif
