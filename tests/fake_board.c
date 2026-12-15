// A scripted board on USB, for the tests of the serial monitor and of the flash.
//
//   fake_board DIR [--bootloader] [--deaf] [--stay]
//
// It lives in DIR as a board lives in a machine:
//   DIR/dev/cu.usbmodem-fake   its serial port while its program runs: a link to a
//                              pseudo-terminal this process holds the other end of
//   DIR/volumes/FAKE-UF2       its bootloader drive, with INFO_UF2.TXT, while it waits for
//                              firmware
//   DIR/ready                  written at every start of its program, with the count
//   DIR/flashed.uf2            the last file its bootloader took
//
// Its program prints "boot N" (with a line feed alone, as firmware does) and answers every
// line it reads with "echo: LINE (cr)" or "(lf)", after how the line ended. A port set to
// 1200 baud sends it to its bootloader, as the Pico SDK's stdio over USB does; --deaf makes
// it ignore that, as a program that hangs would. A .uf2 file copied to the drive is taken,
// the drive goes, and the program starts again. --bootloader starts it in the bootloader.
// It ends when its standard input does; with --stay, only when it is told to (a signal).
#if !defined(__APPLE__) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#define PORT_NAME "cu.usbmodem-fake"
#define VOLUME_NAME "FAKE-UF2"

static char g_dir[512], g_port[640], g_volume[640];
static int g_master = -1;
static int g_boots;
static char g_out[4096]; // not yet taken by the pseudo-terminal
static size_t g_out_len;
static char g_line[256];
static size_t g_line_len;

static void say(const char *text) {
    size_t n = strlen(text);
    if (g_out_len + n <= sizeof g_out) {
        memcpy(g_out + g_out_len, text, n);
        g_out_len += n;
    }
}

static void flush(void) {
    while (g_out_len) {
        ssize_t n = write(g_master, g_out, g_out_len);
        if (n <= 0) return; // nobody has the port open yet: later
        memmove(g_out, g_out + n, g_out_len - (size_t)n);
        g_out_len -= (size_t)n;
    }
}

static void write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

// The program starts: a new port, and its greeting.
static bool boot(long blocks) {
    g_master = posix_openpt(O_RDWR | O_NOCTTY);
    if (g_master < 0 || grantpt(g_master) != 0 || unlockpt(g_master) != 0) return false;
    fcntl(g_master, F_SETFL, fcntl(g_master, F_GETFL) | O_NONBLOCK);
    // Bytes as they are, both ways: no echo of what the monitor sends.
    struct termios t;
    if (tcgetattr(g_master, &t) == 0) {
        cfmakeraw(&t);
        cfsetispeed(&t, B115200);
        cfsetospeed(&t, B115200);
        tcsetattr(g_master, TCSANOW, &t);
    }
    unlink(g_port);
    if (symlink(ptsname(g_master), g_port) != 0) return false;
    g_boots++;
    g_out_len = g_line_len = 0;
    char text[96];
    if (blocks >= 0)
        snprintf(text, sizeof text, "boot %d after %ld blocks\n", g_boots, blocks);
    else
        snprintf(text, sizeof text, "boot %d\n", g_boots);
    say(text);
    char ready[640];
    snprintf(ready, sizeof ready, "%s/ready", g_dir);
    snprintf(text, sizeof text, "%d\n", g_boots);
    write_text(ready, text);
    return true;
}

static void enter_bootloader(void) {
    if (g_master >= 0) close(g_master);
    g_master = -1;
    unlink(g_port);
    char info[768];
    mkdir(g_volume, 0755);
    snprintf(info, sizeof info, "%s/INFO_UF2.TXT", g_volume);
    write_text(info, "UF2 Bootloader v1.0\nModel: Fake Board\nBoard-ID: FAKE-BOARD\n");
}

// What the monitor sent: every line is answered.
static void read_port(void) {
    char buf[256];
    ssize_t n = read(g_master, buf, sizeof buf);
    for (ssize_t i = 0; i < n; i++) {
        char c = buf[i];
        if (c != '\r' && c != '\n') {
            if (g_line_len + 1 < sizeof g_line) g_line[g_line_len++] = c;
            continue;
        }
        char text[320];
        g_line[g_line_len] = 0;
        snprintf(text, sizeof text, "echo: %s (%s)\n", g_line, c == '\r' ? "cr" : "lf");
        say(text);
        g_line_len = 0;
    }
}

static bool asked_to_restart(void) {
    struct termios t;
    return tcgetattr(g_master, &t) == 0 && cfgetospeed(&t) == B1200;
}

// A .uf2 file on the drive whose size has stopped growing: its path goes to `out`.
static bool firmware_arrived(char *out, size_t cap, off_t *size) {
    static char seen[640];
    static off_t seen_size = -1;
    DIR *d = opendir(g_volume);
    if (!d) return false;
    bool found = false;
    for (struct dirent *e; !found && (e = readdir(d)) != NULL;) {
        size_t len = strlen(e->d_name);
        if (len < 5 || strcmp(e->d_name + len - 4, ".uf2") != 0) continue;
        struct stat st;
        snprintf(out, cap, "%s/%s", g_volume, e->d_name);
        if (stat(out, &st) != 0 || st.st_size == 0) continue;
        found = !strcmp(seen, out) && seen_size == st.st_size;
        snprintf(seen, sizeof seen, "%s", out);
        seen_size = st.st_size;
        *size = st.st_size;
    }
    closedir(d);
    if (found) seen[0] = 0, seen_size = -1;
    return found;
}

static void take_firmware(const char *path) {
    char kept[640], info[768];
    snprintf(kept, sizeof kept, "%s/flashed.uf2", g_dir);
    rename(path, kept);
    snprintf(info, sizeof info, "%s/INFO_UF2.TXT", g_volume);
    unlink(info);
    rmdir(g_volume);
}

int main(int argc, char **argv) {
    bool bootloader = false, deaf = false, stay = false;
    if (argc < 2) {
        fprintf(stderr, "usage: fake_board DIR [--bootloader] [--deaf] [--stay]\n");
        return 2;
    }
    for (int i = 2; i < argc; i++) {
        bootloader |= !strcmp(argv[i], "--bootloader");
        deaf |= !strcmp(argv[i], "--deaf");
        stay |= !strcmp(argv[i], "--stay");
    }
    char sub[640];
    snprintf(g_dir, sizeof g_dir, "%s", argv[1]);
    mkdir(g_dir, 0755);
    snprintf(sub, sizeof sub, "%s/dev", g_dir);
    mkdir(sub, 0755);
    snprintf(g_port, sizeof g_port, "%s/%s", sub, PORT_NAME);
    snprintf(sub, sizeof sub, "%s/volumes", g_dir);
    mkdir(sub, 0755);
    snprintf(g_volume, sizeof g_volume, "%s/%s", sub, VOLUME_NAME);
    if (bootloader)
        enter_bootloader();
    else if (!boot(-1))
        return 1;

    for (;;) {
        // Standard input closing is the test going away.
        struct pollfd in = {stay ? -1 : 0, POLLIN, 0};
        if (poll(&in, 1, 5) > 0) {
            char c;
            if (read(0, &c, 1) <= 0) break;
        }
        if (g_master >= 0) {
            read_port();
            flush();
            if (!deaf && asked_to_restart()) enter_bootloader();
        } else {
            char path[768];
            off_t size = 0;
            if (firmware_arrived(path, sizeof path, &size)) {
                take_firmware(path);
                if (!boot((long)(size / 512))) return 1;
            }
        }
    }
    if (g_master >= 0) close(g_master);
    unlink(g_port);
    return 0;
}
