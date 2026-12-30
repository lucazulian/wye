// The files Wye keeps for itself: how much they take, the warning when that is over
// "storage.limit_mb", and Clean Up Files…, which removes the kinds a person chooses. What may
// be removed is workspace/storage.h's to say; the About panel shows the total.
#include "app/app.h"

#include "workspace/disk_usage.h"
#include "workspace/storage.h"

#include <stdio.h>
#include <stdlib.h>

#define CLEAN_UP_PLACE "Wye > Clean Up Files\xe2\x80\xa6"

// A measure of the files, after a removal when `kinds` is not 0.
typedef struct CleanupJob {
    App *app;
    bool ask; // the list of what can be removed opens when it is done
    u32 kinds;
    StorageCleaned cleaned;
    u64 bytes[STORAGE_KINDS];
} CleanupJob;

static const struct {
    const char *label, *sub;
} k_kinds[STORAGE_KINDS] = {
    [STORAGE_RECENT] = {"Recent projects", "The list of File > Open Recent"},
    [STORAGE_LOGS] = {"Logs and reports", "Logs of language servers, reports of hangs and crashes"},
    [STORAGE_HISTORY] = {"Local history", "Earlier versions of files and kept undo, of every "
                                          "project: they cannot be brought back"},
    [STORAGE_DOWNLOADS] = {"Downloads", "Language servers, agents and models not in use: "
                                        "downloaded again when needed"},
};

static u64 total(const u64 bytes[STORAGE_KINDS]) {
    u64 sum = 0;
    for (u32 i = 0; i < STORAGE_KINDS; i++) sum += bytes[i];
    return sum;
}

// "50 MB": the limit as a size.
static void limit_text(const App *app, char *out, usize cap) {
    disk_size_text((u64)((f64)app->settings.storage.limit_mb * (f64)MB(1)), out, cap);
}

bool cleanup_usage_text(const App *app, char *out, usize cap) {
    if (!app->wye->storage.measured) {
        snprintf(out, cap, "measuring\xe2\x80\xa6");
        return false;
    }
    char size[16], limit[16];
    u64 bytes = total(app->wye->storage.bytes);
    disk_size_text(bytes, size, sizeof size);
    limit_text(app, limit, sizeof limit);
    bool over = storage_over(bytes, app->settings.storage.limit_mb);
    if (over)
        snprintf(out, cap, "%s, over the limit of %s", size, limit);
    else
        snprintf(out, cap, "%s", size);
    return over;
}

static void start(App *app, bool ask, u32 kinds);

static void kind_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    start(app, false, item->ref);
}

static void add_row(App *app, const char *label, const char *sub, u64 bytes, u32 kinds) {
    PickItem row = {.ref = kinds};
    snprintf(row.label, sizeof row.label, "%s", label);
    snprintf(row.sub, sizeof row.sub, "%s", sub);
    disk_size_text(bytes, row.detail, sizeof row.detail);
    array_push(&app->win->picker.all, row);
}

static void ask_what(App *app) {
    const u64 *bytes = app->wye->storage.bytes;
    u64 sum = total(bytes);
    if (!sum) {
        app_set_status(app, "there are no files to clean up");
        return;
    }
    array_clear(&app->win->picker.all);
    add_row(app, "Everything below", "Settings, open tabs, unsaved texts and agent threads stay",
            sum, STORAGE_ALL);
    for (u32 i = 0; i < STORAGE_KINDS; i++)
        if (bytes[i]) add_row(app, k_kinds[i].label, k_kinds[i].sub, bytes[i], 1u << i);
    picker_open_list(app, "Clean up files: choose what to remove for good", kind_chosen);
    app->win->picker.two_lines = true;
}

static void tell_cleaned(App *app, const StorageCleaned *c) {
    char removed[16], kept[16], in_use[64] = "", failed[64] = "";
    disk_size_text(c->removed, removed, sizeof removed);
    disk_size_text(c->in_use, kept, sizeof kept);
    if (c->in_use) snprintf(in_use, sizeof in_use, "; %s in use stays", kept);
    if (c->failed)
        snprintf(failed, sizeof failed, "; %u item%s could not be removed", c->failed,
                 c->failed == 1 ? "" : "s");
    app_set_status(app, "cleaned up %s%s%s", removed, in_use, failed);
}

// Told when the files are first found over the limit, and again only once they were under it.
static void warn_over(App *app) {
    char text[64];
    bool was_over = app->wye->storage.over;
    app->wye->storage.over = cleanup_usage_text(app, text, sizeof text);
    if (app->wye->storage.over && !was_over)
        app_set_status(app, "Wye's files take %s: %s", text, CLEAN_UP_PLACE);
}

static void done(void *arg) {
    CleanupJob *job = arg;
    App *app = job->app;
    Wye *wye = app->wye;
    memcpy(wye->storage.bytes, job->bytes, sizeof job->bytes);
    wye->storage.measured = true;
    if (job->kinds & (1u << STORAGE_RECENT)) {
        for (usize i = 0; i < wye->apps.len; i++) files_recent_reload(wye->apps.items[i]);
        wye->menus_stale = true;
    }
    warn_over(app);
    if (job->kinds)
        tell_cleaned(app, &job->cleaned);
    else if (job->ask)
        ask_what(app);
    for (usize i = 0; i < wye->apps.len; i++) wye->apps.items[i]->dirty = true;
    free(job);
}

static void work(void *arg) {
    CleanupJob *job = arg;
    ArenaMark scratch = scratch_begin(NULL);
    StorageDirs dirs = {config_dir(scratch.arena), config_data_dir(scratch.arena)};
    if (job->kinds) storage_clean(&dirs, job->kinds, &job->cleaned);
    storage_measure(&dirs, job->bytes);
    scratch_end(scratch);
    pool_post_main(job->app->pool, done, job);
}

static void start(App *app, bool ask, u32 kinds) {
    CleanupJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    *job = (CleanupJob){.app = app, .ask = ask, .kinds = kinds};
    app->wye->storage.asked = true;
    pool_submit_named(app->pool, kinds ? "Clean up" : "Wye's files", work, job);
}

void cleanup_measure(App *app) {
    start(app, false, 0);
}

void cleanup_tick(App *app) {
    if (!app->wye->storage.asked && app->opt.bench_seconds <= 0) cleanup_measure(app);
}

void act_clean_up_files(App *app, int a, int b) {
    UNUSED(a), UNUSED(b);
    start(app, true, 0);
}
