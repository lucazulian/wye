#include "ext/run.h"

#include "base/array.h"
#include "base/utf8.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Doc {
    u64 id;
    BufferSnapshot snap;
    bool has_snap, created, dirty;
    Str path, relative, language;
    const ExtRange *selections;
    u32 selection_count;
    // The text, made flat the first time it is read.
    Str text;
    bool flat, readable;
    const ExtRange *selected;
    u32 selected_count;
    bool save;
    u32 show;
    u32 edit_count;
} Doc;

typedef struct Edit {
    Replacement r;
    u32 doc, order;
} Edit;

typedef struct State {
    Str key, value;
    bool changed;
} State;

struct ExtRun {
    Arena *arena;
    const Extension *ext;
    Str function, title;
    WasmInstance *inst;
    WasmLimits limits;
    Array(Doc) docs; // a handle is an index + 1
    u32 given, active, event, refuses, opened, shown;
    Array(Edit) edits;
    u64 inserted;
    Array(ExtTelling) tellings;
    u32 told_bytes;
    Array(State) state;
    usize state_bytes;
    Str *settings; // one per setting of the manifest
    // What it waits for, and where the answer's text goes in its memory.
    bool asking, answered;
    ExtRequest request;
    u32 answer_to, answer_cap;
    ExtAnswer answer;
    u32 asks, waits, execs, requests;
    bool trusted;
    Array(Str) actions;
    u32 answer_len_to; // where the length of an answer's text goes; 0 for nowhere
    bool started, over;
    char error[240];
    ExtEffects effects;
    // A search provider's function: what it reads, and what it writes.
    Str search_input;
    u32 search_count;
    Array(char) search_path;
    bool search_path_long;
    Array(ExtSearchResult) search_results;
};

u32 ext_event_refuses(ExtEventKind kind) {
    switch (kind) {
    // An action is whatever the person could do by hand, a save or an edit among them: from
    // a handler it could bring the same event back, so no handler runs one.
    case EXT_ON_PROJECT_OPEN:
    case EXT_ON_CLOSE:
        return EXT_NO_EDITS | EXT_NO_SAVES | EXT_NO_ACTIONS;
    case EXT_ON_WILL_SAVE:
        return EXT_NO_ASKING | EXT_NO_SAVES | EXT_NO_ACTIONS;
    case EXT_ON_SAVE:
        return EXT_NO_SAVES | EXT_NO_ACTIONS;
    default:
        return EXT_NO_ACTIONS;
    }
}

// --- reading the module's memory -----------------------------------------------------

// Text the module passes: false when it is longer than `max` or not UTF-8. A
// pointer outside the memory is the module's bug, and a trap.
static bool guest_text(WasmInstance *inst, u64 ptr, u64 len, u32 max, Str *out, WasmTrap *trap) {
    *trap = WASM_OK;
    const u8 *bytes = wasm_memory(inst, (u32)ptr, (u32)len);
    if (!bytes) {
        *trap = WASM_TRAP_MEMORY;
        return false;
    }
    *out = (Str){(const char *)bytes, (u32)len};
    return (u32)len <= max && utf8_valid(*out);
}

// What fits in (pointer, capacity) is copied; the whole length is the answer.
static WasmTrap copy_out(WasmInstance *inst, Str s, u64 to, u64 cap, u64 *result) {
    u32 n = (u32)MIN((u64)s.len, (u64)(u32)cap);
    u8 *out = wasm_memory(inst, (u32)to, n);
    if (!out) return WASM_TRAP_HOST;
    if (n) memcpy(out, s.ptr, n);
    *result = (u32)s.len;
    return WASM_OK;
}

static bool one_line(Str s) {
    for (usize i = 0; i < s.len; i++)
        if ((u8)s.ptr[i] < 0x20 || s.ptr[i] == 0x7F) return false;
    return true;
}

// --- documents ------------------------------------------------------------------------

static Doc *doc_of(ExtRun *run, u64 handle) {
    u32 h = (u32)handle;
    if (!h || h > run->docs.len) return NULL;
    Doc *d = &run->docs.items[h - 1];
    if (!d->flat) {
        d->flat = true;
        d->text = d->has_snap ? rope_to_str(&d->snap.text, run->arena) : S("");
        d->readable = utf8_valid(d->text);
    }
    return d->readable ? d : NULL;
}

static u32 add_doc(ExtRun *run, const ExtDocInput *in) {
    Doc d = {.id = in->id, .snap = in->snap, .has_snap = true, .dirty = in->dirty};
    d.path = str_dup(run->arena, in->path);
    d.relative = str_dup(run->arena, in->relative);
    d.language = str_dup(run->arena, in->language);
    ExtRange *ranges = arena_alloc_n(run->arena, ExtRange, in->selection_count + 1);
    if (in->selection_count) memcpy(ranges, in->selections, in->selection_count * sizeof *ranges);
    d.selections = ranges;
    d.selection_count = in->selection_count;
    array_push(&run->docs, d);
    return (u32)run->docs.len;
}

static u32 find_relative(const ExtRun *run, Str relative) {
    for (usize i = 0; i < run->docs.len; i++)
        if (str_eq(run->docs.items[i].relative, relative)) return (u32)i + 1;
    return 0;
}

static bool on_boundary(Str text, u32 offset) {
    return offset == text.len || utf8_is_boundary((u8)text.ptr[offset]);
}

static bool range_ok(const Doc *d, u32 start, u32 end) {
    return start <= end && end <= d->text.len && on_boundary(d->text, start) &&
           on_boundary(d->text, end);
}

static WasmTrap host_doc_active(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    UNUSED(args);
    ExtRun *run = user;
    *result = doc_of(run, run->active) ? run->active : 0;
    return WASM_OK;
}

static WasmTrap host_doc_event(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    UNUSED(args);
    ExtRun *run = user;
    *result = doc_of(run, run->event) ? run->event : 0;
    return WASM_OK;
}

static WasmTrap host_doc_count(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    UNUSED(args);
    *result = ((ExtRun *)user)->given;
    return WASM_OK;
}

static WasmTrap host_doc_at(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    ExtRun *run = user;
    u32 index = (u32)args[0];
    *result = index < run->given && doc_of(run, index + 1) ? index + 1 : 0;
    return WASM_OK;
}

static WasmTrap host_doc_len(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    Doc *d = doc_of(user, args[0]);
    *result = d ? (u32)d->text.len : 0;
    return WASM_OK;
}

// (document, offset, pointer, length) -> bytes copied.
static WasmTrap host_doc_read(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    Doc *d = doc_of(user, args[0]);
    u32 offset = (u32)args[1], len = (u32)args[3];
    *result = 0;
    if (!d || offset >= d->text.len) return WASM_OK;
    len = MIN(len, (u32)d->text.len - offset);
    u8 *to = wasm_memory(inst, (u32)args[2], len);
    if (!to) return WASM_TRAP_HOST;
    memcpy(to, d->text.ptr + offset, len);
    *result = len;
    return WASM_OK;
}

static WasmTrap host_doc_path(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    Doc *d = doc_of(user, args[0]);
    Str path = !d ? S("") : d->relative.len ? d->relative : d->path;
    return copy_out(inst, path, args[1], args[2], result);
}

static WasmTrap host_doc_language(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    Doc *d = doc_of(user, args[0]);
    return copy_out(inst, d ? d->language : S(""), args[1], args[2], result);
}

static WasmTrap host_doc_dirty(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    Doc *d = doc_of(user, args[0]);
    *result = d && d->dirty;
    return WASM_OK;
}

static WasmTrap host_doc_selection_count(WasmInstance *inst, void *user, const u64 *args,
                                         u64 *result) {
    UNUSED(inst);
    Doc *d = doc_of(user, args[0]);
    *result = d ? d->selection_count : 0;
    return WASM_OK;
}

static WasmTrap selection_end(void *user, const u64 *args, u64 *result, bool end) {
    Doc *d = doc_of(user, args[0]);
    u32 index = (u32)args[1];
    *result = 0;
    if (d && index < d->selection_count)
        *result = end ? d->selections[index].end : d->selections[index].start;
    return WASM_OK;
}

static WasmTrap host_doc_selection_start(WasmInstance *inst, void *user, const u64 *args,
                                         u64 *result) {
    UNUSED(inst);
    return selection_end(user, args, result, false);
}

static WasmTrap host_doc_selection_end(WasmInstance *inst, void *user, const u64 *args,
                                       u64 *result) {
    UNUSED(inst);
    return selection_end(user, args, result, true);
}

// (document, start, end, pointer, length) -> 1 when the edit was taken.
static WasmTrap host_doc_replace(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    u32 start = (u32)args[1], end = (u32)args[2];
    Str text;
    WasmTrap trap;
    *result = 0;
    bool valid = guest_text(inst, args[3], args[4], UINT32_MAX, &text, &trap);
    if (trap) return trap;
    Doc *d = doc_of(run, args[0]);
    if (run->refuses & EXT_NO_EDITS) return WASM_OK;
    if (!valid || !d || !range_ok(d, start, end) || run->edits.len >= EXT_MAX_EDITS ||
        run->inserted + text.len > EXT_MAX_INSERTED)
        return WASM_OK;
    *result = 1;
    if (start == end && !text.len) return WASM_OK; // nothing to do
    run->inserted += text.len;
    Edit e = {{start, end, str_dup(run->arena, text)}, (u32)args[0] - 1, (u32)run->edits.len};
    array_push(&run->edits, e);
    d->edit_count++;
    return WASM_OK;
}

// (document, pointer to pairs of offsets, count) -> 1 when they were taken.
static WasmTrap host_doc_select(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    u32 count = (u32)args[2];
    *result = 0;
    if (!count || count > EXT_MAX_SELECTIONS) return WASM_OK;
    const u8 *bytes = wasm_memory(inst, (u32)args[1], count * 8);
    if (!bytes) return WASM_TRAP_MEMORY;
    Doc *d = doc_of(run, args[0]);
    if (!d) return WASM_OK;
    ExtRange *ranges = arena_alloc_n(run->arena, ExtRange, count);
    for (u32 i = 0; i < count; i++) {
        const u8 *b = bytes + (usize)i * 8;
        ranges[i].start = b[0] | (u32)b[1] << 8 | (u32)b[2] << 16 | (u32)b[3] << 24;
        ranges[i].end = b[4] | (u32)b[5] << 8 | (u32)b[6] << 16 | (u32)b[7] << 24;
        if (!range_ok(d, ranges[i].start, ranges[i].end)) return WASM_OK;
    }
    d->selected = ranges;
    d->selected_count = count;
    *result = 1;
    return WASM_OK;
}

static WasmTrap host_doc_show(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    ExtRun *run = user;
    Doc *d = doc_of(run, args[0]);
    if (d) d->show = ++run->shown;
    *result = d != NULL;
    return WASM_OK;
}

// A document saves when it has somewhere to be written: a path of its own.
static WasmTrap host_doc_save(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    ExtRun *run = user;
    Doc *d = doc_of(run, args[0]);
    *result = d && (d->path.len || d->relative.len) && !(run->refuses & EXT_NO_SAVES);
    if (*result) d->save = true;
    return WASM_OK;
}

// --- asking ---------------------------------------------------------------------------

// Parks the run until the caller has answered `kind`. The answer's text, when
// there is one, goes to (to, cap) of the module's memory.
static WasmTrap ask(ExtRun *run, ExtAsk kind, Str text, Str detail, u64 to, u64 cap) {
    // Each wait starts a stretch with its fuel whole: without an end to them a run could
    // go on for ever. Past it the call fails, as the caller has set its result.
    if (run->waits >= EXT_MAX_WAITS) return WASM_OK;
    run->waits++;
    run->request = (ExtRequest){kind, str_dup(run->arena, text), str_dup(run->arena, detail)};
    run->answer_len_to = 0;
    run->answer_to = (u32)to;
    run->answer_cap = (u32)cap;
    run->asking = true;
    run->answered = false;
    return WASM_SUSPENDED;
}

// A path of the project, as the module wrote it.
static bool guest_path(WasmInstance *inst, const u64 *args, Str *path, WasmTrap *trap) {
    return guest_text(inst, args[0], args[1], UINT32_MAX, path, trap) && extension_path_ok(*path);
}

static WasmTrap host_doc_open(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    Str path;
    WasmTrap trap;
    *result = 0;
    bool valid = guest_path(inst, args, &path, &trap);
    if (trap || !valid) return trap;
    u32 known = find_relative(run, path);
    if (known) {
        *result = doc_of(run, known) ? known : 0;
        return WASM_OK;
    }
    if (run->opened >= EXT_MAX_OPENED) return WASM_OK;
    return ask(run, EXT_ASK_OPEN, path, S(""), 0, 0);
}

static WasmTrap host_doc_create(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    Str path;
    WasmTrap trap;
    *result = 0;
    bool valid = guest_path(inst, args, &path, &trap);
    if (trap || !valid) return trap;
    if (find_relative(run, path) || run->opened >= EXT_MAX_OPENED || (run->refuses & EXT_NO_EDITS))
        return WASM_OK;
    return ask(run, EXT_ASK_CREATE, path, S(""), 0, 0);
}

// (glob, length, pointer, capacity) -> the length of the list.
static WasmTrap host_files(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    Str glob;
    WasmTrap trap;
    *result = 0;
    bool valid = guest_text(inst, args[0], args[1], 200, &glob, &trap);
    if (trap || !valid || !glob.len || !one_line(glob)) return trap;
    return ask(user, EXT_ASK_FILES, glob, S(""), args[2], args[3]);
}

// A title or a question: one line, cut to what fits.
static bool guest_title(WasmInstance *inst, u64 ptr, u64 len, Str *out, WasmTrap *trap) {
    return guest_text(inst, ptr, len, EXT_MAX_TITLE, out, trap) && out->len && one_line(*out);
}

static bool may_ask(ExtRun *run, u64 *result) {
    *result = (u32)EXT_CANCELLED;
    if (run->asks >= EXT_MAX_ASKS || (run->refuses & EXT_NO_ASKING)) return false;
    run->asks++;
    return true;
}

// (title, length, initial, length, pointer, capacity) -> the answer's length, or EXT_CANCELLED.
static WasmTrap host_prompt(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    Str title, initial;
    WasmTrap trap;
    *result = (u32)EXT_CANCELLED;
    bool valid = guest_title(inst, args[0], args[1], &title, &trap);
    if (trap) return trap;
    valid = guest_text(inst, args[2], args[3], EXT_MAX_LOG, &initial, &trap) && valid;
    if (trap || !valid || !one_line(initial) || !may_ask(run, result)) return trap;
    return ask(run, EXT_ASK_PROMPT, title, initial, args[4], args[5]);
}

// (title, length, items one per line, length) -> the chosen item's index, or EXT_CANCELLED.
static WasmTrap host_pick(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    Str title, items;
    WasmTrap trap;
    *result = (u32)EXT_CANCELLED;
    bool valid = guest_title(inst, args[0], args[1], &title, &trap);
    if (trap) return trap;
    valid = guest_text(inst, args[2], args[3], EXT_MAX_ANSWER, &items, &trap) && valid;
    if (trap || !valid || !items.len) return trap;
    u32 lines = 1;
    for (usize i = 0; i + 1 < items.len; i++) lines += items.ptr[i] == '\n';
    if (lines > EXT_MAX_PICK_ITEMS || !may_ask(run, result)) return WASM_OK;
    return ask(run, EXT_ASK_PICK, title, items, 0, 0);
}

// (question, length) -> 1 for yes, 0 for no, or EXT_CANCELLED.
static WasmTrap host_confirm(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    Str text;
    WasmTrap trap;
    *result = (u32)EXT_CANCELLED;
    bool valid = guest_title(inst, args[0], args[1], &text, &trap);
    if (trap || !valid || !may_ask(run, result)) return trap;
    return ask(run, EXT_ASK_CONFIRM, text, S(""), 0, 0);
}

// What the suspended import returns, once the answer is there.
static u64 take_answer(ExtRun *run) {
    const ExtAnswer *a = &run->answer;
    ExtAsk kind = run->request.kind;
    run->asking = false;
    if (kind == EXT_ASK_OPEN) return a->doc && doc_of(run, run->docs.len) ? run->docs.len : 0;
    if (kind == EXT_ASK_CREATE) {
        if (a->cancelled || a->value != 1) return 0;
        Doc d = {.created = true, .relative = run->request.text};
        array_push(&run->docs, d);
        run->opened++;
        return run->docs.len;
    }
    if (kind == EXT_ASK_EXEC || kind == EXT_ASK_HTTP) {
        if (a->cancelled) return (u32)EXT_FAILED;
        // Places outside the memory get nothing: the status is the answer all the same.
        u64 length = 0;
        copy_out(run->inst, a->text, run->answer_to, run->answer_cap, &length);
        u8 *len_at = wasm_memory(run->inst, run->answer_len_to, 4);
        for (u32 i = 0; len_at && i < 4; i++) len_at[i] = (u8)(a->text.len >> (8 * i));
        return (u32)a->value;
    }
    if (a->cancelled) return kind == EXT_ASK_FILES ? 0 : (u32)EXT_CANCELLED;
    if (kind == EXT_ASK_PICK || kind == EXT_ASK_CONFIRM) return (u32)a->value;
    u64 length = 0;
    // The place for the answer was checked by nobody yet: outside the memory, nothing is
    // copied and the module learns the length alone.
    if (copy_out(run->inst, a->text, run->answer_to, run->answer_cap, &length)) return a->text.len;
    return length;
}

void ext_run_answer(ExtRun *run, const ExtAnswer *answer) {
    if (!run->asking || run->answered) return;
    run->answered = true;
    run->answer = *answer;
    run->answer.doc = NULL;
    if (answer->cancelled) run->answer.value = 0;
    Str text = answer->text;
    if (text.len > EXT_MAX_ANSWER) text.len = utf8_valid_prefix(str_sub(text, 0, EXT_MAX_ANSWER));
    if (!utf8_valid(text)) text = S("");
    run->answer.text = str_dup(run->arena, text);
    if (!answer->doc) return;
    // The snapshot is the run's from here on, whatever it does with it.
    add_doc(run, answer->doc);
    if (run->request.kind != EXT_ASK_OPEN || answer->cancelled) return;
    run->answer.doc = answer->doc; // only as a sign that there is one: it is the last document
    run->opened++;
}

// --- telling --------------------------------------------------------------------------

static WasmTrap tell(WasmInstance *inst, ExtRun *run, const u64 *args, u32 max, ExtTellKind kind) {
    Str text;
    WasmTrap trap;
    bool valid = guest_text(inst, args[0], MIN(args[1], (u64)max), max, &text, &trap);
    if (trap) return trap;
    // Cut at `max` it may end inside a character: drop the broken end.
    if (!valid) text.len = utf8_valid_prefix(text);
    if (!text.len || run->told_bytes + text.len > EXT_MAX_OUTPUT) return WASM_OK;
    run->told_bytes += (u32)text.len;
    char *copy = str_cstr(run->arena, text);
    for (usize i = 0; i < text.len; i++) {
        bool kept = kind != EXT_TELL_MESSAGE && (copy[i] == '\n' || copy[i] == '\t');
        if ((u8)copy[i] < 0x20 && !kept) copy[i] = ' ';
    }
    ExtTelling t = {kind, {copy, text.len}};
    array_push(&run->tellings, t);
    return WASM_OK;
}

static WasmTrap host_message(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(result);
    return tell(inst, user, args, EXT_MAX_MESSAGE, EXT_TELL_MESSAGE);
}

static WasmTrap host_log(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(result);
    return tell(inst, user, args, EXT_MAX_LOG, EXT_TELL_LOG);
}

static WasmTrap host_output(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(result);
    return tell(inst, user, args, EXT_MAX_OUTPUT, EXT_TELL_OUTPUT);
}

const ExtTelling *ext_run_tellings(ExtRun *run, u32 *count) {
    *count = (u32)run->tellings.len;
    run->tellings.len = 0;
    return run->tellings.items;
}

// --- what leaves the project: actions, programs, the network ---------------------------

// A call the manifest does not allow fails, and says so in the log.
static void denied(ExtRun *run, const char *what, Str which, const char *why) {
    if (run->told_bytes + 200 > EXT_MAX_OUTPUT) return;
    Str line = str_fmt(run->arena, "%s %.*s: %s", what, (int)MIN(which.len, 100), which.ptr, why);
    run->told_bytes += (u32)line.len;
    ExtTelling t = {EXT_TELL_LOG, line};
    array_push(&run->tellings, t);
}

// (name, length) -> 1 when the action will be run, once the function has returned.
static WasmTrap host_action(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    Str name;
    WasmTrap trap;
    *result = 0;
    bool valid = guest_text(inst, args[0], args[1], 200, &name, &trap);
    if (trap || !valid || !name.len || !one_line(name)) return trap;
    if (run->refuses & EXT_NO_ACTIONS) {
        denied(run, "action", name, "the handler of an event runs no actions");
    } else if (!ext_may_act(run->ext, name)) {
        denied(run, "action", name, "the manifest's permissions do not list it");
    } else if (run->actions.len < EXT_MAX_ACTIONS) {
        array_push(&run->actions, str_dup(run->arena, name));
        *result = 1;
    }
    return WASM_OK;
}

static bool may_leave(ExtRun *run, const char *what, Str which, bool granted, u64 *result) {
    *result = (u32)EXT_DENIED;
    if (!granted)
        denied(run, what, which, "the manifest's permissions do not list it");
    else if (!run->trusted)
        denied(run, what, which, "the folder is not trusted");
    return granted && run->trusted;
}

// (arguments, length, input, length, to, capacity, where the output's length goes) -> the
// exit status, EXT_DENIED or EXT_FAILED. The arguments are lines, the program first.
static WasmTrap host_exec(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    Str argv, input;
    WasmTrap trap;
    *result = (u32)EXT_FAILED;
    bool valid = guest_text(inst, args[0], args[1], EXT_MAX_LOG, &argv, &trap);
    if (trap) return trap;
    const u8 *bytes = wasm_memory(inst, (u32)args[2], (u32)args[3]);
    if (!bytes) return WASM_TRAP_MEMORY;
    input = (Str){(const char *)bytes, (u32)args[3]};
    u32 count = 1;
    for (usize i = 0; valid && i < argv.len; i++) {
        count += argv.ptr[i] == '\n';
        valid = argv.ptr[i] != 0; // an argument ends where the next begins, and nowhere else
    }
    if (!valid || !argv.len || count > EXT_MAX_ARGS || input.len > EXT_MAX_INPUT) return WASM_OK;
    usize end = str_find_char(argv, '\n');
    Str program = end == STR_NPOS ? argv : str_sub(argv, 0, end);
    if (!may_leave(run, "program", program, ext_may_exec(run->ext, program), result))
        return WASM_OK;
    *result = (u32)EXT_FAILED;
    if (run->execs >= EXT_MAX_EXECS) return WASM_OK;
    run->execs++;
    WasmTrap parked = ask(run, EXT_ASK_EXEC, argv, input, args[4], args[5]);
    run->answer_len_to = (u32)args[6];
    return parked;
}

// (method, length, url, length, body, length, to, capacity, where the response's length
// goes) -> the HTTP status, EXT_DENIED or EXT_FAILED.
static WasmTrap host_http(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    Str method, url;
    WasmTrap trap;
    *result = (u32)EXT_FAILED;
    bool valid = guest_text(inst, args[0], args[1], 8, &method, &trap);
    if (trap) return trap;
    valid = guest_text(inst, args[2], args[3], EXT_MAX_URL, &url, &trap) && valid;
    if (trap) return trap;
    const u8 *bytes = wasm_memory(inst, (u32)args[4], (u32)args[5]);
    if (!bytes) return WASM_TRAP_MEMORY;
    Str body = {(const char *)bytes, (u32)args[5]};
    static const char *const methods[] = {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD"};
    bool known = false;
    for (u32 i = 0; i < ARRAY_LEN(methods); i++) known |= str_eq(method, str_from_cstr(methods[i]));
    for (usize i = 0; i < url.len; i++) valid = valid && (u8)url.ptr[i] > 0x20;
    if (!valid || !known || !url.len || body.len > EXT_MAX_INPUT) return WASM_OK;
    if (!may_leave(run, "request to", url, ext_may_reach(run->ext, url), result)) return WASM_OK;
    *result = (u32)EXT_FAILED;
    if (run->requests >= EXT_MAX_REQUESTS) return WASM_OK;
    run->requests++;
    Str line = str_fmt(run->arena, "%.*s %.*s", STR_ARG(method), STR_ARG(url));
    WasmTrap parked = ask(run, EXT_ASK_HTTP, line, body, args[6], args[7]);
    run->answer_len_to = (u32)args[8];
    return parked;
}

// --- state and settings ---------------------------------------------------------------

static bool guest_key(WasmInstance *inst, const u64 *args, Str *key, WasmTrap *trap) {
    return guest_text(inst, args[0], args[1], EXT_MAX_STATE_KEY, key, trap) && key->len &&
           one_line(*key);
}

static State *find_state(ExtRun *run, Str key) {
    for (usize i = 0; i < run->state.len; i++)
        if (str_eq(run->state.items[i].key, key)) return &run->state.items[i];
    return NULL;
}

// (key, length, pointer, capacity) -> the value's length; 0 for a key never set.
static WasmTrap host_state_get(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    Str key;
    WasmTrap trap;
    *result = 0;
    bool valid = guest_key(inst, args, &key, &trap);
    if (trap || !valid) return trap;
    State *s = find_state(user, key);
    return copy_out(inst, s ? s->value : S(""), args[2], args[3], result);
}

// (key, length, value, length) -> 1 when it was taken. An empty value removes the key.
static WasmTrap host_state_set(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    Str key, value;
    WasmTrap trap;
    *result = 0;
    bool valid = guest_key(inst, args, &key, &trap);
    if (trap) return trap;
    valid = guest_text(inst, args[2], args[3], EXT_MAX_STATE_VALUE, &value, &trap) && valid;
    if (trap || !valid) return trap;
    State *s = find_state(run, key);
    usize bytes = run->state_bytes + value.len - (s ? s->value.len : 0) + (s ? 0 : key.len);
    if (bytes > EXT_MAX_STATE) return WASM_OK;
    run->state_bytes = bytes;
    if (!s) {
        State added = {.key = str_dup(run->arena, key)};
        array_push(&run->state, added);
        s = &run->state.items[run->state.len - 1];
    }
    s->value = str_dup(run->arena, value);
    s->changed = true;
    *result = 1;
    return WASM_OK;
}

// (key, length, pointer, capacity) -> the value's length; 0 for a key the manifest lacks.
static WasmTrap host_setting(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    Str key;
    WasmTrap trap;
    *result = 0;
    bool valid = guest_key(inst, args, &key, &trap);
    if (trap || !valid) return trap;
    for (u32 i = 0; i < run->ext->setting_count; i++)
        if (str_eq(run->ext->settings[i].key, key))
            return copy_out(inst, run->settings[i], args[2], args[3], result);
    return WASM_OK;
}

// A setting as text: a string as it is, a number or a boolean as JSON writes it.
static Str setting_text(Arena *arena, const ExtSetting *s, const JsonValue *given) {
    const JsonValue *v = given && given->type == s->fallback->type ? given : s->fallback;
    if (v->type == JSON_STRING) return str_dup(arena, v->string);
    if (v->type == JSON_BOOL) return v->boolean ? S("true") : S("false");
    return str_fmt(arena, "%.17g", v->number);
}

// --- search providers -----------------------------------------------------------------
//
// A command has no input and writes no path or results that anyone reads.

static WasmTrap host_input_len(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    UNUSED(args);
    ExtRun *run = user;
    *result = run->search_input.len;
    return WASM_OK;
}

// (offset, pointer, length) -> bytes copied.
static WasmTrap host_input_read(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    Str input = run->search_input;
    u32 offset = (u32)args[0], len = (u32)args[2];
    u32 n = offset < input.len ? (u32)MIN((usize)len, input.len - offset) : 0;
    u8 *to = wasm_memory(inst, (u32)args[1], n);
    if (!to) return WASM_TRAP_MEMORY;
    if (n) memcpy(to, input.ptr + offset, n);
    *result = n;
    return WASM_OK;
}

static void path_add(ExtRun *run, const char *bytes, usize len) {
    if (run->search_path.len + len > EXT_SEARCH_PATH_MAX) {
        run->search_path_long = true;
        return;
    }
    array_append(&run->search_path, bytes, len);
}

static WasmTrap host_search_path(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(result);
    ExtRun *run = user;
    u32 len = (u32)MIN(args[1], (u64)EXT_SEARCH_PATH_MAX + 1);
    const u8 *bytes = wasm_memory(inst, (u32)args[0], len);
    if (!bytes) return WASM_TRAP_MEMORY;
    path_add(run, (const char *)bytes, len);
    return WASM_OK;
}

// Everything but letters, digits and "-._~" as %XX, so that no byte of a query
// can end the value it is written in.
static WasmTrap host_search_path_escaped(WasmInstance *inst, void *user, const u64 *args,
                                         u64 *result) {
    UNUSED(result);
    ExtRun *run = user;
    u32 len = (u32)MIN(args[1], (u64)EXT_SEARCH_PATH_MAX + 1);
    const u8 *bytes = wasm_memory(inst, (u32)args[0], len);
    if (!bytes) return WASM_TRAP_MEMORY;
    for (u32 i = 0; i < len; i++) {
        u8 ch = bytes[i];
        bool plain = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                     (ch >= '0' && ch <= '9') || ch == '-' || ch == '.' || ch == '_' || ch == '~';
        char hex[4];
        snprintf(hex, sizeof hex, "%%%02X", ch);
        path_add(run, plain ? (const char *)&bytes[i] : hex, plain ? 1 : 3);
    }
    return WASM_OK;
}

// The count asked for, in decimal.
static WasmTrap host_search_count(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    UNUSED(args);
    UNUSED(result);
    ExtRun *run = user;
    char digits[16];
    int n = snprintf(digits, sizeof digits, "%u", run->search_count);
    path_add(run, digits, (usize)n);
    return WASM_OK;
}

// (title, length, address, length, extract, length). A field is cut at
// EXT_SEARCH_FIELD_MAX; results past EXT_SEARCH_RESULTS_MAX are dropped.
static WasmTrap host_search_result(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(result);
    ExtRun *run = user;
    Str field[3];
    for (u32 i = 0; i < 3; i++) {
        u32 len = (u32)MIN(args[2 * i + 1], (u64)EXT_SEARCH_FIELD_MAX);
        const u8 *bytes = wasm_memory(inst, (u32)args[2 * i], len);
        if (!bytes) return WASM_TRAP_MEMORY;
        field[i] = (Str){(const char *)bytes, len};
    }
    if (run->search_results.len >= EXT_SEARCH_RESULTS_MAX) return WASM_OK;
    ExtSearchResult r = {str_dup(run->arena, field[0]), str_dup(run->arena, field[1]),
                         str_dup(run->arena, field[2])};
    array_push(&run->search_results, r);
    return WASM_OK;
}

ExtSearchWritten ext_run_search(const ExtRun *run) {
    return (ExtSearchWritten){.path = {run->search_path.items, run->search_path.len},
                              .path_long = run->search_path_long,
                              .results = run->search_results.items,
                              .result_count = (u32)run->search_results.len};
}

// --- version 1: the active document ---------------------------------------------------

// The imports of version 1 are the same functions with the active document's
// handle put in front of what they were given.
#define ACTIVE(name, fn, count)                                                                    \
    static WasmTrap name(WasmInstance *inst, void *user, const u64 *args, u64 *result) {           \
        u64 with[6] = {((ExtRun *)user)->active};                                                  \
        for (u32 i = 0; i < (count); i++) with[i + 1] = args[i];                                   \
        return fn(inst, user, with, result);                                                       \
    }
ACTIVE(host_text_len, host_doc_len, 0)
ACTIVE(host_text_read, host_doc_read, 3)
ACTIVE(host_language, host_doc_language, 2)
ACTIVE(host_selection_count, host_doc_selection_count, 0)
ACTIVE(host_selection_start, host_doc_selection_start, 1)
ACTIVE(host_selection_end, host_doc_selection_end, 1)
ACTIVE(host_replace, host_doc_replace, 4)
#undef ACTIVE

// The path as version 1 gave it: the whole one, not the one inside the project.
static WasmTrap host_path(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    ExtRun *run = user;
    Doc *d = doc_of(run, run->active);
    return copy_out(inst, d ? d->path : S(""), args[0], args[1], result);
}

enum { API_V1_COUNT = 16 };
static const WasmImport k_api[] = {
    {"wye", "text_len", ":i", host_text_len},
    {"wye", "text_read", "iii:i", host_text_read},
    {"wye", "path", "ii:i", host_path},
    {"wye", "language", "ii:i", host_language},
    {"wye", "selection_count", ":i", host_selection_count},
    {"wye", "selection_start", "i:i", host_selection_start},
    {"wye", "selection_end", "i:i", host_selection_end},
    {"wye", "replace", "iiii:i", host_replace},
    {"wye", "message", "ii:", host_message},
    {"wye", "log", "ii:", host_log},
    {"wye", "input_len", ":i", host_input_len},
    {"wye", "input_read", "iii:i", host_input_read},
    {"wye", "search_path", "ii:", host_search_path},
    {"wye", "search_path_escaped", "ii:", host_search_path_escaped},
    {"wye", "search_count", ":", host_search_count},
    {"wye", "search_result", "iiiiii:", host_search_result},
    // Version 2.
    {"wye", "doc_active", ":i", host_doc_active},
    {"wye", "doc_event", ":i", host_doc_event},
    {"wye", "doc_count", ":i", host_doc_count},
    {"wye", "doc_at", "i:i", host_doc_at},
    {"wye", "doc_open", "ii:i", host_doc_open},
    {"wye", "doc_create", "ii:i", host_doc_create},
    {"wye", "doc_len", "i:i", host_doc_len},
    {"wye", "doc_read", "iiii:i", host_doc_read},
    {"wye", "doc_path", "iii:i", host_doc_path},
    {"wye", "doc_language", "iii:i", host_doc_language},
    {"wye", "doc_dirty", "i:i", host_doc_dirty},
    {"wye", "doc_replace", "iiiii:i", host_doc_replace},
    {"wye", "doc_selection_count", "i:i", host_doc_selection_count},
    {"wye", "doc_selection_start", "ii:i", host_doc_selection_start},
    {"wye", "doc_selection_end", "ii:i", host_doc_selection_end},
    {"wye", "doc_select", "iii:i", host_doc_select},
    {"wye", "doc_show", "i:i", host_doc_show},
    {"wye", "doc_save", "i:i", host_doc_save},
    {"wye", "files", "iiii:i", host_files},
    {"wye", "prompt", "iiiiii:i", host_prompt},
    {"wye", "pick", "iiii:i", host_pick},
    {"wye", "confirm", "ii:i", host_confirm},
    {"wye", "output", "ii:", host_output},
    {"wye", "state_get", "iiii:i", host_state_get},
    {"wye", "state_set", "iiii:i", host_state_set},
    {"wye", "setting", "iiii:i", host_setting},
    {"wye", "action", "ii:i", host_action},
    {"wye", "exec", "iiiiiii:i", host_exec},
    {"wye", "http", "iiiiiiiii:i", host_http},
};

const WasmImport *ext_api(u32 version, u32 *count) {
    *count = version >= 2 ? ARRAY_LEN(k_api) : API_V1_COUNT;
    return k_api;
}

bool ext_module_links(const Extension *ext, char *error, usize error_cap) {
    // A start function may call the API: it gets a run with no document.
    ExtRun run = {.arena = arena_new(0), .ext = ext};
    run.settings = arena_alloc_n(run.arena, Str, ext->setting_count + 1);
    WasmLimits limits = wasm_default_limits();
    limits.fuel = 10000000;
    u32 count;
    const WasmImport *api = ext_api(ext->api, &count);
    WasmInstance *inst = wasm_instantiate(ext->module, api, count, &run, &limits, error, error_cap);
    wasm_instance_free(inst);
    array_free(&run.docs);
    array_free(&run.edits);
    array_free(&run.tellings);
    array_free(&run.state);
    array_free(&run.search_path);
    array_free(&run.search_results);
    arena_free(run.arena);
    return inst != NULL;
}

// --- a run ----------------------------------------------------------------------------

ExtRun *ext_run_new(const Extension *ext, Str function, Str title, const ExtRunInput *input,
                    const WasmLimits *limits, char *error, usize error_cap) {
    char unused[1];
    if (!error) error = unused, error_cap = sizeof unused;
    error[0] = 0;
    u32 params, results;
    if (!ext->module || !wasm_exports(ext->module, function, &params, &results) || params ||
        results) {
        // The documents were the run's to free.
        for (u32 i = 0; input && i < input->doc_count; i++) {
            BufferSnapshot snap = input->docs[i].snap;
            snapshot_free(&snap);
        }
        snprintf(error, error_cap, "%.*s: the module has no such function", STR_ARG(title));
        return NULL;
    }
    Arena *arena = arena_new(0);
    ExtRun *run = arena_alloc(arena, ExtRun);
    run->arena = arena;
    run->ext = ext;
    run->function = str_dup(arena, function);
    run->title = str_dup(arena, title);
    run->limits = limits ? *limits : wasm_default_limits();
    run->settings = arena_alloc_n(arena, Str, ext->setting_count + 1);
    for (u32 i = 0; i < ext->setting_count; i++) {
        const ExtSetting *s = &ext->settings[i];
        const JsonValue *given = NULL;
        // json_get takes a C string; the keys of a manifest are short.
        if (input && input->settings) given = json_get(input->settings, str_cstr(arena, s->key));
        run->settings[i] = setting_text(arena, s, given);
    }
    if (!input) return run;
    run->search_input = str_dup(arena, input->search_input);
    run->search_count = input->search_count;
    for (u32 i = 0; i < input->doc_count; i++) add_doc(run, &input->docs[i]);
    run->given = input->doc_count;
    run->active = input->active <= run->given ? input->active : 0;
    run->event = input->event <= run->given ? input->event : 0;
    run->refuses = input->refuses;
    run->trusted = input->trusted;
    for (u32 i = 0; i < input->state_count; i++) {
        State s = {str_dup(arena, input->state[i].key), str_dup(arena, input->state[i].value),
                   false};
        run->state_bytes += s.key.len + s.value.len;
        array_push(&run->state, s);
    }
    return run;
}

void ext_run_free(ExtRun *run) {
    if (!run) return;
    wasm_instance_free(run->inst);
    for (usize i = 0; i < run->docs.len; i++)
        if (run->docs.items[i].has_snap) snapshot_free(&run->docs.items[i].snap);
    array_free(&run->docs);
    array_free(&run->edits);
    array_free(&run->tellings);
    array_free(&run->state);
    array_free(&run->search_path);
    array_free(&run->search_results);
    array_free(&run->actions);
    arena_free(run->arena);
}

static int edit_cmp(const void *pa, const void *pb) {
    const Edit *a = pa, *b = pb;
    if (a->doc != b->doc) return a->doc < b->doc ? -1 : 1;
    if (a->r.start != b->r.start) return a->r.start < b->r.start ? -1 : 1;
    if (a->r.end != b->r.end) return a->r.end < b->r.end ? -1 : 1;
    return a->order < b->order ? -1 : a->order > b->order;
}

// Sorts the edits by document and place. False when two of one document overlap.
static bool settle_edits(ExtRun *run) {
    usize n = run->edits.len;
    if (n) qsort(run->edits.items, n, sizeof(Edit), edit_cmp);
    for (usize i = 1; i < n; i++) {
        const Edit *last = &run->edits.items[i - 1], *e = &run->edits.items[i];
        if (e->doc != last->doc) continue;
        if (e->r.start < last->r.end) return false;
        // Two replacements of the same range are a conflict too, not a sequence.
        if (e->r.start == last->r.start && e->r.end == last->r.end && e->r.end > e->r.start)
            return false;
    }
    return true;
}

static void collect_effects(ExtRun *run) {
    Arena *arena = run->arena;
    ExtDocEffects *docs = arena_alloc_n(arena, ExtDocEffects, run->docs.len + 1);
    Replacement *edits = arena_alloc_n(arena, Replacement, run->edits.len + 1);
    u32 count = 0, at = 0;
    for (usize i = 0; i < run->docs.len; i++) {
        const Doc *d = &run->docs.items[i];
        // The edits are sorted by document: this one's are the next ones.
        u32 first = at;
        while (at < run->edits.len && run->edits.items[at].doc == i)
            edits[at] = run->edits.items[at].r, at++;
        if (!d->created && at == first && !d->selected_count && !d->save && !d->show) continue;
        docs[count++] = (ExtDocEffects){.id = d->id,
                                        .path = d->created ? d->relative : S(""),
                                        .snap = d->has_snap ? &d->snap : NULL,
                                        .edits = edits + first,
                                        .edit_count = at - first,
                                        .selections = d->selected,
                                        .selection_count = d->selected_count,
                                        .save = d->save,
                                        .show = d->show};
    }
    ExtStateEntry *state = arena_alloc_n(arena, ExtStateEntry, run->state.len + 1);
    u32 state_count = 0;
    for (usize i = 0; i < run->state.len; i++)
        if (run->state.items[i].changed)
            state[state_count++] =
                (ExtStateEntry){run->state.items[i].key, run->state.items[i].value};
    run->effects =
        (ExtEffects){docs, count, state, state_count, run->actions.items, (u32)run->actions.len};
}

static ExtStep fail(ExtRun *run, const char *what, const char *why) {
    snprintf(run->error, sizeof run->error, "%.*s%s%s", STR_ARG(run->title), what, why);
    run->over = true;
    return EXT_STEP_FAILED;
}

ExtStep ext_run_step(ExtRun *run) {
    if (run->over) return run->error[0] ? EXT_STEP_FAILED : EXT_STEP_DONE;
    if (run->asking && !run->answered) return EXT_STEP_ASKS;
    WasmTrap trap;
    if (!run->started) {
        run->started = true;
        char why[160];
        u32 count;
        const WasmImport *api = ext_api(run->ext->api, &count);
        run->inst =
            wasm_instantiate(run->ext->module, api, count, run, &run->limits, why, sizeof why);
        if (!run->inst) return fail(run, ": ", why);
        trap = wasm_call(run->inst, run->function, NULL, 0, NULL, 0);
    } else {
        u64 value = take_answer(run);
        wasm_set_fuel(run->inst, run->limits.fuel);
        trap = wasm_resume(run->inst, value, NULL);
    }
    if (trap == WASM_SUSPENDED) return EXT_STEP_ASKS;
    if (trap) return fail(run, " stopped: ", wasm_trap_name(trap));
    if (!settle_edits(run)) return fail(run, " asked for changes that overlap", "");
    collect_effects(run);
    run->over = true;
    return EXT_STEP_DONE;
}

const ExtRequest *ext_run_request(const ExtRun *run) {
    return run->asking ? &run->request : NULL;
}

const char *ext_run_error(const ExtRun *run) {
    return run->error;
}

const ExtEffects *ext_run_effects(const ExtRun *run) {
    return &run->effects;
}

// --- carrying effects to the text -----------------------------------------------------

static u32 map_offset(const Replacement *edits, u32 count, u32 offset, bool is_end) {
    i64 at = offset;
    for (u32 i = 0; i < count; i++) {
        const Replacement *e = &edits[i];
        i64 grows = (i64)e->text.len - (e->end - e->start);
        if (e->start > offset || (e->start == offset && (!is_end || e->end > offset))) break;
        if (e->end <= offset)
            at += grows; // wholly before it
        else
            at += is_end ? (i64)(e->end - offset) + grows : -(i64)(offset - e->start);
    }
    return (u32)at;
}

ExtRange ext_map_range(const Replacement *edits, u32 count, ExtRange range) {
    bool cursor = range.start == range.end;
    u32 end = map_offset(edits, count, range.end, true);
    return (ExtRange){cursor ? end : map_offset(edits, count, range.start, false), end};
}

Replacement *ext_join_edits(Arena *arena, const Replacement *edits, u32 count, u32 *out_count) {
    Replacement *out = arena_alloc_n(arena, Replacement, count + 1);
    u32 n = 0;
    for (u32 i = 0; i < count; i++) {
        if (n && edits[i].start == out[n - 1].end) {
            out[n - 1].end = edits[i].end;
            out[n - 1].text = str_concat(arena, out[n - 1].text, edits[i].text);
        } else {
            out[n++] = edits[i];
        }
    }
    *out_count = n;
    return out;
}

static u32 carried(const BufferSnapshot *read, const BufferSnapshot *now, u32 offset, Bias bias) {
    u32 at = 0;
    snapshot_anchor_resolve(now, snapshot_anchor_at(read, offset, bias), &at);
    return at;
}

Replacement *ext_rebase(Arena *arena, const BufferSnapshot *read, const BufferSnapshot *now,
                        const Replacement *edits, u32 count, u32 *out_count) {
    Array(Replacement) out = {0};
    u32 floor = 0;
    for (u32 first = 0, next; first < count; first = next) {
        // Edits that touch are one replacement of the text from the first to the last.
        for (next = first + 1; next < count && edits[next].start == edits[next - 1].end;) next++;
        u32 from = edits[first].start, to = edits[next - 1].end;
        // Both ends hold on to the text before them. What was typed meanwhile where the
        // replacement starts comes after the new text, as it does between two replicas when
        // the edit is the later operation; what was typed where it ends is outside it.
        // Text deleted meanwhile can leave the ends the other way round, or behind the
        // edit before: what is left is a place, after it.
        u32 start = MAX(carried(read, now, from, BIAS_LEFT), floor);
        u32 end = from == to ? start : MAX(carried(read, now, to, BIAS_LEFT), start);
        u32 hole, hole_end;
        if (!snapshot_next_unseen(now, &read->version, start, end, &hole, &hole_end)) {
            // Nothing was typed inside: each edit keeps its own place.
            for (u32 i = first; i < next; i++) {
                u32 stop = i + 1 == next ? end : carried(read, now, edits[i].end, BIAS_LEFT);
                stop = MIN(MAX(stop, start), end);
                Replacement piece = {start, stop, edits[i].text};
                array_push(&out, piece);
                start = stop;
            }
        } else {
            // The new text goes where the replacement starts; the rest of the range goes
            // away around what the run never read.
            Str text = edits[first].text;
            for (u32 i = first + 1; i < next; i++) text = str_concat(arena, text, edits[i].text);
            Replacement head = {start, hole, text};
            array_push(&out, head);
            for (u32 at = hole_end; at < end; at = hole_end) {
                bool more = snapshot_next_unseen(now, &read->version, at, end, &hole, &hole_end);
                Replacement piece = {at, more ? hole : end, S("")};
                if (piece.end > piece.start) array_push(&out, piece);
                if (!more) break;
            }
        }
        floor = end;
    }
    Replacement *result = arena_alloc_n(arena, Replacement, out.len + 1);
    if (out.len) memcpy(result, out.items, out.len * sizeof *result);
    *out_count = (u32)out.len;
    array_free(&out);
    return result;
}

ExtRange ext_rebase_range(const BufferSnapshot *read, const BufferSnapshot *now, ExtRange range) {
    u32 end = carried(read, now, range.end, BIAS_RIGHT);
    if (range.start == range.end) return (ExtRange){end, end};
    return (ExtRange){MIN(carried(read, now, range.start, BIAS_LEFT), end), end};
}

// --- the state file -------------------------------------------------------------------

ExtStateEntry *ext_state_parse(Arena *arena, Str json, u32 *count) {
    *count = 0;
    const JsonValue *root =
        json.len <= 2 * EXT_MAX_STATE ? json_parse(arena, str_dup(arena, json), NULL) : NULL;
    if (!root || root->type != JSON_OBJECT) return NULL;
    ExtStateEntry *entries = arena_alloc_n(arena, ExtStateEntry, root->member_count + 1);
    usize bytes = 0;
    for (u32 i = 0; i < root->member_count; i++) {
        Str key = root->members[i].key;
        const JsonValue *v = root->members[i].value;
        // As wye_state_set takes them, or the file was not written by it.
        bool valid = v->type == JSON_STRING && key.len && key.len <= EXT_MAX_STATE_KEY &&
                     one_line(key) && v->string.len && v->string.len <= EXT_MAX_STATE_VALUE;
        bytes += key.len + v->string.len;
        for (u32 k = 0; valid && k < *count; k++) valid = !str_eq(entries[k].key, key);
        if (!valid || bytes > EXT_MAX_STATE) {
            *count = 0;
            return NULL;
        }
        entries[(*count)++] = (ExtStateEntry){key, v->string};
    }
    return entries;
}

Str ext_state_apply(Arena *arena, Str json, const ExtStateEntry *changes, u32 count) {
    u32 kept_count;
    ExtStateEntry *kept = ext_state_parse(arena, json, &kept_count);
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 2);
    json_begin_object(&w);
    for (u32 i = 0; i < kept_count; i++) {
        bool changed = false;
        for (u32 k = 0; k < count; k++) changed |= str_eq(changes[k].key, kept[i].key);
        if (changed) continue;
        json_key(&w, str_cstr(arena, kept[i].key));
        json_write_str(&w, kept[i].value);
    }
    for (u32 k = 0; k < count; k++) {
        if (!changes[k].value.len) continue;
        json_key(&w, str_cstr(arena, changes[k].key));
        json_write_str(&w, changes[k].value);
    }
    json_end_object(&w);
    Str text = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}
