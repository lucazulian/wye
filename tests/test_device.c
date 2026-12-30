// A board on USB: serial ports (against pseudo-terminals), UF2 files, bootloader drives, and
// the flash, alone and against tests/fake_board.c run as a real child process.
#if !defined(__APPLE__) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#include "test.h"

#include "base/arena.h"
#include "base/array.h"
#include "device/flash.h"
#include "device/uf2.h"
#include "platform/os.h"
#include "platform/process.h"
#include "platform/serial.h"
#include "workspace/tasks.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

// --- helpers ------------------------------------------------------------------------

static void temp_dir(char *out, usize cap) {
    snprintf(out, cap, "/tmp/wye-device-XXXXXX");
    CHECK(test_temp_dir(out) != NULL);
}

static char *join(Arena *a, const char *dir, const char *name) {
    return str_cstr(a, str_fmt(a, "%s/%s", dir, name));
}

static void remove_tree(const char *dir) {
    ArenaMark scratch = scratch_begin(NULL);
    char *argv[] = {"rm", "-rf", (char *)dir, NULL};
    char out[16], err[64];
    usize len;
    process_capture(argv, out, sizeof out, &len, err, sizeof err, 5000);
    scratch_end(scratch);
}

static void put32(ByteBuf *b, u32 v) {
    u8 bytes[4] = {(u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24)};
    array_append(b, bytes, 4);
}

// One UF2 block: `size` bytes for `address`, numbered `number` of `total`.
static void uf2_block(ByteBuf *b, u32 flags, u32 address, u32 size, u32 number, u32 total,
                      u32 family) {
    put32(b, 0x0A324655);
    put32(b, 0x9E5D5157);
    put32(b, flags);
    put32(b, address);
    put32(b, size);
    put32(b, number);
    put32(b, total);
    put32(b, family);
    for (u32 i = 0; i < 476; i++) array_push(b, (u8)(i < size ? number + i : 0));
    put32(b, 0x0AB16F30);
}

// Firmware for the RP2040: `blocks` full blocks from the start of its flash.
static Str firmware(Arena *a, u32 blocks) {
    ByteBuf b = {0};
    for (u32 i = 0; i < blocks; i++)
        uf2_block(&b, 0x2000, 0x10000000 + i * 256, 256, i, blocks, 0xe48bff56);
    Str out = str_dup(a, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

static bool check(Str file, const char **why) {
    Uf2Info info;
    return uf2_check(file, &info, why);
}

// --- serial ports -----------------------------------------------------------------------

TEST(serial_list_takes_every_entry_of_a_folder_sorted) {
    Arena *a = arena_new(0);
    char dir[64];
    temp_dir(dir, sizeof dir);
    CHECK(os_write_file(join(a, dir, "cu.usbmodem2"), S("")));
    CHECK(os_write_file(join(a, dir, "cu.usbmodem1"), S("")));
    CHECK(os_write_file(join(a, dir, ".hidden"), S("")));
    // In a folder that was named, a port has whatever name it was given.
    CHECK(os_write_file(join(a, dir, "board"), S("")));
    SerialPort ports[8];
    u32 n = serial_list(dir, ports, 8);
    CHECK_EQ(n, 3);
    CHECK_STR(str_from_cstr(ports[0].name), S("board"));
    CHECK_STR(str_from_cstr(ports[1].name), S("cu.usbmodem1"));
    CHECK_STR(str_from_cstr(ports[2].name), S("cu.usbmodem2"));
    CHECK_STR(str_from_cstr(ports[2].path), str_from_cstr(join(a, dir, "cu.usbmodem2")));
    CHECK(ports[0].usb && ports[1].usb && ports[2].usb);
    // No more than there is room for, and nothing from a folder that is not there.
    CHECK_EQ(serial_list(dir, ports, 1), 1);
    CHECK_EQ(serial_list(join(a, dir, "missing"), ports, 8), 0);
    remove_tree(dir);
    arena_free(a);
}

TEST(serial_baud_names_the_usual_speeds) {
    CHECK(serial_baud_ok(1200) && serial_baud_ok(9600) && serial_baud_ok(115200));
    CHECK(serial_baud_ok(230400) && serial_baud_ok(300) && serial_baud_ok(921600));
    CHECK(!serial_baud_ok(0) && !serial_baud_ok(1) && !serial_baud_ok(115201));
}

TEST(serial_open_refuses_what_is_not_a_port) {
    Arena *a = arena_new(0);
    char dir[64];
    temp_dir(dir, sizeof dir);
    char *file = join(a, dir, "file");
    CHECK(os_write_file(file, S("not a port")));
    errno = 0;
    CHECK(serial_open(file, 115200, NULL, NULL) == NULL);
    CHECK_EQ(errno, ENOTTY);
    CHECK(serial_open(join(a, dir, "missing"), 115200, NULL, NULL) == NULL);
    CHECK(!serial_touch(file, 1200));
    remove_tree(dir);
    arena_free(a);
}

// The other end of a serial port, as a board would be: a pseudo-terminal's master.
static int board_open(char *slave, usize cap) {
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0);
    fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK);
    struct termios t;
    if (tcgetattr(master, &t) == 0) {
        cfmakeraw(&t);
        tcsetattr(master, TCSANOW, &t);
    }
    snprintf(slave, cap, "%s", ptsname(master));
    return master;
}

static bool wait_bytes(Serial *s, ByteBuf *got, const char *want) {
    for (int i = 0; i < 5000; i++) {
        serial_read(s, got);
        if (str_find((Str){(const char *)got->items, got->len}, str_from_cstr(want)) != STR_NPOS)
            return true;
        os_sleep_ms(1);
    }
    return false;
}

TEST(serial_port_carries_bytes_both_ways_and_ends_with_the_board) {
    char slave[128];
    int master = board_open(slave, sizeof slave);
    Serial *s = serial_open(slave, 115200, NULL, NULL);
    CHECK(s != NULL);
    if (!s) {
        close(master);
        return;
    }
    // The port was set to the speed asked for, raw.
    struct termios t;
    CHECK(tcgetattr(master, &t) == 0);
    CHECK(cfgetospeed(&t) == B115200);
    CHECK(!(t.c_lflag & (ECHO | ICANON)));

    // Board to editor, bytes as they are: no newline is rewritten on the way.
    const char hello[] = "hello\n\x01\xff";
    CHECK_EQ(write(master, hello, sizeof hello - 1), (long long)sizeof hello - 1);
    ByteBuf got = {0};
    CHECK(wait_bytes(s, &got, "hello\n\x01\xff"));
    CHECK_EQ(got.len, sizeof hello - 1);

    // Editor to board.
    serial_write(s, "ping\r", 5);
    char buf[32];
    usize have = 0;
    for (int i = 0; i < 5000 && have < 5; i++) {
        ssize_t n = read(master, buf + have, sizeof buf - have);
        if (n > 0) have += (usize)n;
        if (have < 5) os_sleep_ms(1);
    }
    CHECK_EQ(have, 5);
    CHECK(have == 5 && !memcmp(buf, "ping\r", 5));

    // The board goes: the stream ends, once what it sent was handed over.
    CHECK_EQ(write(master, "last", 4), 4);
    array_clear(&got);
    CHECK(wait_bytes(s, &got, "last"));
    close(master);
    bool open = true;
    for (int i = 0; i < 5000 && open; i++) {
        open = serial_read(s, &got);
        if (open) os_sleep_ms(1);
    }
    CHECK(!open);
    serial_close(s);
    serial_close(NULL);
    array_free(&got);
}

TEST(serial_touch_sets_the_speed_the_bootloader_watches_for) {
    char slave[128];
    int master = board_open(slave, sizeof slave);
    CHECK(serial_touch(slave, 1200));
    struct termios t;
    CHECK(tcgetattr(master, &t) == 0);
    CHECK(cfgetospeed(&t) == B1200);
    // A speed no port takes is refused.
    errno = 0;
    CHECK(!serial_touch(slave, 1201));
    CHECK_EQ(errno, EINVAL);
    close(master);
}

TEST(device_pick_port_takes_the_only_board_or_the_one_named) {
    SerialPort ports[3] = {{.path = "/dev/cu.internal", .name = "cu.internal", .usb = false},
                           {.path = "/dev/cu.usbmodem101", .name = "cu.usbmodem101", .usb = true},
                           {.path = "/dev/cu.usbserial9", .name = "cu.usbserial9", .usb = true}};
    // Nothing named: the only port on USB.
    CHECK_EQ(device_pick_port(ports, 1, ""), -1);
    CHECK_EQ(device_pick_port(ports, 2, ""), 1);
    CHECK_EQ(device_pick_port(ports, 2, NULL), 1);
    CHECK_EQ(device_pick_port(ports, 3, ""), -2);
    CHECK_EQ(device_pick_port(ports, 0, ""), -1);
    // Named by path, by name, by a part of the name.
    CHECK_EQ(device_pick_port(ports, 3, "/dev/cu.usbserial9"), 2);
    CHECK_EQ(device_pick_port(ports, 3, "cu.usbmodem101"), 1);
    CHECK_EQ(device_pick_port(ports, 3, "modem"), 1);
    CHECK_EQ(device_pick_port(ports, 3, "internal"), 0); // a name reaches any port
    CHECK_EQ(device_pick_port(ports, 3, "usb"), -2);
    CHECK_EQ(device_pick_port(ports, 3, "nothing"), -1);
    // A whole name wins over being a part of another.
    SerialPort two[2] = {{.path = "/dev/a1", .name = "a1", .usb = true},
                         {.path = "/dev/a", .name = "a", .usb = true}};
    CHECK_EQ(device_pick_port(two, 2, "a"), 1);
}

// --- UF2 files ----------------------------------------------------------------------------

TEST(uf2_check_reads_what_a_file_holds) {
    Arena *a = arena_new(0);
    Str file = firmware(a, 3);
    Uf2Info info;
    const char *why = NULL;
    CHECK(uf2_check(file, &info, &why));
    CHECK_EQ(info.blocks, 3);
    CHECK_EQ(info.flash, 3);
    CHECK_EQ(info.bytes, 768);
    CHECK_EQ(info.first, 0x10000000);
    CHECK_EQ(info.last, 0x10000300);
    CHECK(info.has_family);
    CHECK_EQ(info.family, 0xe48bff56);
    CHECK_STR(str_from_cstr(uf2_family_name(info.family)), S("RP2040"));
    CHECK(uf2_family_name(0x12345678) == NULL);
    CHECK(uf2_check(file, &info, NULL)); // the reason is not always wanted
    arena_free(a);
}

TEST(uf2_check_counts_only_what_goes_to_flash) {
    ByteBuf b = {0};
    // A run of its own first, as the RP2350's files begin; a block that is not for flash; and
    // one without a family.
    uf2_block(&b, 0x2000, 0x10ffff00, 256, 0, 2, 0xe48bff57);
    uf2_block(&b, 0x2001, 0x00000000, 476, 0, 1, 0x11111111);
    uf2_block(&b, 0x0000, 0x20000000, 100, 0, 1, 0);
    Uf2Info info;
    CHECK(uf2_check((Str){(const char *)b.items, b.len}, &info, NULL));
    CHECK_EQ(info.blocks, 3);
    CHECK_EQ(info.flash, 2);
    CHECK_EQ(info.bytes, 356);
    CHECK_EQ(info.first, 0x10ffff00);
    CHECK_EQ(info.last, 0x20000064);
    CHECK(info.has_family);
    CHECK_EQ(info.family, 0xe48bff57); // of the first block that says, and is for flash
    array_free(&b);
}

TEST(uf2_check_refuses_what_is_not_firmware) {
    Arena *a = arena_new(0);
    const char *why = "";
    CHECK(!check(S(""), &why));
    CHECK_STR(str_from_cstr(why), S("the file is empty"));
    Str file = firmware(a, 2);
    CHECK(!check(str_sub(file, 0, file.len - 1), &why));
    CHECK_STR(str_from_cstr(why), S("its size is not a multiple of 512 bytes"));
    CHECK(!check(str_sub(file, 0, 511), &why));

    // Each of the three marks of a block.
    static const usize marks[] = {0, 4, 508};
    for (usize i = 0; i < ARRAY_LEN(marks); i++) {
        char *bad = (char *)str_dup(a, file).ptr;
        bad[512 + marks[i]] ^= 1;
        CHECK(!check((Str){bad, file.len}, &why));
        CHECK_STR(str_from_cstr(why), S("a block does not start and end as UF2 blocks do"));
    }
    // A payload longer than a block.
    ByteBuf b = {0};
    uf2_block(&b, 0, 0x10000000, 476, 0, 1, 0);
    CHECK(check((Str){(const char *)b.items, b.len}, &why));
    array_clear(&b);
    uf2_block(&b, 0, 0x10000000, 477, 0, 1, 0);
    CHECK(!check((Str){(const char *)b.items, b.len}, &why));
    CHECK_STR(str_from_cstr(why), S("a block carries more than a block can hold"));
    // Numbered outside its run, and a run of no blocks.
    array_clear(&b);
    uf2_block(&b, 0, 0x10000000, 4, 1, 1, 0);
    CHECK(!check((Str){(const char *)b.items, b.len}, &why));
    CHECK_STR(str_from_cstr(why), S("a block is numbered past the end of its run"));
    array_clear(&b);
    uf2_block(&b, 0, 0x10000000, 4, 0, 0, 0);
    CHECK(!check((Str){(const char *)b.items, b.len}, &why));
    // Addressed past the end of memory; the last byte of memory itself is fine.
    array_clear(&b);
    uf2_block(&b, 0, 0xffffffff, 2, 0, 1, 0);
    CHECK(!check((Str){(const char *)b.items, b.len}, &why));
    CHECK_STR(str_from_cstr(why), S("a block is addressed past the end of memory"));
    array_clear(&b);
    uf2_block(&b, 0, 0xfffffffe, 1, 0, 1, 0);
    CHECK(check((Str){(const char *)b.items, b.len}, &why));
    // Nothing for flash at all.
    array_clear(&b);
    uf2_block(&b, 1, 0x10000000, 4, 0, 1, 0);
    CHECK(!check((Str){(const char *)b.items, b.len}, &why));
    CHECK_STR(str_from_cstr(why), S("it has no block to write to flash"));
    array_free(&b);
    arena_free(a);
}

TEST(uf2_read_info_takes_board_and_model) {
    Uf2Volume v = {0};
    uf2_read_info(S("UF2 Bootloader v3.0\nModel: Raspberry Pi RP2\nBoard-ID: RPI-RP2\n"), &v);
    CHECK_STR(str_from_cstr(v.model), S("Raspberry Pi RP2"));
    CHECK_STR(str_from_cstr(v.board), S("RPI-RP2"));
    // Windows line ends, a last line without one, control characters, no such lines.
    uf2_read_info(S("Model:  A\tB\x01\r\nBoard-ID:X"), &v);
    CHECK_STR(str_from_cstr(v.model), S("A?B?"));
    CHECK_STR(str_from_cstr(v.board), S("X"));
    uf2_read_info(S("nothing here\nXModel: no\n"), &v);
    CHECK_STR(str_from_cstr(v.model), S(""));
    CHECK_STR(str_from_cstr(v.board), S(""));
    // A value longer than there is room for is cut, and ended.
    char longer[400];
    memset(longer, 'm', sizeof longer);
    memcpy(longer, "Model: ", 7);
    uf2_read_info((Str){longer, sizeof longer}, &v);
    CHECK_EQ(strlen(v.model), sizeof v.model - 1);
}

TEST(uf2_volumes_are_the_folders_with_an_info_file) {
    Arena *a = arena_new(0);
    char dir[64];
    temp_dir(dir, sizeof dir);
    CHECK(os_make_dir(join(a, dir, "RPI-RP2")));
    CHECK(os_write_file(join(a, dir, "RPI-RP2/INFO_UF2.TXT"),
                        S("UF2 Bootloader v3.0\nModel: Raspberry Pi RP2\nBoard-ID: RPI-RP2\n")));
    CHECK(os_make_dir(join(a, dir, "BACKUP")));
    CHECK(os_write_file(join(a, dir, "BACKUP/notes.txt"), S("a disk like any other")));
    CHECK(os_make_dir(join(a, dir, "ALPHA")));
    CHECK(os_write_file(join(a, dir, "ALPHA/info_uf2.txt"), S("Board-ID: ALPHA-1\n")));
    CHECK(os_write_file(join(a, dir, "INFO_UF2.TXT"), S("not in a volume")));
    Uf2Volume v[4];
    u32 n = uf2_volumes(dir, v, 4);
    CHECK_EQ(n, 2);
    CHECK_STR(str_from_cstr(v[0].name), S("ALPHA"));
    CHECK_STR(str_from_cstr(v[0].board), S("ALPHA-1"));
    CHECK_STR(str_from_cstr(v[1].name), S("RPI-RP2"));
    CHECK_STR(str_from_cstr(v[1].model), S("Raspberry Pi RP2"));
    CHECK_STR(str_from_cstr(v[1].path), str_from_cstr(join(a, dir, "RPI-RP2")));
    CHECK_EQ(uf2_volumes(dir, v, 1), 1);
    CHECK_EQ(uf2_volumes(join(a, dir, "missing"), v, 4), 0);
    remove_tree(dir);
    arena_free(a);
}

// --- the flash ----------------------------------------------------------------------------

typedef struct Rig {
    Arena *a;
    char dir[64];
    char *ports, *volumes, *file;
    Str data;
} Rig;

// A folder with nothing plugged in, and firmware to flash.
static Rig rig_make(void) {
    Rig r = {.a = arena_new(0)};
    temp_dir(r.dir, sizeof r.dir);
    r.ports = join(r.a, r.dir, "dev");
    r.volumes = join(r.a, r.dir, "volumes");
    r.file = join(r.a, r.dir, "app.uf2");
    r.data = firmware(r.a, 5);
    CHECK(os_make_dir(r.ports) && os_make_dir(r.volumes));
    CHECK(os_write_file(r.file, r.data));
    return r;
}

static void rig_free(Rig *r) {
    remove_tree(r->dir);
    arena_free(r->a);
}

static void rig_volume(Rig *r, const char *name, const char *board) {
    char *dir = join(r->a, r->volumes, name);
    CHECK(os_make_dir(dir));
    CHECK(os_write_file(join(r->a, dir, "INFO_UF2.TXT"),
                        str_fmt(r->a, "Model: Test\nBoard-ID: %s\n", board)));
}

// Runs a flash to its end; its last words go to `status`.
static FlashState run_flash(Rig *r, FlashSpec spec, char *status, usize cap) {
    spec.ports_dir = r->ports;
    spec.volumes_dir = r->volumes;
    if (!spec.wait_ms) spec.wait_ms = 300;
    Flash *f = flash_start(&spec, NULL, NULL);
    for (int i = 0; i < 20000 && flash_state(f) == FLASH_WORKING; i++) os_sleep_ms(1);
    FlashState state = flash_state(f);
    flash_status(f, status, cap);
    CHECK(flash_serial(f) > 0);
    flash_free(f);
    return state;
}

static bool has(const char *text, const char *part) {
    return strstr(text, part) != NULL;
}

TEST(flash_writes_the_file_to_a_board_in_its_bootloader) {
    Rig r = rig_make();
    rig_volume(&r, "RPI-RP2", "RPI-RP2");
    char status[400];
    CHECK_EQ(run_flash(&r, (FlashSpec){.file = r.file}, status, sizeof status), FLASH_DONE);
    CHECK_STR(str_from_cstr(status), S("flashed app.uf2 to RPI-RP2: 2 KB, for RP2040"));
    Str written;
    CHECK(os_read_file(r.a, join(r.a, r.volumes, "RPI-RP2/app.uf2"), &written));
    CHECK_STR(written, r.data);
    rig_free(&r);
}

TEST(flash_refuses_a_file_that_is_not_uf2) {
    Rig r = rig_make();
    rig_volume(&r, "RPI-RP2", "RPI-RP2");
    char status[400];
    CHECK(os_write_file(r.file, S("an ELF file, say")));
    CHECK_EQ(run_flash(&r, (FlashSpec){.file = r.file}, status, sizeof status), FLASH_FAILED);
    CHECK_STR(str_from_cstr(status),
              S("app.uf2 is not a UF2 file: its size is not a multiple of 512 bytes"));
    // Nothing reached the board.
    CHECK(!os_file_info(join(r.a, r.volumes, "RPI-RP2/app.uf2")).exists);
    CHECK_EQ(
        run_flash(&r, (FlashSpec){.file = join(r.a, r.dir, "missing.uf2")}, status, sizeof status),
        FLASH_FAILED);
    CHECK(has(status, "missing.uf2: no such file"));
    CHECK_EQ(run_flash(&r, (FlashSpec){.file = r.dir}, status, sizeof status), FLASH_FAILED);
    CHECK(has(status, "no such file"));
    rig_free(&r);
}

TEST(flash_gives_up_when_no_board_shows) {
    Rig r = rig_make();
    char status[400];
    u64 before = os_now_ns();
    CHECK_EQ(run_flash(&r, (FlashSpec){.file = r.file, .wait_ms = 200}, status, sizeof status),
             FLASH_FAILED);
    CHECK(has(status, "no board found"));
    // It waited what it was told to, and not much more.
    u64 took_ms = (os_now_ns() - before) / 1000000;
    CHECK(took_ms >= 200 && took_ms < 5000);
    rig_free(&r);
}

TEST(flash_asks_which_board_when_several_could_be_it) {
    Rig r = rig_make();
    char status[400];
    rig_volume(&r, "RPI-RP2", "RPI-RP2");
    rig_volume(&r, "FEATHERBOOT", "SAMD21G18A-Feather-v0");
    CHECK_EQ(run_flash(&r, (FlashSpec){.file = r.file}, status, sizeof status), FLASH_FAILED);
    CHECK(has(status, "several boards are in bootloader mode"));
    // Named by its folder or by its Board-ID, whatever the case.
    CHECK_EQ(
        run_flash(&r, (FlashSpec){.file = r.file, .volume = "featherboot"}, status, sizeof status),
        FLASH_DONE);
    CHECK(has(status, "to SAMD21G18A-Feather-v0"));
    CHECK(os_file_info(join(r.a, r.volumes, "FEATHERBOOT/app.uf2")).exists);
    CHECK(!os_file_info(join(r.a, r.volumes, "RPI-RP2/app.uf2")).exists);
    CHECK_EQ(run_flash(&r, (FlashSpec){.file = r.file, .volume = "rpi-rp2"}, status, sizeof status),
             FLASH_DONE);
    CHECK(os_file_info(join(r.a, r.volumes, "RPI-RP2/app.uf2")).exists);
    CHECK_EQ(run_flash(&r, (FlashSpec){.file = r.file, .volume = "other"}, status, sizeof status),
             FLASH_FAILED);
    rig_free(&r);
}

TEST(flash_asks_which_port_when_several_could_be_the_board) {
    Rig r = rig_make();
    char status[400];
    CHECK(os_write_file(join(r.a, r.ports, "cu.usbmodem1"), S("")));
    CHECK(os_write_file(join(r.a, r.ports, "cu.usbmodem2"), S("")));
    CHECK_EQ(run_flash(&r, (FlashSpec){.file = r.file}, status, sizeof status), FLASH_FAILED);
    CHECK_STR(str_from_cstr(status), S("several serial ports could be the board (cu.usbmodem1, "
                                       "cu.usbmodem2): name one with \"port\""));
    // One named: it cannot be opened (it is a plain file), and the drive never shows.
    CHECK_EQ(run_flash(&r, (FlashSpec){.file = r.file, .port = "usbmodem2", .wait_ms = 150}, status,
                       sizeof status),
             FLASH_FAILED);
    CHECK(has(status, "the board did not show its bootloader drive"));
    rig_free(&r);
}

TEST(flash_free_stops_one_that_is_waiting) {
    Rig r = rig_make();
    FlashSpec spec = {
        .file = r.file, .ports_dir = r.ports, .volumes_dir = r.volumes, .wait_ms = 60000};
    Flash *f = flash_start(&spec, NULL, NULL);
    for (int i = 0; i < 2000 && flash_serial(f) == 0; i++) os_sleep_ms(1);
    char status[400];
    flash_status(f, status, sizeof status);
    CHECK(has(status, "waiting for a board"));
    CHECK_EQ(flash_state(f), FLASH_WORKING);
    u64 before = os_now_ns();
    flash_free(f);
    CHECK((os_now_ns() - before) / 1000000 < 5000);
    flash_free(NULL);
    rig_free(&r);
}

// Everything a flash says, in order, as its thread says it.
typedef struct Heard {
    pthread_mutex_t mutex;
    Flash *f;
    char said[4096];
    u32 times;
} Heard;

static void hear(void *user) {
    Heard *h = user;
    // The flash may speak before flash_start has returned it: the lock is held until then.
    pthread_mutex_lock(&h->mutex);
    char status[400];
    flash_status(h->f, status, sizeof status);
    usize len = strlen(h->said);
    snprintf(h->said + len, sizeof h->said - len, "%s\n", status);
    h->times++;
    pthread_mutex_unlock(&h->mutex);
}

TEST(flash_says_each_step_and_counts_them) {
    Rig r = rig_make();
    CHECK(os_write_file(join(r.a, r.ports, "cu.usbmodem2"), S("")));
    Heard h = {0};
    pthread_mutex_init(&h.mutex, NULL);
    FlashSpec spec = {
        .file = r.file, .ports_dir = r.ports, .volumes_dir = r.volumes, .wait_ms = 150};
    pthread_mutex_lock(&h.mutex);
    h.f = flash_start(&spec, hear, &h);
    pthread_mutex_unlock(&h.mutex);
    for (int i = 0; i < 20000 && flash_state(h.f) == FLASH_WORKING; i++) os_sleep_ms(1);
    CHECK_EQ(flash_state(h.f), FLASH_FAILED);
    u32 serial = flash_serial(h.f);
    flash_free(h.f);
    // The port is a plain file: it is found, and cannot be spoken to as a board.
    CHECK(has(h.said, "restarting the board on cu.usbmodem2 into its bootloader\n"));
    CHECK(has(h.said, "cannot open cu.usbmodem2 ("));
    CHECK(has(h.said, "): hold BOOTSEL and plug the board in\n"));
    CHECK(has(h.said, "the board did not show its bootloader drive"));
    CHECK(!has(h.said, "waiting for a board"));
    CHECK_EQ(serial, h.times);
    CHECK(h.times >= 3);
    pthread_mutex_destroy(&h.mutex);
    rig_free(&r);
}

// The stand-in board, as a child process.
typedef struct Board {
    Process *process;
    Rig rig;
} Board;

static bool board_ready(Rig *r, const char *count) {
    for (int i = 0; i < 10000; i++) {
        Str text;
        ArenaMark scratch = scratch_begin(NULL);
        bool ok = os_read_file(scratch.arena, join(scratch.arena, r->dir, "ready"), &text) &&
                  str_eq(str_trim(text), str_from_cstr(count));
        scratch_end(scratch);
        if (ok) return true;
        os_sleep_ms(1);
    }
    return false;
}

static Board board_start(const char *flag) {
    Board b = {.rig = rig_make()};
    char *argv[] = {WYE_FAKE_BOARD, b.rig.dir, (char *)flag, NULL};
    b.process = process_start(argv, NULL, NULL, NULL, NULL);
    CHECK(b.process != NULL);
    return b;
}

static void board_stop(Board *b) {
    if (b->process) process_stop(b->process, 1000);
    rig_free(&b->rig);
}

TEST(flash_sends_a_running_board_to_its_bootloader_first) {
    Board b = board_start(NULL);
    Rig *r = &b.rig;
    CHECK(board_ready(r, "1"));
    // Its program runs: a port, and no drive.
    SerialPort ports[4];
    CHECK_EQ(serial_list(r->ports, ports, 4), 1);
    Uf2Volume volumes[4];
    CHECK_EQ(uf2_volumes(r->volumes, volumes, 4), 0);

    char status[400];
    CHECK_EQ(run_flash(r, (FlashSpec){.file = r->file, .wait_ms = 10000}, status, sizeof status),
             FLASH_DONE);
    CHECK_STR(str_from_cstr(status), S("flashed app.uf2 to FAKE-BOARD: 2 KB, for RP2040"));
    // The board took the file whole and started its program again.
    CHECK(board_ready(r, "2"));
    Str taken;
    CHECK(os_read_file(r->a, join(r->a, r->dir, "flashed.uf2"), &taken));
    CHECK_STR(taken, r->data);
    CHECK_EQ(uf2_volumes(r->volumes, volumes, 4), 0);

    // And it says so on its port, which is back.
    CHECK_EQ(serial_list(r->ports, ports, 4), 1);
    Serial *s = serial_open(ports[0].path, 115200, NULL, NULL);
    CHECK(s != NULL);
    if (s) {
        ByteBuf got = {0};
        CHECK(wait_bytes(s, &got, "boot 2 after 5 blocks\n"));
        serial_write(s, "hi\r", 3);
        CHECK(wait_bytes(s, &got, "echo: hi (cr)\n"));
        serial_write(s, "there\n", 6);
        CHECK(wait_bytes(s, &got, "echo: there (lf)\n"));
        serial_close(s);
        array_free(&got);
    }
    board_stop(&b);
}

TEST(flash_finds_a_board_put_in_its_bootloader_by_hand) {
    Board b = board_start("--bootloader");
    Rig *r = &b.rig;
    char status[400];
    CHECK_EQ(run_flash(r, (FlashSpec){.file = r->file, .wait_ms = 10000}, status, sizeof status),
             FLASH_DONE);
    CHECK(board_ready(r, "1"));
    board_stop(&b);
}

TEST(flash_says_what_to_do_with_a_board_that_does_not_restart) {
    Board b = board_start("--deaf");
    Rig *r = &b.rig;
    CHECK(board_ready(r, "1"));
    char status[400];
    CHECK_EQ(run_flash(r, (FlashSpec){.file = r->file, .wait_ms = 300}, status, sizeof status),
             FLASH_FAILED);
    CHECK_STR(str_from_cstr(status),
              S("the board did not show its bootloader drive: hold BOOTSEL while plugging it in, "
                "then run this again"));
    board_stop(&b);
}

// --- tasks that flash ---------------------------------------------------------------------

TEST(tasks_flash_and_monitor_are_read) {
    Arena *a = arena_new(0);
    Tasks tasks = {0};
    Str error = {0};
    CHECK(tasks_load(
        &tasks,
        S("[{\"label\": \"ugo\", \"command\": \"make firmware\", \"flash\": \"build/ugo.uf2\","
          "  \"monitor\": true},"
          " {\"flash\": {\"file\": \"a.uf2\", \"port\": \"usbmodem1\", \"volume\": \"RPI-RP2\"},"
          "  \"monitor\": {\"baud\": 9600}},"
          " {\"monitor\": {\"port\": \"usbserial\", \"baud\": 99999999}, \"args\": [\"x\"]},"
          " {\"label\": \"nothing\"},"
          " {\"command\": \"make\", \"flash\": 3, \"monitor\": \"yes\"}]"),
        true, a, &error));
    CHECK_EQ(tasks.len, 4);
    const Task *t = &tasks.items[0];
    CHECK_STR(t->label, S("ugo"));
    CHECK_STR(t->command, S("make firmware"));
    CHECK_STR(t->flash, S("build/ugo.uf2"));
    CHECK(t->monitor && !t->monitor_baud && !t->monitor_port.len && !t->flash_port.len);
    // Without a command: named after what it does, and the monitor follows the flash's port.
    t = &tasks.items[1];
    CHECK_STR(t->label, S("flash a.uf2"));
    CHECK_STR(t->command, S(""));
    CHECK_STR(t->flash_port, S("usbmodem1"));
    CHECK_STR(t->flash_volume, S("RPI-RP2"));
    CHECK_STR(t->monitor_port, S("usbmodem1"));
    CHECK(t->monitor);
    CHECK_EQ(t->monitor_baud, 9600);
    // A monitor alone; a speed out of range is the settings'; arguments belong to a command.
    t = &tasks.items[2];
    CHECK_STR(t->label, S("serial monitor"));
    CHECK_STR(t->command, S(""));
    CHECK_STR(t->monitor_port, S("usbserial"));
    CHECK_EQ(t->monitor_baud, 0);
    CHECK(!t->flash.len);
    // What is not a file or a yes is neither.
    t = &tasks.items[3];
    CHECK_STR(t->command, S("make"));
    CHECK(!t->flash.len && !t->monitor);
    tasks_free(&tasks);
    arena_free(a);
}

// --- what mutation testing found unpinned in the UF2 reader ---------------------------------

TEST(uf2_check_leaves_nothing_behind_when_it_refuses) {
    Uf2Info info;
    memset(&info, 0xff, sizeof info);
    const char *why = NULL;
    CHECK(!uf2_check(S(""), &info, &why));
    CHECK_EQ(info.blocks, 0);
    CHECK_EQ(info.flash, 0);
    CHECK(!info.has_family);
    // Too large is known from the size alone: nothing of the file is read.
    char one = 0;
    CHECK(!uf2_check((Str){&one, (usize)UF2_MAX_FILE + UF2_BLOCK}, &info, &why));
    CHECK_STR(str_from_cstr(why), S("the file is too large to be firmware"));
}

TEST(uf2_family_name_knows_more_than_the_first) {
    CHECK_STR(str_from_cstr(uf2_family_name(0xe48bff59)), S("RP2350 Arm"));
    CHECK_STR(str_from_cstr(uf2_family_name(0x68ed2b88)), S("SAMD21"));
    CHECK_STR(str_from_cstr(uf2_family_name(0x4fb2d5bd)), S("i.MX RT10xx"));
}

TEST(uf2_read_info_keeps_printable_ascii_only) {
    Uf2Volume v = {0};
    // A space and a tilde are the ends of what is kept; the characters beside them are not.
    uf2_read_info(S("Model: a b\x1f~\x7fz\n"), &v);
    CHECK_STR(str_from_cstr(v.model), S("a b?~?z"));
}

TEST(uf2_volumes_skip_names_and_files_too_long) {
    Arena *a = arena_new(0);
    char dir[64];
    temp_dir(dir, sizeof dir);
    Uf2Volume v[4];
    // The longest name there is room for, and one character more.
    char fits[sizeof v[0].name], over[sizeof v[0].name + 1];
    memset(fits, 'F', sizeof fits - 1);
    fits[sizeof fits - 1] = 0;
    memset(over, 'O', sizeof over - 1);
    over[sizeof over - 1] = 0;
    CHECK(os_make_dir(join(a, dir, fits)));
    CHECK(os_write_file(join(a, join(a, dir, fits), "INFO_UF2.TXT"), S("Board-ID: FITS\n")));
    CHECK(os_make_dir(join(a, dir, over)));
    CHECK(os_write_file(join(a, join(a, dir, over), "INFO_UF2.TXT"), S("Board-ID: OVER\n")));
    // An information file of the largest size read, and one byte more.
    usize most = KB(16);
    char *text = arena_alloc_n(a, char, most + 1);
    memset(text, '\n', most + 1);
    memcpy(text, "Board-ID: MOST", 14);
    CHECK(os_make_dir(join(a, dir, "MOST")));
    CHECK(os_write_file(join(a, dir, "MOST/INFO_UF2.TXT"), (Str){text, most}));
    CHECK(os_make_dir(join(a, dir, "TOO-MUCH")));
    CHECK(os_write_file(join(a, dir, "TOO-MUCH/INFO_UF2.TXT"), (Str){text, most + 1}));
    u32 n = uf2_volumes(dir, v, 4);
    CHECK_EQ(n, 2);
    CHECK_STR(str_from_cstr(v[0].name), str_from_cstr(fits));
    CHECK_STR(str_from_cstr(v[0].board), S("FITS"));
    CHECK_STR(str_from_cstr(v[1].board), S("MOST"));
    remove_tree(dir);
    arena_free(a);
}

TEST(flash_writes_a_file_of_many_pieces_whole) {
    Rig r = rig_make();
    rig_volume(&r, "RPI-RP2", "RPI-RP2");
    // More than is written at once, and a last block of one byte: 51201 bytes of program.
    ByteBuf b = {0};
    for (u32 i = 0; i < 200; i++)
        uf2_block(&b, 0x2000, 0x10000000 + i * 256, 256, i, 201, 0xe48bff56);
    uf2_block(&b, 0x2000, 0x10000000 + 200 * 256, 1, 200, 201, 0xe48bff56);
    Str data = {(const char *)b.items, b.len};
    CHECK(os_write_file(r.file, data));
    Heard h = {0};
    pthread_mutex_init(&h.mutex, NULL);
    FlashSpec spec = {.file = r.file, .ports_dir = r.ports, .volumes_dir = r.volumes};
    pthread_mutex_lock(&h.mutex);
    h.f = flash_start(&spec, hear, &h);
    pthread_mutex_unlock(&h.mutex);
    for (int i = 0; i < 20000 && flash_state(h.f) == FLASH_WORKING; i++) os_sleep_ms(1);
    CHECK_EQ(flash_state(h.f), FLASH_DONE);
    flash_free(h.f);
    CHECK(has(h.said, "writing app.uf2 to RPI-RP2: 0%\n"));
    CHECK(has(h.said, "writing app.uf2 to RPI-RP2: 100%\n"));
    // 51201 bytes are 50 KB and one byte more.
    CHECK(has(h.said, "flashed app.uf2 to RPI-RP2: 51 KB, for RP2040\n"));
    Str written;
    CHECK(os_read_file(r.a, join(r.a, r.volumes, "RPI-RP2/app.uf2"), &written));
    CHECK_STR(written, data);
    // A whole number of kilobytes is not rounded further up.
    CHECK(os_write_file(r.file, firmware(r.a, 4)));
    char status[400];
    CHECK_EQ(run_flash(&r, (FlashSpec){.file = r.file}, status, sizeof status), FLASH_DONE);
    CHECK_STR(str_from_cstr(status), S("flashed app.uf2 to RPI-RP2: 1 KB, for RP2040"));
    array_free(&b);
    pthread_mutex_destroy(&h.mutex);
    rig_free(&r);
}

TEST(flash_names_only_the_ports_that_fit_and_then_says_no_more) {
    Rig r = rig_make();
    CHECK(os_write_file(join(r.a, r.ports, "cu.usbmodem1"), S("")));
    CHECK(os_write_file(join(r.a, r.ports, "cu.usbmodem2"), S("")));
    CHECK(os_write_file(join(r.a, r.ports, "cu.usbserial9"), S("")));
    FlashSpec spec = {.file = r.file,
                      .port = "usbmodem",
                      .ports_dir = r.ports,
                      .volumes_dir = r.volumes,
                      .wait_ms = 2000};
    Flash *f = flash_start(&spec, NULL, NULL);
    for (int i = 0; i < 20000 && flash_state(f) == FLASH_WORKING; i++) os_sleep_ms(1);
    u32 serial = flash_serial(f);
    // What failed stays failed: it does not go on looking.
    os_sleep_ms(200);
    char status[400];
    flash_status(f, status, sizeof status);
    CHECK_EQ(flash_state(f), FLASH_FAILED);
    CHECK_EQ(flash_serial(f), serial);
    CHECK_STR(str_from_cstr(status), S("several serial ports could be the board (cu.usbmodem1, "
                                       "cu.usbmodem2): name one with \"port\""));
    flash_free(f);
    rig_free(&r);
}

TEST(flash_says_when_the_drive_does_not_take_the_file) {
    Rig r = rig_make();
    rig_volume(&r, "RPI-RP2", "RPI-RP2");
    // A folder is where the file would go: it cannot be written, whoever asks.
    CHECK(os_make_dir(join(r.a, r.volumes, "RPI-RP2/app.uf2")));
    char status[400];
    CHECK_EQ(run_flash(&r, (FlashSpec){.file = r.file}, status, sizeof status), FLASH_FAILED);
    CHECK(has(status, "cannot write to RPI-RP2: "));
    rig_free(&r);
}

TEST(flash_refuses_a_file_too_large_to_be_firmware) {
    Rig r = rig_make();
    rig_volume(&r, "RPI-RP2", "RPI-RP2");
    // A file of holes: it takes no room, and is one byte more than is read.
    int fd = open(r.file, O_WRONLY | O_TRUNC);
    CHECK(fd >= 0);
    CHECK(ftruncate(fd, (off_t)UF2_MAX_FILE + 1) == 0);
    close(fd);
    char status[400];
    CHECK_EQ(run_flash(&r, (FlashSpec){.file = r.file}, status, sizeof status), FLASH_FAILED);
    CHECK_STR(str_from_cstr(status), str_fmt(r.a, "%s cannot be read", r.file));
    rig_free(&r);
}

TEST(flash_stopped_says_that_it_was) {
    Rig r = rig_make();
    Heard h = {0};
    pthread_mutex_init(&h.mutex, NULL);
    FlashSpec spec = {
        .file = r.file, .ports_dir = r.ports, .volumes_dir = r.volumes, .wait_ms = 60000};
    pthread_mutex_lock(&h.mutex);
    h.f = flash_start(&spec, hear, &h);
    pthread_mutex_unlock(&h.mutex);
    for (int i = 0; i < 2000 && flash_serial(h.f) == 0; i++) os_sleep_ms(1);
    flash_free(h.f);
    CHECK(has(h.said, "waiting for a board"));
    CHECK(has(h.said, "flashing was stopped\n"));
    pthread_mutex_destroy(&h.mutex);
    rig_free(&r);
}

static char *letters(Arena *a, usize count) {
    char *text = arena_alloc_n(a, char, count + 1);
    memset(text, 'n', count);
    text[count] = 0;
    return text;
}

TEST(serial_list_skips_what_has_no_room_for_its_name_or_path) {
    Arena *a = arena_new(0);
    char dir[64];
    temp_dir(dir, sizeof dir);
    SerialPort ports[4];
    // The longest name there is room for, and one letter more.
    CHECK(os_write_file(join(a, dir, letters(a, sizeof ports[0].name - 1)), S("")));
    CHECK(os_write_file(join(a, dir, letters(a, sizeof ports[0].name)), S("")));
    CHECK_EQ(serial_list(dir, ports, 4), 1);
    CHECK_EQ(strlen(ports[0].name), sizeof ports[0].name - 1);
    // A folder so deep that a name of one letter is the last path to fit.
    usize rest = sizeof ports[0].path - 3 - strlen(dir) - 2;
    char *outer = join(a, dir, letters(a, rest / 2));
    char *inner = join(a, outer, letters(a, rest - rest / 2));
    CHECK(os_make_dir(outer) && os_make_dir(inner));
    CHECK_EQ(strlen(inner), sizeof ports[0].path - 3);
    CHECK(os_write_file(join(a, inner, "a"), S("")));
    CHECK(os_write_file(join(a, inner, "ab"), S("")));
    CHECK_EQ(serial_list(inner, ports, 4), 1);
    CHECK_STR(str_from_cstr(ports[0].name), S("a"));
    CHECK_EQ(strlen(ports[0].path), sizeof ports[0].path - 1);
    remove_tree(dir);
    arena_free(a);
}

// Whether the other end of the board's line was let go of.
static bool hung_up(int master) {
    for (int i = 0; i < 3000; i++) {
        char byte;
        ssize_t n = read(master, &byte, 1);
        // Read as an end on macOS, and as an error on Linux.
        if (n == 0 || (n < 0 && errno == EIO)) return true;
        os_sleep_ms(1);
    }
    return false;
}

TEST(serial_open_sets_the_line_to_raw_8n1_and_close_lets_go_of_it) {
    char slave[128];
    int master = board_open(slave, sizeof slave);
    // A line left as something else had it: seven bits, parity, two stop bits, flow control.
    // It is set through the port's own side, held open so that the line keeps it.
    int other = open(slave, O_RDWR | O_NOCTTY | O_NONBLOCK);
    CHECK(other >= 0);
    struct termios t;
    CHECK(tcgetattr(other, &t) == 0);
    t.c_cflag = (t.c_cflag & ~(tcflag_t)CSIZE) | CS7 | PARENB | CSTOPB;
    t.c_iflag |= IXON | IXOFF | IXANY;
    t.c_lflag |= ICANON | ECHO;
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 5;
    CHECK(tcsetattr(other, TCSANOW, &t) == 0);
    Serial *s = serial_open(slave, 9600, NULL, NULL);
    CHECK(s != NULL);
    close(other);
    CHECK(tcgetattr(master, &t) == 0);
    CHECK(cfgetospeed(&t) == B9600 && cfgetispeed(&t) == B9600);
    CHECK_EQ(t.c_cflag & CSIZE, CS8);
    CHECK(!(t.c_cflag & (PARENB | CSTOPB)));
    CHECK((t.c_cflag & (CREAD | CLOCAL)) == (CREAD | CLOCAL));
    CHECK(!(t.c_iflag & (IXON | IXOFF | IXANY)));
    CHECK(!(t.c_lflag & (ICANON | ECHO)));
    CHECK_EQ(t.c_cc[VMIN], 1);
    CHECK_EQ(t.c_cc[VTIME], 0);
    serial_close(s);
    CHECK(hung_up(master));
    close(master);
    // A touch holds the port no longer than it takes.
    master = board_open(slave, sizeof slave);
    CHECK(serial_touch(slave, 1200));
    CHECK(hung_up(master));
    close(master);
}
