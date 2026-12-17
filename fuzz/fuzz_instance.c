// What a second `wye` sends to the one running (net/instance) and the list of windows a session
// keeps (workspace/windows), from arbitrary bytes: decoding never crashes, what decodes is
// within its bounds, and it is read back the same once written again.
#include "net/instance.h"
#include "workspace/windows.h"

#include <string.h>

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *arena = arena_new(0);
    Str text = {(const char *)data, size};

    InstanceRequest r;
    Str why = S("");
    if (instance_decode(arena, text, &r, &why)) {
        ASSERT(r.cwd.len && r.cwd.ptr[0] == '/' && r.cwd.len < INSTANCE_PATH_MAX);
        ASSERT(r.path_count <= INSTANCE_PATHS_MAX);
        for (u32 i = 0; i < r.path_count; i++) {
            ASSERT(r.paths[i].len && r.paths[i].ptr[0] == '/');
            ASSERT(r.paths[i].len < INSTANCE_PATH_MAX);
            ASSERT(!memchr(r.paths[i].ptr, 0, r.paths[i].len));
        }
        InstanceRequest again;
        ASSERT(instance_decode(arena, instance_encode(arena, &r), &again, &why));
        ASSERT(again.path_count == r.path_count && again.new_window == r.new_window &&
               again.line == r.line && str_eq(again.cwd, r.cwd));
        for (u32 i = 0; i < r.path_count; i++) ASSERT(str_eq(again.paths[i], r.paths[i]));
    } else {
        ASSERT(why.len && r.path_count == 0);
    }

    SessionWindow *windows;
    u32 count;
    if (windows_session_decode(arena, text, &windows, &count)) {
        ASSERT(count <= WINDOWS_SESSION_MAX);
        u32 fronts = 0;
        for (u32 i = 0; i < count; i++) {
            const SessionWindow *w = &windows[i];
            ASSERT(!w->root.len || w->root.ptr[0] == '/');
            ASSERT(w->w >= 0 && w->h >= 0 && (w->w == 0) == (w->h == 0));
            ASSERT(w->display <= 255);
            fronts += w->front;
        }
        ASSERT(fronts <= 1);
        SessionWindow *again;
        u32 again_count;
        Str written = windows_session_encode(arena, windows, count);
        ASSERT(windows_session_decode(arena, written, &again, &again_count));
        ASSERT(again_count == count);
        for (u32 i = 0; i < count; i++) {
            ASSERT(str_eq(again[i].root, windows[i].root));
            ASSERT(again[i].x == windows[i].x && again[i].y == windows[i].y);
            ASSERT(again[i].w == windows[i].w && again[i].h == windows[i].h);
            ASSERT(again[i].front == windows[i].front);
        }
    } else {
        ASSERT(count == 0 && windows == NULL);
    }
    arena_free(arena);
    return 0;
}
