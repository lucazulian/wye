// a11y/atspi: the trees of a process's windows (a11y/a11y.h) as AT-SPI sees them, which is
// what Orca reads on Linux. An application is one object, its windows are its children, and
// every node below is an object with a path; a screen reader asks about them one method
// call at a time over D-Bus (a11y/dbus.h), and is told what changed with signals.
//
// Nothing here touches a socket. atspi_call turns one method call into its answer;
// atspi_events turns the comparison of two trees into signals. Both append encoded messages
// to a buffer that atspi_bridge.c sends. A call that asks for something to be done (a press,
// the focus, a selection) is answered at once and handed back as an AtspiRequest, to be
// checked again and carried out by the window's own thread.
//
// Text is counted in code points. Coordinates are points from the window's top left, plus
// the window's place on the screen when that is asked for and known.
#ifndef WYE_ATSPI_H
#define WYE_ATSPI_H

#include "a11y/a11y.h"
#include "a11y/dbus.h"

#define ATSPI_WINDOWS 32

typedef struct AtspiWindow {
    void *key;      // whose tree this is; NULL for a free slot
    A11yTree *tree; // owned
    i32 x, y;       // where the window's content is on the screen
} AtspiWindow;

typedef struct AtspiApp {
    AtspiWindow windows[ATSPI_WINDOWS];
    char name[64];                          // ours on the bus: ":1.42"
    char parent_name[64], parent_path[128]; // the desktop, as the registry said
    i32 id;                                 // what the registry numbered this application
    u32 serial;                             // of the last message made
} AtspiApp;

typedef struct AtspiRequest {
    void *window; // NULL: the call asked for nothing to be done
    A11yRequest req;
} AtspiRequest;

#define ATSPI_ROOT "/org/a11y/atspi/accessible/root"
#define ATSPI_NULL "/org/a11y/atspi/null"
#define ATSPI_CACHE "/org/a11y/atspi/cache"

// The slot of a window, made when `create` says so; -1 when there is none or no room.
i32 atspi_window(AtspiApp *app, void *key, bool create);
// Frees a slot and its tree.
void atspi_window_remove(AtspiApp *app, u32 slot);
void atspi_free(AtspiApp *app);

// The path of a node, as every message names it.
Str atspi_path(Arena *arena, u32 slot, u64 id);

// Answers a method call: its reply, or an error, appended to `out` (nothing when the caller
// wants no reply). `request` says what the call asked to be done, if anything; its value is
// in `arena`.
void atspi_call(AtspiApp *app, const DbusMsg *call, ByteBuf *out, AtspiRequest *request,
                Arena *arena);
// The signals that tell a screen reader what turns `old` into `now` (a11y_diff's events).
void atspi_events(AtspiApp *app, u32 slot, const A11yTree *old, const A11yTree *now,
                  const A11yEvent *events, u32 count, ByteBuf *out, Arena *arena);
// A window that appeared (its tree is in the slot) or is about to go.
void atspi_window_event(AtspiApp *app, u32 slot, bool added, ByteBuf *out, Arena *arena);
// Something said without moving the focus.
void atspi_announce(AtspiApp *app, u32 slot, Str text, ByteBuf *out, Arena *arena);

#endif
