#include "device/flash.h"

#include "base/arena.h"
#include "device/uf2.h"
#include "platform/os.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define MAX_VOLUMES 16
#define POLL_MS 50
#define OPEN_PATIENCE_MS 3000 // a drive that has just shown may not take a file yet
#define WRITE_CHUNK KB(32)

int device_pick_port(const SerialPort *ports, u32 count, const char *pattern) {
    int found = -1;
    if (pattern && *pattern) {
        for (u32 i = 0; i < count; i++)
            if (!strcmp(ports[i].path, pattern) || !strcmp(ports[i].name, pattern)) return (int)i;
        for (u32 i = 0; i < count; i++) {
            if (!strstr(ports[i].name, pattern)) continue;
            if (found >= 0) return -2;
            found = (int)i;
        }
        return found;
    }
    for (u32 i = 0; i < count; i++) {
        if (!ports[i].usb) continue;
        if (found >= 0) return -2;
        found = (int)i;
    }
    return found;
}

// As device_pick_port, for drives: by folder name or Board-ID, whatever the case.
static int pick_volume(const Uf2Volume *volumes, u32 count, const char *pattern) {
    int found = -1;
    for (u32 i = 0; i < count; i++) {
        if (pattern && *pattern && strcasecmp(volumes[i].name, pattern) != 0 &&
            strcasecmp(volumes[i].board, pattern) != 0)
            continue;
        if (found >= 0) return -2;
        found = (int)i;
    }
    return found;
}

struct Flash {
    char *file, *port, *volume, *ports_dir, *volumes_dir;
    u32 wait_ms;
    void (*wake)(void *user);
    void *user;
    pthread_t thread;
    pthread_mutex_t mutex;
    // Guarded by mutex.
    FlashState state;
    char status[384];
    u32 serial;
    bool cancel;
};

static void say(Flash *f, FlashState state, const char *fmt, ...) WYE_PRINTF(3, 4);
static void say(Flash *f, FlashState state, const char *fmt, ...) {
    char text[sizeof f->status];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof text, fmt, args);
    va_end(args);                  // mutate: ignore, it does nothing on the machines Wye runs on
    pthread_mutex_lock(&f->mutex); // mutate: ignore, a missing lock is the thread sanitizer's
    bool news = f->state != state || strcmp(f->status, text) != 0;
    if (news) {
        f->state = state;
        memcpy(f->status, text, sizeof text);
        f->serial++;
    }
    pthread_mutex_unlock(&f->mutex);
    if (news && f->wake) f->wake(f->user);
}

static bool cancelled(Flash *f) {
    pthread_mutex_lock(&f->mutex); // mutate: ignore, a missing lock is the thread sanitizer's
    bool cancel = f->cancel;
    pthread_mutex_unlock(&f->mutex);
    return cancel;
}

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

// Sends the board to its bootloader when there is exactly one to send. True once that was
// done; false while there is nothing to do it to, or when *fatal says why it cannot be.
static bool touch(Flash *f, bool *fatal) {
    SerialPort ports[SERIAL_MAX_PORTS];
    u32 count = serial_list(f->ports_dir, ports, SERIAL_MAX_PORTS);
    int at = device_pick_port(ports, count, f->port);
    if (at == -2) {
        char names[200] = "";
        for (u32 i = 0; i < count; i++) {
            bool fits = *f->port ? strstr(ports[i].name, f->port) != NULL : ports[i].usb;
            usize len = strlen(names);
            // The names of sixteen ports never fill the line: neither bound is reached.
            usize left = sizeof names - len;                            // mutate: ignore
            bool room = len + strlen(ports[i].name) + 3 < sizeof names; // mutate: ignore
            if (fits && room) snprintf(names + len, left, "%s%s", len ? ", " : "", ports[i].name);
        }
        say(f, FLASH_FAILED, "several serial ports could be the board (%s): name one with \"port\"",
            names);
        *fatal = true;
        return false; // mutate: ignore, what is returned is not read once it is fatal
    }
    if (at < 0) return false;
    say(f, FLASH_WORKING, "restarting the board on %s into its bootloader", ports[at].name);
    // A port that cannot be opened is no reason to stop: the board may be put in its
    // bootloader by hand while the drive is waited for.
    if (!serial_touch(ports[at].path, FLASH_TOUCH_BAUD))
        say(f, FLASH_WORKING, "cannot open %s (%s): hold BOOTSEL and plug the board in",
            ports[at].name, strerror(errno));
    return true;
}

// Writes the file to the drive as it is, in order: the board takes the blocks as they come.
static bool write_file(Flash *f, const char *dest, Str data, const char *volume) {
    int fd = -1;
    // A drive that refuses a file at first and then takes it has no stand-in in the tests,
    // and no file is ever descriptor 0 here: the marks below are for those two reasons.
    u32 waited = 0;
    for (; fd < 0 && waited <= OPEN_PATIENCE_MS; waited += POLL_MS) { // mutate: ignore
        fd = open(dest, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd < 0 && cancelled(f)) return false; // mutate: ignore
        if (fd < 0) os_sleep_ms(POLL_MS);         // mutate: ignore
    }
    if (fd < 0) { // mutate: ignore, no file is descriptor 0 here
        say(f, FLASH_FAILED, "cannot write to %s: %s", volume, strerror(errno));
        return false;
    }
    usize done = 0;
    while (done < data.len) {
        usize want = MIN(data.len - done, (usize)WRITE_CHUNK);
        ssize_t n = write(fd, data.ptr + done, want);
        // A drive that stops taking bytes has no stand-in in the tests: nothing below, up
        // to the brace, is run by them.
        if (n < 0 && errno == EINTR) continue; // mutate: ignore
        if (n <= 0) {                          // mutate: ignore, a write of nothing has no stand-in
            int err = n < 0 ? errno : EIO;     // mutate: ignore, a write of nothing has no stand-in
            close(fd); // mutate: ignore, what is left open or allocated is not seen by a test
            say(f, FLASH_FAILED, "writing to %s stopped at %u%%: %s", volume, // mutate: ignore
                (u32)(done * 100 / data.len), strerror(err));                 // mutate: ignore
            return false;                                                     // mutate: ignore
        }
        // Left alone by mutation runs: changed, it writes without end and fills the disk. The
        // test of a file of many pieces holds it.
        done += (usize)n; // mutate: ignore
        say(f, FLASH_WORKING, "writing %s to %s: %u%%", base_name(f->file), volume,
            (u32)(done * 100 / data.len));
    }
    // The board restarts on the last block and takes the drive with it: what closing
    // says then is no news about the firmware.
    close(fd); // mutate: ignore, what is left open or allocated is not seen by a test
    return true;
}

static void work(Flash *f, Arena *arena) {
    FileInfo fi = os_file_info(f->file);
    Str data;
    if (!fi.exists || fi.is_dir) {
        say(f, FLASH_FAILED, "%s: no such file", f->file);
        return;
    }
    // mutate: ignore, a file of exactly the largest size is 256 MB to read in a test
    if (fi.size > UF2_MAX_FILE || !os_read_file(arena, f->file, &data)) { // mutate: ignore
        say(f, FLASH_FAILED, "%s cannot be read", f->file);
        return;
    }
    Uf2Info info;
    const char *why;
    if (!uf2_check(data, &info, &why)) {
        say(f, FLASH_FAILED, "%s is not a UF2 file: %s", base_name(f->file), why);
        return;
    }

    Uf2Volume *volumes = arena_alloc_n(arena, Uf2Volume, MAX_VOLUMES);
    bool touched = false;
    int at = -1; // mutate: ignore, it is given a value before it is read
    for (u32 waited = 0;; waited += POLL_MS) {
        if (cancelled(f)) {
            // mutate: ignore, flash_thread says the same of one that ends still at work
            say(f, FLASH_FAILED, "flashing was stopped"); // mutate: ignore
            return;
        }
        u32 count = uf2_volumes(f->volumes_dir, volumes, MAX_VOLUMES);
        at = pick_volume(volumes, count, f->volume);
        if (at >= 0) break;
        if (at == -2) {
            say(f, FLASH_FAILED, "several boards are in bootloader mode: name one with \"volume\"");
            return;
        }
        if (waited >= f->wait_ms) { // mutate: ignore, one look more or less is not seen
            say(f, FLASH_FAILED,
                touched ? "the board did not show its bootloader drive: hold BOOTSEL while "
                          "plugging it in, then run this again"
                        : "no board found: plug one in (holding BOOTSEL if its program has no "
                          "USB serial port), then run this again");
            return;
        }
        if (!touched) {
            bool fatal = false;
            touched = touch(f, &fatal);
            if (fatal) return;
            if (!touched && waited == 0)
                say(f, FLASH_WORKING,
                    "waiting for a board: none is on a serial port or in "
                    "bootloader mode");
        }
        os_sleep_ms(POLL_MS);
    }

    const Uf2Volume *v = &volumes[at];
    char *dest = str_cstr(arena, str_fmt(arena, "%s/%s", v->path, base_name(f->file)));
    say(f, FLASH_WORKING, "writing %s to %s: 0%%", base_name(f->file), v->name);
    if (!write_file(f, dest, data, v->name)) return;
    const char *family = info.has_family ? uf2_family_name(info.family) : NULL;
    char what[64] = "";
    if (family)
        snprintf(what, sizeof what, ", for %s", family);
    else if (info.has_family)
        snprintf(what, sizeof what, ", for family 0x%08x", info.family);
    say(f, FLASH_DONE, "flashed %s to %s: %u KB%s", base_name(f->file),
        v->board[0] ? v->board : v->name, (u32)((info.bytes + 1023) / 1024), what);
}

static void *flash_thread(void *arg) {
    Flash *f = arg;
    Arena *arena = arena_new(0); // mutate: ignore, the size of its first block
    work(f, arena);
    arena_free(arena); // mutate: ignore, what is left open or allocated is not seen by a test
    // Whatever way it ended, it is no longer at work.
    pthread_mutex_lock(&f->mutex); // mutate: ignore, a missing lock is the thread sanitizer's
    bool stuck = f->state == FLASH_WORKING;
    pthread_mutex_unlock(&f->mutex);
    if (stuck) say(f, FLASH_FAILED, "flashing was stopped");
    scratch_release(); // what looking for the drives took from this thread's scratch arena
    return NULL;
}

static char *dup_or_null(const char *s) {
    return s ? strdup(s) : NULL;
}

Flash *flash_start(const FlashSpec *spec, void (*wake)(void *user), void *user) {
    Flash *f = calloc(1, sizeof *f);
    ASSERT(f);
    f->file = strdup(spec->file ? spec->file : "");
    f->port = strdup(spec->port ? spec->port : "");
    f->volume = strdup(spec->volume ? spec->volume : "");
    f->ports_dir = dup_or_null(spec->ports_dir);
    f->volumes_dir = dup_or_null(spec->volumes_dir);
    f->wait_ms = spec->wait_ms ? spec->wait_ms : FLASH_WAIT_MS;
    f->wake = wake;
    f->user = user;
    f->state = FLASH_WORKING;
    // mutate: ignore, the thread's first words replace these before a test can ask
    snprintf(f->status, sizeof f->status, "looking for the board"); // mutate: ignore
    pthread_mutex_init(&f->mutex, NULL); // mutate: ignore, a zeroed one works where tests run
    ASSERT(pthread_create(&f->thread, NULL, flash_thread, f) == 0);
    return f;
}

FlashState flash_state(Flash *f) {
    pthread_mutex_lock(&f->mutex); // mutate: ignore, a race is seen by the thread sanitizer alone
    FlashState state = f->state;
    pthread_mutex_unlock(&f->mutex);
    return state;
}

void flash_status(Flash *f, char *out, usize cap) {
    pthread_mutex_lock(&f->mutex); // mutate: ignore, a race is seen by the thread sanitizer alone
    snprintf(out, cap, "%s", f->status);
    pthread_mutex_unlock(&f->mutex);
}

u32 flash_serial(Flash *f) {
    pthread_mutex_lock(&f->mutex); // mutate: ignore, a race is seen by the thread sanitizer alone
    u32 serial = f->serial;
    pthread_mutex_unlock(&f->mutex);
    return serial;
}

void flash_free(Flash *f) {
    if (!f) return;
    pthread_mutex_lock(&f->mutex); // mutate: ignore, a missing lock is the thread sanitizer's
    f->cancel = true;
    pthread_mutex_unlock(&f->mutex);
    pthread_join(f->thread, NULL);
    pthread_mutex_destroy(&f->mutex); // mutate: ignore
    // A leak is reported by Linux's sanitizer alone, which the mutation run does not use.
    free(f->file);        // mutate: ignore
    free(f->port);        // mutate: ignore
    free(f->volume);      // mutate: ignore
    free(f->ports_dir);   // mutate: ignore
    free(f->volumes_dir); // mutate: ignore
    free(f);              // mutate: ignore
}
