// workspace/review: what a review compares, the files git lists for it, and what is kept about
// it between runs: which changes were read, the comments, and the guide.
//
// The functions that run git block and belong on the thread pool. Everything git or a model
// says is untrusted: the parsers return failure, or leave out what does not fit, rather than
// assert. The application turns the lines kept here into anchors as long as the review is open.
//
//   ReviewBase base;
//   review_base_parse(S("main"), &base);            // where HEAD and main parted
//   ReviewSides sides;
//   review_resolve(arena, top, &base, &sides, &error);
//   ReviewFile *files;
//   u32 n = review_list(arena, top, &sides, false, &files, &total, &error);
#ifndef WYE_REVIEW_H
#define WYE_REVIEW_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

// Beyond these a review says what it left out instead of showing it.
#define REVIEW_MAX_FILES 300
#define REVIEW_MAX_FILE_BYTES MB(4)

// --- what is compared ---------------------------------------------------------------------

typedef enum ReviewBaseKind {
    REVIEW_HEAD,       // the last commit against the working tree: what the project diff was
    REVIEW_INDEX,      // the index against the working tree: what is not staged
    REVIEW_MERGE_BASE, // where HEAD and a ref parted, against the working tree
    REVIEW_COMMIT,     // one commit against its first parent: "REV^!"
    REVIEW_RANGE,      // "A..B", B against A; "A...B", B against where they parted
} ReviewBaseKind;

typedef struct ReviewBase {
    ReviewBaseKind kind;
    char a[200], b[200]; // the refs as written
    bool symmetric;      // "A...B"
} ReviewBase;

// "head", "index", "REV^!", "A..B", "A...B", or a ref (a branch, a tag, a commit), which is
// compared from where it and HEAD parted. Refuses what git would take for an option, blanks,
// control characters and refs longer than ReviewBase holds.
bool review_base_parse(Str spec, ReviewBase *out);
// The spec again, as review_base_parse reads it: the key under which a review is kept.
void review_base_spec(const ReviewBase *b, char *out, usize cap);

// The two sides of a base as a person names them, each changed on its own: `newer` is the
// branch reviewed, empty for the working tree; `older` is what it is compared with ("head",
// "index" or a ref). One commit ("REV^!") gives REV and an empty older side.
void review_base_sides(const ReviewBase *b, char *newer, usize ncap, char *older, usize ocap);
// The base that compares the two. With the working tree as the newer side, `older` is read as
// review_base_parse reads it, and may not be a range or one commit. With a ref as the newer
// side the base is "OLDER...NEWER" (what NEWER did since it parted from OLDER), or with
// `two_dots` "OLDER..NEWER" (the two tips); "head" and "index" then both stand for HEAD. False
// for a side that is not a plain ref, or when both sides are the same ref.
bool review_base_compose(Str newer, Str older, bool two_dots, ReviewBase *out);

// Both sides as object names.
typedef struct ReviewSides {
    char old_rev[160]; // a commit or a tree; "" with old_index
    char new_rev[160]; // a commit; "" for the working tree
    bool old_index;    // the old side is the index
    char label[200];   // what the old side is, for people: "main (merge base 1a2b3c4)"
} ReviewSides;

// Runs git rev-parse and git merge-base. A repository without a commit compares with the empty
// tree, of the repository's hash function.
bool review_resolve(Arena *arena, const char *dir, const ReviewBase *base, ReviewSides *out,
                    Str *error);
// The branch a review is made against by default: the remote's HEAD, else main, else master.
// Empty when there is none of these.
Str review_default_branch(Arena *arena, const char *dir);

// --- the files ----------------------------------------------------------------------------

typedef struct ReviewFile {
    Str path;           // on the new side
    Str from;           // the old name of a renamed or copied file, else empty
    char status;        // A M D R C T U; files git does not track are A
    u32 added, removed; // lines, from --numstat
    bool binary;
} ReviewFile;

// Output of "git diff --name-status -z -M". Records that do not parse are left out.
u32 review_parse_name_status(Str text, Arena *arena, ReviewFile **out);
// Output of "git diff --numstat -z -M", matched to the files by path.
void review_apply_numstat(Str text, ReviewFile *files, u32 count);
// Runs the two above, and for the working tree adds the files git does not track. At most
// REVIEW_MAX_FILES are returned; *total says how many there were.
u32 review_list(Arena *arena, const char *dir, const ReviewSides *sides, bool ignore_space,
                ReviewFile **out, u32 *total, Str *error);
// The content of a file on one side: false when it is not there (an added or deleted file).
// The working tree is not read here: the editor has it.
bool review_read_side(Arena *arena, const char *dir, const ReviewSides *sides, bool old_side,
                      Str path, Str *out);

// --- what is kept ---------------------------------------------------------------------------

// A change is known by its file and its two texts: reading it again is only asked for when one
// of them changes. 32 hex digits and a terminator.
void review_hunk_key(Str path, Str old_lines, Str new_lines, char out[33]);

typedef struct ReviewReply {
    Str author, text;
    i64 time; // seconds since 1970
} ReviewReply;

typedef struct ReviewComment {
    u64 id;
    Str path;        // relative to the top of the repository
    bool old_side;   // on removed lines, in the old revision
    Str object;      // the revision the lines are in, empty for the working tree
    u32 first, last; // rows, from 0, as of the last save
    Str quote;       // those lines then, to find them again if the file changed meanwhile
    Str author, text;
    i64 time;
    bool resolved;
    // The id the hosting service knows this thread by, 0 for a comment written here. A thread
    // of the service is shown with the others and is never written to the store's file.
    u64 host;
    ReviewReply *replies;
    u32 reply_count;
} ReviewComment;

typedef struct ReviewStep {
    Str title, body;
    char (*hunks)[33]; // keys of the changes it covers
    u32 hunk_count;
} ReviewStep;

typedef struct ReviewGuide {
    ReviewStep *steps;
    u32 step_count;
    bool from_model; // else grouped by folder
} ReviewGuide;

typedef struct ReviewStore {
    Arena *arena;
    Array(char *) reviewed; // hunk keys, in the arena
    Array(char *) paths;    // files once marked reviewed: their header says when that ended
    Array(ReviewComment) comments;
    u64 next_id;
    ReviewGuide guide;
    char guide_diff[33]; // the diff the guide was made for: review_diff_key
} ReviewStore;

void review_store_init(ReviewStore *s);
void review_store_free(ReviewStore *s);
// Replaces what s holds with a stored review. A file that does not parse, or holds values of
// the wrong types, leaves s empty and returns false: it is not trusted in part.
bool review_store_load(ReviewStore *s, Str json);
void review_store_write(const ReviewStore *s, ByteBuf *out);
// <data>/review/<hash of the repository and the base>.json
Str review_store_path(Arena *arena, Str data_dir, Str repo_top, Str base_spec);

bool review_is_reviewed(const ReviewStore *s, const char *key);
void review_set_reviewed(ReviewStore *s, const char *key, bool on);
bool review_path_marked(const ReviewStore *s, Str path);
void review_mark_path(ReviewStore *s, Str path, bool on);
// Keys no longer in the review are dropped, so the file does not grow forever.
void review_keep_only(ReviewStore *s, char (*keys)[33], u32 count);

// Copies the strings into the store. Returns the comment's place.
ReviewComment *review_add_comment(ReviewStore *s, const ReviewComment *c);
void review_add_reply(ReviewStore *s, ReviewComment *c, Str author, Str text, i64 time);
ReviewComment *review_find_comment(ReviewStore *s, u64 id);
void review_remove_comment(ReviewStore *s, u64 id);
// Removes the threads of the hosting service, before they are given again.
void review_remove_host_comments(ReviewStore *s);
// Sets text in the store's arena.
Str review_store_str(ReviewStore *s, Str text);

// The comments as a Markdown checklist, one item a comment with its file and lines, replies
// below it: what can be pasted into a pull request or given to an agent.
void review_comments_markdown(const ReviewStore *s, Str title, bool unresolved_only, ByteBuf *out);

// --- the guide ------------------------------------------------------------------------------

// A change as the guide's model sees it.
typedef struct ReviewGuideHunk {
    Str path;
    u32 old_start, old_count, new_start, new_count; // rows from 0
    Str lines;                                      // "-old\n+new\n"
    char key[33];
} ReviewGuideHunk;

// A key for the whole diff: the guide is made again when it changes.
void review_diff_key(const ReviewGuideHunk *h, u32 n, char out[33]);
// What the model is asked. Changes beyond `budget` bytes are named with their counts only.
void review_guide_prompt(const ReviewGuideHunk *h, u32 n, usize budget, Arena *arena, Str *system,
                         Str *user);
// The model's answer: {"steps": [{"title", "body", "hunks": ["H1", ...]}]}, maybe in a code
// fence. Names of changes that do not exist are dropped, a change claimed twice stays in the
// first step, steps left empty are dropped, and changes no step claimed go to a last step,
// "Other changes". False when there is no such object, or no step with a title.
bool review_parse_guide(Str answer, const ReviewGuideHunk *h, u32 n, Arena *arena, ReviewGuide *out,
                        Str *error);
// Without a model: one step a folder, in the order of the files.
void review_guide_by_folder(const ReviewGuideHunk *h, u32 n, Arena *arena, ReviewGuide *out);
// The guide as kept in a store, and back. Steps refer to changes by key.
void review_guide_copy(ReviewStore *s, const ReviewGuide *g, const char *diff_key);

#endif
