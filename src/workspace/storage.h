// workspace/storage: the files Wye writes for itself and can do without, how much of the disk
// they take, and their removal.
//
// What may be removed is a closed list of places (k_places in storage.c), each of a kind a
// person can choose. Everything else in the two folders is left alone, whatever its name:
// settings, sessions and unsaved texts, agent threads and their worktrees, sign-ins, reviews,
// dictionaries. A new kind of file is therefore kept until a row says otherwise.
//
//   StorageDirs dirs = {config_dir(arena), config_data_dir(arena)};
//   u64 bytes[STORAGE_KINDS];
//   storage_measure(&dirs, bytes);
//   StorageCleaned done;
//   storage_clean(&dirs, 1u << STORAGE_LOGS, &done);
//
// Both block, and are meant for the thread pool.
#ifndef WYE_WORKSPACE_STORAGE_H
#define WYE_WORKSPACE_STORAGE_H

#include "base/base.h"
#include "base/str.h"

typedef enum StorageKind {
    STORAGE_RECENT,    // the list of recent projects
    STORAGE_LOGS,      // logs of language servers, crash and hang reports
    STORAGE_HISTORY,   // local history: earlier versions of files, undo kept across restarts
    STORAGE_DOWNLOADS, // language servers, agents, models and the programs that run them
    STORAGE_KINDS,
} StorageKind;
#define STORAGE_ALL ((1u << STORAGE_KINDS) - 1)

typedef struct StorageDirs {
    Str config, data; // config_dir and config_data_dir
} StorageDirs;

// The bytes each kind takes now. What is not there weighs nothing.
void storage_measure(const StorageDirs *dirs, u64 bytes[STORAGE_KINDS]);

typedef struct StorageCleaned {
    u64 removed; // bytes
    u64 in_use;  // bytes of what a program uses or a download is writing: kept
    u32 failed;  // files and folders that could not be removed
} StorageCleaned;
// Removes what is of the kinds in `kinds` (a bit each, 1 << STORAGE_LOGS), but for downloads
// in use: a program that runs from there, a lock held, a file still being written.
void storage_clean(const StorageDirs *dirs, u32 kinds, StorageCleaned *out);

// Whether `bytes` are over a limit in MB (1024 * 1024 bytes); a limit of 0 is none.
bool storage_over(u64 bytes, f32 limit_mb);

#endif
