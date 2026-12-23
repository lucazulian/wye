// ext/tool: what wye-ext does, the program an extension's author and a registry's checks use
// without the editor. Headless.
//
//   wye-ext new DIR                 a folder to start from: manifest, wye.h, a command, build.sh
//   wye-ext check DIR               what installing would check, with the reason when it fails
//   wye-ext run DIR NAME [options]  runs a command (by its id) or any function of the module
//   wye-ext pack DIR [--out DIR]    the archive of the folder and its entry for a registry
//   wye-ext key                     the public key of the seed in $WYE_EXT_KEY
//   wye-ext sign INDEX              INDEX.sig, the seed's signature of a registry's index
//   wye-ext verify INDEX KEY        whether INDEX.sig is that key's signature of INDEX
//
// `run` is how an extension is tested: --file F is the active document (several may be given,
// the first is active), --project DIR is where its paths, wye_doc_open and wye_files look
// (default: the current folder), --answers A is a file with one answer a line for what it asks
// the person, --event KIND runs the function as the handler of that event, --setting KEY=VALUE
// gives a setting. What it said and what it would change is printed; nothing is written.
// Programs and requests are denied: a test does not leave the machine.
#ifndef WYE_EXT_TOOL_H
#define WYE_EXT_TOOL_H

#include "base/array.h"
#include "base/base.h"

// The variable `key` and `sign` read the secret seed from: 64 hexadecimal digits.
#define EXT_TOOL_KEY_ENV "WYE_EXT_KEY"

// Runs one invocation; argv[0] is the program's name. What it prints goes to `out`, errors
// and the usage to `err`. Returns the exit status: 0, 1 when the extension or the run failed,
// 2 for arguments it does not understand.
int ext_tool(int argc, char **argv, ByteBuf *out, ByteBuf *err);

#endif
