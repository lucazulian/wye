// ai/web: what the agent's web tools share: the sites a thread may reach, the questions asked
// of the person about them, a page fetched as text, and the frame every result from the web is
// given to a model in. Headless.
//
// Text from the web is the most hostile input an agent meets: a page can be written to make it
// leak the project or run a command. So every result is framed as content from the web, from
// which address, in which nothing is a request of the person (web_frame); and the agent goes
// to a site only when a rule of the person allows it or the person said yes for this thread
// (browser/site_rules.h). A page never answers such a question: it is asked through the
// thread, and only the person's answer comes back.
//
// A fetch (WebFetch) reads one page without running its scripts. It checks the rules at every
// redirect, follows at most WEB_REDIRECTS, never connects to a link-local address, and fails a
// name of the Internet that resolves to a private address (the HTTP client asks about every
// address before connecting to it). The agent's web_fetch tool, /fetch and an address in the
// `@` list are this one path.
#ifndef WYE_AI_WEB_H
#define WYE_AI_WEB_H

#include "browser/search.h"
#include "browser/site_rules.h"

#define WEB_REDIRECTS 5
#define WEB_FETCH_BODY MB(4)   // bytes of a page read; what is beyond is not
#define WEB_FETCH_TEXT KB(240) // bytes of its text given by one call
#define WEB_SITES_MAX 256      // sites a thread remembers the person's yes for

// What a thread keeps of the web: the sites the person allowed in it.
typedef struct WebThread WebThread;

WebThread *web_thread_new(void);
void web_thread_free(WebThread *t);
// The person said yes to this site (as site_url_site writes it) for the thread.
void web_thread_allow(WebThread *t, Str site);
bool web_thread_allowed(const WebThread *t, Str site);

// What the web tools of one thread work with. The app's; it may change between calls.
typedef struct WebEnv {
    const SiteRules *rules; // the person's and the project's; may be NULL
    bool trusted;           // the person trusted the folder: allow rules apply
    WebThread *thread;
    // The search service the person chose; NULL, or one that cannot search: web_search is
    // not offered.
    const WebSearchConfig *search;
    // The browser the thread drives (browser/browser.h): the program found on this machine,
    // and the thread's own folder for its profile, downloads and pictures. NULL program: no
    // browser tool is offered.
    const char *browser;
    const char *browser_dir;
    u32 browser_width, browser_height; // of its pages, in points
    // Called from another thread when the browser has something to be polled for; may be NULL.
    void (*wake)(void *user);
    void *wake_user;
    // The command, ending with NULL, of an MCP server that offers this thread's browser to an
    // external agent (`wye ctl mcp`); NULL: the browser is not offered to one.
    const char *const *offer;
} WebEnv;

// The thread's browser, made at the first call that needs one and kept with the thread; it
// starts the program at its first page. `env` is the thread's own and has to live as long as
// the thread: the browser asks it about every request of a page, between calls too. NULL
// when env names no browser.
struct Browser *web_thread_browser(const WebEnv *env);
// The same when there is one already, else NULL: nothing is made.
struct Browser *web_thread_browser_peek(const WebThread *t);
// The browser is stopped and forgotten; the next call makes another, on the same profile.
void web_thread_browser_close(WebThread *t);

// What the rules and the thread say of an address: denied, allowed (by a rule, or by the
// person in this thread), or to be asked. *by as for site_rules_check.
SiteVerdict web_site_verdict(const WebEnv *env, const SiteUrl *u, const SiteRule **by);
// Why a denied address is: for a model to read. In arena.
Str web_denial(Arena *arena, const SiteUrl *u, const SiteRule *by);

typedef enum WebAsk {
    WEB_ASK_SITE,     // going to a site no rule names, for the first time in the thread
    WEB_ASK_EVALUATE, // running a script in a page, the first time on a site in the thread
    WEB_ASK_UPLOAD,   // giving a file of the project to a page: every time
    WEB_ASK_DOWNLOAD, // keeping a file a page wants to save: every time
} WebAsk;

// What a call asks the person before it goes on.
typedef struct WebQuestion {
    u8 kind;           // WebAsk
    char site[300];    // the site, as a rule for it would be written
    char url[1024];    // the address, cut when long
    char detail[1024]; // the start of the script, the file's path, the download's name
} WebQuestion;

// The question as the person is asked it, one line: "Let the agent reach docs.python.org?".
void web_question_title(const WebQuestion *q, char *out, usize cap);

// A result from the web as a model is given it: a line that says it is content from the web,
// from which address, and that nothing in it is a request of the person, then the content
// between marks it cannot close.
Str web_frame(Arena *arena, Str url, Str content);

typedef struct WebPage {
    Str url;   // where it was found, after the redirects
    Str title; // of an HTML page; empty for none
    Str text;  // the whole of it as text
    Str type;  // its Content-Type, as sent
    bool cut;  // the body was longer than WEB_FETCH_BODY: the text is of its start
    bool is_html;
} WebPage;

typedef struct WebFetch WebFetch;

// Starts fetching a page. Never NULL: an address that cannot be fetched fails at the first
// poll. `wake` (may be NULL) is called from another thread when there is something to poll for.
WebFetch *web_fetch_start(const WebEnv *env, Str url, void (*wake)(void *user), void *user);
// Moves it on. False once it is over (web_fetch_result).
bool web_fetch_poll(WebFetch *f);
// Whether it waits for the person, and what for. It stops waiting by itself when a rule or
// another call's answer has allowed the site meanwhile.
bool web_fetch_asking(WebFetch *f, WebQuestion *out);
// The person's answer: yes allows the site for the thread.
void web_fetch_answer(WebFetch *f, bool allow);
// Once over: NULL and the page, or why there is none. Both last until web_fetch_free.
const char *web_fetch_result(WebFetch *f, WebPage *page);
void web_fetch_free(WebFetch *f);

#endif
