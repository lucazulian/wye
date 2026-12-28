// a11y/atspi_bridge: the connection that makes a11y/atspi.h reachable by a screen reader on
// Linux. A thread of its own finds the accessibility bus through the session's, registers
// the application there, answers the calls that arrive and sends the signals of what
// changed. It keeps its own copy of each window's tree, brought up to date at every
// atspi_bridge_publish, so a call is answered without waiting for the window's thread.
//
// Nothing here blocks the caller: starting returns at once, and where there is no bus the
// thread ends and no screen reader is ever said to run. What a screen reader asks to be done
// is handed to `request` on the bridge's thread, for the window's own thread to check and
// carry out.
#ifndef WYE_ATSPI_BRIDGE_H
#define WYE_ATSPI_BRIDGE_H

#include "a11y/a11y.h"

typedef struct AtspiBridge AtspiBridge;

typedef struct AtspiBridgeConfig {
    // The session bus, as DBUS_SESSION_BUS_ADDRESS gives it.
    Str address;
    // Called on the bridge's thread, while the window is still published: after
    // atspi_bridge_publish(window, NULL) has returned it is not called for that window again.
    void (*request)(void *window, const A11yRequest *req);
    // Called on the bridge's thread when atspi_bridge_screen_reader may answer differently.
    void (*changed)(void);
} AtspiBridgeConfig;

typedef enum AtspiBridgeState {
    ATSPI_BRIDGE_CONNECTING,
    ATSPI_BRIDGE_REGISTERED, // on the accessibility bus, answering
    ATSPI_BRIDGE_FAILED,     // no bus, or it hung up: nothing more is sent
} AtspiBridgeState;

AtspiBridge *atspi_bridge_start(const AtspiBridgeConfig *config);
// Hangs up and waits for the thread.
void atspi_bridge_stop(AtspiBridge *b);

AtspiBridgeState atspi_bridge_state(const AtspiBridge *b);
// Whether the session says a screen reader is on (org.a11y.Status.ScreenReaderEnabled).
bool atspi_bridge_screen_reader(const AtspiBridge *b);

// A window's tree as of now, and where its content is on the screen; the tree is copied
// before this returns. `changed` false says it is the tree of the last call. NULL withdraws
// the window.
void atspi_bridge_publish(AtspiBridge *b, void *window, const A11yTree *tree, bool changed, i32 x,
                          i32 y);
void atspi_bridge_announce(AtspiBridge *b, void *window, Str text);

#endif
