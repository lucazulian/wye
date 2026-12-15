// device/uf2: UF2 firmware files, and the volumes of the bootloaders that take them. Headless.
//
// UF2 is the format of the bootloaders that show a board as a USB drive: the Raspberry Pi
// Pico's ROM, and those of many boards with SAMD, nRF52, ESP32-S2/S3 and STM32 chips. A file
// is a run of 512-byte blocks, each saying where its bytes go in flash; copied to the drive,
// it is written by the board, which then restarts. The drive holds INFO_UF2.TXT, which says
// what board it is.
//
// Both the file (a build's output, but any file can be named) and what a drive says of
// itself are read as untrusted input.
#ifndef WYE_UF2_H
#define WYE_UF2_H

#include "base/base.h"
#include "base/str.h"

#define UF2_BLOCK 512
#define UF2_MAX_PAYLOAD 476
#define UF2_MAX_FILE MB(256)

typedef struct Uf2Info {
    u32 blocks;      // in the file
    u32 flash;       // of them, those written to flash
    u64 bytes;       // what they carry
    u32 first, last; // addresses: the lowest written and the one after the highest
    bool has_family;
    u32 family; // the chip family the blocks for flash are meant for, when they say
} Uf2Info;

// Checks a whole file. False, and *error (a constant) says why, when it is not UF2.
bool uf2_check(Str file, Uf2Info *info, const char **error);
// "RP2040", "SAMD21"... for the families Wye knows by name; NULL for the others.
const char *uf2_family_name(u32 family);

typedef struct Uf2Volume {
    char path[512];
    char name[128];  // of its folder: "RPI-RP2"
    char board[128]; // "Board-ID:" of INFO_UF2.TXT; may be empty
    char model[128]; // "Model:"; may be empty
} Uf2Volume;

// Reads INFO_UF2.TXT into board and model (cut to fit, never with control characters).
void uf2_read_info(Str text, Uf2Volume *out);
// The bootloader volumes mounted in `dir`: its folders that hold an INFO_UF2.TXT. NULL looks
// where the system mounts removable volumes. Returns how many, up to cap.
u32 uf2_volumes(const char *dir, Uf2Volume *out, u32 cap);

#endif
