#include "browser/site_rules.h"

#include "platform/os.h"

#include <stdio.h>
#include <string.h>

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static int hex_value(char c) {
    if (is_digit(c)) return c - '0';
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool starts_with_nocase(Str s, const char *prefix) {
    usize n = strlen(prefix);
    if (s.len < n) return false;
    for (usize i = 0; i < n; i++)
        if (lower(s.ptr[i]) != prefix[i]) return false;
    return true;
}

// --- addresses ----------------------------------------------------------------------------

// One part of an IPv4 address as browsers read it: decimal, octal after a 0, hexadecimal
// after 0x. False when it is none of them or does not fit 32 bits.
static bool ipv4_part(Str s, u64 *out) {
    u32 base = 10;
    if (s.len >= 2 && s.ptr[0] == '0' && (s.ptr[1] | 0x20) == 'x') {
        base = 16;
        s = str_sub(s, 2, s.len);
    } else if (s.len >= 2 && s.ptr[0] == '0') {
        base = 8;
        s = str_sub(s, 1, s.len);
    } else if (!s.len) {
        return false;
    }
    u64 v = 0;
    for (usize i = 0; i < s.len; i++) {
        int d = hex_value(s.ptr[i]);
        if (d < 0 || (u32)d >= base) return false;
        v = v * base + (u32)d;
        if (v > 0xffffffffull) return false;
    }
    *out = v;
    return true;
}

// An IPv4 address in any of the ways a browser takes: one to four parts, the last filling the
// bytes the others leave ("127.1", "0x7f000001", "2130706433").
static bool ipv4_parse(Str s, u8 out[4]) {
    u64 parts[4];
    u32 n = 0;
    while (n < 4) {
        usize dot = MIN(str_find_char(s, '.'), s.len);
        if (!ipv4_part(str_sub(s, 0, dot), &parts[n++])) return false;
        if (dot == s.len) {
            s = S("");
            break;
        }
        s = str_sub(s, dot + 1, s.len);
        if (!s.len) return false; // a dot with nothing after it
    }
    if (s.len) return false; // a fifth part
    u64 last = parts[n - 1], room = 1ull << (8 * (5 - n));
    if (last >= room) return false;
    for (u32 i = 0; i + 1 < n; i++) {
        if (parts[i] > 255) return false;
        out[i] = (u8)parts[i];
    }
    for (u32 i = n - 1; i < 4; i++) out[i] = (u8)(last >> (8 * (3 - i)));
    return true;
}

// The four decimal numbers that may end an IPv6 address, with no zero before a digit.
static bool ipv4_plain(Str s, u8 out[4]) {
    for (u32 i = 0; i < 4; i++) {
        usize dot = MIN(str_find_char(s, '.'), s.len);
        if (!dot || dot > 3 || (dot > 1 && s.ptr[0] == '0')) return false;
        u32 v = 0;
        for (usize k = 0; k < dot; k++) {
            if (!is_digit(s.ptr[k])) return false;
            v = v * 10 + (u32)(s.ptr[k] - '0');
        }
        if (v > 255 || (dot == s.len) != (i == 3)) return false;
        out[i] = (u8)v;
        s = str_sub(s, MIN(dot + 1, s.len), s.len);
    }
    return true;
}

static bool ipv6_parse(Str s, u8 out[16]) {
    u16 groups[8] = {0}; // mutate: ignore (every group is written below)
    u32 n = 0;
    i32 gap = -1; // the group "::" stands before
    usize i = 0;
    if (str_starts_with(s, S("::"))) {
        gap = 0;
        i = 2;
    } else if (!s.len || s.ptr[0] == ':') {
        return false;
    }
    while (i < s.len) {
        if (n == 8) return false;
        usize j = i;
        u32 v = 0;
        while (j < s.len && j - i < 4 && hex_value(s.ptr[j]) >= 0)
            v = v * 16 + (u32)hex_value(s.ptr[j++]);
        if (j < s.len && s.ptr[j] == '.') {
            u8 v4[4];
            if (n > 6 || !ipv4_plain(str_sub(s, i, s.len), v4)) return false;
            groups[n++] = (u16)(v4[0] << 8 | v4[1]);
            groups[n++] = (u16)(v4[2] << 8 | v4[3]);
            break;
        }
        if (j == i) return false;
        groups[n++] = (u16)v;
        i = j;
        if (i == s.len) break;
        if (s.ptr[i++] != ':' || i == s.len) return false;
        if (s.ptr[i] == ':') {
            if (gap >= 0) return false;
            gap = (i32)n;
            i++;
        }
    }
    if (gap < 0 ? n != 8 : n == 8) return false;
    if (gap >= 0) {
        u32 moved = n - (u32)gap;
        memmove(&groups[8 - moved], &groups[gap], moved * sizeof groups[0]);
        memset(&groups[gap], 0, (8 - n) * sizeof groups[0]);
    }
    for (u32 k = 0; k < 8; k++) {
        out[2 * k] = (u8)(groups[k] >> 8);
        out[2 * k + 1] = (u8)groups[k];
    }
    return true;
}

// An IPv6 address in its short form: lower case, the longest run of zero groups as "::".
static void ipv6_print(const u8 a[16], char *out, usize cap) {
    u16 groups[8];
    for (u32 k = 0; k < 8; k++) groups[k] = (u16)(a[2 * k] << 8 | a[2 * k + 1]);
    u32 best = 8, best_len = 1;
    for (u32 k = 0; k < 8;) {
        u32 end = k;
        while (end < 8 && !groups[end]) end++;
        if (end - k > best_len) {
            best = k;
            best_len = end - k;
        }
        k = end > k ? end : k + 1;
    }
    usize len = 0;
    out[0] = 0; // mutate: ignore (written over at once)
    for (u32 k = 0; k < 8 && len + 8 < cap;) {
        if (k == best) {
            len += (usize)snprintf(out + len, cap - len, "::"); // mutate: ignore (room for any)
            k += best_len;
            continue;
        }
        bool colon = k > 0 && k != best + best_len;
        len += (usize)snprintf(out + len, cap - len, "%s%x", colon ? ":" : "", groups[k]);
        k++;
    }
}

SiteHost site_address_kind(const u8 *b, bool v6) {
    static const u8 k_mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    static const u8 k_nat64[12] = {0, 0x64, 0xff, 0x9b, 0, 0, 0, 0, 0, 0, 0, 0};
    static const u8 k_zero[16] = {0};
    if (v6) {
        // An IPv4 address written as an IPv6 one is what it is as IPv4.
        if (!memcmp(b, k_mapped, 12) || !memcmp(b, k_nat64, 12))
            return site_address_kind(b + 12, false);
        if (!memcmp(b, k_zero, 15) && b[15] == 1) return SITE_HOST_LOOPBACK;
        if (!memcmp(b, k_zero, 16)) return SITE_HOST_PRIVATE;
        if (b[0] == 0xfe && (b[1] & 0xc0) == 0x80) return SITE_HOST_LINK_LOCAL;
        if ((b[0] & 0xfe) == 0xfc) return SITE_HOST_PRIVATE;
        return SITE_HOST_PUBLIC;
    }
    if (b[0] == 127) return SITE_HOST_LOOPBACK;
    if (b[0] == 169 && b[1] == 254) return SITE_HOST_LINK_LOCAL;
    if (b[0] == 10 || b[0] == 0) return SITE_HOST_PRIVATE;
    if (b[0] == 172 && (b[1] & 0xf0) == 16) return SITE_HOST_PRIVATE;
    if (b[0] == 192 && b[1] == 168) return SITE_HOST_PRIVATE;
    if (b[0] == 100 && (b[1] & 0xc0) == 64) return SITE_HOST_PRIVATE;
    return SITE_HOST_PUBLIC;
}

// --- hosts --------------------------------------------------------------------------------

typedef struct Host {
    char name[256];
    bool ip, ipv6;
    u8 address[16];
} Host;

// Whether the last label says the host is a number: browsers then read all of it as an IPv4
// address, or refuse it.
static bool ends_in_number(Str host) {
    usize start = host.len;
    while (start > 0 && host.ptr[start - 1] != '.') start--;
    Str last = str_sub(host, start, host.len);
    if (!last.len) return false;
    if (last.len >= 2 && last.ptr[0] == '0' && (last.ptr[1] | 0x20) == 'x') {
        for (usize i = 2; i < last.len; i++)
            if (hex_value(last.ptr[i]) < 0) return false;
        return true;
    }
    for (usize i = 0; i < last.len; i++)
        if (!is_digit(last.ptr[i])) return false;
    return true;
}

// A host as it is written between the scheme and the path, brackets included for IPv6.
static bool host_parse(Str s, Host *out, const char **error) {
    memset(out, 0, sizeof *out);
    *error = "the address names no valid host";
    if (s.len && s.ptr[0] == '[') {
        if (s.len < 4 || s.ptr[s.len - 1] != ']' ||
            !ipv6_parse(str_sub(s, 1, s.len - 1), out->address))
            return false;
        out->ip = out->ipv6 = true;
        ipv6_print(out->address, out->name, sizeof out->name);
        return true;
    }
    if (s.len && s.ptr[s.len - 1] == '.') s.len--;
    if (!s.len || s.len > SITE_HOST_MAX) return false;
    usize label = 0;
    for (usize i = 0; i < s.len; i++) {
        char c = lower(s.ptr[i]);
        if ((u8)c >= 0x80) {
            *error = "a host with letters that are not ASCII has to be written in punycode";
            return false;
        }
        if (c == '.') {
            if (!label) return false;
            label = 0;
        } else if ((c >= 'a' && c <= 'z') || is_digit(c) || c == '-' || c == '_') {
            if (++label > 63) return false;
        } else {
            return false;
        }
        out->name[i] = c;
    }
    if (!label) return false;
    Str name = {out->name, s.len};
    if (!ends_in_number(name)) return true;
    if (!ipv4_parse(name, out->address)) return false;
    out->ip = true;
    // Nothing of the number as it was written stays after the address: a host is the same
    // bytes however it was written.
    memset(out->name, 0, sizeof out->name);
    snprintf(out->name, sizeof out->name, "%u.%u.%u.%u", out->address[0], out->address[1],
             out->address[2], out->address[3]);
    return true;
}

// "host", "host:port" or "[v6]:port", the port 0 when none is written.
static bool authority_parse(Str s, Host *host, u16 *port, const char **error) {
    *port = 0;
    usize colon = s.len;
    if (s.len && s.ptr[0] == '[') {
        usize close = str_find_char(s, ']');
        if (close == STR_NPOS) {
            *error = "the address names no valid host";
            return false;
        }
        if (close + 1 < s.len) {
            if (s.ptr[close + 1] != ':') {
                *error = "the address names no valid host";
                return false;
            }
            colon = close + 1;
        }
    } else {
        for (usize i = s.len; i > 0; i--)
            if (s.ptr[i - 1] == ':') {
                colon = i - 1;
                break;
            }
    }
    if (colon < s.len) {
        Str digits = str_sub(s, colon + 1, s.len);
        u32 v = 0;
        for (usize i = 0; i < digits.len; i++) {
            if (!is_digit(digits.ptr[i]) || digits.len > 5) {
                *error = "the address has a port that is not a number";
                return false;
            }
            v = v * 10 + (u32)(digits.ptr[i] - '0');
        }
        if (digits.len && (!v || v > 65535)) {
            *error = "the address has a port that is not a number";
            return false;
        }
        *port = (u16)v;
    }
    return host_parse(str_sub(s, 0, colon), host, error);
}

// --- an address ---------------------------------------------------------------------------

// Whether a part of a path is "." or "..", written plainly or with its dots as escapes.
static u32 dots_of(Str part) {
    u32 dots = 0;
    for (usize i = 0; i < part.len;) {
        if (part.ptr[i] == '.') {
            i++;
        } else if (i + 2 < part.len && part.ptr[i] == '%' && part.ptr[i + 1] == '2' &&
                   (part.ptr[i + 2] | 0x20) == 'e') {
            i += 3;
        } else {
            return 0;
        }
        if (++dots > 2) return 0;
    }
    return dots;
}

// Copies text into out with the bytes that are not ASCII, and the double quote, written as
// escapes. False when it does not fit.
static bool put_escaped(char *out, usize cap, usize *len, Str text) {
    for (usize i = 0; i < text.len; i++) {
        u8 c = (u8)text.ptr[i];
        if (c >= 0x80 || c == '"') {
            if (*len + 4 > cap) return false;
            *len += (usize)snprintf(out + *len, cap - *len, "%%%02X", c);
        } else {
            if (*len + 2 > cap) return false; // mutate: ignore (an address is bounded tighter)
            out[(*len)++] = (char)c;
            out[*len] = 0;
        }
    }
    return true;
}

// The path with its "." and ".." parts resolved, from '/'. An empty part is kept: "/a//b" is
// not "/a/b" to every server.
static bool path_normalize(Str path, char *out, usize cap, bool *unclear) {
    usize len = 0;
    bool folder = false; // the path ends at a "." or "..": it names a folder
    out[0] = 0;          // mutate: ignore (a path gets its first slash below)
    while (path.len) {
        path = str_sub(path, 1, path.len); // the slash
        usize slash = MIN(str_find_char(path, '/'), path.len);
        Str part = str_sub(path, 0, slash);
        path = str_sub(path, slash, path.len);
        u32 dots = dots_of(part);
        folder = dots && !path.len;
        if (dots == 2) {
            while (len > 0 && out[len - 1] != '/') len--;
            if (len > 0) len--;
            out[len] = 0;
        }
        if (dots) continue;
        if (len + 2 > cap) return false;
        out[len++] = '/';
        out[len] = 0;
        if (!put_escaped(out, cap, &len, part)) return false;
    }
    if (!len || (folder && out[len - 1] != '/')) {
        if (len + 2 > cap) return false; // mutate: ignore (an address is bounded tighter)
        out[len++] = '/';
        out[len] = 0;
    }
    for (usize i = 0; i < len; i++) {
        bool escape = out[i] == '%' && i + 2 < len;
        if ((escape && out[i + 1] == '2' && (out[i + 2] | 0x20) == 'f') ||
            (escape && out[i + 1] == '5' && (out[i + 2] | 0x20) == 'c'))
            *unclear = true;
    }
    // Nothing of a part that ".." took away stays after the end: an address is the same bytes
    // however it was written.
    memset(out + len, 0, cap - len);
    return true;
}

bool site_url_parse(Str url, SiteUrl *out, const char **error) {
    static const char k_scheme[] = "only http:// and https:// addresses are reached";
    static const char k_long[] = "the address is too long";
    memset(out, 0, sizeof *out);
    *error = k_scheme;
    if (url.len > SITE_URL_MAX) {
        *error = k_long;
        return false;
    }
    for (usize i = 0; i < url.len; i++)
        if ((u8)url.ptr[i] <= 0x20 || url.ptr[i] == 0x7f) {
            *error = "an address has no spaces or control characters";
            return false;
        }
    if (starts_with_nocase(url, "https://")) {
        out->https = true;
        url = str_sub(url, 8, url.len);
    } else if (starts_with_nocase(url, "http://")) {
        url = str_sub(url, 7, url.len);
    } else {
        return false;
    }
    usize end = 0;
    while (end < url.len && url.ptr[end] != '/' && url.ptr[end] != '?' && url.ptr[end] != '#')
        end++;
    Str authority = str_sub(url, 0, end);
    if (str_find_char(authority, '@') != STR_NPOS) {
        *error = "an address with a user name in it is not reached";
        return false;
    }
    Host host;
    if (!authority_parse(authority, &host, &out->port, error)) return false;
    memcpy(out->host, host.name, sizeof out->host);
    memcpy(out->address, host.address, sizeof out->address);
    out->ip = host.ip;
    out->ipv6 = host.ipv6;
    if (!out->port) out->port = out->https ? 443 : 80;
    Str rest = str_sub(url, end, url.len);
    rest = str_sub(rest, 0, MIN(str_find_char(rest, '#'), rest.len));
    usize q = MIN(str_find_char(rest, '?'), rest.len);
    Str query = str_sub(rest, q, rest.len);
    usize qlen = 0;
    *error = k_long;
    // A backslash in the path is a slash to a browser, and so it is here.
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, str_sub(rest, 0, q));
    for (usize i = 0; i < q; i++) // mutate: ignore (the byte after is the copy's terminator)
        if (path[i] == '\\') path[i] = '/';
    bool fits = path_normalize((Str){path, q}, out->path, sizeof out->path, &out->path_unclear);
    scratch_end(scratch);
    if (!fits) return false;
    if (query.len > 1 && !put_escaped(out->query, sizeof out->query, &qlen, query)) return false;
    // What is printed has to parse again: the whole of it within the bound, which an address
    // written short ("1.1") or with letters made escapes may pass.
    char port[8] = "";
    if (out->port != (out->https ? 443 : 80)) snprintf(port, sizeof port, ":%u", out->port);
    usize printed = (out->https ? 8 : 7) + strlen(out->host) + (out->ipv6 ? 2 : 0) + strlen(port) +
                    strlen(out->path) + qlen;
    if (printed > SITE_URL_MAX) return false;
    *error = NULL;
    return true;
}

Str site_url_site(Arena *arena, const SiteUrl *u) {
    bool plain = u->port == (u->https ? 443 : 80);
    const char *open = u->ipv6 ? "[" : "", *close = u->ipv6 ? "]" : "";
    if (plain) return str_fmt(arena, "%s%s%s", open, u->host, close);
    return str_fmt(arena, "%s%s%s:%u", open, u->host, close, u->port);
}

Str site_url_print(Arena *arena, const SiteUrl *u) {
    Str site = site_url_site(arena, u);
    return str_fmt(arena, "%s://%.*s%s%s", u->https ? "https" : "http", STR_ARG(site), u->path,
                   u->query);
}

static bool has_scheme(Str s) {
    if (!s.len || !((s.ptr[0] | 0x20) >= 'a' && (s.ptr[0] | 0x20) <= 'z')) return false;
    for (usize i = 1; i < s.len; i++) {
        char c = s.ptr[i];
        if (c == ':') return true;
        bool part = ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || is_digit(c) || c == '+' ||
                    c == '-' || c == '.';
        if (!part) return false;
    }
    return false;
}

bool site_url_resolve(const SiteUrl *base, Str ref, SiteUrl *out, const char **error) {
    ref = str_trim(ref);
    if (has_scheme(ref)) return site_url_parse(ref, out, error);
    ArenaMark scratch = scratch_begin(NULL);
    Str site = site_url_site(scratch.arena, base);
    const char *scheme = base->https ? "https" : "http";
    Str whole;
    if (str_starts_with(ref, S("//"))) {
        whole = str_fmt(scratch.arena, "%s:%.*s", scheme, STR_ARG(ref));
    } else if (str_starts_with(ref, S("/"))) {
        whole = str_fmt(scratch.arena, "%s://%.*s%.*s", scheme, STR_ARG(site), STR_ARG(ref));
    } else if (!ref.len || ref.ptr[0] == '#') {
        whole = site_url_print(scratch.arena, base);
    } else if (ref.ptr[0] == '?') {
        whole = str_fmt(scratch.arena, "%s://%.*s%s%.*s", scheme, STR_ARG(site), base->path,
                        STR_ARG(ref));
    } else {
        // Beside the last part of the base's path.
        usize dir = strlen(base->path);
        while (dir > 0 && base->path[dir - 1] != '/') dir--; // mutate: ignore (it starts with /)
        whole = str_fmt(scratch.arena, "%s://%.*s%.*s%.*s", scheme, STR_ARG(site), (int)dir,
                        base->path, STR_ARG(ref));
    }
    bool ok = site_url_parse(whole, out, error);
    scratch_end(scratch); // mutate: ignore (a leak, which no test on macOS sees)
    return ok;
}

SiteHost site_url_host(const SiteUrl *u) {
    static const char *const k_local[] = {".localhost", ".local", ".test",
                                          ".internal",  ".lan",   ".home.arpa"};
    if (u->ip) return site_address_kind(u->address, u->ipv6);
    Str host = str_from_cstr(u->host);
    if (str_find_char(host, '.') == STR_NPOS) return SITE_HOST_LOCAL;
    for (usize i = 0; i < ARRAY_LEN(k_local); i++)
        if (str_ends_with(host, str_from_cstr(k_local[i]))) return SITE_HOST_LOCAL;
    return SITE_HOST_PUBLIC;
}

// --- rules --------------------------------------------------------------------------------

bool site_rule_parse(Str text, SiteRule *out) {
    memset(out, 0, sizeof *out);
    text = str_trim(text);
    if (!text.len || text.len > SITE_RULE_MAX) return false;
    if (starts_with_nocase(text, "https://"))
        text = str_sub(text, 8, text.len);
    else if (starts_with_nocase(text, "http://"))
        text = str_sub(text, 7, text.len);
    for (usize i = 0; i < text.len; i++) {
        u8 c = (u8)text.ptr[i];
        if (c <= 0x20 || c >= 0x7f || c == '?' || c == '#' || c == '\\' || c == '@' || c == '%')
            return false;
    }
    if (str_starts_with(text, S("*."))) {
        out->subdomains = true;
        text = str_sub(text, 2, text.len);
    }
    usize slash = MIN(str_find_char(text, '/'), text.len);
    Host host;
    const char *error;
    if (!authority_parse(str_sub(text, 0, slash), &host, &out->port, &error)) return false;
    if (out->subdomains && host.ip) return false;
    memcpy(out->host, host.name, sizeof out->host);
    out->ipv6 = host.ipv6;
    Str path = str_sub(text, slash, text.len);
    while (path.len && path.ptr[path.len - 1] == '/') path.len--;
    if (path.len >= sizeof out->path) return false;
    // A rule's path is matched as written: one with parts to resolve would match nothing.
    for (Str rest = path; rest.len;) {
        rest = str_sub(rest, 1, rest.len);
        usize next = MIN(str_find_char(rest, '/'), rest.len);
        Str part = str_sub(rest, 0, next);
        if (!part.len || str_eq(part, S(".")) || str_eq(part, S(".."))) return false;
        rest = str_sub(rest, next, rest.len);
    }
    memcpy(out->path, path.ptr, path.len);
    return true;
}

Str site_rule_print(Arena *arena, const SiteRule *r) {
    char port[8] = "";
    if (r->port) snprintf(port, sizeof port, ":%u", r->port);
    return str_fmt(arena, "%s%s%s%s%s%s", r->subdomains ? "*." : "", r->ipv6 ? "[" : "", r->host,
                   r->ipv6 ? "]" : "", port, r->path);
}

// Whether the rule names the address's host and port.
static bool site_matches(const SiteRule *r, const SiteUrl *u) {
    if (u->port != (r->port ? r->port : u->https ? 443 : 80)) return false;
    if (r->ipv6 != u->ipv6) return false;
    if (!strcmp(r->host, u->host)) return true;
    usize rule = strlen(r->host), host = strlen(u->host);
    return r->subdomains && !u->ip && host > rule && u->host[host - rule - 1] == '.' &&
           !strcmp(u->host + host - rule, r->host);
}

static bool path_matches(const SiteRule *r, const SiteUrl *u) {
    usize n = strlen(r->path);
    return !strncmp(u->path, r->path, n) && (u->path[n] == 0 || u->path[n] == '/');
}

bool site_rule_matches(const SiteRule *r, const SiteUrl *u) {
    if (!site_matches(r, u)) return false;
    if (!r->path[0]) return true;
    // A path a server may read otherwise is not known to be under the rule's.
    return !u->path_unclear && path_matches(r, u);
}

static bool same_rule(const SiteRule *a, const SiteRule *b) {
    return a->subdomains == b->subdomains && a->ipv6 == b->ipv6 && a->port == b->port &&
           !strcmp(a->host, b->host) && !strcmp(a->path, b->path);
}

void site_rules_clear(SiteRules *r) {
    array_clear(&r->allow);
    array_clear(&r->deny);
}

void site_rules_free(SiteRules *r) {
    array_free(&r->allow);
    array_free(&r->deny); // mutate: ignore (a leak, which no test on macOS sees)
}

static i64 rule_index(const SiteRules *r, bool deny, const SiteRule *rule) {
    usize count = deny ? r->deny.len : r->allow.len;
    const SiteRule *items = deny ? r->deny.items : r->allow.items;
    for (usize i = 0; i < count; i++)
        if (same_rule(&items[i], rule)) return (i64)i;
    return -1;
}

bool site_rules_add(SiteRules *r, bool deny, Str rule) {
    SiteRule parsed;
    if (!site_rule_parse(rule, &parsed) || rule_index(r, deny, &parsed) >= 0) return false;
    if (deny)
        array_push(&r->deny, parsed);
    else
        array_push(&r->allow, parsed);
    return true;
}

u32 site_rules_add_json(SiteRules *r, bool deny, const JsonValue *list) {
    if (!list) return 0;
    if (list->type != JSON_ARRAY) return 1;
    u32 bad = 0;
    for (u32 i = 0; i < list->item_count; i++) {
        const JsonValue *v = list->items[i];
        SiteRule parsed;
        if (v->type != JSON_STRING || !site_rule_parse(v->string, &parsed))
            bad++;
        else
            site_rules_add(r, deny, v->string);
    }
    return bad;
}

bool site_rules_remove(SiteRules *r, bool deny, Str rule) {
    SiteRule parsed;
    if (!site_rule_parse(rule, &parsed)) return false;
    i64 at = rule_index(r, deny, &parsed);
    if (at < 0) return false;
    if (deny)
        array_remove(&r->deny, (usize)at);
    else
        array_remove(&r->allow, (usize)at);
    return true;
}

SiteVerdict site_rules_check(const SiteRules *rules, const SiteUrl *u, bool allow,
                             const SiteRule **by) {
    if (by) *by = NULL;
    if (site_url_host(u) == SITE_HOST_LINK_LOCAL) return SITE_DENIED;
    for (usize i = 0; rules && i < rules->deny.len; i++) {
        const SiteRule *r = &rules->deny.items[i];
        // A path that may be read otherwise is taken to be under a denied one.
        if (!site_matches(r, u) || (r->path[0] && !u->path_unclear && !path_matches(r, u)))
            continue;
        if (by) *by = r;
        return SITE_DENIED;
    }
    for (usize i = 0; rules && allow && i < rules->allow.len; i++) {
        if (!site_rule_matches(&rules->allow.items[i], u)) continue;
        if (by) *by = &rules->allow.items[i];
        return SITE_ALLOWED;
    }
    return SITE_ASK;
}

// --- the project's file ---------------------------------------------------------------------

bool site_rules_load_project(SiteRules *r, const char *file, Str project) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool ok = true;
    if (os_read_file(scratch.arena, file, &text)) {
        const JsonValue *root = json_parse(scratch.arena, text, NULL);
        if (!root || root->type != JSON_OBJECT) ok = false;
        for (u32 i = 0; ok && i < root->member_count; i++)
            if (str_eq(root->members[i].key, project))
                site_rules_add_json(r, false, root->members[i].value);
    }
    scratch_end(scratch); // mutate: ignore (the scratch arena is held longer, nothing else)
    return ok;
}

// Writes the file again with the project's list changed: `add` joins it, `remove` leaves it.
static bool project_write(Arena *arena, const char *file, Str project, const SiteRule *add,
                          const SiteRule *remove, Str *error) {
    ArenaMark scratch = scratch_begin(arena);
    Str text;
    bool ok = false;
    const JsonValue *root = NULL;
    if (os_read_file(scratch.arena, file, &text)) {
        root = json_parse(scratch.arena, text, NULL);
        if (!root || root->type != JSON_OBJECT) {
            *error = str_fmt(arena, "%s is not a JSON object", file);
            scratch_end(scratch); // mutate: ignore (the scratch arena is held longer)
            return false;
        }
    }
    SiteRules rules = {0};
    for (u32 i = 0; root && i < root->member_count; i++)
        if (str_eq(root->members[i].key, project))
            site_rules_add_json(&rules, false, root->members[i].value);
    if (remove) {
        i64 at = rule_index(&rules, false, remove);
        if (at < 0) {
            *error = str_fmt(arena, "the project has no such rule");
            goto done;
        }
        array_remove(&rules.allow, (usize)at);
    } else if (rule_index(&rules, false, add) < 0) {
        if (rules.allow.len >= SITE_RULES_PER_PROJECT) {
            *error = str_fmt(arena, "this project has %u rules already", SITE_RULES_PER_PROJECT);
            goto done;
        }
        array_push(&rules.allow, *add);
    }
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 4);
    json_begin_object(&w);
    bool written = false;
    for (u32 i = 0; i <= (root ? root->member_count : 0); i++) {
        bool last = !root || i == root->member_count;
        if (last && written) break;
        Str key = last ? project : root->members[i].key;
        if (!last && !str_eq(key, project)) {
            json_key(&w, str_cstr(scratch.arena, key));
            json_write_value(&w, root->members[i].value);
            continue;
        }
        if (written) continue; // the key written twice: once is enough
        written = true;
        json_key(&w, str_cstr(scratch.arena, key));
        json_begin_array(&w);
        for (usize k = 0; k < rules.allow.len; k++)
            json_write_str(&w, site_rule_print(scratch.arena, &rules.allow.items[k]));
        json_end_array(&w);
    }
    json_end_object(&w);
    array_push(&out, '\n');
    ok = os_write_file(file, (Str){(const char *)out.items, out.len});
    array_free(&out); // mutate: ignore (only a leak)
    if (!ok) *error = str_fmt(arena, "%s cannot be written", file);
done:
    site_rules_free(&rules); // mutate: ignore (only a leak)
    scratch_end(scratch);    // mutate: ignore (the scratch arena is held longer, nothing else)
    return ok;
}

bool site_rules_save_project(Arena *arena, const char *file, Str project, Str rule, Str *error) {
    SiteRule parsed;
    if (!site_rule_parse(rule, &parsed)) {
        *error = str_fmt(arena, "\"%.*s\" cannot be a rule", (int)MIN(rule.len, 80), rule.ptr);
        return false;
    }
    return project_write(arena, file, project, &parsed, NULL, error);
}

bool site_rules_remove_project(Arena *arena, const char *file, Str project, Str rule, Str *error) {
    SiteRule parsed;
    if (!site_rule_parse(rule, &parsed)) {
        *error = str_fmt(arena, "\"%.*s\" cannot be a rule", (int)MIN(rule.len, 80), rule.ptr);
        return false;
    }
    return project_write(arena, file, project, NULL, &parsed, error);
}
