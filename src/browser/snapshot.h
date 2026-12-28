// browser/snapshot: a page as an agent reads it. Headless.
//
// The agent does not click at pixels. It is given the page's accessibility tree (what
// Accessibility.getFullAXTree answers) as indented text, one line for each element that has a
// role and a name or a value, each with a reference it can name in its next call:
//
//   page "Sign in" https://example.test/login
//     heading "Sign in" [e1] level=1
//     textbox "Email" [e2] value=""
//     textbox "Password" [e3] protected
//     checkbox "Remember me" [e4] unchecked
//     button "Sign in" [e5]
//     link "Forgot your password?" [e6] -> /reset
//
// A reference stands for one node of one document (its backend node id), for as long as that
// document is the page: the same element keeps its reference from one snapshot to the next,
// and when the page goes to another document every reference given before stops meaning
// anything (snapshot_refs_reset) and none is given again. A reference that is not known is
// refused; it never names another element.
//
// The value of a protected field (a password, a card number, a one-time code: found in the
// document, snapshot_protected) is never written. A snapshot is cut at its bound with a line
// that says so.
//
// The tree and the document come from a page: hostile input. Names are quoted and made one
// line, depth and size are bounded, a tree that loops is walked once.
#ifndef WYE_BROWSER_SNAPSHOT_H
#define WYE_BROWSER_SNAPSHOT_H

#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/map.h"
#include "base/str.h"

#define SNAPSHOT_MAX KB(64)       // bytes of a snapshot
#define SNAPSHOT_NAME_MAX 200     // bytes of a name or a value in it
#define SNAPSHOT_REFS_MAX 20000   // references one document can have
#define SNAPSHOT_NODES_MAX 200000 // nodes of a tree that are looked at
#define SNAPSHOT_DEPTH_MAX 40     // levels of indentation

// The references of one page.
typedef struct SnapshotRefs {
    Array(u32) nodes; // reference base+i+1 is backend node nodes[i]
    Map by_node;      // backend node -> index
    u32 base;         // references up to this one are of documents that are gone
} SnapshotRefs;

// The page is another document: every reference given so far is forgotten.
void snapshot_refs_reset(SnapshotRefs *refs);
void snapshot_refs_free(SnapshotRefs *refs);
// The backend node a reference ("e12", as the agent wrote it) stands for. False for one that
// is not a reference of this document.
bool snapshot_ref_node(const SnapshotRefs *refs, Str ref, u32 *node);
// The reference of a node, given now if it had none: 0 when there are no more to give.
u32 snapshot_ref_of(SnapshotRefs *refs, u32 node);

// The backend node ids of the fields whose value is not to be shown, from what
// DOM.getDocument answers with depth -1 and pierce (the "root" of its result). In arena.
u32 snapshot_protected(Arena *arena, const JsonValue *document, u32 **nodes);

typedef struct SnapshotOptions {
    Str title, url;       // of the page, for the first line
    u32 root;             // only the subtree of this backend node; 0: the whole page
    const u32 *protected; // from snapshot_protected
    u32 protected_count;
    usize max; // bytes; 0: SNAPSHOT_MAX
} SnapshotOptions;

// The tree as text, in arena. `nodes` is the "nodes" of Accessibility.getFullAXTree's result.
// False, with why, when it is no tree or `root` is not in it.
bool snapshot_text(Arena *arena, const JsonValue *nodes, const SnapshotOptions *o,
                   SnapshotRefs *refs, Str *text, const char **error);

// A name as a snapshot writes it: between quotes, one line, cut at SNAPSHOT_NAME_MAX.
Str snapshot_quote(Arena *arena, Str name);

#endif
