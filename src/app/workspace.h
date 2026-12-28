// app/workspace: what workspace.c, settings.c, file_tree.c and session.c
// share, and nothing else includes.
#ifndef WYE_APP_WORKSPACE_H
#define WYE_APP_WORKSPACE_H

#include "app/app.h"

#include "base/fuzzy.h"
#include "base/json.h"
#include "base/secret.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "platform/process.h"

// workspace.c
char *app_dup_cstr(const char *s);
void app_pane_collapse(App *app, Pane *p);
Pane *app_pane_new(Pane *parent);

// file_tree.c
void act_folders(App *app, int what, int b);
void act_toggle_file_sizes(App *app, int a, int b);
void act_tree_extend(App *app, int delta, int b);
void act_tree_select_all(App *app, int a, int b);
void app_folder_push(App *app, const char *path, bool watch);
void app_folders_free(App *app);
void app_on_fs_change(void *user, const char *const *paths, u32 count);
void app_on_root_change(void *user, const char *const *paths, u32 count);
const ProjectEntry *app_tree_entry(App *app, u32 row);
void app_tree_set_expanded(App *app, const ProjectEntry *e, bool expanded);
void app_tree_sizes_drop(App *app);

// settings.c
bool app_binding_hidden(const App *app, const Binding *b);
bool app_binding_starts_with(const Binding *b, u32 mods, u32 key);
i64 app_file_mtime(const char *path);
void app_load_icon_theme(App *app);
void app_load_keymap(App *app);
void app_load_settings(App *app);
void app_load_theme(App *app);
const char *app_theme_in_use(const App *app);

// session.c
bool app_restore_session(App *app);

#endif
