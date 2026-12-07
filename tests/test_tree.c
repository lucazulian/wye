#include "test.h"

#include "base/array.h"
#include "base/rng.h"
#include "text/tree.h"

#include <pthread.h>

// Items are u64 values; the summary counts them and sums them.
typedef struct NumSummary {
    u64 count;
    u64 sum;
} NumSummary;

static void num_summarize(const void *item, void *out) {
    NumSummary s = {1, *(const u64 *)item};
    memcpy(out, &s, sizeof s);
}
static void num_add(void *acc, const void *s) {
    ((NumSummary *)acc)->count += ((const NumSummary *)s)->count;
    ((NumSummary *)acc)->sum += ((const NumSummary *)s)->sum;
}
static const TreeOps k_num_ops = {sizeof(u64), sizeof(NumSummary), num_summarize, num_add};

typedef struct CountSeek {
    u64 target, pos;
} CountSeek;

static bool seek_count(void *ctx, const void *summary, const void *item) {
    UNUSED(item);
    CountSeek *s = ctx;
    u64 n = ((const NumSummary *)summary)->count;
    if (s->pos + n > s->target) return false;
    s->pos += n;
    return true;
}

typedef Array(u64) Nums;

static void check_equals(const Tree *t, const Nums *model) {
    tree_check(t);
    const NumSummary *s = tree_summary(t);
    CHECK_EQ(s->count, model->len);
    TreeCursor c;
    cursor_init(&c, t);
    usize i = 0;
    u64 sum = 0;
    for (const u64 *v; (v = cursor_item(&c)) != NULL; cursor_next(&c), i++) {
        if (i < model->len) CHECK(*v == model->items[i]);
        CHECK_EQ(((const NumSummary *)cursor_start(&c))->sum, sum);
        sum += *v;
    }
    CHECK_EQ(i, model->len);
}

TEST(tree_push_and_iterate) {
    Tree t = tree_new(&k_num_ops);
    Nums model = {0};
    CHECK(tree_is_empty(&t));
    CHECK(tree_first(&t) == NULL && tree_last(&t) == NULL);
    for (u64 i = 0; i < 5000; i++) {
        u64 v = i * 7 + 1;
        tree_push(&t, &v);
        array_push(&model, v);
    }
    check_equals(&t, &model);
    CHECK_EQ(*(const u64 *)tree_first(&t), 1);
    CHECK_EQ(*(const u64 *)tree_last(&t), 4999 * 7 + 1);
    CHECK(tree_height(&t) >= 3 && tree_height(&t) <= 5);
    u64 last = 99;
    tree_set_last(&t, &last);
    model.items[model.len - 1] = 99;
    check_equals(&t, &model);
    tree_free(&t);
    array_free(&model);
}

// Random splits, concatenations and pops against a flat array.
TEST(tree_split_concat_matches_model) {
    Rng rng = rng_seed(11);
    for (int round = 0; round < 30; round++) {
        Tree t = tree_new(&k_num_ops);
        Nums model = {0};
        u32 n = rng_below(&rng, 3000);
        for (u32 i = 0; i < n; i++) {
            u64 v = rng_next(&rng) >> 40;
            tree_push(&t, &v);
            array_push(&model, v);
        }
        for (int step = 0; step < 60; step++) {
            u32 at = rng_below(&rng, (u32)model.len + 1);
            CountSeek seek = {at, 0};
            Tree l, r;
            tree_split(&t, seek_count, &seek, &l, &r);
            CHECK_EQ(seek.pos, at);
            CHECK_EQ(((const NumSummary *)tree_summary(&l))->count, at);
            CHECK_EQ(((const NumSummary *)tree_summary(&r))->count, model.len - at);
            tree_check(&l);
            tree_check(&r);
            switch (rng_below(&rng, 3)) {
            case 0: { // insert a few items at the split point
                u32 k = 1 + rng_below(&rng, 40);
                for (u32 i = 0; i < k; i++) {
                    u64 v = rng_next(&rng) >> 40;
                    tree_push(&l, &v);
                    array_push(&model, 0);
                    memmove(model.items + at + i + 1, model.items + at + i,
                            (model.len - at - i - 1) * sizeof(u64));
                    model.items[at + i] = v;
                }
                break;
            }
            case 1: // remove the item at the split point
                if (!tree_is_empty(&r)) {
                    u64 v;
                    tree_pop_first(&r, &v);
                    CHECK(v == model.items[at]);
                    array_remove(&model, at);
                }
                break;
            default:
                break; // just rejoin
            }
            tree_append(&l, r);
            t = l;
        }
        check_equals(&t, &model);
        tree_free(&t);
        array_free(&model);
    }
}

TEST(tree_clone_is_a_snapshot) {
    Tree t = tree_new(&k_num_ops);
    Nums model = {0};
    for (u64 i = 0; i < 1000; i++) {
        tree_push(&t, &i);
        array_push(&model, i);
    }
    Tree snap = tree_clone(&t);
    // Mutate the original heavily; the snapshot must not change.
    for (u64 i = 0; i < 1000; i++) {
        u64 v = i + 5000;
        tree_push(&t, &v);
    }
    u64 last = 1;
    tree_set_last(&t, &last);
    CountSeek seek = {500, 0};
    Tree l, r;
    tree_split(&t, seek_count, &seek, &l, &r);
    tree_free(&l);
    check_equals(&snap, &model);
    CHECK_EQ(((const NumSummary *)tree_summary(&r))->count, 1500);
    tree_free(&r);
    check_equals(&snap, &model);
    tree_free(&snap);
    array_free(&model);
}

typedef struct ReaderArg {
    Tree snap;
    u64 expected_sum;
    bool ok;
} ReaderArg;

static void *reader_main(void *arg_) {
    ReaderArg *arg = arg_;
    arg->ok = true;
    for (int pass = 0; pass < 20; pass++) {
        TreeCursor c;
        cursor_init(&c, &arg->snap);
        u64 sum = 0;
        for (const u64 *v; (v = cursor_item(&c)) != NULL; cursor_next(&c)) sum += *v;
        if (sum != arg->expected_sum) arg->ok = false;
    }
    tree_free(&arg->snap);
    return NULL;
}

// A snapshot is read on other threads while the original keeps changing.
// Run under TSan this checks the reference counting discipline.
TEST(tree_snapshot_read_from_threads) {
    Tree t = tree_new(&k_num_ops);
    u64 sum = 0;
    for (u64 i = 0; i < 3000; i++) {
        tree_push(&t, &i);
        sum += i;
    }
    enum { THREADS = 4 };
    pthread_t threads[THREADS];
    ReaderArg args[THREADS];
    for (int i = 0; i < THREADS; i++) {
        args[i] = (ReaderArg){tree_clone(&t), sum, false};
        pthread_create(&threads[i], NULL, reader_main, &args[i]);
        for (u64 k = 0; k < 500; k++) { // keep mutating between spawns
            u64 v = 100000 + k;
            tree_push(&t, &v);
            sum += v;
        }
    }
    for (int i = 0; i < THREADS; i++) {
        pthread_join(threads[i], NULL);
        CHECK(args[i].ok);
    }
    CHECK_EQ(((const NumSummary *)tree_summary(&t))->sum, sum);
    tree_free(&t);
}
