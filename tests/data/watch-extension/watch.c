// Watch: event handlers the application tests drive (tests/app/extensions). Each writes the
// event and the document's path to the Output tab. Built into watch.wasm by build.sh, kept
// beside the source.
#include "../../../extensions/wye.h"

static void saw(const char *event) {
    char path[200], line[260];
    uint32_t n = wye_doc_path(wye_doc_event(), path, sizeof path - 1);
    path[n < sizeof path ? n : sizeof path - 1] = 0;
    wye_join(line, sizeof line, event, n ? " " : "", path, "\n");
    wye_print(line);
}

static int ends_with(wye_doc doc, const char *name) {
    char path[200];
    uint32_t n = wye_doc_path(doc, path, sizeof path), len = wye_strlen(name);
    if (n > sizeof path || n < len) return 0;
    for (uint32_t i = 0; i < len; i++)
        if (path[n - len + i] != name[i]) return 0;
    return 1;
}

WYE_EVENT(on_project_open) {
    saw("project-open");
    // No edits from here: the call fails and the run goes on.
    wye_doc doc = wye_doc_active();
    if (doc && wye_doc_replace(doc, 0, 0, "x", 1)) wye_print("edited at project-open\n");
}

WYE_EVENT(on_open) {
    saw("open");
}

// In grow.txt it also adds a "!" at the end: an edit of its own, which must not run it again.
WYE_EVENT(on_change) {
    saw("change");
    wye_doc doc = wye_doc_event();
    if (!ends_with(doc, "grow.txt")) return;
    uint32_t len = wye_doc_len(doc);
    wye_doc_replace(doc, len, len, "!", 1);
}

WYE_EVENT(on_trap) {
    __builtin_trap();
}

// Never returns: the save stops waiting for it.
WYE_EVENT(on_slow_save) {
    volatile uint32_t n = 0;
    for (;;) n++;
}

// Takes a moment, long enough for a test to type meanwhile, then makes every '-' a '+'.
WYE_EVENT(on_busy_save) {
    for (volatile uint32_t n = 0; n < 2000000; n++) {
    }
    wye_doc doc = wye_doc_event();
    uint32_t len;
    char *text = wye_doc_text(doc, &len);
    for (uint32_t i = 0; text && i < len; i++)
        if (text[i] == '-') wye_doc_replace(doc, i, i + 1, "+", 1);
}

// Adds a line the file is then written with; it cannot ask, and cannot save.
WYE_EVENT(on_will_save) {
    saw("will-save");
    wye_doc doc = wye_doc_event();
    if (wye_confirm("Save?", 5) != WYE_CANCELLED) wye_print("asked in will-save\n");
    if (wye_doc_save(doc)) wye_print("saved in will-save\n");
    if (!ends_with(doc, "stamp.txt")) return;
    uint32_t len = wye_doc_len(doc);
    wye_doc_replace(doc, len, len, "stamped\n", 8);
}

WYE_EVENT(on_save) {
    saw("save");
    if (wye_doc_save(wye_doc_event())) wye_print("saved in save\n");
}

WYE_EVENT(on_close) {
    saw("close");
}
