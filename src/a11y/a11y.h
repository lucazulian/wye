// a11y: what a screen reader is told about a window, without the window. One tree per
// window, made again each frame by the code that draws it: a node per control, list, row,
// tab or text, with a role, a label, a value, a state, its rectangle in points and the
// actions it takes.
//
// A frame begins with a11y_tree_clear; the drawing code then declares nodes with a11y_add
// (children of the node on top of a11y_push's stack). a11y_diff compares the last frame's tree
// with the new one and says what changed, which the platform layer turns into the system's
// notifications. Requests from the screen reader come from another process, against a tree it
// saw earlier: a11y_request_resolve checks them against the current tree and refuses what no
// longer fits, rather than trusting them.
//
// A text node (an editor, a field, a terminal) holds no copy of its text: an O(1) clone of the
// rope, and answers questions about it in the units the system counts in (UTF-16 code units
// on macOS, code points for AT-SPI) at a cost that does not depend on the size of the text.
#ifndef WYE_A11Y_H
#define WYE_A11Y_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/map.h"
#include "base/str.h"
#include "text/rope.h"

typedef enum A11yRole {
    A11Y_GROUP,
    A11Y_WINDOW,
    A11Y_BUTTON,
    A11Y_CHECKBOX,
    A11Y_TEXT_FIELD,
    A11Y_TEXT_AREA,
    A11Y_LIST,
    A11Y_LIST_ITEM,
    A11Y_TREE,
    A11Y_TREE_ITEM,
    A11Y_TAB,
    A11Y_TAB_LIST,
    A11Y_TABLE,
    A11Y_ROW,
    A11Y_CELL,
    A11Y_MENU,
    A11Y_MENU_ITEM,
    A11Y_DIALOG,
    A11Y_STATIC_TEXT,
    A11Y_IMAGE,
    A11Y_ROLE_COUNT
} A11yRole;

// "button", "tree item"...: for tests and Accessibility Help.
extern const char *const k_a11y_roles[A11Y_ROLE_COUNT];

enum {
    A11Y_FOCUSED = 1 << 0,
    A11Y_SELECTED = 1 << 1,
    A11Y_EXPANDED = 1 << 2,
    A11Y_COLLAPSED = 1 << 3, // can be expanded, and is not
    A11Y_CHECKED = 1 << 4,
    A11Y_MIXED = 1 << 5, // a checkbox partly checked
    A11Y_DISABLED = 1 << 6,
    A11Y_BUSY = 1 << 7,
    A11Y_READ_ONLY = 1 << 8,
    A11Y_MODAL = 1 << 9, // a dialog, a menu or a picker: what is outside it is not reachable
};

// What a node can be asked to do.
enum {
    A11Y_PRESS = 1 << 0,
    A11Y_FOCUS = 1 << 1,
    A11Y_SET_SELECTION = 1 << 2, // text: where the cursor is
    A11Y_SET_VALUE = 1 << 3,     // text: replaced as a whole (a field)
    A11Y_SHOW_MENU = 1 << 4,
    A11Y_SCROLL_TO = 1 << 5,
};

typedef struct A11yRect {
    f32 x, y, w, h; // points, from the top left of the window's content
} A11yRect;

typedef struct A11yNode {
    u64 id;     // stable from frame to frame for the same thing; never 0
    u64 parent; // 0 for the root
    u32 order;  // place among its parent's children, from 0
    u8 role;    // A11yRole
    u16 state;
    u16 actions;
    A11yRect rect;
    // In the tree's arena. `shortcut` is the key that does the same ("⌘S").
    Str label, value, description, shortcut;
    // Where a press goes: a named action, or empty for a click in the middle of rect.
    Str action;
    u32 level;        // tree items: depth from 1; 0 for none
    u32 index, count; // a row of a list that shows a few of many: 3 of 17, from 1; 0 for none
    u32 row, column;  // cells: from 1; 0 for none
    i32 text;         // index into the tree's texts, or -1
} A11yNode;

// Where each visible line starts on screen, so that a range of text has a rectangle.
typedef struct A11yLineSpot {
    u32 line; // in the text, from 0
    f32 y;    // top, points
    f32 x;    // left of its first column, points (a soft-wrapped line continues below)
} A11yLineSpot;

typedef struct A11yText {
    Rope rope;           // a clone, owned by the tree
    u32 anchor, head;    // the primary selection, bytes; head is where the cursor is
    u32 cursors;         // how many there are
    f32 line_h, cell_w;  // points
    u32 tab_width;       // columns
    A11yLineSpot *spots; // in the tree's arena, by line
    u32 spot_count;
    u64 edits;         // a count that changes with the text (the buffer's edits)
    u32 edit_at;       // where the last edit was, bytes, when `edits` changed by one
    u32 edit_removed;  // bytes it removed
    u32 edit_inserted; // bytes it inserted
} A11yText;

typedef struct A11yTree {
    Arena *arena;
    Array(A11yNode) nodes; // in the order they were declared: a parent before its children
    Array(A11yText) texts;
    Map index; // id -> node index
    u64 focus; // the node that has the keyboard, 0 for none
    // While it is built: the parents, and how many children each has so far.
    u64 stack[32];
    u32 children[32];
    u32 roots; // children of the root so far
    u32 depth;
    u32 overflow; // pushes beyond the stack, ignored
} A11yTree;

A11yTree *a11y_tree_new(void);
void a11y_tree_free(A11yTree *t);
// Empties the tree for a new frame; the arena is reset.
void a11y_tree_clear(A11yTree *t);

// An id derived from what a node stands for: its scope's id and a key (a path, a label, an
// action) or a number. Never 0.
u64 a11y_id(u64 scope, Str key);
u64 a11y_id_n(u64 scope, u64 n);

// Adds a node under the top of the stack; label is copied. An id already in the tree is
// mixed with a count until it is unique, so the second of two buttons with one label keeps
// its id from frame to frame as long as the order holds. Returns the node, valid until the
// next a11y_add.
A11yNode *a11y_add(A11yTree *t, u64 id, A11yRole role, Str label, A11yRect rect);
// The node just added becomes the parent of what follows, until a11y_pop.
void a11y_push(A11yTree *t, u64 id);
void a11y_pop(A11yTree *t);
// The id of the node on top of the stack (0: the root).
u64 a11y_scope(const A11yTree *t);
// Copies a string into the tree's arena.
Str a11y_str(A11yTree *t, Str s);
// Gives a node a text: the rope is cloned. Returns the text, to fill in.
A11yText *a11y_set_text(A11yTree *t, A11yNode *node, const Rope *rope);

const A11yNode *a11y_find(const A11yTree *t, u64 id);
// The node whose rectangle holds the point, deepest first; NULL for none.
const A11yNode *a11y_hit(const A11yTree *t, f32 x, f32 y);
// Whether `id` is `ancestor` or below it.
bool a11y_is_below(const A11yTree *t, u64 id, u64 ancestor);
// Whether a node can be pressed or focused, which is what a person moves between.
bool a11y_actionable(const A11yNode *n);
// The nodes that can be pressed or focused and have no label: what a screen reader would
// read as "button" and nothing else. Their ids in `out`, at most cap; returns the count.
u32 a11y_unlabeled(const A11yTree *t, u64 *out, u32 cap);

// --- comparing two frames ---------------------------------------------------------------

typedef enum A11yEventKind {
    A11Y_EV_ADDED,
    A11Y_EV_REMOVED,
    A11Y_EV_CHANGED,
    A11Y_EV_FOCUS, // the keyboard moved to `id` (0: nowhere)
} A11yEventKind;

// What changed in a node.
enum {
    A11Y_CH_LABEL = 1 << 0,
    A11Y_CH_VALUE = 1 << 1,
    A11Y_CH_STATE = 1 << 2,
    A11Y_CH_RECT = 1 << 3,
    A11Y_CH_PLACE = 1 << 4,     // parent or order
    A11Y_CH_SELECTION = 1 << 5, // a text's cursor
    A11Y_CH_TEXT = 1 << 6,      // a text's content
    A11Y_CH_OTHER = 1 << 7,     // anything else: role, actions, level, index, shortcut...
};

typedef struct A11yEvent {
    u8 kind; // A11yEventKind
    u32 changes;
    u64 id;
    // ADDED and CHANGED: the node as it is now, and its text (NULL for none), both pointing
    // into the new tree.
    const A11yNode *node;
    const A11yText *text;
} A11yEvent;

typedef Array(A11yEvent) A11yEvents;

// Appends to `out` what turns `old` into `now`: removals first, then additions and changes
// in the order of `now`, then the focus when it moved. Pure.
void a11y_diff(const A11yTree *old, const A11yTree *now, A11yEvents *out);
// Applies events to a copy of the old tree; with a11y_diff's events the result equals the new
// tree (a11y_tree_equal). For tests.
void a11y_apply(A11yTree *t, const A11yEvent *events, u32 count);
// Same nodes (by id, every field compared), same texts, same focus.
bool a11y_tree_equal(const A11yTree *a, const A11yTree *b);

// --- text -----------------------------------------------------------------------------

typedef enum A11yUnits {
    A11Y_UTF16, // macOS
    A11Y_CHARS, // code points: AT-SPI
} A11yUnits;

// What a request for the whole value of a text returns at most: a longer text gives its
// first A11Y_VALUE_MAX bytes, cut at the end of a line, so that offsets still agree.
#define A11Y_VALUE_MAX (1u << 20)
// What one request for a range returns at most, in bytes.
#define A11Y_RANGE_MAX (256u << 10)

u32 a11y_text_length(const A11yText *x, A11yUnits units);
// Units <-> bytes, clamped: units past the end are the end, bytes inside a code point move
// back to its start.
u32 a11y_text_to_bytes(const A11yText *x, A11yUnits units, u32 index);
u32 a11y_text_to_units(const A11yText *x, A11yUnits units, u32 bytes);
// The text of [start, start + len), in units, clamped to the text and to A11Y_RANGE_MAX.
Str a11y_text_range(const A11yText *x, A11yUnits units, u32 start, u32 len, Arena *arena);
// The whole value, as A11Y_VALUE_MAX says.
Str a11y_text_value(const A11yText *x, Arena *arena);
// The line (from 0) of a unit index, and the range of a line in units, its '\n' included.
u32 a11y_text_line_of(const A11yText *x, A11yUnits units, u32 index);
void a11y_text_line_range(const A11yText *x, A11yUnits units, u32 line, u32 *start, u32 *len);
u32 a11y_text_line_count(const A11yText *x);
// The selection, in units: start and length.
void a11y_text_selection(const A11yText *x, A11yUnits units, u32 *start, u32 *len);
// The rectangle of a range, in points: its first line's part, as far as it is on screen. An
// empty rectangle when no line of it is.
A11yRect a11y_text_range_rect(const A11yText *x, A11yUnits units, u32 start, u32 len);
// The unit index at a point, the nearest visible line's.
u32 a11y_text_index_at(const A11yText *x, A11yUnits units, f32 px, f32 py);

// --- requests -------------------------------------------------------------------------

typedef enum A11yRequestKind {
    A11Y_REQ_PRESS,
    A11Y_REQ_FOCUS,
    A11Y_REQ_SET_SELECTION, // start, len: units
    A11Y_REQ_SET_VALUE,     // value
    A11Y_REQ_SHOW_MENU,
    A11Y_REQ_SCROLL_TO,
    A11Y_REQ_COUNT
} A11yRequestKind;

typedef struct A11yRequest {
    u8 kind;
    u64 id;
    u32 start, len; // units
    Str value;
} A11yRequest;

// A request as the current tree takes it: the node it is for, the action and a range in
// bytes of its text.
typedef struct A11yResolved {
    u8 kind;
    const A11yNode *node;
    const A11yText *text; // NULL for a node without one
    u32 start, end;       // bytes
    Str value;            // valid UTF-8, or the request is refused
} A11yResolved;

// False, with the reason, when the node is gone, does not take that action, or the value is
// not text; ranges are clamped rather than refused.
bool a11y_request_resolve(const A11yTree *t, A11yUnits units, const A11yRequest *req,
                          A11yResolved *out, const char **why);

#endif
