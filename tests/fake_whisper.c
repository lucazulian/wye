// A scripted whisper-server for the tests and make smoke-voice. Started as Wye starts the
// real one,
//
//   fake_whisper -m MODEL --host 127.0.0.1 --port N [-l LANGUAGE]
//
// it serves GET /health, POST /inference (whisper-server's) and POST
// /v1/audio/transcriptions (OpenAI's) on that port until it is killed, or until the process
// that started it is gone. Each request must carry a WAV file of 16-bit mono 16 kHz PCM, as
// whisper-server wants; anything else is refused with a 400 that says why.
//
// MODEL is a text file of directives, one per line:
//   reply TEXT    the next transcript; one per request, the last one repeats ("hello world")
//   log PATH      a line per request is appended there: route, fields, the audio's length
//   load-ms N     /health says 503 for that long after the start
//   key KEY       /v1/audio/transcriptions wants "Authorization: Bearer KEY"
//   status N      every transcription is answered with that status and an error
#include "base/base.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MAX_REPLIES 64
#define MAX_REQUEST (8u << 20)

static char *g_replies[MAX_REPLIES];
static int g_reply_count, g_next_reply;
static char g_log[1024], g_key[256];
static int g_load_ms, g_status;
static struct timespec g_started;

static long elapsed_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (now.tv_sec - g_started.tv_sec) * 1000 + (now.tv_nsec - g_started.tv_nsec) / 1000000;
}

static void load_model(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[2048];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "reply ", 6) && g_reply_count < MAX_REPLIES)
            g_replies[g_reply_count++] = strdup(line + 6);
        else if (!strncmp(line, "log ", 4))
            snprintf(g_log, sizeof g_log, "%s", line + 4);
        else if (!strncmp(line, "load-ms ", 8))
            g_load_ms = atoi(line + 8);
        else if (!strncmp(line, "key ", 4))
            snprintf(g_key, sizeof g_key, "%s", line + 4);
        else if (!strncmp(line, "status ", 7))
            g_status = atoi(line + 7);
    }
    fclose(f);
}

static bool send_all(int fd, const char *p, size_t len) {
    while (len) {
        ssize_t n = send(fd, p, len, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        p += n;
        len -= (size_t)n;
    }
    return true;
}

static void respond(int fd, int status, const char *body) {
    char head[256];
    int n = snprintf(head, sizeof head,
                     "HTTP/1.1 %d X\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n"
                     "Connection: close\r\n\r\n",
                     status, strlen(body));
    if (send_all(fd, head, (size_t)n)) send_all(fd, body, strlen(body));
}

// A JSON string of s, into out.
static void json_quote(const char *s, size_t len, char *out, size_t cap) {
    size_t o = 0;
    out[o++] = '"';
    for (size_t i = 0; i < len && o + 8 < cap; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') {
            out[o++] = '\\';
            out[o++] = (char)c;
        } else if (c < 0x20) {
            o += (size_t)snprintf(out + o, cap - o, "\\u%04x", c);
        } else {
            out[o++] = (char)c;
        }
    }
    out[o++] = '"';
    out[o] = 0;
}

static const char *find_mem(const char *hay, size_t hay_len, const char *needle, size_t n) {
    if (n == 0 || hay_len < n) return NULL;
    for (size_t i = 0; i + n <= hay_len; i++)
        if (hay[i] == needle[0] && !memcmp(hay + i, needle, n)) return hay + i;
    return NULL;
}

// A header's value, without regard to the case of its name.
static bool header(const char *head, const char *name, char *out, size_t cap) {
    size_t n = strlen(name);
    for (const char *p = strstr(head, "\r\n"); p && p[2]; p = strstr(p + 2, "\r\n")) {
        const char *line = p + 2;
        if (!strncasecmp(line, name, n) && line[n] == ':') {
            const char *v = line + n + 1;
            while (*v == ' ') v++;
            size_t len = strcspn(v, "\r\n");
            snprintf(out, cap, "%.*s", (int)MIN(len, cap - 1), v);
            return true;
        }
    }
    return false;
}

typedef struct Part {
    char name[64];
    const char *data;
    size_t len;
} Part;

static int parse_parts(const char *body, size_t len, const char *boundary, Part *parts, int cap) {
    char delim[200];
    int dn = snprintf(delim, sizeof delim, "--%s", boundary);
    int count = 0;
    const char *p = find_mem(body, len, delim, (size_t)dn);
    while (p && count < cap) {
        const char *start = p + dn;
        if ((size_t)(start - body) + 2 > len || !memcmp(start, "--", 2)) break;
        const char *head_end = find_mem(start, len - (size_t)(start - body), "\r\n\r\n", 4);
        if (!head_end) break;
        const char *data = head_end + 4;
        const char *next = find_mem(data, len - (size_t)(data - body), delim, (size_t)dn);
        if (!next || next - data < 2) break;
        Part *part = &parts[count++];
        part->data = data;
        part->len = (size_t)(next - data) - 2; // the CRLF before the delimiter
        part->name[0] = 0;
        const char *nm = find_mem(start, (size_t)(head_end - start), "name=\"", 6);
        if (nm) {
            nm += 6;
            size_t k = 0;
            while (nm < head_end && *nm != '"' && k + 1 < sizeof part->name)
                part->name[k++] = *nm++;
            part->name[k] = 0;
        }
        p = next;
    }
    return count;
}

static const Part *part_named(const Part *parts, int n, const char *name) {
    for (int i = 0; i < n; i++)
        if (!strcmp(parts[i].name, name)) return &parts[i];
    return NULL;
}

static unsigned get16(const unsigned char *p) {
    return (unsigned)p[0] | (unsigned)p[1] << 8;
}

static unsigned get32(const unsigned char *p) {
    return get16(p) | get16(p + 2) << 16;
}

// "" when the audio is what whisper-server wants, else why not.
static const char *check_wav(const Part *file, unsigned *samples) {
    const unsigned char *w = (const unsigned char *)file->data;
    if (file->len < 44 || memcmp(w, "RIFF", 4) || memcmp(w + 8, "WAVEfmt ", 8))
        return "not a WAV file";
    if (get16(w + 20) != 1 || get16(w + 22) != 1 || get32(w + 24) != 16000 || get16(w + 34) != 16)
        return "not 16-bit mono 16 kHz PCM";
    if (memcmp(w + 36, "data", 4) || get32(w + 40) != file->len - 44)
        return "the data chunk is not the rest of the file";
    *samples = get32(w + 40) / 2;
    return "";
}

static void log_request(const char *route, const Part *parts, int n, const char *auth,
                        unsigned samples) {
    if (!g_log[0]) return;
    FILE *f = fopen(g_log, "a");
    if (!f) return;
    fprintf(f, "%s", route);
    for (int i = 0; i < n; i++)
        if (strcmp(parts[i].name, "file") != 0)
            fprintf(f, " %s=%.*s", parts[i].name, (int)MIN(parts[i].len, 200), parts[i].data);
    fprintf(f, " auth=%s samples=%u\n", auth[0] ? "yes" : "no", samples);
    fclose(f);
}

static void handle(int fd) {
    static char buf[MAX_REQUEST];
    size_t got = 0;
    const char *end = NULL;
    while (!end && got < sizeof buf - 1) {
        ssize_t n = recv(fd, buf + got, sizeof buf - 1 - got, 0);
        if (n <= 0) return;
        got += (size_t)n;
        buf[got] = 0;
        end = strstr(buf, "\r\n\r\n");
    }
    if (!end) return;
    size_t head_len = (size_t)(end - buf) + 4;
    buf[head_len - 2] = 0; // the head as a string, for header(); the body starts after it
    char value[512];
    size_t body_len =
        header(buf, "Content-Length", value, sizeof value) ? strtoul(value, 0, 10) : 0;
    if (body_len > sizeof buf - head_len - 1) {
        respond(fd, 413, "{\"error\":\"too large\"}");
        return;
    }
    while (got < head_len + body_len) {
        ssize_t n = recv(fd, buf + got, head_len + body_len - got, 0);
        if (n <= 0) return;
        got += (size_t)n;
    }
    const char *body = buf + head_len;
    if (!strncmp(buf, "GET /health ", 12)) {
        if (elapsed_ms() < g_load_ms)
            respond(fd, 503, "{\"status\":\"loading model\"}");
        else
            respond(fd, 200, "{\"status\":\"ok\"}");
        return;
    }
    bool inference = !strncmp(buf, "POST /inference ", 16);
    bool openai = !strncmp(buf, "POST /v1/audio/transcriptions ", 30);
    if (!inference && !openai) {
        respond(fd, 404, "{\"error\":\"no such page\"}");
        return;
    }
    char type[512] = "", auth[512] = "";
    header(buf, "Content-Type", type, sizeof type);
    header(buf, "Authorization", auth, sizeof auth);
    const char *b = strstr(type, "boundary=");
    if (strncmp(type, "multipart/form-data", 19) != 0 || !b) {
        respond(fd, 400, "{\"error\":\"not multipart/form-data\"}");
        return;
    }
    Part parts[16];
    int n = parse_parts(body, body_len, b + 9, parts, 16);
    const Part *file = part_named(parts, n, "file");
    unsigned samples = 0;
    const char *bad = file ? check_wav(file, &samples) : "no file";
    log_request(inference ? "inference" : "transcriptions", parts, n, auth, samples);
    char error[300];
    if (bad[0]) {
        snprintf(error, sizeof error, "{\"error\":\"%s\"}", bad);
        respond(fd, 400, error);
        return;
    }
    if (openai) {
        if (!part_named(parts, n, "model")) {
            respond(fd, 400, "{\"error\":{\"message\":\"model is required\"}}");
            return;
        }
        char want[300];
        snprintf(want, sizeof want, "Bearer %s", g_key);
        if (g_key[0] && strcmp(auth, want) != 0) {
            respond(fd, 401, "{\"error\":{\"message\":\"Incorrect API key provided\"}}");
            return;
        }
    }
    if (g_status) {
        respond(fd, g_status, "{\"error\":\"scripted failure\"}");
        return;
    }
    const char *reply =
        g_reply_count ? g_replies[MIN(g_next_reply, g_reply_count - 1)] : "hello world";
    g_next_reply++;
    char quoted[4200], out[4300];
    json_quote(reply, strlen(reply), quoted, sizeof quoted);
    snprintf(out, sizeof out, "{\"text\":%s}", quoted);
    respond(fd, 200, out);
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    clock_gettime(CLOCK_MONOTONIC, &g_started);
    int port = 0;
    for (int i = 1; i + 1 < argc; i++) {
        if (!strcmp(argv[i], "-m")) load_model(argv[i + 1]);
        if (!strcmp(argv[i], "--port")) port = atoi(argv[i + 1]);
    }
    int s = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in addr = {.sin_family = AF_INET,
                               .sin_port = htons((unsigned short)port),
                               .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (s < 0 || bind(s, (struct sockaddr *)&addr, sizeof addr) != 0 || listen(s, 16) != 0) {
        fprintf(stderr, "fake_whisper: cannot listen on port %d\n", port);
        return 1;
    }
    fprintf(stderr, "fake_whisper: listening on 127.0.0.1:%d\n", port);
    pid_t parent = getppid();
    for (;;) {
        struct pollfd p = {.fd = s, .events = POLLIN};
        int r = poll(&p, 1, 500);
        if (getppid() != parent) return 0; // whoever started it is gone
        if (r <= 0) continue;
        int fd = accept(s, NULL, NULL);
        if (fd < 0) continue;
        handle(fd);
        close(fd);
    }
}
