// What pip prints as its list of packages, on arbitrary bytes: both lists, and what a person
// types to install. Every package kept has a name and a version made of what those are made
// of, and the commands built from them hold nothing a shell would read.
#include "base/arena.h"
#include "workspace/python_packages.h"

#include <string.h>

static void check_word(Str s, usize max) {
    ASSERT(s.len > 0 && s.len <= max);
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        ASSERT((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c && strchr("._-+!", c)));
    }
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str text = {(const char *)data, size};
    Str installed, outdated;
    pip_list_split(text, &installed, &outdated);
    ASSERT(installed.len <= size && outdated.len <= size);

    PipPackages list = {0};
    bool ok = pip_list_parse(installed, a, &list);
    ASSERT(ok || list.len == 0);
    ASSERT(list.len <= PIP_MAX_PACKAGES);
    // The same text as the list of newer versions, and the second half as it is meant.
    pip_list_outdated(text, a, &list);
    pip_list_outdated(outdated, a, &list);
    pip_list_sort(&list);
    u32 newer = 0;
    for (usize i = 0; i < list.len; i++) {
        const PipPackage *p = &list.items[i];
        check_word(p->name, PIP_NAME_MAX);
        check_word(p->version, PIP_VERSION_MAX);
        ASSERT(pip_name_ok(p->name));
        if (p->latest.len) {
            check_word(p->latest, PIP_VERSION_MAX);
            ASSERT(!str_eq(p->latest, p->version));
            newer++;
        }
        ASSERT(python_cmd_upgrade(a, "/usr/bin/python3", i % 2, p->name).len > 0);
        ASSERT(python_cmd_uninstall(a, "/usr/bin/python3", i % 2, p->name).len > 0);
    }
    ASSERT(pip_outdated_count(&list) == newer);
    array_free(&list);

    // Typed text: accepted only when no character of it means something to a shell.
    Str cmd = python_cmd_install(a, "/usr/bin/python3", size % 2, text);
    if (pip_requirement_ok(text)) {
        ASSERT(cmd.len > 0);
        // Blanks at the ends are dropped before the command is written; what is left has no
        // NUL byte (which strchr would find) and nothing a shell reads.
        Str kept = str_trim(text);
        for (usize i = 0; i < kept.len; i++)
            ASSERT(kept.ptr[i] && !strchr("$`;&|\"\\\n(){}#/", kept.ptr[i]));
    } else {
        ASSERT(cmd.len == 0);
    }
    arena_free(a);
    return 0;
}
