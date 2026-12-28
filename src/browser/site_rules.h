// browser/site_rules: the addresses an agent may reach on the web, and the rules that say so.
// Headless.
//
// An address is parsed and normalised before anything is decided about it (SiteUrl): the host
// in lower case with no final dot, an IPv4 address in any of the ways it can be written made
// four decimal numbers, an IPv6 address in its short form, the port the one written or the
// scheme's, the path with its `.` and `..` parts resolved and its backslashes made slashes, as a
// browser reads them. Only http:// and https:// addresses
// parse, and none with a user name in it. Punycode is kept as it is; a host with letters that
// are not ASCII is refused, since nothing here would make it punycode.
//
// A rule names a site: a host ("docs.python.org"), a host and the names under it
// ("*.example.com"), optionally a port ("localhost:5173") and the start of a path
// ("github.com/owner/"). A rule without a port is for the scheme's own port, 80 or 443. A rule
// matches whole labels of the host and whole parts of the path: "example.com" takes neither
// "evil-example.com" nor "example.com.evil.net", and "github.com/owner" does not take
// "github.com/owner2".
//
// A deny rule refuses every request to its site. An allow rule lets the agent go there without
// asking. A site that neither names is asked about. Link-local addresses (169.254.0.0/16,
// fe80::/10) are refused whatever the rules say: they are where machines keep their own secrets.
//
// The person's rules come from their settings (ai.web.allowed_sites, ai.web.denied_sites), and a
// project's allow rules from a file in the configuration folder that Wye writes when the person
// chooses "Always for This Project": never from the project, which an agent can change. Rules
// spare questions; they are not a boundary (a site the person allowed can still be sent the
// project).
#ifndef WYE_BROWSER_SITE_RULES_H
#define WYE_BROWSER_SITE_RULES_H

#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/str.h"

#define SITE_URL_MAX 4096  // bytes of an address
#define SITE_HOST_MAX 253  // of a host
#define SITE_RULE_MAX 400  // of a rule as written
#define SITE_RULE_PATH 256 // of a rule's path
#define SITE_RULES_PER_PROJECT 200

// What a host is, as far as its name or its number says.
typedef enum SiteHost {
    SITE_HOST_PUBLIC,     // a name out on the Internet, or a public address
    SITE_HOST_LOCAL,      // a name of this machine or its network: localhost, one label, .local,
                          // .localhost, .test, .internal, .lan, .home.arpa
    SITE_HOST_LOOPBACK,   // 127.0.0.0/8, ::1
    SITE_HOST_PRIVATE,    // 10/8, 172.16/12, 192.168/16, 100.64/10, 0/8, fc00::/7, ::
    SITE_HOST_LINK_LOCAL, // 169.254/16, fe80::/10: always refused
} SiteHost;

typedef struct SiteUrl {
    bool https;
    bool ip;                  // the host is an address, not a name
    bool ipv6;                // and an IPv6 one, kept without its brackets
    u8 address[16];           // its bytes: 4 of them for IPv4, 16 for IPv6
    u16 port;                 // the one written, or the scheme's
    char host[256];           // normalised
    char path[SITE_URL_MAX];  // from '/', its `.` and `..` parts resolved; without the query
    char query[SITE_URL_MAX]; // with its '?', or empty
    // The path holds a slash or a backslash written as an escape (%2F, %5C): a server may read
    // it as another path than the one matched here.
    bool path_unclear;
} SiteUrl;

// Parses and normalises an address. False, with why in *error (never NULL then), for anything
// that is not a whole http:// or https:// address of at most SITE_URL_MAX bytes.
bool site_url_parse(Str url, SiteUrl *out, const char **error);
// An address or a reference found at `base` (a link's, a redirect's Location): absolute,
// "//host/path", "/path", "path" or "?query".
bool site_url_resolve(const SiteUrl *base, Str ref, SiteUrl *out, const char **error);
// The address as text: parsing it again gives the same SiteUrl.
Str site_url_print(Arena *arena, const SiteUrl *u);
// "host" or "host:port": the site of an address, as a rule for it would be written and as a
// thread remembers it.
Str site_url_site(Arena *arena, const SiteUrl *u);
SiteHost site_url_host(const SiteUrl *u);
// What an address a name resolved to is: `bytes` holds 4 bytes, or 16 when `v6`.
SiteHost site_address_kind(const u8 *bytes, bool v6);

typedef struct SiteRule {
    char host[256];
    bool subdomains;           // written "*.host": the host and every name under it
    bool ipv6;                 // an IPv6 address, written in brackets
    u16 port;                  // 0: the scheme's own port
    char path[SITE_RULE_PATH]; // empty, or from '/' with no final slash
} SiteRule;

// A rule as a person writes it; a scheme before it ("https://") is let go. False for one that
// is empty, too long, or names no valid host.
bool site_rule_parse(Str text, SiteRule *out);
// As it is kept: parsing this gives the same rule.
Str site_rule_print(Arena *arena, const SiteRule *r);
bool site_rule_matches(const SiteRule *r, const SiteUrl *u);

typedef struct SiteRules {
    Array(SiteRule) allow;
    Array(SiteRule) deny;
} SiteRules;

void site_rules_free(SiteRules *r);
void site_rules_clear(SiteRules *r);
// Adds a rule unless it is invalid or there already. False when not added.
bool site_rules_add(SiteRules *r, bool deny, Str rule);
// Adds the strings of a JSON array of rules (a setting). Returns how many were invalid.
u32 site_rules_add_json(SiteRules *r, bool deny, const JsonValue *list);
// Takes a rule out, written in any way that parses to it. False when it was not there.
bool site_rules_remove(SiteRules *r, bool deny, Str rule);

typedef enum SiteVerdict {
    SITE_ASK,     // no rule names it: the person is asked
    SITE_ALLOWED, // an allow rule names it
    SITE_DENIED,  // a deny rule names it, or it is a link-local address
} SiteVerdict;

// What the rules say of an address. Deny rules come first. With `allow` false no allow rule
// applies (a folder the person has not trusted): a site is denied or asked. `rules` may be NULL.
// *by (may be NULL) gets the rule that decided, or NULL when none did: a link-local address is
// denied by no rule.
SiteVerdict site_rules_check(const SiteRules *rules, const SiteUrl *u, bool allow,
                             const SiteRule **by);

// The project's allow rules, kept in `file` (a JSON object of folder to list of rules), added
// to `r`. A missing file is no rules. False when the file cannot be read as such.
bool site_rules_load_project(SiteRules *r, const char *file, Str project);
// Adds a rule to the project's list in `file`, writing it again whole. False, with why, when
// the rule is invalid, the project has too many, or the file cannot be written.
bool site_rules_save_project(Arena *arena, const char *file, Str project, Str rule, Str *error);
// Takes a rule out of the project's list in `file`. False, with why, when it is not there or
// the file cannot be written.
bool site_rules_remove_project(Arena *arena, const char *file, Str project, Str rule, Str *error);

#endif
