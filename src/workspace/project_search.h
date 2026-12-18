// workspace/project_search: looks for text in every file of a project, on the
// thread pool. Results come in the order of the files.
#ifndef WYE_PROJECT_SEARCH_H
#define WYE_PROJECT_SEARCH_H

#include "base/pool.h"
#include "text/document.h"
#include "text/search.h"
#include "workspace/project.h"

#define PSEARCH_MAX_HITS 10000
#define PSEARCH_MAX_FILE MB(8)

typedef struct ProjectSearch ProjectSearch;

// Text of an open file: searched instead of what is on disk.
typedef struct OpenText {
    Str path; // relative to the project
    Rope text;
} OpenText;

typedef struct FileHits {
    Str path;        // absolute, valid until psearch_free
    Document *doc;   // the file, loaded: the caller's from now on. NULL for an open file
    SearchHits hits; // the caller frees them
} FileHits;

// `files` limits the search: globs separated by commas or spaces, as in
// .gitignore; with a ! in front, files to leave out. Takes over `search`.
// Files are read as documents are, with `fallback` for bytes of no known encoding (see
// doc_open_as). Binary files and very large ones are skipped.
ProjectSearch *psearch_start(ThreadPool *pool, const ProjectSnapshot *project, Search *search,
                             Str files, const OpenText *open, u32 open_count, Encoding fallback);
// The next file with matches. False when there is none yet, or no more.
bool psearch_next(ProjectSearch *ps, FileHits *out);
bool psearch_done(const ProjectSearch *ps);
// Stops it, if it is still running.
void psearch_free(ProjectSearch *ps);
// Whether a path passes such a list of globs (for tests).
bool psearch_wants(Str files, Str path);

#endif
