// Addresses and site rules, on arbitrary bytes:
//  - an address parses or is refused with a reason; one that parses prints as an address that
//    parses to the same thing, within its bound;
//  - a reference resolved against it is such an address too, or refused;
//  - the input read as a rule prints as a rule that parses to the same thing;
//  - a link-local address is denied whatever rule is given, and a rule that allows an address
//    names its host or a parent of it.
#include "browser/site_rules.h"

#include <string.h>

static void check_url(Arena *a, const SiteUrl *u) {
    Str text = site_url_print(a, u);
    ASSERT(text.len <= SITE_URL_MAX);
    SiteUrl again;
    const char *why = NULL;
    ASSERT(site_url_parse(text, &again, &why));
    ASSERT(!memcmp(u, &again, sizeof *u));
    ASSERT(u->path[0] == '/' && u->port != 0 && u->host[0]);
    ASSERT(!strstr(u->path, "/../") && !strstr(u->path, "/./"));
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str in = str_dup(a, (Str){(const char *)data, size});
    usize cut = MIN(str_find_char(in, '\n'), in.len);
    Str first = str_sub(in, 0, cut), second = str_sub(in, MIN(cut + 1, in.len), in.len);
    // Often enough the input should be an address: random bytes seldom begin with a scheme.
    Str url = size && data[0] % 4 ? str_fmt(a, "http://%.*s", STR_ARG(first)) : first;
    SiteUrl u, to;
    const char *why = NULL;
    SiteRule rule;
    bool has_rule = site_rule_parse(second, &rule);
    if (has_rule) {
        Str text = site_rule_print(a, &rule);
        SiteRule again;
        ASSERT(text.len <= SITE_RULE_MAX + 8);
        ASSERT(site_rule_parse(text, &again));
        ASSERT(!memcmp(&rule, &again, sizeof rule));
    }
    if (site_url_parse(url, &u, &why)) {
        ASSERT(why == NULL);
        check_url(a, &u);
        if (site_url_resolve(&u, second, &to, &why)) check_url(a, &to);
        SiteRules rules = {0};
        if (has_rule) array_push(&rules.allow, rule);
        const SiteRule *by = NULL;
        SiteVerdict v = site_rules_check(&rules, &u, true, &by);
        if (site_url_host(&u) == SITE_HOST_LINK_LOCAL) ASSERT(v == SITE_DENIED && !by);
        if (v == SITE_ALLOWED) {
            usize host = strlen(u.host), named = strlen(rule.host);
            ASSERT(by && host >= named && !strcmp(u.host + host - named, rule.host));
            ASSERT(host == named || (rule.subdomains && u.host[host - named - 1] == '.'));
        }
        ASSERT(site_rules_check(&rules, &u, false, NULL) != SITE_ALLOWED);
        site_rules_free(&rules);
    } else {
        ASSERT(why != NULL);
    }
    arena_free(a);
    return 0;
}
