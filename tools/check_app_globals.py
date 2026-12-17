#!/usr/bin/env python3
"""Fails when src/app holds mutable state that is not a project's or a window's.

One process holds any number of windows on any number of projects (documentation/display.md).
What a file of src/app keeps between calls therefore belongs in App (a project), in AppWindow
(a window) or in Wye (the process): a `static` variable, at file level or in a function, is
shared by every window, and two of them then overwrite each other's.

This looks for such variables: definitions at file level and `static` locals that are not
`const`. The few that are meant to be one per process are in ALLOWED below, each with the
reason; anything else is reported with its line. Run by ctest (app_globals) and by hand:

    python3 tools/check_app_globals.py
"""
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "app")

# (file, name): why one per process is right.
ALLOWED = {
    ("main.c", "g_wye"): "the process itself: its windows, projects and thread pool",
    ("main.c", "g_between_frames"): "whether the event pump is inside a live resize: one pump",
    ("main.c", "g_exit_status"): "what main returns",
    ("main.c", "last"): "app_ui_font_path: the font file found for a family name, a cache",
    ("main.c", "path"): "app_ui_font_path: the same cache",
    ("main.c", "found"): "app_ui_font_path: the same cache",
    ("ui.c", "g_theme"): "the theme: one for every window, as the settings file is one",
    ("ui.c", "g_theme_spec"): "the theme as loaded: the same",
    ("ui.c", "g_look"): "the looks the settings give every window",
    ("assist.c", "g_rank_items"): "what qsort's comparator reads: set and used within one sort",
    ("lsp_more.c", "g_rename_serial"): "a number never given twice, whichever project asks",
    ("python.c", "g_serial"): "a number never given twice, whichever project asks",
    ("review.c", "g_serial"): "a number never given twice, whichever project asks",
    ("git.c", "reads"): "a number never given twice: which read of a file an answer is for",
    ("agent_context.c", "label"): "a string returned to the caller, read before the next call",
    ("agent.c", "why"): "a string returned to the caller, read before the next call",
    ("agent.c", "hint_buf"): "a string returned to the caller, read before the next call",
    ("containers.c", "title"): "a string returned to the caller, read before the next call",
    ("device.c", "dir"): "a string returned to the caller, read before the next call",
    ("icon.c", "table"): "the CRC table of PNG, computed once",
    ("status_bar.c", "spare"): "where an item past the last goes: written, never read",
    ("review_agent.c", "waiting"): "scratch of one call, too large for the stack",
}

DEF = re.compile(
    r"^(?:static\s+)?(?!typedef\b|extern\b|return\b|struct\s+\w+\s*;|enum\b|union\b|#)"
    r"[A-Za-z_][\w\s\*]*?[\s\*](\w+)\s*(?:\[[^\]]*\])*\s*(?:=.*|;)\s*$"
)
CLOSE = re.compile(r"^\}\s*(\w+)\s*(?:=.*)?;")
INLINE = re.compile(r"^(?:static\s+)?(?:struct|union)\b[^;(]*\{.*\}\s*(\w+)\s*(?:=.*)?;")
LOCAL = re.compile(r"^\s+static\s+(.*)$")
NAMES = re.compile(r"(\w+)\s*(?:\[[^\]]*\])*\s*(?:=[^,;]*)?[,;]")


def is_const(decl):
    """True for data nobody writes: a const object, or a const pointer to const."""
    if "const" not in decl:
        return False
    if "*" not in decl:
        return True
    # A pointer has to be const itself: `const char *const names[]`, not `const char *name`.
    return bool(re.search(r"\*\s*const\b", decl))


def scan(path):
    found = []
    name = os.path.basename(path)
    depth = 0
    opener = None  # the line that opened a block at file level
    with open(path, encoding="utf-8") as f:
        lines = f.read().split("\n")
    comment = False
    for number, line in enumerate(lines, 1):
        code = line
        if comment:
            if "*/" not in code:
                continue
            code = code.split("*/", 1)[1]
            comment = False
        code = re.sub(r"/\*.*?\*/", "", code)
        if "/*" in code:
            code = code.split("/*", 1)[0]
            comment = True
        bare = re.sub(r'"(?:\\.|[^"\\])*"', '""', code)
        bare = re.sub(r"'(?:\\.|[^'\\])*'", "''", bare)
        bare = bare.split("//", 1)[0]
        if depth == 0:
            m = CLOSE.match(bare)
            if m and opener and "(" not in opener and not is_const(opener) and \
                    not opener.startswith("typedef"):
                found.append((name, number, m.group(1)))
            elif INLINE.match(bare) and not is_const(bare.split("{", 1)[0]):
                found.append((name, number, INLINE.match(bare).group(1)))
            elif "(" not in bare.split("=", 1)[0]:
                # With or without a value, which may go on for lines.
                m = DEF.match(bare.rstrip())
                if m and not is_const(bare.split("=", 1)[0]):
                    found.append((name, number, m.group(1)))
            if bare.count("{") > bare.count("}"):
                opener = bare.strip()
        else:
            m = LOCAL.match(bare)
            if m and "(" not in m.group(1).split("=", 1)[0] and \
                    not is_const(m.group(1).split("=", 1)[0]):
                for local in NAMES.findall(m.group(1) if m.group(1).rstrip().endswith(";")
                                           else m.group(1) + ";"):
                    found.append((name, number, local))
        depth += bare.count("{") - bare.count("}")
        if depth == 0 and "}" in bare:
            opener = None
    return found


def main():
    bad = []
    seen = set()
    for entry in sorted(os.listdir(ROOT)):
        if not entry.endswith(".c"):
            continue
        for name, number, variable in scan(os.path.join(ROOT, entry)):
            seen.add((name, variable))
            if (name, variable) not in ALLOWED:
                bad.append("src/app/%s:%d: `%s` is kept for the whole process" %
                           (name, number, variable))
    stale = sorted(set(ALLOWED) - seen)
    for line in bad:
        print(line)
    for name, variable in stale:
        print("tools/check_app_globals.py: `%s` of %s is allowed and is not there any more" %
              (variable, name))
    if bad:
        print("\nState that outlives a call belongs to a project (App), a window (AppWindow) or\n"
              "the process (Wye): see src/app/app.h. If one per process is what is meant, add it\n"
              "to ALLOWED in tools/check_app_globals.py with the reason.")
    if bad or stale:
        return 1
    print("src/app: no mutable state outside App, AppWindow and Wye (%d allowed)" % len(ALLOWED))
    return 0


if __name__ == "__main__":
    sys.exit(main())
