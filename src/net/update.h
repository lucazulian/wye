// net/update: is there a Wye newer than the one that runs? Headless.
//
// Two questions, both asked of the hosting service's API about one repository
// (UPDATE_DEFAULT_API): which release is the latest, compared with this build's version; and
// which commits of the main branch this build's commit does not have. This module writes the
// two addresses and reads the two answers. The request itself is the caller's (net/http.h).
//
// The answers come from outside: what is kept of them is bounded, text loses its control
// characters, and a page's address is kept only when it is https.
#ifndef WYE_UPDATE_H
#define WYE_UPDATE_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

#define UPDATE_DEFAULT_API "https://api.github.com/repos/lucazulian/wye"
#define UPDATE_BRANCH "main"
#define UPDATE_LINES 4         // notes of a release, or commits, kept to be shown
#define UPDATE_BODY_MAX MB(8)  // of an answer; a comparison also lists the files changed
#define UPDATE_VERSION_PARTS 4 // "1.2.3.4" at most
#define UPDATE_COMMITS_MAX 1000000000
#define UPDATE_EVERY_NS (24ull * 3600 * 1000000000ull) // between two questions

typedef struct UpdateVersion {
    u32 part[UPDATE_VERSION_PARTS]; // those not written are 0: "1.2" is 1.2.0.0
} UpdateVersion;

// "0.9.5" or "v0.9.5": one to four numbers of at most nine digits, with dots between them
// and nothing else.
bool update_version_parse(Str text, UpdateVersion *out);
// Negative, 0 or positive as `a` is older than, the same as or newer than `b`.
int update_version_compare(const UpdateVersion *a, const UpdateVersion *b);

typedef struct UpdateLine {
    char mark[12];  // a commit's short name; empty for a note of a release
    char text[120]; // the note, or the first line of the commit's message
} UpdateLine;

// What an answer says.
typedef struct Update {
    bool newer;   // there is something this build does not have
    bool commits; // read from a comparison of commits, not from a release
    // What it is told from the next one by, and skipped by: a release's version without its
    // "v", or the full name of the newest commit.
    char id[72];
    u32 count;     // commits this build does not have; 0 for a release
    char url[512]; // its page
    UpdateLine lines[UPDATE_LINES];
    u32 line_count;
    u32 more; // notes or commits there was no line for
} Update;

// Where the latest release is asked. `api` is the repository in the service's API, without a
// final "/".
Str update_release_address(Arena *arena, Str api);
// Where the commits of the main branch that `commit` lacks are asked. Empty when `commit` is
// not the full name of a commit, as in a build made outside a git checkout.
Str update_commits_address(Arena *arena, Str api, Str commit);

// Reads the answer about the latest release, for a build of version `current`. False when it
// is not such an answer; *out is then not to be used. A draft or a prerelease is never newer.
bool update_read_release(Str json, Str current, Update *out);
// Reads the answer about the commits: how many, and the newest ones, newest first.
bool update_read_commits(Str json, Update *out);

// Whether it is time to ask: nothing was asked yet in this run, or what was asked is not what
// the settings ask for now, or the last question is a day old. Times are of one clock.
bool update_due(bool asked, bool same_channel, u64 asked_ns, u64 now_ns);

// For the status bar: "Wye 0.9.6", "14 commits".
void update_label(const Update *u, char *out, usize cap);
// For a title: "Wye 0.9.6 is available", "14 new commits on main".
void update_title(const Update *u, char *out, usize cap);

#endif
