#include "platform/socket.h"

#include <errno.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static void prepare(int fd) {
    int one = 1;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one); // operations are small and urgent
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
}

int socket_listen(const char *host, u16 port, u16 *bound) {
    signal(SIGPIPE, SIG_IGN);
    struct addrinfo hints = {.ai_family = AF_UNSPEC,
                             .ai_socktype = SOCK_STREAM,
                             .ai_flags = AI_PASSIVE | AI_NUMERICSERV},
                    *list = NULL;
    char service[8];
    snprintf(service, sizeof service, "%u", (unsigned)port);
    if (getaddrinfo(host, service, &hints, &list) != 0) {
        errno = EADDRNOTAVAIL;
        return -1;
    }
    int fd = -1, err = EADDRNOTAVAIL;
    // IPv4 first: "every interface" then means what people expect of it.
    for (int family = AF_INET; fd < 0 && family; family = family == AF_INET ? AF_INET6 : 0) {
        for (struct addrinfo *a = list; a && fd < 0; a = a->ai_next) {
            if (a->ai_family != family) continue;
            fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (fd < 0) continue;
            int one = 1;
            setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
            if (bind(fd, a->ai_addr, a->ai_addrlen) != 0 || listen(fd, 64) != 0) {
                err = errno;
                close(fd);
                fd = -1;
            }
        }
    }
    freeaddrinfo(list);
    if (fd < 0) {
        errno = err;
        return -1;
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    if (bound) {
        struct sockaddr_storage addr;
        socklen_t len = sizeof addr;
        *bound = port;
        if (getsockname(fd, (struct sockaddr *)&addr, &len) == 0) {
            if (addr.ss_family == AF_INET)
                *bound = ntohs(((struct sockaddr_in *)&addr)->sin_port);
            else if (addr.ss_family == AF_INET6)
                *bound = ntohs(((struct sockaddr_in6 *)&addr)->sin6_port);
        }
    }
    return fd;
}

int socket_accept(int listen_fd) {
    int fd = accept(listen_fd, NULL, NULL);
    if (fd >= 0) prepare(fd);
    return fd;
}

struct SocketConnect {
    char host[256];
    u16 port;
    u32 timeout_ms;
    void (*wake)(void *user);
    void *user;
    pthread_mutex_t mutex;
    int state, fd;  // guarded by mutex; state as socket_connect_poll returns it
    bool abandoned; // guarded by mutex: the thread frees the handle
};

static int connect_one(SocketConnect *c, const struct addrinfo *a) {
    int fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (fd < 0) return -1;
    prepare(fd);
    if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) return fd;
    if (errno != EINPROGRESS && errno != EINTR) {
        close(fd);
        return -1;
    }
    // In slices, so that giving up does not leave a thread waiting for long.
    for (u32 waited = 0; waited < c->timeout_ms; waited += 50) {
        pthread_mutex_lock(&c->mutex);
        bool abandoned = c->abandoned;
        pthread_mutex_unlock(&c->mutex);
        if (abandoned) break;
        struct pollfd p = {fd, POLLOUT, 0};
        int n = poll(&p, 1, 50);
        if (n < 0 && errno != EINTR) break;
        if (n <= 0) continue;
        int err = 0;
        socklen_t len = sizeof err;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0) return fd;
        break;
    }
    close(fd);
    return -1;
}

static void *connect_thread(void *arg) {
    SocketConnect *c = arg;
    struct addrinfo hints = {.ai_family = AF_UNSPEC,
                             .ai_socktype = SOCK_STREAM,
                             .ai_flags = AI_NUMERICSERV},
                    *list = NULL;
    char service[8];
    snprintf(service, sizeof service, "%u", (unsigned)c->port);
    int fd = -1;
    if (getaddrinfo(c->host, service, &hints, &list) == 0) {
        for (struct addrinfo *a = list; a && fd < 0; a = a->ai_next) fd = connect_one(c, a);
        freeaddrinfo(list);
    }
    pthread_mutex_lock(&c->mutex);
    bool abandoned = c->abandoned;
    c->fd = fd;
    c->state = fd >= 0 ? 1 : -1;
    void (*wake)(void *) = c->wake;
    void *user = c->user;
    pthread_mutex_unlock(&c->mutex);
    if (abandoned) {
        if (fd >= 0) close(fd);
        pthread_mutex_destroy(&c->mutex);
        free(c);
    } else if (wake) {
        wake(user);
    }
    return NULL;
}

SocketConnect *socket_connect(const char *host, u16 port, u32 timeout_ms, void (*wake)(void *user),
                              void *user) {
    signal(SIGPIPE, SIG_IGN);
    if (strlen(host) >= sizeof(((SocketConnect *)0)->host)) return NULL;
    SocketConnect *c = calloc(1, sizeof *c);
    ASSERT(c);
    snprintf(c->host, sizeof c->host, "%s", host);
    c->port = port;
    c->timeout_ms = timeout_ms;
    c->wake = wake;
    c->user = user;
    c->fd = -1;
    pthread_mutex_init(&c->mutex, NULL);
    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&thread, &attr, connect_thread, c);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        pthread_mutex_destroy(&c->mutex);
        free(c);
        return NULL;
    }
    return c;
}

int socket_connect_poll(SocketConnect *c, int *fd) {
    pthread_mutex_lock(&c->mutex);
    int state = c->state;
    *fd = c->fd;
    pthread_mutex_unlock(&c->mutex);
    if (state == 0) return 0;
    // The thread touches nothing after it has set the state and woken us.
    pthread_mutex_destroy(&c->mutex);
    free(c);
    return state;
}

void socket_connect_cancel(SocketConnect *c) {
    if (!c) return;
    pthread_mutex_lock(&c->mutex);
    int state = c->state, fd = c->fd;
    c->abandoned = true;
    c->wake = NULL;
    pthread_mutex_unlock(&c->mutex);
    if (state == 0) return; // the thread frees it
    if (fd >= 0) close(fd);
    pthread_mutex_destroy(&c->mutex);
    free(c);
}

bool socket_parse_address(const char *text, char *host, usize host_cap, u16 *port) {
    const char *colon = strrchr(text, ':'), *start = text, *end = colon;
    if (!colon || colon == text) return false;
    if (text[0] == '[') {
        if (colon[-1] != ']') return false;
        start = text + 1;
        end = colon - 1;
    }
    usize len = (usize)(end - start);
    if (len == 0 || len >= host_cap) return false;
    u32 value = 0;
    const char *p = colon + 1;
    if (!*p) return false;
    for (; *p; p++) {
        if (*p < '0' || *p > '9') return false;
        value = value * 10 + (u32)(*p - '0');
        if (value > 65535) return false;
    }
    if (!value) return false;
    memcpy(host, start, len);
    host[len] = 0;
    *port = (u16)value;
    return true;
}

void socket_local_address(char *out, usize cap) {
    snprintf(out, cap, "127.0.0.1");
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) return;
    for (struct ifaddrs *a = list; a; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
        if (!(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK)) continue;
        char text[INET_ADDRSTRLEN];
        if (!inet_ntop(AF_INET, &((struct sockaddr_in *)a->ifa_addr)->sin_addr, text, sizeof text))
            continue;
        snprintf(out, cap, "%s", text);
        break;
    }
    freeifaddrs(list);
}

bool socket_pair(int fds[2]) {
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) return false;
    for (int i = 0; i < 2; i++) fcntl(fds[i], F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    int one = 1;
    for (int i = 0; i < 2; i++) setsockopt(fds[i], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    return true;
}

int socket_listen_unix(const char *path) {
    signal(SIGPIPE, SIG_IGN);
    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof addr.sun_path) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(addr.sun_path, path, strlen(path));
    // Someone answers there: it is not ours to take.
    int probe = socket_connect_unix(path);
    if (probe >= 0) {
        close(probe);
        errno = EADDRINUSE;
        return -1;
    }
    unlink(path);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    mode_t old = umask(0077);
    int ok = bind(fd, (struct sockaddr *)&addr, sizeof addr);
    umask(old);
    if (ok != 0 || chmod(path, 0600) != 0 || listen(fd, 16) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    return fd;
}

int socket_connect_unix(const char *path) {
    signal(SIGPIPE, SIG_IGN);
    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof addr.sun_path) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(addr.sun_path, path, strlen(path));
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    int one = 1;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#else
    UNUSED(one);
#endif
    return fd;
}
