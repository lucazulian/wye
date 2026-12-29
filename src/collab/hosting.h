// collab/hosting: what a host needs around a session.
//
//   Hosting      where guests connect: a relay somewhere, or one started
//                here that listens for them directly (a LAN, a server one
//                reaches by itself, the tests)
//   ProjectHost  a folder offered without a window: its files, documents
//                and language servers, as the callbacks a session wants.
//                wye-host is this and a loop.
#ifndef WYE_HOSTING_H
#define WYE_HOSTING_H

#include "collab/relay.h"
#include "collab/session.h"

typedef struct Hosting {
    Relay *relay;               // our own, when listening directly
    Invitation invitation;      // for the session: where this side connects
    char shown[INVITATION_MAX]; // for the guests
} Hosting;

// relay_address is "host:port", or NULL to listen on listen_port (0: any) of
// every interface. Makes a new room and a new secret. False with a reason.
bool hosting_start(Hosting *h, const char *relay_address, u16 listen_port, char *error, usize cap);
void hosting_stop(Hosting *h);

typedef struct ProjectHost ProjectHost;

// NULL when the folder cannot be read. With `servers`, language servers found
// in PATH are started for the files guests open.
ProjectHost *project_host_new(const char *root, bool servers);
void project_host_free(ProjectHost *p);
SessionHostOps project_host_ops(ProjectHost *p);
const char *project_host_root(const ProjectHost *p);
// Once per loop: language servers, files changed on disk, and (every few
// seconds) the list of files, given to the session when it changed.
void project_host_tick(ProjectHost *p, Session *s);
// Sends the list now.
void project_host_publish(ProjectHost *p, Session *s);
// What became of the documents that had unsaved changes.
typedef struct HostSaved {
    u32 saved; // written to their files
    u32 kept;  // not written; the text is kept for the next Wye on the folder
    u32 lost;  // not written, and the text could not be kept
} HostSaved;
// Writes every document with unsaved changes, as a guest's save does: never over a file
// that changed on disk meanwhile. The text of one that is not written is kept in `keep_dir`
// as workspace/hot_exit keeps the unsaved texts of a project (the folder hot_exit_dir names
// is where a Wye that opens the project looks), unless a text is kept there for the file
// already; an empty `keep_dir` keeps nothing. Each file not written is told on stderr.
HostSaved project_host_save_all(ProjectHost *p, Str keep_dir);
// The buffer of a file, opened and kept if need be (tests type as the host).
Buffer *project_host_buffer(ProjectHost *p, const char *path);

#endif
