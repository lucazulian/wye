// Tests of MCP servers at an address: the loopback HTTP server (net/http_serve.c), OAuth
// (net/oauth.c), the Streamable HTTP transport (ai/mcp_http.c), MCP over it with sessions,
// sign-ins and permissions (ai/mcp.c), and the host of MCP Apps (ai/mcp_apps.c). The other side
// is tests/fake_mcp_http.c, a child process on a loopback socket; the browser is played by the
// test with the HTTP client. Nothing here reaches a network.
#include "test.h"

#include "ai/mcp.h"
#include "ai/mcp_apps.h"
#include "ai/mcp_http.h"
#include "net/http.h"
#include "net/http_serve.h"
#include "net/oauth.h"
#include "platform/channel.h"
#include "platform/os.h"
#include "platform/process.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static Str buf_text(const ByteBuf *b) {
    return (Str){(const char *)b->items, b->len};
}

static void collect(void *user, Str bytes) {
    array_append((ByteBuf *)user, (const u8 *)bytes.ptr, bytes.len);
}

// --- the loopback server ---------------------------------------------------------------------

TEST(http_serve_parse_a_request) {
    HttpServeRequest r;
    usize used = 0;
    Str get = S("GET /callback?code=a%20b&state=x+y HTTP/1.1\r\nHost: 127.0.0.1:9\r\n\r\nrest");
    CHECK_EQ(http_serve_parse(get, &r, &used), 1);
    CHECK_EQ(used, get.len - 4);
    CHECK_STR(r.method, S("GET"));
    CHECK_STR(r.path, S("/callback"));
    CHECK_STR(r.query, S("code=a%20b&state=x+y"));
    Str host;
    CHECK(http_serve_header(&r, "host", &host));
    CHECK_STR(host, S("127.0.0.1:9"));
    CHECK(!http_serve_header(&r, "Origin", &host));
    Str post = S("POST /rpc/t HTTP/1.1\r\nContent-Length: 5\r\n\r\nhello");
    CHECK_EQ(http_serve_parse(post, &r, &used), 1);
    CHECK_STR(r.body, S("hello"));
    // Not yet whole: the head, then the body.
    CHECK_EQ(http_serve_parse(S("GET / HTTP/1.1\r\nHost: x"), &r, &used), 0);
    CHECK_EQ(http_serve_parse(str_sub(post, 0, post.len - 1), &r, &used), 0);
    // Not taken: a chunked body, a line that is not a request, a body too long.
    CHECK_EQ(
        http_serve_parse(S("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n"), &r, &used),
        -1);
    CHECK_EQ(http_serve_parse(S("hello there\r\n\r\n"), &r, &used), -1);
    CHECK_EQ(
        http_serve_parse(S("POST / HTTP/1.1\r\nContent-Length: 99999999999\r\n\r\n"), &r, &used),
        -1);
    CHECK_EQ(http_serve_parse(S("POST / HTTP/1.1\r\nContent-Length: 1x\r\n\r\n"), &r, &used), -1);
}

TEST(http_serve_refuses_malformed_heads) {
    HttpServeRequest r;
    usize used = 0;
    // A method longer than any there is, or none; a header without a name, a colon, or with a
    // space in its name.
    CHECK_EQ(http_serve_parse(S("ABCDEFGHIJKLMNOPQ / HTTP/1.1\r\n\r\n"), &r, &used), -1);
    CHECK_EQ(http_serve_parse(S("ABCDEFGHIJKLMNOP / HTTP/1.1\r\n\r\n"), &r, &used), 1);
    CHECK_EQ(http_serve_parse(S(" / HTTP/1.1\r\n\r\n"), &r, &used), -1);
    CHECK_EQ(http_serve_parse(S("GET / HTTP/1.1\r\nno colon\r\n\r\n"), &r, &used), -1);
    CHECK_EQ(http_serve_parse(S("GET / HTTP/1.1\r\n: v\r\n\r\n"), &r, &used), -1);
    CHECK_EQ(http_serve_parse(S("GET / HTTP/1.1\r\nX Y: v\r\n\r\n"), &r, &used), -1);
    CHECK_EQ(http_serve_parse(S("GET / HTTP/1.1\r\nX\x7fY: v\r\n\r\n"), &r, &used), -1);
    CHECK_EQ(http_serve_parse(S("G(T / HTTP/1.1\r\n\r\n"), &r, &used), -1);
    // Lines may end with a bare LF.
    CHECK_EQ(http_serve_parse(S("GET /x HTTP/1.1\nHost: h\n\n"), &r, &used), 1);
    CHECK_STR(r.path, S("/x"));
    // Nine digits are still a length.
    CHECK_EQ(
        http_serve_parse(S("POST / HTTP/1.1\r\nContent-Length: 000000002\r\n\r\nok"), &r, &used),
        1);
    CHECK_STR(r.body, S("ok"));
    // A body longer than any taken (HTTP_SERVE_BODY_MAX is 4 MB) is refused before it comes;
    // one of the most is waited for.
    CHECK_EQ(http_serve_parse(S("POST / HTTP/1.1\r\nContent-Length: 4194305\r\n\r\n"), &r, &used),
             -1);
    CHECK_EQ(http_serve_parse(S("POST / HTTP/1.1\r\nContent-Length: 4194304\r\n\r\n"), &r, &used),
             0);
}

TEST(http_serve_head_too_long_is_refused) {
    ByteBuf b = {0};
    const char *start = "GET / HTTP/1.1\r\nX: ";
    array_append(&b, (const u8 *)start, strlen(start));
    for (usize i = 0; i < HTTP_SERVE_HEAD_MAX; i++) array_push(&b, 'a');
    HttpServeRequest r;
    usize used;
    CHECK_EQ(http_serve_parse(buf_text(&b), &r, &used), -1);
    // Exactly the most a head may be, not yet ended: waited for.
    b.len = HTTP_SERVE_HEAD_MAX;
    CHECK_EQ(http_serve_parse(buf_text(&b), &r, &used), 0);
    // Ended there, it is taken; a byte longer, it is not.
    array_append(&b, (const u8 *)"\r\n\r\n", 4);
    CHECK_EQ(http_serve_parse(buf_text(&b), &r, &used), 1);
    b.len = HTTP_SERVE_HEAD_MAX;
    array_append(&b, (const u8 *)"a\r\n\r\n", 5);
    CHECK_EQ(http_serve_parse(buf_text(&b), &r, &used), -1);
    array_free(&b);
}

TEST(http_serve_form_values) {
    ArenaMark scratch = scratch_begin(NULL);
    Str v;
    CHECK(http_form_value(S("code=a%20b&state=x+y&e="), "state", scratch.arena, &v));
    CHECK_STR(v, S("x y"));
    CHECK(http_form_value(S("code=a%20b&state=x+y&e="), "code", scratch.arena, &v));
    CHECK_STR(v, S("a b"));
    CHECK(http_form_value(S("code=a%20b&state=x+y&e="), "e", scratch.arena, &v));
    CHECK_STR(v, S(""));
    CHECK(!http_form_value(S("code=1"), "cod", scratch.arena, &v));
    CHECK(!http_form_value(S("code=%zz"), "code", scratch.arena, &v));
    CHECK(http_form_value(S("k=%2a%2A%7e"), "k", scratch.arena, &v));
    CHECK_STR(v, S("**~"));
    // An escape cut short by the end of the text, even when bytes follow it in memory.
    Str whole = S("k=a%41");
    CHECK(!http_form_value(str_sub(whole, 0, whole.len - 1), "k", scratch.arena, &v));
    CHECK_STR(http_form_encode(scratch.arena, S("a b/c?d=é~-._")), S("a%20b%2Fc%3Fd%3D%C3%A9~-._"));
    CHECK_STR(http_form_encode(scratch.arena, S("azAZ09@[`{")), S("azAZ09%40%5B%60%7B"));
    // What one encodes the other decodes.
    Str odd = S("x&y=z +%");
    Str form = str_fmt(scratch.arena, "k=%.*s", STR_ARG(http_form_encode(scratch.arena, odd)));
    CHECK(http_form_value(form, "k", scratch.arena, &v));
    CHECK_STR(v, odd);
    scratch_end(scratch);
}

typedef struct Fetched {
    int status;
    ByteBuf body;
    char location[2048];
} Fetched;

// A request of the HTTP client, while `serve` (may be NULL) answers whatever reaches it.
// The serve callback of fetch_while: calling mcp_poll through a cast pointer type is undefined.
static void poll_server(void *s) {
    mcp_poll(s);
}

static Fetched fetch_while(Str url, const char *method, Str body, const HttpHeader *headers,
                           u32 header_count, void (*serve)(void *user), void *user) {
    Fetched f = {0};
    HttpRequest req = {.method = method,
                       .url = url,
                       .body = body,
                       .headers = headers,
                       .header_count = header_count};
    HttpCall *c = http_start(&req, NULL, NULL);
    u64 start = os_now_ns();
    while (http_poll(c, collect, &f.body) && os_now_ns() - start < 20000000000ull) {
        if (serve) serve(user);
        os_sleep_ms(1);
    }
    f.status = http_status(c);
    Str location;
    if (http_header(c, "Location", &location))
        snprintf(f.location, sizeof f.location, "%.*s", STR_ARG(location));
    http_free(c);
    return f;
}

static void answer_hello(void *user) {
    HttpServer *s = user;
    ArenaMark scratch = scratch_begin(NULL);
    HttpServeRequest *r;
    u32 n = http_serve_poll(s, scratch.arena, &r);
    for (u32 i = 0; i < n; i++) {
        HttpHeader h = {S("X-Path"), r[i].path};
        http_serve_respond(s, r[i].client, 200, "text/plain", &h, 1,
                           str_fmt(scratch.arena, "hello %.*s", STR_ARG(r[i].body)));
    }
    scratch_end(scratch);
}

TEST(http_serve_answers_on_the_loopback) {
    HttpServer *s = http_serve_start(0, NULL, NULL);
    CHECK(s != NULL);
    if (!s) return;
    CHECK(http_serve_port(s) > 0);
    ArenaMark scratch = scratch_begin(NULL);
    Str url = str_fmt(scratch.arena, "http://127.0.0.1:%u/a", http_serve_port(s));
    Fetched f = fetch_while(url, "POST", S("there"), NULL, 0, answer_hello, s);
    CHECK_EQ(f.status, 200);
    CHECK_STR(buf_text(&f.body), S("hello there"));
    array_free(&f.body);
    // A second server cannot take the same port.
    CHECK(http_serve_start(http_serve_port(s), NULL, NULL) == NULL);
    // Something that is not HTTP is answered 400.
    f = fetch_while(url, "BAD METHOD", S(""), NULL, 0, answer_hello, s);
    CHECK(f.status == 400 || f.status == 0);
    array_free(&f.body);
    scratch_end(scratch);
    http_serve_stop(s);
}

// A client of the loopback server on a plain socket, which reads without blocking.
static int raw_connect(u16 port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        if (fd >= 0) close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    return fd;
}

static bool raw_send(int fd, const char *text) {
    return write(fd, text, strlen(text)) == (ssize_t)strlen(text);
}

// Polls the server until a request arrives, or for `ms` if none does.
static u32 poll_for(HttpServer *s, Arena *arena, HttpServeRequest **r, u32 ms) {
    u64 start = os_now_ns();
    for (;;) {
        u32 n = http_serve_poll(s, arena, r);
        if (n || os_now_ns() - start > (u64)ms * 1000000) return n;
        os_sleep_ms(1);
    }
}

// Reads what the server writes until it closes; `wake` (may be NULL) is when to poll it.
static void raw_read_all(int fd, HttpServer *s, atomic_bool *wake, ByteBuf *out) {
    ArenaMark scratch = scratch_begin(NULL);
    u64 start = os_now_ns();
    while (os_now_ns() - start < 20000000000ull) {
        if (!wake || atomic_exchange(wake, false)) {
            HttpServeRequest *r;
            http_serve_poll(s, scratch.arena, &r);
        }
        u8 buf[65536];
        ssize_t n = read(fd, buf, sizeof buf);
        if (n > 0) {
            array_append(out, buf, (usize)n);
            continue;
        }
        if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) break;
        os_sleep_ms(1);
    }
    scratch_end(scratch);
}

// Whether the server closes `fd` within five seconds.
static bool closed_by_server(int fd) {
    u64 until = os_now_ns() + 5000000000ull;
    while (os_now_ns() < until) {
        char byte;
        ssize_t n = read(fd, &byte, 1);
        if (n >= 0) return n == 0;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return true;
        os_sleep_ms(1);
    }
    return false;
}

TEST(http_serve_waits_for_a_whole_request_and_forgets_its_clients) {
    HttpServer *s = http_serve_start(0, NULL, NULL);
    CHECK(s != NULL);
    if (!s) return;
    ArenaMark scratch = scratch_begin(NULL);
    int fd = raw_connect(http_serve_port(s));
    CHECK(fd >= 0);
    // Half a request is waited for, with the client still there.
    CHECK(raw_send(fd, "GET /a HTTP/1.1\r\nHo"));
    HttpServeRequest *r;
    CHECK_EQ(poll_for(s, scratch.arena, &r, 50), 0);
    CHECK(raw_send(fd, "st: x\r\n\r\n"));
    CHECK_EQ(poll_for(s, scratch.arena, &r, 5000), 1);
    u32 client = r[0].client;
    CHECK(http_serve_alive(s, client));
    CHECK_EQ(poll_for(s, scratch.arena, &r, 50), 0);
    CHECK(http_serve_alive(s, client));
    // Headers that would break the head are left out; the others are sent in order.
    HttpHeader headers[] = {{S("X-\nA"), S("v")},
                            {S("X-B"), S("\rInjected: y")},
                            {S("X-One"), S("1")},
                            {S("X-Two"), S("2")}};
    http_serve_respond(s, client, 200, "text/plain", headers, 4, S("hi"));
    ByteBuf got = {0};
    raw_read_all(fd, s, NULL, &got);
    Str text = buf_text(&got);
    CHECK(str_starts_with(text, S("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n")));
    CHECK(str_find(text, S("\r\nContent-Type: text/plain\r\n")) != STR_NPOS);
    CHECK(str_find(text, S("\r\nX-One: 1\r\nX-Two: 2\r\n\r\nhi")) != STR_NPOS);
    CHECK(str_find(text, S("Injected")) == STR_NPOS);
    CHECK(str_find(text, S("X-B")) == STR_NPOS);
    CHECK(str_find(text, S("X-\nA")) == STR_NPOS);
    // Answered, the client is gone, and its number does not name another.
    CHECK(!http_serve_alive(s, client));
    array_free(&got);
    close(fd);

    // A client that asks and leaves before the answer is forgotten.
    fd = raw_connect(http_serve_port(s));
    CHECK(raw_send(fd, "GET /b HTTP/1.1\r\n\r\n"));
    CHECK_EQ(poll_for(s, scratch.arena, &r, 5000), 1);
    client = r[0].client;
    close(fd);
    u64 start = os_now_ns();
    while (http_serve_alive(s, client) && os_now_ns() - start < 5000000000ull) {
        http_serve_poll(s, scratch.arena, &r);
        os_sleep_ms(1);
    }
    CHECK(!http_serve_alive(s, client));

    // One that resets the connection while the answer is written is dropped at once.
    fd = raw_connect(http_serve_port(s));
    CHECK(raw_send(fd, "GET /c HTTP/1.1\r\n\r\n"));
    CHECK_EQ(poll_for(s, scratch.arena, &r, 5000), 1);
    client = r[0].client;
    struct linger hard = {1, 0};
    setsockopt(fd, SOL_SOCKET, SO_LINGER, &hard, sizeof hard);
    close(fd);
    os_sleep_ms(20);
    ByteBuf big = {0};
    for (usize i = 0; i < MB(2); i++) array_push(&big, 'b');
    http_serve_respond(s, client, 200, "text/plain", NULL, 0, buf_text(&big));
    CHECK(!http_serve_alive(s, client));
    array_free(&big);

    // What is not HTTP is answered 400, with its reason.
    fd = raw_connect(http_serve_port(s));
    CHECK(raw_send(fd, "nonsense\r\n\r\n"));
    ByteBuf refused = {0};
    raw_read_all(fd, s, NULL, &refused);
    CHECK(str_starts_with(buf_text(&refused), S("HTTP/1.1 400 Bad Request\r\n")));
    array_free(&refused);
    close(fd);

    // Stopped, the server closes every client it holds.
    int first = raw_connect(http_serve_port(s)), second = raw_connect(http_serve_port(s));
    CHECK(raw_send(first, "GET /d HTTP/1.1\r\n"));
    CHECK(raw_send(second, "GET /e HTTP/1.1\r\n"));
    poll_for(s, scratch.arena, &r, 100);
    scratch_end(scratch);
    http_serve_stop(s);
    CHECK(closed_by_server(first));
    CHECK(closed_by_server(second));
    close(first);
    close(second);
}

// A client that sends its request and shuts its side of the connection is answered, when the
// answer comes at once.
TEST(http_serve_answers_a_client_that_has_stopped_writing) {
    HttpServer *s = http_serve_start(0, NULL, NULL);
    CHECK(s != NULL);
    if (!s) return;
    ArenaMark scratch = scratch_begin(NULL);
    int fd = raw_connect(http_serve_port(s));
    CHECK(raw_send(fd, "GET /h HTTP/1.0\r\n\r\n"));
    shutdown(fd, SHUT_WR);
    HttpServeRequest *r;
    CHECK_EQ(poll_for(s, scratch.arena, &r, 5000), 1);
    http_serve_respond(s, r[0].client, 200, "text/plain", NULL, 0, S("hi"));
    ByteBuf got = {0};
    raw_read_all(fd, s, NULL, &got);
    CHECK(str_starts_with(buf_text(&got), S("HTTP/1.1 200 OK\r\n")));
    CHECK(str_ends_with(buf_text(&got), S("\r\n\r\nhi")));
    array_free(&got);
    close(fd);
    scratch_end(scratch);
    http_serve_stop(s);
}

// Every place taken, one more client is closed at once; the places of those that leave are
// taken again.
TEST(http_serve_holds_as_many_clients_as_it_has_room_for) {
    HttpServer *s = http_serve_start(0, NULL, NULL);
    CHECK(s != NULL);
    if (!s) return;
    ArenaMark scratch = scratch_begin(NULL);
    u16 port = http_serve_port(s);
    int fds[HTTP_SERVE_CLIENTS_MAX];
    for (u32 i = 0; i < HTTP_SERVE_CLIENTS_MAX; i++) {
        fds[i] = raw_connect(port);
        CHECK(fds[i] >= 0 && raw_send(fds[i], "GET /wait HTTP/1.1\r\n"));
    }
    HttpServeRequest *r;
    CHECK_EQ(poll_for(s, scratch.arena, &r, 300), 0);
    int extra = raw_connect(port);
    CHECK_EQ(poll_for(s, scratch.arena, &r, 100), 0);
    CHECK(closed_by_server(extra));
    close(extra);
    for (u32 i = 0; i < HTTP_SERVE_CLIENTS_MAX; i++) close(fds[i]);
    CHECK_EQ(poll_for(s, scratch.arena, &r, 300), 0);
    int again = raw_connect(port);
    CHECK(raw_send(again, "GET /again HTTP/1.1\r\n\r\n"));
    CHECK_EQ(poll_for(s, scratch.arena, &r, 5000), 1);
    if (r) http_serve_respond(s, r[0].client, 200, "text/plain", NULL, 0, S("back"));
    ByteBuf got = {0};
    raw_read_all(again, s, NULL, &got);
    CHECK(str_ends_with(buf_text(&got), S("\r\n\r\nback")));
    array_free(&got);
    close(again);
    scratch_end(scratch);
    http_serve_stop(s);
}

static void count_wake(void *user) {
    atomic_fetch_add((atomic_int *)user, 1);
}

// Woken once, the owner is not woken again until it polls.
TEST(http_serve_wakes_its_owner_once_until_it_polls) {
    atomic_int wakes = 0;
    HttpServer *s = http_serve_start(0, count_wake, &wakes);
    CHECK(s != NULL);
    if (!s) return;
    int fd = raw_connect(http_serve_port(s));
    CHECK(raw_send(fd, "GET / HTTP/1.1\r\n\r\n"));
    os_sleep_ms(300);
    CHECK_EQ(atomic_load(&wakes), 1);
    close(fd);
    http_serve_stop(s);
}

static void wake_flag(void *user) {
    atomic_store((atomic_bool *)user, true);
}

// An answer longer than the socket takes at once is written as the client reads, with the
// owner polling only when woken.
TEST(http_serve_writes_a_long_answer_as_it_is_read) {
    atomic_bool wake = false;
    HttpServer *s = http_serve_start(0, wake_flag, &wake);
    CHECK(s != NULL);
    if (!s) return;
    ArenaMark scratch = scratch_begin(NULL);
    int fd = raw_connect(http_serve_port(s));
    CHECK(raw_send(fd, "GET /big HTTP/1.1\r\n\r\n"));
    HttpServeRequest *r;
    CHECK_EQ(poll_for(s, scratch.arena, &r, 5000), 1);
    ByteBuf big = {0};
    for (usize i = 0; i < MB(3); i++) array_push(&big, (u8)('a' + i % 26));
    http_serve_respond(s, r[0].client, 200, "text/plain", NULL, 0, buf_text(&big));
    ByteBuf got = {0};
    raw_read_all(fd, s, &wake, &got);
    Str text = buf_text(&got);
    usize body = str_find(text, S("\r\n\r\n"));
    CHECK(body != STR_NPOS);
    if (body != STR_NPOS) CHECK(str_eq(str_sub(text, body + 4, text.len), buf_text(&big)));
    array_free(&got);
    array_free(&big);
    close(fd);
    scratch_end(scratch);
    http_serve_stop(s);
}

// --- OAuth: the documents ------------------------------------------------------------------

TEST(oauth_challenge) {
    OAuthChallenge c;
    CHECK(oauth_parse_challenge(
        S("Bearer resource_metadata=\"https://mcp.example.com/.well-known/"
          "oauth-protected-resource\", scope=\"files:read files:write\", error=invalid_token"),
        &c));
    CHECK_STR(str_from_cstr(c.resource_metadata),
              S("https://mcp.example.com/.well-known/oauth-protected-resource"));
    CHECK_STR(str_from_cstr(c.scope), S("files:read files:write"));
    CHECK_STR(str_from_cstr(c.error), S("invalid_token"));
    // Another scheme first: only Bearer's parameters count.
    CHECK(oauth_parse_challenge(S("Basic realm=\"x\", scope=\"no\", Bearer scope=\"yes\""), &c));
    CHECK_STR(str_from_cstr(c.scope), S("yes"));
    CHECK(!oauth_parse_challenge(S("Basic realm=\"x\""), &c));
    CHECK(!oauth_parse_challenge(S(""), &c));
    // Escapes in a quoted value, and an unterminated one.
    CHECK(oauth_parse_challenge(S("Bearer error=\"a\\\"b\", scope=\"c"), &c));
    CHECK_STR(str_from_cstr(c.error), S("a\"b"));
    // A value longer than what is kept is cut, not written past.
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf b = {0};
    const char *start = "Bearer resource_metadata=\"";
    array_append(&b, (const u8 *)start, strlen(start));
    for (usize i = 0; i < OAUTH_URL_MAX + 10; i++) array_push(&b, 'u');
    array_push(&b, '"');
    CHECK(oauth_parse_challenge(buf_text(&b), &c));
    CHECK_EQ(strlen(c.resource_metadata), OAUTH_URL_MAX - 1);
    array_free(&b);
    scratch_end(scratch);
}

TEST(oauth_addresses) {
    ArenaMark scratch = scratch_begin(NULL);
    CHECK_STR(oauth_canonical_resource(scratch.arena, S("HTTPS://MCP.Example.com/Mcp/?x=1#f")),
              S("https://mcp.example.com/Mcp"));
    CHECK_STR(oauth_canonical_resource(scratch.arena, S("https://mcp.example.com/")),
              S("https://mcp.example.com"));
    // An address with a NUL, a space or a control character is not one.
    CHECK_STR(oauth_canonical_resource(scratch.arena, (Str){"https://\0", 9}), S(""));
    CHECK_STR(oauth_canonical_resource(scratch.arena, (Str){"https://a\0b/x", 14}), S(""));
    CHECK_STR(oauth_canonical_resource(scratch.arena, S("https://a b/x")), S(""));
    CHECK_STR(oauth_canonical_resource(scratch.arena, (Str){"https://a/\0", 11}), S(""));
    CHECK(oauth_url_allowed(S("https://mcp.example.com/mcp")));
    CHECK(oauth_url_allowed(S("http://localhost:8080/mcp")));
    CHECK(oauth_url_allowed(S("http://127.0.0.1/mcp")));
    CHECK(oauth_url_allowed(S("http://[::1]:9/mcp")));
    CHECK(!oauth_url_allowed(S("http://mcp.example.com/mcp")));
    CHECK(!oauth_url_allowed(S("http://localhost.example.com/mcp")));
    CHECK(!oauth_url_allowed(S("ftp://localhost/mcp")));
    CHECK(!oauth_url_allowed(S("")));
    // The longest address kept, and one longer.
    char *longest = arena_alloc_n(scratch.arena, char, OAUTH_URL_MAX + 1);
    memset(longest, 'p', OAUTH_URL_MAX);
    memcpy(longest, "https://a.example/", 18);
    CHECK(oauth_url_allowed((Str){longest, OAUTH_URL_MAX - 1}));
    CHECK(!oauth_url_allowed((Str){longest, OAUTH_URL_MAX}));
    Str urls[4];
    u32 n = oauth_resource_metadata_urls(scratch.arena, S("https://a.example/public/mcp"), S(""),
                                         urls, 4);
    CHECK_EQ(n, 2);
    CHECK_STR(urls[0], S("https://a.example/.well-known/oauth-protected-resource/public/mcp"));
    CHECK_STR(urls[1], S("https://a.example/.well-known/oauth-protected-resource"));
    // Slashes at the end are not part of the path.
    n = oauth_resource_metadata_urls(scratch.arena, S("https://a.example/public/mcp//"), S(""),
                                     urls, 4);
    CHECK_STR(urls[0], S("https://a.example/.well-known/oauth-protected-resource/public/mcp"));
    n = oauth_server_metadata_urls(scratch.arena, S("https://auth.example/tenant1/"), urls, 4);
    CHECK_STR(urls[0], S("https://auth.example/.well-known/oauth-authorization-server/tenant1"));
    n = oauth_resource_metadata_urls(scratch.arena, S("https://a.example/mcp"),
                                     S("https://a.example/meta"), urls, 4);
    CHECK_EQ(n, 3);
    CHECK_STR(urls[0], S("https://a.example/meta"));
    n = oauth_server_metadata_urls(scratch.arena, S("https://auth.example/tenant1"), urls, 4);
    CHECK_EQ(n, 3);
    CHECK_STR(urls[0], S("https://auth.example/.well-known/oauth-authorization-server/tenant1"));
    CHECK_STR(urls[1], S("https://auth.example/.well-known/openid-configuration/tenant1"));
    CHECK_STR(urls[2], S("https://auth.example/tenant1/.well-known/openid-configuration"));
    // No more than the room given.
    Str one[1];
    CHECK_EQ(oauth_resource_metadata_urls(scratch.arena, S("https://a.example/mcp"),
                                          S("https://a.example/meta"), one, 1),
             1);
    CHECK_STR(one[0], S("https://a.example/meta"));
    n = oauth_server_metadata_urls(scratch.arena, S("https://auth.example"), urls, 4);
    CHECK_EQ(n, 2);
    CHECK_STR(urls[0], S("https://auth.example/.well-known/oauth-authorization-server"));
    CHECK_STR(urls[1], S("https://auth.example/.well-known/openid-configuration"));
    scratch_end(scratch);
}

static const JsonValue *parsed(Arena *arena, const char *json) {
    return json_parse(arena, str_from_cstr(json), NULL);
}

TEST(oauth_metadata_documents) {
    ArenaMark scratch = scratch_begin(NULL);
    OAuthResource r;
    CHECK(oauth_parse_resource(
        parsed(scratch.arena, "{\"resource\":\"https://m.example/mcp\",\"authorization_servers\":"
                              "[\"http://evil.example\",\"https://auth.example\"],"
                              "\"scopes_supported\":[\"a\",\"b\",7]}"),
        &r));
    // The first that may be used: not one in the clear.
    CHECK_STR(str_from_cstr(r.authorization_server), S("https://auth.example"));
    CHECK_STR(str_from_cstr(r.scopes), S("a b"));
    // A scope with a space or a quote anywhere is left out.
    CHECK(oauth_parse_resource(parsed(scratch.arena,
                                      "{\"authorization_servers\":[\"https://auth.example\"],"
                                      "\"scopes_supported\":[\"a b\",\"c\\\"d\",\"ok\"]}"),
                               &r));
    CHECK_STR(str_from_cstr(r.scopes), S("ok"));
    CHECK(!oauth_parse_resource(parsed(scratch.arena, "{\"authorization_servers\":[]}"), &r));
    CHECK(!oauth_parse_resource(parsed(scratch.arena, "[1]"), &r));

    OAuthServer s;
    CHECK(oauth_parse_server(
        parsed(scratch.arena, "{\"issuer\":\"https://auth.example\",\"authorization_endpoint\":"
                              "\"https://auth.example/authorize\",\"token_endpoint\":"
                              "\"https://auth.example/token\",\"registration_endpoint\":"
                              "\"https://auth.example/register\","
                              "\"code_challenge_methods_supported\":[\"plain\",\"S256\"]}"),
        &s));
    CHECK(s.s256);
    CHECK_STR(str_from_cstr(s.registration_endpoint), S("https://auth.example/register"));
    CHECK(oauth_parse_server(parsed(scratch.arena,
                                    "{\"authorization_endpoint\":\"https://a.example/x\","
                                    "\"token_endpoint\":\"https://a.example/t\"}"),
                             &s));
    CHECK(!s.s256);
    CHECK_STR(str_from_cstr(s.registration_endpoint), S(""));
    // An endpoint missing or in the clear.
    CHECK(!oauth_parse_server(parsed(scratch.arena, "{\"authorization_endpoint\":"
                                                    "\"https://a.example/x\"}"),
                              &s));
    CHECK(!oauth_parse_server(parsed(scratch.arena, "{\"authorization_endpoint\":"
                                                    "\"http://a.example/x\",\"token_endpoint\":"
                                                    "\"https://a.example/t\"}"),
                              &s));

    OAuthClient c;
    CHECK(oauth_parse_client(parsed(scratch.arena, "{\"client_id\":\"abc\",\"client_secret\":"
                                                   "\"s\"}"),
                             &c));
    CHECK_STR(str_from_cstr(c.client_id), S("abc"));
    CHECK_STR(str_from_cstr(c.client_secret), S("s"));
    CHECK(!oauth_parse_client(parsed(scratch.arena, "{\"client_secret\":\"s\"}"), &c));

    OAuthToken t;
    char error[128];
    CHECK(oauth_parse_token(parsed(scratch.arena, "{\"access_token\":\"at\",\"token_type\":"
                                                  "\"Bearer\",\"expires_in\":60,"
                                                  "\"refresh_token\":\"rt\",\"scope\":\"a\"}"),
                            1000, &t, error, sizeof error));
    CHECK_STR(str_from_cstr(t.access_token), S("at"));
    CHECK_STR(str_from_cstr(t.refresh_token), S("rt"));
    CHECK_EQ(t.expires_at_ms, 61000);
    // A token that could not go in a header.
    CHECK(!oauth_parse_token(parsed(scratch.arena, "{\"access_token\":\"a b\"}"), 1000, &t, error,
                             sizeof error));
    CHECK(!oauth_parse_token(parsed(scratch.arena, "{\"error\":\"invalid_grant\","
                                                   "\"error_description\":\"code used\"}"),
                             1000, &t, error, sizeof error));
    CHECK(strstr(error, "invalid_grant") != NULL);
    // A token that lasts a second; a refusal whose words are cut to 80 and 300 characters.
    CHECK(oauth_parse_token(parsed(scratch.arena, "{\"access_token\":\"at\",\"expires_in\":1}"),
                            1000, &t, error, sizeof error));
    CHECK_EQ(t.expires_at_ms, 2000);
    Str long_refusal =
        str_fmt(scratch.arena, "{\"error\":\"%0100d\",\"error_description\":\"%0400d\"}", 7, 8);
    char wide[512];
    CHECK(!oauth_parse_token(json_parse(scratch.arena, long_refusal, NULL), 1000, &t, wide,
                             sizeof wide));
    CHECK_EQ(strlen(wide), 80 + 2 + 300);
    CHECK(strstr(wide, ": 0000") == wide + 80);
    scratch_end(scratch);
}

TEST(oauth_pkce_and_requests) {
    ArenaMark scratch = scratch_begin(NULL);
    // RFC 7636, appendix B.
    char challenge[44];
    oauth_pkce_challenge(S("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"), challenge);
    CHECK_STR(str_from_cstr(challenge), S("E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM"));
    char verifier[44], pair[44];
    oauth_pkce(verifier, pair);
    CHECK_EQ(strlen(verifier), 43);
    oauth_pkce_challenge(str_from_cstr(verifier), challenge);
    CHECK_STR(str_from_cstr(challenge), str_from_cstr(pair));
    CHECK_STR(oauth_base64url(scratch.arena, (const u8 *)"\xfb\xff", 2), S("-_8"));

    OAuthServer s = {0};
    snprintf(s.authorization_endpoint, sizeof s.authorization_endpoint,
             "https://auth.example/authorize?tenant=1");
    OAuthRequestParams p = {.client_id = S("id 1"),
                            .redirect_uri = S("http://127.0.0.1:9/callback"),
                            .scope = S("a b"),
                            .state = S("st"),
                            .challenge = S("ch"),
                            .resource = S("https://m.example/mcp")};
    Str url = oauth_authorize_url(scratch.arena, &s, &p);
    CHECK(str_starts_with(url, S("https://auth.example/authorize?tenant=1&response_type=code")));
    Str v;
    Str query = str_sub(url, str_find_char(url, '?') + 1, url.len);
    CHECK(http_form_value(query, "client_id", scratch.arena, &v) && str_eq(v, S("id 1")));
    CHECK(http_form_value(query, "code_challenge_method", scratch.arena, &v) &&
          str_eq(v, S("S256")));
    CHECK(http_form_value(query, "resource", scratch.arena, &v) &&
          str_eq(v, S("https://m.example/mcp")));
    CHECK(http_form_value(query, "scope", scratch.arena, &v) && str_eq(v, S("a b")));
    Str body = oauth_code_body(scratch.arena, &p, S("the code"), S("ver"));
    CHECK(http_form_value(body, "grant_type", scratch.arena, &v) &&
          str_eq(v, S("authorization_code")));
    CHECK(http_form_value(body, "code", scratch.arena, &v) && str_eq(v, S("the code")));
    CHECK(http_form_value(body, "code_verifier", scratch.arena, &v) && str_eq(v, S("ver")));
    CHECK(http_form_value(body, "resource", scratch.arena, &v));
    CHECK(!http_form_value(body, "client_secret", scratch.arena, &v));
    body =
        oauth_refresh_body(scratch.arena, S("id"), S("sec"), S("rt"), S("https://m.example/mcp"));
    CHECK(http_form_value(body, "grant_type", scratch.arena, &v) && str_eq(v, S("refresh_token")));
    CHECK(http_form_value(body, "client_secret", scratch.arena, &v) && str_eq(v, S("sec")));

    ByteBuf reg = {0};
    oauth_registration_body(S("http://127.0.0.1:9/callback"), S("a"), &reg);
    const JsonValue *r = json_parse(scratch.arena, buf_text(&reg), NULL);
    CHECK_STR(json_str(json_get(r, "token_endpoint_auth_method"), S("")), S("none"));
    const JsonValue *grants = json_get(r, "grant_types");
    CHECK(grants && grants->item_count == 2);
    if (grants && grants->item_count == 2) {
        CHECK_STR(json_str(grants->items[0], S("")), S("authorization_code"));
        CHECK_STR(json_str(grants->items[1], S("")), S("refresh_token"));
    }
    CHECK_STR(json_str(json_get(r, "redirect_uris")->items[0], S("")),
              S("http://127.0.0.1:9/callback"));
    array_free(&reg);
    scratch_end(scratch);
}

TEST(oauth_store_is_private_and_reads_back) {
    char dir[] = "/tmp/wye-oauth-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    ArenaMark scratch = scratch_begin(NULL);
    char sub[300];
    snprintf(sub, sizeof sub, "%s/auth", dir);
    Str path = oauth_store_path(scratch.arena, sub, S("https://m.example/mcp"));
    CHECK(!str_eq(path, oauth_store_path(scratch.arena, sub, S("https://m.example/other"))));
    // The name is 24 hex digits of the resource's hash.
    usize name = path.len;
    while (name && path.ptr[name - 1] != '/') name--;
    CHECK_EQ(path.len - name, 24 + strlen(".json"));
    OAuthStore s = {0}, back;
    snprintf(s.resource, sizeof s.resource, "https://m.example/mcp");
    snprintf(s.client_id, sizeof s.client_id, "cid");
    snprintf(s.redirect_uri, sizeof s.redirect_uri, "http://127.0.0.1:9/callback");
    snprintf(s.token.access_token, sizeof s.token.access_token, "at");
    snprintf(s.token.refresh_token, sizeof s.token.refresh_token, "rt");
    s.token.expires_at_ms = 1234;
    const char *file = str_cstr(scratch.arena, path);
    CHECK(oauth_store_write(file, &s));
    struct stat st;
    CHECK(stat(file, &st) == 0 && (st.st_mode & 0077) == 0);
    CHECK(stat(sub, &st) == 0 && (st.st_mode & 0077) == 0);
    CHECK(oauth_store_read(file, &back));
    CHECK_STR(str_from_cstr(back.resource), S("https://m.example/mcp"));
    CHECK_STR(str_from_cstr(back.token.refresh_token), S("rt"));
    CHECK_EQ(back.token.expires_at_ms, 1234);
    CHECK_STR(str_from_cstr(back.redirect_uri), S("http://127.0.0.1:9/callback"));
    // A file as long as the most a document may be is not read; one byte shorter is.
    ByteBuf big = {0};
    const char *head = "{\"client_id\":\"c\",\"pad\":\"";
    array_append(&big, (const u8 *)head, strlen(head));
    while (big.len < OAUTH_DOC_MAX - 2) array_push(&big, 'r');
    array_append(&big, (const u8 *)"\"}", 2);
    CHECK(os_write_file(file, buf_text(&big)));
    CHECK(!oauth_store_read(file, &back));
    big.len = OAUTH_DOC_MAX - 3;
    array_append(&big, (const u8 *)"\"}", 2);
    CHECK(os_write_file(file, buf_text(&big)));
    CHECK(oauth_store_read(file, &back));
    array_free(&big);
    CHECK(os_write_file(file, S("{not json")));
    CHECK(!oauth_store_read(file, &back));
    unlink(file);
    rmdir(sub);
    rmdir(dir);
    scratch_end(scratch);
}

// --- the transport ---------------------------------------------------------------------------

static void take(void *user, Str message) {
    ByteBuf *b = user;
    array_append(b, (const u8 *)message.ptr, message.len);
    array_push(b, '|');
}

TEST(mcp_http_reader_streams_and_bodies) {
    for (usize piece = 1; piece <= 64; piece *= 4) {
        ByteBuf got = {0};
        McpHttpReader r;
        mcp_http_reader_init(&r, S("text/event-stream; charset=utf-8"));
        Str stream = S(": hi\n\nid: 4\nretry: 1500\nevent: message\ndata: {\"a\":1}\n\n"
                       "event: other\ndata: {\"no\":1}\n\ndata: [{\"b\":2},{\"c\":3}]\n\n");
        for (usize at = 0; at < stream.len; at += piece)
            mcp_http_reader_feed(&r, str_sub(stream, at, at + piece), take, &got);
        mcp_http_reader_end(&r, take, &got);
        CHECK_STR(buf_text(&got), S("{\"a\":1}|{\"b\":2}|{\"c\":3}|"));
        CHECK_STR(str_from_cstr(r.last_id), S("4"));
        CHECK_EQ(r.retry_ms, 1500);
        mcp_http_reader_free(&r);
        array_clear(&got);
        mcp_http_reader_init(&r, S("application/json"));
        Str body = S("{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}");
        for (usize at = 0; at < body.len; at += piece)
            mcp_http_reader_feed(&r, str_sub(body, at, at + piece), take, &got);
        mcp_http_reader_end(&r, take, &got);
        CHECK_STR(buf_text(&got), S("{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}|"));
        mcp_http_reader_free(&r);
        array_free(&got);
    }
}

// --- the fake server -------------------------------------------------------------------------

typedef struct FakeServer {
    Process *process;
    char base[64], endpoint[80];
} FakeServer;

static FakeServer fake_server(const char *flag1, const char *flag2) {
    FakeServer f = {0};
    char *argv[] = {WYE_FAKE_MCP_HTTP, (char *)flag1, (char *)flag2, NULL};
    f.process = process_start(argv, NULL, NULL, NULL, NULL);
    CHECK(f.process != NULL);
    ByteBuf out = {0};
    // Up to a minute: a program built a moment ago may wait for the system to check it.
    for (int i = 0;
         f.process && i < 60000 && !memchr(out.items ? out.items : (u8 *)"", '\n', out.len); i++) {
        channel_receive(process_channel(f.process), &out);
        os_sleep_ms(1);
    }
    array_push(&out, 0);
    int port = out.len > 5 ? atoi((const char *)out.items + 5) : 0;
    CHECK(port > 0);
    snprintf(f.base, sizeof f.base, "http://127.0.0.1:%d", port);
    snprintf(f.endpoint, sizeof f.endpoint, "%s/mcp", f.base);
    array_free(&out);
    return f;
}

static void fake_server_stop(FakeServer *f) {
    process_stop(f->process, 500);
}

// What the fake was asked, as counted at /stats.
static i64 fake_stat(const FakeServer *f, const char *what) {
    ArenaMark scratch = scratch_begin(NULL);
    Fetched got =
        fetch_while(str_fmt(scratch.arena, "%s/stats", f->base), "GET", S(""), NULL, 0, NULL, NULL);
    const JsonValue *v = json_parse(scratch.arena, buf_text(&got.body), NULL);
    i64 n = json_int(json_get(v, what), -1);
    array_free(&got.body);
    scratch_end(scratch);
    return n;
}

static McpServer *open_remote(const FakeServer *f, const char *auth_dir, McpPermission permission,
                              const McpToolRule *rules, u32 rule_count, bool apps) {
    McpConfig cfg = {.name = "remote",
                     .url = f->endpoint,
                     .auth_dir = auth_dir,
                     .permission = permission,
                     .rules = rules,
                     .rule_count = rule_count,
                     .apps = apps};
    return mcp_open(&cfg, NULL, NULL);
}

static bool wait_state(McpServer *s, McpState want) {
    u64 start = os_now_ns();
    while (os_now_ns() - start < 20000000000ull) {
        mcp_poll(s);
        if (mcp_state(s) == want) return true;
        if (mcp_state(s) == MCP_FAILED) break;
        os_sleep_ms(1);
    }
    if (mcp_state(s) != want)
        fprintf(stderr, "    the server is in state %d, not %d: %s\n", mcp_state(s), want,
                mcp_error(s));
    return mcp_state(s) == want;
}

static bool call_wait(McpServer *s, const char *tool, const char *args, Arena *arena, Str *text,
                      bool *is_error) {
    u64 call = mcp_call(s, str_from_cstr(tool), str_from_cstr(args));
    u64 start = os_now_ns();
    while (os_now_ns() - start < 20000000000ull) {
        mcp_poll(s);
        if (mcp_result(s, call, arena, text, is_error)) return true;
        os_sleep_ms(1);
    }
    return false;
}

TEST(mcp_remote_lists_and_calls) {
    FakeServer f = fake_server(NULL, NULL);
    McpServer *s = open_remote(&f, NULL, MCP_ASK, NULL, 0, false);
    CHECK(mcp_is_remote(s));
    CHECK(wait_state(s, MCP_READY));
    CHECK_EQ(mcp_tool_count(s), 6);
    const McpTool *look = mcp_tool_named(s, S("look"));
    CHECK(look && look->read_only && look->permission == MCP_ASK);
    const McpTool *show = mcp_tool_named(s, S("show"));
    CHECK(show && show->ui_resource && !strcmp(show->ui_resource, "ui://fake/show"));
    CHECK(show && show->visibility == (MCP_VISIBLE_MODEL | MCP_VISIBLE_APP));
    const McpTool *app_only = mcp_tool_named(s, S("app_only"));
    CHECK(app_only && app_only->visibility == MCP_VISIBLE_APP);
    const McpTool *echo = mcp_tool_named(s, S("echo"));
    // Saying nothing, a tool is for both.
    CHECK(echo && echo->ui_resource == NULL &&
          echo->visibility == (MCP_VISIBLE_MODEL | MCP_VISIBLE_APP));
    CHECK(look && look->visibility == MCP_VISIBLE_MODEL);
    CHECK(mcp_tool(s, 6) == NULL);
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool is_error = true;
    CHECK(call_wait(s, "echo", "{\"text\":\"hi\"}", scratch.arena, &text, &is_error));
    CHECK_STR(text, S("echo: hi"));
    CHECK(!is_error);
    CHECK(call_wait(s, "nope", "{}", scratch.arena, &text, &is_error));
    CHECK(is_error);
    scratch_end(scratch);
    mcp_stop(s);
    // The session was ended.
    CHECK_EQ(fake_stat(&f, "delete"), 1);
    fake_server_stop(&f);
}

TEST(mcp_remote_answers_as_events) {
    FakeServer f = fake_server("--sse", NULL);
    McpServer *s = open_remote(&f, NULL, MCP_ALLOW, NULL, 0, false);
    CHECK(wait_state(s, MCP_READY));
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool is_error = true;
    // The server pings before the answer, in the same stream.
    CHECK(call_wait(s, "echo", "{\"text\":\"stream\"}", scratch.arena, &text, &is_error));
    CHECK_STR(text, S("echo: stream"));
    CHECK(!is_error);
    scratch_end(scratch);
    mcp_stop(s);
    fake_server_stop(&f);
}

TEST(mcp_remote_session_ended_by_the_server_starts_again) {
    FakeServer f = fake_server(NULL, NULL);
    McpServer *s = open_remote(&f, NULL, MCP_ALLOW, NULL, 0, false);
    CHECK(wait_state(s, MCP_READY));
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool is_error;
    CHECK(call_wait(s, "forget", "{}", scratch.arena, &text, &is_error));
    CHECK_STR(text, S("forgotten"));
    // The next call meets a 404: it fails, and a new session starts.
    CHECK(call_wait(s, "echo", "{\"text\":\"a\"}", scratch.arena, &text, &is_error));
    CHECK(is_error);
    CHECK(wait_state(s, MCP_READY));
    CHECK(call_wait(s, "echo", "{\"text\":\"b\"}", scratch.arena, &text, &is_error));
    CHECK_STR(text, S("echo: b"));
    CHECK_EQ(fake_stat(&f, "initialize"), 2);
    scratch_end(scratch);
    mcp_stop(s);
    fake_server_stop(&f);
}

TEST(mcp_remote_address_in_the_clear_is_refused) {
    McpConfig cfg = {.name = "far", .url = "http://mcp.example.com/mcp"};
    McpServer *s = mcp_open(&cfg, NULL, NULL);
    CHECK_EQ(mcp_state(s), MCP_FAILED);
    CHECK(strstr(mcp_error(s), "https://") != NULL);
    mcp_stop(s);
}

TEST(mcp_remote_permissions) {
    FakeServer f = fake_server(NULL, NULL);
    McpToolRule rules[] = {{"secret", MCP_DENY}, {"echo", MCP_ALLOW}};
    McpServer *s = open_remote(&f, NULL, MCP_ASK, rules, 2, false);
    CHECK(wait_state(s, MCP_READY));
    CHECK_EQ(mcp_tool_named(s, S("secret"))->permission, MCP_DENY);
    CHECK_EQ(mcp_tool_named(s, S("echo"))->permission, MCP_ALLOW);
    CHECK_EQ(mcp_tool_named(s, S("look"))->permission, MCP_ASK);
    // An answer of the person, kept until the server starts again.
    mcp_set_permission(s, S("look"), MCP_ALLOW);
    CHECK_EQ(mcp_tool_named(s, S("look"))->permission, MCP_ALLOW);
    mcp_set_permission(s, S("secret"), MCP_ALLOW);
    CHECK_EQ(mcp_tool_named(s, S("secret"))->permission, MCP_ALLOW);
    mcp_stop(s);
    fake_server_stop(&f);
    bool ok;
    CHECK_EQ(mcp_permission_parse(S("deny"), &ok), MCP_DENY);
    CHECK(ok);
    CHECK_EQ(mcp_permission_parse(S("Allow"), &ok), MCP_ASK);
    CHECK(!ok);
    CHECK_STR(str_from_cstr(mcp_permission_name(MCP_ALLOW)), S("allow"));
}

// --- signing in ------------------------------------------------------------------------------

// The browser: opens the authorization page, which sends it back to Wye's page with a code.
static bool browse_sign_in(McpServer *s) {
    u64 start = os_now_ns();
    while (!mcp_sign_in_url(s)[0] && os_now_ns() - start < 20000000000ull) {
        mcp_poll(s);
        os_sleep_ms(1);
    }
    const char *url = mcp_sign_in_url(s);
    CHECK(url[0] != 0);
    if (!url[0]) return false;
    ArenaMark scratch = scratch_begin(NULL);
    Fetched page =
        fetch_while(str_dup(scratch.arena, str_from_cstr(url)), "GET", S(""), NULL, 0, NULL, NULL);
    CHECK_EQ(page.status, 302);
    array_free(&page.body);
    Fetched back = fetch_while(str_dup(scratch.arena, str_from_cstr(page.location)), "GET", S(""),
                               NULL, 0, poll_server, s);
    CHECK_EQ(back.status, 200);
    bool ok = back.status == 200;
    array_free(&back.body);
    scratch_end(scratch);
    return ok;
}

TEST(mcp_remote_sign_in_registers_and_keeps_the_token) {
    char dir[] = "/tmp/wye-mcp-auth-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    FakeServer f = fake_server("--auth", NULL);
    McpServer *s = open_remote(&f, dir, MCP_ALLOW, NULL, 0, false);
    CHECK(wait_state(s, MCP_SIGN_IN));
    // A call before the sign-in fails at once.
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool is_error;
    CHECK(call_wait(s, "echo", "{\"text\":\"x\"}", scratch.arena, &text, &is_error));
    CHECK(is_error);
    mcp_sign_in(s);
    CHECK_EQ(mcp_state(s), MCP_SIGNING_IN);
    CHECK(browse_sign_in(s));
    CHECK(wait_state(s, MCP_READY));
    CHECK(call_wait(s, "echo", "{\"text\":\"in\"}", scratch.arena, &text, &is_error));
    CHECK_STR(text, S("echo: in"));
    CHECK_EQ(fake_stat(&f, "register"), 1);
    // The token was asked for this endpoint (RFC 8707).
    ArenaMark at = scratch_begin(scratch.arena);
    Fetched stats =
        fetch_while(str_fmt(at.arena, "%s/stats", f.base), "GET", S(""), NULL, 0, NULL, NULL);
    CHECK(str_find(buf_text(&stats.body), str_from_cstr(f.endpoint)) != STR_NPOS);
    array_free(&stats.body);
    scratch_end(at);
    mcp_stop(s);

    // The next run signs in with what was kept: no browser, no registration.
    s = open_remote(&f, dir, MCP_ALLOW, NULL, 0, false);
    CHECK(wait_state(s, MCP_READY));
    CHECK_EQ(fake_stat(&f, "register"), 1);
    // Signing out forgets it.
    mcp_sign_out(s);
    CHECK(wait_state(s, MCP_SIGN_IN));
    mcp_stop(s);
    s = open_remote(&f, dir, MCP_ALLOW, NULL, 0, false);
    CHECK(wait_state(s, MCP_SIGN_IN));
    mcp_stop(s);
    scratch_end(scratch);
    fake_server_stop(&f);
    char cmd[300];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
    CHECK_EQ(system(cmd), 0);
}

TEST(mcp_remote_sign_in_renews_an_expired_token) {
    FakeServer f = fake_server("--auth", "--expire");
    McpServer *s = open_remote(&f, NULL, MCP_ALLOW, NULL, 0, false);
    CHECK(wait_state(s, MCP_SIGN_IN));
    mcp_sign_in(s);
    CHECK(browse_sign_in(s));
    // The first token works once, then the server says 401: the refresh token renews it.
    CHECK(wait_state(s, MCP_READY));
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool is_error = true;
    for (int i = 0; i < 3 && is_error; i++) {
        call_wait(s, "echo", "{\"text\":\"again\"}", scratch.arena, &text, &is_error);
        wait_state(s, MCP_READY);
    }
    CHECK_STR(text, S("echo: again"));
    CHECK_EQ(fake_stat(&f, "refresh"), 1);
    scratch_end(scratch);
    mcp_stop(s);
    fake_server_stop(&f);
}

TEST(mcp_remote_sign_in_without_registration_needs_a_client) {
    FakeServer f = fake_server("--auth", "--no-registration");
    McpServer *s = open_remote(&f, NULL, MCP_ALLOW, NULL, 0, false);
    CHECK(wait_state(s, MCP_SIGN_IN));
    mcp_sign_in(s);
    // Nothing to register with, and no client given: the sign-in fails and says why.
    u64 start = os_now_ns();
    while (mcp_state(s) == MCP_SIGNING_IN && os_now_ns() - start < 20000000000ull) {
        mcp_poll(s);
        os_sleep_ms(1);
    }
    CHECK_EQ(mcp_state(s), MCP_SIGN_IN);
    CHECK(strstr(mcp_error(s), "client_id") != NULL);
    mcp_stop(s);
    // With a client of the person's own, it works.
    McpConfig cfg = {
        .name = "remote", .url = f.endpoint, .client_id = "fake-client", .permission = MCP_ALLOW};
    s = mcp_open(&cfg, NULL, NULL);
    CHECK(wait_state(s, MCP_SIGN_IN));
    mcp_sign_in(s);
    CHECK(browse_sign_in(s));
    CHECK(wait_state(s, MCP_READY));
    CHECK_EQ(fake_stat(&f, "register"), 0);
    mcp_stop(s);
    fake_server_stop(&f);
}

TEST(mcp_remote_wider_scope_asks_to_sign_in_again) {
    FakeServer f = fake_server("--auth", "--scope-up");
    McpServer *s = open_remote(&f, NULL, MCP_ALLOW, NULL, 0, false);
    CHECK(wait_state(s, MCP_SIGN_IN));
    mcp_sign_in(s);
    CHECK(browse_sign_in(s));
    CHECK(wait_state(s, MCP_READY));
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool is_error;
    // 403 insufficient_scope: a sign-in for the scope the server named.
    CHECK(call_wait(s, "secret", "{}", scratch.arena, &text, &is_error));
    CHECK(is_error);
    CHECK(wait_state(s, MCP_SIGN_IN));
    mcp_sign_in(s);
    CHECK(browse_sign_in(s));
    CHECK(wait_state(s, MCP_READY));
    CHECK(call_wait(s, "secret", "{}", scratch.arena, &text, &is_error));
    CHECK_STR(text, S("the secret is 42"));
    CHECK(!is_error);
    scratch_end(scratch);
    mcp_stop(s);
    fake_server_stop(&f);
}

// --- OAuth: the sign-in, step by step --------------------------------------------------------

static void flow_step(void *user) {
    oauth_flow_poll(user);
}

static OAuthState flow_until(OAuthFlow *f, OAuthState want) {
    u64 start = os_now_ns();
    OAuthState state = oauth_flow_poll(f);
    while (state != want && state != OAUTH_DONE && state != OAUTH_FAILED &&
           os_now_ns() - start < 20000000000ull) {
        os_sleep_ms(1);
        state = oauth_flow_poll(f);
    }
    return state;
}

static Str flow_query(Arena *arena, const OAuthFlow *f, const char *name) {
    Str url = str_from_cstr(oauth_flow_url(f));
    usize q = str_find_char(url, '?');
    Str v = S("");
    if (q != STR_NPOS) http_form_value(str_sub(url, q + 1, url.len), name, arena, &v);
    return v;
}

// The browser at the page the flow listens on.
static int browse(Arena *arena, OAuthFlow *f, Str address, Str query) {
    Fetched got = fetch_while(str_fmt(arena, "%.*s%.*s", STR_ARG(address), STR_ARG(query)), "GET",
                              S(""), NULL, 0, flow_step, f);
    array_free(&got.body);
    return got.status;
}

// The same on a plain socket, for an address longer than the HTTP client sends.
static int raw_status(OAuthFlow *f, u16 port, Str target) {
    int fd = raw_connect(port);
    if (fd < 0) return 0;
    ArenaMark scratch = scratch_begin(NULL);
    bool sent =
        raw_send(fd, str_cstr(scratch.arena, str_fmt(scratch.arena, "GET %.*s HTTP/1.1\r\n\r\n",
                                                     STR_ARG(target))));
    ByteBuf got = {0};
    u64 start = os_now_ns();
    while (sent && os_now_ns() - start < 20000000000ull) {
        oauth_flow_poll(f);
        u8 buf[4096];
        ssize_t n = read(fd, buf, sizeof buf);
        if (n > 0) {
            array_append(&got, buf, (usize)n);
            continue;
        }
        if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) break;
        os_sleep_ms(1);
    }
    array_push(&got, 0);
    int status = got.len > 12 ? atoi((const char *)got.items + 9) : 0;
    array_free(&got);
    close(fd);
    scratch_end(scratch);
    return status;
}

TEST(oauth_flow_signs_in_renews_and_reuses_its_client) {
    FakeServer srv = fake_server("--auth", NULL);
    ArenaMark scratch = scratch_begin(NULL);
    OAuthFlowConfig cfg = {
        .endpoint = str_from_cstr(srv.endpoint), .scope = S("tools"), .timeout_ms = 20000};
    OAuthFlow *f = oauth_flow_start(&cfg, NULL, NULL);
    CHECK_EQ(flow_until(f, OAUTH_BROWSER), OAUTH_BROWSER);
    CHECK_STR(flow_query(scratch.arena, f, "scope"), S("tools"));
    Str redirect = flow_query(scratch.arena, f, "redirect_uri");
    Str state = flow_query(scratch.arena, f, "state");
    CHECK(str_ends_with(redirect, S("/callback")));
    Str root = str_sub(redirect, 0, redirect.len - strlen("/callback"));
    // Another page, another sign-in's answer, a code too long: turned away, the flow waits on.
    CHECK_EQ(browse(scratch.arena, f, root, S("/favicon.ico")), 404);
    CHECK_EQ(browse(scratch.arena, f, redirect, S("?state=other&code=c")), 400);
    char *code = arena_alloc_n(scratch.arena, char, 4098);
    memset(code, 'c', 4097);
    code[4097] = 0;
    HttpUrl at;
    CHECK(http_parse_url(redirect, &at));
    CHECK_EQ(
        raw_status(f, at.port,
                   str_fmt(scratch.arena, "/callback?state=%.*s&code=%s", STR_ARG(state), code)),
        400);
    CHECK_EQ(oauth_flow_poll(f), OAUTH_BROWSER);
    // The authorization page sends the browser back with a code.
    Fetched page = fetch_while(str_dup(scratch.arena, str_from_cstr(oauth_flow_url(f))), "GET",
                               S(""), NULL, 0, NULL, NULL);
    CHECK_EQ(page.status, 302);
    array_free(&page.body);
    CHECK_EQ(browse(scratch.arena, f, str_dup(scratch.arena, str_from_cstr(page.location)), S("")),
             200);
    CHECK_EQ(flow_until(f, OAUTH_DONE), OAUTH_DONE);
    OAuthStore kept = {0};
    if (oauth_flow_result(f)) kept = *oauth_flow_result(f);
    oauth_flow_free(f);
    CHECK(kept.client_id[0] != 0);
    CHECK(kept.token.refresh_token[0] != 0);
    CHECK(str_ends_with(str_from_cstr(kept.token_endpoint), S("/token")));
    CHECK_STR(str_from_cstr(kept.redirect_uri), redirect);
    CHECK_EQ(fake_stat(&srv, "register"), 1);

    // Renewed, the token keeps its client, its secret and where tokens are asked for.
    snprintf(kept.client_secret, sizeof kept.client_secret, "sec");
    f = oauth_refresh_start(&kept, NULL, NULL);
    CHECK_EQ(flow_until(f, OAUTH_DONE), OAUTH_DONE);
    const OAuthStore *renewed = oauth_flow_result(f);
    CHECK(renewed != NULL);
    if (renewed) {
        CHECK_STR(str_from_cstr(renewed->client_id), str_from_cstr(kept.client_id));
        CHECK_STR(str_from_cstr(renewed->client_secret), S("sec"));
        CHECK_STR(str_from_cstr(renewed->token_endpoint), str_from_cstr(kept.token_endpoint));
        CHECK_STR(str_from_cstr(renewed->redirect_uri), str_from_cstr(kept.redirect_uri));
    }
    CHECK_EQ(fake_stat(&srv, "refresh"), 1);
    oauth_flow_free(f);

    // Again with what was kept: the same client at the same address, not registered again.
    // Without a scope of its own, it asks for those the resource offers.
    cfg.previous = &kept;
    cfg.scope = S("");
    f = oauth_flow_start(&cfg, NULL, NULL);
    CHECK_EQ(flow_until(f, OAUTH_BROWSER), OAUTH_BROWSER);
    CHECK_STR(flow_query(scratch.arena, f, "scope"), S("tools"));
    CHECK_STR(flow_query(scratch.arena, f, "client_id"), str_from_cstr(kept.client_id));
    CHECK_STR(flow_query(scratch.arena, f, "redirect_uri"), redirect);
    // Refused in the browser: the flow fails, says why, and stops listening.
    state = flow_query(scratch.arena, f, "state");
    CHECK_EQ(
        browse(scratch.arena, f, redirect,
               str_fmt(scratch.arena, "?state=%.*s&error=access_denied&error_description=not+now",
                       STR_ARG(state))),
        200);
    CHECK_EQ(oauth_flow_poll(f), OAUTH_FAILED);
    CHECK(strstr(oauth_flow_error(f), "access_denied: not now") != NULL);
    CHECK_EQ(browse(scratch.arena, f, redirect, S("")), 0);
    oauth_flow_free(f);
    CHECK_EQ(fake_stat(&srv, "register"), 1);
    scratch_end(scratch);
    fake_server_stop(&srv);
}

// --- MCP Apps --------------------------------------------------------------------------------

TEST(mcp_apps_csp) {
    ArenaMark scratch = scratch_begin(NULL);
    Str none = mcp_apps_csp(scratch.arena, S(""));
    CHECK(str_find(none, S("default-src 'none'")) != STR_NPOS);
    CHECK(str_find(none, S("connect-src 'none'")) != STR_NPOS);
    Str some = mcp_apps_csp(scratch.arena,
                            S("{\"csp\":{\"connectDomains\":[\"https://api.example.com\","
                              "\"javascript:alert(1)\",\"https://x.example; script-src *\"],"
                              "\"resourceDomains\":[\"https://cdn.example.com\"]}}"));
    CHECK(str_find(some, S("connect-src https://api.example.com")) != STR_NPOS);
    CHECK(str_find(some, S("https://cdn.example.com")) != STR_NPOS);
    // What is not a plain origin is left out.
    CHECK(str_find(some, S("javascript")) == STR_NPOS);
    CHECK(str_find(some, S("script-src *")) == STR_NPOS);
    scratch_end(scratch);
}

typedef struct AppsWorld {
    McpAppHost *host;
    McpServer *server;
} AppsWorld;

static void apps_serve(void *user) {
    AppsWorld *w = user;
    mcp_poll(w->server);
    mcp_apps_poll(w->host);
}

TEST(mcp_apps_host_serves_the_view_and_bridges_calls) {
    FakeServer f = fake_server(NULL, NULL);
    AppsWorld w = {mcp_apps_new(NULL, NULL), open_remote(&f, NULL, MCP_ASK, NULL, 0, true)};
    CHECK(wait_state(w.server, MCP_READY));
    const McpTool *show = mcp_tool_named(w.server, S("show"));
    CHECK(show != NULL);
    if (!show) goto done;
    int owner = 0;
    ArenaMark scratch = scratch_begin(NULL);
    Str page = S("");
    u32 app = mcp_apps_open(w.host, &owner, w.server, show, S("{\"what\":\"cat\"}"), scratch.arena,
                            &page);
    CHECK(app != 0);
    CHECK(str_starts_with(page, S("http://127.0.0.1:")));
    CHECK_EQ(mcp_apps_count(w.host), 1);
    char opened[512];
    CHECK(mcp_apps_next_opened(w.host, opened, sizeof opened));
    CHECK_STR(str_from_cstr(opened), page);

    // The host page holds the view's frame, from the other origin.
    Fetched host = fetch_while(page, "GET", S(""), NULL, 0, apps_serve, &w);
    CHECK_EQ(host.status, 200);
    Str html = buf_text(&host.body);
    CHECK(str_find(html, S("http://localhost:")) != STR_NPOS);
    CHECK(str_find(html, S("sandbox=\"allow-scripts")) != STR_NPOS);
    array_free(&host.body);

    // The view, only from localhost, with its policy.
    Str token = str_sub(page, str_find(page, S("/app/")) + 5, page.len);
    u16 port = (u16)atoi(page.ptr + strlen("http://127.0.0.1:"));
    Str view_url = str_fmt(scratch.arena, "http://localhost:%u/view/%.*s", port, STR_ARG(token));
    Fetched view = fetch_while(view_url, "GET", S(""), NULL, 0, apps_serve, &w);
    CHECK_EQ(view.status, 200);
    CHECK(str_find(buf_text(&view.body), S("fake view")) != STR_NPOS);
    array_free(&view.body);
    Str wrong = str_fmt(scratch.arena, "http://127.0.0.1:%u/view/%.*s", port, STR_ARG(token));
    view = fetch_while(wrong, "GET", S(""), NULL, 0, apps_serve, &w);
    CHECK(view.status != 200);
    array_free(&view.body);

    // The bridge: the view initializes, then calls a tool of its server.
    Str rpc = str_fmt(scratch.arena, "http://127.0.0.1:%u/rpc/%.*s", port, STR_ARG(token));
    Str origin = str_fmt(scratch.arena, "http://127.0.0.1:%u", port);
    HttpHeader h[] = {{S("Origin"), origin}, {S("Content-Type"), S("application/json")}};
    Fetched r = fetch_while(rpc, "POST",
                            S("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ui/initialize\","
                              "\"params\":{\"protocolVersion\":\"2026-01-26\"}}"),
                            h, 2, apps_serve, &w);
    CHECK_EQ(r.status, 200);
    const JsonValue *v = json_parse(scratch.arena, buf_text(&r.body), NULL);
    CHECK_STR(json_str(json_path(v, "result.hostContext.theme"), S("")), S("dark"));
    CHECK_STR(json_str(json_path(v, "result.hostContext.toolInfo.tool.name"), S("")), S("show"));
    array_free(&r.body);
    // Without the right Origin: refused.
    HttpHeader evil[] = {{S("Origin"), S("http://evil.example")}};
    r = fetch_while(rpc, "POST", S("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"ping\"}"), evil, 1,
                    apps_serve, &w);
    CHECK_EQ(r.status, 403);
    array_free(&r.body);

    // A tool the view may call, permission "ask": the person is asked, and says yes.
    HttpRequest req = {.method = "POST",
                       .url = rpc,
                       .headers = h,
                       .header_count = 2,
                       .body = S("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\","
                                 "\"params\":{\"name\":\"app_only\",\"arguments\":{}}}")};
    HttpCall *c = http_start(&req, NULL, NULL);
    ByteBuf body = {0};
    McpAppAsk ask = {0};
    u64 start = os_now_ns();
    bool asked = false;
    while (http_poll(c, collect, &body) && os_now_ns() - start < 20000000000ull) {
        apps_serve(&w);
        if (!asked && mcp_apps_next_ask(w.host, &ask)) {
            asked = true;
            CHECK_STR(str_from_cstr(ask.tool), S("app_only"));
            mcp_apps_answer(w.host, ask.id, true);
        }
        os_sleep_ms(1);
    }
    CHECK(asked);
    CHECK_EQ(http_status(c), 200);
    v = json_parse(scratch.arena, buf_text(&body), NULL);
    CHECK(json_get(json_get(v, "result"), "structuredContent") != NULL);
    http_free(c);
    array_free(&body);

    // A tool only for the model: refused to the view.
    r = fetch_while(rpc, "POST",
                    S("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\","
                      "\"params\":{\"name\":\"look\",\"arguments\":{}}}"),
                    h, 2, apps_serve, &w);
    v = json_parse(scratch.arena, buf_text(&r.body), NULL);
    CHECK(json_get(v, "error") != NULL);
    array_free(&r.body);

    // What the view says to the thread, and the links it opens.
    r = fetch_while(rpc, "POST",
                    S("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"ui/message\",\"params\":{"
                      "\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"pick the "
                      "red one\"}]}}"),
                    h, 2, apps_serve, &w);
    array_free(&r.body);
    Str said;
    CHECK(mcp_apps_take_message(w.host, &owner, scratch.arena, &said));
    CHECK_STR(said, S("pick the red one"));
    CHECK(!mcp_apps_take_message(w.host, &owner, scratch.arena, &said));
    r = fetch_while(rpc, "POST",
                    S("{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"ui/open-link\",\"params\":{"
                      "\"url\":\"javascript:alert(1)\"}}"),
                    h, 2, apps_serve, &w);
    array_free(&r.body);
    r = fetch_while(rpc, "POST",
                    S("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"ui/open-link\",\"params\":{"
                      "\"url\":\"https://example.com/a\"}}"),
                    h, 2, apps_serve, &w);
    array_free(&r.body);
    char link[256];
    CHECK(mcp_apps_next_link(w.host, link, sizeof link));
    CHECK_STR(str_from_cstr(link), S("https://example.com/a"));
    CHECK(!mcp_apps_next_link(w.host, link, sizeof link));
    r = fetch_while(rpc, "POST",
                    S("{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"ui/update-model-context\","
                      "\"params\":{\"content\":[{\"type\":\"text\",\"text\":\"3 selected\"}]}}"),
                    h, 2, apps_serve, &w);
    array_free(&r.body);
    CHECK(str_find(mcp_apps_take_context(w.host, &owner, scratch.arena), S("3 selected")) !=
          STR_NPOS);

    // The owner goes: its app is closed, and its page says so.
    mcp_apps_forget_owner(w.host, &owner);
    CHECK_EQ(mcp_apps_count(w.host), 0);
    host = fetch_while(rpc, "POST", S("{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"ping\"}"), h, 2,
                       apps_serve, &w);
    CHECK_EQ(host.status, 404);
    array_free(&host.body);
    scratch_end(scratch);
done:
    mcp_stop(w.server);
    mcp_apps_free(w.host);
    fake_server_stop(&f);
}

TEST(mcp_remote_tells_the_server_of_apps) {
    FakeServer f = fake_server(NULL, NULL);
    // The fake's instructions say whether it was told; MCP Apps are offered only when asked.
    McpServer *s = open_remote(&f, NULL, MCP_ALLOW, NULL, 0, true);
    CHECK(wait_state(s, MCP_READY));
    ArenaMark scratch = scratch_begin(NULL);
    Str html, meta, error;
    u64 start = os_now_ns();
    while (!mcp_ui_resource(s, S("ui://fake/show"), scratch.arena, &html, &meta, &error) &&
           !error.len && os_now_ns() - start < 20000000000ull) {
        mcp_poll(s);
        os_sleep_ms(1);
    }
    CHECK(str_find(html, S("fake view")) != STR_NPOS);
    CHECK(str_find(meta, S("connectDomains")) != STR_NPOS);
    CHECK(!mcp_ui_resource(s, S("https://not-ui"), scratch.arena, &html, &meta, &error));
    CHECK(error.len > 0);
    scratch_end(scratch);
    mcp_stop(s);
    fake_server_stop(&f);
}
