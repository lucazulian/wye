// TLS over a socket pair: certificates made at test time, both ends driven in one thread.
#include "test.h"

#include "platform/os.h"
#include "platform/tls.h"

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#define TIME_LIMIT_NS 10000000000ull

static const char *const k_cert_files[] = {"ca.pem",       "server.pem",  "server.key",
                                           "expired.pem",  "expired.key", "other_ca.pem",
                                           "stranger.pem", "stranger.key"};

// A fresh folder of certificates; false (and a failure recorded) when it cannot be made.
static bool certs_make(char dir[64]) {
    snprintf(dir, 64, "/tmp/wye_tls_XXXXXX");
    if (!test_temp_dir(dir)) {
        test_fail(__FILE__, __LINE__, "cannot make %s", dir);
        return false;
    }
    char error[256];
    bool ok = tls_make_test_certs(dir, error, sizeof error);
    if (!ok) test_fail(__FILE__, __LINE__, "tls_make_test_certs: %s", error);
    return ok;
}

static void certs_remove(const char *dir) {
    char path[128];
    for (usize i = 0; i < ARRAY_LEN(k_cert_files); i++) {
        snprintf(path, sizeof path, "%s/%s", dir, k_cert_files[i]);
        os_remove_file(path);
    }
    rmdir(dir);
}

static const char *cert_path(char out[128], const char *dir, const char *file) {
    snprintf(out, 128, "%s/%s", dir, file);
    return out;
}

typedef struct Pair {
    int client_fd, server_fd;
    Tls *client, *server;
} Pair;

// A client and a server over a non-blocking socket pair; the server shows `name`.pem and .key.
// False, with a failure recorded, when either cannot be set up.
static bool pair_open(Pair *p, const char *dir, const char *name, TlsVerify verify,
                      const char *host, const char *root_cert) {
    *p = (Pair){-1, -1, NULL, NULL};
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
        test_fail(__FILE__, __LINE__, "socketpair failed");
        return false;
    }
    for (int i = 0; i < 2; i++) fcntl(fds[i], F_SETFL, fcntl(fds[i], F_GETFL) | O_NONBLOCK);
    p->client_fd = fds[0];
    p->server_fd = fds[1];
    char cert[128], key[128], roots[128], error[256];
    snprintf(cert, sizeof cert, "%s/%s.pem", dir, name);
    snprintf(key, sizeof key, "%s/%s.key", dir, name);
    p->server = tls_server(p->server_fd, cert, key, error, sizeof error);
    if (!p->server) test_fail(__FILE__, __LINE__, "tls_server: %s", error);
    TlsClientOptions options = {verify, host, root_cert ? cert_path(roots, dir, root_cert) : NULL};
    p->client = tls_client(p->client_fd, &options, error, sizeof error);
    if (!p->client) test_fail(__FILE__, __LINE__, "tls_client: %s", error);
    return p->client && p->server;
}

static void pair_close(Pair *p) {
    tls_free(p->client);
    tls_free(p->server);
    if (p->client_fd >= 0) close(p->client_fd);
    if (p->server_fd >= 0) close(p->server_fd);
}

static bool finished(TlsStatus s) {
    return s == TLS_OK || s == TLS_FAILED || s == TLS_CLOSED;
}

static short events_for(TlsStatus s) {
    return s == TLS_WANT_WRITE ? POLLOUT : POLLIN;
}

// Drives both handshakes in turn until both have ended, one way or the other.
static void handshake_both(Pair *p, TlsStatus *client, TlsStatus *server) {
    *client = *server = TLS_WANT_READ;
    u64 deadline = os_now_ns() + TIME_LIMIT_NS;
    for (;;) {
        if (!finished(*client)) *client = tls_handshake(p->client);
        if (!finished(*server)) *server = tls_handshake(p->server);
        if (finished(*client) && finished(*server)) return;
        if (os_now_ns() > deadline) {
            test_fail(__FILE__, __LINE__, "the handshakes took too long");
            return;
        }
        struct pollfd fds[2];
        nfds_t n = 0;
        if (!finished(*client)) fds[n++] = (struct pollfd){p->client_fd, events_for(*client), 0};
        if (!finished(*server)) fds[n++] = (struct pollfd){p->server_fd, events_for(*server), 0};
        // A side still waiting after the other gave up may be waiting for nothing.
        if (poll(fds, n, 100) == 0 && (*client == TLS_FAILED || *server == TLS_FAILED)) return;
    }
}

// Both sides done; on failure the reasons are recorded.
static bool handshake_ok(Pair *p) {
    TlsStatus client, server;
    handshake_both(p, &client, &server);
    if (client != TLS_OK)
        test_fail(__FILE__, __LINE__, "client: %d %s", client, tls_error(p->client));
    if (server != TLS_OK)
        test_fail(__FILE__, __LINE__, "server: %d %s", server, tls_error(p->server));
    return client == TLS_OK && server == TLS_OK;
}

// The client's handshake fails, saying something that contains `words`; the server's fails too
// (it is told by an alert).
static void handshake_refused(Pair *p, const char *words) {
    TlsStatus client, server;
    handshake_both(p, &client, &server);
    CHECK_EQ(client, TLS_FAILED);
    CHECK(server != TLS_OK);
    if (!strstr(tls_error(p->client), words))
        test_fail(__FILE__, __LINE__, "\"%s\" does not say \"%s\"", tls_error(p->client), words);
}

// Writes len bytes on one side and reads them on the other, both moved along in turn, with
// reads of at most `chunk` bytes. True when every byte arrived as sent.
static bool transfer(Tls *from, int from_fd, Tls *to, int to_fd, const u8 *data, usize len,
                     usize chunk) {
    u8 *got_data = malloc(len);
    ASSERT(got_data);
    usize sent = 0, got = 0;
    bool ok = true;
    u64 deadline = os_now_ns() + TIME_LIMIT_NS;
    while (ok && got < len) {
        TlsStatus write_status = TLS_OK, read_status = TLS_OK;
        if (sent < len) {
            usize n = 0;
            write_status = tls_write(from, data + sent, len - sent, &n);
            ok = write_status != TLS_FAILED && write_status != TLS_CLOSED;
            if (write_status == TLS_OK) ok = ok && n > 0 && n <= len - sent;
            sent += n;
        }
        while (ok && got < len) {
            usize n = 0;
            read_status = tls_read(to, got_data + got, MIN(chunk, len - got), &n);
            if (read_status != TLS_OK) break;
            ok = n > 0;
            got += n;
        }
        ok = ok && read_status != TLS_FAILED && read_status != TLS_CLOSED;
        if (!ok || got == len) break;
        if (os_now_ns() > deadline) {
            ok = false;
            break;
        }
        // Waits only when neither side can move: the writer is blocked or done.
        if (sent < len && write_status == TLS_OK) continue;
        struct pollfd fds[2] = {{to_fd, events_for(read_status), 0},
                                {from_fd, events_for(write_status), 0}};
        poll(fds, sent < len ? 2 : 1, 100);
    }
    ok = ok && got == len && sent == len && memcmp(got_data, data, len) == 0;
    free(got_data);
    return ok;
}

static u8 *pattern(usize len, u32 seed) {
    u8 *data = malloc(len);
    ASSERT(data);
    u32 x = seed;
    for (usize i = 0; i < len; i++) {
        x = x * 1103515245u + 12345u;
        data[i] = (u8)(x >> 16);
    }
    return data;
}

TEST(tls_verify_none_accepts_any_certificate) {
    char dir[64];
    if (!certs_make(dir)) return;
    static const char *const servers[] = {"server", "stranger", "expired"};
    for (usize i = 0; i < ARRAY_LEN(servers); i++) {
        Pair p;
        if (pair_open(&p, dir, servers[i], TLS_VERIFY_NONE, NULL, NULL)) handshake_ok(&p);
        pair_close(&p);
    }
    // A host name with no checks is only sent along.
    Pair p;
    if (pair_open(&p, dir, "stranger", TLS_VERIFY_NONE, "db.example.com", NULL)) handshake_ok(&p);
    pair_close(&p);
    certs_remove(dir);
}

TEST(tls_verify_ca_checks_the_chain) {
    char dir[64];
    if (!certs_make(dir)) return;
    Pair p;
    if (pair_open(&p, dir, "server", TLS_VERIFY_CA, NULL, "ca.pem")) handshake_ok(&p);
    pair_close(&p);
    // The name is not checked at this level.
    if (pair_open(&p, dir, "server", TLS_VERIFY_CA, "db.example.com", "ca.pem")) handshake_ok(&p);
    pair_close(&p);
    // Signed by a CA the client does not know.
    if (pair_open(&p, dir, "stranger", TLS_VERIFY_CA, NULL, "ca.pem"))
        handshake_refused(&p, "not signed by a trusted CA");
    pair_close(&p);
    // The other way round: the root given is not the one that signed it.
    if (pair_open(&p, dir, "server", TLS_VERIFY_CA, NULL, "other_ca.pem"))
        handshake_refused(&p, "not signed by a trusted CA");
    pair_close(&p);
    // Signed by the right CA, but no longer valid.
    if (pair_open(&p, dir, "expired", TLS_VERIFY_CA, NULL, "ca.pem"))
        handshake_refused(&p, "certificate has expired (it was valid until ");
    pair_close(&p);
    // The system's roots do not include a CA made a moment ago.
    if (pair_open(&p, dir, "server", TLS_VERIFY_CA, NULL, NULL))
        handshake_refused(&p, "not signed by a trusted CA");
    pair_close(&p);
    certs_remove(dir);
}

TEST(tls_verify_full_checks_the_name) {
    char dir[64];
    if (!certs_make(dir)) return;
    Pair p;
    if (pair_open(&p, dir, "server", TLS_VERIFY_FULL, "localhost", "ca.pem")) handshake_ok(&p);
    pair_close(&p);
    if (pair_open(&p, dir, "server", TLS_VERIFY_FULL, "127.0.0.1", "ca.pem")) handshake_ok(&p);
    pair_close(&p);
    if (pair_open(&p, dir, "server", TLS_VERIFY_FULL, "db.example.com", "ca.pem")) {
        handshake_refused(&p, "host name mismatch");
        // Says which names it would have taken, and which one it was given.
        CHECK(strstr(tls_error(p.client), "localhost, 127.0.0.1"));
        CHECK(strstr(tls_error(p.client), "db.example.com"));
    }
    pair_close(&p);
    if (pair_open(&p, dir, "server", TLS_VERIFY_FULL, "127.0.0.2", "ca.pem"))
        handshake_refused(&p, "IP address mismatch");
    pair_close(&p);
    // The chain is still checked first.
    if (pair_open(&p, dir, "stranger", TLS_VERIFY_FULL, "localhost", "ca.pem"))
        handshake_refused(&p, "not signed by a trusted CA");
    pair_close(&p);
    if (pair_open(&p, dir, "expired", TLS_VERIFY_FULL, "localhost", "ca.pem"))
        handshake_refused(&p, "expired");
    pair_close(&p);
    certs_remove(dir);
}

TEST(tls_setup_errors) {
    char dir[64];
    if (!certs_make(dir)) return;
    int fds[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    char error[256], path[128], missing[128];

    // A root file that is not there.
    cert_path(missing, dir, "nothing.pem");
    TlsClientOptions options = {TLS_VERIFY_CA, "localhost", missing};
    CHECK(tls_client(fds[0], &options, error, sizeof error) == NULL);
    CHECK(strstr(error, "nothing.pem") && strstr(error, "No such file"));
    options.verify = TLS_VERIFY_FULL;
    CHECK(tls_client(fds[0], &options, error, sizeof error) == NULL);
    CHECK(strstr(error, "nothing.pem"));
    // Without checks the root file is not read at all.
    options.verify = TLS_VERIFY_NONE;
    Tls *t = tls_client(fds[0], &options, error, sizeof error);
    CHECK(t && error[0] == 0 && tls_error(t)[0] == 0);
    tls_free(t);

    // A file that is there but holds no certificate.
    options = (TlsClientOptions){TLS_VERIFY_CA, NULL, cert_path(path, dir, "server.key")};
    CHECK(tls_client(fds[0], &options, error, sizeof error) == NULL);
    CHECK(strstr(error, "server.key"));

    // Checking the name needs one.
    options = (TlsClientOptions){TLS_VERIFY_FULL, NULL, NULL};
    CHECK(tls_client(fds[0], &options, error, sizeof error) == NULL);
    CHECK(strstr(error, "host name"));
    options.host = "";
    CHECK(tls_client(fds[0], &options, error, sizeof error) == NULL);

    // A server whose key is missing, or is not the certificate's.
    char cert[128], key[128];
    cert_path(cert, dir, "server.pem");
    CHECK(tls_server(fds[1], cert, missing, error, sizeof error) == NULL);
    CHECK(strstr(error, "nothing.pem"));
    CHECK(tls_server(fds[1], cert, cert_path(key, dir, "stranger.key"), error, sizeof error) ==
          NULL);
    CHECK(strstr(error, "does not go with"));
    CHECK(tls_server(fds[1], missing, key, error, sizeof error) == NULL);
    CHECK(strstr(error, "nothing.pem"));

    tls_free(NULL);
    close(fds[0]);
    close(fds[1]);
    certs_remove(dir);
}

TEST(tls_data_both_ways) {
    char dir[64];
    if (!certs_make(dir)) return;
    Pair p;
    if (pair_open(&p, dir, "server", TLS_VERIFY_FULL, "localhost", "ca.pem") && handshake_ok(&p)) {
        // A short message, read in pieces: the rest waits inside TLS, not on the socket.
        static const u8 hello[] = "a message shorter than one TLS record";
        usize n = 0;
        CHECK_EQ(tls_write(p.client, hello, sizeof hello, &n), TLS_OK);
        CHECK_EQ(n, sizeof hello);
        u8 buf[8];
        TlsStatus s = TLS_WANT_READ;
        for (int i = 0; i < 100 && s == TLS_WANT_READ; i++) {
            struct pollfd fd = {p.server_fd, POLLIN, 0};
            poll(&fd, 1, 100);
            s = tls_read(p.server, buf, sizeof buf, &n);
        }
        CHECK_EQ(s, TLS_OK);
        CHECK_EQ(n, sizeof buf);
        CHECK(memcmp(buf, hello, sizeof buf) == 0);
        CHECK_EQ(tls_pending(p.server), sizeof hello - sizeof buf);
        u8 rest[sizeof hello];
        CHECK_EQ(tls_read(p.server, rest, sizeof rest, &n), TLS_OK);
        CHECK_EQ(n, sizeof hello - sizeof buf);
        CHECK(memcmp(rest, hello + sizeof buf, n) == 0);
        CHECK_EQ(tls_pending(p.server), 0);
        // Nothing more: wait, not an end.
        CHECK_EQ(tls_read(p.server, rest, sizeof rest, &n), TLS_WANT_READ);
        CHECK_EQ(n, 0);

        // Much more than a record (16 KB) and than the socket holds, in both directions.
        usize len = KB(100);
        u8 *up = pattern(len, 1), *down = pattern(len, 2);
        CHECK(transfer(p.client, p.client_fd, p.server, p.server_fd, up, len, KB(64)));
        CHECK(transfer(p.server, p.server_fd, p.client, p.client_fd, down, len, 1000));
        free(up);
        free(down);
    }
    pair_close(&p);
    certs_remove(dir);
}

TEST(tls_closed_after_the_peer_ends) {
    char dir[64];
    if (!certs_make(dir)) return;
    u8 buf[64];
    usize n = 0;

    // The server says goodbye properly: close_notify, then the descriptor closes.
    Pair p;
    if (pair_open(&p, dir, "server", TLS_VERIFY_NONE, NULL, NULL) && handshake_ok(&p)) {
        tls_free(p.server);
        p.server = NULL;
        close(p.server_fd);
        p.server_fd = -1;
        TlsStatus s = TLS_WANT_READ;
        for (int i = 0; i < 100 && s == TLS_WANT_READ; i++) {
            struct pollfd fd = {p.client_fd, POLLIN, 0};
            poll(&fd, 1, 100);
            s = tls_read(p.client, buf, sizeof buf, &n);
        }
        CHECK_EQ(s, TLS_CLOSED);
        CHECK_EQ(n, 0);
        CHECK_EQ(tls_read(p.client, buf, sizeof buf, &n), TLS_CLOSED);
        // Nobody is there to write to; it fails without a signal ending the tests.
        static const u8 late[] = "too late";
        s = tls_write(p.client, late, sizeof late, &n);
        CHECK(s == TLS_FAILED);
        CHECK(tls_error(p.client)[0] != 0);
    }
    pair_close(&p);

    // The stream simply ends, without close_notify: the same for the reader.
    if (pair_open(&p, dir, "server", TLS_VERIFY_NONE, NULL, NULL) && handshake_ok(&p)) {
        static const u8 last[] = "last words";
        CHECK_EQ(tls_write(p.server, last, sizeof last, &n), TLS_OK);
        shutdown(p.server_fd, SHUT_WR);
        usize got = 0;
        TlsStatus s = TLS_WANT_READ;
        for (int i = 0; i < 100 && (s == TLS_WANT_READ || s == TLS_OK); i++) {
            struct pollfd fd = {p.client_fd, POLLIN, 0};
            poll(&fd, 1, 100);
            s = tls_read(p.client, buf + got, sizeof buf - got, &n);
            got += n;
        }
        CHECK_EQ(s, TLS_CLOSED);
        CHECK_EQ(got, sizeof last);
        CHECK(memcmp(buf, last, sizeof last) == 0);
        CHECK_EQ(tls_read(p.client, buf, sizeof buf, &n), TLS_CLOSED);
    }
    // The server's close_notify now goes nowhere; freeing it must not raise SIGPIPE either.
    pair_close(&p);

    // Ended in the middle of the handshake: a failure, not an end of stream. (The server's end
    // is shut rather than closed: Linux resets a socket closed with unread data in it.)
    if (pair_open(&p, dir, "server", TLS_VERIFY_NONE, NULL, NULL)) {
        CHECK_EQ(tls_handshake(p.client), TLS_WANT_READ);
        shutdown(p.server_fd, SHUT_WR);
        CHECK_EQ(tls_handshake(p.client), TLS_FAILED);
        CHECK(strstr(tls_error(p.client), "closed the connection during the TLS handshake"));
        CHECK_EQ(tls_handshake(p.client), TLS_FAILED);
    }
    pair_close(&p);
    certs_remove(dir);
}

// Connections on threads of their own, at the same time, as the database connections will be.
typedef struct ThreadRun {
    const char *dir;
    u32 seed;
    bool ok;
} ThreadRun;

static void *connection_thread(void *arg) {
    ThreadRun *run = arg;
    Pair p;
    if (pair_open(&p, run->dir, "server", TLS_VERIFY_FULL, "localhost", "ca.pem") &&
        handshake_ok(&p)) {
        usize len = KB(48);
        u8 *data = pattern(len, run->seed);
        run->ok = transfer(p.client, p.client_fd, p.server, p.server_fd, data, len, KB(4)) &&
                  transfer(p.server, p.server_fd, p.client, p.client_fd, data, len, KB(16));
        free(data);
    }
    pair_close(&p);
    return NULL;
}

TEST(tls_connections_on_threads) {
    char dir[64];
    if (!certs_make(dir)) return;
    enum { THREADS = 4 };
    pthread_t threads[THREADS];
    ThreadRun runs[THREADS];
    for (u32 i = 0; i < THREADS; i++) {
        runs[i] = (ThreadRun){dir, i + 10, false};
        CHECK(pthread_create(&threads[i], NULL, connection_thread, &runs[i]) == 0);
    }
    for (u32 i = 0; i < THREADS; i++) {
        pthread_join(threads[i], NULL);
        CHECK(runs[i].ok);
    }
    certs_remove(dir);
}

// A handshake carried by the caller, as TDS carries it in PRELOGIN packets, then the two ends
// moved onto a socket pair, where data flows as on any other connection.
TEST(tls_memory_handshake_then_socket) {
    char dir[64];
    if (!certs_make(dir)) return;
    char ca[128], cert[128], key[128], err[256];
    TlsClientOptions o = {TLS_VERIFY_FULL, "localhost", cert_path(ca, dir, "ca.pem")};
    Tls *client = tls_client_mem(&o, err, sizeof err);
    Tls *server = tls_server_mem(cert_path(cert, dir, "server.pem"),
                                 cert_path(key, dir, "server.key"), err, sizeof err);
    CHECK(client && server);
    int fds[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    for (int i = 0; i < 2; i++) fcntl(fds[i], F_SETFL, fcntl(fds[i], F_GETFL) | O_NONBLOCK);
    TlsStatus cs = TLS_WANT_READ, ss = TLS_WANT_READ;
    u8 buf[KB(16)];
    for (int round = 0; client && server && round < 20 && (cs != TLS_OK || ss != TLS_OK); round++) {
        cs = tls_handshake(client);
        usize n;
        while ((n = tls_mem_take(client, buf, sizeof buf)) > 0) tls_mem_put(server, buf, n);
        ss = tls_handshake(server);
        while ((n = tls_mem_take(server, buf, sizeof buf)) > 0) tls_mem_put(client, buf, n);
    }
    CHECK_EQ(cs, TLS_OK);
    CHECK_EQ(ss, TLS_OK);
    if (cs == TLS_OK && ss == TLS_OK) {
        CHECK(tls_mem_attach(client, fds[0]));
        CHECK(tls_mem_attach(server, fds[1]));
        static const u8 hello[] = "after the handshake";
        usize n = 0;
        CHECK_EQ(tls_write(client, hello, sizeof hello, &n), TLS_OK);
        TlsStatus s = TLS_WANT_READ;
        for (int i = 0; i < 100 && s == TLS_WANT_READ; i++) {
            struct pollfd fd = {fds[1], POLLIN, 0};
            poll(&fd, 1, 100);
            s = tls_read(server, buf, sizeof buf, &n);
        }
        CHECK_EQ(s, TLS_OK);
        CHECK_EQ(n, sizeof hello);
        CHECK(memcmp(buf, hello, sizeof hello) == 0);
    }
    // A connection whose handshake left bytes unread cannot move.
    Tls *half = tls_client_mem(&o, err, sizeof err);
    tls_mem_put(half, "x", 1);
    CHECK(!tls_mem_attach(half, fds[0]));
    tls_free(half);
    tls_free(client);
    tls_free(server);
    close(fds[0]);
    close(fds[1]);
    certs_remove(dir);
}
