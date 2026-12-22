// editor/modal: modal editing, as in Vim or in Helix, on top of an Editor.
//
// A Modal is an interpreter of keys for one Editor. It keeps the mode, the keys of a command
// still being written (a count, a register, an operator waiting for its motion) and, in Visual
// mode, where the selections started. Everything it changes it changes through the Editor:
// every edit is an Operation, every selection is anchored, and a command is one undo step.
//
// What several editors share (the registers, the last search, the last change for `.`, the
// command-line history) is a ModalShared, one per project. What only the application can do
// (save, close a tab, open a file, the clipboard, scroll the view) goes through a ModalHost.
//
// The application gives a key to modal_key and typed text to modal_text, before its own keymap.
// Both return false for what the interpreter leaves alone: the keymap then runs, or the text is
// typed (in Insert mode, where Wye's own typing does the work, with completion and closers).
// Keys are Unicode code points: a typed character is itself, Escape, Enter, Backspace and Tab are
// their ASCII codes, Ctrl+letter is the letter's control code, as Vim writes them in a register,
// and the keys that have no character are the MODAL_KEY_ values below. A sequence of keys is
// therefore UTF-8 text: a macro is a register's text, and `.` keeps the keys of the last change.
#ifndef WYE_MODAL_H
#define WYE_MODAL_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"
#include "editor/editor.h"

#define MODAL_KEY_ESCAPE 0x1bu
#define MODAL_KEY_ENTER 0x0du
#define MODAL_KEY_BACKSPACE 0x08u
#define MODAL_KEY_TAB 0x09u
// Ctrl with a letter, or with one of [ \ ] ^ _ (Ctrl+[ is Escape, as in Vim).
#define MODAL_CTRL(c) ((u32)(c) & 0x1fu)
// Keys without a character, in Unicode's private use area.
enum {
    MODAL_KEY_DELETE = 0xE000,
    MODAL_KEY_LEFT,
    MODAL_KEY_RIGHT,
    MODAL_KEY_UP,
    MODAL_KEY_DOWN,
    MODAL_KEY_HOME,
    MODAL_KEY_END,
    MODAL_KEY_PAGE_UP,
    MODAL_KEY_PAGE_DOWN,
};
// Alt (Option) with a printable ASCII character: Helix binds a few.
#define MODAL_ALT(c) (0xE100u + (u32)(c))
#define MODAL_ALT_FIRST 0xE120u
#define MODAL_ALT_LAST 0xE17Eu

typedef enum ModalFlavor { MODAL_FLAVOR_VIM, MODAL_FLAVOR_HELIX } ModalFlavor;

typedef enum ModalMode {
    MODAL_NORMAL,
    MODAL_INSERT,
    MODAL_REPLACE,      // Vim's R: typed characters replace those under the cursor
    MODAL_VISUAL,       // Vim: characterwise
    MODAL_VISUAL_LINE,  // Vim: whole lines
    MODAL_VISUAL_BLOCK, // Vim: a rectangle
    MODAL_OPERATOR,     // Vim: an operator waits for its motion
    MODAL_SELECT,       // Helix: motions extend the selections
    MODAL_COMMAND,      // a command line (: / ?) is being written
} ModalMode;

// Whether the unnamed register is the system clipboard.
typedef enum ModalClipboard {
    MODAL_CLIPBOARD_ALWAYS,  // every yank and delete goes there, and p reads it
    MODAL_CLIPBOARD_NEVER,   // only the + and * registers are the clipboard
    MODAL_CLIPBOARD_ON_YANK, // yanks go there too, deletes and p stay in the registers
} ModalClipboard;

typedef struct ModalOptions {
    u8 flavor;              // ModalFlavor
    u8 clipboard;           // ModalClipboard
    bool start_in_insert;   // an editor met for the first time starts in Insert mode
    bool smartcase_find;    // f t F T ignore case when the character typed is lowercase
    bool literal_search;    // / and ? look for the text as written, not a regular expression
    bool substitute_global; // :s replaces every match of a line without the g flag
} ModalOptions;

// Where zz, zt and zb (Helix: zz zt zb in view mode) put the cursor's line.
typedef enum ModalScroll { MODAL_SCROLL_TOP, MODAL_SCROLL_CENTER, MODAL_SCROLL_BOTTOM } ModalScroll;

// What the application does for the interpreter. Every member may be NULL.
typedef struct ModalHost {
    void *user;
    // Runs a named action of the application ("save", "close-tab", "split-right"). It may close
    // the editor, so the application runs it once the key has been handled, in the order asked.
    void (*action)(void *user, const char *name);
    // Opens a file, as written after :e (relative to the project).
    void (*open)(void *user, Str path);
    // A line for the status bar: an error, or what a command reports.
    void (*message)(void *user, Str text);
    void (*clipboard_set)(void *user, Str text);
    Str (*clipboard_get)(void *user, Arena *arena);
    // The line comment of the editor's language ("//", "#"), or empty when it has none.
    Str (*line_comment)(void *user, Arena *arena);
    void (*scroll)(void *user, ModalScroll where);
} ModalHost;

typedef struct ModalShared ModalShared;
typedef struct Modal Modal;

ModalShared *modal_shared_new(void);
void modal_shared_free(ModalShared *s);
void modal_shared_set_host(ModalShared *s, const ModalHost *host);
void modal_shared_set_options(ModalShared *s, ModalOptions options);
ModalOptions modal_shared_options(const ModalShared *s);
// The text of a register ('a' to 'z', '0' to '9', '"', '-', '.', ':', '/'), and whether it
// holds whole lines. False for a register that is empty or does not exist.
bool modal_register(const ModalShared *s, u32 name, Str *text, bool *linewise);
// Sets a register, as a yank into it would (a capital letter appends).
void modal_set_register(ModalShared *s, u32 name, Str text, bool linewise);

// The editor is not owned and must outlive the Modal.
Modal *modal_new(Editor *ed, ModalShared *shared);
void modal_free(Modal *m);
Editor *modal_editor(const Modal *m);

// The buffer rows that the view shows, first and last: for H, M and L (Helix: gt, gc, gb).
void modal_set_view(Modal *m, u32 first_row, u32 last_row);

// A key (see the top of this file). True when the interpreter took it.
bool modal_key(Modal *m, u32 key);
// Typed text, one or more characters. False in Insert mode after noting it for `.` and macros:
// the caller then types it as usual. In every other mode the characters are keys.
bool modal_text(Modal *m, Str text);
// The selections changed outside the interpreter (the mouse, an action): Vim enters Visual
// mode when text got selected, and leaves it when none is.
void modal_sync(Modal *m);
// Leaves whatever is pending and enters a mode: MODAL_NORMAL or MODAL_INSERT.
void modal_set_mode(Modal *m, ModalMode mode);

ModalMode modal_mode(const Modal *m);
ModalFlavor modal_flavor(const Modal *m);
// How the status bar names a mode: "NORMAL", "INSERT", "VISUAL", "V-LINE"... (Vim) or
// "NOR", "INS", "SEL" (Helix).
const char *modal_mode_name(ModalFlavor flavor, ModalMode mode);
// The keys of a command still being written ("2d", "\"a", "g"), as text to show; empty when
// none. In MODAL_COMMAND it is the command line: ":%s/a/b", "/word".
Str modal_pending(const Modal *m, Arena *arena);
// The register a macro is being recorded into, or 0.
u32 modal_recording(const Modal *m);
// The text last yanked, for a moment's highlight: its range now, and a number that changes with
// every yank. False when nothing was yanked in this editor.
bool modal_last_yank(const Modal *m, u32 *start, u32 *end, u64 *serial);
// Where the cursor of selection `index` is: on a character in Vim's Visual mode (in its column
// in Visual line mode) and on the last character of a selection in Helix, rather than after
// the selection; elsewhere the selection's head.
u32 modal_cursor(const Modal *m, u32 index);

#endif
