// platform/tls: TLS over a descriptor the caller has already connected, through OpenSSL 3.
// Headless.
//
// This is the only module that uses OpenSSL, and it uses it for TLS alone: no other file
// includes its headers. Nothing here blocks: every call does what it can on a non-blocking
// descriptor and says what it waits for, so a connection can be driven from a poll loop.
// A Tls belongs to one thread at a time; different connections may live on different threads.
// As with platform/socket, setting one up makes the process ignore SIGPIPE: a peer that went
// away is then an error, not a signal.
//
// The descriptor stays the caller's. A typical client:
//
//   Tls *t = tls_client(fd, &(TlsClientOptions){TLS_VERIFY_FULL, "db.example.com", NULL},
//                       error, sizeof error);
//   while ((s = tls_handshake(t)) == TLS_WANT_READ || s == TLS_WANT_WRITE) poll fd for s;
//   then tls_read and tls_write, the same way; tls_free(t); close(fd);
#ifndef WYE_TLS_H
#define WYE_TLS_H

#include "base/base.h"

typedef struct Tls Tls;

typedef enum TlsVerify {
    TLS_VERIFY_NONE, // encryption only: any certificate is accepted
    TLS_VERIFY_CA,   // the chain must lead to a trusted root
    TLS_VERIFY_FULL, // and the certificate must be for the host name (or IP address) given
} TlsVerify;

typedef struct TlsClientOptions {
    TlsVerify verify;
    // Checked with TLS_VERIFY_FULL, which needs it; also sent as SNI unless it is an IP
    // literal. May be NULL with the other levels.
    const char *host;
    // A PEM file of CAs trusted instead of the system's roots; NULL or "" for the system's.
    // Read only with TLS_VERIFY_CA and TLS_VERIFY_FULL.
    const char *root_cert;
} TlsClientOptions;

typedef enum TlsStatus { TLS_OK, TLS_WANT_READ, TLS_WANT_WRITE, TLS_CLOSED, TLS_FAILED } TlsStatus;

// Starts TLS over a connected, non-blocking descriptor, which stays the caller's: it is
// closed by the caller after tls_free. NULL, with a message in error, when it cannot be set up
// (an unreadable root_cert file, for instance). On macOS the system's roots are OpenSSL's
// bundle, not the Keychain: a CA known only to the Keychain must be given as root_cert.
Tls *tls_client(int fd, const TlsClientOptions *options, char *error, usize error_cap);
// The other side, for the test servers (tests/fake_pg.c): a certificate chain and its key, PEM.
Tls *tls_server(int fd, const char *cert_path, const char *key_path, char *error, usize error_cap);
// TLS whose handshake travels inside another protocol's messages (SQL Server's TDS carries it in
// PRELOGIN packets): the caller carries the handshake's bytes, those for the peer out of
// tls_mem_take and the peer's into tls_mem_put, calling tls_handshake after each, until it
// says TLS_OK (TLS_WANT_READ means: put more). tls_mem_attach then moves the connection onto
// the descriptor, where it goes on as any other; it fails when bytes are left on either side.
Tls *tls_client_mem(const TlsClientOptions *options, char *error, usize error_cap);
Tls *tls_server_mem(const char *cert_path, const char *key_path, char *error, usize error_cap);
void tls_mem_put(Tls *t, const void *data, usize len);
usize tls_mem_take(Tls *t, void *buf, usize cap);
bool tls_mem_attach(Tls *t, int fd);
// Advances the handshake: TLS_OK once it is done; TLS_WANT_READ or TLS_WANT_WRITE: poll the
// descriptor for that and call again; TLS_FAILED: tls_error says why, certificate checks
// included ("certificate has expired", "host name mismatch"...), in words a person can act on.
TlsStatus tls_handshake(Tls *t);
// TLS_OK with *got > 0; TLS_WANT_READ / TLS_WANT_WRITE with *got == 0 (TLS may need to write
// to read); TLS_CLOSED when the other side ended the stream (close_notify or EOF); TLS_FAILED.
// cap must not be 0.
TlsStatus tls_read(Tls *t, void *buf, usize cap, usize *got);
// Writes what it can: TLS_OK with *sent > 0 (may be less than len), TLS_WANT_*, TLS_FAILED.
// len must not be 0. After TLS_WANT_*, the next call must start with the same bytes (more may
// follow them): TLS may have taken part of them already without saying so.
TlsStatus tls_write(Tls *t, const void *buf, usize len, usize *sent);
// Bytes decrypted and waiting inside TLS: read them before polling the descriptor again.
usize tls_pending(Tls *t);
// Why the last call failed; "" when nothing has.
const char *tls_error(const Tls *t);
// Sends close_notify if it can without waiting, and frees. The descriptor is not closed.
// NULL is allowed.
void tls_free(Tls *t);

// --- for tests -------------------------------------------------------------------
// Writes into an existing folder, made at test time: ca.pem (a CA), server.pem + server.key
// (signed by that CA, valid for "localhost" and 127.0.0.1 as subjectAltNames), expired.pem +
// expired.key (signed by the same CA, validity entirely in the past), other_ca.pem and
// stranger.pem + stranger.key (a server certificate for localhost signed by another CA).
// Uses OpenSSL's API (EC P-256 keys), not the openssl command.
bool tls_make_test_certs(const char *dir, char *error, usize error_cap);

#endif
