# Writing an extension, step by step

This page writes a small extension from an empty folder to a registry: a command that asks for a
title and inserts a heading, a handler that makes Markdown files end with a newline when they
are saved, a setting, tests, and a signed registry that serves it. Every command and every
output below was run as it is written. The reference for all of it is
[extensions.md](extensions.md).

You need Wye built (`make` gives `build/debug/wye` and `build/debug/wye-ext`; the examples call
them `wye` and `wye-ext`) and a clang with the `wasm32` target and `wasm-ld`. Apple's clang has
neither; `brew install llvm lld` brings both. On Linux the distribution's `clang` and `lld` do.

## 1. A folder to start from

```sh
$ wye-ext new heading
made heading: extension.json, wye.h, heading.c, build.sh
next: sh heading/build.sh, then wye-ext check heading
```

| File | What it is |
| --- | --- |
| `extension.json` | The manifest: what the extension is called and what it brings |
| `wye.h` | The functions Wye offers to the module, with a comment on each |
| `heading.c` | The module's source, with one command to replace |
| `build.sh` | Compiles `heading.c` into `heading.wasm` |

Build it and check it:

```sh
$ sh heading/build.sh
$ wye-ext check heading
ok: heading 0.1.0, api 2, 1 command
```

`wye-ext check` checks what installing checks: the manifest, the module, that every function
the manifest names is exported. When something is wrong it says what, and exits with 1.

## 2. A command that asks

Replace `heading.c` with:

```c
#include "wye.h"

// Asks for a title and puts "# title" on a line of its own where the cursor is.
WYE_COMMAND(insert_heading) {
    wye_doc doc = wye_doc_active();
    if (!doc) return;
    char title[200], marks[16], line[240];
    int32_t n = wye_prompt_text("Heading", "", title, sizeof title);
    if (n == WYE_CANCELLED || n == 0) return;
    wye_setting_text("marks", marks, sizeof marks);
    uint32_t len = wye_join(line, sizeof line, marks, " ", title, "\n");
    uint32_t at = wye_doc_selection_start(doc, 0);
    wye_doc_replace(doc, at, at, line, len);
    // The cursor goes after what was inserted: an end follows its replacement.
    wye_range after = {at, at};
    wye_doc_select(doc, &after, 1);
}
```

What happens when it runs:

- `wye_doc_active()` is the file in front. The run sees its text as it was when the run began.
- `wye_prompt_text` opens a field and **waits**: the function returns when the person has
  answered. The editor is usable meanwhile. `WYE_CANCELLED` means they closed it.
- `wye_setting_text` reads a setting the manifest declares (step 4).
- `wye_doc_replace` and `wye_doc_select` change nothing yet: what a run asks for is applied
  together when the function returns, as one undo step. Offsets are those of the original
  text; a selection follows the run's own replacements.

And the manifest, `extension.json`:

```jsonc
{
    "id": "heading",
    "name": "Heading",
    "version": "0.1.0",
    "api": 2,
    "description": "Inserts a heading, and ends Markdown files with a newline.",
    "module": "heading.wasm",
    "commands": [
        { "id": "insert-heading", "title": "Insert Heading…", "keys": "ctrl-alt-h", "menu": "Edit" }
    ],
    "settings": {
        "marks": { "type": "string", "default": "#", "description": "What a heading starts with." }
    }
}
```

The command `insert-heading` runs the function `insert_heading`: the id with `_` for `-`.
`"api": 2` gives the module every function of `wye.h`.

## 3. Running it without the editor

`wye-ext run` runs a function on files and prints what it would do. Nothing is written.

```sh
$ mkdir try
$ printf 'Notes\nfirst line' > try/notes.md
$ printf 'Plans\n' > try/answers.txt
$ sh build.sh
$ wye-ext run . insert-heading --project try --file try/notes.md --answers try/answers.txt
prompt: Heading -> Plans
file notes.md:
# Plans
Notes
first line
selection notes.md: 8-8
```

`--answers` is a file with one answer a line for what the function asks. `--setting` gives a
setting another value than its default:

```sh
$ wye-ext run . insert-heading --project try --file try/notes.md --answers try/answers.txt \
    --setting marks=##
prompt: Heading -> Plans
file notes.md:
## Plans
Notes
first line
selection notes.md: 9-9
```

Saved in a file, that output is a test: `wye-ext run … | diff - expected.txt`. The extension
`extensions/tidy/` of Wye's source has a `test.sh` made of such lines.

## 4. In the editor, loaded again as you work

In Wye, choose **Wye > Extensions > Install Extension for Development…** and the `heading`
folder. The folder is loaded where it is: the Extensions panel lists "heading 0.1.0
(development)", **Edit > Insert Heading…** is there, and so is Ctrl+Alt+H.

Change `heading.c`, run `sh build.sh`, and the status bar says "loaded heading again" within
half a second. There is nothing to install again.

The setting has a row in the Settings tab (**Wye > Settings > Settings Editor…**, group
Extensions, or search `marks`). Or in `settings.json`:

```jsonc
{ "extensions": { "heading": { "marks": "##" } } }
```

## 5. A handler: before a file is saved

Add to `heading.c`:

```c
// Before a Markdown file is saved: it ends with one newline.
WYE_EVENT(end_with_newline) {
    wye_doc doc = wye_doc_event();
    uint32_t len;
    char *text = wye_doc_text(doc, &len);
    if (!text || len == 0 || text[len - 1] == '\n') return;
    wye_doc_replace(doc, len, len, "\n", 1);
}
```

and to the manifest:

```jsonc
    "events": [
        { "on": "will-save", "function": "end_with_newline", "paths": ["**/*.md"] }
    ],
```

`will-save` holds the save: the file is written with what the handler changed. `paths` keeps
the handler to Markdown files. Try it:

```sh
$ sh build.sh
$ wye-ext check .
ok: heading 0.1.0, api 2, 1 command, 1 event, 1 setting
$ wye-ext run . end_with_newline --project try --file try/notes.md --event will-save
file notes.md:
Notes
first line

```

In the editor, save a Markdown file that ends without a newline: it is saved with one. A
handler has 1.5 seconds (`extension_save_timeout_ms`); a slower one is skipped, with a message,
and the file is saved as it is. The other events are `project-open`, `open`, `change`, `save`
and `close`: see [Events](extensions.md#6-events) for when each runs and what its handler may
not do.

## 6. Asking for more: permissions

A module reads and edits the project's documents and nothing else. To run a program, reach a
host or run one of Wye's actions, the manifest says which:

```jsonc
    "permissions": {
        "exec": ["pandoc"],
        "actions": ["save"]
    }
```

Then `wye_exec` may run `pandoc` and `wye_action` may run `save`, and nothing else. The person
is asked when the extension is installed, with the names: "heading" asks to run pandoc; run the
action save. Install it? What is not listed returns `WYE_DENIED`. Programs run confined to the
project, and only in a folder the person trusted. See
[Permissions](extensions.md#7-permissions).

`wye-ext run` denies programs and requests: a test does not leave the machine.

## 7. A registry of your own

Pack the extension. The archive is what a registry serves, and what is printed is its entry in
the index:

```sh
$ mkdir ../registry
$ wye-ext pack . --out ../registry
wrote ../registry/heading-0.1.0.tar.gz
{
    "id": "heading",
    "name": "Heading",
    "version": "0.1.0",
    "description": "Inserts a heading, and ends Markdown files with a newline.",
    "api": 2,
    "archive": "heading-0.1.0.tar.gz",
    "sha256": "8cbcef0eb55f44bab2f76a25aee38249237b45ecb6cc1e805f44d7212a07690a",
    "native": false,
    "permissions": {
        "exec": [],
        "net": [],
        "actions": []
    }
}
```

The archive holds every file of the folder, `try/` included, which is why the registry is made
beside the folder and not in it. Its digest is that of the file just written: the archive holds
the time it was made, so packing again gives another digest, and the index must name the one
of the archive you serve.

Put the entry in `../registry/index.json`:

```jsonc
{
    "version": 2,
    "serial": 1,
    "extensions": [
        { "id": "heading", "name": "Heading", "version": "0.1.0", … }
    ]
}
```

`serial` grows with every index you publish: Wye refuses an index older than one it has read.

**Sign it.** Make a seed once, 32 random bytes as 64 hexadecimal digits
(`openssl rand -hex 32`), and keep it where secrets are kept: not in the registry's folder, not
in a script. `wye-ext` reads it from the environment variable `WYE_EXT_KEY`. With the 1Password
CLI, a file `.env.tpl` holds a reference, not the seed:

```sh
WYE_EXT_KEY=op://Company/Wye Registry/signing-seed
```

and the seed reaches the one command that needs it:

```sh
$ op run --env-file=.env.tpl -- wye-ext sign ../registry/index.json
wrote ../registry/index.json.sig (serial 1), for the key:
d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a
$ wye-ext verify ../registry/index.json \
    d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a
../registry/index.json is what the key signed
```

The key printed is public: it is what people who use the registry put in their settings.
(The one shown here is a published test key; yours differs.) Sign again every time the index
changes, with a higher `serial`.

**Serve it.** Put `index.json`, `index.json.sig` and the archives on a web server, over https,
or leave them in a folder. Who uses the registry writes in `settings.json`:

```jsonc
{
    "extension_registry": "https://extensions.example.com/wye/index.json",
    "extension_registry_key": "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"
}
```

**Wye > Extensions > Browse Registry…** then lists Heading; choosing it shows what it may do,
and Install downloads it, checks its digest against the signed index and installs it.

**A new version.** Raise `version` in the manifest, pack again, add the new entry to the index
(or list both under `"versions"`, see [the index](extensions.md#installing-from-a-registry)),
raise `serial`, sign. With `"extension_updates": "notify"`, the default, people are told within
a day; with `"install"` it is installed for them unless it asks for a permission the version
they have does not. To take a version back, list it under `"revoked"` with a reason: where it
is installed, it is turned off.

## Limits

- The page was checked with Homebrew's clang 22 and wasm-ld 22 on macOS. The commands of
  steps 1 to 3, 5 and 7 were run as written; the steps in the editor (4, and saving in 5)
  are what the application tests of `tests/app/extensions/` check, with other extensions.
- The `op run` line was not run: the signature shown was made with the seed in the environment.
- No public registry exists yet: step 7 is a registry you host.
