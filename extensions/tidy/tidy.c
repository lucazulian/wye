// Tidy: an extension that uses every part of the API. An event (trailing spaces removed
// before a save), a prompt and a new file (New Note), a picker across files and the cursor
// (Go to TODO).
#include "../wye.h"

// Runs before every save: what it replaces is what gets written.
WYE_EVENT(strip_trailing) {
    wye_doc doc = wye_doc_event();
    uint32_t len;
    char *text = wye_doc_text(doc, &len);
    if (!text) return;
    uint32_t line_end = len;
    for (uint32_t i = len; i-- > 0;) {
        if (text[i] == '\n') {
            line_end = i;
            continue;
        }
        if (text[i] != ' ' && text[i] != '\t') {
            line_end = 0;
            continue;
        }
        if (line_end == i + 1) { // a blank just before the end of its line
            uint32_t start = i;
            while (start > 0 && (text[start - 1] == ' ' || text[start - 1] == '\t')) start--;
            wye_doc_replace(doc, start, line_end, "", 0);
            i = start;
            line_end = 0;
        }
    }
}

// Asks for a title, creates notes/<title>.md with a heading, shows it with the cursor
// after the heading.
WYE_COMMAND(new_note) {
    char title[128], folder[128], path[300];
    int32_t n = wye_prompt_text("Note title", "", title, sizeof title);
    if (n == WYE_CANCELLED || n == 0) return;
    wye_setting_text("notes_folder", folder, sizeof folder);
    uint32_t path_len = wye_join(path, sizeof path, folder, "/", title, ".md");
    wye_doc doc = wye_doc_create(path, path_len);
    if (!doc) {
        wye_say("That note already exists");
        return;
    }
    char head[160];
    uint32_t head_len = wye_join(head, sizeof head, "# ", title, "\n\n", "");
    wye_doc_replace(doc, 0, 0, head, head_len);
    wye_range end = {0, 0}; // mapped through the edit: after the inserted heading
    wye_doc_select(doc, &end, 1);
    wye_doc_save(doc);
    wye_doc_show(doc);
}

// Lists every TODO of the project's C files in a picker and jumps to the chosen one.
WYE_COMMAND(go_to_todo) {
    char *files = wye_alloc(65536), *items = wye_alloc(65536);
    struct {
        wye_doc doc;
        uint32_t at;
    } found[256];
    uint32_t count = 0, items_len = 0;
    uint32_t files_len = wye_files("**/*.c", 6, files, 65536);
    if (files_len > 65536) files_len = 65536;
    for (uint32_t a = 0, b; a < files_len && count < 256; a = b + 1) {
        for (b = a; b < files_len && files[b] != '\n'; b++) {}
        wye_doc doc = wye_doc_open(files + a, b - a);
        uint32_t len;
        char *text = wye_doc_text(doc, &len);
        for (uint32_t i = 0; text && i + 4 <= len && count < 256; i++) {
            if (text[i] != 'T' || text[i + 1] != 'O' || text[i + 2] != 'D' || text[i + 3] != 'O')
                continue;
            uint32_t wrote = wye_line_item(items + items_len, 65536 - items_len, files + a, b - a,
                                           text, len, i); // "path: the line", then '\n'
            if (!wrote) break;
            items_len += wrote;
            found[count].doc = doc;
            found[count++].at = i;
        }
    }
    if (!count) {
        wye_say("No TODO");
        return;
    }
    int32_t chosen = wye_pick("Go to TODO", 10, items, items_len - 1);
    if (chosen < 0) return;
    wye_range at = {found[chosen].at, found[chosen].at + 4};
    wye_doc_select(found[chosen].doc, &at, 1);
    wye_doc_show(found[chosen].doc);
}
