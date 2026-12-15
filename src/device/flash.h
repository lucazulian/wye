// device/flash: writing a UF2 file to a board over USB, with nothing but the cable. Headless.
//
// A board takes UF2 while it is in its bootloader, where it shows as a drive. One that is
// running a program is sent there first, by opening its serial port at 1200 baud: the
// convention of the Pico SDK's stdio over USB, of Arduino cores and of Adafruit's
// bootloaders. A board that does not follow it (or whose program hangs) is put there by
// hand, with its BOOTSEL or reset button, and is found the same way, as a drive.
//
// The work is done on a thread of its own: finding the board, waiting for the drive and
// writing to it all take time the caller must not spend. The caller asks how it is going.
#ifndef WYE_FLASH_H
#define WYE_FLASH_H

#include "base/base.h"
#include "base/str.h"
#include "platform/serial.h"

#define FLASH_TOUCH_BAUD 1200
#define FLASH_WAIT_MS 20000 // for the drive to show after the board was sent to its bootloader

// Which of the ports a pattern means: the one whose path or name is the pattern, else the
// only one whose name contains it; with an empty pattern, the only one on USB. Returns its
// index, -1 when there is none, -2 when several fit.
int device_pick_port(const SerialPort *ports, u32 count, const char *pattern);

typedef struct FlashSpec {
    const char *file;        // the UF2 file
    const char *port;        // which serial port is the board's, as device_pick_port; may be ""
    const char *volume;      // the bootloader drive's name or Board-ID; "" for the only one
    const char *ports_dir;   // where ports are looked for; NULL: the system's
    const char *volumes_dir; // where drives are looked for; NULL: the system's
    u32 wait_ms;             // 0: FLASH_WAIT_MS
} FlashSpec;

typedef enum FlashState {
    FLASH_WORKING,
    FLASH_DONE,
    FLASH_FAILED,
} FlashState;

typedef struct Flash Flash;

// Starts. `wake` (may be NULL) is called from the flash's thread when there is news.
Flash *flash_start(const FlashSpec *spec, void (*wake)(void *user), void *user);
FlashState flash_state(Flash *f);
// One line about where it stands, or how it ended; copied into out.
void flash_status(Flash *f, char *out, usize cap);
// Changes whenever the status does.
u32 flash_serial(Flash *f);
// Gives up if it is still at work, waits for the thread, and frees.
void flash_free(Flash *f);

#endif
