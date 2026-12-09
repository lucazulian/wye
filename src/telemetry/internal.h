// telemetry/internal: what diagnostics.c needs from telemetry.c. Not for other modules.
#ifndef WYE_TELEMETRY_INTERNAL_H
#define WYE_TELEMETRY_INTERNAL_H

#include "telemetry/telemetry.h"

// Writes the newest `max` events to fd, oldest first. Called from a signal handler: it
// takes no lock and allocates nothing, and may read an event while another thread writes it.
void tel_write_recent_events(int fd, u32 max);

#endif
