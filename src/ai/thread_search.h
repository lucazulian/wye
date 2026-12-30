// ai/thread_search: the messages of a project's threads, searched together. An index is filled
// with the threads to search (the open ones as they are now, then the ones kept in the
// project's folder of threads) and asked for the messages that hold some text. Headless.
//
// What is searched is what was said: the person's messages and the agent's answers, as they
// were written. Tool calls, what they produced, thoughts and errors are left out.
#ifndef WYE_AI_THREAD_SEARCH_H
#define WYE_AI_THREAD_SEARCH_H

#include "ai/thread_file.h"

#define THREAD_FOUND_LINE 160 // bytes of a result's line, at most, before what marks a cut

typedef struct ThreadIndex ThreadIndex;

// A message that holds what was searched for.
typedef struct ThreadFound {
    const char *id, *title; // the thread's: the index's own, valid until it changes
    u32 note;               // the message, as a note of the thread's transcript
    NoteKind kind;          // NOTE_USER or NOTE_ASSISTANT (note_is_message)
    i64 at;                 // when it was said, milliseconds since 1970; 0 when not known
    // The line of its first match, without the blanks around it, and cut around the match
    // when it is long: a cut is marked with an ellipsis.
    Str line;
} ThreadFound;

ThreadIndex *thread_index_new(void);
void thread_index_free(ThreadIndex *x);
// Adds the messages of a thread. Nothing is added for a thread that is there already.
void thread_index_add(ThreadIndex *x, const char *id, const char *title, const Transcript *t);
// Adds the threads kept in a folder that are not there yet, the last updated first. A file
// that cannot be read is left out. Returns how many threads it added.
u32 thread_index_add_dir(ThreadIndex *x, const char *dir);
u32 thread_index_threads(const ThreadIndex *x);
// The messages that hold `query`, whatever the case of its letters: one result for each, the
// threads in the order they were added and the last message of each first. `max` at most, in
// the arena. Nothing is found for a query that is empty or only blanks.
u32 thread_index_search(const ThreadIndex *x, Str query, u32 max, Arena *arena, ThreadFound **out);

#endif
