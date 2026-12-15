// debug/gdb_adapter: a debug adapter that drives gdb through its machine interface, for
// programs that run somewhere gdb reaches through a gdb server: a microcontroller behind a
// debug probe (OpenOCD, pyOCD, J-Link, ST-LINK, a Black Magic Probe), or an emulator (QEMU).
// Headless.
//
// It speaks the Debug Adapter Protocol on two descriptors, as lldb-dap does on its standard
// input and output, so the client of debug/dap.c needs to know nothing of gdb. GDB/MI is
// spoken by every gdb, the ones of chip makers' toolchains included, which is why it is used
// rather than gdb's own DAP mode (newer, and absent from those).
//
// The launch request (see documentation/embedded.md) names the gdb to run, the program (an
// ELF file with its symbols), the target to connect to and, optionally, the gdb server to
// start first. The adapter starts the server, connects, writes the program to the target
// when asked, and then serves breakpoints, steps, the stack and three scopes of variables:
// the frame's own, the processor's registers, and the peripherals' registers when a
// CMSIS-SVD file says what they are.
//
// gdb, the server and what the target prints are untrusted: lists are bounded and a stream
// that makes no sense ends the session, not the adapter's caller.
#ifndef WYE_GDB_ADAPTER_H
#define WYE_GDB_ADAPTER_H

// Serves one debug session on the two descriptors, until the client disconnects or gdb
// ends. Returns the process's exit status: 0, or 1 when the stream broke.
int gdb_adapter_run(int in_fd, int out_fd);

#endif
