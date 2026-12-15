// A board on USB: writing a UF2 file to it, and choosing the port of a serial monitor.
//
// What can be known without a window is in device/ (the UF2 format, the flash and its
// thread) and platform/serial.c. Here are the jobs a task asks for after its command (flash,
// then monitor), the two actions of the Run menu, and the words about how a flash is going:
// in the status bar, and in the tab of the task, where they stay.
#include "app/app.h"

#include "base/utf8.h"
#include "device/flash.h"
#include "platform/os.h"
#include "platform/serial.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FLASH_TAB "Flash" // the tab of a flash that is no task's

struct Device {
    Flash *flash;
    u32 seen;        // the flash's status that was last shown
    bool writing;    // its progress has a line in the tab already
    DeviceJob job;   // the one under way
    char last[420];  // how the last flash stands or ended, for device_state
    char file[1024]; // the file flashed last from the menu, offered again
};

static void wake(void *user) {
    window_wake(((App *)user)->window);
}

static const char *devices_dir(const char *sub, char *out, usize cap) {
    const char *dir = getenv("WYE_DEVICES_DIR");
    if (!dir || !*dir) return NULL;
    snprintf(out, cap, "%s/%s", dir, sub);
    return out;
}

const char *device_ports_dir(void) {
    static char dir[1024];
    return devices_dir("dev", dir, sizeof dir);
}

const char *device_volumes_dir(void) {
    static char dir[1024];
    return devices_dir("volumes", dir, sizeof dir);
}

void device_init(App *app) {
    app->device = calloc(1, sizeof *app->device);
    ASSERT(app->device);
}

void device_shutdown(App *app) {
    struct Device *d = app->device;
    if (!d) return;
    flash_free(d->flash);
    free(d);
    app->device = NULL;
}

static const char *tab_of(const struct Device *d) {
    return d->job.label[0] ? d->job.label : FLASH_TAB;
}

void device_run(App *app, const DeviceJob *job) {
    struct Device *d = app->device;
    if (!d) return;
    if (!job->flash[0]) {
        if (job->monitor) terminal_monitor(app, job->monitor_port, job->monitor_baud);
        return;
    }
    if (d->flash) {
        app_set_status(app, "a flash is under way: Run > Stop Flashing ends it");
        return;
    }
    d->job = *job;
    d->writing = false;
    // The board's port is the flash's until it has ended.
    terminal_monitors_hold(app, true);
    FlashSpec spec = {.file = d->job.flash,
                      .port = d->job.port,
                      .volume = d->job.volume,
                      .ports_dir = device_ports_dir(),
                      .volumes_dir = device_volumes_dir()};
    d->flash = flash_start(&spec, wake, app);
    d->seen = UINT32_MAX;
    app->dirty = true;
}

void device_tick(App *app) {
    struct Device *d = app->device;
    if (!d || !d->flash) return;
    u32 serial = flash_serial(d->flash);
    FlashState state = flash_state(d->flash);
    if (serial != d->seen) {
        d->seen = serial;
        char text[400];
        flash_status(d->flash, text, sizeof text);
        while (*text && !utf8_valid(str_from_cstr(text))) text[strlen(text) - 1] = 0;
        snprintf(d->last, sizeof d->last, "%s: %s",
                 state == FLASH_DONE     ? "done"
                 : state == FLASH_FAILED ? "failed"
                                         : "working",
                 text);
        app_set_status(app, "%s", text);
        // In the tab every step has a line, and the progress of the writing one for all.
        bool progress = state == FLASH_WORKING && !strncmp(text, "writing ", 8);
        if (!progress || !d->writing) terminal_note(app, tab_of(d), text);
        d->writing |= progress;
        app->dirty = true;
    }
    if (state == FLASH_WORKING) return;
    flash_free(d->flash);
    d->flash = NULL;
    terminal_monitors_hold(app, false);
    if (state == FLASH_DONE && d->job.monitor)
        terminal_monitor(app, d->job.monitor_port, d->job.monitor_baud);
    app->dirty = true;
}

u32 device_wait_ms(App *app, u32 ms) {
    struct Device *d = app->device;
    if ((d && d->flash) || terminal_monitor_waiting(app)) return MIN(ms, 100u);
    return ms;
}

Str device_state(App *app, Arena *arena) {
    struct Device *d = app->device;
    if (!d) return S("");
    return str_fmt(arena, "flash: %s\n%.*s", d->last[0] ? d->last : "none",
                   STR_ARG(terminal_monitor_state(app, arena)));
}

// --- the actions ---------------------------------------------------------------------

static void monitor_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->label[0]) terminal_monitor(app, item->label, 0);
}

// With one board there is nothing to choose: the monitor follows it, whatever its port is
// called after a restart. With several ports, the one chosen is the monitor's by name.
static void pick_monitor(App *app) {
    SerialPort *ports = malloc(SERIAL_MAX_PORTS * sizeof *ports);
    ASSERT(ports);
    u32 count = serial_list(device_ports_dir(), ports, SERIAL_MAX_PORTS), usb = 0;
    for (u32 i = 0; i < count; i++) usb += ports[i].usb;
    if (usb <= 1 && count == usb) {
        free(ports);
        terminal_monitor(app, "", 0);
        return;
    }
    array_clear(&app->picker.all);
    for (u32 i = 0; i < count; i++) {
        if (!utf8_valid(str_from_cstr(ports[i].name))) continue;
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%s", ports[i].name);
        snprintf(item.detail, sizeof item.detail, "%s", ports[i].usb ? "USB" : "");
        array_push(&app->picker.all, item);
    }
    free(ports);
    picker_open_list(app, "Monitor which serial port", monitor_answer);
}

static void flash_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    struct Device *d = app->device;
    text = str_trim(text);
    if (!text.len || text.len >= sizeof d->file) return;
    snprintf(d->file, sizeof d->file, "%.*s", STR_ARG(text));
    DeviceJob job = {0};
    if (text.ptr[0] == '/')
        snprintf(job.flash, sizeof job.flash, "%.*s", STR_ARG(text));
    else
        snprintf(job.flash, sizeof job.flash, "%s/%.*s", app->root, STR_ARG(text));
    device_run(app, &job);
}

void act_device(App *app, int what, int b) {
    UNUSED(b);
    struct Device *d = app->device;
    if (!d) return;
    switch (what) {
    case DEVICE_MONITOR:
        pick_monitor(app);
        break;
    case DEVICE_FLASH:
        picker_open(app, PICK_INPUT, "Flash which UF2 file (a path in the project)", flash_answer);
        if (d->file[0]) editor_insert(app->picker.query, str_from_cstr(d->file));
        break;
    case DEVICE_STOP:
        if (!d->flash) {
            app_set_status(app, "no flash is under way");
            break;
        }
        flash_free(d->flash);
        d->flash = NULL;
        snprintf(d->last, sizeof d->last, "failed: flashing was stopped");
        app_set_status(app, "flashing was stopped");
        terminal_note(app, tab_of(d), "flashing was stopped");
        terminal_monitors_hold(app, false);
        break;
    default:
        break;
    }
    app->dirty = true;
}
