// What a screen reader is told on Linux: the trees go to the AT-SPI bridge (a11y/
// atspi_bridge.h), which answers Orca from a thread of its own, and what Orca asks to be
// done comes back as EV_A11Y events. One bridge serves every window of the process; it is
// started the first time anything asks, and never blocks the caller.
#include "platform/accessibility.h"

#include "a11y/atspi_bridge.h"
#include "platform/window_internal.h"

#include <stdio.h>
#include <stdlib.h>

static AtspiBridge *g_bridge;

static void on_request(void *window, const A11yRequest *req) {
    char value[1024];
    snprintf(value, sizeof value, "%.*s", STR_ARG(req->value));
    window_post_a11y(window, req->kind, req->id, req->start, req->len, value);
}

static AtspiBridge *bridge(void) {
    if (g_bridge) return g_bridge;
    // Where the session bus is when the environment does not say: systemd's place for it.
    char fallback[300] = "";
    const char *address = getenv("DBUS_SESSION_BUS_ADDRESS"), *runtime = getenv("XDG_RUNTIME_DIR");
    if ((!address || !address[0]) && runtime) {
        snprintf(fallback, sizeof fallback, "unix:path=%s/bus", runtime);
        address = fallback;
    }
    g_bridge =
        atspi_bridge_start(&(AtspiBridgeConfig){.address = str_from_cstr(address ? address : ""),
                                                .request = on_request,
                                                .changed = platform_wake});
    return g_bridge;
}

bool platform_screen_reader(void) {
    return atspi_bridge_screen_reader(bridge());
}

A11yUnits platform_a11y_units(void) {
    return A11Y_CHARS;
}

void window_a11y_publish(Window *w, const A11yTree *tree, const A11yEvent *events, u32 count) {
    UNUSED(events);
    int x, y;
    // A hidden window publishes nothing; one that was never published has nothing to withdraw.
    if (!window_screen_origin(w, &x, &y) || (!tree && !g_bridge)) return;
    atspi_bridge_publish(bridge(), w, tree, count > 0, x, y);
}

void window_a11y_announce(Window *w, Str text) {
    if (g_bridge) atspi_bridge_announce(g_bridge, w, text);
}

void platform_a11y_shutdown(void) {
    atspi_bridge_stop(g_bridge);
    g_bridge = NULL;
}
