// The addresses an agent may reach and the rules about them (browser/site_rules.h).
#include "test.h"

#include "browser/site_rules.h"
#include "platform/os.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool parses(const char *url, SiteUrl *u) {
    const char *why;
    return site_url_parse(str_from_cstr(url), u, &why);
}

static const char *refusal(const char *url) {
    SiteUrl u;
    const char *why = NULL;
    return site_url_parse(str_from_cstr(url), &u, &why) ? "" : why;
}

// The address as it is printed after parsing; "" when it does not parse.
static Str normal(Arena *a, const char *url) {
    SiteUrl u;
    return parses(url, &u) ? site_url_print(a, &u) : S("");
}

TEST(site_url_is_normalised) {
    Arena *a = arena_new(0);
    CHECK_STR(normal(a, "HTTPS://Docs.Python.ORG"), S("https://docs.python.org/"));
    CHECK_STR(normal(a, "http://example.com:80/a"), S("http://example.com/a"));
    CHECK_STR(normal(a, "https://example.com:443/a"), S("https://example.com/a"));
    CHECK_STR(normal(a, "https://example.com:80/a"), S("https://example.com:80/a"));
    CHECK_STR(normal(a, "http://example.com./a"), S("http://example.com/a"));
    CHECK_STR(normal(a, "http://example.com:/a"), S("http://example.com/a"));
    CHECK_STR(normal(a, "http://example.com/a?b=c#frag"), S("http://example.com/a?b=c"));
    CHECK_STR(normal(a, "http://example.com?b"), S("http://example.com/?b"));
    CHECK_STR(normal(a, "http://example.com/a?"), S("http://example.com/a"));
    CHECK_STR(normal(a, "http://xn--bcher-kva.example/"), S("http://xn--bcher-kva.example/"));
    CHECK_STR(normal(a, "http://example.com/caf\xc3\xa9?q=\xc3\xa9"),
              S("http://example.com/caf%C3%A9?q=%C3%A9"));
    CHECK_STR(normal(a, "http://example.com/a\"b?c=\"d\""),
              S("http://example.com/a%22b?c=%22d%22"));
    arena_free(a);
}

TEST(site_url_resolves_the_dots_of_a_path) {
    Arena *a = arena_new(0);
    CHECK_STR(normal(a, "http://h.test/a/./b"), S("http://h.test/a/b"));
    CHECK_STR(normal(a, "http://h.test/a/../b"), S("http://h.test/b"));
    CHECK_STR(normal(a, "http://h.test/a/b/.."), S("http://h.test/a/"));
    CHECK_STR(normal(a, "http://h.test/a/b/."), S("http://h.test/a/b/"));
    CHECK_STR(normal(a, "http://h.test/../../x"), S("http://h.test/x"));
    CHECK_STR(normal(a, "http://h.test/a/%2e%2E/b"), S("http://h.test/b"));
    CHECK_STR(normal(a, "http://h.test/a/.%2e/b"), S("http://h.test/b"));
    CHECK_STR(normal(a, "http://h.test/a/%2e/b"), S("http://h.test/a/b"));
    CHECK_STR(normal(a, "http://h.test/a/.../b"), S("http://h.test/a/.../b"));
    CHECK_STR(normal(a, "http://h.test/a//b/"), S("http://h.test/a//b/"));
    CHECK_STR(normal(a, "http://h.test/a//.."), S("http://h.test/a/"));
    CHECK_STR(normal(a, "http://h.test/.."), S("http://h.test/"));
    arena_free(a);
}

// An address is the same bytes however it was written: the parts that `..` took away leave
// nothing after the path's end.
TEST(site_url_written_two_ways_is_the_same_bytes) {
    SiteUrl plain, climbed, resolved;
    const char *why;
    CHECK(parses("http://h.test/", &plain));
    CHECK(parses("http://h.test/long/part/../../", &climbed));
    CHECK(!memcmp(&plain, &climbed, sizeof plain));
    CHECK(site_url_resolve(&plain, S("_+/../"), &resolved, &why));
    CHECK(!memcmp(&plain, &resolved, sizeof plain));
}

// A number read as an IPv4 address leaves nothing of how it was written after the host's end,
// in an address and in a rule.
TEST(site_host_written_as_a_long_number_is_the_same_bytes) {
    SiteUrl plain, numbered;
    CHECK(parses("http://0.0.0.7/", &plain));
    CHECK(parses("http://0000000000000000000000000000000007/", &numbered));
    CHECK(!memcmp(&plain, &numbered, sizeof plain));
    CHECK_STR(str_from_cstr(numbered.host), S("0.0.0.7"));
    for (usize i = strlen(numbered.host); i < sizeof numbered.host; i++)
        CHECK_EQ(numbered.host[i], 0);
    SiteRule rule, long_rule;
    CHECK(site_rule_parse(S("0.0.0.7/a"), &rule));
    CHECK(site_rule_parse(S("0000000000000000000000000000000007/a"), &long_rule));
    CHECK(!memcmp(&rule, &long_rule, sizeof rule));
    // So the rule is found however it is written.
    SiteRules rules = {0};
    CHECK(site_rules_add(&rules, false, S("0000000000000000000000000000000007")));
    CHECK(!site_rules_add(&rules, false, S("0.0.0.7")));
    CHECK(site_rules_remove(&rules, false, S("0.0.0.7")));
    site_rules_free(&rules);
}

TEST(site_url_reads_an_ipv4_address_however_written) {
    Arena *a = arena_new(0);
    CHECK_STR(normal(a, "http://127.0.0.1:8080/"), S("http://127.0.0.1:8080/"));
    CHECK_STR(normal(a, "http://2130706433/"), S("http://127.0.0.1/"));
    CHECK_STR(normal(a, "http://0x7f000001/"), S("http://127.0.0.1/"));
    CHECK_STR(normal(a, "http://0X7F.1/"), S("http://127.0.0.1/"));
    CHECK_STR(normal(a, "http://127.1/"), S("http://127.0.0.1/"));
    CHECK_STR(normal(a, "http://0177.0.0.01/"), S("http://127.0.0.1/"));
    CHECK_STR(normal(a, "http://169.254.43518/"), S("http://169.254.169.254/"));
    CHECK_STR(normal(a, "http://1.2.3.4./"), S("http://1.2.3.4/"));
    // A host that ends in a number is an address or nothing.
    CHECK_STR(normal(a, "http://1.2.3.4.5/"), S(""));
    CHECK_STR(normal(a, "http://256.1.1.1/"), S(""));
    CHECK_STR(normal(a, "http://1.2.3.256/"), S(""));
    CHECK_STR(normal(a, "http://example.08/"), S(""));
    CHECK_STR(normal(a, "http://4294967296/"), S(""));
    CHECK_STR(normal(a, "http://1..2/"), S(""));
    CHECK_STR(normal(a, "http://0x/"), S("http://0.0.0.0/"));
    // Not a number: a name.
    CHECK_STR(normal(a, "http://1.2.3.4a/"), S("http://1.2.3.4a/"));
    SiteUrl u;
    CHECK(parses("http://0xA9FE0001/", &u));
    CHECK(u.ip && !u.ipv6);
    CHECK_EQ(u.address[0], 169);
    CHECK_EQ(u.address[1], 254);
    CHECK_EQ(u.address[3], 1);
    arena_free(a);
}

TEST(site_url_reads_an_ipv6_address) {
    Arena *a = arena_new(0);
    CHECK_STR(normal(a, "http://[::1]:5173/x"), S("http://[::1]:5173/x"));
    CHECK_STR(normal(a, "http://[0:0:0:0:0:0:0:1]/"), S("http://[::1]/"));
    CHECK_STR(normal(a, "http://[2001:DB8:0:0:1:0:0:1]/"), S("http://[2001:db8::1:0:0:1]/"));
    CHECK_STR(normal(a, "http://[2001:db8:0:1:0:0:0:0]/"), S("http://[2001:db8:0:1::]/"));
    CHECK_STR(normal(a, "http://[1:0:3:4:5:6:7:8]/"), S("http://[1:0:3:4:5:6:7:8]/"));
    CHECK_STR(normal(a, "http://[::]/"), S("http://[::]/"));
    CHECK_STR(normal(a, "http://[::ffff:10.0.0.1]/"), S("http://[::ffff:a00:1]/"));
    CHECK_STR(normal(a, "http://[1:2:3:4:5:6:7::]/"), S("http://[1:2:3:4:5:6:7:0]/"));
    CHECK_STR(normal(a, "http://[::1/"), S(""));
    CHECK_STR(normal(a, "http://[1:2:3:4:5:6:7:8:9]/"), S(""));
    CHECK_STR(normal(a, "http://[1:2:3:4:5:6:7]/"), S(""));
    CHECK_STR(normal(a, "http://[1::2::3]/"), S(""));
    CHECK_STR(normal(a, "http://[:1:2:3:4:5:6:7]/"), S(""));
    CHECK_STR(normal(a, "http://[1:2:3:4:5:6:7:]/"), S(""));
    CHECK_STR(normal(a, "http://[12345::]/"), S(""));
    CHECK_STR(normal(a, "http://[::1.2.3]/"), S(""));
    CHECK_STR(normal(a, "http://[::01.2.3.4]/"), S(""));
    CHECK_STR(normal(a, "http://[1:2:3:4:5:6:7:1.2.3.4]/"), S(""));
    CHECK_STR(normal(a, "http://[1:2:3:4:5:6:7:8::]/"), S(""));
    CHECK_STR(normal(a, "http://[fe80::1%25en0]/"), S(""));
    CHECK_STR(normal(a, "http://[::1]x/"), S(""));
    CHECK_STR(normal(a, "http://[]/"), S(""));
    arena_free(a);
}

TEST(site_url_refuses_what_is_not_a_web_address) {
    CHECK(strstr(refusal("file:///etc/passwd"), "only http://"));
    CHECK(strstr(refusal("chrome://settings"), "only http://"));
    CHECK(strstr(refusal("view-source:http://example.com"), "only http://"));
    CHECK(strstr(refusal("data:text/html,x"), "only http://"));
    CHECK(strstr(refusal("javascript:alert(1)"), "only http://"));
    CHECK(strstr(refusal("example.com"), "only http://"));
    CHECK(strstr(refusal(""), "only http://"));
    CHECK(strstr(refusal("http:/example.com"), "only http://"));
    CHECK(strstr(refusal("http://user@example.com/"), "user name"));
    CHECK(strstr(refusal("http://example.com:pw@evil.test/"), "user name"));
    CHECK(strstr(refusal("http://exa mple.com/"), "spaces"));
    CHECK(strstr(refusal("http://example.com/a\tb"), "spaces"));
    CHECK(strstr(refusal("http://example.com/a\x7f"), "spaces"));
    CHECK(strstr(refusal("http://b\xc3\xbc"
                         "cher.example/"),
                 "punycode"));
    CHECK(strstr(refusal("http:///path"), "no valid host"));
    CHECK(strstr(refusal("http://a..b/"), "no valid host"));
    CHECK(strstr(refusal("http://.a/"), "no valid host"));
    CHECK(strstr(refusal("http://exa\\mple.com/"), "no valid host"));
    CHECK(strstr(refusal("http://exa%6dple.com/"), "no valid host"));
    CHECK(strstr(refusal("http://example.com:0/"), "port"));
    CHECK(strstr(refusal("http://example.com:65536/"), "port"));
    CHECK(strstr(refusal("http://example.com:123456/"), "port"));
    CHECK(strstr(refusal("http://example.com:8o/"), "port"));
    CHECK_EQ(strlen(refusal("http://example.com:65535/")), 0);
    // A label of 63 bytes is the longest, a host of 253.
    char url[SITE_URL_MAX + 64];
    memset(url, 'a', sizeof url);
    memcpy(url, "http://", 7);
    strcpy(url + 7 + 63, ".test/");
    CHECK_EQ(strlen(refusal(url)), 0);
    memset(url + 7, 'a', 64);
    strcpy(url + 7 + 64, ".test/");
    CHECK(strstr(refusal(url), "no valid host"));
    // The whole address is bounded.
    memset(url, 'a', sizeof url);
    memcpy(url, "http://h.test/", 14);
    url[SITE_URL_MAX] = 0;
    CHECK_EQ(strlen(refusal(url)), 0);
    url[SITE_URL_MAX] = 'a';
    url[SITE_URL_MAX + 1] = 0;
    CHECK(strstr(refusal(url), "too long"));
}

TEST(site_url_marks_a_path_a_server_may_read_otherwise) {
    SiteUrl u;
    CHECK(parses("http://h.test/a/b", &u) && !u.path_unclear);
    CHECK(parses("http://h.test/a%2Fb", &u) && u.path_unclear);
    CHECK(parses("http://h.test/a%2fb", &u) && u.path_unclear);
    CHECK(parses("http://h.test/a%5cb", &u) && u.path_unclear);
    // A backslash is a slash, as a browser reads it.
    CHECK(parses("http://h.test/a\\b\\..\\c?x\\y", &u) && !u.path_unclear);
    CHECK(!strcmp(u.path, "/a/c") && !strcmp(u.query, "?x\\y"));
    CHECK(parses("http://h.test/a%20b%2", &u) && !u.path_unclear);
    // Only the path: a query says nothing of where the page is.
    CHECK(parses("http://h.test/a?x=%2F", &u) && !u.path_unclear);
}

TEST(site_url_resolves_a_reference) {
    Arena *a = arena_new(0);
    SiteUrl base, u;
    const char *why;
    CHECK(parses("https://h.test:8443/a/b/c?q=1", &base));
#define RESOLVED(ref)                                                                              \
    (site_url_resolve(&base, S(ref), &u, &why) ? site_url_print(a, &u) : str_from_cstr(why))
    CHECK_STR(RESOLVED("http://other.test/x"), S("http://other.test/x"));
    CHECK_STR(RESOLVED("//other.test/x"), S("https://other.test/x"));
    CHECK_STR(RESOLVED("/x/y"), S("https://h.test:8443/x/y"));
    CHECK_STR(RESOLVED("d"), S("https://h.test:8443/a/b/d"));
    CHECK_STR(RESOLVED("../d"), S("https://h.test:8443/a/d"));
    CHECK_STR(RESOLVED("?z=2"), S("https://h.test:8443/a/b/c?z=2"));
    CHECK_STR(RESOLVED("#top"), S("https://h.test:8443/a/b/c?q=1"));
    CHECK_STR(RESOLVED(""), S("https://h.test:8443/a/b/c?q=1"));
    CHECK_STR(RESOLVED("  /x  "), S("https://h.test:8443/x"));
    CHECK_STR(RESOLVED("file:///etc/passwd"), S("only http:// and https:// addresses are reached"));
    CHECK_STR(RESOLVED("javascript:1"), S("only http:// and https:// addresses are reached"));
    // Not a scheme: a part of a path with a colon after a slash.
    CHECK_STR(RESOLVED("x/y:z"), S("https://h.test:8443/a/b/x/y:z"));
    CHECK_STR(RESOLVED("1:z"), S("https://h.test:8443/a/b/1:z"));
#undef RESOLVED
    CHECK(parses("http://[::1]:5173/", &base));
    CHECK(site_url_resolve(&base, S("/next"), &u, &why));
    CHECK_STR(site_url_print(a, &u), S("http://[::1]:5173/next"));
    arena_free(a);
}

TEST(site_url_names_its_site) {
    Arena *a = arena_new(0);
    SiteUrl u;
    CHECK(parses("https://Docs.Python.org/3/", &u));
    CHECK_STR(site_url_site(a, &u), S("docs.python.org"));
    CHECK(parses("http://localhost:5173/x", &u));
    CHECK_STR(site_url_site(a, &u), S("localhost:5173"));
    CHECK(parses("https://example.com:80/", &u));
    CHECK_STR(site_url_site(a, &u), S("example.com:80"));
    CHECK(parses("http://[::1]:8080/", &u));
    CHECK_STR(site_url_site(a, &u), S("[::1]:8080"));
    // The site of an address is a rule that takes it.
    SiteRule r;
    CHECK(site_rule_parse(site_url_site(a, &u), &r));
    CHECK(site_rule_matches(&r, &u));
    arena_free(a);
}

static SiteHost kind_of(const char *url) {
    SiteUrl u;
    CHECK(parses(url, &u));
    return site_url_host(&u);
}

TEST(site_url_says_what_its_host_is) {
    CHECK_EQ(kind_of("http://example.com/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://8.8.8.8/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://localhost:3000/"), SITE_HOST_LOCAL);
    CHECK_EQ(kind_of("http://devbox/"), SITE_HOST_LOCAL);
    CHECK_EQ(kind_of("http://app.localhost/"), SITE_HOST_LOCAL);
    CHECK_EQ(kind_of("http://printer.local/"), SITE_HOST_LOCAL);
    CHECK_EQ(kind_of("http://site.test/"), SITE_HOST_LOCAL);
    CHECK_EQ(kind_of("http://db.internal/"), SITE_HOST_LOCAL);
    CHECK_EQ(kind_of("http://nas.lan/"), SITE_HOST_LOCAL);
    CHECK_EQ(kind_of("http://router.home.arpa/"), SITE_HOST_LOCAL);
    CHECK_EQ(kind_of("http://notlocal.example/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://mylocal/"), SITE_HOST_LOCAL);
    CHECK_EQ(kind_of("http://x.mylocal.com/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://127.0.0.1/"), SITE_HOST_LOOPBACK);
    CHECK_EQ(kind_of("http://127.255.0.9/"), SITE_HOST_LOOPBACK);
    CHECK_EQ(kind_of("http://[::1]/"), SITE_HOST_LOOPBACK);
    CHECK_EQ(kind_of("http://10.1.2.3/"), SITE_HOST_PRIVATE);
    CHECK_EQ(kind_of("http://172.16.0.1/"), SITE_HOST_PRIVATE);
    CHECK_EQ(kind_of("http://172.31.255.1/"), SITE_HOST_PRIVATE);
    CHECK_EQ(kind_of("http://172.32.0.1/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://172.15.0.1/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://192.168.1.1/"), SITE_HOST_PRIVATE);
    CHECK_EQ(kind_of("http://192.169.1.1/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://100.64.0.1/"), SITE_HOST_PRIVATE);
    CHECK_EQ(kind_of("http://100.127.0.1/"), SITE_HOST_PRIVATE);
    CHECK_EQ(kind_of("http://100.128.0.1/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://100.63.0.1/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://0.0.0.0/"), SITE_HOST_PRIVATE);
    CHECK_EQ(kind_of("http://[::]/"), SITE_HOST_PRIVATE);
    CHECK_EQ(kind_of("http://[fc00::1]/"), SITE_HOST_PRIVATE);
    CHECK_EQ(kind_of("http://[fd12:3456::1]/"), SITE_HOST_PRIVATE);
    CHECK_EQ(kind_of("http://[fe00::1]/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://[2001:db8::1]/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://169.254.169.254/"), SITE_HOST_LINK_LOCAL);
    CHECK_EQ(kind_of("http://169.253.1.1/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://168.254.1.1/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://[fe80::1]/"), SITE_HOST_LINK_LOCAL);
    CHECK_EQ(kind_of("http://[febf::1]/"), SITE_HOST_LINK_LOCAL);
    CHECK_EQ(kind_of("http://[fec0::1]/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://[fd80::1]/"), SITE_HOST_PRIVATE);
    // An IPv4 address inside an IPv6 one is what it is as IPv4.
    CHECK_EQ(kind_of("http://[::ffff:169.254.169.254]/"), SITE_HOST_LINK_LOCAL);
    CHECK_EQ(kind_of("http://[::ffff:127.0.0.1]/"), SITE_HOST_LOOPBACK);
    CHECK_EQ(kind_of("http://[::ffff:8.8.8.8]/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://[64:ff9b::a9fe:a9fe]/"), SITE_HOST_LINK_LOCAL);
    CHECK_EQ(kind_of("http://[64:ff9b::808:808]/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://[::2]/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://[1::1]/"), SITE_HOST_PUBLIC);
}

static bool rule_takes(const char *rule, const char *url) {
    SiteRule r;
    SiteUrl u;
    CHECK(site_rule_parse(str_from_cstr(rule), &r));
    CHECK(parses(url, &u));
    return site_rule_matches(&r, &u);
}

TEST(site_rule_matches_whole_labels_of_the_host) {
    CHECK(rule_takes("example.com", "https://example.com/a"));
    CHECK(rule_takes("example.com", "http://EXAMPLE.com./"));
    CHECK(!rule_takes("example.com", "https://evil-example.com/"));
    CHECK(!rule_takes("example.com", "https://example.com.evil.net/"));
    CHECK(!rule_takes("example.com", "https://www.example.com/"));
    CHECK(!rule_takes("example.com", "https://xexample.com/"));
    CHECK(rule_takes("*.example.com", "https://www.example.com/"));
    CHECK(rule_takes("*.example.com", "https://a.b.example.com/"));
    CHECK(rule_takes("*.example.com", "https://example.com/"));
    CHECK(!rule_takes("*.example.com", "https://evil-example.com/"));
    CHECK(!rule_takes("*.example.com", "https://example.com.evil.net/"));
    CHECK(!rule_takes("*.example.com", "https://xexample.com/"));
    CHECK(rule_takes("Example.COM", "https://example.com/"));
    CHECK(rule_takes("https://example.com", "http://example.com/"));
    CHECK(rule_takes("HTTP://example.com/", "https://example.com/x"));
}

TEST(site_rule_matches_the_port) {
    // Without a port a rule is for the scheme's own.
    CHECK(rule_takes("example.com", "http://example.com:80/"));
    CHECK(rule_takes("example.com", "https://example.com:443/"));
    CHECK(!rule_takes("example.com", "http://example.com:8080/"));
    CHECK(!rule_takes("example.com", "https://example.com:80/"));
    CHECK(!rule_takes("example.com", "http://example.com:443/"));
    CHECK(rule_takes("localhost:5173", "http://localhost:5173/x"));
    CHECK(!rule_takes("localhost:5173", "http://localhost:5174/x"));
    CHECK(!rule_takes("localhost:5173", "http://localhost/x"));
    CHECK(rule_takes("example.com:443", "https://example.com/"));
    CHECK(rule_takes("example.com:443", "http://example.com:443/"));
    CHECK(rule_takes("127.0.0.1:8000", "http://2130706433:8000/"));
    CHECK(rule_takes("0x7f.1:8000", "http://127.0.0.1:8000/"));
    CHECK(rule_takes("[::1]:8000", "http://[0:0:0:0:0:0:0:1]:8000/"));
    CHECK(!rule_takes("[::1]:8000", "http://[::2]:8000/"));
    CHECK(rule_takes("[::1]", "http://[::1]/"));
}

TEST(site_rule_matches_whole_parts_of_the_path) {
    CHECK(rule_takes("github.com/owner/", "https://github.com/owner/repo"));
    CHECK(rule_takes("github.com/owner/", "https://github.com/owner"));
    CHECK(rule_takes("github.com/owner", "https://github.com/owner/"));
    CHECK(rule_takes("github.com/owner", "https://github.com/owner?tab=x"));
    CHECK(!rule_takes("github.com/owner/", "https://github.com/owner2/repo"));
    CHECK(!rule_takes("github.com/owner/", "https://github.com/"));
    CHECK(!rule_takes("github.com/owner/", "https://github.com/other/owner/"));
    CHECK(!rule_takes("github.com/owner/", "https://github.com/Owner/"));
    CHECK(rule_takes("github.com/a/b", "https://github.com/a/b/c"));
    CHECK(!rule_takes("github.com/a/b", "https://github.com/a/bc"));
    // The path is the one a server is asked for, its dots resolved.
    CHECK(!rule_takes("github.com/owner/", "https://github.com/owner/../evil"));
    CHECK(rule_takes("github.com/owner/", "https://github.com/x/../owner/repo"));
    // One a server may read otherwise is under no allowed path.
    CHECK(!rule_takes("github.com/owner/", "https://github.com/owner/..%2Fevil"));
    CHECK(!rule_takes("github.com/owner/", "https://github.com/owner\\..\\evil"));
    CHECK(!rule_takes("github.com/owner/", "https://github.com/owner/a%5Cb"));
    CHECK(rule_takes("github.com", "https://github.com/owner/..%2Fevil"));
    CHECK(rule_takes("github.com/", "https://github.com/anything"));
}

static Str printed(Arena *a, const char *rule) {
    SiteRule r;
    return site_rule_parse(str_from_cstr(rule), &r) ? site_rule_print(a, &r) : S("(invalid)");
}

TEST(site_rule_is_kept_as_it_parses) {
    Arena *a = arena_new(0);
    CHECK_STR(printed(a, " Docs.Python.org "), S("docs.python.org"));
    CHECK_STR(printed(a, "*.ReadTheDocs.io"), S("*.readthedocs.io"));
    CHECK_STR(printed(a, "localhost:5173"), S("localhost:5173"));
    CHECK_STR(printed(a, "https://github.com/owner/"), S("github.com/owner"));
    CHECK_STR(printed(a, "github.com/a/b//"), S("github.com/a/b"));
    CHECK_STR(printed(a, "*.example.com:8443/docs"), S("*.example.com:8443/docs"));
    CHECK_STR(printed(a, "[0:0:0:0:0:0:0:1]:80"), S("[::1]:80"));
    CHECK_STR(printed(a, "2130706433"), S("127.0.0.1"));
    CHECK_STR(printed(a, ""), S("(invalid)"));
    CHECK_STR(printed(a, "   "), S("(invalid)"));
    CHECK_STR(printed(a, "*"), S("(invalid)"));
    CHECK_STR(printed(a, "*."), S("(invalid)"));
    CHECK_STR(printed(a, "*.*.example.com"), S("(invalid)"));
    CHECK_STR(printed(a, "exa*mple.com"), S("(invalid)"));
    CHECK_STR(printed(a, "*.127.0.0.1"), S("(invalid)"));
    CHECK_STR(printed(a, "*.[::1]"), S("(invalid)"));
    CHECK_STR(printed(a, "example.com/a?b"), S("(invalid)"));
    CHECK_STR(printed(a, "example.com/a#b"), S("(invalid)"));
    CHECK_STR(printed(a, "example.com/a b"), S("(invalid)"));
    CHECK_STR(printed(a, "example.com/a%2Fb"), S("(invalid)"));
    CHECK_STR(printed(a, "example.com/a\\b"), S("(invalid)"));
    CHECK_STR(printed(a, "user@example.com"), S("(invalid)"));
    CHECK_STR(printed(a, "example.com/a/../b"), S("(invalid)"));
    CHECK_STR(printed(a, "example.com/./b"), S("(invalid)"));
    CHECK_STR(printed(a, "example.com/a//b"), S("(invalid)"));
    CHECK_STR(printed(a, "example.com:0"), S("(invalid)"));
    CHECK_STR(printed(a, "example.com:x"), S("(invalid)"));
    CHECK_STR(printed(a, "b\xc3\xbc"
                         "cher.example"),
              S("(invalid)"));
    CHECK_STR(printed(a, "ftp://example.com"), S("(invalid)"));
    char longest[SITE_RULE_MAX + 8];
    memset(longest, 'a', sizeof longest);
    memcpy(longest, "h.test/", 7);
    longest[7 + SITE_RULE_PATH - 2] = 0;
    CHECK(!str_eq(printed(a, longest), S("(invalid)")));
    longest[7 + SITE_RULE_PATH - 2] = 'a';
    longest[7 + SITE_RULE_PATH - 1] = 0;
    CHECK_STR(printed(a, longest), S("(invalid)"));
    memset(longest, 'a', sizeof longest);
    for (usize i = 60; i < SITE_RULE_MAX; i += 60) longest[i] = '.';
    longest[SITE_RULE_MAX] = 0;
    CHECK_STR(printed(a, longest), S("(invalid)")); // a host of more than 253 bytes
    arena_free(a);
}

static SiteVerdict verdict(const SiteRules *r, const char *url, bool allow, const SiteRule **by) {
    SiteUrl u;
    CHECK(parses(url, &u));
    return site_rules_check(r, &u, allow, by);
}

TEST(site_rules_deny_first_then_allow_then_ask) {
    Arena *a = arena_new(0);
    SiteRules r = {0};
    CHECK(site_rules_add(&r, false, S("*.example.com")));
    CHECK(site_rules_add(&r, false, S("localhost:5173")));
    CHECK(site_rules_add(&r, true, S("ads.example.com")));
    CHECK(site_rules_add(&r, true, S("example.com/private")));
    const SiteRule *by = NULL;
    CHECK_EQ(verdict(&r, "https://www.example.com/", true, &by), SITE_ALLOWED);
    CHECK(by && str_eq(site_rule_print(a, by), S("*.example.com")));
    CHECK_EQ(verdict(&r, "https://ads.example.com/x", true, &by), SITE_DENIED);
    CHECK(by && str_eq(site_rule_print(a, by), S("ads.example.com")));
    CHECK_EQ(verdict(&r, "https://example.com/private/x", true, &by), SITE_DENIED);
    CHECK_EQ(verdict(&r, "https://example.com/public", true, &by), SITE_ALLOWED);
    // A path that may be read otherwise is taken to be under the denied one.
    CHECK_EQ(verdict(&r, "https://example.com/public%2F..%2Fprivate", true, &by), SITE_DENIED);
    CHECK_EQ(verdict(&r, "https://other.test/", true, &by), SITE_ASK);
    CHECK(by == NULL);
    CHECK_EQ(verdict(&r, "http://localhost:5173/", true, NULL), SITE_ALLOWED);
    CHECK_EQ(verdict(&r, "http://localhost:5174/", true, NULL), SITE_ASK);
    // A folder the person has not trusted: no allow rule applies, the deny rules still do.
    CHECK_EQ(verdict(&r, "https://www.example.com/", false, &by), SITE_ASK);
    CHECK(by == NULL);
    CHECK_EQ(verdict(&r, "https://ads.example.com/", false, NULL), SITE_DENIED);
    // Link-local addresses, whatever the rules say.
    CHECK(site_rules_add(&r, false, S("169.254.169.254")));
    CHECK_EQ(verdict(&r, "http://169.254.169.254/latest/meta-data", true, &by), SITE_DENIED);
    CHECK(by == NULL);
    CHECK_EQ(verdict(&r, "http://[fe80::1]/", true, NULL), SITE_DENIED);
    CHECK_EQ(verdict(NULL, "http://[fe80::1]/", true, NULL), SITE_DENIED);
    CHECK_EQ(verdict(NULL, "https://example.com/", true, NULL), SITE_ASK);
    site_rules_free(&r);
    arena_free(a);
}

TEST(site_rules_are_added_once_and_removed) {
    Arena *a = arena_new(0);
    SiteRules r = {0};
    CHECK(site_rules_add(&r, false, S("example.com")));
    CHECK(!site_rules_add(&r, false, S("EXAMPLE.com/")));
    CHECK(!site_rules_add(&r, false, S("not a rule")));
    CHECK(site_rules_add(&r, false, S("example.com:8080")));
    CHECK(site_rules_add(&r, false, S("*.example.com")));
    CHECK(site_rules_add(&r, false, S("example.com/docs")));
    CHECK(site_rules_add(&r, true, S("example.com")));
    CHECK_EQ(r.allow.len, 4);
    CHECK_EQ(r.deny.len, 1);
    CHECK(!site_rules_remove(&r, false, S("other.test")));
    CHECK(!site_rules_remove(&r, false, S("?")));
    CHECK(site_rules_remove(&r, false, S("https://Example.com:8080/")));
    CHECK_EQ(r.allow.len, 3);
    CHECK_EQ(r.deny.len, 1);
    CHECK_STR(site_rule_print(a, &r.allow.items[1]), S("*.example.com"));
    CHECK(site_rules_remove(&r, true, S("example.com")));
    CHECK_EQ(r.deny.len, 0);
    CHECK(!site_rules_remove(&r, true, S("example.com")));
    const JsonValue *list =
        json_parse(a, S("[\"a.test\", 7, \"b.test:1\", \"\", \"a.test\", \"*.c.test/x\"]"), NULL);
    CHECK_EQ(site_rules_add_json(&r, true, list), 2);
    CHECK_EQ(r.deny.len, 3);
    CHECK_EQ(site_rules_add_json(&r, true, NULL), 0);
    CHECK_EQ(site_rules_add_json(&r, true, json_parse(a, S("\"a.test\""), NULL)), 1);
    CHECK_EQ(r.deny.len, 3);
    site_rules_clear(&r);
    CHECK_EQ(r.allow.len + r.deny.len, 0);
    site_rules_free(&r);
    arena_free(a);
}

TEST(site_rules_of_a_project_are_kept_in_a_file) {
    Arena *a = arena_new(0);
    char file[] = "/tmp/wye-web-rules-XXXXXX";
    CHECK(test_temp_file(file));
    unlink(file);
    SiteRules r = {0};
    Str why = S("");
    // No file: no rules, and that is fine.
    CHECK(site_rules_load_project(&r, file, S("/p/one")));
    CHECK_EQ(r.allow.len, 0);
    CHECK(site_rules_save_project(a, file, S("/p/one"), S("Docs.Python.org"), &why));
    CHECK(site_rules_save_project(a, file, S("/p/one"), S("localhost:5173"), &why));
    CHECK(site_rules_save_project(a, file, S("/p/two"), S("*.example.com"), &why));
    // Again: kept once.
    CHECK(site_rules_save_project(a, file, S("/p/one"), S("docs.python.org/"), &why));
    CHECK(!site_rules_save_project(a, file, S("/p/one"), S("no rule"), &why));
    CHECK(str_find(why, S("cannot be a rule")) != STR_NPOS);
    Str text;
    CHECK(os_read_file(a, file, &text));
    CHECK_STR(text, S("{\n    \"/p/one\": [\n        \"docs.python.org\",\n        "
                      "\"localhost:5173\"\n    ],\n    \"/p/two\": [\n        "
                      "\"*.example.com\"\n    ]\n}\n"));
    CHECK(site_rules_load_project(&r, file, S("/p/one")));
    CHECK_EQ(r.allow.len, 2);
    CHECK_EQ(r.deny.len, 0);
    CHECK(site_rules_load_project(&r, file, S("/p/none")));
    CHECK_EQ(r.allow.len, 2);
    // Removed: the other project's stay.
    CHECK(!site_rules_remove_project(a, file, S("/p/one"), S("other.test"), &why));
    CHECK(str_find(why, S("no such rule")) != STR_NPOS);
    CHECK(!site_rules_remove_project(a, file, S("/p/none"), S("docs.python.org"), &why));
    CHECK(!site_rules_remove_project(a, file, S("/p/one"), S("??"), &why));
    CHECK(str_find(why, S("cannot be a rule")) != STR_NPOS);
    CHECK(site_rules_remove_project(a, file, S("/p/one"), S("https://docs.python.org"), &why));
    site_rules_clear(&r);
    CHECK(site_rules_load_project(&r, file, S("/p/one")));
    CHECK_EQ(r.allow.len, 1);
    CHECK_STR(site_rule_print(a, &r.allow.items[0]), S("localhost:5173"));
    site_rules_clear(&r);
    CHECK(site_rules_load_project(&r, file, S("/p/two")));
    CHECK_EQ(r.allow.len, 1);
    // A project is bounded.
    for (u32 i = 0; i < SITE_RULES_PER_PROJECT; i++)
        CHECK(site_rules_save_project(a, file, S("/p/full"), str_fmt(a, "h%u.test", i), &why));
    CHECK(!site_rules_save_project(a, file, S("/p/full"), S("one-more.test"), &why));
    CHECK(str_find(why, S("200 rules already")) != STR_NPOS);
    // One it has already is no failure, even when full.
    CHECK(site_rules_save_project(a, file, S("/p/full"), S("h7.test"), &why));
    // A file that is not what Wye writes is left alone.
    CHECK(os_write_file(file, S("[1, 2]")));
    CHECK(!site_rules_load_project(&r, file, S("/p/one")));
    CHECK(!site_rules_save_project(a, file, S("/p/one"), S("a.test"), &why));
    CHECK(str_find(why, S("not a JSON object")) != STR_NPOS);
    CHECK(!site_rules_remove_project(a, file, S("/p/one"), S("a.test"), &why));
    CHECK(os_read_file(a, file, &text));
    CHECK_STR(text, S("[1, 2]"));
    CHECK(os_write_file(file, S("{\"/p/one\": [\"a.test\"], \"/p/one\": [\"b.test\"]}")));
    site_rules_clear(&r);
    CHECK(site_rules_load_project(&r, file, S("/p/one")));
    CHECK_EQ(r.allow.len, 2);
    CHECK(site_rules_save_project(a, file, S("/p/one"), S("c.test"), &why));
    CHECK(os_read_file(a, file, &text));
    CHECK_STR(text, S("{\n    \"/p/one\": [\n        \"a.test\",\n        \"b.test\",\n        "
                      "\"c.test\"\n    ]\n}\n"));
    // Nowhere to write.
    CHECK(!site_rules_save_project(a, "/nonexistent-folder/web_rules.json", S("/p"), S("a.test"),
                                   &why));
    CHECK(str_find(why, S("cannot be written")) != STR_NPOS);
    unlink(file);
    site_rules_free(&r);
    arena_free(a);
}

// --- what the mutation runs asked for --------------------------------------------------------

TEST(site_url_reads_the_parts_of_an_address_at_their_bounds) {
    Arena *a = arena_new(0);
    // The largest number that is an address, and the first that is not one.
    CHECK_STR(normal(a, "http://4294967295/"), S("http://255.255.255.255/"));
    CHECK_STR(normal(a, "http://0xffffffff/"), S("http://255.255.255.255/"));
    CHECK(!str_eq(normal(a, "http://4294967296/"), S("http://0.0.0.0/")));
    // A digit its base does not have makes it no number at all.
    CHECK(!str_starts_with(normal(a, "http://09.0.0.1/"), S("http://9.")));
    CHECK(!str_starts_with(normal(a, "http://1a.2.3.4/"), S("http://2")));
    CHECK_STR(normal(a, "http://010.0.0.1/"), S("http://8.0.0.1/"));
    CHECK_STR(normal(a, "http://0.0.0.1/"), S("http://0.0.0.1/"));
    // An IPv4 address at the end of an IPv6 one: after six groups at most, each part to 255.
    CHECK_STR(normal(a, "http://[1:2:3:4:5:6:1.2.3.4]/"), S("http://[1:2:3:4:5:6:102:304]/"));
    CHECK_STR(normal(a, "http://[::9:255.255.255.255]/"), S("http://[::9:ffff:ffff]/"));
    CHECK_STR(normal(a, "http://[::9:1.2.3.256]/"), S(""));
    CHECK_STR(normal(a, "http://[1:2:3:4:5:6:7:1.2.3.4]/"), S(""));
    arena_free(a);
}

TEST(site_address_is_another_one_only_when_all_of_its_prefix_says_so) {
    // An IPv4 address inside an IPv6 one is read as IPv4.
    CHECK_EQ(kind_of("http://[::ffff:127.0.0.1]/"), SITE_HOST_LOOPBACK);
    CHECK_EQ(kind_of("http://[64:ff9b::10.0.0.1]/"), SITE_HOST_PRIVATE);
    // One byte short of that prefix, it is not.
    CHECK_EQ(kind_of("http://[::ff00:7f00:1]/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://[64:ff9b::1:a00:1]/"), SITE_HOST_PUBLIC);
    // ::1 is this machine, and nothing that only ends the same way.
    CHECK_EQ(kind_of("http://[::1]/"), SITE_HOST_LOOPBACK);
    CHECK_EQ(kind_of("http://[::101]/"), SITE_HOST_PUBLIC);
    CHECK_EQ(kind_of("http://[::]/"), SITE_HOST_PRIVATE);
}

TEST(site_url_reads_dots_only_where_a_part_is_nothing_else) {
    Arena *a = arena_new(0);
    CHECK_STR(normal(a, "http://h.test/a/%2/b"), S("http://h.test/a/%2/b"));
    CHECK_STR(normal(a, "http://h.test/a/%2e%2/b"), S("http://h.test/a/%2e%2/b"));
    CHECK_STR(normal(a, "http://h.test/a/.%2/b"), S("http://h.test/a/.%2/b"));
    CHECK_STR(normal(a, "http://h.test/a/%2E%2E%2E/b"), S("http://h.test/a/%2E%2E%2E/b"));
    CHECK_STR(normal(a, "http://h.test/a/%2ex/b"), S("http://h.test/a/%2ex/b"));
    CHECK_STR(normal(a, "http://h.test/a/%2f.%2e/b"), S("http://h.test/a/%2f.%2e/b"));
    // A slash or a backslash written as an escape is what a server may read otherwise; the
    // same letters with no percent sign are letters.
    SiteUrl u;
    CHECK(parses("http://h.test/a2fb/c5cd", &u) && !u.path_unclear);
    CHECK(parses("http://h.test/a%2", &u) && !u.path_unclear);
    CHECK(parses("http://h.test/a%2fb", &u) && u.path_unclear);
    CHECK(parses("http://h.test/a%5Cb", &u) && u.path_unclear);
    CHECK(parses("http://h.test/a%2F", &u) && u.path_unclear);
    arena_free(a);
}

// An address of `len` bytes: `start`, then a path of letters.
static const char *padded(Arena *a, const char *start, usize len) {
    char *url = arena_alloc_n(a, char, len + 1);
    memset(url, 'p', len);
    memcpy(url, start, strlen(start));
    return url;
}

TEST(site_url_is_bounded_as_it_is_printed) {
    Arena *a = arena_new(0);
    SiteUrl u;
    CHECK(parses(padded(a, "http://h.test/", SITE_URL_MAX), &u));
    CHECK(!parses(padded(a, "http://h.test/", SITE_URL_MAX + 1), &u));
    CHECK(parses(padded(a, "https://h.test/", SITE_URL_MAX), &u));
    // "1.1" is printed as 1.0.0.1, four bytes longer: those count.
    CHECK(parses(padded(a, "http://1.1/", SITE_URL_MAX - 4), &u));
    CHECK_EQ(site_url_print(a, &u).len, SITE_URL_MAX);
    CHECK_STR(str_from_cstr(refusal(padded(a, "http://1.1/", SITE_URL_MAX - 3))),
              S("the address is too long"));
    CHECK(parses(padded(a, "https://1.1/", SITE_URL_MAX - 4), &u));
    CHECK(!parses(padded(a, "https://1.1/", SITE_URL_MAX - 3), &u));
    // So do the brackets of an IPv6 address, a port, and a query.
    CHECK(parses(padded(a, "http://[0:0:0:0:0:0:0:1]/", SITE_URL_MAX), &u));
    CHECK(parses(padded(a, "http://1.1:8080/", SITE_URL_MAX - 4), &u));
    CHECK(!parses(padded(a, "http://1.1:8080/", SITE_URL_MAX - 3), &u));
    CHECK(parses(padded(a, "http://1.1/?", SITE_URL_MAX - 4), &u));
    CHECK(!parses(padded(a, "http://1.1/?", SITE_URL_MAX - 3), &u));
    // Bytes that are written as escapes are three each.
    char *accents = arena_alloc_n(a, char, 3000);
    memset(accents, 0xc3, 2999);
    memcpy(accents, "http://h.test/", 14);
    CHECK_STR(str_from_cstr(refusal(accents)), S("the address is too long"));
    memcpy(accents, "http://h.test/?", 15);
    CHECK_STR(str_from_cstr(refusal(accents)), S("the address is too long"));
    arena_free(a);
}

TEST(site_url_reference_with_a_scheme_is_a_whole_address) {
    Arena *a = arena_new(0);
    SiteUrl base, u;
    const char *why;
    CHECK(parses("http://h.test/dir/page", &base));
#define RESOLVED(ref)                                                                              \
    (site_url_resolve(&base, S(ref), &u, &why) ? site_url_print(a, &u) : str_from_cstr(why))
    Str other = S("only http:// and https:// addresses are reached");
    CHECK_STR(RESOLVED("HTTPS://Other.Test/p"), S("https://other.test/p"));
    CHECK_STR(RESOLVED("hTTp://other.test/p"), S("http://other.test/p"));
    CHECK_STR(RESOLVED("zed:x"), other);
    CHECK_STR(RESOLVED("Zed:x"), other);
    CHECK_STR(RESOLVED("a:x"), other);
    CHECK_STR(RESOLVED("xzy:x"), other);
    CHECK_STR(RESOLVED("X-Y.Z+1:x"), other);
    CHECK_STR(RESOLVED("h2:x"), other);
    CHECK_STR(RESOLVED("view-source:http://h.test/"), other);
    // What only looks like one is a name beside the page.
    CHECK_STR(RESOLVED("1a:b"), S("http://h.test/dir/1a:b"));
    CHECK_STR(RESOLVED("a_b:c"), S("http://h.test/dir/a_b:c"));
    CHECK_STR(RESOLVED("a b:c"), S("an address has no spaces or control characters"));
    CHECK_STR(RESOLVED("ab"), S("http://h.test/dir/ab"));
    CHECK_STR(RESOLVED(":b"), S("http://h.test/dir/:b"));
    CHECK_STR(RESOLVED("+a:b"), S("http://h.test/dir/+a:b"));
    CHECK_STR(RESOLVED("@:b"), S("http://h.test/dir/@:b"));
    CHECK_STR(RESOLVED("[:b"), S("http://h.test/dir/[:b"));
    CHECK_STR(RESOLVED("`:b"), S("http://h.test/dir/`:b"));
    CHECK_STR(RESOLVED("{:b"), S("http://h.test/dir/{:b"));
    CHECK_STR(RESOLVED("a@:b"), S("http://h.test/dir/a@:b"));
    CHECK_STR(RESOLVED("a[:b"), S("http://h.test/dir/a[:b"));
    CHECK_STR(RESOLVED("a`:b"), S("http://h.test/dir/a`:b"));
    CHECK_STR(RESOLVED("a{:b"), S("http://h.test/dir/a{:b"));
#undef RESOLVED
    arena_free(a);
}

TEST(site_url_refuses_addresses_that_only_start_well) {
    Arena *a = arena_new(0);
    SiteUrl u;
    CHECK(!parses("http://1..2/", &u));
    CHECK(!parses("http://[:1:2:3:4:5:6:7]/", &u));
    CHECK(!parses("http://[]/", &u));
    CHECK(!parses("http://[x::1]/", &u));
    CHECK(!parses("http://[1::x]/", &u));
    // Marks that are no spaces are kept as they are.
    CHECK_STR(normal(a, "http://h.test/a!b"), S("http://h.test/a!b"));
    // Only a slash and a backslash written as escapes make a path unclear.
    CHECK(parses("http://h.test/a%5Bb%5bc%2Ed%2Gd", &u) && !u.path_unclear);
    // An IPv6 host is printed between brackets, and those count in its length.
    char *url = arena_alloc_n(a, char, SITE_URL_MAX + 1);
    memset(url, 'p', SITE_URL_MAX);
    memcpy(url, "http://[::1]/\xc3", 14);
    url[SITE_URL_MAX - 2] = 0;
    CHECK(parses(url, &u));
    CHECK_EQ(site_url_print(a, &u).len, SITE_URL_MAX);
    url[SITE_URL_MAX - 2] = 'p';
    url[SITE_URL_MAX - 1] = 0;
    CHECK(!parses(url, &u));
    arena_free(a);
}

TEST(site_rule_of_an_ipv6_address_matches_no_name) {
    SiteRule r;
    SiteUrl u;
    CHECK(site_rule_parse(S("[::1]"), &r));
    CHECK(parses("http://[::1]/", &u) && site_rule_matches(&r, &u));
    CHECK(parses("http://127.0.0.1/", &u) && !site_rule_matches(&r, &u));
    CHECK(parses("http://example.com/", &u) && !site_rule_matches(&r, &u));
    CHECK(site_rule_parse(S("example.com"), &r));
    CHECK(parses("http://[::1]/", &u) && !site_rule_matches(&r, &u));
}

TEST(site_rules_of_a_project_say_when_their_file_cannot_be_written) {
    Arena *a = arena_new(0);
    Str error = S("untouched");
    char file[] = "/tmp/wye-web-rules-XXXXXX";
    CHECK(test_temp_file(file));
    // A folder stands where the file should be.
    unlink(file);
    CHECK(mkdir(file, 0700) == 0);
    CHECK(!site_rules_save_project(a, file, S("/p"), S("example.com"), &error));
    CHECK(str_ends_with(error, S(" cannot be written")));
    rmdir(file);
    error = S("untouched");
    CHECK(site_rules_save_project(a, file, S("/p"), S("example.com"), &error));
    CHECK_STR(error, S("untouched"));
    unlink(file);
    arena_free(a);
}
