#include "test.h"

#include "base/rng.h"
#include "collab/share.h"
#include "platform/os.h"

#include <stdlib.h>
#include <unistd.h>

static void random_edit(Rng *rng, Buffer *b) {
    static const char *words[] = {"a", "hello ", "\n", "日本", "🙂", "xyz"};
    u32 len = buf_len(b), start = len ? rng_below(rng, len + 1) : 0;
    u32 kind = rng_below(rng, 10);
    if (kind == 0)
        buf_undo(b);
    else if (kind == 1)
        buf_redo(b);
    else
        buf_edit(b, start, MIN(len, start + rng_below(rng, 5)),
                 str_from_cstr(words[rng_below(rng, ARRAY_LEN(words))]));
}

static bool connected(Share *host, Share *guest) {
    for (int i = 0; i < 2000; i++) {
        share_poll(host);
        if (share_poll(guest) == SHARE_CONNECTED) return true;
        os_sleep_ms(1);
    }
    return false;
}

// Both ends edit at once; what is in flight crosses.
TEST(share_converges_over_a_socket) {
    char path[128];
    snprintf(path, sizeof path, "/tmp/wye-share-%d", (int)getpid());
    Buffer *a = buf_new(1, S("shared text\nof a document\n"));
    buf_edit(a, 0, 6, S("SHARED")); // history from before anyone joined
    Share *host = share_host(path, a, S("notes.c"), NULL, NULL);
    CHECK(host != NULL);
    if (!host) return;
    CHECK(share_host(path, a, S("x"), NULL, NULL) == NULL); // taken
    Rng rng = rng_seed(11);
    // The second round joins after the first guest has left.
    for (int round = 0; round < 2; round++) {
        Share *guest = share_join(path, NULL, NULL);
        CHECK(guest && connected(host, guest));
        CHECK_STR(share_name(guest), S("notes.c"));
        Buffer *b = share_buffer(guest);
        CHECK(b && rope_eq(buf_text(a), buf_text(b)));
        for (int i = 0; i < 600; i++) {
            random_edit(&rng, rng_below(&rng, 2) ? a : b);
            if (rng_below(&rng, 4) == 0) share_poll(host);
            if (rng_below(&rng, 4) == 0) share_poll(guest);
        }
        for (int i = 0; i < 2000 && !version_eq(buf_version(a), buf_version(b)); i++) {
            share_poll(host);
            share_poll(guest);
            os_sleep_ms(1);
        }
        CHECK(version_eq(buf_version(a), buf_version(b)));
        CHECK(rope_eq(buf_text(a), buf_text(b)));
        buf_check(b);
        share_free(guest);
        buf_free(b);
        for (int i = 0; i < 2000 && share_poll(host) != SHARE_WAITING; i++) os_sleep_ms(1);
        CHECK_EQ(share_poll(host), SHARE_WAITING);
    }
    share_free(host);
    CHECK(!os_file_info(path).exists);
    buf_check(a);
    buf_free(a);
}
