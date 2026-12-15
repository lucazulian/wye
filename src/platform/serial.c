#include "platform/serial.h"

#include "platform/channel.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#define READ_AHEAD MB(1) // a board that floods must not fill the memory

// --- finding ports -----------------------------------------------------------------

// What follows, down to system_port's end, reads the machine's own /dev, which is not the
// same on two machines: no test can say what it holds, and its lines are marked for that.
static bool starts(const char *s, const char *prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0; // mutate: ignore
}

// Whether a name in /dev is a serial port worth showing, and whether it is one on USB.
static bool system_port(const char *name, bool *usb) {
#ifdef __APPLE__
    // "cu." is the side that does not wait for a carrier; "tty." is the same port again.
    if (!starts(name, "cu.")) return false; // mutate: ignore
    // The machine's own: nothing a board is plugged into.
    if (!strcmp(name, "cu.Bluetooth-Incoming-Port") ||                 // mutate: ignore
        !strcmp(name, "cu.debug-console") ||                           // mutate: ignore
        !strcmp(name, "cu.wlan-debug"))                                // mutate: ignore
        return false;                                                  // mutate: ignore
    *usb = strstr(name, "usb") != NULL || strstr(name, "USB") != NULL; // mutate: ignore
    return true;                                                       // mutate: ignore
#else
    *usb = starts(name, "ttyACM") || starts(name, "ttyUSB");         // mutate: ignore
    return *usb || starts(name, "ttyAMA") || starts(name, "rfcomm"); // mutate: ignore
#endif
}

static int by_name(const void *a, const void *b) {
    return strcmp(((const SerialPort *)a)->name, ((const SerialPort *)b)->name);
}

u32 serial_list(const char *dir, SerialPort *out, u32 cap) {
    bool system = dir == NULL;
    if (system) dir = "/dev";
    DIR *d = opendir(dir);
    if (!d) return 0;
    u32 n = 0;
    for (struct dirent *e; n < cap && (e = readdir(d)) != NULL;) {
        bool usb = true;
        if (e->d_name[0] == '.') continue;
        if (system && !system_port(e->d_name, &usb)) continue;
        SerialPort *p = &out[n];
        int len = snprintf(p->path, sizeof p->path, "%s/%s", dir, e->d_name);
        if (len < 0 || (usize)len >= sizeof p->path || strlen(e->d_name) >= sizeof p->name)
            continue;
        snprintf(p->name, sizeof p->name, "%s", e->d_name);
        p->usb = usb;
        n++;
    }
    closedir(d); // mutate: ignore, what is left open or allocated is not seen by a test
    qsort(out, n, sizeof *out, by_name);
    return n;
}

// --- speed --------------------------------------------------------------------------

static const struct {
    u32 baud;
    speed_t speed;
} k_speeds[] = {
    {300, B300},         {600, B600},       {1200, B1200},     {2400, B2400},
    {4800, B4800},       {9600, B9600},     {19200, B19200},   {38400, B38400},
    {57600, B57600},     {115200, B115200}, {230400, B230400},
#ifdef B460800
    {460800, B460800},
#endif
#ifdef B500000
    {500000, B500000},
#endif
#ifdef B921600
    {921600, B921600},
#endif
#ifdef B1000000
    {1000000, B1000000},
#endif
#ifdef B1500000
    {1500000, B1500000},
#endif
#ifdef B2000000
    {2000000, B2000000},
#endif
#ifdef B3000000
    {3000000, B3000000},
#endif
#ifdef B4000000
    {4000000, B4000000},
#endif
};

#ifdef __APPLE__
// The speeds termios has no name for go through the driver: IOSSIOSPEED of
// <IOKit/serial/ioss.h>, written out here so that no framework header is needed.
#define SERIAL_IOSSIOSPEED _IOW('T', 2, speed_t)
static const u32 k_driver_speeds[] = {460800, 500000, 921600, 1000000, 1500000, 2000000, 3000000};
#endif

static bool named_speed(u32 baud, speed_t *speed) {
    for (usize i = 0; i < ARRAY_LEN(k_speeds); i++) {
        if (k_speeds[i].baud != baud) continue;
        *speed = k_speeds[i].speed;
        return true;
    }
    return false;
}

bool serial_baud_ok(u32 baud) {
    speed_t speed;
    if (named_speed(baud, &speed)) return true;
#ifdef __APPLE__
    for (usize i = 0; i < ARRAY_LEN(k_driver_speeds); i++)
        if (k_driver_speeds[i] == baud) return true;
#endif
    return false;
}

// Raw bytes both ways, 8N1, no flow control, at `baud`. False with errno set.
static bool configure(int fd, u32 baud) {
    struct termios t;
    if (!isatty(fd)) {
        errno = ENOTTY; // mutate: ignore, isatty has already said so where the tests run
        return false;
    }
    if (!serial_baud_ok(baud)) {
        errno = EINVAL;
        return false;
    }
    if (tcgetattr(fd, &t) != 0) return false; // mutate: ignore, it does not fail on a tty
    cfmakeraw(&t);
    t.c_cflag &= ~(tcflag_t)(CSTOPB | PARENB | CSIZE | CRTSCTS);
    t.c_cflag |= CS8 | CREAD | CLOCAL;
    t.c_iflag &= ~(tcflag_t)(IXON | IXOFF | IXANY);
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    speed_t speed;
    bool named = named_speed(baud, &speed);
    if (named && (cfsetispeed(&t, speed) != 0 || cfsetospeed(&t, speed) != 0)) return false;
    // mutate: ignore, a port that refuses its settings has no stand-in in the tests
    if (tcsetattr(fd, TCSANOW, &t) != 0) return false; // mutate: ignore
#ifdef __APPLE__
    if (!named) {
        speed_t wanted = (speed_t)baud;
        // mutate: ignore, a speed of the driver is taken by a USB port alone
        if (ioctl(fd, SERIAL_IOSSIOSPEED, &wanted) != 0) return false; // mutate: ignore
    }
#endif
    return true;
}

// Not waiting for a carrier, and never the terminal that controls this process.
static int open_port(const char *path, u32 baud) {
    // mutate: ignore, a test has no terminal to lose and starts no program to leak to
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC); // mutate: ignore
    if (fd < 0) return -1; // mutate: ignore, no port is descriptor 0
    if (!configure(fd, baud)) {
        int err = errno;
        close(fd);   // mutate: ignore, what is left open or allocated is not seen by a test
        errno = err; // mutate: ignore, closing does not change it when it succeeds
        return -1;
    }
    return fd;
}

// --- a port -------------------------------------------------------------------------

struct Serial {
    Channel *channel;
};

Serial *serial_open(const char *path, u32 baud, void (*wake)(void *user), void *user) {
    int fd = open_port(path, baud);
    if (fd < 0) return NULL; // mutate: ignore, no port is descriptor 0
    Channel *ch = channel_open(fd, fd, wake, user);
    if (!ch) {
        int err = errno;
        close(fd);   // mutate: ignore, what is left open or allocated is not seen by a test
        errno = err; // mutate: ignore, closing does not change it when it succeeds
        return NULL;
    }
    channel_set_limit(ch, READ_AHEAD);
    Serial *s = calloc(1, sizeof *s);
    ASSERT(s);
    s->channel = ch;
    return s;
}

void serial_write(Serial *s, const void *data, usize len) {
    channel_send(s->channel, data, len);
}

bool serial_read(Serial *s, ByteBuf *out) {
    return channel_receive(s->channel, out);
}

void serial_close(Serial *s) {
    if (!s) return;
    channel_close(s->channel, 0);
    free(s); // mutate: ignore, what is left open or allocated is not seen by a test
}

bool serial_touch(const char *path, u32 baud) {
    int fd = open_port(path, baud);
    if (fd < 0) return false; // mutate: ignore, no port is descriptor 0
    close(fd);
    return true;
}
