// browser/browser: one browser of the Chromium family and its pages, driven for an agent.
// Headless.
//
// The browser is a program on the person's machine (Chrome, Chromium, Edge, Brave), started as
// a child with no window of its own (--headless=new), a profile of its own in a folder Wye
// gives it (never the person's), its own sandbox left on, and the DevTools Protocol on a pipe
// (browser/cdp.h): no port is opened, so nothing else on the machine can drive it.
//
// What an agent does with it is a BrowserCall, one for each tool: started with browser_start,
// moved on with browser_poll and browser_op_poll, never blocking. Calls on one browser run one
// after the other. A call may stop to ask the person (browser_op_asking): about a site no rule
// names, a script, a file given to a page, a download.
//
// The rules about sites (browser/site_rules.h) are enforced here, in the browser: every request
// of every page is paused (Fetch.requestPaused) and continued or failed, so a link clicked, a
// redirect and a script's navigation are checked like an address the agent gives. A denied site
// is refused for any request; a site no rule names is asked about when a page goes to it (a
// main-frame navigation) while a call is under way, and refused when a page goes there by
// itself. What the rules say comes from the owner (BrowserHost).
//
// Everything a page says (titles, console messages, dialogs, the tree) is hostile input: it is
// bounded and kept as text for the caller to frame, never acted on.
#ifndef WYE_BROWSER_BROWSER_H
#define WYE_BROWSER_BROWSER_H

#include "base/arena.h"
#include "base/str.h"
#include "browser/site_rules.h"

#define BROWSER_PAGES_MAX 8          // pages of one browser
#define BROWSER_PROCESS_MAX 4        // browsers of one process
#define BROWSER_LOAD_MS 30000        // a page's load is waited for this long
#define BROWSER_WAIT_MS 30000        // the most browser_wait waits
#define BROWSER_CONSOLE_MAX 200      // messages kept between two browser_console
#define BROWSER_EVALUATE_MAX KB(64)  // bytes of a script's value
#define BROWSER_DOWNLOAD_MAX MB(100) // bytes of one download
#define BROWSER_SHOT_SIDE 2000       // pixels on a side of a picture sent to a model
#define BROWSER_SCRIPT_MAX KB(256)   // bytes of a script
#define BROWSER_TEXT_MAX KB(64)      // bytes typed by one call

// What the owner decides.
typedef struct BrowserHost {
    void *user;
    // What the rules and the thread say of an address. For SITE_DENIED, *why (in arena) says
    // it for a model to read.
    SiteVerdict (*verdict)(void *user, Arena *arena, const SiteUrl *u, Str *why);
    // The person said yes to a site for the thread (as site_url_site writes it).
    void (*allow)(void *user, Str site);
    // Called from another thread when there is something to poll for. May be NULL.
    void (*wake)(void *user);
} BrowserHost;

typedef struct BrowserOptions {
    const char *program;  // the browser, as browser_find gives it
    const char *data_dir; // the thread's folder: the profile, the downloads, the log
    u32 width, height;    // of the pages, in points
    u32 load_ms;          // how long a page's load is waited for; 0 is BROWSER_LOAD_MS
    BrowserHost host;
} BrowserOptions;

// The browser to run: `program` when it names one (a path, or a name on the PATH), else the
// first of the known names on the PATH and the known places of this system. False, with what
// to install in `why`, when there is none.
bool browser_find(const char *program, char *path, usize cap, char *why, usize why_cap);

typedef struct Browser Browser;

// Removes a thread's folder (its profile, downloads, pictures and recordings) and everything in
// it, following no link out of it. For a thread that is deleted, with no browser running on it.
void browser_data_remove(const char *data_dir);

// Nothing is started until the first call.
Browser *browser_new(const BrowserOptions *o);
// Ends the browser and everything it started, and frees it. Calls still held must be freed
// first.
void browser_free(Browser *b);
// The pages' size for the next start, and what is given to pages opened from now on.
void browser_set_viewport(Browser *b, u32 width, u32 height);
// Reads what the browser sent and moves every call on.
void browser_poll(Browser *b);
// Whether the program runs.
bool browser_running(const Browser *b);
// Whether a call is under way or waits its turn.
bool browser_busy(const Browser *b);
// While the person has the page: something they did is not yet in what the browser shows.
bool browser_settling(const Browser *b);
// Milliseconds since a call last ended or the person last touched a page.
u64 browser_idle_ms(const Browser *b);
// Ends the program; the next call starts it again, with the profile it left.
void browser_stop(Browser *b);
// Why the browser is not running after it was started: it could not be started, or it ended
// by itself. Empty otherwise.
const char *browser_failure(const Browser *b);

// --- calls ------------------------------------------------------------------------------------

typedef enum BrowserKind {
    BROWSER_OPEN,     // url, new_page
    BROWSER_SNAPSHOT, // ref (optional)
    BROWSER_CLICK,    // ref, twice
    BROWSER_TYPE,     // ref, text, submit
    BROWSER_PRESS,    // key
    BROWSER_SELECT,   // ref, value
    BROWSER_SCROLL,   // ref, or dy
    BROWSER_BACK,
    BROWSER_WAIT,       // text, or ms
    BROWSER_SCREENSHOT, // ref (optional), full_page
    BROWSER_CONSOLE,
    BROWSER_EVALUATE, // script
    BROWSER_UPLOAD,   // ref, path (absolute, already confined by the caller)
    BROWSER_PAGES,    // close: a page's number, or 0 to list
    BROWSER_KIND_COUNT,
} BrowserKind;

typedef struct BrowserCall {
    BrowserKind kind;
    Str url, ref, text, key, value, script, path;
    bool new_page, twice, submit, full_page;
    i64 dy, ms, close;
} BrowserCall;

// The tools that change nothing in a page: what plan mode offers.
bool browser_kind_reads(BrowserKind kind);

typedef enum BrowserAsk {
    BROWSER_ASK_SITE,     // a page goes to a site no rule names
    BROWSER_ASK_EVALUATE, // a script, the first time on a site in the thread
    BROWSER_ASK_UPLOAD,   // a file of the project given to a page
    BROWSER_ASK_DOWNLOAD, // a file a page wants to save
} BrowserAsk;

typedef struct BrowserQuestion {
    u8 kind;           // BrowserAsk
    char site[300];    // the site, as a rule for it would be written
    char url[1024];    // the address it is about, cut when long
    char detail[1024]; // the file's path, the download's name, the start of the script
} BrowserQuestion;

typedef struct BrowserResult {
    bool failed;
    Str text;  // what happened, or why not: for a model to read, to be framed by the caller
    Str url;   // the address of the page it is about; empty when there is none
    Str png;   // BROWSER_SCREENSHOT: the picture, whole
    Str small; // the same within BROWSER_SHOT_SIDE on a side; empty when the whole one fits
} BrowserResult;

typedef struct BrowserOp BrowserOp;

// Starts a call, behind those already under way. Never NULL: a call that cannot be made fails
// at its first poll.
BrowserOp *browser_start(Browser *b, const BrowserCall *call);
// Moves it on (and the browser). False once it is over.
bool browser_op_poll(BrowserOp *op);
// Whether it waits for the person, and what for. It stops waiting by itself when a rule or
// another answer has settled the matter.
bool browser_op_asking(BrowserOp *op, BrowserQuestion *out);
void browser_op_answer(BrowserOp *op, bool yes);
// Once over. What it points to lasts until browser_op_free.
void browser_op_result(BrowserOp *op, BrowserResult *out);
// Also gives up one that is still under way.
void browser_op_free(BrowserOp *op);

// --- for who shows the browser ----------------------------------------------------------------

typedef struct BrowserPageInfo {
    char title[256];
    char url[2048];
    bool current, loading;
    bool dialog; // a dialog of the page waits for an answer
} BrowserPageInfo;

u32 browser_page_count(const Browser *b);
bool browser_page_info(const Browser *b, u32 index, BrowserPageInfo *out);
// The current page is shown: its picture is asked for as it changes. Off: no more.
void browser_watch(Browser *b, bool on);
// The pictures of the current page go to a recording as well (browser/capture.h), which stays
// the caller's; NULL: no more.
struct BrowserCapture;
void browser_record(Browser *b, struct BrowserCapture *capture);
// The last picture of the current page: RGBA, premultiplied, top row first, valid until the
// next browser_poll. *serial changes when the picture does. False when there is none.
bool browser_frame(const Browser *b, u64 *serial, const u8 **pixels, u32 *width, u32 *height);
// Where a call last put the pointer in the current page, in points, and how long ago.
bool browser_pointer(const Browser *b, f32 *x, f32 *y, u64 *ago_ms);
// A serial that changes whenever what browser_page_info says may have changed.
u64 browser_changes(const Browser *b);

// The person takes the page over: the calls wait, and what the person does goes to the page
// and nowhere else. Handing back lets the calls go on.
void browser_take_over(Browser *b, bool on);
bool browser_taken_over(const Browser *b);
typedef enum BrowserMouse { BROWSER_MOUSE_MOVE, BROWSER_MOUSE_DOWN, BROWSER_MOUSE_UP } BrowserMouse;
// These do nothing unless the page is taken over. `mods` are base/keys.h's.
void browser_mouse(Browser *b, BrowserMouse what, f32 x, f32 y, u32 clicks, u32 mods);
void browser_wheel(Browser *b, f32 x, f32 y, f32 dx, f32 dy);
void browser_key(Browser *b, u32 key, u32 mods, bool down);
void browser_text(Browser *b, Str text);

// A key as a keymap writes it ("cmd-shift-p", "escape", "a"). False for what is not one.
bool browser_parse_key(Str text, u32 *key, u32 *mods);

#endif
