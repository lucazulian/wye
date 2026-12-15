// platform/serial: serial ports, as boards on USB and their adapters show up: finding them,
// talking to one (8 data bits, no parity, one stop bit, no flow control), and the "touch"
// that sends a board to its bootloader. Headless.
//
// A port is read by its own thread (platform/channel), so nothing here blocks on a board
// that says nothing. A board that is unplugged, or that restarts, ends the stream:
// serial_read then returns false and the port is opened again when it is back.
#ifndef WYE_SERIAL_H
#define WYE_SERIAL_H

#include "base/array.h"
#include "base/base.h"

#define SERIAL_MAX_PORTS 64

typedef struct SerialPort {
    char path[512];
    char name[128]; // the last part of the path
    bool usb;       // a board or an adapter on USB, rather than a port of the machine itself
} SerialPort;

// The ports there are, sorted by name. `dir` is where to look: NULL for where the system
// keeps them (/dev), anything else for a folder whose every entry is taken as a port (the
// tests' stand-in). Returns how many, up to cap.
u32 serial_list(const char *dir, SerialPort *out, u32 cap);

// Whether a speed can be asked of a port on this system.
bool serial_baud_ok(u32 baud);

typedef struct Serial Serial;

// NULL (see errno) when the port cannot be opened, is not a terminal device or does not take
// the speed. `wake` is called from another thread when bytes arrive or the port goes.
Serial *serial_open(const char *path, u32 baud, void (*wake)(void *user), void *user);
void serial_write(Serial *s, const void *data, usize len);
// Appends what the board sent. False once the port is gone and everything was handed over.
bool serial_read(Serial *s, ByteBuf *out);
void serial_close(Serial *s);

// Opens the port at `baud` and closes it at once. Boards whose USB serial port is their own
// (the Pico SDK's stdio over USB, Arduino cores, UF2 bootloaders of Adafruit) restart into
// the bootloader when this is done at 1200. False (see errno) when the port cannot be opened.
bool serial_touch(const char *path, u32 baud);

#endif
