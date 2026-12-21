// editor/modal_internal: what the files of the modal interpreter share (modal.c, the text
// and its motions in modal_text.c, Vim in modal_vim.c, Helix in modal_helix.c and the command
// line in modal_ex.c). Not for use outside src/editor/modal*.c.
#ifndef WYE_MODAL_INTERNAL_H
#define WYE_MODAL_INTERNAL_H

#include "base/array.h"
#include "editor/modal.h"
#include "text/rope.h"

// --- the text, read a window at a time ----------------------------------------------

typedef struct ModalText {
    const Rope *rope;
    u32 len;
    u32 base, n; // the window of buf: [base, base + n)
    char buf[512];
} ModalText;

typedef enum CharKind { KIND_BLANK, KIND_EOL, KIND_WORD, KIND_PUNCT } CharKind;

void mt_init(ModalText *t, const Editor *ed);
int mt_byte(ModalText *t, u32 offset); // -1 past the end
u32 mt_char(ModalText *t, u32 offset); // the code point that starts there; 0 past the end
u32 mt_next(ModalText *t, u32 offset); // the next code point's offset, at most len
u32 mt_prev(ModalText *t, u32 offset); // the previous code point's offset, at least 0
CharKind mt_kind(ModalText *t, u32 offset, bool big);
u32 mt_row(ModalText *t, u32 offset);     // the end of the text is on the last line
u32 mt_raw_row(ModalText *t, u32 offset); // counting the empty row after a final line break
u32 mt_rows(ModalText *t);                // not counting the empty row after a final line break
u32 mt_line_start(ModalText *t, u32 row);
u32 mt_line_end(ModalText *t, u32 row);         // before its line break
u32 mt_line_next(ModalText *t, u32 row);        // after its line break (len for the last row)
u32 mt_first_nonblank(ModalText *t, u32 row);   // or the line's end
u32 mt_last_char(ModalText *t, u32 row);        // the start of the last character, or the start
bool mt_row_blank(ModalText *t, u32 row);       // nothing but blanks
u32 mt_column(ModalText *t, u32 offset);        // in characters from the start of its line
u32 mt_at_column(ModalText *t, u32 row, u32 c); // clamped to the line's end
Str mt_read(ModalText *t, Arena *arena, u32 start, u32 end);

// --- motions on the text ------------------------------------------------------------

u32 mt_word_forward(ModalText *t, u32 offset, bool big);
u32 mt_word_end(ModalText *t, u32 offset, bool big);
u32 mt_word_back(ModalText *t, u32 offset, bool big);
u32 mt_word_end_back(ModalText *t, u32 offset, bool big);
u32 mt_paragraph(ModalText *t, u32 offset, bool forward);
// f t F T: the count-th `ch` on the line; till stops before it (after it, backwards). False when
// there are not that many.
bool mt_find_char(ModalText *t, u32 offset, u32 ch, bool forward, bool till, u32 count,
                  bool ignore_case, u32 *out);
// The bracket at or after offset on its line, and its partner. False when there is none.
bool mt_match_bracket(ModalText *t, u32 offset, u32 *out);

// --- text objects -------------------------------------------------------------------

typedef struct ModalRange {
    u32 start, end; // [start, end)
    bool linewise;
} ModalRange;

// The object named by `ch` around offset (w W s p ( ) b [ ] { } B < > " ' ` t i f), `inner` or
// not. False when there is none there.
bool modal_text_object(Modal *m, u32 offset, u32 ch, bool inner, u32 count, ModalRange *out);

// --- registers ----------------------------------------------------------------------

typedef struct ModalReg {
    ByteBuf text;
    bool linewise;
} ModalReg;

#define MODAL_HISTORY 50

typedef struct ModalHistory {
    char *items[MODAL_HISTORY]; // malloc'd, oldest first
    u32 len;
} ModalHistory;

struct ModalShared {
    ModalHost host;
    ModalOptions options;
    ModalReg regs[64];   // by reg_slot
    ByteBuf last_change; // the keys of the last change, without its count, for `.`
    u32 last_change_count;
    u32 find_kind, find_char; // the last f t F T, for ; and ,
    ByteBuf search;           // the last pattern of / ? * #
    bool search_backward;     // it was ?
    ModalHistory history[2];  // : and / ?
    u32 last_macro;           // the register @@ plays
    ByteBuf sub_replacement;  // of the last :s, for :s and & alone
    bool sub_set;
};

// --- the interpreter of one editor ----------------------------------------------------

typedef Array(Anchor) Anchors;

struct Modal {
    Editor *ed;
    ModalShared *sh;
    u8 flavor; // the flavor the state below belongs to
    ModalMode mode;
    bool started;    // the mode was set from the options once
    ByteBuf pending; // the keys of the command being written
    ByteBuf change;  // the keys of a change still being made (into Insert mode), for `.`
    bool recording_change;
    u32 change_count;     // the count it was made with
    u32 recording;        // the register a macro goes into, or 0
    ByteBuf macro;        // the keys recorded so far
    u32 replaying;        // depth of `.` and @ being played
    bool run_from_visual; // Vim: the command running began in Visual mode
    u32 replayed;         // keys played back since the last key pressed (MODAL_REPLAY_MAX)
    bool replaying_change;

    // The command line: its kind (':' '/' '?'), its text after that, and what waits for it (an
    // operator before a search: d/foo).
    ModalMode before_command;
    u32 command_kind;
    ByteBuf command;
    ByteBuf command_prefix;
    i32 history_at; // -1: not browsing the history

    // Visual mode: where each selection started and where its cursor is (on a character).
    Anchors vtail, vhead;
    ModalMode last_visual; // for gv, with the anchors below
    Anchor gv_tail, gv_head;
    bool gv_set;

    Anchor marks[26];
    u32 marks_set; // bit per mark
    Anchor jump;   // '' and ``: where the last jump left from
    bool jump_set;
    Anchor last_edit; // `.
    bool last_edit_set;

    U32Array goals; // the column j and k keep, per selection; UINT32_MAX for the end of the line
    bool goals_valid;
    u32 view_first, view_last;

    Anchor yank_start, yank_end;
    u64 yank_serial;
    bool yanked;

    u32 insert_count;    // 3ix<Esc> types x three times
    ByteBuf inserted;    // what was typed since entering Insert mode, for the count and ".
    bool insert_group;   // an undo group is open for the Insert mode
    bool insert_one;     // Ctrl+O: one command, then back to Insert mode
    u32 insert_pending;  // Ctrl+R waits for a register
    bool block_insert;   // Vim's I or A on a block: a cursor per row until Insert mode ends
    bool insert_lines;   // o and O: a count repeats the text on lines of its own
    bool repeatable;     // set by a command that changes the text
    bool keep_column;    // set by j k and the like, so the goals stay
    bool stay_inclusive; // Helix: the selection's cursor stays where the command put it
};

// Whether a key is one of the ASCII characters of set (keys above ASCII never are).
static inline bool key_in(u32 key, const char *set) {
    for (; *set; set++)
        if ((u32)(u8)*set == key) return true;
    return false;
}

// Parse results of a command's keys.
typedef enum ModalParse { PARSE_WAIT, PARSE_DONE, PARSE_BAD } ModalParse;

// modal.c
// Around the run of one complete command: one undo step (left open when it enters Insert
// mode), the goal columns, the keys kept for `.`, the cursor kept on a character.
void modal_run_begin(Modal *m);
void modal_run_end(Modal *m, u32 count);
void modal_message(Modal *m, const char *fmt, ...) WYE_PRINTF(2, 3);
void modal_action(Modal *m, const char *name);
void modal_enter_mode(Modal *m, ModalMode mode);
void modal_enter_insert(Modal *m, u32 count);
void modal_feed(Modal *m, u32 key);
void modal_replay(Modal *m, Str keys);
void modal_set_jump(Modal *m);
// The selections as offsets, the primary's index in *primary.
u32 modal_sels(Modal *m, SelRange *out, u32 cap, u32 *primary);
void modal_set_cursors(Modal *m, const u32 *offsets, u32 count, u32 primary);
// Normal mode: no cursor after the last character of a line that has one.
void modal_clamp_cursors(Modal *m);
// A regular expression unless the options ask for literal search; case counts when the pattern
// has a capital letter.
u32 modal_search_flags(const Modal *m, Str pattern);
// Whether `"` followed by this key names a register.
bool modal_register_name(u32 name);
// Writes a register as a yank or a delete does: the unnamed register, the numbered ones, and the
// clipboard when the options say so. `reg` is the one asked for with ", or 0.
void modal_store(Modal *m, u32 reg, Str text, bool linewise, bool yank);
// The text p puts: from `reg`, or the unnamed register (the clipboard when the options say so).
bool modal_fetch(Modal *m, u32 reg, Arena *arena, Str *text, bool *linewise);
void modal_note_yank(Modal *m, u32 start, u32 end);
// Replaces ranges (sorted, not overlapping) as one edit; the cursors go where `at` says, as
// offsets in the text after the edit.
void modal_replace(Modal *m, const Replacement *r, u32 count);
// Text of several ranges, joined by line breaks.
Str modal_join_ranges(Modal *m, Arena *arena, const ModalRange *r, u32 count);
// Searching: sets the editor's search to the last pattern; the next match from offset.
bool modal_search_apply(Modal *m);
bool modal_search_next(Modal *m, u32 offset, bool backward, u32 count, u32 *start, u32 *end);
bool modal_search_set(Modal *m, Str pattern, bool backward);
void modal_history_add(Modal *m, u32 kind, Str line);
// Applies the case change of an operator to ranges.
void modal_change_case(Modal *m, const ModalRange *r, u32 count, TextCase c);
void modal_indent_rows(Modal *m, u32 first, u32 last, bool outdent, u32 times);
void modal_toggle_comment(Modal *m, u32 first, u32 last);
bool modal_increment(Modal *m, i64 delta);
void modal_paste(Modal *m, u32 reg, bool before, u32 count, bool cursor_after);
// Puts the text of the selections (Visual or Helix) in place of each.
void modal_replace_selections_with(Modal *m, const ModalRange *r, u32 count, Str text);

// modal_vim.c
ModalParse vim_step(Modal *m);
void vim_visual_update(Modal *m);
void vim_visual_from_editor(Modal *m, ModalMode kind);
// modal_helix.c
ModalParse helix_step(Modal *m);
// The answer of a Helix prompt: s selects the matches inside the selections, S splits them at
// the matches, K keeps those that match, Alt-K those that do not.
void helix_prompt(Modal *m, u32 kind, Str line);
// modal_ex.c
void modal_ex(Modal *m, Str line);

// Decoding the keys of the pending buffer.
u32 modal_keys(Str s, u32 *out, u32 cap);

#endif
