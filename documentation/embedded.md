# Boards and microcontrollers

Wye can put a program on a microcontroller board and look at what it does. There are two ways
to reach a board, and Wye has both:

- **Over the board's own USB cable.** A serial monitor shows what the program prints. A task
  can write a UF2 firmware file to the board without a button being pressed, and open the
  monitor again when the board has restarted. This needs no extra hardware.
- **Through a debug probe**, with gdb. Wye starts the gdb server of the probe, writes the
  program, and gives you breakpoints, stepping, the call stack, variables, the processor's
  registers and the registers of the chip's peripherals. This works for any chip that gdb and
  a gdb server reach: OpenOCD, pyOCD, J-Link, ST-LINK, a Black Magic Probe, or QEMU.

![A board stopped at a breakpoint through gdb: the processor's registers and the fields of a peripheral's register in the panel](screenshots/embedded.png)

[An example for the Raspberry Pi Pico](#an-example-the-raspberry-pi-pico-over-usb) is at the
end of the first part, and its files are in
[examples/rp2040-blink](examples/rp2040-blink).

## Over USB

### The serial monitor

Run > Serial Monitor… (`serial-monitor`) opens a tab in the bottom panel that shows what a
board sends on its serial port. What you type there is sent to the board.

- With one board on USB and no other serial port, the monitor opens at once. It follows that
  board: when the board is unplugged or restarts, the tab says so and shows the board again
  when it is back, even if the system gives its port another name.
- With several ports, a list asks which one. The monitor then belongs to the port of that
  name, and waits for it when it is gone.

The tab is named "Serial" and the port, or "Serial (waiting)". Lines of the monitor itself
are dimmed and in brackets, such as `[cu.usbmodem1101 at 115200 baud]` or
`[cu.usbmodem1101 is gone: waiting for it]`. Everything else is the board's.

The tab is a terminal tab: find in the output, copy, scroll and clear work as in
[Terminal and tasks](terminal-and-tasks.md). Three things differ from a shell:

- Enter sends what `serial.enter` says: a carriage return by default.
- A line feed the board sends alone starts a new line at the left. Firmware often prints
  `\n` and nothing else.
- Clear clears the tab and sends nothing to the board.

Which ports are listed:

| System | Ports | Taken as "on USB" |
| --- | --- | --- |
| macOS | `/dev/cu.*`, except the Bluetooth and debug ports of the Mac itself | Names that contain `usb` |
| Linux | `/dev/ttyACM*`, `/dev/ttyUSB*`, `/dev/ttyAMA*`, `/dev/rfcomm*` | `ttyACM*` and `ttyUSB*` |

The port is opened with 8 data bits, no parity, one stop bit and no flow control. On Linux
your user must be allowed to open it (usually by being in the `dialout` or `uucp` group).

### Flashing a UF2 file

UF2 is the firmware format of bootloaders that show the board as a USB drive: the Raspberry Pi
Pico (RP2040, RP2350), and many boards with SAMD, nRF52, ESP32-S2/S3 and STM32 chips.

Run > Flash Firmware… (`device-flash`) asks for a UF2 file, as a path in the project, and
writes it to the board. A task does the same after its command (see below). The steps:

1. The file is checked: every block must be a UF2 block, numbered in order. A file that is
   not UF2 is refused, with the reason, before anything is done to the board.
2. If a bootloader drive is already there, it is used. Otherwise the board is sent to its
   bootloader: Wye opens its serial port at 1200 baud and closes it. Programs built with the
   Pico SDK's USB stdio, Arduino cores and Adafruit's bootloaders restart into the bootloader
   when that happens. Open serial monitors let go of the port first.
3. Wye waits up to 20 seconds for the drive, then copies the file to it. The board writes
   it to flash and restarts.
4. Serial monitors connect again.

Each step has a line in the status bar and in a tab named "Flash" (or the task's tab), which
ends with, for example, `flashed blink.uf2 to RPI-RP2: 66 KB, for RP2040`. Run > Stop Flashing
(`device-flash-stop`) gives up.

A bootloader drive is a mounted volume with an `INFO_UF2.TXT` file. Wye looks in `/Volumes`
on macOS, and in `/run/media/$USER`, `/media/$USER`, `/media` and `/mnt` on Linux. On Linux
the drive must be mounted: a desktop does that by itself, a bare system does not.

When the board does not go to its bootloader by itself (a new board, a program that does not
use USB, a program that hangs), the status says so: hold the BOOTSEL (or reset) button while
plugging the board in, and run the flash again.

### Tasks that flash and monitor

A task in `tasks.json` (see [Terminal and tasks](terminal-and-tasks.md)) can name a UF2 file
and a monitor. They follow the command when it ends with 0. A task needs at least one of
`command`, `flash` and `monitor`.

```jsonc
[
    {
        "label": "deploy",
        // The build. Optional: without it the flash starts at once.
        "command": "cmake --build build",

        // The UF2 file to write when the command succeeded. A relative path starts at the
        // project folder, also when the task has a "cwd". Default: none.
        "flash": "build/blink.uf2",

        // Then open the serial monitor. Default: false.
        "monitor": true,
    },
    {
        "label": "deploy to the second board",
        "command": "cmake --build build",
        // The long forms, for when several boards are plugged in.
        "flash": {
            "file": "build/blink.uf2",
            // Which serial port is the board's: its path, its name, or a part of the name
            // that only one port has. Default: "", the only port on USB.
            "port": "usbmodem1101",
            // Which bootloader drive: its name or the Board-ID of its INFO_UF2.TXT.
            // Default: "", the only bootloader drive.
            "volume": "RPI-RP2",
        },
        "monitor": {
            // Default: the port of "flash".
            "port": "usbmodem1101",
            // Bits per second. Default: 0, the "serial.baud" setting.
            "baud": 115200,
        },
    },
    // A task can be the monitor alone.
    { "label": "monitor", "monitor": true },
]
```

The list of tasks shows what follows the command, as `+ flash build/blink.uf2 + monitor`.
What the flash does is written in the task's tab, under the build's output. When the command
fails, nothing is flashed.

### An example: the Raspberry Pi Pico over USB

The folder [examples/rp2040-blink](examples/rp2040-blink) is a complete project: a program
that blinks the LED and counts the blinks on the USB serial port, and the task that deploys
it. You need CMake, `git` and `arm-none-eabi-gcc`, and the
[Pico SDK](https://github.com/raspberrypi/pico-sdk): the one `PICO_SDK_PATH` names, or the one
the task `sdk` fetches into the project's `sdk` folder, once.

`blink.c`:

```c
#include <stdio.h>

#include "pico/stdlib.h"

int main(void) {
    // Standard output over USB. This also makes the board answer the request to restart
    // into its bootloader, which is how it is flashed again without touching BOOTSEL.
    stdio_init_all();
    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
    for (unsigned count = 0;; count++) {
        gpio_put(PICO_DEFAULT_LED_PIN, count & 1);
        printf("blink %u\n", count);
        sleep_ms(500);
    }
}
```

`CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.13)

include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(blink C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_executable(blink blink.c)
target_link_libraries(blink pico_stdlib)

# printf goes to the USB serial port, not to the UART pins.
pico_enable_stdio_usb(blink 1)
pico_enable_stdio_uart(blink 0)

# blink.uf2, the file the board's bootloader takes, beside blink.elf.
pico_add_extra_outputs(blink)
```

`.wye/tasks.json`:

```jsonc
[
    {
        // Once: the SDK, in ./sdk. Not needed when PICO_SDK_PATH names one.
        "label": "sdk",
        "command": "test -d sdk || (git clone --depth 1 --branch 2.3.1 https://github.com/raspberrypi/pico-sdk sdk && git -C sdk submodule update --init --depth 1 lib/tinyusb)",
    },
    {
        "label": "deploy",
        "command": "test -f \"$PICO_SDK_PATH/pico_sdk_init.cmake\" || export PICO_SDK_PATH=\"$PWD/sdk\"; command -v arm-none-eabi-gcc >/dev/null || PATH=\"$PATH:$(ls -d /Applications/ArmGNUToolchain/*/arm-none-eabi/bin 2>/dev/null | tail -1)\"; cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug && cmake --build build",
        "flash": "build/blink.uf2",
        "monitor": true,
    },
    { "label": "monitor", "monitor": true },
]
```

The command of `deploy` first settles where the tools are: the SDK is the one `PICO_SDK_PATH`
names when there is one there, else `./sdk`; the compiler is the one on the `PATH`, else the
one Arm's installer for macOS puts under `/Applications/ArmGNUToolchain`. Then it builds.

To deploy:

1. Open the folder in Wye. The first time only, hold BOOTSEL while plugging the Pico in: a
   new board has no program that could restart it.
2. Without a Pico SDK of your own, press Alt+Shift+T (Run > Spawn Task…) and choose `sdk`,
   once. It needs the network.
3. Press Alt+Shift+T and choose `deploy`.
4. The tab shows the build, then the flash, and then, in a "Serial" tab, `blink 0`,
   `blink 1`, and so on.
5. Change the program and press Alt+Cmd+R (Run > Run Last Task Again). The board is running
   now, so Wye restarts it into its bootloader by itself: no button.

## Through a debug probe

### What you need

- A gdb that knows the chip. For ARM microcontrollers that is `arm-none-eabi-gdb` (from the
  Arm GNU Toolchain) or `gdb-multiarch`.
- A gdb server for your probe, or an emulator that is one. Wye can start it for you.
- The program as an ELF file with its symbols (`blink.elf`, not the `.uf2` or `.bin`), built
  with `-g`.
- Optionally the chip's CMSIS-SVD file, to see its peripherals. Chip makers publish them;
  the Pico SDK has `src/rp2040/hardware_regs/RP2040.svd`.

### A configuration

Debug configurations are in `.wye/debug.json` (see [Debugger](debugger.md), which also has
the keys and the panel). The adapter is `"gdb-mi"`:

```jsonc
[
    {
        "label": "pico through the debug probe",
        "adapter": "gdb-mi",

        // The gdb to run: a name looked up in PATH, or a path (relative to "cwd").
        // Default: the first installed of arm-none-eabi-gdb, gdb-multiarch, gdb.
        "gdb": "arm-none-eabi-gdb",

        // The ELF file with the program and its symbols. Optional when only attaching.
        "program": "build/blink.elf",

        // The gdb server to start before connecting, and to end with the session: a line
        // for /bin/sh, or a list of words. What it prints goes to the debug console.
        // Default: none (the server is already running, or the target needs none).
        "server": "openocd -f interface/cmsis-dap.cfg -f target/rp2040.cfg -c 'adapter speed 5000'",

        // Required. Where gdb connects: "host:port" or a serial device, used as
        // "target extended-remote ...". With a space in it, it is what follows "target" at
        // gdb's prompt, as written: "remote localhost:1234".
        "target": "localhost:3333",

        // How long to keep trying to connect to a server that was just started, in
        // seconds, 1..120. Default: 10.
        "connectTimeout": 10,

        // gdb commands, as typed at its prompt, at three moments. Default: none.
        "initCommands": [],                          // before connecting
        "connectCommands": ["monitor reset halt"],   // once connected, before the program is written
        "launchCommands": ["monitor reset halt"],    // after that, before the program runs

        // Write the program to the target (gdb's "load") after connectCommands.
        // Default: false.
        "load": true,

        // Where the program first stops. Default: nowhere, it runs.
        //   "stopOnEntry": true          it stays where the commands above left it
        //   "runToEntryPoint": "main"    it runs to the start of that function
        "runToEntryPoint": "main",

        // Ask for hardware breakpoints always. gdb chooses them by itself where the server
        // says the memory is flash; set this when yours does not. Default: false.
        "hardwareBreakpoints": false,

        // The chip's CMSIS-SVD file (relative to "cwd"), for the Peripherals in the
        // variables. Default: none.
        "svd": "RP2040.svd",
    },
]
```

`program` and `cwd` are made absolute and `${workspaceFolder}` is replaced, as for every
adapter. A project's configuration is shown in the list before it runs, with the server's
command line, and runs only when you choose it there.

What happens on F5, in order: the server is started; gdb is started (with `-nx`, so no
`.gdbinit` is read) and given the program; `initCommands`; gdb connects, trying again while a
server that was just started is not listening yet; `connectCommands`; the program is written
when `load` is set, with a line in the console for each section; `launchCommands`; your
breakpoints are set; the program runs, or stops where you asked.

Stop Debugging detaches gdb from the target, which lets the program run on, then ends gdb and
the server.

### Configurations for other probes

These differ only in the server, the target and the reset commands. None of them was tried
with the hardware (see Limits): take the server's command line from its own documentation.

```jsonc
[
    {
        "label": "STM32 with ST-LINK, through OpenOCD",
        "adapter": "gdb-mi",
        "program": "build/app.elf",
        "server": "openocd -f interface/stlink.cfg -f target/stm32f4x.cfg",
        "target": "localhost:3333",
        "connectCommands": ["monitor reset halt"],
        "load": true,
        "launchCommands": ["monitor reset halt"],
        "runToEntryPoint": "main",
    },
    {
        "label": "J-Link",
        "adapter": "gdb-mi",
        "program": "build/app.elf",
        "server": ["JLinkGDBServer", "-device", "STM32F407VG", "-if", "SWD", "-port", "2331"],
        "target": "localhost:2331",
        "connectCommands": ["monitor reset"],
        "load": true,
        "launchCommands": ["monitor reset"],
        "runToEntryPoint": "main",
    },
    {
        "label": "pyOCD",
        "adapter": "gdb-mi",
        "program": "build/app.elf",
        "server": "pyocd gdbserver --target nrf52840",
        "target": "localhost:3333",
        "connectCommands": ["monitor reset halt"],
        "load": true,
        "runToEntryPoint": "main",
    },
    {
        // The probe is the gdb server: no "server", and the target is its serial port.
        "label": "Black Magic Probe",
        "adapter": "gdb-mi",
        "program": "build/app.elf",
        "target": "/dev/cu.usbmodemBMP1",
        "connectCommands": ["monitor swdp_scan", "attach 1"],
        "load": true,
        "runToEntryPoint": "main",
    },
    {
        // No board at all: QEMU started halted, with its gdb server on port 1234.
        "label": "QEMU",
        "adapter": "gdb-mi",
        "program": "build/app.elf",
        "server": "qemu-system-arm -M lm3s6965evb -nographic -kernel build/app.elf -S -gdb tcp::1234",
        "target": "localhost:1234",
        "runToEntryPoint": "main",
    },
]
```

### Registers and peripherals

When the program is stopped, the Variables of the debugger panel have three parts:

- **Locals**: the variables of the chosen frame. A structure, an array or what a pointer
  points to opens with Right.
- **Registers**: the processor's registers of the chosen frame, as gdb names them, in
  hexadecimal. Closed at first; open it with Right. Once opened it stays open across steps.
- **Peripherals**, when the configuration has an `svd` file: the chip's peripherals by name,
  each with its base address. Opening a peripheral reads its registers from the target and
  shows them by name; opening a register shows its bit fields, as `DIV [15:8] = 0x1`.

Peripheral registers are read only when you open the peripheral, and again at each stop
while it stays open. Registers that follow each other are read with one command. Two kinds
of register are never read, because reading them would change the hardware: those the SVD
file marks write-only (shown as `<write-only>`) and those it marks with a `readAction`
(`<not read: reading changes it>`). A register the target refuses to read is shown as
`<cannot be read>`.

### The console

In the debug console, a line is evaluated as an expression of the program, in the chosen
frame (`counter * 2`, `state.x`, `*ptr`, `$pc`). When it is not an expression, it is run as a
gdb command, and what gdb prints is the answer. So memory and disassembly, which have no
view of their own, are there:

| Line | What it shows |
| --- | --- |
| `x/16xw 0x20000000` | 16 words of memory |
| `x/8i $pc` | The next 8 instructions |
| `info registers` | The processor's registers |
| `monitor reset halt` | A command for the gdb server |
| `set var counter = 0` | Changes a variable |

A backtick first, or `-exec `, makes the line a command whatever it looks like:
`` `next ``. Watches are expressions only, and are never run as commands. A command that
sets the program going (`continue`, `monitor reset run`) is followed: the panel shows it
running, and the next stop.

### Where the adapter is

`gdb-mi` is Wye's own adapter: the program `wye-gdb`, which Wye looks for beside its own
executable. Where Wye is installed alone, the editor itself is the adapter, started as
`wye gdb-adapter`. Both speak the Debug Adapter Protocol on standard input and output, and
drive gdb through its machine interface (`gdb --interpreter=mi2`), which every gdb has, the
ones of chip makers' toolchains included.

This is not the `"gdb"` adapter, which is gdb's own Debug Adapter mode (`gdb
--interpreter=dap`): that one needs a recent gdb built with Python, starts no server, and
shows no peripherals.

## Actions

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `serial-monitor` | | Run > Serial Monitor… | Opens the serial monitor, asking which port when there are several |
| `device-flash` | | Run > Flash Firmware… | Asks for a UF2 file and writes it to the board |
| `device-flash-stop` | | Run > Stop Flashing | Gives up the flash under way |

Debugging uses the debugger's actions and keys: see [Debugger](debugger.md).

## Settings

```jsonc
{
    "serial": {
        // Bits per second of a monitor that names no speed. One of 300, 600, 1200, 2400,
        // 4800, 9600, 19200, 38400, 57600, 115200, 230400, and 460800, 500000, 921600,
        // 1000000, 1500000, 2000000, 3000000 where the system has them; another value is
        // ignored. A board whose serial port is USB itself ignores the speed.
        // Default: 115200.
        "baud": 115200,

        // What Enter sends in a monitor: "cr" (carriage return), "lf" (line feed) or
        // "crlf" (both). Default: "cr".
        "enter": "cr",
    },
}
```

A monitor takes these when it is opened. Debugging has no settings: everything is in
`debug.json`.

For tests and scripts, the environment variable `WYE_DEVICES_DIR` names a folder that stands
for the system's: every entry of its `dev` folder is taken as a serial port on USB, and
bootloader drives are looked for in its `volumes` folder.

## How it works

- A UF2 file and a drive's `INFO_UF2.TXT` are untrusted input: a file is read whole (up to
  256 MB) and every block checked before the board is touched.
- The flash runs on a thread of its own; the window never waits for a board.
- gdb, the gdb server and what the target prints are untrusted input to the adapter. Lists
  are capped: 200 frames, 1024 threads, 2000 members under one variable, 1024 breakpoints in
  a file. A line of gdb over 8 MB ends the session.
- gdb is asked to accept commands while the program runs (`mi-async`). A breakpoint set
  while the program runs stops it for a moment, unseen, and sets it going again. When gdb
  does not answer within a second, it is interrupted as Ctrl-C would.
- An SVD file is read up to 64 MB, 2048 peripherals, 4096 registers in a peripheral and 64
  fields in a register. Arrays of registers (`dim`) and clusters are written out;
  `derivedFrom` on a peripheral is followed.
- gdb and the server are ended when the session ends, also when the editor is closed or
  killed while debugging.

## Limits

- **Not tried on hardware.** The serial monitor and the flash were checked against a
  scripted board (`make smoke-device`: a pseudo-terminal and a folder), and debugging against
  a scripted gdb (`make smoke-gdb`). Beyond that, by hand: the example was built with the
  Pico SDK 2.3.1 and its `blink.uf2` read by the UF2 reader; the SVD reader was run on the
  SDK's `RP2040.svd` and `RP2350.svd`; and the adapter was driven with the real
  `arm-none-eabi-gdb` 13.2 on the example's `blink.elf`, against a small scripted gdb
  server (connecting, writing the program, running to `main`, breakpoints, the stack,
  variables, registers, peripherals, the console, a pause, a breakpoint set while running).
  No real board, probe, OpenOCD, J-Link, pyOCD, Black Magic Probe or QEMU has been used yet.
  The configurations for other probes above follow those tools' documentation and are
  untested.
- Flashing is UF2 only. Boards flashed by another program (`esptool`, `avrdude`, `dfu-util`,
  `picotool`, `STM32_Programmer_CLI`) are flashed by a task whose `command` runs that
  program; `monitor` still works for them.
- The 1200 baud restart works only for firmware that implements it. Wye cannot tell whether
  a board does; when the drive does not appear within 20 seconds it says what to do by hand.
- One flash at a time. No progress bar: the status says how much was written.
- The monitor is 8N1 without flow control. No DTR or RTS lines to set, no hex view, no
  timestamps, no logging to a file, no plotter.
- Serial ports are found by name, not by USB vendor and product: with several boards you
  name the port. Windows is not supported.
- Debugging is for targets behind a gdb server. A program on this machine is debugged with
  `lldb-dap` or `gdb` (see [Debugger](debugger.md)); `gdb-mi` does not start one.
- There are no views for memory or disassembly: use the console. A frame without a source
  file is listed and cannot be shown.
- Registers and peripheral registers are shown, not changed, from the panel (the console
  can: `set var`, `set {int}0x40000000 = 1`). Values of fields are numbers: the names an SVD
  file gives to values (`enumeratedValues`) are not shown.
- A register whose read changes the hardware is skipped only when the SVD file says so. Some
  files do not: opening such a peripheral (a UART's data register, for example) reads it.
- Of an SVD file, registers derived from another register and arrays of peripherals are not
  read. Peripherals are listed for the whole chip, with no search.
- No conditional breakpoints from the editor, no watchpoints, no RTOS thread view beyond the
  threads the gdb server reports, no SWO or RTT output, no multi-core sessions (one gdb, one
  target).
- `.gdbinit` files are not read; put what you need in `initCommands`
  (`"source .gdbinit"` works).
- Tests: the readers have example, property and fuzz tests (`fuzz_uf2`, `fuzz_gdbmi`,
  `fuzz_svd`). The adapter is tested as a process against the scripted gdb; it has no fuzz
  target of its own, since it is a process, not a function. The drawing of the monitor tab
  is covered only by `make smoke-device`.
