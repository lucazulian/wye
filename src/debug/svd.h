// debug/svd: CMSIS-SVD files, which say what the peripherals of a microcontroller are: where
// each one is in memory, the registers it has, the bit fields of each register. Chip makers
// publish one per chip (the Pico SDK has rp2040.svd); a debugger reads it to show the
// registers of the hardware by name. Headless.
//
// What is read: the device's peripherals and their registers and fields, with the defaults
// for size and access that device and peripheral give; peripherals derived from another
// (derivedFrom); arrays of registers and of clusters (dim, with "%s" in the name); clusters,
// flattened into "CLUSTER_REGISTER". What is not: registers derived from another, arrays of
// peripherals, and the named values of fields (enumeratedValues).
//
// The file is untrusted input: every count is bounded, every name is cut, and a file that
// is not SVD gives false, never a crash.
#ifndef WYE_SVD_H
#define WYE_SVD_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

#define SVD_MAX_FILE MB(64)
#define SVD_MAX_PERIPHERALS 2048
#define SVD_MAX_REGISTERS 4096 // of one peripheral, arrays written out
#define SVD_MAX_ALL_REGISTERS 200000
#define SVD_MAX_FIELDS 64 // of one register
#define SVD_MAX_NAME 128

typedef enum SvdAccess {
    SVD_READ_WRITE,
    SVD_READ_ONLY,
    SVD_WRITE_ONLY,
} SvdAccess;

typedef struct SvdField {
    Str name;
    u8 lsb, width; // lsb + width <= the register's size
} SvdField;

typedef struct SvdRegister {
    Str name;
    u64 offset;       // from the peripheral's base address
    u8 size;          // in bits: 8, 16, 32 or 64
    u8 access;        // SvdAccess
    bool read_action; // reading it changes it (it clears, or pops a FIFO): not to be read idly
    SvdField *fields; // sorted by lsb, the highest first
    u32 field_count;
} SvdRegister;

typedef struct SvdPeripheral {
    Str name;
    u64 base;
    SvdRegister *registers; // sorted by offset
    u32 register_count;
} SvdPeripheral;

typedef struct Svd {
    Str device;                 // its name; may be empty
    SvdPeripheral *peripherals; // sorted by name
    u32 peripheral_count;
} Svd;

// Everything of *out is allocated in the arena. False, and *error says why, when the text is
// not an SVD file.
bool svd_parse(Str xml, Arena *arena, Svd *out, Str *error);

// A field's bits out of its register's value.
u64 svd_field_value(const SvdField *f, u64 register_value);

#endif
