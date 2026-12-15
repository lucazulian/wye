#include "device/uf2.h"

#include "base/arena.h"
#include "base/utf8.h"
#include "platform/os.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC_START0 0x0A324655u // "UF2\n"
#define MAGIC_START1 0x9E5D5157u
#define MAGIC_END 0x0AB16F30u

#define FLAG_NOT_MAIN_FLASH 0x00000001u
#define FLAG_FAMILY 0x00002000u

#define INFO_MAX KB(16)

static u32 le32(const char *p) {
    const u8 *b = (const u8 *)p;
    return (u32)b[0] | (u32)b[1] << 8 | (u32)b[2] << 16 | (u32)b[3] << 24;
}

bool uf2_check(Str file, Uf2Info *info, const char **error) {
    const char *none;
    if (!error) error = &none;
    *info = (Uf2Info){0};
    if (!file.len) {
        *error = "the file is empty";
        return false;
    }
    if (file.len > UF2_MAX_FILE) {
        *error = "the file is too large to be firmware";
        return false;
    }
    if (file.len % UF2_BLOCK) {
        *error = "its size is not a multiple of 512 bytes";
        return false;
    }
    info->blocks = (u32)(file.len / UF2_BLOCK);
    info->first = UINT32_MAX;
    for (u32 i = 0; i < info->blocks; i++) {
        const char *b = file.ptr + (usize)i * UF2_BLOCK;
        if (le32(b) != MAGIC_START0 || le32(b + 4) != MAGIC_START1 ||
            le32(b + UF2_BLOCK - 4) != MAGIC_END) {
            *error = "a block does not start and end as UF2 blocks do";
            return false;
        }
        u32 flags = le32(b + 8), address = le32(b + 12), size = le32(b + 16);
        u32 number = le32(b + 20), total = le32(b + 24);
        if (size > UF2_MAX_PAYLOAD) {
            *error = "a block carries more than a block can hold";
            return false;
        }
        // A file may hold several runs, each numbered on its own: a block only has to
        // be inside its run.
        if (!total || number >= total) {
            *error = "a block is numbered past the end of its run";
            return false;
        }
        if (flags & FLAG_NOT_MAIN_FLASH) continue;
        info->flash++;
        info->bytes += size;
        if (address < info->first) info->first = address; // mutate: ignore, equal changes nothing
        // An address that wraps is nothing a board has.
        if (address > UINT32_MAX - size) {
            *error = "a block is addressed past the end of memory";
            return false;
        }
        // mutate: ignore, equal changes nothing
        if (address + size > info->last) info->last = address + size; // mutate: ignore
        if ((flags & FLAG_FAMILY) && !info->has_family) {
            info->has_family = true;
            info->family = le32(b + 28);
        }
    }
    if (!info->flash) {
        *error = "it has no block to write to flash";
        return false;
    }
    return true;
}

static const struct {
    u32 family;
    const char *name;
} k_families[] = {
    {0xe48bff56, "RP2040"},      {0xe48bff57, "RP2 absolute"},  {0xe48bff58, "RP2 data"},
    {0xe48bff59, "RP2350 Arm"},  {0xe48bff5a, "RP2350 RISC-V"}, {0xe48bff5b, "RP2350 Arm NS"},
    {0x68ed2b88, "SAMD21"},      {0x55114460, "SAMD51"},        {0x1b57745f, "nRF52"},
    {0xada52840, "nRF52840"},    {0xbfdd4eee, "ESP32-S2"},      {0xc47e5767, "ESP32-S3"},
    {0xd42ba06c, "ESP32-C3"},    {0x57755a57, "STM32F4"},       {0x5ee21072, "STM32F1"},
    {0x4fb2d5bd, "i.MX RT10xx"},
};

const char *uf2_family_name(u32 family) {
    for (usize i = 0; i < ARRAY_LEN(k_families); i++)
        if (k_families[i].family == family) return k_families[i].name;
    return NULL;
}

// --- bootloader volumes -------------------------------------------------------------

// The value after "Key:" on a line of its own, trimmed, as printable ASCII.
static void info_value(Str text, const char *key, char *out, usize cap) {
    out[0] = 0;
    Str k = str_from_cstr(key);
    for (usize at = 0; at < text.len;) { // mutate: ignore, a last empty line holds no key
        usize end = at;
        while (end < text.len && text.ptr[end] != '\n') end++;
        Str line = str_sub(text, at, end);
        at = end + 1;
        // mutate: ignore, a key with nothing after it gives the empty value either way
        if (line.len <= k.len || memcmp(line.ptr, k.ptr, k.len) != 0) continue; // mutate: ignore
        Str value = str_trim(str_sub(line, k.len, line.len));
        usize n = 0;
        for (usize i = 0; i < value.len && n + 1 < cap; i++) {
            char c = value.ptr[i];
            out[n++] = c >= 0x20 && c < 0x7f ? c : '?';
        }
        out[n] = 0;
        return;
    }
}

void uf2_read_info(Str text, Uf2Volume *out) {
    if (text.len > INFO_MAX) text.len = INFO_MAX; // mutate: ignore, equal changes nothing
    info_value(text, "Board-ID:", out->board, sizeof out->board);
    info_value(text, "Model:", out->model, sizeof out->model);
}

static int by_name(const void *a, const void *b) {
    return strcmp(((const Uf2Volume *)a)->name, ((const Uf2Volume *)b)->name);
}

static u32 volumes_in(const char *dir, Uf2Volume *out, u32 cap) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    u32 n = 0;
    ArenaMark scratch = scratch_begin(NULL);
    for (struct dirent *e; n < cap && (e = readdir(d)) != NULL;) {
        if (e->d_name[0] == '.' || !utf8_valid(str_from_cstr(e->d_name))) continue;
        Uf2Volume *v = &out[n];
        int len = snprintf(v->path, sizeof v->path, "%s/%s", dir, e->d_name);
        if (len < 0 || (usize)len >= sizeof v->path || strlen(e->d_name) >= sizeof v->name)
            continue;
        // FAT keeps the name in capitals; a volume mounted otherwise may show it in small.
        static const char *const names[] = {"INFO_UF2.TXT", "info_uf2.txt"};
        Str text = {0};
        bool found = false;
        for (usize k = 0; k < ARRAY_LEN(names) && !found; k++) {
            char *info =
                str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", v->path, names[k]));
            FileInfo fi = os_file_info(info);
            found = fi.exists && !fi.is_dir && fi.size <= INFO_MAX &&
                    os_read_file(scratch.arena, info, &text);
        }
        if (!found) continue;
        memcpy(v->name, e->d_name, strlen(e->d_name) + 1); // it fits: see above
        uf2_read_info(text, v);
        n++;
    }
    scratch_end(scratch); // mutate: ignore, a leak no test can see
    closedir(d);          // mutate: ignore, the same
    return n;
}

u32 uf2_volumes(const char *dir, Uf2Volume *out, u32 cap) {
    // Without a folder these are the machine's own drives, which no test may depend on.
    u32 n = 0; // mutate: ignore
    if (dir) {
        n = volumes_in(dir, out, cap);
    } else {
        char dirs[OS_VOLUME_DIRS][512]; // mutate: ignore
        u32 count = os_volume_dirs(dirs);
        for (u32 i = 0; i < count; i++)                 // mutate: ignore
            n += volumes_in(dirs[i], out + n, cap - n); // mutate: ignore
    }
    qsort(out, n, sizeof *out, by_name);
    return n;
}
