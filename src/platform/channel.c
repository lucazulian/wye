#include "platform/channel.h"

#include "platform/os.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

// Stop reading when the main thread falls this far behind.
#define INBOX_MAX MB(64)

struct Channel {
    int rfd, wfd;
    int wake_r, wake_w; // a pipe that interrupts poll()
    pthread_t thread;
    pthread_mutex_t mutex;
    ByteBuf in, out; // guarded by mutex
    usize out_pos, limit;
    bool ended, stop;  // guarded by mutex
    bool write_failed; // guarded by mutex: the peer takes no more, what is sent is dropped
    void (*wake)(void *user);
    void *user;
};

static void set_flags(int fd) {
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
}

static void poke(Channel *ch) {
    char c = 0;
    while (write(ch->wake_w, &c, 1) < 0 && errno == EINTR) {
    }
}

static bool would_block(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

static void *channel_thread(void *arg) {
    Channel *ch = arg;
    static _Thread_local char buf[65536];
    bool open = true, writable = true;
    while (open) {
        pthread_mutex_lock(&ch->mutex);
        bool stop = ch->stop;
        bool want_write = writable && ch->out_pos < ch->out.len;
        bool want_read = ch->in.len < ch->limit;
        pthread_mutex_unlock(&ch->mutex);
        if (stop) break;

        struct pollfd p[3] = {{ch->wake_r, POLLIN, 0},
                              {want_read ? ch->rfd : -1, POLLIN, 0},
                              {want_write ? ch->wfd : -1, POLLOUT, 0}};
        // The timeout picks reading up again after a full inbox was drained.
        if (poll(p, 3, want_read ? -1 : 20) < 0 && errno != EINTR) break;
        if (p[0].revents) {
            while (read(ch->wake_r, buf, sizeof buf) > 0) {
            }
        }
        if (p[2].revents) {
            pthread_mutex_lock(&ch->mutex);
            ssize_t n = write(ch->wfd, ch->out.items + ch->out_pos, ch->out.len - ch->out_pos);
            if (n > 0)
                ch->out_pos += (usize)n;
            else if (n < 0 && !would_block())
                writable = false; // what it already sent us is still worth reading
            ch->write_failed = !writable;
            if (!writable || ch->out_pos == ch->out.len) {
                array_clear(&ch->out);
                ch->out_pos = 0;
            }
            pthread_mutex_unlock(&ch->mutex);
        }
        if (p[1].revents) {
            ssize_t n = read(ch->rfd, buf, sizeof buf);
            if (n > 0) {
                pthread_mutex_lock(&ch->mutex);
                array_append(&ch->in, buf, (usize)n);
                pthread_mutex_unlock(&ch->mutex);
            } else if (n == 0 || !would_block()) {
                open = false;
            }
            if ((n > 0 || !open) && ch->wake) ch->wake(ch->user);
        }
    }
    pthread_mutex_lock(&ch->mutex);
    ch->ended = true;
    pthread_mutex_unlock(&ch->mutex);
    if (ch->wake) ch->wake(ch->user);
    return NULL;
}

Channel *channel_open(int read_fd, int write_fd, void (*wake)(void *user), void *user) {
    signal(SIGPIPE, SIG_IGN); // a peer that went away is an error code, not a signal
    int pipefd[2];
    if (pipe(pipefd) != 0) return NULL;
    Channel *ch = calloc(1, sizeof *ch);
    ASSERT(ch);
    ch->limit = INBOX_MAX;
    ch->rfd = read_fd;
    ch->wfd = write_fd;
    ch->wake_r = pipefd[0];
    ch->wake_w = pipefd[1];
    ch->wake = wake;
    ch->user = user;
    set_flags(ch->rfd);
    set_flags(ch->wfd);
    set_flags(ch->wake_r);
    set_flags(ch->wake_w);
    pthread_mutex_init(&ch->mutex, NULL);
    ASSERT(pthread_create(&ch->thread, NULL, channel_thread, ch) == 0);
    return ch;
}

void channel_set_limit(Channel *ch, usize bytes) {
    pthread_mutex_lock(&ch->mutex);
    ch->limit = bytes;
    pthread_mutex_unlock(&ch->mutex);
}

void channel_send(Channel *ch, const void *data, usize len) {
    if (!len) return;
    pthread_mutex_lock(&ch->mutex);
    bool idle = ch->out_pos == ch->out.len;
    if (!ch->ended && !ch->write_failed) array_append(&ch->out, (const u8 *)data, len);
    pthread_mutex_unlock(&ch->mutex);
    if (idle) poke(ch);
}

bool channel_receive(Channel *ch, ByteBuf *out) {
    pthread_mutex_lock(&ch->mutex);
    bool more = !ch->ended || ch->in.len > 0;
    array_append(out, ch->in.items, ch->in.len);
    array_clear(&ch->in);
    pthread_mutex_unlock(&ch->mutex);
    return more;
}

void channel_close(Channel *ch, u32 timeout_ms) {
    if (!ch) return;
    u64 deadline = os_now_ns() + (u64)timeout_ms * 1000000ull;
    for (;;) {
        pthread_mutex_lock(&ch->mutex);
        bool flushed = ch->ended || ch->out_pos == ch->out.len;
        pthread_mutex_unlock(&ch->mutex);
        if (flushed || os_now_ns() >= deadline) break;
        os_sleep_ms(2);
    }
    pthread_mutex_lock(&ch->mutex);
    ch->stop = true;
    pthread_mutex_unlock(&ch->mutex);
    poke(ch);
    pthread_join(ch->thread, NULL);
    close(ch->rfd);
    if (ch->wfd != ch->rfd) close(ch->wfd);
    close(ch->wake_r);
    close(ch->wake_w);
    array_free(&ch->in);
    array_free(&ch->out);
    pthread_mutex_destroy(&ch->mutex);
    free(ch);
}
