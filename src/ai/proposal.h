// ai/proposal: the comments an agent proposes while it talks about a review. The agent writes
// each one as a block of its answer,
//
//   <wye-comment path="src/a.c" line="12" start="10" side="left">
//   The comment, in Markdown, as the person would write it.
//   </wye-comment>
//
// or <wye-summary>...</wye-summary> for the overall text of the review. Each block becomes a
// numbered proposal the person accepts, discusses or dismisses; a block with id="N" writes
// proposal N again. Headless.
//
// What a model writes is untrusted: a block that does not parse is left as text, a block that
// is never closed is cut off as still being written when it ends the answer and is text when
// another block follows, and every value is bounded.
//
//   ProposalPart *parts;
//   u32 n = proposal_split(arena, said, &parts);
//   ProposalList list = {0};
//   proposal_collect(&list, parts, n, note, ids);
#ifndef WYE_AI_PROPOSAL_H
#define WYE_AI_PROPOSAL_H

#include "base/arena.h"
#include "base/str.h"

#define PROPOSALS_MAX 256         // of one conversation; more are left as text
#define PROPOSAL_PATH_MAX 512     // bytes of a path
#define PROPOSAL_LINE_MAX 9999999 // a line number beyond this is not one

typedef struct Proposal {
    bool summary;    // the overall text of the review, not a comment on lines
    Str path;        // relative to the top of the repository
    u32 first, last; // lines from 1; first == last for one line
    bool left;       // on removed lines, numbered as in the older side
    u32 id;          // id="N" as written, 0 when there was none
    Str text;        // trimmed
} Proposal;

typedef enum ProposalPartKind {
    PROPOSAL_TEXT,       // what the agent says around the blocks
    PROPOSAL_BLOCK,      // a block that parsed
    PROPOSAL_UNFINISHED, // the start of a block that has no end yet: an answer still streaming
} ProposalPartKind;

typedef struct ProposalPart {
    ProposalPartKind kind;
    Str text;   // TEXT: the text; BLOCK, UNFINISHED: the block as written
    Proposal p; // BLOCK
} ProposalPart;

// The parts of what an agent said, in order, in arena. Text between blocks keeps its bytes; a
// block that does not parse (no path, no line, a value out of bounds, an unknown side) stays in
// the text around it. Never more parts than 2 * blocks + 1.
u32 proposal_split(Arena *arena, Str said, ProposalPart **out);

typedef struct ProposalItem {
    Proposal p;
    u32 number;     // from 1, in the order they were first made
    u32 note;       // where it was last written: a note of the transcript
    bool rewritten; // written again since it was first made
} ProposalItem;

// The proposals of a conversation, its answers given in order. The strings point into what
// the parts point into.
typedef struct ProposalList {
    ProposalItem items[PROPOSALS_MAX];
    u32 count;
} ProposalList;

// Adds the blocks of one answer. A block with id="N" of a proposal made before writes it again
// (a summary for a summary, a comment for a comment); any other is the next proposal. ids, when
// not NULL, gets the number each block now has, in the order of the parts that are blocks, 0
// for one that did not fit. Returns how many blocks there were.
u32 proposal_collect(ProposalList *list, const ProposalPart *parts, u32 n, u32 note, u32 *ids);

// The block that proposal_split reads back as p, in arena: path and text are written as they
// are, so a path with a quote or a line break does not come back.
Str proposal_format(Arena *arena, const Proposal *p);
// Where it is, for people: "src/a.c:10-12", "src/a.c:40 (removed lines)", "the summary".
Str proposal_where(Arena *arena, const Proposal *p);

// What an agent is told about proposals, for the start of a conversation about a review.
// `pull`: the review is of a pull request, whose comments go to its hosting service.
const char *proposal_brief(bool pull);

#endif
