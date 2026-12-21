#include "platform/tls.h"

#include <arpa/inet.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

struct Tls {
    // One context per connection: nothing is shared between connections, so each may live on
    // its own thread without locks of ours. Loading the roots again each time is cheap next to
    // a handshake over the network.
    SSL_CTX *ctx;
    SSL *ssl;
    char host[256];        // for messages only
    bool verifying;        // certificates are checked: a failed handshake may be their fault
    bool system_roots;     // they are checked against the system's roots, not a given file
    bool fatal;            // OpenSSL saw a fatal error: no other call is made, not even shutdown
    bool closed;           // the other side ended the stream
    BIO *mem_in, *mem_out; // a handshake carried by the caller (tls_client_mem); owned by ssl
    char error[512];
};

static void put(char *out, usize cap, const char *fmt, ...) WYE_PRINTF(3, 4);
static void put(char *out, usize cap, const char *fmt, ...) {
    if (!out || cap == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out, cap, fmt, ap);
    va_end(ap);
}

// What OpenSSL queued first, which is the most specific, in its own words. The rest of the
// queue is dropped: the queue is per thread, and what is left in it would be blamed on the next
// call made on this thread, which may be for another connection.
static void openssl_reason(char *out, usize cap) {
    unsigned long e = ERR_get_error();
    ERR_clear_error();
    if (e == 0) {
        put(out, cap, "unknown error");
    } else if (ERR_SYSTEM_ERROR(e)) {
        put(out, cap, "%s", strerror(ERR_GET_REASON(e)));
    } else if (ERR_reason_error_string(e)) {
        put(out, cap, "%s", ERR_reason_error_string(e));
    } else {
        char text[256];
        ERR_error_string_n(e, text, sizeof text);
        put(out, cap, "%s", text);
    }
}

// A peer that went away must be an error code, not a signal that ends the editor, as in
// socket.c. SSL_write cannot pass MSG_NOSIGNAL, so where the socket option exists it is used
// too; on a descriptor that is not a socket it fails, which is harmless.
static void no_sigpipe(int fd) {
    signal(SIGPIPE, SIG_IGN);
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#else
    UNUSED(fd);
#endif
}

static bool is_ip_literal(const char *host) {
    unsigned char addr[16];
    return inet_pton(AF_INET, host, addr) == 1 || inet_pton(AF_INET6, host, addr) == 1;
}

// Common to both sides. NULL with the reason in error.
static Tls *tls_new(const SSL_METHOD *method, char *error, usize error_cap) {
    Tls *t = calloc(1, sizeof *t);
    ASSERT(t);
    t->ctx = SSL_CTX_new(method);
    if (!t->ctx) {
        char why[256];
        openssl_reason(why, sizeof why);
        put(error, error_cap, "cannot set up TLS: %s", why);
        free(t);
        return NULL;
    }
    // TLS 1.0 and 1.1 are broken; every server still in use speaks 1.2.
    SSL_CTX_set_min_proto_version(t->ctx, TLS1_2_VERSION);
    // tls_write reports what went out as soon as a record has, and the caller's buffer may move
    // between a call that had to wait and the next one.
    SSL_CTX_set_mode(t->ctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    return t;
}

// Frees what tls_new and a failed setup made, without a shutdown.
static Tls *tls_abandon(Tls *t) {
    if (t->ssl) SSL_free(t->ssl);
    SSL_CTX_free(t->ctx);
    free(t);
    ERR_clear_error();
    return NULL;
}

// fd < 0: the handshake's bytes go through memory, carried by the caller.
static bool attach(Tls *t, int fd, char *error, usize error_cap) {
    t->ssl = SSL_new(t->ctx);
    if (t->ssl && fd < 0) {
        t->mem_in = BIO_new(BIO_s_mem());
        t->mem_out = BIO_new(BIO_s_mem());
        if (t->mem_in && t->mem_out) {
            SSL_set_bio(t->ssl, t->mem_in, t->mem_out);
            return true;
        }
        BIO_free(t->mem_in);
        BIO_free(t->mem_out);
        t->mem_in = t->mem_out = NULL;
    }
    if (!t->ssl || fd < 0 || !SSL_set_fd(t->ssl, fd)) {
        char why[256];
        openssl_reason(why, sizeof why);
        put(error, error_cap, "cannot set up TLS: %s", why);
        return false;
    }
    no_sigpipe(fd);
    return true;
}

static Tls *client(int fd, const TlsClientOptions *options, char *error, usize error_cap) {
    ASSERT(options);
    put(error, error_cap, "%s", "");
    ERR_clear_error();
    const char *host = options->host && options->host[0] ? options->host : NULL;
    if (options->verify == TLS_VERIFY_FULL && !host) {
        put(error, error_cap,
            "checking that the certificate is for the server needs its host name");
        return NULL;
    }
    Tls *t = tls_new(TLS_client_method(), error, error_cap);
    if (!t) return NULL;
    if (host) snprintf(t->host, sizeof t->host, "%s", host);

    if (options->verify == TLS_VERIFY_NONE) {
        SSL_CTX_set_verify(t->ctx, SSL_VERIFY_NONE, NULL);
    } else {
        const char *roots = options->root_cert && options->root_cert[0] ? options->root_cert : NULL;
        if (roots) {
            if (!SSL_CTX_load_verify_locations(t->ctx, roots, NULL)) {
                char why[256];
                openssl_reason(why, sizeof why);
                put(error, error_cap, "cannot read the root certificates in %s: %s", roots, why);
                return tls_abandon(t);
            }
        } else {
            t->system_roots = true;
            if (!SSL_CTX_set_default_verify_paths(t->ctx)) {
                char why[256];
                openssl_reason(why, sizeof why);
                put(error, error_cap, "cannot load the system's root certificates: %s", why);
                return tls_abandon(t);
            }
        }
        SSL_CTX_set_verify(t->ctx, SSL_VERIFY_PEER, NULL);
        t->verifying = true;
    }
    if (!attach(t, fd, error, error_cap)) return tls_abandon(t);
    SSL_set_connect_state(t->ssl);

    bool ip = host && is_ip_literal(host);
    // Server Name Indication carries host names only (RFC 6066).
    if (host && !ip && !SSL_set_tlsext_host_name(t->ssl, host)) {
        char why[256];
        openssl_reason(why, sizeof why);
        put(error, error_cap, "cannot use %s as the server's name: %s", host, why);
        return tls_abandon(t);
    }
    if (options->verify == TLS_VERIFY_FULL) {
        // Through the verification parameters: SSL_set1_host is deprecated from OpenSSL 4.
        X509_VERIFY_PARAM *param = SSL_get0_param(t->ssl);
        bool ok;
        if (ip) {
            ok = X509_VERIFY_PARAM_set1_ip_asc(param, host);
        } else {
            X509_VERIFY_PARAM_set_hostflags(param, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
            ok = X509_VERIFY_PARAM_set1_host(param, host, 0);
        }
        if (!ok) {
            char why[256];
            openssl_reason(why, sizeof why);
            put(error, error_cap, "cannot check certificates for %s: %s", host, why);
            return tls_abandon(t);
        }
    }
    ERR_clear_error();
    return t;
}

static Tls *server(int fd, const char *cert_path, const char *key_path, char *error,
                   usize error_cap) {
    put(error, error_cap, "%s", "");
    ERR_clear_error();
    Tls *t = tls_new(TLS_server_method(), error, error_cap);
    if (!t) return NULL;
    char why[256];
    if (SSL_CTX_use_certificate_chain_file(t->ctx, cert_path) != 1) {
        openssl_reason(why, sizeof why);
        put(error, error_cap, "cannot read the certificate in %s: %s", cert_path, why);
        return tls_abandon(t);
    }
    // Taking the key also checks it against the certificate.
    if (SSL_CTX_use_PrivateKey_file(t->ctx, key_path, SSL_FILETYPE_PEM) != 1) {
        unsigned long first = ERR_peek_error();
        bool mismatch = ERR_GET_LIB(first) == ERR_LIB_X509 &&
                        (ERR_GET_REASON(first) == X509_R_KEY_VALUES_MISMATCH ||
                         ERR_GET_REASON(first) == X509_R_KEY_TYPE_MISMATCH);
        openssl_reason(why, sizeof why);
        if (mismatch)
            put(error, error_cap, "the key in %s does not go with the certificate in %s", key_path,
                cert_path);
        else
            put(error, error_cap, "cannot read the key in %s: %s", key_path, why);
        return tls_abandon(t);
    }
    // The clients here never resume a session, and a ticket nobody reads can turn a clean close
    // of a TCP connection into a reset.
    SSL_CTX_set_num_tickets(t->ctx, 0);
    if (!attach(t, fd, error, error_cap)) return tls_abandon(t);
    SSL_set_accept_state(t->ssl);
    ERR_clear_error();
    return t;
}

Tls *tls_client(int fd, const TlsClientOptions *options, char *error, usize error_cap) {
    ASSERT(fd >= 0);
    return client(fd, options, error, error_cap);
}

Tls *tls_server(int fd, const char *cert_path, const char *key_path, char *error, usize error_cap) {
    ASSERT(fd >= 0);
    return server(fd, cert_path, key_path, error, error_cap);
}

Tls *tls_client_mem(const TlsClientOptions *options, char *error, usize error_cap) {
    return client(-1, options, error, error_cap);
}

Tls *tls_server_mem(const char *cert_path, const char *key_path, char *error, usize error_cap) {
    return server(-1, cert_path, key_path, error, error_cap);
}

void tls_mem_put(Tls *t, const void *data, usize len) {
    if (!t->mem_in || !len) return;
    ASSERT(len <= 0x7fffffff);
    BIO_write(t->mem_in, data, (int)len);
}

usize tls_mem_take(Tls *t, void *buf, usize cap) {
    if (!t->mem_out || !cap) return 0;
    int n = BIO_read(t->mem_out, buf, (int)MIN(cap, 0x7fffffff));
    return n > 0 ? (usize)n : 0;
}

bool tls_mem_attach(Tls *t, int fd) {
    if (!t->mem_in || t->fatal || BIO_ctrl_pending(t->mem_in) || BIO_ctrl_pending(t->mem_out))
        return false;
    BIO *sock = BIO_new_socket(fd, BIO_NOCLOSE);
    if (!sock) return false;
    // SSL_set_bio frees the memory BIOs it replaces.
    SSL_set_bio(t->ssl, sock, sock);
    t->mem_in = t->mem_out = NULL;
    no_sigpipe(fd);
    return true;
}

// Names from a certificate are the other side's text: only printable ASCII reaches a message.
static void append_name(char *out, usize cap, const unsigned char *name, usize len) {
    usize at = strlen(out);
    for (usize i = 0; i < len && at + 1 < cap; i++)
        out[at++] = name[i] >= 0x20 && name[i] < 0x7f ? (char)name[i] : '?';
    out[at] = 0;
}

// ASN1_STRING_length is deprecated from OpenSSL 4.1, whose replacement 3 does not have.
static usize asn1_length(const ASN1_STRING *s) {
#if OPENSSL_VERSION_NUMBER >= 0x40100000L
    return ASN1_STRING_get_length(s);
#else
    int n = ASN1_STRING_length(s);
    return n > 0 ? (usize)n : 0;
#endif
}

// The DNS names and addresses a certificate is for, "localhost, 127.0.0.1"; "" when it names
// none.
static void certificate_names(const X509 *cert, char *out, usize cap) {
    out[0] = 0;
    GENERAL_NAMES *names = X509_get_ext_d2i(cert, NID_subject_alt_name, NULL, NULL);
    if (!names) return;
    int count = sk_GENERAL_NAME_num(names), shown = 0;
    for (int i = 0; i < count && shown < 6; i++) {
        const GENERAL_NAME *name = sk_GENERAL_NAME_value(names, i);
        const ASN1_STRING *value = NULL;
        if (name->type == GEN_DNS) value = name->d.dNSName;
        if (name->type == GEN_IPADD) value = name->d.iPAddress;
        if (!value) continue;
        if (shown++ > 0) append_name(out, cap, (const unsigned char *)", ", 2);
        const unsigned char *bytes = ASN1_STRING_get0_data(value);
        usize len = asn1_length(value);
        char ip[INET6_ADDRSTRLEN];
        if (name->type == GEN_IPADD) {
            int family = len == 4 ? AF_INET : len == 16 ? AF_INET6 : 0;
            if (family && inet_ntop(family, bytes, ip, sizeof ip))
                append_name(out, cap, (const unsigned char *)ip, strlen(ip));
            else
                append_name(out, cap, (const unsigned char *)"?", 1);
        } else {
            append_name(out, cap, bytes, len);
        }
    }
    GENERAL_NAMES_free(names);
}

// Why the server's certificate was refused, from the result the verifier kept.
static void verify_error(Tls *t, long result) {
    const STACK_OF(X509) *chain = SSL_get_peer_cert_chain(t->ssl);
    const X509 *cert = chain && sk_X509_num(chain) > 0 ? sk_X509_value(chain, 0) : NULL;
    const char *said = X509_verify_cert_error_string(result);
    char names[200] = "", date[32] = "";
    switch (result) {
    case X509_V_ERR_HOSTNAME_MISMATCH:
    case X509_V_ERR_IP_ADDRESS_MISMATCH: {
        bool ip = result == X509_V_ERR_IP_ADDRESS_MISMATCH;
        if (cert) certificate_names(cert, names, sizeof names);
        if (names[0])
            put(t->error, sizeof t->error,
                "%s mismatch: the server's certificate is for %s, not %s",
                ip ? "IP address" : "host name", names, t->host);
        else
            put(t->error, sizeof t->error, "%s mismatch: the server's certificate is not for %s",
                ip ? "IP address" : "host name", t->host);
        break;
    }
    case X509_V_ERR_CERT_HAS_EXPIRED:
    case X509_V_ERR_CERT_NOT_YET_VALID: {
        bool expired = result == X509_V_ERR_CERT_HAS_EXPIRED;
        // The date of the certificate in the chain that is out of date is not known here; the
        // server's own is the usual culprit.
        struct tm when;
        const ASN1_TIME *limit = !cert     ? NULL
                                 : expired ? X509_get0_notAfter(cert)
                                           : X509_get0_notBefore(cert);
        if (limit && ASN1_TIME_to_tm(limit, &when)) strftime(date, sizeof date, "%Y-%m-%d", &when);
        if (expired)
            put(t->error, sizeof t->error, "the server's certificate has expired%s%s%s",
                date[0] ? " (it was valid until " : "", date, date[0] ? ")" : "");
        else
            put(t->error, sizeof t->error, "the server's certificate is not valid yet%s%s%s",
                date[0] ? " (it will be from " : "", date, date[0] ? ")" : "");
        break;
    }
    case X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT:
    case X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY:
    case X509_V_ERR_SELF_SIGNED_CERT_IN_CHAIN:
    case X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT:
    case X509_V_ERR_UNABLE_TO_VERIFY_LEAF_SIGNATURE:
        put(t->error, sizeof t->error,
            "the server's certificate is not signed by a trusted CA (%s): %s", said,
            t->system_roots
                ? "give the certificate of the CA that signed it as the root certificate"
                : "the root certificate given is not the one that signed it");
        break;
    default:
        put(t->error, sizeof t->error, "the server's certificate was refused: %s", said);
        break;
    }
}

static void fail(Tls *t, const char *fmt, ...) WYE_PRINTF(2, 3);
static void fail(Tls *t, const char *fmt, ...) {
    t->fatal = true;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t->error, sizeof t->error, fmt, ap);
    va_end(ap);
}

// What a call that returned r (<= 0) means. sys is errno just after the call.
static TlsStatus outcome(Tls *t, int r, int sys, bool handshake) {
    int kind = SSL_get_error(t->ssl, r);
    unsigned long first = ERR_peek_error();
    bool eof = false;
    switch (kind) {
    case SSL_ERROR_WANT_READ:
        return TLS_WANT_READ;
    case SSL_ERROR_WANT_WRITE:
        return TLS_WANT_WRITE;
    case SSL_ERROR_ZERO_RETURN: // close_notify
        if (!handshake) {
            t->closed = true;
            return TLS_CLOSED;
        }
        eof = true;
        break;
    case SSL_ERROR_SYSCALL:
        // OpenSSL 1.1 said this, with nothing queued, for an end of stream.
        eof = first == 0 && sys == 0;
        if (!eof && first == 0) {
            fail(t, "%s%s", handshake ? "TLS handshake failed: " : "", strerror(sys));
            return TLS_FAILED;
        }
        break;
    case SSL_ERROR_SSL:
        // OpenSSL 3 says this for an end of stream without close_notify.
        eof = ERR_GET_LIB(first) == ERR_LIB_SSL &&
              ERR_GET_REASON(first) == SSL_R_UNEXPECTED_EOF_WHILE_READING;
        break;
    default:
        fail(t, "unexpected state %d in OpenSSL", kind);
        return TLS_FAILED;
    }
    if (eof && !handshake) {
        t->fatal = true; // an end of stream without close_notify
        t->closed = true;
        return TLS_CLOSED;
    }
    if (eof) {
        fail(t, "the other side closed the connection during the TLS handshake");
        return TLS_FAILED;
    }
    // OpenSSL keeps a verdict on the certificate even when told not to check it.
    long verified = SSL_get_verify_result(t->ssl);
    if (handshake && t->verifying && verified != X509_V_OK) {
        verify_error(t, verified);
        t->fatal = true;
        return TLS_FAILED;
    }
    char why[256];
    openssl_reason(why, sizeof why);
    fail(t, "%s%s", handshake ? "TLS handshake failed: " : "", why);
    return TLS_FAILED;
}

TlsStatus tls_handshake(Tls *t) {
    if (t->fatal) return TLS_FAILED;
    ERR_clear_error();
    errno = 0;
    int r = SSL_do_handshake(t->ssl);
    int sys = errno;
    TlsStatus status = r == 1 ? TLS_OK : outcome(t, r, sys, true);
    ERR_clear_error();
    return status;
}

TlsStatus tls_read(Tls *t, void *buf, usize cap, usize *got) {
    ASSERT(cap > 0);
    *got = 0;
    if (t->closed) return TLS_CLOSED;
    if (t->fatal) return TLS_FAILED;
    ERR_clear_error();
    errno = 0;
    size_t n = 0;
    int r = SSL_read_ex(t->ssl, buf, cap, &n);
    int sys = errno;
    TlsStatus status = TLS_OK;
    if (r == 1)
        *got = n;
    else
        status = outcome(t, r, sys, false);
    ERR_clear_error();
    return status;
}

TlsStatus tls_write(Tls *t, const void *buf, usize len, usize *sent) {
    ASSERT(len > 0);
    *sent = 0;
    if (t->fatal) {
        if (!t->error[0]) snprintf(t->error, sizeof t->error, "the connection is closed");
        return TLS_FAILED;
    }
    ERR_clear_error();
    errno = 0;
    size_t n = 0;
    int r = SSL_write_ex(t->ssl, buf, len, &n);
    int sys = errno;
    TlsStatus status = TLS_OK;
    if (r == 1) {
        *sent = n;
    } else {
        status = outcome(t, r, sys, false);
        // Nothing can be written to a stream the other side ended.
        if (status == TLS_CLOSED) {
            if (!t->error[0]) snprintf(t->error, sizeof t->error, "the connection is closed");
            status = TLS_FAILED;
        }
    }
    ERR_clear_error();
    return status;
}

usize tls_pending(Tls *t) {
    if (t->fatal) return 0;
    int n = SSL_pending(t->ssl);
    return n > 0 ? (usize)n : 0;
}

const char *tls_error(const Tls *t) {
    return t->error;
}

void tls_free(Tls *t) {
    if (!t) return;
    ERR_clear_error();
    // One close_notify, without waiting for the other side's: a descriptor that cannot take it
    // now gets none, which the other side sees as an end of stream.
    if (!t->fatal && SSL_is_init_finished(t->ssl)) SSL_shutdown(t->ssl);
    SSL_free(t->ssl);
    SSL_CTX_free(t->ctx);
    free(t);
    ERR_clear_error();
}

// --- Test certificates ----------------------------------------------------------

typedef struct CertSpec {
    const char *common_name;
    const char *alt_names; // subjectAltName, as OpenSSL's configuration writes it; NULL: none
    bool ca;
    long from_days, until_days; // validity, in days from now
    long serial;
} CertSpec;

static bool add_extension(X509 *cert, X509V3_CTX *v3, int nid, const char *value) {
    X509_EXTENSION *ext = X509V3_EXT_nconf_nid(NULL, v3, nid, value);
    if (!ext) return false;
    bool ok = X509_add_ext(cert, ext, -1) == 1;
    X509_EXTENSION_free(ext);
    return ok;
}

static bool set_time(X509 *cert, bool until, long days) {
    ASN1_TIME *time = X509_time_adj_ex(NULL, (int)days, 0, NULL);
    if (!time) return false;
    bool ok = until ? X509_set1_notAfter(cert, time) : X509_set1_notBefore(cert, time);
    ASN1_TIME_free(time);
    return ok;
}

// A certificate for key, signed by issuer_key under issuer's name; issuer NULL: by itself.
static X509 *make_cert(const CertSpec *spec, EVP_PKEY *key, X509 *issuer, EVP_PKEY *issuer_key) {
    X509 *cert = X509_new();
    X509_NAME *name = X509_NAME_new();
    ASN1_INTEGER *serial = ASN1_INTEGER_new();
    bool ok = cert && name && serial && X509_set_version(cert, X509_VERSION_3) &&
              ASN1_INTEGER_set(serial, spec->serial) && X509_set_serialNumber(cert, serial) &&
              set_time(cert, false, spec->from_days) && set_time(cert, true, spec->until_days) &&
              X509_set_pubkey(cert, key) &&
              X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                                         (const unsigned char *)spec->common_name, -1, -1, 0) &&
              X509_set_subject_name(cert, name) &&
              X509_set_issuer_name(cert, issuer ? X509_get_subject_name(issuer) : name);
    X509V3_CTX v3;
    memset(&v3, 0, sizeof v3);
    if (ok) X509V3_set_ctx(&v3, issuer ? issuer : cert, cert, NULL, NULL, 0);
    ok = ok && add_extension(cert, &v3, NID_subject_key_identifier, "hash");
    if (spec->ca) {
        ok = ok && add_extension(cert, &v3, NID_basic_constraints, "critical,CA:TRUE") &&
             add_extension(cert, &v3, NID_key_usage, "critical,keyCertSign,cRLSign");
    } else {
        ok = ok && add_extension(cert, &v3, NID_basic_constraints, "critical,CA:FALSE") &&
             add_extension(cert, &v3, NID_key_usage, "critical,digitalSignature") &&
             add_extension(cert, &v3, NID_ext_key_usage, "serverAuth");
    }
    if (issuer) ok = ok && add_extension(cert, &v3, NID_authority_key_identifier, "keyid:always");
    if (spec->alt_names) ok = ok && add_extension(cert, &v3, NID_subject_alt_name, spec->alt_names);
    ok = ok && X509_sign(cert, issuer ? issuer_key : key, EVP_sha256()) > 0;
    ASN1_INTEGER_free(serial);
    X509_NAME_free(name);
    if (!ok) {
        X509_free(cert);
        return NULL;
    }
    return cert;
}

static bool write_pem(const char *dir, const char *file, X509 *cert, EVP_PKEY *key) {
    char path[1024];
    if ((usize)snprintf(path, sizeof path, "%s/%s", dir, file) >= sizeof path) return false;
    BIO *out = BIO_new_file(path, "w");
    if (!out) return false;
    bool ok = cert ? PEM_write_bio_X509(out, cert) == 1
                   : PEM_write_bio_PrivateKey(out, key, NULL, NULL, 0, NULL, NULL) == 1;
    ok = BIO_flush(out) == 1 && ok;
    BIO_free(out);
    return ok;
}

bool tls_make_test_certs(const char *dir, char *error, usize error_cap) {
    put(error, error_cap, "%s", "");
    ERR_clear_error();
    enum { CA, SERVER, EXPIRED, OTHER_CA, STRANGER, COUNT };
    static const CertSpec k_specs[COUNT] = {
        [CA] = {"Wye Test CA", NULL, true, -1, 3650, 1},
        [SERVER] = {"localhost", "DNS:localhost,IP:127.0.0.1", false, -1, 365, 2},
        [EXPIRED] = {"localhost", "DNS:localhost,IP:127.0.0.1", false, -730, -365, 3},
        [OTHER_CA] = {"Wye Other Test CA", NULL, true, -1, 3650, 4},
        [STRANGER] = {"localhost", "DNS:localhost,IP:127.0.0.1", false, -1, 365, 5},
    };
    static const char *const k_cert_files[COUNT] = {"ca.pem", "server.pem", "expired.pem",
                                                    "other_ca.pem", "stranger.pem"};
    static const char *const k_key_files[COUNT] = {NULL, "server.key", "expired.key", NULL,
                                                   "stranger.key"};
    EVP_PKEY *keys[COUNT] = {0};
    X509 *certs[COUNT] = {0};
    bool ok = true;
    for (int i = 0; i < COUNT && ok; i++) {
        keys[i] = EVP_EC_gen("P-256");
        int signer = i == CA || i == OTHER_CA ? -1 : i == STRANGER ? OTHER_CA : CA;
        certs[i] = keys[i] ? make_cert(&k_specs[i], keys[i], signer < 0 ? NULL : certs[signer],
                                       signer < 0 ? NULL : keys[signer])
                           : NULL;
        ok = certs[i] != NULL;
        if (!ok) {
            char why[256];
            openssl_reason(why, sizeof why);
            put(error, error_cap, "cannot make the certificate %s: %s", k_cert_files[i], why);
        }
    }
    for (int i = 0; i < COUNT && ok; i++) {
        ok = write_pem(dir, k_cert_files[i], certs[i], NULL) &&
             (!k_key_files[i] || write_pem(dir, k_key_files[i], NULL, keys[i]));
        if (!ok) put(error, error_cap, "cannot write the certificates into %s", dir);
    }
    for (int i = 0; i < COUNT; i++) {
        X509_free(certs[i]);
        EVP_PKEY_free(keys[i]);
    }
    ERR_clear_error();
    return ok;
}
