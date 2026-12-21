// Reach: commands that use what a manifest's permissions allow (tests/app/extensions). Built
// into reach.wasm by build.sh, kept beside the source.
#include "../../../extensions/wye.h"

static void status(const char *what, int32_t value) {
    char line[80];
    wye_join(line, sizeof line, what, " ",
             value == WYE_DENIED   ? "denied"
             : value == WYE_FAILED ? "failed"
             : value == 0          ? "0"
                                   : "other",
             "");
    wye_say(line);
}

// The selection through "tr a-z A-Z": a program the manifest lists, given its input.
WYE_COMMAND(shout) {
    wye_doc doc = wye_doc_active();
    uint32_t len, out_len = 0;
    char *text = wye_doc_text(doc, &len);
    if (!text) return;
    uint32_t start = wye_doc_selection_start(doc, 0), end = wye_doc_selection_end(doc, 0);
    char out[256];
    static const char args[] = "tr\na-z\nA-Z";
    int32_t code =
        wye_exec(args, sizeof args - 1, text + start, end - start, out, sizeof out, &out_len);
    status("tr", code);
    if (code == 0 && out_len <= sizeof out) wye_doc_replace(doc, start, end, out, out_len);
}

// A program the manifest does not list.
WYE_COMMAND(list) {
    uint32_t out_len = 0;
    char out[64];
    status("ls", wye_exec("ls", 2, "", 0, out, sizeof out, &out_len));
}

// A listed program that tries to write outside the project: the sandbox refuses it.
WYE_COMMAND(write_outside) {
    uint32_t out_len = 0;
    char out[256];
    static const char args[] = "touch\n/tmp/wye-reach-outside";
    int32_t code = wye_exec(args, sizeof args - 1, "", 0, out, sizeof out, &out_len);
    wye_say(code > 0 ? "touch refused" : code == 0 ? "touch wrote" : "touch not run");
}

WYE_COMMAND(select_everything) {
    wye_say(wye_action("select-all", 10) ? "will select" : "not allowed");
}

// "save" is not among the actions the manifest lists.
WYE_COMMAND(save_it) {
    wye_say(wye_action("save", 4) ? "will save" : "not allowed");
}

// A host the manifest does not list: no request is made.
WYE_COMMAND(fetch_elsewhere) {
    uint32_t out_len = 0;
    char out[64];
    static const char url[] = "https://elsewhere.example.invalid/x";
    status("fetch", wye_http("GET", 3, url, sizeof url - 1, "", 0, out, sizeof out, &out_len));
}

// The handler of an event runs no actions, listed or not.
WYE_EVENT(on_change) {
    wye_print(wye_action("select-all", 10) ? "action from a handler\n"
                                           : "no action from a handler\n");
}
