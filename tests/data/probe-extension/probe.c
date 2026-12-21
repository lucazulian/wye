// Probe: commands the application tests drive (tests/app/extensions). Each shows one thing
// a run can do or must not do. Built into probe.wasm by build.sh, kept beside the source.
#include "../../../extensions/wye.h"

// Never returns: Wye stops it, and the window stays usable meanwhile.
WYE_COMMAND(spin) {
    volatile uint32_t n = 0;
    for (;;) n++;
}

// One question, and what was answered in the status bar.
WYE_COMMAND(ask) {
    int32_t answer = wye_confirm("Proceed?", 8);
    wye_say(answer == 1 ? "answered yes" : answer == 0 ? "answered no" : "closed");
}

// Reads the selection, waits for the person, then makes it upper case: the text may have
// changed while it waited.
WYE_COMMAND(upper_after_asking) {
    wye_doc doc = wye_doc_active();
    uint32_t len;
    char *text = wye_doc_text(doc, &len);
    if (!text) return;
    uint32_t start = wye_doc_selection_start(doc, 0), end = wye_doc_selection_end(doc, 0);
    if (wye_confirm("Upper case?", 11) != 1) return;
    for (uint32_t i = start; i < end; i++)
        if (text[i] >= 'a' && text[i] <= 'z') text[i] -= 32;
    wye_doc_replace(doc, start, end, text + start, end - start);
    wye_range range = {start, end};
    wye_doc_select(doc, &range, 1);
}

// How many times it ran in this project: kept from one run to the next.
WYE_COMMAND(count) {
    char n[4] = "0";
    wye_state_get("runs", 4, n, 1);
    n[0] = n[0] >= '0' && n[0] < '9' ? n[0] + 1 : '1';
    wye_state_set("runs", 4, n, 1);
    char line[16];
    wye_join(line, sizeof line, "run ", n, "", "");
    wye_say(line);
}

// Lines for the Output tab.
WYE_COMMAND(report) {
    wye_print("first line\n");
    wye_print("second line\n");
}

// A mark at the start of every open document.
WYE_COMMAND(mark_all) {
    for (uint32_t i = 0; i < wye_doc_count(); i++) wye_doc_replace(wye_doc_at(i), 0, 0, "> ", 2);
}

// Changes the document, keeps a state, then fails: none of it may be seen.
WYE_COMMAND(fail_late) {
    wye_doc_replace(wye_doc_active(), 0, 0, "never ", 6);
    wye_state_set("runs", 4, "9", 1);
    __builtin_trap();
}
