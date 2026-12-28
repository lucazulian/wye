// a11y/dbus: the D-Bus wire format, as far as AT-SPI needs it (a11y/atspi.h): messages built
// and read, values marshalled with their alignment, and the address of a bus read from the
// text the session gives. No connection here: atspi_bridge.c owns the sockets.
//
// A message is built in two steps: its arguments into a ByteBuf with the dbus_put_* calls,
// in the order of its signature, then dbus_encode adds the header. What comes from the bus
// is hostile like any other input: dbus_decode refuses what is not a message, and a
// DbusReader that runs past its bytes sets `bad` and returns zeros from then on, so a caller
// reads all its arguments and checks once.
#ifndef WYE_DBUS_H
#define WYE_DBUS_H

#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

typedef enum DbusType {
    DBUS_CALL = 1,
    DBUS_RETURN = 2,
    DBUS_ERROR = 3,
    DBUS_SIGNAL = 4,
} DbusType;

#define DBUS_NO_REPLY 1 // flags: the caller does not wait for an answer

// A longer message is refused: nothing AT-SPI sends an application comes near it.
#define DBUS_MAX_MESSAGE (16u << 20)

typedef struct DbusMsg {
    u8 type; // DbusType
    u8 flags;
    bool big; // read: the sender wrote big-endian numbers
    u32 serial, reply_serial;
    Str path, interface, member, error_name, destination, sender;
    Str signature; // of the body: "siiva{sv}"
    Str body;
} DbusMsg;

// Appends the message. Numbers are little-endian.
void dbus_encode(ByteBuf *out, const DbusMsg *m);
// 1: a message, of *used bytes, its strings pointing into `data`; 0: more bytes are needed;
// -1: these bytes are not a message.
int dbus_decode(Str data, DbusMsg *m, usize *used);

// --- writing a body ---

void dbus_pad(ByteBuf *b, u32 align);
void dbus_put_byte(ByteBuf *b, u8 v);
void dbus_put_bool(ByteBuf *b, bool v);
void dbus_put_i16(ByteBuf *b, i16 v);
void dbus_put_u32(ByteBuf *b, u32 v);
void dbus_put_i32(ByteBuf *b, i32 v);
void dbus_put_f64(ByteBuf *b, f64 v);
// A string or an object path. The bus hangs up on text that is not UTF-8 or holds a NUL, so
// each such byte is written as '?'.
void dbus_put_str(ByteBuf *b, Str s);
// A signature, also what opens a variant: dbus_put_sig(b, "s") then the string.
void dbus_put_sig(ByteBuf *b, const char *sig);
// An array: begin returns a mark for end. `align` is the alignment of an element (4 for
// strings and integers, 8 for structs and dictionary entries, each of which starts with
// dbus_pad(b, 8)).
usize dbus_array_begin(ByteBuf *b, u32 align);
void dbus_array_end(ByteBuf *b, usize mark, u32 align);

// --- reading a body ---

typedef struct DbusReader {
    const u8 *p;
    usize len, pos;
    bool big;
    bool bad; // a value ran past the end or was malformed
} DbusReader;

DbusReader dbus_reader(const DbusMsg *m);
// Moves to the next multiple of `align`: before a struct or a dictionary entry (8).
bool dbus_get_pad(DbusReader *r, u32 align);
u8 dbus_get_byte(DbusReader *r);
bool dbus_get_bool(DbusReader *r);
u32 dbus_get_u32(DbusReader *r);
i32 dbus_get_i32(DbusReader *r);
// Points into the message; empty when bad.
Str dbus_get_str(DbusReader *r);
Str dbus_get_sig(DbusReader *r);
// Passes over the values a signature names. False (and bad) when it cannot.
bool dbus_skip(DbusReader *r, Str signature);

// The path of the first Unix socket in a bus address ("unix:path=/run/user/1000/bus,guid=..;
// tcp:..."), its %XX escapes undone. False when there is none (an abstract socket, TCP) or
// it does not fit.
bool dbus_address_path(Str address, char *out, usize cap);

#endif
