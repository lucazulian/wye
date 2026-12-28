// Documents, panes and tabs, the project, settings, the session and every
// named action.
#include "app/app.h"

#include "base/fuzzy.h"
#include "base/json.h"
#include "base/secret.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "platform/process.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static char *dup_cstr(const char *s) {
    usize n = strlen(s) + 1;
    char *p = malloc(n);
    ASSERT(p);
    memcpy(p, s, n);
    return p;
}

static void set_status(App *app, AnnounceCategory category, const char *fmt, va_list ap) {
    vsnprintf(app->win->status, sizeof app->win->status, fmt, ap);
    app->win->status_until_ns = app->now_ns + 6000000000ull;
    app->win->status_category = (u8)category;
    app->win->status_serial++;
    app->dirty = true;
}

void app_set_status(App *app, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    set_status(app, ANNOUNCE_NOTIFICATIONS, fmt, ap);
    va_end(ap);
}

void app_set_status_as(App *app, AnnounceCategory category, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    set_status(app, category, fmt, ap);
    va_end(ap);
}

static bool editor_in(Pane *p, Editor *ed, Pane **pane, u32 *index) {
    if (!p) return false;
    if (p->split) return editor_in(p->a, ed, pane, index) || editor_in(p->b, ed, pane, index);
    for (usize i = 0; i < p->tabs.len; i++)
        if (p->tabs.items[i]->ed == ed) {
            *pane = p;
            *index = (u32)i;
            return true;
        }
    return false;
}

Editor *app_editor_alive(App *app, Editor *ed) {
    AppWindow *w = app->win;
    Pane *pane;
    u32 index;
    if (!ed) return NULL;
    if (editor_in(w->root_pane, ed, &pane, &index) || editor_in(w->dock, ed, &pane, &index))
        return ed;
    if (ed == w->find.query || ed == w->find.replace || ed == w->picker.query) return ed;
    for (u32 i = 0; i < 3; i++)
        if (ed == app->pfind.field[i]) return ed;
    return NULL;
}

bool app_focus_editor(App *app, Editor *ed) {
    Pane *pane;
    u32 index;
    if (!editor_in(app->win->root_pane, ed, &pane, &index) &&
        !editor_in(app->win->dock, ed, &pane, &index))
        return false;
    app_activate(app, pane, index);
    app->win->focus = FOCUS_EDITOR;
    app->dirty = true;
    return true;
}

Tab *app_active_tab(App *app) {
    Pane *p = app->win->active_pane;
    return p && p->tabs.len ? p->tabs.items[MIN(p->active, (u32)p->tabs.len - 1)] : NULL;
}

// How long scroll bars stay after the last scroll, then how long they take to fade.
#define SCROLLBAR_LINGER_NS 1000000000ull
#define SCROLLBAR_FADE_NS 300000000ull

f32 app_scrollbar_alpha(App *app, const void *what) {
    if (g_look.scrollbar_show != SCROLLBAR_AUTO) return g_look.scrollbar_show == SCROLLBAR_ALWAYS;
    if (!what || what != app->win->bars.what) return 0;
    // A hidden window never has the focus; a test or script counts as looking at it.
    if (!app->opt.hidden && !window_has_focus(app->win->window)) return 0;
    if (app->win->bars.hover || app->now_ns <= app->win->bars.at_ns) return 1;
    u64 since = app->now_ns - app->win->bars.at_ns;
    if (since < SCROLLBAR_LINGER_NS) return 1;
    if (since >= SCROLLBAR_LINGER_NS + SCROLLBAR_FADE_NS) return 0;
    return 1 - (f32)(since - SCROLLBAR_LINGER_NS) / (f32)SCROLLBAR_FADE_NS;
}

void app_scrollbar_touch(App *app, const void *what) {
    app->win->bars.what = what;
    app->win->bars.at_ns = app->now_ns;
    app->dirty = true;
}

u32 app_scrollbar_wait_ms(App *app, u32 ms) {
    if (g_look.scrollbar_show != SCROLLBAR_AUTO || !app->win->bars.what || app->win->bars.hover)
        return ms;
    u64 since = app->now_ns > app->win->bars.at_ns ? app->now_ns - app->win->bars.at_ns : 0;
    if (since < SCROLLBAR_LINGER_NS)
        return MIN(ms, (u32)((SCROLLBAR_LINGER_NS - since) / 1000000) + 1);
    // A frame at a time while fading.
    return since < SCROLLBAR_LINGER_NS + SCROLLBAR_FADE_NS ? MIN(ms, 16) : ms;
}

Tab *app_text_tab(App *app) {
    Tab *t = app_active_tab(app);
    return t && t->kind == TAB_TEXT ? t : NULL;
}

Editor *app_focused_editor(App *app) {
    if (app->win->focus == FOCUS_PICKER) return app->win->picker.query;
    if (app->win->focus == FOCUS_FIND) return app->win->find.query;
    if (app->win->focus == FOCUS_REPLACE) return app->win->find.replace;
    if (app->win->focus == FOCUS_COMMIT) return app->git.message;
    if (app->win->focus == FOCUS_GIT) return NULL;
    if (app->win->focus == FOCUS_DEBUG) return debug_editor(app);
    if (app->win->focus == FOCUS_COLLAB) return collab_editor(app);
    if (app->win->focus == FOCUS_AGENT) return agent_editor(app);
    if (app->win->focus == FOCUS_EXTENSIONS) return ext_editor(app);
    if (app->win->focus == FOCUS_PROJECT_FIND) return app->pfind.field[app->pfind.active];
    if (app->win->focus == FOCUS_DATABASE) return NULL;
    if (app->win->focus == FOCUS_REVIEW) return review_editor(app);
    if (app->win->focus == FOCUS_COMPARE) return compare_editor(app);
    Tab *grid = app_active_tab(app);
    if (grid && grid->kind == TAB_GRID) return grid_field(grid);
    if (grid && grid->kind == TAB_SETTINGS) return settings_view_editor(app);
    bool is_notebook;
    Editor *cell = notebook_editor(app, &is_notebook);
    if (is_notebook) return cell;
    Tab *t = app_text_tab(app);
    return t ? t->ed : NULL;
}

Str app_display_path(App *app, const OpenDoc *od, Arena *arena) {
    if (od->title) return str_dup(arena, str_from_cstr(od->title));
    if (!od->path && od->shared_name) return str_dup(arena, str_from_cstr(od->shared_name));
    if (!od->path) return S("untitled");
    return project_rel_path(app->project, app->root, arena, str_from_cstr(od->path));
}

static Str base_name(Str path) {
    usize slash = STR_NPOS;
    for (usize i = 0; i < path.len; i++)
        if (path.ptr[i] == '/') slash = i;
    return slash == STR_NPOS ? path : str_sub(path, slash + 1, path.len);
}

// --- settings, keymap, theme ---------------------------------------------------

typedef struct DefaultBinding {
    const char *keys, *context, *action;
} DefaultBinding;

// Bindings for a context come before the general ones: first match wins.
// "cmd" is Command on macOS and Control elsewhere.
static const DefaultBinding k_default_keymap[] = {
    // The debugger.
    {"up", "debug", "debug-panel-up"},
    {"down", "debug", "debug-panel-down"},
    {"left", "debug", "debug-panel-collapse"},
    {"right", "debug", "debug-panel-expand"},
    {"enter", "debug", "debug-panel-activate"},
    {"backspace", "debug", "debug-panel-remove"},
    {"delete", "debug", "debug-panel-remove"},
    {"enter", "debug-console", "debug-evaluate"},
    {"up", "debug-history", "debug-history-previous"},
    {"down", "debug-history", "debug-history-next"},
    {"f5", NULL, "debug-start"},
    {"shift-f5", NULL, "debug-stop"},
    {"f9", NULL, "debug-toggle-breakpoint"},
    {"shift-f9", NULL, "debug-edit-breakpoint"},
    {"f10", NULL, "debug-step-over"},
    {"f11", NULL, "debug-step-into"},
    {"shift-f11", NULL, "debug-step-out"},
    // The agent: its field, a completion shown as ghost text, proposed changes.
    {"enter", "agent", "agent-send"},
    {"shift-enter", "agent", "newline"},
    {"ctrl-c", "agent", "agent-stop"},
    {"cmd-enter", "agent", "agent-queue-send-now"},
    {"cmd-c", "agent", "agent-copy"},
    {"escape", "agent", "agent-edit-cancel"},
    {"tab", "ghost", "accept-inline-completion"},
    {"tab", "emmet", "emmet-expand-or-tab"},
    {"tab", "template", "expand-template"},
    {"escape", "ghost", "dismiss-inline-completion"},
    {"cmd-shift-a", NULL, "agent-panel"},
    {"alt-cmd-a", NULL, "agent-next-attention"},
    {"shift-tab", "agent", "agent-toggle-plan-mode"},
    // Edit predictions: the keys of a change that is on screen.
    {"tab", "prediction", "prediction-accept"},
    {"alt-tab", "prediction", "prediction-accept"},
    {"alt-l", "prediction", "prediction-accept"},
    {"ctrl-cmd-right", "prediction", "prediction-accept-word"},
    {"ctrl-cmd-down", "prediction", "prediction-accept-line"},
    {"escape", "prediction", "prediction-dismiss"},
    // Voice input: the shortcuts start, stop and (held) push-to-talk; while it listens,
    // Enter stops and transcribes, Escape drops the recording.
    {"ctrl-alt-d", NULL, "voice-dictate"},
    {"ctrl-alt-c", NULL, "voice-command"},
    {"enter", "voice", "voice-stop"},
    {"escape", "voice", "voice-cancel"},
    {"alt-cmd-y", "editor", "agent-accept-change"},
    {"alt-cmd-n", "editor", "agent-reject-change"},
    // Data sources: the Database panel, grids and SQL files.
    {"up", "database", "db-panel-up"},
    {"down", "database", "db-panel-down"},
    {"left", "database", "db-panel-collapse"},
    {"right", "database", "db-panel-expand"},
    {"enter", "database", "db-panel-activate"},
    {"backspace", "database", "db-panel-erase"},
    {"escape", "database", "db-panel-escape"},
    {"cmd-shift-j", NULL, "database-panel"},
    {"cmd-enter", "console", "db-run"},
    {"ctrl-enter", "console", "db-run"},
    {"cmd-shift-enter", "console", "db-explain"},
    {"cmd-alt-enter", "console", "db-explain-analyze"},
    // A notebook: with a cell selected, and while typing in one.
    {"up", "notebook", "notebook-select-previous-cell"},
    {"k", "notebook", "notebook-select-previous-cell"},
    {"down", "notebook", "notebook-select-next-cell"},
    {"j", "notebook", "notebook-select-next-cell"},
    {"enter", "notebook", "notebook-edit-cell"},
    {"a", "notebook", "notebook-add-cell-above"},
    {"b", "notebook", "notebook-add-cell-below"},
    {"delete", "notebook", "notebook-delete-cell"},
    {"alt-up", "notebook", "notebook-move-cell-up"},
    {"alt-down", "notebook", "notebook-move-cell-down"},
    {"m", "notebook", "notebook-cell-to-markdown"},
    {"y", "notebook", "notebook-cell-to-code"},
    {"cmd-enter", "notebook", "notebook-run-cell"},
    {"ctrl-enter", "notebook", "notebook-run-cell"},
    {"shift-enter", "notebook", "notebook-run-cell-and-advance"},
    {"escape", "notebook-cell", "notebook-leave-cell"},
    {"cmd-enter", "notebook-cell", "notebook-run-cell"},
    {"ctrl-enter", "notebook-cell", "notebook-run-cell"},
    {"shift-enter", "notebook-cell", "notebook-run-cell-and-advance"},
    {"enter", "notebook-input", "notebook-submit-input"},
    {"escape", "notebook-input", "notebook-interrupt-kernel"},
    {"cmd-enter", "python-cells", "python-run-cell"},
    {"ctrl-enter", "python-cells", "python-run-cell"},
    {"shift-enter", "python-cells", "python-run-cell-and-advance"},
    {"cmd-enter", "http", "http-send-request"},
    {"ctrl-enter", "http", "http-send-request"},
    {"cmd-.", "http", "http-cancel-request"},
    {"cmd-.", "console", "db-stop"},
    {"cmd-.", "grid", "db-stop"},
    // Containers: the graph. Only inside its tab; typing filters, and while nothing is
    // typed + - 0 zoom and fit (containers_type).
    {"left", "containers", "containers-left"},
    {"right", "containers", "containers-right"},
    {"up", "containers", "containers-up"},
    {"down", "containers", "containers-down"},
    {"enter", "containers", "containers-open"},
    {"backspace", "containers", "containers-erase"},
    {"escape", "containers", "containers-escape"},
    {"cmd-=", "containers", "containers-zoom-in"},
    {"cmd-shift-=", "containers", "containers-zoom-in"},
    {"cmd--", "containers", "containers-zoom-out"},
    {"cmd-0", "containers", "containers-fit"},
    {"shift-f10", "containers", "containers-context-menu"},
    {"cmd-r", "containers", "containers-refresh"},
    // Kubernetes: the graph, the same keys as the Containers tab (kube_type for + - 0).
    {"left", "kubernetes", "kube-left"},
    {"right", "kubernetes", "kube-right"},
    {"up", "kubernetes", "kube-up"},
    {"down", "kubernetes", "kube-down"},
    {"enter", "kubernetes", "kube-open"},
    {"backspace", "kubernetes", "kube-erase"},
    {"escape", "kubernetes", "kube-escape"},
    {"cmd-=", "kubernetes", "kube-zoom-in"},
    {"cmd-shift-=", "kubernetes", "kube-zoom-in"},
    {"cmd--", "kubernetes", "kube-zoom-out"},
    {"cmd-0", "kubernetes", "kube-fit"},
    {"cmd-r", "kubernetes", "kube-refresh"},
    {"cmd-l", "kubernetes", "kube-logs"},
    {"cmd-r", "kubernetes-object", "kube-refresh"},
    {"cmd-l", "kubernetes-object", "kube-logs"},
    // The Statistics tab: refresh, the folder above, and scrolling by keys.
    {"cmd-r", "statistics", "statistics-refresh"},
    {"backspace", "statistics", "statistics-up"},
    {"cmd-up", "statistics", "statistics-up"},
    {"up", "statistics", "statistics-scroll-up"},
    {"down", "statistics", "statistics-scroll-down"},
    {"pageup", "statistics", "statistics-page-up"},
    {"pagedown", "statistics", "statistics-page-down"},
    {"home", "statistics", "statistics-top"},
    {"end", "statistics", "statistics-bottom"},
    {"up", "grid", "grid-up"},
    {"down", "grid", "grid-down"},
    {"left", "grid", "grid-left"},
    {"right", "grid", "grid-right"},
    {"shift-up", "grid", "grid-select-up"},
    {"shift-down", "grid", "grid-select-down"},
    {"shift-left", "grid", "grid-select-left"},
    {"shift-right", "grid", "grid-select-right"},
    {"pageup", "grid", "grid-page-up"},
    {"pagedown", "grid", "grid-page-down"},
    {"cmd-up", "grid", "grid-first-row"},
    {"cmd-down", "grid", "grid-last-row"},
    {"home", "grid", "grid-first-column"},
    {"end", "grid", "grid-last-column"},
    {"cmd-a", "grid", "grid-select-all"},
    {"cmd-c", "grid", "grid-copy"},
    {"cmd-shift-c", "grid", "grid-copy-csv"},
    {"enter", "grid", "grid-view-value"},
    {"cmd-r", "grid", "grid-refresh"},
    {"ctrl-pagedown", "grid", "sheet-next"},
    {"ctrl-pageup", "grid", "sheet-previous"},
    {"f2", "grid", "grid-edit-cell"},
    {"cmd-alt-n", "grid", "grid-set-null"},
    {"cmd-alt-z", "grid", "grid-revert-changes"},
    {"cmd-enter", "grid", "grid-submit-changes"},
    {"cmd-n", "grid", "grid-add-row"},
    {"cmd-d", "grid", "grid-duplicate-row"},
    {"cmd-backspace", "grid", "grid-delete-rows"},
    {"cmd-f", "grid", "grid-filter"},
    {"enter", "grid-field", "grid-apply"},
    {"enter", "settings-field", "settings-apply"},
    {"tab", "settings-field", "settings-apply"},
    {"escape", "settings-field", "settings-escape"},
    {"escape", "settings", "settings-escape"},
    {"cmd-f", "settings", "settings-focus-search"},
    {"up", "settings", "settings-scroll-up"},
    {"down", "settings", "settings-scroll-down"},
    {"pageup", "settings", "settings-page-up"},
    {"pagedown", "settings", "settings-page-down"},
    {"escape", "grid-field", "grid-leave"},
    {"tab", "grid-field", "grid-next-field"},
    // The extensions panel.
    {"up", "outline", "outline-previous"},
    {"down", "outline", "outline-next"},
    {"enter", "outline", "outline-open"},
    {"backspace", "outline", "outline-erase"},
    {"escape", "outline", "outline-escape"},
    {"cmd-shift-b", NULL, "outline-panel"},
    {"ctrl-shift-pageup", NULL, "move-tab-left"},
    {"ctrl-shift-pagedown", NULL, "move-tab-right"},
    {"up", "extensions", "extension-previous"},
    {"down", "extensions", "extension-next"},
    {"cmd-backspace", "extensions", "remove-extension"},
    // The collaboration panel.
    {"up", "collab", "collab-previous-person"},
    {"down", "collab", "collab-next-person"},
    {"enter", "collab", "collab-follow"},
    {"up", "menu", "menu-previous"},
    {"down", "menu", "menu-next"},
    {"ctrl-p", "menu", "menu-previous"},
    {"ctrl-n", "menu", "menu-next"},
    {"enter", "menu", "menu-confirm"},
    {"cmd-=", "image", "image-zoom-in"},
    {"cmd-shift-=", "image", "image-zoom-in"},
    {"cmd--", "image", "image-zoom-out"},
    {"cmd-0", "image", "image-actual-size"},
    {"cmd-1", "image", "image-actual-size"},
    {"cmd-shift-0", "image", "image-fit"},
    // In a PDF they move through its pages.
    {"up", "image", "preview-up"},
    {"down", "image", "preview-down"},
    {"pageup", "image", "preview-page-up"},
    {"pagedown", "image", "preview-page-down"},
    {"space", "image", "preview-page-down"},
    {"shift-space", "image", "preview-page-up"},
    {"cmd-up", "image", "preview-top"},
    {"cmd-down", "image", "preview-bottom"},
    {"home", "image", "preview-top"},
    {"end", "image", "preview-bottom"},
    {"up", "preview", "preview-up"},
    {"down", "preview", "preview-down"},
    {"pageup", "preview", "preview-page-up"},
    {"pagedown", "preview", "preview-page-down"},
    {"space", "preview", "preview-page-down"},
    {"shift-space", "preview", "preview-page-up"},
    {"cmd-up", "preview", "preview-top"},
    {"cmd-down", "preview", "preview-bottom"},
    {"home", "preview", "preview-top"},
    {"end", "preview", "preview-bottom"},
    {"cmd-shift-v", NULL, "markdown-preview"},
    {"alt-cmd-v", NULL, "markdown-preview-to-the-side"},
    // The review of a change.
    {"f7", "review", "review-next-change"},
    {"shift-f7", "review", "review-previous-change"},
    {"alt-down", "review", "review-next-file"},
    {"alt-up", "review", "review-previous-file"},
    {"alt-enter", "review", "review-open-file"},
    {"alt-cmd-m", "review", "review-comment"},
    {"alt-cmd-e", "review", "review-explain"},
    {"alt-cmd-q", "review", "review-ask"},
    {"cmd-enter", "review-comment", "review-comment-save"},
    {"escape", "review-comment", "review-comment-cancel"},
    {"enter", "review-comment", "newline"},
    {"up", "review-list", "review-list-up"},
    {"down", "review-list", "review-list-down"},
    {"k", "review-list", "review-list-up"},
    {"j", "review-list", "review-list-down"},
    {"enter", "review-list", "review-list-open"},
    {"space", "review-list", "review-toggle-reviewed"},
    {"escape", "review-list", "review-list-leave"},
    {"down", "review-filter", "review-list-open"},
    {"enter", "review-filter", "review-list-open"},
    {"escape", "review-filter", "review-list-leave"},
    // A comparison of two files.
    {"f7", "compare", "compare-next-change"},
    {"shift-f7", "compare", "compare-previous-change"},
    {"alt-enter", "compare", "compare-open-file"},
    {"alt-enter", "excerpts", "open-excerpt"},
    {"shift-enter", "excerpts", "expand-excerpt"},
    {"enter", "project-find", "project-search"},
    {"tab", "project-find", "project-find-next-field"},
    {"shift-tab", "project-find", "project-find-previous-field"},
    {"down", "project-find", "project-find-next-field"},
    {"up", "project-find", "project-find-previous-field"},
    {"cmd-enter", "project-find", "replace-in-results"},
    {"alt-cmd-c", "project-find", "project-find-toggle-case"},
    {"alt-cmd-w", "project-find", "project-find-toggle-word"},
    {"alt-cmd-r", "project-find", "project-find-toggle-regex"},
    {"cmd-shift-f", NULL, "find-in-project"},
    {"cmd-shift-h", NULL, "replace-in-project"},
    {"cmd-t", NULL, "go-to-project-symbol"},
    {"ctrl-`", "terminal", "toggle-terminal"},
    {"ctrl-enter", "terminal", "inline-assist"},
    {"shift-pageup", "terminal", "terminal-page-up"},
    {"shift-pagedown", "terminal", "terminal-page-down"},
#if OS_MACOS
    {"cmd-c", "terminal", "terminal-copy"},
    {"cmd-v", "terminal", "terminal-paste"},
    {"cmd-k", "terminal", "terminal-clear"},
    {"cmd-t", "terminal", "new-terminal"},
    {"cmd-n", "terminal", "new-terminal"},
#else // Control belongs to the program in the terminal
    {"ctrl-shift-f", "terminal", "find"},
    {"ctrl-shift-c", "terminal", "terminal-copy"},
    {"ctrl-shift-v", "terminal", "terminal-paste"},
    {"ctrl-shift-k", "terminal", "terminal-clear"},
    {"ctrl-shift-t", "terminal", "new-terminal"},
    {"ctrl-shift-w", "terminal", "close-tab"},
#endif
    {"ctrl-`", NULL, "toggle-terminal"},
    {"alt-shift-t", "terminal", "spawn-task"},
    {"alt-shift-t", NULL, "spawn-task"},
    {"up", "git", "git-previous-file"},
    {"down", "git", "git-next-file"},
    {"space", "git", "git-toggle-staged"},
    {"enter", "git", "git-open-file-diff"},
    {"tab", "git", "git-commit-message"},
    {"tab", "commit", "git-commit-message"},
    {"enter", "commit", "newline"},
    {"cmd-enter", "git", "git-commit"},
    {"cmd-enter", "commit", "git-commit"},
    {"cmd-y", "git", "git-stage-all"},
    {"cmd-shift-y", "git", "git-unstage-all"},
    {"cmd-y", "editor", "git-stage-hunk"},
    {"enter", "git-log", "git-log-show-commit"},
    {"enter", "hosting-log", "hosting-open-log-line"},
    {"p", "git-rebase", "rebase-pick"},
    {"r", "git-rebase", "rebase-reword"},
    {"e", "git-rebase", "rebase-edit"},
    {"s", "git-rebase", "rebase-squash"},
    {"f", "git-rebase", "rebase-fixup"},
    {"d", "git-rebase", "rebase-drop"},
    {"alt-up", "git-rebase", "rebase-move-up"},
    {"alt-down", "git-rebase", "rebase-move-down"},
    {"cmd-enter", "git-rebase", "rebase-start"},
    {"cmd-;", "editor", "spell-next"},
    {"cmd-shift-;", "editor", "spell-suggest"},
    {"cmd-shift-y", "editor", "git-unstage-hunk"},
    {"alt-cmd-z", "editor", "git-revert-hunk"},
    {"cmd-'", "editor", "git-show-change"},
    {"f7", "editor", "git-next-change"},
    {"shift-f7", "editor", "git-previous-change"},
#if OS_MACOS
    {"ctrl-shift-g", "terminal", "git-panel"},
    {"ctrl-shift-g", NULL, "git-panel"},
    {"ctrl-shift-d", NULL, "git-project-diff"},
#else // Ctrl+Shift+G finds backwards there
    {"alt-cmd-g", NULL, "git-panel"},
    {"alt-cmd-d", NULL, "git-project-diff"},
#endif
    {"f2", "tree", "tree-rename"},
    {"cmd-d", "tree", "tree-duplicate"},
    {"cmd-x", "tree", "tree-cut"},
    {"cmd-c", "tree", "tree-copy"},
    {"cmd-v", "tree", "tree-paste"},
    {"cmd-backspace", "tree", "tree-trash"},
    {"delete", "tree", "tree-trash"},
    {"cmd-n", "tree", "tree-new-file"},
    {"alt-cmd-n", "tree", "tree-new-folder"},
    {"up", "completion", "completion-previous"},
    {"down", "completion", "completion-next"},
    {"ctrl-p", "completion", "completion-previous"},
    {"ctrl-n", "completion", "completion-next"},
    {"enter", "completion", "completion-confirm"},
    {"tab", "completion", "completion-accept"},
    {"up", "picker", "picker-previous"},
    {"down", "picker", "picker-next"},
    {"ctrl-p", "picker", "picker-previous"},
    {"ctrl-n", "picker", "picker-next"},
    {"enter", "picker", "picker-confirm"},
    {"tab", "picker", "picker-next-tab"},
    {"shift-tab", "picker", "picker-previous-tab"},
    {"up", "tree", "tree-previous"},
    {"down", "tree", "tree-next"},
    {"shift-up", "tree", "tree-select-previous"},
    {"shift-down", "tree", "tree-select-next"},
    {"cmd-a", "tree", "tree-select-all"},
    {"left", "tree", "tree-collapse"},
    {"right", "tree", "tree-expand"},
    {"enter", "tree", "tree-open"},
    {"enter", "find", "find-confirm"},
    {"shift-enter", "find", "find-previous"},
    {"cmd-enter", "find", "replace-all"},
    {"alt-enter", "find", "find-select-all"},
    {"tab", "find", "find-switch-field"},
    {"alt-cmd-c", "find", "find-toggle-case"},
    {"alt-cmd-w", "find", "find-toggle-word"},
    {"alt-cmd-r", "find", "find-toggle-regex"},
    // After the find bar's: there the key toggles regular expressions.
    {"alt-cmd-r", NULL, "run-last-task"},
    {"ctrl-shift-r", "editor", "run-at-cursor"},
    {"alt-f5", "editor", "debug-at-cursor"},
    {"enter", "editor", "newline"},
    {"tab", "editor", "indent"},
    {"shift-tab", "editor", "outdent"},
    {"alt-cmd-up", "editor", "add-cursor-above"},
    {"alt-cmd-down", "editor", "add-cursor-below"},
    {"cmd-d", "editor", "select-next-occurrence"},
    {"cmd-k cmd-d", "editor", "skip-occurrence"},
    {"cmd-k cmd-u", "editor", "convert-to-uppercase"},
    {"cmd-k cmd-l", "editor", "convert-to-lowercase"},
    {"cmd-l", "editor", "expand-selection-to-line"},
    {"cmd-u", "editor", "soft-undo"},
    {"cmd-shift-u", "editor", "soft-redo"},
    {"alt-q", "editor", "wrap-paragraph"},
#if OS_MACOS // elsewhere these are Problems and Go to Symbol in Project
    {"ctrl-shift-m", "editor", "expand-selection-to-brackets"},
    {"ctrl-t", "editor", "transpose"},
#endif
    {"cmd-shift-l", "editor", "select-all-occurrences"},
    {"alt-shift-cmd-up", "editor", "select-column-up"},
    {"alt-shift-cmd-down", "editor", "select-column-down"},
    {"alt-shift-cmd-left", "editor", "select-column-left"},
    {"alt-shift-cmd-right", "editor", "select-column-right"},
    {"alt-cmd-[", "editor", "toggle-fold"},
    {"cmd-m", "editor", "jump-to-bracket"},
    {"alt-z", "editor", "toggle-wrap"},
#if OS_MACOS // elsewhere "cmd" is Control, and these would hide its bindings
    {"ctrl-up", "editor", "scroll-up"},
    {"ctrl-down", "editor", "scroll-down"},
    {"ctrl--", NULL, "go-back"},
    {"ctrl-shift--", NULL, "go-forward"},
#else
    {"ctrl-alt--", NULL, "go-back"},
    {"ctrl-shift--", NULL, "go-forward"},
#endif
    {"ctrl-g", "editor", "go-to-line"},
    {"cmd-shift-o", "editor", "go-to-symbol"},
    {"alt-up", "editor", "select-larger-syntax-node"},
    {"alt-down", "editor", "select-smaller-syntax-node"},
    {"ctrl-space", "editor", "complete"},
    {"cmd-i", "editor", "hover"},
    {"cmd-shift-space", "editor", "signature-help"},
    {"f12", "editor", "go-to-definition"},
    {"cmd-f12", "editor", "go-to-implementation"},
    {"shift-f12", "editor", "find-references"},
    {"f2", "editor", "rename"},
    // JetBrains' keys for bookmarks; next and previous have none there.
    {"f3", "editor", "bookmark-toggle"},
    {"cmd-f3", NULL, "bookmark-list"},
    {"alt-f3", NULL, "bookmark-next"},
    {"alt-shift-f3", NULL, "bookmark-previous"},
    {"left", "hex", "hex-left"},
    {"right", "hex", "hex-right"},
    {"up", "hex", "hex-up"},
    {"down", "hex", "hex-down"},
    {"pageup", "hex", "hex-page-up"},
    {"pagedown", "hex", "hex-page-down"},
    {"home", "hex", "hex-row-start"},
    {"end", "hex", "hex-row-end"},
    {"cmd-left", "hex", "hex-row-start"},
    {"cmd-right", "hex", "hex-row-end"},
    {"cmd-up", "hex", "hex-file-start"},
    {"cmd-down", "hex", "hex-file-end"},
    {"tab", "hex", "hex-switch-column"},
    {"ctrl-g", "hex", "hex-go-to-offset"},
    {"cmd-.", "editor", "code-actions"},
    {"alt-cmd-m", "editor", "extract-method"},
    {"cmd-f6", "editor", "change-signature"},
    {"f6", "editor", "move-definition"},
    {"cmd-j", "editor", "insert-template"},
    {"alt-cmd-j", "editor", "surround-with-template"},
    {"alt-shift-f", "editor", "format-document"},
    {"f8", NULL, "next-problem"},
    {"shift-f8", NULL, "previous-problem"},
    {"cmd-shift-m", NULL, "problems"},
    {"left", NULL, "move-left"},
    {"right", NULL, "move-right"},
    {"up", NULL, "move-up"},
    {"down", NULL, "move-down"},
    {"alt-left", NULL, "move-word-left"},
    {"alt-right", NULL, "move-word-right"},
    {"cmd-left", NULL, "move-line-start"},
    {"cmd-right", NULL, "move-line-end"},
    {"home", NULL, "move-line-start"},
    {"end", NULL, "move-line-end"},
    {"pageup", NULL, "move-page-up"},
    {"pagedown", NULL, "move-page-down"},
    {"cmd-up", NULL, "move-document-start"},
    {"cmd-down", NULL, "move-document-end"},
    {"shift-left", NULL, "select-left"},
    {"shift-right", NULL, "select-right"},
    {"shift-up", NULL, "select-up"},
    {"shift-down", NULL, "select-down"},
    {"alt-shift-left", NULL, "select-word-left"},
    {"alt-shift-right", NULL, "select-word-right"},
    {"cmd-shift-left", NULL, "select-line-start"},
    {"cmd-shift-right", NULL, "select-line-end"},
    {"shift-home", NULL, "select-line-start"},
    {"shift-end", NULL, "select-line-end"},
    {"shift-pageup", NULL, "select-page-up"},
    {"shift-pagedown", NULL, "select-page-down"},
    {"cmd-shift-up", NULL, "select-document-start"},
    {"cmd-shift-down", NULL, "select-document-end"},
    {"cmd-a", NULL, "select-all"},
    {"backspace", NULL, "delete-left"},
    {"shift-backspace", NULL, "delete-left"},
    {"delete", NULL, "delete-right"},
    {"alt-backspace", NULL, "delete-word-left"},
    {"alt-delete", NULL, "delete-word-right"},
    {"cmd-backspace", NULL, "delete-line-start"},
    {"cmd-delete", NULL, "delete-line-end"},
    {"cmd-z", NULL, "undo"},
    {"cmd-shift-z", NULL, "redo"},
    {"cmd-c", NULL, "copy"},
    {"cmd-x", NULL, "cut"},
    {"cmd-v", NULL, "paste"},
    {"escape", NULL, "cancel"},
    {"cmd-f", NULL, "find"},
    {"alt-cmd-f", NULL, "replace"},
    {"cmd-g", NULL, "find-next"},
    {"cmd-shift-g", NULL, "find-previous"},
    {"cmd-s", NULL, "save"},
    {"cmd-shift-s", NULL, "save-as"},
    {"alt-cmd-s", NULL, "save-all"},
    {"cmd-n", NULL, "new-file"},
    {"cmd-shift-n", NULL, "new-window"},
    {"cmd-`", NULL, "cycle-windows"},
    {"cmd-shift-w", NULL, "close-window"},
    {"cmd-/", "editor", "toggle-comment"},
    {"alt-cmd-/", "editor", "toggle-block-comment"},
    {"ctrl-cmd-up", "editor", "move-line-up"},
    {"ctrl-cmd-down", "editor", "move-line-down"},
    {"alt-shift-up", "editor", "duplicate-line-up"},
    {"alt-shift-down", "editor", "duplicate-line-down"},
    {"cmd-shift-k", "editor", "delete-line"},
    {"ctrl-j", "editor", "join-lines"},
    {"cmd-shift-enter", "editor", "insert-line-above"},
    {"cmd-enter", "editor", "insert-line-below"},
    {"ctrl-alt-cmd-k", NULL, "toggle-keystrokes"}, // KeyCastr's
#if OS_MACOS
    {"ctrl-cmd-/", NULL, "toggle-shortcut-hints"},
#else
    // Here ctrl-cmd-/ would be Ctrl+/, which comments lines out.
    {"alt-shift-cmd-/", NULL, "toggle-shortcut-hints"},
#endif
#if OS_MACOS
    // Not cmd-k z, which Zed uses: the keys after cmd-k are Sublime Text's here.
    {"ctrl-cmd-z", NULL, "toggle-zen-mode"},
#else
    // Here ctrl-cmd-z would be Ctrl+Z, and alt-cmd-z reverts a change.
    {"alt-shift-cmd-z", NULL, "toggle-zen-mode"},
#endif
    // Accessibility: regions and controls with the keyboard, what has the focus as text.
    {"alt-f6", NULL, "focus-next-region"},
    {"alt-shift-f6", NULL, "focus-previous-region"},
    {"alt-f7", NULL, "focus-next-control"},
    {"alt-shift-f7", NULL, "focus-previous-control"},
    {"shift-f10", NULL, "context-menu"},
    {"alt-f1", NULL, "accessibility-help"},
    {"alt-f2", NULL, "read-as-text"},
#if OS_MACOS
    {"ctrl-m", NULL, "toggle-tab-moves-focus"},
#else
    // Here ctrl-m would be Cmd+M, which jumps to the matching bracket.
    {"alt-cmd-m", NULL, "toggle-tab-moves-focus"},
#endif
#if OS_MACOS
    {"ctrl-q", NULL, "macro-toggle-recording"},
    {"ctrl-shift-q", NULL, "macro-play"},
#else
    // Here ctrl-q is Ctrl+Q, which quits.
    {"alt-cmd-q", NULL, "macro-toggle-recording"},
    {"alt-shift-cmd-q", NULL, "macro-play"},
#endif
    {"cmd-o", NULL, "open-file"},
    {"alt-cmd-o", NULL, "open-folder"},
    {"ctrl-r", NULL, "open-recent"},
    {"alt-cmd-c", NULL, "copy-path"},
    {"cmd-p", NULL, "find-file"},
    {"cmd-shift-p", NULL, "command-palette"},
    {"cmd-w", NULL, "close-tab"},
    {"cmd-shift-]", NULL, "next-tab"},
    {"cmd-shift-[", NULL, "previous-tab"},
    {"ctrl-tab", NULL, "tab-switcher"},
    {"ctrl-enter", NULL, "inline-assist"},
    {"ctrl-shift-tab", NULL, "tab-switcher-previous"},
    {"cmd-\\", NULL, "split-right"},
    {"cmd-shift-\\", NULL, "split-down"},
    {"shift-escape", NULL, "toggle-zoom"},
    {"cmd-k cmd-right", NULL, "focus-next-pane"},
    {"cmd-b", NULL, "toggle-sidebar"},
    {"cmd-shift-e", NULL, "focus-file-tree"},
    {"cmd-,", NULL, "open-settings"},
    {"cmd-=", NULL, "font-bigger"},
    {"cmd-shift-=", NULL, "font-bigger"},
    {"cmd--", NULL, "font-smaller"},
    {"cmd-0", NULL, "font-reset"},
    {"cmd-q", NULL, "quit"},
};

u32 app_default_binding_count(void) {
    return ARRAY_LEN(k_default_keymap);
}

void app_default_binding_at(u32 i, const char **keys, const char **context, const char **action) {
    ASSERT(i < ARRAY_LEN(k_default_keymap));
    *keys = k_default_keymap[i].keys;
    *context = k_default_keymap[i].context;
    *action = k_default_keymap[i].action;
}

// Parses one press, "alt-cmd-left", into modifiers and a key.
static bool parse_press(const char *keys, u32 *mods, u32 *key) {
    const u32 cmd = OS_CMD_MOD;
    *mods = 0;
    const char *p = keys;
    for (;;) {
        const char *dash = strchr(p, '-');
        // The last token is the key, and a key may itself be "-".
        if (!dash || dash[1] == 0 || dash == p) break;
        usize n = (usize)(dash - p);
        if (n == 3 && !memcmp(p, "cmd", 3))
            *mods |= cmd;
        else if (n == 4 && !memcmp(p, "ctrl", 4))
            *mods |= MOD_CTRL;
        else if (n == 3 && !memcmp(p, "alt", 3))
            *mods |= MOD_ALT;
        else if (n == 5 && !memcmp(p, "shift", 5))
            *mods |= MOD_SHIFT;
        else
            return false;
        p = dash + 1;
    }
    *key = key_from_name(str_from_cstr(p));
    return *key != KEY_UNKNOWN;
}

// Parses "cmd-shift-p", or a sequence of two presses separated by one space, "cmd-k cmd-s".
static bool parse_keys(const char *keys, Binding *b) {
    b->mods1 = b->key1 = 0;
    const char *space = strchr(keys, ' ');
    if (!space) return parse_press(keys, &b->mods, &b->key);
    char first[sizeof b->keys];
    usize n = (usize)(space - keys);
    if (n == 0 || n >= sizeof first || strchr(space + 1, ' ')) return false;
    memcpy(first, keys, n);
    first[n] = 0;
    return parse_press(first, &b->mods1, &b->key1) && b->key1 &&
           parse_press(space + 1, &b->mods, &b->key);
}

static void keymap_add(App *app, const char *keys, const char *context, const char *action) {
    Binding b = {0};
    if (!parse_keys(keys, &b)) {
        app_set_status(app, "keymap: cannot read \"%s\"", keys);
        return;
    }
    snprintf(b.keys, sizeof b.keys, "%s", keys);
    snprintf(b.context, sizeof b.context, "%s", context ? context : "");
    snprintf(b.action, sizeof b.action, "%s", action);
    array_push(&app->keymap, b);
}

static i64 file_mtime(const char *path) {
    FileInfo info = os_file_info(path);
    return info.exists ? info.mtime_ns : 0;
}

static void load_keymap(App *app) {
    array_clear(&app->keymap);
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/keymap.json",
                                                 STR_ARG(config_dir(scratch.arena))));
    app->keymap_mtime = file_mtime(path);
    Str json;
    // The user's bindings go first, so they win over the defaults.
    if (os_read_file(scratch.arena, path, &json)) {
        Keymap user = {0};
        Str err = {0};
        if (keymap_load(&user, json, scratch.arena, &err)) {
            for (usize i = 0; i < user.len; i++)
                keymap_add(app, user.items[i].keys, user.items[i].context, user.items[i].action);
        } else {
            app_set_status(app, "keymap.json: %.*s", STR_ARG(err));
        }
        array_free(&user);
    }
    for (usize i = 0; i < ARRAY_LEN(k_default_keymap); i++)
        keymap_add(app, k_default_keymap[i].keys, k_default_keymap[i].context,
                   k_default_keymap[i].action);
    // The keys extensions ask for come last and never take a key in use.
    ExtCommandInfo ext_cmd;
    for (u32 i = 0; ext_command_at(app, i, &ext_cmd); i++) {
        u32 mods, key;
        if (ext_cmd.keys[0] && parse_press(ext_cmd.keys, &mods, &key) &&
            !app_key_bound(app, mods, key))
            keymap_add(app, ext_cmd.keys, "editor", ext_cmd.action);
    }
    scratch_end(scratch);
    menus_build(app); // it shows the shortcuts
}

bool app_binding_keys(App *app, const char *action, u32 *mods, u32 *key) {
    for (usize i = 0; i < app->keymap.len; i++) {
        const Binding *b = &app->keymap.items[i];
        // A menu shows one press: a sequence is not a shortcut it can show.
        if (b->key1 || strcmp(b->action, action) != 0) continue;
        *mods = b->mods;
        *key = b->key;
        return true;
    }
    return false;
}

// The press a binding starts with: its only one, or the first of a sequence.
static bool binding_starts_with(const Binding *b, u32 mods, u32 key) {
    return b->key1 ? b->key1 == key && b->mods1 == mods : b->key == key && b->mods == mods;
}

bool app_key_bound(App *app, u32 mods, u32 key) {
    for (usize i = 0; i < app->keymap.len; i++)
        if (binding_starts_with(&app->keymap.items[i], mods, key) && app->keymap.items[i].action[0])
            return true;
    return false;
}

// The theme drawn: the one a list of themes shows while it is open, else the settings'.
static const char *theme_in_use(const App *app) {
    return app->theme_preview[0] ? app->theme_preview : app->settings.theme;
}

const char *app_icon_theme_in_use(const App *app) {
    return app->icon_theme_preview[0] ? app->icon_theme_preview : app->settings.icon_theme;
}

bool app_read_theme(App *app, Str name, ThemeSpec *spec, i64 *mtime, Arena *arena, Str *error) {
    *mtime = 0;
    if (theme_builtin(spec, name)) return true;
    // A user theme starts from the dark one and overrides what it names.
    theme_builtin(spec, S("wye-dark"));
    char *path = str_cstr(
        arena, str_fmt(arena, "%.*s/themes/%.*s.json", STR_ARG(config_dir(arena)), STR_ARG(name)));
    *mtime = file_mtime(path);
    // A theme of an extension, unless the person has a file of that name.
    char from_ext[4096];
    if (!*mtime && ext_theme_path(app, name, from_ext, sizeof from_ext)) path = from_ext;
    Str json, why = {0};
    if (!os_read_file(arena, path, &json)) {
        *error = str_fmt(arena, "theme \"%.*s\" not found", STR_ARG(name));
        return false;
    }
    if (!theme_load(spec, json, arena, &why)) {
        *error = str_fmt(arena, "theme %.*s: %.*s", STR_ARG(name), STR_ARG(why));
        return false;
    }
    return true;
}

static void load_theme(App *app) {
    // What the settings say about drawing, beside the colors.
    const Settings *s = &app->settings;
    g_look = (Look){.cursor_shape = s->cursor_shape,
                    .cursor_blink = s->cursor_blink,
                    .cursor_width = s->cursor_width,
                    .line_numbers = s->line_numbers,
                    .relative_line_numbers = s->relative_line_numbers,
                    .min_line_number_digits = s->min_line_number_digits,
                    .gutter_folds = s->gutter_folds,
                    .gutter_runnables = s->gutter_runnables,
                    .git_gutter = s->git_gutter,
                    .vertical_scroll_margin = s->vertical_scroll_margin,
                    .horizontal_scroll_margin = s->horizontal_scroll_margin,
                    .scroll_beyond_last_line = s->scroll_beyond_last_line,
                    .scrollbar_show = s->scrollbar_show,
                    .scrollbar_git_diff = s->scrollbar_git_diff,
                    .scrollbar_diagnostics = s->scrollbar_diagnostics,
                    .scrollbar_search_results = s->scrollbar_search_results,
                    .indent_guides = s->indent_guides,
                    .colorize_brackets = s->colorize_brackets,
                    .inline_diagnostics = s->inline_diagnostics,
                    .color_swatches = s->color_swatches,
                    .minimap = s->minimap_show == MINIMAP_ALWAYS,
                    .current_line_highlight = s->current_line_highlight,
                    .show_whitespace = s->show_whitespace,
                    .row_padding = s->ui_row_padding,
                    .scrollbar_width = s->scrollbar_width,
                    .sticky_scroll = s->sticky_scroll};
    app->git.blame_gutter = s->git.blame_gutter;
    zen_apply_look(app); // less what zen mode hides
    if (s->show_wrap_guides) {
        memcpy(g_look.wrap_guides, s->wrap_guides, sizeof g_look.wrap_guides);
        g_look.wrap_guide_count = s->wrap_guide_count;
    }
    if (app->win->renderer) gfx_set_radius_scale(app->win->renderer, s->ui_radius / 4.0f);
    if (app->win->window) window_set_opacity(app->win->window, s->window_opacity);
    ThemeSpec spec;
    // With a mode, the light or the dark theme; it then stands in "theme" for the rest.
    const char *chosen = settings_theme_name(
        &app->settings, !app->win->window || window_dark_appearance(app->win->window));
    if (chosen != app->settings.theme)
        snprintf(app->settings.theme, sizeof app->settings.theme, "%s", chosen);
    Str name = str_from_cstr(theme_in_use(app));
    ArenaMark scratch = scratch_begin(NULL);
    Str why = {0};
    if (!app_read_theme(app, name, &spec, &app->theme_mtime, scratch.arena, &why))
        app_set_status(app, "%.*s", STR_ARG(why));
    // "theme_overrides" in the settings: for every theme, and per theme name.
    char *settings_path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/settings.json",
                                                          STR_ARG(config_dir(scratch.arena))));
    Str settings_json;
    const JsonValue *root = os_read_file(scratch.arena, settings_path, &settings_json)
                                ? json_parse(scratch.arena, settings_json, NULL)
                                : NULL;
    const JsonValue *over = json_get(root, "theme_overrides");
    Str err = {0};
    if (over && over->type == JSON_OBJECT &&
        !theme_apply_overrides(&spec, over, name, scratch.arena, &err))
        app_set_status(app, "theme_overrides: %.*s", STR_ARG(err));
    theme_resolve(&spec);
    theme_apply(&spec);
    scratch_end(scratch);
}

// "icon_theme": Wye's own, a file of icon_themes/ in the configuration folder, or an
// extension's, in that order.
static void load_icon_theme(App *app) {
    icon_theme_free(app->icon_theme);
    app->icon_theme = NULL;
    app->icon_theme_mtime = 0;
    app->icon_theme_generation++;
    Str name = str_from_cstr(app_icon_theme_in_use(app));
    if (str_eq(name, S(ICON_THEME_BUILTIN))) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *path =
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/icon_themes/%.*s.json",
                                        STR_ARG(config_dir(scratch.arena)), STR_ARG(name)));
    app->icon_theme_mtime = file_mtime(path);
    char from_ext[4096];
    if (!app->icon_theme_mtime && ext_icon_theme_path(app, name, from_ext, sizeof from_ext))
        path = from_ext;
    // The drawings are read from the folder the file is in.
    Str dir = str_from_cstr(path);
    while (dir.len && dir.ptr[dir.len - 1] != '/') dir.len--;
    if (dir.len) dir.len--;
    FileInfo info = os_file_info(path);
    Str json, err = {0};
    if (!info.exists || info.is_dir || info.size > (1 << 20) ||
        !os_read_file(scratch.arena, path, &json)) {
        app_set_status(app, "icon theme \"%.*s\" not found", STR_ARG(name));
    } else {
        app->icon_theme = icon_theme_load(json, str_cstr(scratch.arena, dir), scratch.arena, &err);
        if (err.len) app_set_status(app, "icon theme %.*s: %.*s", STR_ARG(name), STR_ARG(err));
    }
    scratch_end(scratch);
}

static void start_scan(App *app);

// The watchers' copy of the exclusions, replaced whole under the lock.
static void watch_exclude_set(App *app, const char *exclusions) {
    IgnoreSet *set = ignore_new();
    ignore_add(set, S(""), str_from_cstr(exclusions));
    pthread_mutex_lock(&app->watch_lock);
    IgnoreSet *old = app->watch_exclude;
    app->watch_exclude = set;
    pthread_mutex_unlock(&app->watch_lock);
    ignore_free(old);
}

static void load_settings(App *app) {
    char *exclusions = dup_cstr(app->settings.file_scan_exclusions);
    char *inclusions = dup_cstr(app->settings.file_scan_inclusions);
    settings_default(&app->settings);
    registry_reset_options(app->languages); // overrides removed from the file must not linger
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/settings.json",
                                                 STR_ARG(config_dir(scratch.arena))));
    app->settings_mtime = file_mtime(path);
    Str json, err = {0};
    if (os_read_file(scratch.arena, path, &json)) {
        if (!settings_load(&app->settings, json, scratch.arena, &err))
            app_set_status(app, "settings.json: %.*s", STR_ARG(err));
        // "languages": { "c": { "tab_width": 8, "use_tabs": true } }
        const JsonValue *root = json_parse(scratch.arena, json, NULL);
        const JsonValue *langs = json_get(root, "languages");
        for (u32 i = 0; langs && langs->type == JSON_OBJECT && i < langs->member_count; i++) {
            const JsonValue *opts = langs->members[i].value;
            for (u32 k = 0; opts->type == JSON_OBJECT && k < opts->member_count; k++) {
                const JsonValue *v = opts->members[k].value;
                i64 value = v->type == JSON_BOOL ? v->boolean : json_int(v, 0);
                registry_set_option(app->languages, langs->members[i].key, opts->members[k].key,
                                    value);
            }
        }
        if (root) assist_configure(app, root);
        debug_configure(app, root);
        collab_configure(app, root);
        agent_web_configure(app, root);
        agent_configure(app, root);
        agent_context_configure(app, root);
        predict_configure(app, root);
        voice_configure(app, root);
        ext_configure(app, root);
        database_configure(app, root);
    } else {
        assist_configure(app, NULL);
        debug_configure(app, NULL);
        collab_configure(app, NULL);
        agent_web_configure(app, NULL);
        agent_configure(app, NULL);
        agent_context_configure(app, NULL);
        predict_configure(app, NULL);
        voice_configure(app, NULL);
        ext_configure(app, NULL);
        database_configure(app, NULL);
    }
    spell_configure(app);
    python_refresh(app);
    scratch_end(scratch);
    if (app->opt.size_pt > 0) app->settings.font_size = app->opt.size_pt;
    if (app->opt.wrap) app->settings.soft_wrap = true;
    bool excluded = strcmp(exclusions, app->settings.file_scan_exclusions) != 0;
    if (excluded || !app->watch_exclude) watch_exclude_set(app, app->settings.file_scan_exclusions);
    // A project already scanned is scanned again when what it leaves out changes.
    if ((app->project || app->scanning) &&
        (excluded || strcmp(inclusions, app->settings.file_scan_inclusions) != 0))
        start_scan(app);
    free(exclusions);
    free(inclusions);
    telemetry_configure(app);
}

static const char *doc_name(const OpenDoc *od) {
    return od->path ? od->path : od->shared_name ? od->shared_name : "";
}

const Language *app_doc_language(const App *app, const OpenDoc *od) {
    if (od->language_chosen) return od->language;
    const Language *lang = registry_for_path(app->languages, str_from_cstr(doc_name(od)));
    return lang ? lang : od->detected;
}

void app_indent_like(App *app, Tab *t, OpenDoc *od) {
    // The language's conventions win over the general settings.
    u32 indent = app->settings.indent_width, tab = app->settings.tab_width;
    bool use_tabs = app->settings.use_tabs;
    const Language *lang = app_doc_language(app, od);
    if (lang) {
        LanguageSettings ls = language_settings(lang);
        if (ls.indent_width) indent = ls.indent_width;
        if (ls.tab_width) tab = ls.tab_width;
        if (ls.use_tabs >= 0) use_tabs = ls.use_tabs != 0;
    }
    // And an .editorconfig's rules win over both.
    editorconfig_indent(app, od, &indent, &tab, &use_tabs);
    t->view.ec_guide =
        app->settings.show_wrap_guides ? editorconfig_rules(app, od)->max_line_length : 0;
    editor_set_indent(t->ed, indent, use_tabs);
    editor_set_pairs(t->ed, app->settings.auto_close_brackets ? language_pairs(lang) : S(""));
    dmap_set_tab_width(editor_display(t->ed), tab);
    t->view.tab_width = tab;
}

static void tab_apply_settings(App *app, Tab *t) {
    app_indent_like(app, t, t->od);
    t->view.od = t->od;
    t->view.path_skip = (u32)strlen(app->root) + 1;
    t->view.syntax = t->od->syntax;
    editor_set_syntax(t->ed, t->od->syntax);
}

// (Re)creates a document's syntax tree for the language its path names.
static void doc_attach_syntax(App *app, OpenDoc *od) {
    syntax_free(od->syntax);
    // A large file is plain text: no tree, so no colors, folds, outline or language server.
    const Language *lang = od->large & LARGE_FILE_PLAIN ? NULL : app_doc_language(app, od);
    od->syntax = syntax_new(od->doc->buf, app->languages, lang, app->pool);
    od->syntax_seen = 0;
    assist_detach(app, od);
    if (!od->light) assist_attach(app, od);
}

// A file whose name names no language takes the one its first lines name, as they are typed
// too: the syntax tree, the language server and the tabs' settings follow.
static void doc_detect_language(App *app, OpenDoc *od) {
    if (od->language_chosen || od->multi || od->title || od->load || od->light) return;
    const Rope *text = buf_text(od->doc->buf);
    u64 key = (u64)buf_text_edit_count(od->doc->buf) * 2 + 1;
    if (key == od->detected_key) return;
    od->detected_key = key;
    const Language *lang = NULL;
    if (!registry_for_path(app->languages, str_from_cstr(doc_name(od)))) {
        char head[LANGUAGE_CONTENT_BYTES], tail[LANGUAGE_CONTENT_BYTES];
        u32 len = rope_len(text), n = MIN(len, (u32)LANGUAGE_CONTENT_BYTES);
        u32 got_head = rope_read(text, 0, n, head);
        u32 got_tail = rope_read(text, len - n, len, tail);
        lang = registry_for_content(app->languages, (Str){head, got_head}, (Str){tail, got_tail});
    }
    if (lang == od->detected) return;
    od->detected = lang;
    if (od->large & LARGE_FILE_PLAIN) return;
    doc_attach_syntax(app, od);
    app_each_editor_tab(app, tab_apply_settings);
    app->dirty = true;
}

// Colors first; the language server only when it is being worked on.
void app_wake_doc(App *app, OpenDoc *od) {
    bool needed = od->views > 0 || doc_is_dirty(od->doc);
    if (needed) od->light = false;
    od->want_syntax = false;
    if (!od->syntax) {
        doc_attach_syntax(app, od);
    } else if (needed && !od->lsp) {
        assist_attach(app, od);
    }
}

void app_each_editor_tab(App *app, void (*fn)(App *, Tab *)) {
    AppWindow *was = app->win;
    for (usize i = 0; i < app->windows.len; i++) {
        app->win = app->windows.items[i];
        app_each_tab(app, app->win->root_pane, fn);
    }
    app->win = was;
}

void app_each_dock_tab(App *app, void (*fn)(App *, Tab *)) {
    AppWindow *was = app->win;
    for (usize i = 0; i < app->windows.len; i++) {
        app->win = app->windows.items[i];
        app_each_tab(app, app->win->dock, fn);
    }
    app->win = was;
}

static Tab *pane_find_tab(App *app, Pane *p, TabWanted wanted, void *user) {
    if (!p) return NULL;
    if (p->split) {
        Tab *t = pane_find_tab(app, p->a, wanted, user);
        return t ? t : pane_find_tab(app, p->b, wanted, user);
    }
    for (usize i = 0; i < p->tabs.len; i++)
        if (wanted(app, p->tabs.items[i], user)) return p->tabs.items[i];
    return NULL;
}

Tab *app_find_tab(App *app, bool docks, TabWanted wanted, void *user) {
    AppWindow *was = app->win;
    Tab *found = NULL;
    // The window in use first: of two tabs that would do, its own is the one meant.
    for (usize i = 0; i <= app->windows.len && !found; i++) {
        AppWindow *w = i ? app->windows.items[i - 1] : was;
        if (i && w == was) continue;
        app->win = w;
        found = pane_find_tab(app, w->root_pane, wanted, user);
        if (!found && docks) found = pane_find_tab(app, w->dock, wanted, user);
    }
    app->win = was;
    return found;
}

typedef struct DocTabWanted {
    const OpenDoc *od;
    bool text_only;
} DocTabWanted;

static bool tab_shows_doc(App *app, Tab *t, void *user) {
    UNUSED(app);
    const DocTabWanted *want = user;
    return t->od == want->od && (!want->text_only || t->kind == TAB_TEXT);
}

Tab *app_doc_tab(App *app, const OpenDoc *od, bool text_only, bool docks) {
    DocTabWanted want = {od, text_only};
    Tab *active = app_active_tab(app);
    if (active && tab_shows_doc(app, active, &want)) return active;
    return app_find_tab(app, docks, tab_shows_doc, &want);
}

static bool tab_is(App *app, Tab *t, void *user) {
    UNUSED(app);
    return t == user;
}

bool app_tab_open(App *app, const Tab *t, bool docks) {
    return t && app_find_tab(app, docks, tab_is, (void *)(uintptr_t)t) != NULL;
}

static bool pane_holds(const Pane *p, const Tab *t) {
    if (!p) return false;
    if (p->split) return pane_holds(p->a, t) || pane_holds(p->b, t);
    for (usize i = 0; i < p->tabs.len; i++)
        if (p->tabs.items[i] == t) return true;
    return false;
}

AppWindow *app_tab_window(App *app, const Tab *t) {
    for (usize i = 0; i < app->windows.len; i++) {
        AppWindow *w = app->windows.items[i];
        if (pane_holds(w->root_pane, t) || pane_holds(w->dock, t)) return w;
    }
    return NULL;
}

void app_each_tab(App *app, Pane *p, void (*fn)(App *, Tab *)) {
    if (!p) return;
    if (p->split) {
        app_each_tab(app, p->a, fn);
        app_each_tab(app, p->b, fn);
        return;
    }
    for (usize i = 0; i < p->tabs.len; i++) fn(app, p->tabs.items[i]);
}

static void tab_reveal(App *app, Tab *t) {
    UNUSED(app);
    t->view.seen_revision = 0; // makes the view bring its cursor back into sight
}

static void tree_sizes_drop(App *app);

void app_apply_settings(App *app) {
    load_theme(app);
    load_icon_theme(app);
    if (app->win->fonts) app_update_fonts(app);
    // "file_tree": { "sizes" } may have been turned on or off.
    app->win->tree.content_key = 0;
    if (!app->settings.tree_sizes)
        tree_sizes_drop(app);
    else if (app->pool && app->project && !app->tree_sizes.usage)
        tree_sizes_refresh(app);
    app_each_editor_tab(app, tab_apply_settings);
    app_each_editor_tab(app, tab_reveal);
    modal_editing_settings(app);
    app->dirty = true;
}

void app_apply_theme(App *app) {
    load_theme(app);
    load_icon_theme(app);
    // The colors are the process's: the windows of every project draw with them.
    for (usize i = 0; i < app->wye->apps.len; i++) app->wye->apps.items[i]->dirty = true;
}

void app_appearance_changed(App *app) {
    if (app->settings.theme_mode != THEME_MODE_SYSTEM) return;
    load_theme(app);
    app->dirty = true;
}

// --- project ------------------------------------------------------------------

typedef struct ScanJob {
    App *app;
    char *root;
    char **folders; // added to the project
    u32 folder_count;
    char *exclusions, *inclusions; // the settings, copied: they can change while the scan runs
    ProjectSnapshot *snap;
} ScanJob;

static void editorconfig_refresh_tab(App *app, Tab *t) {
    if (t->kind == TAB_TEXT && t->od) app_indent_like(app, t, t->od);
}

// The tabs are set up again when the .editorconfig rules of one of their files changed.
static void editorconfig_refresh(App *app) {
    editorconfig_forget(app);
    bool changed = false;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        EditorConfig before = od->ec;
        changed |= memcmp(&before, editorconfig_rules(app, od), sizeof before) != 0;
    }
    if (changed) app_each_editor_tab(app, editorconfig_refresh_tab);
}

static void scan_done(void *arg) {
    ScanJob *job = arg;
    App *app = job->app;
    app->scanning = false;
    // A guest's tree shows the host's files; its own are kept for later.
    if (job->snap && collab_keep_scan(app, job->snap)) job->snap = NULL;
    if (job->snap && (!app->project || app->project->fingerprint != job->snap->fingerprint)) {
        project_snapshot_free(app->project);
        app->project = job->snap;
        app->win->tree.rows_stamp = 0;
        app->win->picker.seen_edits = (usize)-1; // an open file finder lists the new files
        app->dirty = true;
        // A .editorconfig may have been written, changed or removed by another program.
        editorconfig_refresh(app);
    } else {
        project_snapshot_free(job->snap);
    }
    // What the scan was started for may have changed what the folders weigh.
    tree_sizes_refresh(app);
    free(job->root);
    for (u32 i = 0; i < job->folder_count; i++) free(job->folders[i]);
    free(job->folders);
    free(job->exclusions);
    free(job->inclusions);
    free(job);
}

static void scan_work(void *arg) {
    ScanJob *job = arg;
    u64 started = tel_now();
    job->snap =
        project_scan_folders(job->root, job->folders, job->folder_count,
                             str_from_cstr(job->exclusions), str_from_cstr(job->inclusions));
    tel_record_since(TEL_PROJECT, "scan", started);
    if (job->snap) tel_gauge(TEL_PROJECT, "files", job->snap->file_count);
    pool_post_main(job->app->pool, scan_done, job);
}

static void start_scan(App *app) {
    if (app->no_project) return;
    if (app->scanning) {
        app->rescan_wanted = true;
        return;
    }
    ScanJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    job->app = app;
    job->root = dup_cstr(app->root);
    job->folder_count = app->folder_count;
    job->folders = calloc(MAX(app->folder_count, 1), sizeof *job->folders);
    ASSERT(job->folders);
    for (u32 i = 0; i < app->folder_count; i++) job->folders[i] = dup_cstr(app->folders[i]);
    job->exclusions = dup_cstr(app->settings.file_scan_exclusions);
    job->inclusions = dup_cstr(app->settings.file_scan_inclusions);
    app->scanning = true;
    app->rescan_wanted = false;
    pool_submit_named(app->pool, "Project scan", scan_work, job);
}

void app_rescan(App *app) {
    start_scan(app);
}

// --- sizes in the file tree ----------------------------------------------------------

typedef struct SizesJob {
    App *app;
    DiskRoot *roots;
    u32 count;
    DiskUsage *usage;
} SizesJob;

bool tree_sizes_shown(const App *app) {
    return app->settings.tree_sizes && !app->no_project && !collab_is_guest(app);
}

static void sizes_done(void *arg) {
    SizesJob *job = arg;
    App *app = job->app;
    TreeSizes *ts = &app->tree_sizes;
    ts->scanning = false;
    atomic_store(&ts->cancel, false);
    // A walk of the folder that was open when it started says nothing of another one.
    bool same = !strcmp(job->roots[0].path, app->root);
    if (job->usage && same && tree_sizes_shown(app)) {
        disk_usage_free(ts->usage);
        ts->usage = job->usage;
        job->usage = NULL;
        map_clear(&ts->files);
        u64 total = 0;
        if (ts->announce && disk_usage_folder(ts->usage, S(""), &total)) {
            char size[16];
            disk_size_text(total, size, sizeof size);
            u32 unread = disk_usage_unread(ts->usage);
            if (unread)
                app_set_status(app,
                               "the project takes %s on disk, without %u folder%s that "
                               "cannot be read",
                               size, unread, unread == 1 ? "" : "s");
            else
                app_set_status(app, "the project takes %s on disk", size);
        }
        ts->announce = false;
        app->dirty = true;
    }
    disk_usage_free(job->usage);
    for (u32 i = 0; i < job->count; i++) {
        free((char *)job->roots[i].path);
        free((char *)job->roots[i].prefix);
    }
    free(job->roots);
    free(job);
    if (ts->wanted) tree_sizes_refresh(app);
}

static void sizes_work(void *arg) {
    SizesJob *job = arg;
    u64 started = tel_now();
    job->usage = disk_usage_scan(job->roots, job->count, &job->app->tree_sizes.cancel);
    tel_record_since(TEL_PROJECT, "sizes", started);
    pool_post_main(job->app->pool, sizes_done, job);
}

void tree_sizes_refresh(App *app) {
    TreeSizes *ts = &app->tree_sizes;
    ts->wanted = false;
    if (!tree_sizes_shown(app)) return;
    if (ts->scanning) {
        ts->wanted = true;
        return;
    }
    SizesJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    job->app = app;
    u32 mounts = app->project ? app->project->mount_count : 0;
    job->roots = calloc(mounts + 1, sizeof *job->roots);
    ASSERT(job->roots);
    job->roots[job->count++] = (DiskRoot){dup_cstr(app->root), dup_cstr("")};
    for (u32 i = 0; i < mounts; i++)
        job->roots[job->count++] = (DiskRoot){dup_cstr(app->project->mounts[i].path),
                                              dup_cstr(app->project->mounts[i].name)};
    ts->scanning = true;
    pool_submit_named(app->pool, "File sizes", sizes_work, job);
}

// Forgets the sizes and stops a walk that is still running: its result is dropped.
static void tree_sizes_drop(App *app) {
    TreeSizes *ts = &app->tree_sizes;
    if (ts->scanning) atomic_store(&ts->cancel, true);
    ts->wanted = ts->announce = false;
    disk_usage_free(ts->usage);
    ts->usage = NULL;
    map_free(&ts->files);
}

bool tree_entry_size(App *app, const ProjectEntry *e, u64 *bytes, f32 *share) {
    TreeSizes *ts = &app->tree_sizes;
    *share = -1;
    if (!ts->usage) return false;
    if (e->is_dir) {
        if (!disk_usage_folder(ts->usage, e->path, bytes)) return false;
    } else {
        u64 key = str_hash(e->path);
        if (!map_get(&ts->files, key, bytes)) {
            ArenaMark scratch = scratch_begin(NULL);
            Str abs = project_abs_path(app->project, app->root, scratch.arena, e->path);
            *bytes = os_file_info(str_cstr(scratch.arena, abs)).size;
            scratch_end(scratch);
            map_put(&ts->files, key, *bytes);
        }
    }
    // A folder added to the project is inside no folder of it.
    if (e->mount && e->depth == 0) return true;
    usize slash = e->path.len;
    while (slash > 0 && e->path.ptr[slash - 1] != '/') slash--;
    u64 parent = 0;
    if (disk_usage_folder(ts->usage, (Str){e->path.ptr, slash ? slash - 1 : 0}, &parent) && parent)
        *share = (f32)MIN((f64)*bytes / (f64)parent, 1.0);
    return true;
}

bool tree_row_size(App *app, u32 row, u64 *bytes, f32 *share) {
    const FileTree *t = &app->win->tree;
    u32 first = row < t->row_first.len ? t->row_first.items[row] : t->rows.items[row];
    return tree_entry_size(app, &app->project->entries[first], bytes, share);
}

static void act_toggle_file_sizes(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    app->settings.tree_sizes = !app->settings.tree_sizes;
    app->win->tree.content_key = 0;
    app->dirty = true;
    if (!app->settings.tree_sizes) {
        tree_sizes_drop(app);
        app_set_status(app, "file sizes hidden");
    } else if (!tree_sizes_shown(app)) {
        app_set_status(app, app->no_project ? "no folder is open: there are no sizes to show"
                                            : "sizes are not shown for another person's files");
    } else {
        app->tree_sizes.announce = true;
        tree_sizes_refresh(app);
    }
}

// On a watcher's thread. A change the scan would not show, such as one in .git or
// a .DS_Store, does not start a scan, but git is still asked again: a commit
// made in a terminal changes only .git.
static void on_fs_change(void *user, const char *const *paths, u32 count) {
    App *app = user;
    bool shown = count == 0;
    pthread_mutex_lock(&app->watch_lock);
    for (u32 i = 0; i < count && !shown; i++)
        shown = !app->watch_exclude ||
                !ignore_match_within(app->watch_exclude, str_from_cstr(paths[i]));
    pthread_mutex_unlock(&app->watch_lock);
    atomic_store(shown ? &app->fs_changed : &app->git_changed, true);
    platform_wake();
}

// The project's own folder: its changes also go to the language servers.
static void on_root_change(void *user, const char *const *paths, u32 count) {
    lspx_paths_changed(user, paths, count);
    on_fs_change(user, paths, count);
}

// --- folders added to the project ----------------------------------------------

static void folders_free(App *app) {
    for (u32 i = 0; i < app->folder_count; i++) {
        if (app->folder_watchers) watch_stop(app->folder_watchers[i]);
        free(app->folders[i]);
    }
    free(app->folders);
    free(app->folder_watchers);
    app->folders = NULL;
    app->folder_watchers = NULL;
    app->folder_count = 0;
}

static void folder_push(App *app, const char *path, bool watch) {
    u32 n = app->folder_count + 1;
    app->folders = realloc(app->folders, n * sizeof *app->folders);
    app->folder_watchers = realloc(app->folder_watchers, n * sizeof *app->folder_watchers);
    ASSERT(app->folders && app->folder_watchers);
    app->folders[n - 1] = dup_cstr(path);
    app->folder_watchers[n - 1] = watch ? watch_start(path, on_fs_change, app) : NULL;
    app->folder_count = n;
}

static bool inside(const char *path, const char *folder) {
    usize n = strlen(folder);
    return !strncmp(path, folder, n) && (path[n] == '/' || (n == 1 && folder[0] == '/'));
}

// "Add Folder to Project": the folder shows in the file tree next
// to the project's own, and file finding and project search cover it too.
void app_add_folder(App *app, const char *path) {
    char resolved[PATH_MAX];
    if (app->no_project) {
        app_set_status(app, "open a folder first");
        return;
    }
    if (!realpath(path, resolved) || !os_file_info(resolved).is_dir) {
        app_set_status(app, "%s is not a folder", path);
        return;
    }
    const char *why = NULL;
    if (!strcmp(resolved, app->root) || inside(resolved, app->root))
        why = "is already in the project";
    else if (inside(app->root, resolved))
        why = "holds the project folder";
    for (u32 i = 0; i < app->folder_count && !why; i++)
        if (!strcmp(resolved, app->folders[i]) || inside(resolved, app->folders[i]))
            why = "is already in the project";
        else if (inside(app->folders[i], resolved))
            why = "holds a folder of the project";
    if (!why && app->folder_count >= 64) why = "cannot be added: 64 folders at most";
    if (why) {
        app_set_status(app, "%s %s", resolved, why);
        return;
    }
    folder_push(app, resolved, true);
    start_scan(app);
    app_save_session(app);
    app_set_status(app, "added %s to the project", resolved);
    app->dirty = true;
}

// The added folder the file tree's selection is in; the only one when there
// is a single one.
static i32 folder_selected(App *app) {
    FileTree *t = &app->win->tree;
    if (app->project) {
        tree_rows(app);
        if (!t->at_root && t->selected < t->rows.len) {
            u16 m = app->project->entries[t->rows.items[t->selected]].mount;
            if (m && m <= app->project->mount_count) {
                const char *path = app->project->mounts[m - 1].path;
                for (u32 i = 0; i < app->folder_count; i++)
                    if (!strcmp(app->folders[i], path)) return (i32)i;
            }
        }
    }
    return app->folder_count == 1 ? 0 : -1;
}

bool app_folder_selected(App *app) {
    return folder_selected(app) >= 0;
}

const char *app_folder_of(const App *app, const char *abs) {
    if (!abs || app->no_project || !app->root) return NULL;
    for (u32 i = 0; i < app->folder_count; i++)
        if (!strcmp(abs, app->folders[i]) || inside(abs, app->folders[i])) return app->folders[i];
    return !strcmp(abs, app->root) || inside(abs, app->root) ? app->root : NULL;
}

const char *app_tree_folder(App *app) {
    if (!app->win || !app->project || app->no_project) return NULL;
    FileTree *t = &app->win->tree;
    if (t->at_root) return app->root;
    tree_rows(app);
    if (t->selected >= t->rows.len) return NULL;
    u16 m = app->project->entries[t->rows.items[t->selected]].mount;
    if (!m || m > app->project->mount_count) return app->root;
    // A folder taken out of the project is still in the snapshot until the scan ends.
    return app_folder_of(app, app->project->mounts[m - 1].path);
}

static void remove_folder(App *app, u32 i) {
    char *path = app->folders[i];
    watch_stop(app->folder_watchers[i]);
    for (u32 j = i + 1; j < app->folder_count; j++) {
        app->folders[j - 1] = app->folders[j];
        app->folder_watchers[j - 1] = app->folder_watchers[j];
    }
    app->folder_count--;
    app->win->tree.selected = 0;
    start_scan(app);
    app_save_session(app);
    app_set_status(app, "removed %s from the project (nothing was deleted)", path);
    free(path);
    app->dirty = true;
}

static void act_folders(App *app, int what, int b) {
    UNUSED(b);
    if (what == 0) {
        if (app->no_project) {
            app_set_status(app, "open a folder first");
            return;
        }
        app->adding_folder = true;
        const char *home = getenv("HOME");
        window_open_dialog(app->win->window, true, home && *home ? home : app->root);
        return;
    }
    i32 i = folder_selected(app);
    if (i < 0) {
        app_set_status(app, app->folder_count
                                ? "select a folder added to the project in the file tree"
                                : "no folder was added to the project");
        return;
    }
    remove_folder(app, (u32)i);
}

// --- documents and tabs ---------------------------------------------------------

static Pane *pane_new(Pane *parent) {
    Pane *p = calloc(1, sizeof *p);
    ASSERT(p);
    p->parent = parent;
    p->ratio = 0.5f;
    return p;
}

static void peer_stop(App *app) {
    if (!app->peer.buf) return;
    buf_set_op_listener(app->peer.od->doc->buf, NULL, NULL);
    buf_free(app->peer.buf);
    memset(&app->peer, 0, sizeof app->peer);
}

static void share_stop(App *app) {
    share_free(app->share);
    app->share = NULL;
    app->share_od = NULL;
}

// A guest's copy belongs to the host, who saves it.
static bool needs_saving(const OpenDoc *od) {
    if (od->hex) return hex_view_modified(od);
    return !od->title && doc_is_dirty(od->doc) && !(od->shared_name && !od->path);
}

bool app_needs_saving(const OpenDoc *od) {
    return needs_saving(od);
}

// Whether leaving the project would lose the document's changes: with hot exit they are kept
// for the next start, and nothing is asked about them.
static bool lost_on_exit(const App *app, const OpenDoc *od) {
    return needs_saving(od) && !hot_exit_keeps(app, od);
}

// For the mark on a tab: excerpts are unsaved when one of their files is.
bool app_is_dirty(const OpenDoc *od) {
    bool on_host;
    if (collab_remote_dirty(od, &on_host)) return on_host;
    for (usize i = 0; i < od->sources.len; i++)
        if (needs_saving(od->sources.items[i])) return true;
    if (od->hex) return hex_view_modified(od);
    return !od->title && doc_is_dirty(od->doc);
}

void app_drop_doc(App *app, OpenDoc *od) {
    // A question about saving it has nothing left to answer for.
    for (usize i = 0; i < app->windows.len; i++)
        if (app->windows.items[i]->asked.save_od == od) app->windows.items[i]->asked.save_od = NULL;
    localhist_doc_dropped(app, od); // while the buffer and its history are there
    hot_exit_doc_dropped(app, od);
    collab_doc_dropped(app, od);
    database_doc_dropped(app, od);
    if (app->peer.od == od) peer_stop(app);
    if (app->share_od == od) share_stop(app);
    assist_detach(app, od);
    assist_doc_dropped(app, od);
    debug_doc_dropped(app, od);
    bookmarks_doc_dropped(app, od);
    coverage_doc_dropped(app, od);
    review_doc_free(app, od); // reads the documents it shows: before they are let go
    compare_doc_free(app, od);
    if (od->multi) multi_release(app, od);
    git_doc_free(od);
    if (app->git.log_doc == od) app->git.log_doc = NULL;
    git_doc_closing(app, od);
    hosting_doc_closing(app, od);
    array_free(&od->conflicts);
    for (usize i = 0; i < app->docs.len; i++) {
        if (app->docs.items[i] == od) {
            array_remove(&app->docs, i);
            break;
        }
    }
    outline_doc_free(od);
    refactor_doc_free(od);
    hex_view_free(od);
    syntax_free(od->syntax);
    doc_load_free(od->load); // stops a load still running; it frees what it read
    doc_free(od->doc);
    free(od->path);
    free(od->shared_name);
    free(od->title);
    free(od);
}

static void doc_release(App *app, OpenDoc *od) {
    if (--od->views == 0 && od->refs == 0) app_drop_doc(app, od);
}

// The tab a question about closing is open on. Tabs move and close while it waits, so it is
// looked for again when the answer comes.

static void tab_free(App *app, Tab *t) {
    if (app->win->drag_tab == t) app->win->drag_tab = NULL;
    // A tab closed while it is dragged (its shell ended) is not drawn under the pointer after.
    if (app->win->tab_drag.tab == t) memset(&app->win->tab_drag, 0, sizeof app->win->tab_drag);
    if (app->win->asked.close_tab == t) app->win->asked.close_tab = NULL;
    if (app->win->bars.what == t) app->win->bars.what = NULL;
    assist_tab_closed(app, t);
    markdown_view_free(t);
    pcb_tab_free(app, t);
    mesh_tab_free(app, t);
    terminal_free(t);
    grid_free(app, t);
    containers_tab_free(app, t);
    kube_tab_free(app, t);
    stats_tab_free(app, t);
    agent_browser_tab_free(app, t);
    settings_view_tab_free(app, t);
    notebook_tab_free(app, t);
    merge_tab_free(app, t);
    if (app->modal.tab == t) app->modal.tab = NULL;
    modal_editing_tab_free(t);
    free(t->view.runs);
    free(t->view.bands);
    editor_free(t->ed);
    doc_release(app, t->od);
    free(t);
}

static Tab *tab_new(App *app, OpenDoc *od) {
    Tab *t = calloc(1, sizeof *t);
    ASSERT(t);
    t->od = od;
    od->views++;
    if (od->light) app_wake_doc(app, od);
    if (od->path && preview_is_image(od->path)) t->kind = TAB_IMAGE;
    if (od->binary && preview_is_mesh(od)) t->kind = TAB_IMAGE; // the model is all there is
    if (od->path && notebook_is_path(od->path) && !od->multi) t->kind = TAB_NOTEBOOK;
    t->ed = editor_new(od->doc->buf);
    eview_init(app, &t->view, t->ed);
    t->view.wrap = app->settings.soft_wrap;
    tab_apply_settings(app, t);
    if (od->path && !od->multi && sheet_is_workbook(od->path)) sheet_view_attach(app, t);
    return t;
}

static void find_reset(App *app) {
    app->win->find.open = false;
    if (app->win->focus == FOCUS_FIND || app->win->focus == FOCUS_REPLACE)
        app->win->focus = FOCUS_EDITOR;
}

static bool in_tree(const Pane *root, const Pane *p) {
    return root && (root == p || (root->split && (in_tree(root->a, p) || in_tree(root->b, p))));
}

void app_leave_dock(App *app) {
    if (app->win->active_pane != app->win->dock) return;
    Pane *p = in_tree(app->win->root_pane, app->win->last_pane) ? app->win->last_pane
                                                                : app->win->root_pane;
    while (p->split) p = p->a;
    app_activate(app, p, p->active);
}

void app_activate(App *app, Pane *pane, u32 tab_index) {
    if (pane != app->win->dock) app->win->last_pane = pane;
    Tab *before = app_active_tab(app);
    app->win->active_pane = pane;
    if (pane->tabs.len) pane->active = MIN(tab_index, (u32)pane->tabs.len - 1);
    Tab *now = app_active_tab(app);
    if (before != now) {
        assist_close(app);
        if (before && before->kind == TAB_TERMINAL)
            terminal_find(before, S(""), 0, false, NULL);
        else if (before && !before->od->search_results)
            editor_find_set(before->ed, S(""), 0, NULL);
        find_reset(app);
    }
    if (app->win->focus != FOCUS_EDITOR && app->win->focus != FOCUS_PICKER &&
        app->win->focus != FOCUS_FIND && app->win->focus != FOCUS_REPLACE)
        app->win->focus = FOCUS_EDITOR;
    app->dirty = true;
}

OpenDoc *app_find_doc(App *app, const char *abs) {
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i]->path && !strcmp(app->docs.items[i]->path, abs))
            return app->docs.items[i];
    return NULL;
}

// Absolute path of a file that may not exist yet. Relative paths are taken
// from the project root.
static char *absolute_path(App *app, const char *path) {
    char resolved[PATH_MAX];
    ArenaMark scratch = scratch_begin(NULL);
    Str full = project_abs_path(app->project, app->root, scratch.arena, str_from_cstr(path));
    char *out;
    if (realpath(str_cstr(scratch.arena, full), resolved))
        out = dup_cstr(resolved);
    else
        out = dup_cstr(str_cstr(scratch.arena, full));
    scratch_end(scratch);
    return out;
}

char *app_absolute_path(App *app, const char *path) {
    return absolute_path(app, path);
}

// A document of a file of `bytes` bytes, still to be read by `load` when there is one.
static OpenDoc *doc_add_file(App *app, Document *doc, char *path, u64 bytes, DocLoad *load) {
    OpenDoc *od = calloc(1, sizeof *od);
    ASSERT(od);
    od->app = app;
    od->doc = doc;
    od->path = path;
    od->load = load;
    large_doc_added(app, od, bytes);
    doc_attach_syntax(app, od);
    array_push(&app->docs, od);
    return od;
}

static OpenDoc *doc_add(App *app, Document *doc, char *path) {
    return doc_add_file(app, doc, path, buf_len(doc->buf), NULL);
}

OpenDoc *app_add_virtual(App *app, Document *doc, const char *title) {
    OpenDoc *od = doc_add(app, doc, NULL);
    od->title = dup_cstr(title);
    return od;
}

OpenDoc *app_add_revision(App *app, Str text, const char *title, const char *like_path) {
    Document *doc = doc_new(1);
    buf_free(doc->buf);
    doc->buf = buf_new(1, text);
    OpenDoc *od = calloc(1, sizeof *od);
    ASSERT(od);
    od->app = app;
    od->doc = doc;
    od->title = dup_cstr(title);
    od->light = true; // colors, never a language server
    od->language_chosen = true;
    od->language = registry_for_path(app->languages, str_from_cstr(like_path));
    doc_attach_syntax(app, od);
    array_push(&app->docs, od);
    return od;
}

OpenDoc *app_adopt_doc(App *app, Document *doc) {
    OpenDoc *od = calloc(1, sizeof *od);
    ASSERT(od);
    od->app = app;
    od->doc = doc;
    od->path = dup_cstr(doc->path);
    od->light = true;
    large_doc_added(app, od, buf_len(doc->buf));
    array_push(&app->docs, od);
    return od;
}

// A file read as the settings say bytes of no known encoding are.
static Document *app_doc_open(App *app, const char *abs) {
    return doc_open_as(1, abs, (Encoding)app->settings.fallback_encoding);
}

OpenDoc *app_load_light(App *app, const char *path) {
    char *abs = absolute_path(app, path);
    OpenDoc *od = app_find_doc(app, abs);
    Document *doc = od || preview_is_binary(abs) ? NULL : app_doc_open(app, abs);
    free(abs);
    return doc ? app_adopt_doc(app, doc) : od;
}

Tab *app_dock_tab(App *app, OpenDoc *od) {
    Tab *t = tab_new(app, od);
    array_push(&app->win->dock->tabs, t);
    app->win->dock_visible = true;
    app_activate(app, app->win->dock, (u32)app->win->dock->tabs.len - 1);
    return t;
}

Tab *app_show_doc(App *app, OpenDoc *od) {
    app_leave_dock(app);
    Tab *t = tab_new(app, od);
    array_push(&app->win->active_pane->tabs, t);
    app_activate(app, app->win->active_pane, (u32)app->win->active_pane->tabs.len - 1);
    app->win->focus = FOCUS_EDITOR;
    return t;
}

OpenDoc *app_load_doc(App *app, const char *path) {
    char *abs = absolute_path(app, path);
    OpenDoc *od = app_find_doc(app, abs);
    Document *doc = od || preview_is_binary(abs) ? NULL : app_doc_open(app, abs);
    localhist_restore_undo(app, doc);
    if (doc) return doc_add(app, doc, abs);
    free(abs);
    return od;
}

Tab *app_view_of(App *app, OpenDoc *od) {
    Tab *view = app_doc_tab(app, od, true, false);
    if (!view) {
        view = tab_new(app, od);
        array_push(&app->win->active_pane->tabs, view);
    }
    return view;
}

static Tab *view_if_any(App *app, OpenDoc *od) {
    return app_doc_tab(app, od, true, false);
}

void app_edit_doc(App *app, OpenDoc *od, const Replacement *edits, u32 count) {
    Tab *t = view_if_any(app, od);
    if (t) {
        editor_apply(t->ed, edits, count);
        return;
    }
    Buffer *b = od->doc->buf;
    buf_merge_next_transaction(b, false);
    buf_transaction_begin(b);
    for (u32 i = count; i-- > 0;) buf_edit(b, edits[i].start, edits[i].end, edits[i].text);
    buf_transaction_end(b);
}

void app_undo_doc(App *app, OpenDoc *od, bool redo) {
    Tab *t = view_if_any(app, od);
    if (t && redo)
        editor_redo(t->ed);
    else if (t)
        editor_undo(t->ed);
    else if (redo)
        buf_redo(od->doc->buf);
    else
        buf_undo(od->doc->buf);
}

static Pane *pane_of(Pane *p, const Tab *t, u32 *index) {
    if (p->split) {
        Pane *a = pane_of(p->a, t, index);
        return a ? a : pane_of(p->b, t, index);
    }
    for (usize i = 0; i < p->tabs.len; i++) {
        if (p->tabs.items[i] != t) continue;
        *index = (u32)i;
        return p;
    }
    return NULL;
}

void app_reveal_tab(App *app, Tab *t) {
    u32 i;
    Pane *p = pane_of(app->win->root_pane, t, &i);
    if (p) app_activate(app, p, i);
}

void app_keep_dirty(App *app, OpenDoc *od) {
    for (usize i = 0; i < od->sources.len; i++) {
        OpenDoc *s = od->sources.items[i];
        if (s->views == 0 && s->refs == 1 && needs_saving(s)) app_view_of(app, s);
    }
}

Tab *app_open_as_preview(App *app, const char *path) {
    if (!app->settings.preview_tabs) return app_open_path(app, path);
    app_leave_dock(app);
    Pane *pane = app->win->active_pane;
    // Whether the pane shows the file already, and in front: an empty tab that the file
    // takes over does not count.
    char *abs = absolute_path(app, path);
    bool was_open = false, was_front = false;
    for (usize i = 0; i < pane->tabs.len; i++) {
        const char *shown = pane->tabs.items[i]->od->path;
        if (!shown || strcmp(shown, abs) != 0) continue;
        was_open = true;
        was_front = i == pane->active;
    }
    free(abs);
    Tab *t = app_open_path(app, path);
    if (!t || app->win->active_pane != pane) return t;
    if (was_open) {
        // In front as a preview, and asked for again: it stays.
        if (was_front) t->preview = false;
        return t;
    }
    t->preview = true;
    // The pane's other preview makes room, unless it was edited since: that one is kept.
    for (usize i = 0; i < pane->tabs.len; i++) {
        Tab *other = pane->tabs.items[i];
        if (other == t || !other->preview) continue;
        other->preview = false;
        if (app_is_dirty(other->od)) continue;
        app_close_tab(app, pane, (u32)i, true);
        break;
    }
    app_reveal_tab(app, t);
    return t;
}

Tab *app_open_path(App *app, const char *path) {
    app_leave_dock(app);
    Tab *shared;
    if (collab_open_path(app, path, &shared)) return shared; // a file of the host
    char *abs = absolute_path(app, path);
    Pane *pane = app->win->active_pane;
    // Already shown in this pane: switch to it.
    for (usize i = 0; i < pane->tabs.len; i++) {
        if (pane->tabs.items[i]->od->path && !strcmp(pane->tabs.items[i]->od->path, abs)) {
            free(abs);
            app_activate(app, pane, (u32)i);
            return pane->tabs.items[i];
        }
    }
    // One buffer per file: another tab on the same file shares its document.
    OpenDoc *od = app_find_doc(app, abs);
    if (!od) {
        FileInfo info = os_file_info(abs);
        if (info.exists && info.is_dir) {
            app_set_status(app, "%s is a folder", path);
            free(abs);
            return NULL;
        }
        if (info.exists && info.size >= UINT32_MAX) {
            app_set_status(app, "cannot open %s: it is %.1f GB, and files of 4 GB or more cannot",
                           path, (double)info.size / (1024.0 * 1024 * 1024));
            free(abs);
            return NULL;
        }
        // An image, a workbook or a binary model is never read as text: its document stays
        // empty, and has no path, so nothing can be saved over the file. A large file is read
        // on the thread pool while its tab shows how far it got.
        DocLoad *load = NULL;
        Document *doc;
        bool binary = info.exists && preview_is_binary(abs);
        if (binary)
            doc = doc_new(1);
        else if (!info.exists || !(doc = large_doc_new(app, abs, info, &load)))
            doc = app_doc_open(app, abs);
        if (!doc && errno == ENOENT) {
            // A new file: start empty and create it on the first save.
            doc = doc_new(1);
            doc->path = dup_cstr(abs);
            app_set_status(app, "new file %s", path);
        }
        if (!doc) {
            app_set_status(app, "cannot open %s: %s", path, strerror(errno));
            free(abs);
            return NULL;
        }
        // A file still being read has no text yet: neither the unsaved text kept for it (hot
        // exit) nor its kept undo would match it. Before anything holds the buffer.
        bool unsaved = !load && hot_exit_doc_opened(app, doc, abs);
        if (!load && !unsaved) localhist_restore_undo(app, doc);
        od = doc_add_file(app, doc, abs, load ? info.size : buf_len(doc->buf), load);
        od->binary = binary;
        if (unsaved) hot_exit_adopted(od);
        localhist_record(app, od, "Opened");
    } else {
        free(abs);
    }
    Tab *t = tab_new(app, od);
    // Replace a pristine untitled tab instead of leaving it behind.
    Tab *cur = app_active_tab(app);
    if (cur && !cur->od->path && cur->od->views == 1 && buf_len(cur->od->doc->buf) == 0 &&
        !buf_can_undo(cur->od->doc->buf)) {
        pane->tabs.items[pane->active] = t;
        tab_free(app, cur);
    } else {
        array_push(&pane->tabs, t);
        pane->active = (u32)pane->tabs.len - 1;
    }
    app_activate(app, pane, pane->active);
    return t;
}

Tab *app_new_untitled(App *app, Str text) {
    app_leave_dock(app);
    Document *doc = doc_new(1);
    if (text.len) {
        buf_free(doc->buf);
        doc->buf = buf_new(1, text);
    }
    OpenDoc *od = doc_add(app, doc, NULL);
    app->untitled_count++;
    Tab *t = tab_new(app, od);
    array_push(&app->win->active_pane->tabs, t);
    app_activate(app, app->win->active_pane, (u32)app->win->active_pane->tabs.len - 1);
    return t;
}

static Tab *new_untitled(App *app) {
    return app_new_untitled(app, S(""));
}

// Removes an empty pane from the tree: its sibling takes the parent's place.
static void pane_collapse(App *app, Pane *p) {
    Pane *parent = p->parent;
    if (!parent) return; // the root pane may be empty
    Pane *sibling = parent->a == p ? parent->b : parent->a;
    Pane *grand = parent->parent;
    sibling->parent = grand;
    if (!grand)
        app->win->root_pane = sibling;
    else if (grand->a == parent)
        grand->a = sibling;
    else
        grand->b = sibling;
    if (app->win->zoom.pane == p || app->win->zoom.pane == parent) app->win->zoom.pane = NULL;
    array_free(&p->tabs);
    array_free(&p->tab_rects);
    array_free(&p->crumb_items);
    free(p);
    array_free(&parent->tab_rects);
    array_free(&parent->crumb_items);
    free(parent);
    Pane *leaf = sibling;
    while (leaf->split) leaf = leaf->a;
    if (app->win->active_pane != app->win->dock) app->win->active_pane = leaf;
    app->win->last_pane = leaf;
    if (app->win->drag_divider) app->win->drag_divider = NULL;
    memset(&app->win->tab_drag, 0, sizeof app->win->tab_drag);
}

static void picker_choice(App *app, const char *title, const char *const *choices, u32 count,
                          PickAccept accept);

static Pane *close_place(App *app, u32 *index) {
    if (!app->win->asked.close_tab) return NULL;
    Pane *pane = pane_of(app->win->root_pane, app->win->asked.close_tab, index);
    if (!pane && app->win->dock) pane = pane_of(app->win->dock, app->win->asked.close_tab, index);
    return pane;
}

// Files that would go with these excerpts, changes and all.
static u32 orphans(const OpenDoc *od) {
    u32 n = 0;
    for (usize i = 0; i < od->sources.len; i++) {
        const OpenDoc *s = od->sources.items[i];
        n += s->views == 0 && s->refs == 1 && needs_saving(s);
    }
    return n;
}

static void close_excerpts_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    u32 index;
    Pane *pane = close_place(app, &index);
    if (item->ref == 2 || !pane) return;
    OpenDoc *od = pane->tabs.items[index]->od;
    for (usize i = 0; item->ref == 0 && i < od->sources.len; i++)
        if (needs_saving(od->sources.items[i]) && !app_save_now(app, od->sources.items[i])) return;
    app_close_tab(app, pane, index, true);
}

static void close_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    u32 index;
    Pane *pane = close_place(app, &index);
    if (!pane) return;
    Tab *t = pane->tabs.items[index];
    if (item->ref == 0) {
        if (!t->od->path && !t->od->hex) {
            app_set_status(app, "not saved: use Save As first");
            return;
        }
        if (!app_save_now(app, t->od)) return; // the status bar says why
        app_close_tab(app, pane, index, true);
    } else if (item->ref == 1) {
        app_close_tab(app, pane, index, true);
    }
}

void app_close_tab(App *app, Pane *pane, u32 index, bool force) {
    if (index >= pane->tabs.len) return;
    Tab *t = pane->tabs.items[index];
    // A save still waiting for the formatter must not be lost.
    if (t->od->format_deadline_ns) app_save_now(app, t->od);
    u32 lost = !force && t->od->views == 1 ? orphans(t->od) : 0;
    if (lost) {
        static const char *const answers[] = {"Save all and close", "Discard changes", "Cancel"};
        app->win->asked.close_tab = t;
        char what[96];
        snprintf(what, sizeof what, "%u file%s unsaved changes", lost,
                 lost == 1 ? " has" : "s have");
        picker_choice(app, what, answers, 3, close_excerpts_answer);
        return;
    }
    if (!force && t->od->views == 1 && t->od->refs == 0 && needs_saving(t->od)) {
        static const char *const choices[] = {"Save and close", "Discard changes", "Cancel"};
        app->win->asked.close_tab = t;
        ArenaMark scratch = scratch_begin(NULL);
        Str name = base_name(app_display_path(app, t->od, scratch.arena));
        char title[160];
        snprintf(title, sizeof title, "%.*s has unsaved changes", STR_ARG(name));
        scratch_end(scratch);
        picker_choice(app, title, choices, 3, close_answer);
        return;
    }
    bool was_active_pane = pane == app->win->active_pane;
    if (was_active_pane) find_reset(app);
    array_remove(&pane->tabs, index);
    tab_free(app, t);
    // The tab in front stays in front when one before it goes.
    if (index < pane->active || (pane->active >= pane->tabs.len && pane->active > 0))
        pane->active--;
    if (pane->tabs.len == 0 && pane == app->win->dock) {
        app->win->dock_visible = false;
        app_leave_dock(app);
    } else if (pane->tabs.len == 0) {
        pane_collapse(app, pane);
    }
    app->dirty = true;
}

bool app_close_view(App *app, Tab *t) {
    u32 index;
    Pane *p = pane_of(app->win->root_pane, t, &index);
    if (!p && app->win->dock) p = pane_of(app->win->dock, t, &index);
    if (!p) return false;
    app_close_tab(app, p, index, true);
    return true;
}

Tab *app_open_path_at(App *app, const char *path, u32 line, u32 col) {
    Tab *t = app_open_path(app, path);
    if (!t) return NULL;
    if (line > 1 && t->od->load) t->load_line = line;
    if (line > 0 && t->ed) {
        TextPoint at = {line - 1, col > 0 ? col - 1 : 0};
        editor_set_cursor(t->ed, rope_point_to_offset(buf_text(t->od->doc->buf), at));
    }
    app->win->focus = FOCUS_EDITOR;
    return t;
}

// --- demo peer ----------------------------------------------------------------
// A second replica living in the same process, to exercise collaboration
// (remote edits and selections) before there is a network.

static void to_peer(void *user, const Operation *op) {
    buf_apply(((App *)user)->peer.buf, op);
}

static void from_peer(void *user, const Operation *op) {
    App *app = user;
    buf_apply(app->peer.od->doc->buf, op);
    app->dirty = true;
}

static void peer_start(App *app, Tab *t) {
    Buffer *main_buf = t->od->doc->buf;
    ArenaMark scratch = scratch_begin(NULL);
    app->peer.buf = buf_new(2, rope_to_str(buf_text(main_buf), scratch.arena));
    scratch_end(scratch);
    app->peer.od = t->od;
    app->peer.rng = 7;
    app->peer.pos = buf_len(main_buf) / 3;
    buf_set_op_listener(main_buf, to_peer, app);
    buf_set_op_listener(app->peer.buf, from_peer, app);
    editor_set_publish_selections(t->ed, true);
}

static u32 peer_random(DemoPeer *p, u32 n) {
    p->rng = p->rng * 6364136223846793005ull + 1442695040888963407ull;
    return (u32)(p->rng >> 33) % n;
}

static void peer_step(App *app) {
    static const char *const words[] = {"peer ", "edit ", "// hello\n", "x", "collab "};
    DemoPeer *p = &app->peer;
    Buffer *b = p->buf;
    p->pos = MIN(p->pos, buf_len(b));
    u32 action = peer_random(p, 6);
    if (action < 3) {
        Str w = str_from_cstr(words[peer_random(p, ARRAY_LEN(words))]);
        buf_edit(b, p->pos, p->pos, w);
        p->pos += (u32)w.len;
    } else if (action == 3 && p->pos > 4) {
        buf_edit(b, p->pos - 3, p->pos, S(""));
        p->pos -= 3;
    } else {
        i32 jump = (i32)peer_random(p, 400) - 200;
        p->pos = (u32)CLAMP((i32)p->pos + jump, 0, (i32)buf_len(b));
        p->pos = rope_clip(buf_text(b), p->pos, false);
    }
    u32 end = rope_clip(buf_text(b), MIN(buf_len(b), p->pos + (action == 5 ? 12 : 0)), false);
    Selection sel = {buf_anchor_at(b, p->pos, BIAS_RIGHT), buf_anchor_at(b, end, BIAS_LEFT), 0};
    buf_set_selections(b, &sel, 1);
}

// --- picker -------------------------------------------------------------------

// Typed or pasted into the password field.
static void secret_type(App *app, Str s) {
    Picker *p = &app->win->picker;
    for (usize i = 0; i < s.len && p->secret_len < sizeof p->secret - 1; i++)
        if ((u8)s.ptr[i] >= 0x20 && s.ptr[i] != 0x7f) p->secret[p->secret_len++] = s.ptr[i];
    app->dirty = true;
}

static void picker_init(App *app) {
    Picker *p = &app->win->picker;
    if (p->query) return;
    p->buf = buf_new(1, S(""));
    p->query = editor_new(p->buf);
}

void picker_open(App *app, PickerKind kind, const char *title, PickAccept accept) {
    picker_init(app);
    Picker *p = &app->win->picker;
    if (!p->open)
        p->return_focus = app->win->focus == FOCUS_PICKER ? FOCUS_EDITOR : app->win->focus;
    crypto_wipe(p->secret, sizeof p->secret);
    p->secret_len = 0;
    p->open = true;
    p->kind = kind;
    p->accept = accept;
    p->free_text = false;
    p->preselect = 0;
    p->two_lines = false;
    p->tab_count = p->tab = 0;
    p->on_tab = NULL;
    p->header[0] = p->create_hint[0] = 0;
    p->anchor = (RectF){0};
    p->color.on = false;
    array_clear(&p->items);
    p->selected = p->first_visible = 0;
    snprintf(p->title, sizeof p->title, "%s", title);
    editor_select_all(p->query);
    editor_insert(p->query, S(""));
    p->seen_edits = (usize)-1; // forces the list to be built
    app->win->focus = FOCUS_PICKER;
    app->dirty = true;
}

void picker_close(App *app) {
    Picker *p = &app->win->picker;
    if (!p->open) return;
    p->open = false;
    crypto_wipe(p->secret, sizeof p->secret);
    p->secret_len = 0;
    app->win->focus = p->return_focus;
    if (app->win->focus == FOCUS_PICKER) app->win->focus = FOCUS_EDITOR;
    app->dirty = true;
}

static int item_cmp(const void *a_, const void *b_) {
    const PickItem *a = a_, *b = b_;
    if (a->score != b->score) return a->score > b->score ? -1 : 1;
    return strcmp(a->label, b->label);
}

static void action_title(const char *name, char *out, usize cap);

// Rebuilds the list for the current query.
static void picker_refresh(App *app) {
    Picker *p = &app->win->picker;
    p->seen_edits = buf_text_edit_count(p->buf);
    if (p->kind == PICK_CHOICE || p->kind == PICK_INPUT || p->kind == PICK_SECRET) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str query = rope_to_str(buf_text(p->buf), scratch.arena);
    array_clear(&p->items);
    p->selected = p->first_visible = 0;
    if (p->kind == PICK_PROJECT_SYMBOLS) {
        assist_project_symbols(app, query);
        scratch_end(scratch);
        return;
    }
    if (p->kind == PICK_LIST) {
        for (usize i = 0; i < p->all.len; i++) {
            PickItem item = p->all.items[i];
            if (fuzzy_find(query, str_from_cstr(item.label), &item.score))
                array_push(&p->items, item);
        }
    } else if (p->kind == PICK_SYMBOLS) {
        Tab *tab = app_active_tab(app);
        Outline outline = {0};
        if (tab) {
            syntax_update(tab->od->syntax);
            syntax_outline(tab->od->syntax, scratch.arena, &outline);
        }
        for (usize i = 0; i < outline.len; i++) {
            const OutlineItem *it = &outline.items[i];
            PickItem item = {.ref = it->offset};
            if (!fuzzy_find(query, it->name, &item.score)) continue;
            // Nesting shows as indentation while the list is in document order.
            snprintf(item.label, sizeof item.label, "%*s%.*s", query.len ? 0 : (int)it->depth * 2,
                     "", STR_ARG(it->name));
            snprintf(item.detail, sizeof item.detail, "%u", it->row + 1);
            array_push(&p->items, item);
        }
        array_free(&outline);
    } else if (p->kind == PICK_COMMANDS) {
        for (u32 i = 0; i < app_action_count(); i++) {
            PickItem item = {.ref = i};
            action_title(app_action_name(i), item.label, sizeof item.label);
            if (!fuzzy_find(query, str_from_cstr(item.label), &item.score)) continue;
            const char *keys = app_binding_for(app, app_action_name(i));
            snprintf(item.detail, sizeof item.detail, "%s", keys ? keys : "");
            array_push(&p->items, item);
        }
        // The commands of extensions, by their titles, after the built-in ones.
        ExtCommandInfo ext_cmd;
        for (u32 i = 0; ext_command_at(app, i, &ext_cmd); i++) {
            PickItem item = {.ref = app_action_count() + i};
            snprintf(item.label, sizeof item.label, "%s: %s", ext_cmd.owner, ext_cmd.title);
            if (!fuzzy_find(query, str_from_cstr(item.label), &item.score)) continue;
            const char *keys = app_binding_for(app, ext_cmd.action);
            snprintf(item.detail, sizeof item.detail, "%s", keys ? keys : "");
            array_push(&p->items, item);
        }
    } else if (app->project) {
        // Keep only the best matches: sorting a whole large project on every
        // keystroke would be wasted work.
        enum { KEEP = 200 };
        u32 line, col;
        query = project_split_location(str_trim(query), &line, &col);
        for (u32 i = 0; i < app->project->count; i++) {
            const ProjectEntry *e = &app->project->entries[i];
            if (e->is_dir || e->path.len >= sizeof(((PickItem *)0)->label)) continue;
            i32 score;
            if (!fuzzy_find(query, e->path, &score)) continue;
            if (p->items.len >= KEEP && query.len == 0) break;
            PickItem item = {.score = score, .ref = i};
            memcpy(item.label, e->path.ptr, e->path.len);
            array_push(&p->items, item);
        }
    }
    if (query.len) qsort(p->items.items, p->items.len, sizeof(PickItem), item_cmp);
    if (p->items.len > 500) p->items.len = 500;
    if (!query.len && p->kind == PICK_LIST && p->preselect < p->items.len)
        p->selected = p->preselect;
    scratch_end(scratch);
    app->dirty = true;
}

void picker_move(App *app, int delta) {
    Picker *p = &app->win->picker;
    if (p->items.len == 0) return;
    i64 next = (i64)p->selected + delta;
    if (next < 0) next = (i64)p->items.len - 1;
    if (next >= (i64)p->items.len) next = 0;
    p->selected = (u32)next;
    app->dirty = true;
}

void picker_accept(App *app) {
    Picker *p = &app->win->picker;
    if (!p->open) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(p->buf), scratch.arena);
    PickItem none = {0};
    PickItem item = p->selected < p->items.len ? p->items.items[p->selected] : none;
    bool has_item = p->selected < p->items.len;
    PickAccept accept = p->accept;
    PickerKind kind = p->kind;
    bool free_text = p->free_text;
    if (kind == PICK_SECRET) {
        // Handed over from a copy on the stack, wiped as soon as the answer has it.
        char secret[sizeof p->secret];
        u32 len = p->secret_len;
        memcpy(secret, p->secret, len);
        picker_close(app);
        if (accept) accept(app, &item, (Str){secret, len});
        crypto_wipe(secret, sizeof secret);
        scratch_end(scratch);
        return;
    }
    picker_close(app);
    if (accept && (has_item || kind == PICK_INPUT || free_text)) accept(app, &item, text);
    scratch_end(scratch);
}

void picker_open_list(App *app, const char *title, PickAccept accept) {
    picker_open(app, PICK_LIST, title, accept);
}

void picker_set_tab(App *app, u32 tab) {
    Picker *p = &app->win->picker;
    if (!p->open || tab >= p->tab_count || tab == p->tab) return;
    p->tab = tab;
    app->dirty = true;
    if (p->on_tab) p->on_tab(app, tab);
}

void app_ask(App *app, const char *title, const char *const *choices, u32 count,
             PickAccept accept) {
    picker_choice(app, title, choices, count, accept);
}

static void picker_choice(App *app, const char *title, const char *const *choices, u32 count,
                          PickAccept accept) {
    picker_open(app, PICK_CHOICE, title, accept);
    array_clear(&app->win->picker.items);
    for (u32 i = 0; i < count; i++) {
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%s", choices[i]);
        array_push(&app->win->picker.items, item);
    }
    app->win->picker.seen_edits = buf_text_edit_count(app->win->picker.buf);
}

// --- file tree ----------------------------------------------------------------

// Whether entry i is a folder whose only entry is a folder, which then shares its row. The
// project's own folder and added folders keep rows of their own.
static bool tree_folds_into_child(const ProjectSnapshot *ps, u32 i) {
    const ProjectEntry *e = &ps->entries[i];
    if (!e->is_dir || (e->depth == 0 && (e->mount || !e->path.len)) || i + 1 >= ps->count)
        return false;
    const ProjectEntry *child = &ps->entries[i + 1];
    if (!child->is_dir || child->depth != e->depth + 1) return false;
    // Past the child's own entries, the next one must be outside e.
    u32 j = i + 2;
    while (j < ps->count && ps->entries[j].depth > child->depth) j++;
    return j == ps->count || ps->entries[j].depth <= e->depth;
}

void tree_rows(App *app) {
    FileTree *t = &app->win->tree;
    if (!app->project) {
        array_clear(&t->rows);
        array_clear(&t->row_first);
        array_clear(&t->row_depth);
        return;
    }
    bool fold = app->settings.tree_auto_fold;
    u64 stamp = hash_u64(app->project->fingerprint ^ (t->revision * 0x9e3779b97f4a7c15ull) ^
                         (fold ? 0x5bd1e995ull : 0)) |
                1;
    if (stamp == t->rows_stamp) return;
    t->rows_stamp = stamp;
    array_clear(&t->rows);
    array_clear(&t->row_first);
    array_clear(&t->row_depth);
    const ProjectSnapshot *ps = app->project;
    // Entries are in tree order: skip everything below a closed folder. Below a chain of
    // folders sharing a row, everything is drawn as many levels up as the chain hides:
    // `lift` holds, for the chains the entry is inside, the depth of their last folder and
    // the levels hidden so far.
    struct TreeLift {
        u32 depth, levels;
    } lift[64];
    u32 lifts = 0;
    u32 hidden_below = UINT32_MAX;
    for (u32 i = 0; i < ps->count; i++) {
        const ProjectEntry *e = &ps->entries[i];
        if (e->depth > hidden_below) continue;
        hidden_below = UINT32_MAX;
        while (lifts && lift[lifts - 1].depth >= e->depth) lifts--;
        u32 levels = lifts ? lift[lifts - 1].levels : 0;
        u32 first = i;
        while (fold && lifts < ARRAY_LEN(lift) && tree_folds_into_child(ps, i)) i++;
        const ProjectEntry *last = &ps->entries[i];
        array_push(&t->rows, i);
        array_push(&t->row_first, first);
        array_push(&t->row_depth, e->depth - levels);
        if (i > first) lift[lifts++] = (struct TreeLift){last->depth, levels + (i - first)};
        if (last->is_dir && !tree_is_open(app, last)) hidden_below = last->depth;
    }
    if (t->selected >= t->rows.len) t->selected = t->rows.len ? (u32)t->rows.len - 1 : 0;
}

Str tree_row_name(App *app, u32 row, Arena *arena) {
    tree_rows(app);
    const FileTree *t = &app->win->tree;
    if (row >= t->rows.len) return S("");
    const ProjectEntry *e = &app->project->entries[t->rows.items[row]];
    u32 first = row < t->row_first.len ? t->row_first.items[row] : t->rows.items[row];
    if (first == t->rows.items[row]) return e->name;
    // The path from the first folder of the chain, its slashes spaced.
    const ProjectEntry *f = &app->project->entries[first];
    Str rel = str_sub(e->path, f->path.len - f->name.len, e->path.len);
    char *out = arena_push(arena, rel.len * 3, 1);
    usize n = 0;
    for (usize i = 0; i < rel.len; i++) {
        if (rel.ptr[i] == '/') {
            memcpy(out + n, " / ", 3);
            n += 3;
        } else {
            out[n++] = rel.ptr[i];
        }
    }
    return (Str){out, n};
}

static const ProjectEntry *tree_entry(App *app, u32 row) {
    tree_rows(app);
    if (row >= app->win->tree.rows.len) return NULL;
    return &app->project->entries[app->win->tree.rows.items[row]];
}

static bool tree_top(const ProjectEntry *e) {
    return e->depth == 0 && (e->mount || !e->path.len);
}

bool tree_is_open(App *app, const ProjectEntry *e) {
    if (!e->is_dir) return false;
    if (tree_top(e))
        return !map_get(&app->win->tree.expanded, str_hash(e->path) ^ TREE_CLOSED, NULL);
    return map_get(&app->win->tree.expanded, str_hash(e->path), NULL);
}

static void tree_set_expanded(App *app, const ProjectEntry *e, bool expanded) {
    u64 key = str_hash(e->path) ^ (tree_top(e) ? TREE_CLOSED : 0);
    if (expanded == !tree_top(e))
        map_put(&app->win->tree.expanded, key, 1);
    else
        map_remove(&app->win->tree.expanded, key);
    app->win->tree.revision++;
    app->dirty = true;
}

void tree_activate(App *app, u32 row, bool preview) {
    const ProjectEntry *e = tree_entry(app, row);
    if (!e) return;
    app->win->tree.selected = row;
    app->win->tree.at_root = false;
    if (e->is_dir) {
        tree_set_expanded(app, e, !tree_is_open(app, e));
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    if (preview)
        app_open_as_preview(app, str_cstr(scratch.arena, e->path));
    else
        app_open_path(app, str_cstr(scratch.arena, e->path));
    scratch_end(scratch);
    app->win->focus = FOCUS_EDITOR;
}

bool tree_row_is_file(App *app, u32 row) {
    const ProjectEntry *e = tree_entry(app, row);
    return e && !e->is_dir;
}

bool tree_drop_row(App *app, f32 x, f32 y, u32 *row) {
    FileTree *t = &app->win->tree;
    if (!app->project || app->no_project || !rect_contains(t->rect, x, y) || t->row_h <= 0)
        return false;
    tree_rows(app);
    *row = UINT32_MAX;
    u32 at = (u32)(((f64)(y - t->rect.y) + t->scroll) / t->row_h);
    if (at >= t->rows.len) return true;
    const ProjectEntry *e = &app->project->entries[t->rows.items[at]];
    if (e->is_dir) {
        *row = at;
        return true;
    }
    // A file: the folder it is in is the nearest row above that is less deep.
    for (u32 i = at; i-- > 0;) {
        const ProjectEntry *above = &app->project->entries[t->rows.items[i]];
        if (above->depth >= e->depth) continue;
        *row = i;
        break;
    }
    return true;
}

bool tree_drop_folder(App *app, f32 x, f32 y, Arena *arena, Str *abs) {
    u32 row;
    if (!tree_drop_row(app, x, y, &row)) return false;
    *abs = row == UINT32_MAX
               ? str_dup(arena, str_from_cstr(app->root))
               : project_abs_path(app->project, app->root, arena,
                                  app->project->entries[app->win->tree.rows.items[row]].path);
    return true;
}

void tree_release(App *app, u32 row, f32 x, f32 y, bool copy) {
    const ProjectEntry *e = tree_entry(app, row);
    if (!e) return;
    FileTree *t = &app->win->tree;
    SideDock *onto = app_dock_at(app, x, y);
    ArenaMark scratch = scratch_begin(NULL);
    Str into;
    // A row of a selection of several carries all of them.
    Str *several = NULL;
    u32 count = tree_row_marked(app, row) ? tree_targets(app, scratch.arena, &several) : 0;
    if (onto && onto->side == SIDE_AGENT) {
        if (!count && !e->is_dir) agent_add_file(app, str_cstr(scratch.arena, e->path));
        for (u32 i = 0; i < count; i++) {
            if (os_file_info(str_cstr(scratch.arena, several[i])).is_dir) continue;
            Str rel = project_rel_path(app->project, app->root, scratch.arena, several[i]);
            agent_add_file(app, str_cstr(scratch.arena, rel));
        }
    } else if (onto && onto->side == SIDE_FILES && rect_contains(t->rect, x, y) &&
               (u32)(((f64)(y - t->rect.y) + t->scroll) / t->row_h) == row) {
        tree_unmark(app);
        tree_activate(app, row, true);
    } else if (onto && onto->side == SIDE_FILES && (count || !tree_top(e)) &&
               tree_drop_folder(app, x, y, scratch.arena, &into)) {
        char *dir = str_cstr(scratch.arena, into);
        if (!count) {
            Str from = project_abs_path(app->project, app->root, scratch.arena, e->path);
            files_transfer(app, str_cstr(scratch.arena, from), dir, copy);
        }
        bool all = true;
        for (u32 i = 0; i < count; i++)
            all &= files_transfer(app, str_cstr(scratch.arena, several[i]), dir, copy);
        if (count && all) tree_unmark(app);
    }
    scratch_end(scratch);
}

// --- a selection of several entries -------------------------------------------------

void tree_unmark(App *app) {
    FileTree *t = &app->win->tree;
    for (usize i = 0; i < t->marked.len; i++) free(t->marked.items[i]);
    array_clear(&t->marked);
    app->dirty = true;
}

// The index of a path in the selection, or -1.
static i64 tree_mark_index(const FileTree *t, Str path) {
    for (usize i = 0; i < t->marked.len; i++)
        if (str_eq(str_from_cstr(t->marked.items[i]), path)) return (i64)i;
    return -1;
}

bool tree_row_marked(App *app, u32 row) {
    const ProjectEntry *e = app->win->tree.marked.len ? tree_entry(app, row) : NULL;
    return e && tree_mark_index(&app->win->tree, e->path) >= 0;
}

u32 tree_marked_count(App *app) {
    return (u32)app->win->tree.marked.len;
}

static void tree_mark(App *app, u32 row) {
    const ProjectEntry *e = tree_entry(app, row);
    if (e && tree_mark_index(&app->win->tree, e->path) < 0)
        array_push(&app->win->tree.marked, strndup(e->path.ptr, e->path.len));
}

// Selects the rows from the anchor to `row`, and nothing else.
static void tree_mark_range(App *app, u32 row) {
    FileTree *t = &app->win->tree;
    tree_unmark(app);
    u32 from = MIN(t->anchor, row), to = MAX(t->anchor, row);
    for (u32 r = from; r <= to && r < t->rows.len; r++) tree_mark(app, r);
    // One row is not a selection of several.
    if (t->marked.len < 2) tree_unmark(app);
}

bool tree_click_mods(App *app, u32 row, u32 mods) {
    const u32 cmd = OS_CMD_MOD;
    FileTree *t = &app->win->tree;
    tree_rows(app);
    if (row >= t->rows.len || !(mods & (cmd | MOD_SHIFT))) return false;
    if (t->anchor >= t->rows.len || t->at_root) t->anchor = t->selected;
    if (mods & MOD_SHIFT) {
        tree_mark_range(app, row);
    } else {
        // The row selected so far becomes part of the selection the first time.
        if (!t->marked.len && !t->at_root && t->selected != row) tree_mark(app, t->selected);
        const ProjectEntry *e = tree_entry(app, row);
        i64 at = tree_mark_index(t, e->path);
        if (at < 0) {
            tree_mark(app, row);
        } else {
            free(t->marked.items[at]);
            t->marked.items[at] = t->marked.items[t->marked.len - 1];
            t->marked.len--;
        }
        t->anchor = row;
    }
    t->selected = row;
    t->at_root = false;
    app->win->focus = FOCUS_TREE;
    app->dirty = true;
    return true;
}

u32 tree_targets(App *app, Arena *arena, Str **paths) {
    FileTree *t = &app->win->tree;
    *paths = NULL;
    if (!t->marked.len || !app->project) return 0;
    const ProjectSnapshot *ps = app->project;
    *paths = arena_push(arena, t->marked.len * sizeof(Str), _Alignof(Str));
    u32 n = 0;
    // Entries are in tree order, so a selected folder comes before what it holds.
    u32 inside_below = UINT32_MAX;
    for (u32 i = 0; i < ps->count && n < t->marked.len; i++) {
        const ProjectEntry *e = &ps->entries[i];
        if (e->depth > inside_below) continue;
        inside_below = UINT32_MAX;
        if (tree_top(e) || tree_mark_index(t, e->path) < 0) continue;
        (*paths)[n++] = project_abs_path(ps, app->root, arena, e->path);
        if (e->is_dir) inside_below = e->depth;
    }
    return n;
}

// Shift and an arrow: the selection grows or shrinks by a row, from the anchor.
static void act_tree_extend(App *app, int delta, int b) {
    UNUSED(b);
    FileTree *t = &app->win->tree;
    tree_rows(app);
    if (!t->rows.len) return;
    if (!t->marked.len || t->anchor >= t->rows.len) t->anchor = t->selected;
    t->at_root = false;
    t->selected = (u32)CLAMP((i64)t->selected + delta, 0, (i64)t->rows.len - 1);
    tree_mark_range(app, t->selected);
}
static void act_tree_select_all(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    FileTree *t = &app->win->tree;
    tree_rows(app);
    tree_unmark(app);
    for (u32 r = 0; r < t->rows.len; r++)
        if (!tree_top(tree_entry(app, r))) tree_mark(app, r);
    if (t->marked.len < 2) tree_unmark(app);
}

// --- session ------------------------------------------------------------------

static void session_write_pane(App *app, JsonWriter *w, Pane *p) {
    json_begin_object(w);
    if (p->split) {
        json_key(w, "split");
        json_write_str(w, p->dir == UI_ROW ? S("row") : S("column"));
        json_key(w, "ratio");
        json_write_num(w, p->ratio);
        json_key(w, "a");
        session_write_pane(app, w, p->a);
        json_key(w, "b");
        session_write_pane(app, w, p->b);
    } else {
        json_key(w, "active");
        json_write_int(w, p->active);
        json_key(w, "focused");
        json_write_bool(w, p == app->win->active_pane);
        json_key(w, "tabs");
        json_begin_array(w);
        for (usize i = 0; i < p->tabs.len; i++) {
            Tab *t = p->tabs.items[i];
            // An untitled tab comes back when its text is kept (hot exit), under its number.
            bool untitled = !t->od->path && !t->od->title && t->od->hot_exit_kept;
            if (!untitled && (!t->od->path || t->od->title)) continue;
            json_begin_object(w);
            if (preview_is_shown(t)) {
                json_key(w, "preview");
                json_write_bool(w, true);
            }
            if (untitled) {
                json_key(w, "untitled");
                json_write_int(w, t->od->hot_exit_id);
            } else {
                json_key(w, "path");
                json_write_str(w, str_from_cstr(t->od->path));
            }
            json_key(w, "cursor");
            json_write_int(w, sel_head(editor_primary(t->ed)));
            json_key(w, "scroll");
            json_write_num(w, t->view.target_y / (f64)MAX(app->win->scale, 1));
            json_key(w, "wrap");
            json_write_bool(w, t->view.wrap);
            if (t->pinned) {
                json_key(w, "pinned");
                json_write_bool(w, true);
            }
            json_end_object(w);
        }
        json_end_array(w);
    }
    json_end_object(w);
}

// What a session keeps of the window in use, as members of the object `w` is in: where it is,
// its docks, the folders open in its tree, its panes and their tabs.
static void session_write_window(App *app, JsonWriter *w) {
    int x, y, width, height;
    u32 display;
    window_frame(app->win->window, &x, &y, &width, &height, &display);
    json_key(w, "frame");
    json_begin_object(w);
    json_key(w, "x");
    json_write_int(w, x);
    json_key(w, "y");
    json_write_int(w, y);
    json_key(w, "width");
    json_write_int(w, width);
    json_key(w, "height");
    json_write_int(w, height);
    json_key(w, "display");
    json_write_int(w, display);
    json_end_object(w);
    // Each dock by its side; "sidebar" too, for an older Wye.
    json_key(w, "sidebar");
    json_write_bool(w, app_side_dock(app, SIDE_FILES)->visible);
    json_key(w, "docks");
    json_begin_object(w);
    for (u32 i = 0; i < SIDE_DOCKS; i++) {
        static const char *const names[SIDE_DOCKS] = {"left", "right", "top", "bottom"};
        json_key(w, names[i]);
        json_begin_object(w);
        json_key(w, "visible");
        json_write_bool(w, app->win->docks[i].visible);
        json_key(w, "size");
        json_write_num(w, app->win->docks[i].size / MAX(app->win->scale, 1));
        json_end_object(w);
    }
    json_end_object(w);
    json_key(w, "expanded");
    json_begin_array(w);
    if (app->project) {
        for (u32 i = 0; i < app->project->count; i++) {
            const ProjectEntry *e = &app->project->entries[i];
            if (e->is_dir && map_get(&app->win->tree.expanded, str_hash(e->path), NULL))
                json_write_str(w, e->path);
        }
    }
    json_end_array(w);
    json_key(w, "panes");
    session_write_pane(app, w, app->win->root_pane);
}

void app_save_session(App *app) {
    if (app->opt.no_session || !app->win->root_pane) return;
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "root");
    json_write_str(&w, str_from_cstr(app->root));
    json_key(&w, "folders");
    json_begin_array(&w);
    for (u32 i = 0; i < app->folder_count; i++) json_write_str(&w, str_from_cstr(app->folders[i]));
    json_end_array(&w);
    // The window in use as the members of the file itself, which is all an older Wye reads;
    // then every window of the project, that one marked.
    AppWindow *mine = app->win;
    session_write_window(app, &w);
    json_key(&w, "windows");
    json_begin_array(&w);
    for (usize i = 0; i < app->windows.len; i++) {
        app->win = app->windows.items[i];
        if (!app->win->root_pane) continue;
        json_begin_object(&w);
        session_write_window(app, &w);
        if (app->win == mine) {
            json_key(&w, "front");
            json_write_bool(&w, true);
        }
        json_end_object(&w);
    }
    app->win = mine;
    json_end_array(&w);
    json_end_object(&w);

    Str dir = config_dir(scratch.arena);
    mkdir(str_cstr(scratch.arena, dir), 0755);
    mkdir(str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/sessions", STR_ARG(dir))), 0755);
    Str path = config_session_path(scratch.arena, str_from_cstr(app->root));
    os_write_file(str_cstr(scratch.arena, path), (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
    wye_save_windows(app->wye);
}

static void session_read_pane(App *app, Pane *p, const JsonValue *v, int depth, Pane **focused) {
    Str split = json_str(json_get(v, "split"), S(""));
    if (split.len && depth < 8 && json_get(v, "a") && json_get(v, "b")) {
        p->split = true;
        p->dir = str_eq(split, S("row")) ? UI_ROW : UI_COLUMN;
        p->ratio = (f32)CLAMP(json_num(json_get(v, "ratio"), 0.5), 0.1, 0.9);
        p->a = pane_new(p);
        p->b = pane_new(p);
        session_read_pane(app, p->a, json_get(v, "a"), depth + 1, focused);
        session_read_pane(app, p->b, json_get(v, "b"), depth + 1, focused);
        return;
    }
    const JsonValue *tabs = json_get(v, "tabs");
    for (u32 i = 0; tabs && i < tabs->item_count; i++) {
        const JsonValue *tv = tabs->items[i];
        ArenaMark scratch = scratch_begin(NULL);
        char *path = str_cstr(scratch.arena, json_str(json_get(tv, "path"), S("")));
        i64 untitled = json_int(json_get(tv, "untitled"), 0);
        // A file that is gone still comes back when its unsaved text was kept (hot exit).
        bool file = *path && (os_file_info(path).exists || hot_exit_has(app, path));
        if (file || (untitled > 0 && untitled <= UINT32_MAX)) {
            app->win->active_pane = p;
            usize tabs_before = p->tabs.len;
            Tab *t = file ? app_open_path(app, path) : hot_exit_open_untitled(app, (u32)untitled);
            if (t) {
                if (json_bool(json_get(tv, "preview"), false) && p->tabs.len > tabs_before)
                    preview_turn_on(app, t);
                editor_set_cursor(t->ed, (u32)json_int(json_get(tv, "cursor"), 0));
                t->view.wrap = json_bool(json_get(tv, "wrap"), t->view.wrap);
                t->pinned = json_bool(json_get(tv, "pinned"), false);
                f64 y = json_num(json_get(tv, "scroll"), 0) * (f64)app->win->scale;
                if (t->od->load) { // a large file still loading: the place waits for its text
                    t->load_offset = (u32)json_int(json_get(tv, "cursor"), 0);
                    t->load_scroll = y;
                }
                t->view.scroll_y = t->view.target_y = y;
                // Keep the restored scroll: do not jump to the cursor.
                t->view.seen_revision = editor_revision(t->ed);
            }
        }
        scratch_end(scratch);
    }
    if (p->tabs.len)
        p->active = (u32)CLAMP(json_int(json_get(v, "active"), 0), 0, (i64)p->tabs.len - 1);
    if (json_bool(json_get(v, "focused"), false)) *focused = p;
}

// Empty leaves left by files that no longer exist are folded away.
static void prune_empty(App *app, Pane *p) {
    if (p->split) {
        Pane *a = p->a, *b = p->b;
        prune_empty(app, a);
        prune_empty(app, b);
        return;
    }
    if (p->tabs.len == 0 && p->parent) pane_collapse(app, p);
}

// One window of a session, as session_write_window wrote it, into the window in use. False
// when it brought back no tab.
static bool session_read_window(App *app, const JsonValue *v) {
    const JsonValue *panes = json_get(v, "panes");
    if (!panes) return false;
    {
        const JsonValue *docks = json_get(v, "docks");
        if (docks && docks->type == JSON_OBJECT) {
            static const char *const names[SIDE_DOCKS] = {"left", "right", "top", "bottom"};
            for (u32 i = 0; i < SIDE_DOCKS; i++) {
                const JsonValue *d = json_get(docks, names[i]);
                if (!d) continue;
                SideDock *sd = &app->win->docks[i];
                sd->visible = json_bool(json_get(d, "visible"), sd->visible);
                sd->size = (f32)CLAMP(json_num(json_get(d, "size"), sd->size / app->win->scale), 80,
                                      2000) *
                           app->win->scale;
            }
        } else { // from before the docks: the sidebar was the dock of the files
            SideDock *d = app_side_dock(app, SIDE_FILES);
            d->visible = json_bool(json_get(v, "sidebar"), d->visible);
            d->size =
                (f32)CLAMP(json_num(json_get(v, "sidebar_width"), app->settings.sidebar_width), 120,
                           800) *
                app->win->scale;
        }
        const JsonValue *expanded = json_get(v, "expanded");
        for (u32 i = 0; expanded && i < expanded->item_count; i++)
            map_put(&app->win->tree.expanded, str_hash(json_str(expanded->items[i], S(""))), 1);
        Pane *focused = NULL;
        session_read_pane(app, app->win->root_pane, panes, 0, &focused);
        prune_empty(app, app->win->root_pane);
        Pane *leaf = app->win->root_pane;
        while (leaf->split) leaf = leaf->a;
        app->win->active_pane = leaf;
        // The focused pane may have been pruned; only use it if it survived.
        if (focused) {
            Pane *stack[64];
            int n = 0;
            stack[n++] = app->win->root_pane;
            while (n > 0) {
                Pane *q = stack[--n];
                if (q == focused && !q->split) app->win->active_pane = q;
                if (q->split && n < 62) stack[n++] = q->a, stack[n++] = q->b;
            }
        }
    }
    return app_active_tab(app) != NULL;
}

static bool restore_session(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Str path = config_session_path(scratch.arena, str_from_cstr(app->root));
    Str json;
    bool ok = false;
    if (os_read_file(scratch.arena, str_cstr(scratch.arena, path), &json)) {
        JsonValue *root = json_parse(scratch.arena, json, NULL);
        // Folders added to the project; the watchers start with the project's own.
        const JsonValue *folders = json_get(root, "folders");
        for (u32 i = 0; folders && folders->type == JSON_ARRAY && i < folders->item_count &&
                        app->folder_count < 64;
             i++) {
            Str f = json_str(folders->items[i], S(""));
            if (f.len && f.ptr[0] == '/' && os_file_info(str_cstr(scratch.arena, f)).is_dir)
                folder_push(app, str_cstr(scratch.arena, f), false);
        }
        // The windows the project had: this one takes the one that had the keys, and with
        // "windows.restore": "all" the others come back beside it. A file of an older Wye
        // is a list of one.
        const JsonValue *list = json_get(root, "windows");
        u32 count = list && list->type == JSON_ARRAY ? list->item_count : 0;
        u32 front = 0;
        for (u32 i = 0; i < count; i++)
            if (json_bool(json_get(list->items[i], "front"), false)) front = i;
        ok = session_read_window(app, count ? list->items[front] : root);
        bool all = app->settings.windows.restore == WINDOWS_RESTORE_ALL;
        AppWindow *first = app->win;
        for (u32 i = 0; all && i < count && app->windows.len < WINDOWS_SESSION_MAX; i++) {
            const JsonValue *v = list->items[i];
            if (i == front || !v || v->type != JSON_OBJECT) continue;
            int x = 0, y = 0, width, height;
            window_frame(first->window, NULL, NULL, &width, &height, NULL);
            const JsonValue *frame = json_get(v, "frame");
            int fx = (int)json_int(json_get(frame, "x"), 0),
                fy = (int)json_int(json_get(frame, "y"), 0);
            int fw = (int)json_int(json_get(frame, "width"), 0);
            int fh = (int)json_int(json_get(frame, "height"), 0);
            // A hidden window is a test's, of the size the test gave it.
            if (!app->opt.hidden && fw > 0 && fh > 0 && fw < 100000 && fh < 100000 &&
                window_frame_on_screen(fx, fy, fw, fh))
                x = fx, y = fy, width = fw, height = fh;
            AppWindow *w = app_open_window(app, width, height, x, y);
            if (!w) break;
            // A window none of whose files is there any more does not come back.
            if (!session_read_window(app, v)) {
                app->win = first;
                app_close_window(app, w);
            }
        }
        app->win = first;
        app->laid_out = NULL;
        // The others were opened after it, and it is the one that had the keys.
        if (app->windows.len > 1) wye_focus_window(app->wye, app, first);
    }
    scratch_end(scratch);
    return ok;
}

// --- actions --------------------------------------------------------------------

typedef void (*ActionFn)(App *app, int a, int b);

typedef struct Action {
    const char *name;
    ActionFn run;
    int a, b;
} Action;

#define NEED_EDITOR()                                                                              \
    Editor *ed = app_focused_editor(app);                                                          \
    if (!ed) return
#define NEED_TAB()                                                                                 \
    Tab *tab = app_text_tab(app);                                                                  \
    if (!tab) return
#define NEED_ANY_TAB()                                                                             \
    Tab *tab = app_active_tab(app);                                                                \
    if (!tab) return

static void act_move(App *app, int motion, int extend) {
    NEED_EDITOR();
    editor_move(ed, (Motion)motion, extend != 0);
}
static void act_delete(App *app, int motion, int b) {
    NEED_EDITOR();
    editor_delete(ed, (Motion)motion);
}
static void act_newline(App *app, int a, int b) {
    if (app->win->focus == FOCUS_COMMIT) {
        editor_newline(app->git.message);
        return;
    }
    if (app->win->focus == FOCUS_REVIEW) {
        Editor *comment = review_editor(app);
        if (comment && !strcmp(review_context(app), "review-comment")) editor_newline(comment);
        return;
    }
    bool is_notebook;
    Editor *cell = notebook_editor(app, &is_notebook);
    if (is_notebook) {
        if (cell) editor_newline(cell);
        return;
    }
    NEED_TAB();
    editor_newline(tab->ed);
}
static void act_tab(App *app, int outdent, int b) {
    bool is_notebook;
    Editor *cell = notebook_editor(app, &is_notebook);
    if (is_notebook) {
        if (cell && outdent)
            editor_indent_lines(cell, true);
        else if (cell)
            editor_tab(cell);
        return;
    }
    NEED_TAB();
    if (editor_snippet_next(tab->ed, outdent != 0)) return;
    if (outdent)
        editor_indent_lines(tab->ed, true);
    else
        editor_tab(tab->ed);
}
// Move, duplicate, delete, join and insert lines: not in a list of excerpts,
// where lines of different files sit next to each other.
static void act_lines(App *app, int what, int b) {
    NEED_TAB();
    if (tab->od->multi) {
        app_set_status(app, "open the file to change its lines: excerpts mix files");
        return;
    }
    if (what <= 1)
        editor_move_lines(tab->ed, what == 1);
    else if (what <= 3)
        editor_duplicate_lines(tab->ed, what == 3);
    else if (what == 4)
        editor_delete_lines(tab->ed);
    else if (what == 5)
        editor_join_lines(tab->ed);
    else
        editor_insert_line(tab->ed, what == 6);
}
static bool has_comments(const Language *lang) {
    LanguageSettings s = language_settings(lang);
    return s.line_comment[0] || s.block_comment[0][0];
}
// Toggle Comment: the line comment of the language at the cursor (the code
// block's, in Markdown), or its block comment when it has no line comment;
// and the other way round for Toggle Block Comment.
static void act_comment(App *app, int block, int b) {
    NEED_TAB();
    if (tab->od->multi) {
        app_set_status(app, "open the file to comment lines: excerpts mix files");
        return;
    }
    const Language *lang = app_doc_language(app, tab->od);
    if (tab->od->syntax && lang == syntax_language(tab->od->syntax))
        lang = syntax_language_at(tab->od->syntax, editor_sel(tab->ed, 0).start, has_comments);
    if (!lang || !has_comments(lang)) {
        Str name = lang ? language_name(lang) : S("plain text");
        app_set_status(app, "%.*s has no comments", STR_ARG(name));
        return;
    }
    LanguageSettings s = language_settings(lang);
    Str line = str_from_cstr(s.line_comment);
    Str open = str_from_cstr(s.block_comment[0]), close = str_from_cstr(s.block_comment[1]);
    if ((block && open.len) || !line.len)
        editor_toggle_block_comment(tab->ed, open, close);
    else
        editor_toggle_line_comment(tab->ed, line);
}
// b: soft undo and redo, which take back changes of selection too.
static void act_undo(App *app, int redo, int soft) {
    if (app->win->focus == FOCUS_EDITOR && notebook_undo(app, redo != 0)) return;
    if (hex_view_undo(app, redo != 0)) return;
    NEED_EDITOR();
    if (app->win->focus == FOCUS_EDITOR && app_active_tab(app)->od->multi) {
        multi_undo_tab(app, app_active_tab(app), redo != 0);
        return;
    }
    if (app->win->focus == FOCUS_EDITOR && collab_read_only(app, app_active_tab(app)->od)) {
        app_set_status(app, "the host lets you read this project, not edit it");
        return;
    }
    if (app->win->focus == FOCUS_EDITOR &&
        assist_undo_group(app, app_active_tab(app)->od, redo != 0))
        return;
    if (soft && redo)
        editor_soft_redo(ed);
    else if (soft)
        editor_soft_undo(ed);
    else if (redo)
        editor_redo(ed);
    else
        editor_undo(ed);
}
// The Markdown preview with the keyboard, if any: its text is selected and copied too.
static Tab *focused_preview(App *app) {
    Tab *t = app->win->focus == FOCUS_EDITOR ? app_active_tab(app) : NULL;
    return t && t->kind == TAB_MARKDOWN ? t : NULL;
}

static void act_copy(App *app, int cut, int b) {
    Tab *preview = focused_preview(app);
    if (preview) {
        if (!cut) markdown_copy(preview);
        return;
    }
    NEED_EDITOR();
    ArenaMark scratch = scratch_begin(NULL);
    // Where it is copied from, taken before a cut removes it; what is cut has no lines to name.
    Tab *from = app->win->focus == FOCUS_EDITOR && !cut ? app_active_tab(app) : NULL;
    Str picked =
        from && editor_sel_count(ed) == 1
            ? editor_text(ed, scratch.arena, editor_primary(ed).start, editor_primary(ed).end)
            : S("");
    Str s = editor_copy(ed, scratch.arena, cut != 0);
    if (s.len) clipboard_set(s);
    agent_note_copy(app, s.len && str_eq(s, picked) ? from : NULL, s);
    scratch_end(scratch);
}
static void act_paste(App *app, int a, int b) {
    if (app->win->focus == FOCUS_PICKER && app->win->picker.open &&
        app->win->picker.kind == PICK_SECRET) {
        ArenaMark scratch = scratch_begin(NULL);
        Str s = clipboard_get(scratch.arena);
        while (s.len && (s.ptr[s.len - 1] == '\n' || s.ptr[s.len - 1] == '\r')) s.len--;
        if (utf8_valid(s)) secret_type(app, s);
        crypto_wipe((char *)s.ptr, s.len);
        scratch_end(scratch);
        return;
    }
    NEED_EDITOR();
    ArenaMark scratch = scratch_begin(NULL);
    Str s = clipboard_get(scratch.arena);
    // A picture copied, with no text beside it, goes with the agent's next message.
    if (app->win->focus == FOCUS_AGENT && !s.len) {
        Str image = clipboard_get_image(scratch.arena);
        if (image.len) agent_paste_image(app, image);
        scratch_end(scratch);
        return;
    }
    s = text_normalize_newlines(scratch.arena, s);
    if (!utf8_valid(s)) s = utf8_sanitize(scratch.arena, s);
    // Lines copied from a file go with the agent's message as that file and its lines.
    if (app->win->focus == FOCUS_AGENT && agent_paste_reference(app, s)) {
        scratch_end(scratch);
        return;
    }
    bool comment =
        app->win->focus == FOCUS_REVIEW && !strcmp(review_context(app), "review-comment");
    if (app->win->focus != FOCUS_EDITOR && app->win->focus != FOCUS_COMMIT && !comment) {
        // One-line fields: newlines become spaces.
        char *flat = arena_push(scratch.arena, s.len + 1, 1);
        for (usize i = 0; i < s.len; i++) flat[i] = s.ptr[i] == '\n' ? ' ' : s.ptr[i];
        s = (Str){flat, s.len};
    }
    // A name or a path copied from a terminal comes with blanks around it, which would keep
    // a list from finding it: the field of a list takes the text without them.
    if (app->win->focus == FOCUS_PICKER) s = str_trim(s);
    if (s.len) editor_paste(ed, s);
    scratch_end(scratch);
}
static void act_select_all(App *app, int a, int b) {
    Tab *preview = focused_preview(app);
    if (preview) {
        markdown_select_all(preview);
        return;
    }
    NEED_EDITOR();
    editor_select_all(ed);
}
static void act_add_cursor(App *app, int direction, int b) {
    NEED_TAB();
    editor_add_cursor_vertical(tab->ed, direction);
}
static void act_next_occurrence(App *app, int skip, int b) {
    NEED_TAB();
    if (skip)
        editor_skip_occurrence(tab->ed);
    else
        editor_select_next_occurrence(tab->ed);
}
// Expand Selection to Line, Brackets, Indentation or Tag (`what`, in that order).
static void act_expand_selection(App *app, int what, int b) {
    NEED_TAB();
    if (what == 0) {
        editor_expand_to_line(tab->ed);
    } else if (what == 1) {
        if (!editor_expand_to_brackets(tab->ed)) app_set_status(app, "no brackets around");
    } else if (what == 2) {
        if (!editor_expand_to_indentation(tab->ed)) app_set_status(app, "no indented block");
    } else {
        tags_expand_selection(app, tab);
    }
}
static void act_transpose(App *app, int a, int b) {
    NEED_TAB();
    if (!editor_transpose(tab->ed))
        app_set_status(app, "transpose swaps characters at cursors, or two selections or more");
}
static void act_all_occurrences(App *app, int a, int b) {
    NEED_TAB();
    u32 n = editor_select_all_occurrences(tab->ed);
    if (n == EDITOR_MAX_SELECTIONS) app_set_status(app, "selected the first %u occurrences", n);
}
// Column selection from the keyboard: a is the Motion.
static void act_column(App *app, int motion, int b) {
    NEED_TAB();
    editor_extend_columns(tab->ed, (Motion)motion);
}
static void act_case(App *app, int c, int b) {
    NEED_TAB();
    editor_change_case(tab->ed, (TextCase)c);
}
static void act_order_lines(App *app, int order, int b) {
    NEED_TAB();
    if (tab->od->multi) {
        app_set_status(app, "open the file to change its lines: excerpts mix files");
        return;
    }
    editor_order_lines(tab->ed, (LineOrder)order);
}
static bool is_markdown(const App *app, const OpenDoc *od) {
    const Language *lang = app_doc_language(app, od);
    return lang && str_eq(language_name(lang), S("markdown"));
}
// Wrap Paragraph: up to paragraph_width, or an .editorconfig's max_line_length, keeping the
// comment markers of the language at the cursor.
static void act_wrap_paragraph(App *app, int a, int b) {
    NEED_TAB();
    if (tab->od->multi) {
        app_set_status(app, "open the file to wrap its paragraphs: excerpts mix files");
        return;
    }
    const Language *lang = app_doc_language(app, tab->od);
    if (tab->od->syntax && lang == syntax_language(tab->od->syntax))
        lang = syntax_language_at(tab->od->syntax, editor_sel(tab->ed, 0).start, has_comments);
    LanguageSettings ls = lang ? language_settings(lang) : (LanguageSettings){0};
    u32 width = editorconfig_rules(app, tab->od)->max_line_length;
    WrapOptions o = {
        .width = width ? width : app->settings.paragraph_width,
        .tab_width = tab->view.tab_width,
        .comment = str_from_cstr(ls.line_comment),
        .stars = !strcmp(ls.block_comment[0], "/*"),
    };
    editor_wrap_paragraphs(tab->ed, o);
}
// Trim Trailing Whitespace: the lines of the selections, or every line when nothing is
// selected.
static void act_trim(App *app, int a, int b) {
    NEED_TAB();
    if (tab->od->multi) {
        app_set_status(app, "open the file to change its lines: excerpts mix files");
        return;
    }
    bool whole = true;
    for (u32 i = 0; i < editor_sel_count(tab->ed); i++) {
        SelRange r = editor_sel(tab->ed, i);
        whole &= r.start == r.end;
    }
    if (!editor_trim_trailing_whitespace(tab->ed, whole, false))
        app_set_status(app, "no trailing whitespace");
}

// Find bar.
static Str field_text(Editor *ed, Arena *arena) {
    return rope_to_str(buf_text(editor_buffer(ed)), arena);
}

static void find_refresh(App *app, bool jump) {
    FindBar *f = &app->win->find;
    Tab *tab = app_active_tab(app);
    if (!tab) return;
    ArenaMark scratch = scratch_begin(NULL);
    f->error = NULL;
    if (tab->kind == TAB_TERMINAL) {
        terminal_find(tab, field_text(f->query, scratch.arena), f->flags, jump, &f->error);
    } else if (editor_find_set(tab->ed, field_text(f->query, scratch.arena), f->flags, &f->error) &&
               jump) {
        editor_set_cursor(tab->ed, f->origin);
        editor_find_next(tab->ed, false);
    }
    scratch_end(scratch);
    f->seen_query_edits = buf_text_edit_count(f->query_buf);
    app->dirty = true;
}

static void find_open(App *app, Focus focus) {
    Tab *term = app_active_tab(app);
    if (term && term->kind != TAB_TERMINAL) term = NULL;
    Tab *tab = term ? term : app_text_tab(app);
    if (!tab) return;
    FindBar *f = &app->win->find;
    if (!f->query) {
        f->query_buf = buf_new(1, S(""));
        f->replace_buf = buf_new(1, S(""));
        f->query = editor_new(f->query_buf);
        f->replace = editor_new(f->replace_buf);
    }
    if (term) {
        // A terminal is searched, not edited: the bar has no replace field there. A selection of
        // one line becomes the query.
        ArenaMark scratch = scratch_begin(NULL);
        Str s = terminal_selected_text(term, scratch.arena);
        if (s.len && s.len < 200 && str_find_char(s, '\n') == STR_NPOS) {
            editor_select_all(f->query);
            editor_insert(f->query, s);
        }
        scratch_end(scratch);
        editor_select_all(f->query);
        f->open = true;
        app->win->focus = FOCUS_FIND;
        find_refresh(app, true);
        return;
    }
    SelRange sel = editor_primary(tab->ed);
    f->origin = sel.start;
    if (sel.end > sel.start && sel.end - sel.start < 200) {
        ArenaMark scratch = scratch_begin(NULL);
        char *buf = arena_push(scratch.arena, sel.end - sel.start, 1);
        u32 n = rope_read(buf_text(tab->od->doc->buf), sel.start, sel.end, buf);
        Str s = {buf, n};
        if (str_find_char(s, '\n') == STR_NPOS) {
            editor_select_all(f->query);
            editor_insert(f->query, s);
        }
        scratch_end(scratch);
    }
    editor_select_all(f->query);
    f->open = true;
    app->win->focus = focus;
    find_refresh(app, true);
}

static void act_escape(App *app, int a, int b) {
    if (app->win->ctx.open) {
        menus_close(app);
    } else if (app->perf_open) {
        perf_toggle(app);
    } else if (app->tel.open) {
        act_telemetry(app, TELEMETRY_TOGGLE, 0);
    } else if (app->update_card.open) {
        act_update(app, UPDATE_TOGGLE, 0);
    } else if (app->win->picker.open) {
        picker_close(app);
    } else if (app->win->find.open) {
        Tab *tab = app_active_tab(app);
        if (tab && tab->kind == TAB_TERMINAL)
            terminal_find(tab, S(""), 0, false, NULL);
        else if (tab)
            editor_find_set(tab->ed, S(""), 0, NULL);
        find_reset(app);
    } else if (app->win->focus == FOCUS_TREE || app->win->focus == FOCUS_PROJECT_FIND ||
               app->win->focus == FOCUS_GIT || app->win->focus == FOCUS_COMMIT ||
               app->win->focus >= FOCUS_DEBUG) {
        app->win->focus = FOCUS_EDITOR;
    } else {
        Tab *tab = app_active_tab(app);
        Assist *as = &app->assist;
        if (as->menu.open || as->hover.open || as->signature.open)
            assist_close(app);
        else if (tab && tab->view.peek && editor_sel_count(tab->ed) == 1)
            tab->view.peek = false;
        else if (tab) {
            editor_snippet_end(tab->ed);
            editor_collapse(tab->ed);
        }
    }
}
static void act_find(App *app, int replace, int b) {
    find_open(app, replace ? FOCUS_REPLACE : FOCUS_FIND);
}
static void act_find_next(App *app, int backward, int b) {
    Tab *term = app_active_tab(app);
    if (term && term->kind == TAB_TERMINAL) {
        if (!app->win->find.open)
            find_open(app, FOCUS_FIND);
        else if (!terminal_find_step(term, backward != 0))
            app_set_status(app, "no matches");
        app->dirty = true;
        return;
    }
    NEED_TAB();
    if (!app->win->find.open) {
        find_open(app, FOCUS_FIND);
        return;
    }
    if (!editor_find_next(tab->ed, backward != 0)) app_set_status(app, "no matches");
    app->win->find.origin = editor_primary(tab->ed).start;
}
static void act_find_enter(App *app, int all, int b) {
    Tab *term = app_active_tab(app);
    if (term && term->kind == TAB_TERMINAL) {
        if (all)
            app_set_status(app, "a terminal's output cannot be replaced");
        else
            act_find_next(app, 0, 0);
        return;
    }
    NEED_TAB();
    FindBar *f = &app->win->find;
    if (!f->open) return;
    if (app->win->focus == FOCUS_REPLACE || all) {
        ArenaMark scratch = scratch_begin(NULL);
        u32 n = editor_replace(tab->ed, field_text(f->replace, scratch.arena), all != 0);
        scratch_end(scratch);
        if (all) app_set_status(app, "replaced %u occurrences", n);
        f->origin = editor_primary(tab->ed).start;
    } else {
        act_find_next(app, 0, 0);
    }
}
// Select All Matches: every match of the find bar becomes a selection, and the editor takes
// the keyboard back.
static void act_find_select_all(App *app, int a, int b) {
    NEED_TAB();
    if (!app->win->find.open) return;
    u32 n = editor_find_select_all(tab->ed);
    if (n == 0) {
        app_set_status(app, "no matches");
        return;
    }
    find_reset(app);
    if (n == EDITOR_MAX_SELECTIONS) app_set_status(app, "selected the first %u matches", n);
}
static void act_find_switch(App *app, int a, int b) {
    Tab *tab = app_active_tab(app);
    if (!app->win->find.open || (tab && tab->kind == TAB_TERMINAL)) return;
    app->win->focus = app->win->focus == FOCUS_FIND ? FOCUS_REPLACE : FOCUS_FIND;
    editor_select_all(app_focused_editor(app));
}
static void act_find_toggle(App *app, int flag, int b) {
    app->win->find.flags ^= (u32)flag;
    if (app->win->find.open) find_refresh(app, true);
}
static void act_fold(App *app, int a, int b) {
    NEED_TAB();
    if (lspx_toggle_fold(app, tab)) return; // the server's folds, where there is no grammar
    editor_toggle_fold(tab->ed);
}
static void act_bracket(App *app, int a, int b) {
    NEED_TAB();
    editor_jump_to_bracket(tab->ed);
}
static void act_wrap(App *app, int a, int b) {
    NEED_TAB();
    tab->view.wrap = !tab->view.wrap;
    tab->view.scroll_x = tab->view.target_x = 0;
    tab->view.seen_revision = 0;
}
static void act_scroll(App *app, int direction, int b) {
    NEED_TAB();
    eview_scroll_by(&tab->view, 0, direction * 3.0 * tab->view.line_h, true);
}

// Saving.
static void config_changed(App *app, const char *path) {
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = config_dir(scratch.arena), file = str_from_cstr(path);
    // The files the settings are read from, not everything kept beside them (consoles, logs).
    Str rest = str_starts_with(file, dir) ? str_sub(file, dir.len, file.len) : S("");
    bool ec = str_ends_with(file, S("/.editorconfig"));
    if (str_starts_with(rest, S("/rules/"))) agent_context_rules_changed(app);
    if (ec) editorconfig_forget(app);
    if (ec || str_eq(rest, S("/settings.json")) || str_eq(rest, S("/keymap.json")) ||
        str_starts_with(rest, S("/themes/")) || str_starts_with(rest, S("/icon_themes/"))) {
        load_settings(app);
        load_keymap(app);
        app_apply_settings(app);
    }
    scratch_end(scratch);
}

// Why the document cannot be written as text, said in the status bar; false when it can. A
// file that is only shown (an image, a PDF, a workbook, a binary model: od->binary) has an
// empty document, and a file still loading has only part of its text: either would be written
// over the file.
static bool refuse_unsavable(App *app, const OpenDoc *od) {
    if (od->binary) {
        app_set_status(app, "%s cannot be edited",
                       preview_is_image(od->path)    ? "images"
                       : sheet_is_workbook(od->path) ? "spreadsheets"
                                                     : "binary STL files");
        return true;
    }
    if (od->load) {
        app_set_status(app, "still loading: the file can be saved once it is in");
        return true;
    }
    return false;
}

// A save waiting for the formatter is dropped: the write being made replaces it.
static void drop_waiting_format(OpenDoc *od) {
    lsp_cancel(od->lsp, od->format_request);
    od->format_request = od->format_deadline_ns = 0;
}

// What follows a write of the document's file, and only a write that succeeded.
static void saved(App *app, OpenDoc *od) {
    od->conflict = od->missing = false;
    app_set_status_as(app, ANNOUNCE_SAVE, "saved %s", od->path);
    localhist_record(app, od, "Saved");
    lsp_doc_saved(od->lsp);
    git_refresh(app);
    config_changed(app, od->path);
    start_scan(app);
}

bool app_save_now(App *app, OpenDoc *od) {
    if (od->hex) return hex_view_save(app, od);
    if (refuse_unsavable(app, od)) return false;
    drop_waiting_format(od);
    bool trim = false, newline = false; // done by whitespace_on_save; here the line endings
    editorconfig_on_save(app, od, &trim, &newline);
    if (app_refuse_unencodable(app, od)) return false;
    // As late as can be: a save that waited for the formatter never writes over what changed
    // on disk meanwhile. Save asks about it; a person who chose to overwrite accepted the file
    // as it was then (doc_accept_disk), not a change after that.
    if (doc_disk_state(od->doc) == DISK_MODIFIED) {
        od->conflict = true;
        ArenaMark scratch = scratch_begin(NULL);
        Str name = app_display_path(app, od, scratch.arena);
        app_set_status(app,
                       "not saved: %.*s changed on disk since it was read; Save asks what to do",
                       STR_ARG(name));
        scratch_end(scratch);
        return false;
    }
    ASSERT(!od->path || (od->doc->path && !strcmp(od->path, od->doc->path)));
    if (!doc_save(od->doc, NULL)) {
        app_set_status(app, "cannot save: %s", strerror(errno));
        return false;
    }
    saved(app, od);
    return true;
}

// An editor showing the document: the active tab's when it does, so its undo has the change.
static Editor *doc_editor(App *app, const OpenDoc *od) {
    Tab *active = app_active_tab(app);
    if (active && active->od == od && active->kind == TAB_TEXT) return active->ed;
    Tab *other = app_doc_tab(app, od, true, false);
    return other ? other->ed : NULL;
}

// remove_trailing_whitespace_on_save and ensure_final_newline_on_save, as an edit that undo
// takes back.
static void whitespace_on_save(App *app, OpenDoc *od) {
    bool trim = app->settings.remove_trailing_whitespace_on_save;
    bool newline = app->settings.ensure_final_newline_on_save;
    if (!od->multi) editorconfig_on_save(app, od, &trim, &newline);
    if ((!trim && !newline) || od->multi || od->binary) return;
    Editor *ed = doc_editor(app, od);
    if (!ed) return;
    if (trim) editor_trim_trailing_whitespace(ed, true, is_markdown(app, od));
    if (newline) editor_ensure_final_newline(ed);
}

// With format on save, the file is written when the formatter has answered.
static bool save_doc(App *app, OpenDoc *od) {
    if (refuse_unsavable(app, od)) return false;
    whitespace_on_save(app, od);
    return assist_format_then_save(app, od) || app_save_now(app, od);
}

// --- questions about a save ---------------------------------------------------------
//
// A question is about the document that asked it (AppWindow.asked.save_od, let go with the
// document), whatever tab is in front when it is answered, and about the file as it was when
// it was asked: when that file changed meanwhile, it is asked about again.

static bool same_file_state(FileInfo a, FileInfo b) {
    return a.exists == b.exists && a.size == b.size && a.mtime_ns == b.mtime_ns;
}

static void ask_about_save(App *app, OpenDoc *od, const char *path, const char *title,
                           const char *const *choices, u32 count, PickAccept accept) {
    app->win->asked.save_od = od;
    snprintf(app->win->asked.save_path, sizeof app->win->asked.save_path, "%s", path);
    app->win->asked.save_seen = os_file_info(path);
    picker_choice(app, title, choices, count, accept);
}

// The document a save question was about, when the file it named is still as it was; NULL
// otherwise, when `again` has been called to ask once more.
static OpenDoc *answered_save(App *app, void (*again)(App *app, OpenDoc *od)) {
    OpenDoc *od = app->win->asked.save_od;
    app->win->asked.save_od = NULL;
    if (!od) return NULL;
    if (!same_file_state(os_file_info(app->win->asked.save_path), app->win->asked.save_seen)) {
        again(app, od);
        return NULL;
    }
    return od;
}

static void ask_conflict(App *app, OpenDoc *od);

static void conflict_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 2) return;
    OpenDoc *od = answered_save(app, ask_conflict);
    if (!od) return;
    if (item->ref == 0) {
        doc_accept_disk(od->doc);
        save_doc(app, od);
    } else if (item->ref == 1) {
        predict_not_typing(app, od);
        if (doc_reload(od->doc)) {
            od->conflict = false;
            localhist_record(app, od, "Reloaded from disk");
            app_set_status(app, "reloaded from disk (undo brings your changes back)");
        }
    }
}

// The file changed under us: never overwrite silently.
static void ask_conflict(App *app, OpenDoc *od) {
    static const char *const choices[] = {"Overwrite the file on disk",
                                          "Reload from disk, discarding my changes", "Cancel"};
    ask_about_save(app, od, od->path, "The file changed on disk since it was opened", choices, 3,
                   conflict_answer);
}

// Save of a document of a file: a file changed on disk is asked about first.
static void save_file(App *app, OpenDoc *od) {
    if (refuse_unsavable(app, od)) return;
    if (doc_disk_state(od->doc) == DISK_MODIFIED) {
        ask_conflict(app, od);
        return;
    }
    save_doc(app, od);
}

// Save As writes the document under `abs` (taken), which no other document has, and the
// document takes that name; nothing changes when the file cannot be written.
static void save_as_write(App *app, OpenDoc *od, char *abs) {
    if (refuse_unsavable(app, od) || app_refuse_unencodable(app, od)) {
        free(abs);
        return;
    }
    drop_waiting_format(od);
    if (!doc_save(od->doc, abs)) {
        app_set_status(app, "cannot save %s: %s", abs, strerror(errno));
        free(abs);
        return;
    }
    hot_exit_forget(app, od); // while it has the name its text was kept under
    free(od->path);
    od->path = abs;
    // The new name may mean another language.
    doc_attach_syntax(app, od);
    app_each_editor_tab(app, tab_apply_settings);
    saved(app, od);
}

static void ask_replace(App *app, OpenDoc *od);

static void replace_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref != 0) return;
    OpenDoc *od = answered_save(app, ask_replace);
    if (!od) return;
    if (app_find_doc(app, app->win->asked.save_path)) {
        app_set_status(app, "%s is already open", app->win->asked.save_path);
        return;
    }
    save_as_write(app, od, dup_cstr(app->win->asked.save_path));
}

// Save As named a file that exists (AppWindow.asked.save_path): it is replaced only when the
// person says so.
static void ask_replace(App *app, OpenDoc *od) {
    const char *path = app->win->asked.save_path;
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    char title[160], replace[96];
    snprintf(title, sizeof title, "%s exists: replace it?", name);
    snprintf(replace, sizeof replace, "Replace %s", name);
    const char *const choices[] = {replace, "Cancel"};
    char kept[sizeof app->win->asked.save_path];
    snprintf(kept, sizeof kept, "%s", path); // ask_about_save writes where `path` points
    ask_about_save(app, od, kept, title, choices, 2, replace_answer);
}

static void save_as_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    OpenDoc *od = app->win->asked.save_od;
    app->win->asked.save_od = NULL;
    text = str_trim(text);
    if (!od || !text.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *abs = absolute_path(app, str_cstr(scratch.arena, text));
    scratch_end(scratch);
    // Its own name: Save, with the question about a change on disk.
    if (od->path && !strcmp(abs, od->path)) {
        free(abs);
        save_file(app, od);
        return;
    }
    FileInfo info = os_file_info(abs);
    if (app_find_doc(app, abs) || (info.exists && info.is_dir)) {
        app_set_status(app, info.is_dir ? "%s is a folder" : "%s is already open", abs);
        free(abs);
        return;
    }
    if (!info.exists) {
        save_as_write(app, od, abs);
        return;
    }
    snprintf(app->win->asked.save_path, sizeof app->win->asked.save_path, "%s", abs);
    free(abs);
    ask_replace(app, od);
}

static void act_save_as(App *app, int a, int b) {
    NEED_ANY_TAB();
    OpenDoc *od = tab->od;
    if (od->hex) {
        app_set_status(app, "the hex editor writes the file it shows: it has no Save As");
        return;
    }
    if (od->title || refuse_unsavable(app, od)) return;
    picker_open(app, PICK_INPUT, "Save as (path, relative to the project)", save_as_answer);
    app->win->asked.save_od = od;
    if (od->path) {
        ArenaMark scratch = scratch_begin(NULL);
        editor_insert(app->win->picker.query, app_display_path(app, od, scratch.arena));
        scratch_end(scratch);
    }
}

static void act_save(App *app, int a, int b) {
    NEED_ANY_TAB();
    if (tab->od->hex) {
        hex_view_save(app, tab->od);
        return;
    }
    if (tab->od->title) {
        // Excerpts save the files they show; the rest has nothing to save.
        u32 saved_files = 0, skipped = 0;
        for (usize i = 0; i < tab->od->sources.len; i++) {
            OpenDoc *od = tab->od->sources.items[i];
            if (!needs_saving(od)) continue;
            if (doc_disk_state(od->doc) == DISK_MODIFIED || !save_doc(app, od))
                skipped++;
            else
                saved_files++;
        }
        app_set_status_as(app, ANNOUNCE_SAVE,
                          skipped ? "saved %u files, %u need attention" : "saved %u files",
                          saved_files, skipped);
        return;
    }
    if (refuse_unsavable(app, tab->od)) return;
    if (collab_save(app, tab->od)) return; // the host writes its own files
    if (!tab->od->path) {
        act_save_as(app, 0, 0);
        return;
    }
    save_file(app, tab->od);
}

// Save All asks nothing: a file that would need a question (no name yet, changed on disk) is
// left, and counted.
static void act_save_all(App *app, int now, int b) {
    u32 saved_files = 0, skipped = 0;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!needs_saving(od)) continue;
        if (od->hex) {
            if (hex_view_save(app, od))
                saved_files++;
            else
                skipped++;
        } else if (!od->path || doc_disk_state(od->doc) == DISK_MODIFIED)
            skipped++;
        else if (now ? app_save_now(app, od) : save_doc(app, od))
            saved_files++;
    }
    if (skipped)
        app_set_status_as(app, ANNOUNCE_SAVE, "saved %u files, %u need attention", saved_files,
                          skipped);
    else
        app_set_status_as(app, ANNOUNCE_SAVE, "saved %u files", saved_files);
}

// Tabs and panes.
static void act_new_file(App *app, int a, int b) {
    new_untitled(app);
    app->win->focus = FOCUS_EDITOR;
}
// A window of its own, with no folder, in this process and the size of this one.
static void act_new_window(App *app, int a, int b) {
    int x, y, width, height;
    window_frame(app->win->window, &x, &y, &width, &height, NULL);
    if (!wye_open_app(app->wye, NULL, true, width, height))
        app_set_status(app, "cannot open a new window");
}

// Tabs below `p` that show `od`.
static u32 pane_views(const Pane *p, const OpenDoc *od) {
    if (!p) return 0;
    if (p->split) return pane_views(p->a, od) + pane_views(p->b, od);
    u32 n = 0;
    for (usize i = 0; i < p->tabs.len; i++) n += p->tabs.items[i]->od == od;
    return n;
}

// Whether closing App.win lets go of `od`: no other window shows it and no tab of excerpts
// holds it.
static bool goes_with_window(App *app, const OpenDoc *od) {
    if (app->windows.len == 1) return true;
    const AppWindow *w = app->win;
    return od->refs == 0 && pane_views(w->root_pane, od) + pane_views(w->dock, od) == od->views;
}

// What closing App.win would lose or stop: the files with unsaved changes that only it shows,
// and whether a task still runs in its terminals; with the last window of a project also the
// program being debugged and an agent at work.
static u32 window_unsaved(App *app) {
    u32 unsaved = 0;
    // The last window closes its project, whose unsaved texts hot exit keeps for the next
    // time the folder is opened. A window closed beside others is gone for good: what only
    // it shows is asked about.
    bool last = app->windows.len == 1;
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i]->format_deadline_ns) app_save_now(app, app->docs.items[i]);
    if (last) hot_exit_flush(app);
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!goes_with_window(app, od)) continue;
        unsaved += last ? lost_on_exit(app, od) : needs_saving(od);
    }
    return unsaved;
}

static const char *window_running(App *app) {
    if (terminal_task_running(app)) return "a task is still running";
    if (app->windows.len > 1) return NULL;
    if (debug_running(app)) return "a program is being debugged";
    if (agent_activity(app) == AGENT_WORKING) return "an agent is still at work";
    return NULL;
}

static void close_window_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    // 0 saves first where there is something to save; the last choice is always Cancel.
    bool saving = app->win->picker.items.len == 3;
    if (item->ref + 1 >= app->win->picker.items.len) return;
    if (saving && item->ref == 0) {
        bool last = app->windows.len == 1;
        for (usize i = 0; i < app->docs.len; i++) {
            OpenDoc *od = app->docs.items[i];
            if (!goes_with_window(app, od)) continue;
            if (last ? !lost_on_exit(app, od) : !needs_saving(od)) continue;
            if (!od->path && !od->hex) {
                app_set_status(app, "not saved: use Save As first");
                return;
            }
            if (!app_save_now(app, od)) return; // the status bar says why
        }
    }
    app->win->closing = true;
    app->dirty = true;
}

// Closes this window. The project stays open while another window shows it; with its last
// window it is closed, and its language servers and whatever runs in it are stopped.
static void act_close_window(App *app, int a, int b) {
    u32 unsaved = window_unsaved(app);
    const char *running = app->peer.buf ? NULL : window_running(app);
    if ((!unsaved || app->peer.buf) && !running) {
        app->win->closing = true;
        app->dirty = true;
        return;
    }
    char title[160];
    if (unsaved && running)
        snprintf(title, sizeof title, "%u file%s unsaved changes, and %s", unsaved,
                 unsaved == 1 ? " has" : "s have", running);
    else if (unsaved)
        snprintf(title, sizeof title, "%u file%s unsaved changes", unsaved,
                 unsaved == 1 ? " has" : "s have");
    else
        snprintf(title, sizeof title, "%c%s", toupper((unsigned char)running[0]), running + 1);
    static const char *const saving[] = {"Save all and close the window",
                                         "Close the window without saving", "Cancel"};
    static const char *const stopping[] = {"Stop it and close the window", "Cancel"};
    picker_choice(app, title, unsaved ? saving : stopping, unsaved ? 3 : 2, close_window_answer);
}

// The window after this one, in the order they were opened.
static void act_cycle_windows(App *app, int a, int b) {
    App *to = app;
    AppWindow *w = wye_window_after(app->wye, app->win, &to);
    if (!w || w == app->win) return;
    wye_focus_window(app->wye, to, w);
}

static void act_minimize_window(App *app, int a, int b) {
    window_minimize(app->win->window);
}

static void act_bring_all_to_front(App *app, int a, int b) {
    Wye *wye = app->wye;
    AppWindow *mine = app->win;
    for (usize i = 0; i < wye->apps.len; i++)
        for (usize k = 0; k < wye->apps.items[i]->windows.len; k++)
            if (wye->apps.items[i]->windows.items[k] != mine)
                window_raise(wye->apps.items[i]->windows.items[k]->window);
    window_raise(mine->window); // last: it keeps the keys
}
static void act_toggle_performance(App *app, int a, int b) {
    perf_toggle(app);
}
static void act_toggle_keystrokes(App *app, int a, int b) {
    keycast_toggle(app);
}
static void act_toggle_shortcut_hints(App *app, int a, int b) {
    hints_toggle(app);
}
static void act_close_tab(App *app, int a, int b) {
    Pane *p = app->win->active_pane;
    if (p->tabs.len) app_close_tab(app, p, p->active, false);
}
static void act_cycle_tab(App *app, int delta, int b) {
    Pane *p = app->win->active_pane;
    if (p->tabs.len < 2) return;
    u32 n = (u32)p->tabs.len;
    app_activate(app, p, (p->active + n + (u32)delta) % n);
}
static void act_split(App *app, int dir, int b) {
    app_leave_dock(app);
    NEED_ANY_TAB();
    Pane *p = app->win->active_pane;
    // The pane becomes a split; its tabs move to the first half and the
    // second half opens another view of the same file.
    Pane *first = pane_new(p), *second = pane_new(p);
    first->tabs = p->tabs;
    first->active = p->active;
    first->tab_rects = p->tab_rects;
    memset(&p->tabs, 0, sizeof p->tabs);
    memset(&p->tab_rects, 0, sizeof p->tab_rects);
    p->split = true;
    p->dir = (UiDir)dir;
    p->ratio = 0.5f;
    p->a = first;
    p->b = second;
    Tab *view = tab_new(app, tab->od);
    editor_set_cursor(view->ed, sel_head(editor_primary(tab->ed)));
    view->view.wrap = tab->view.wrap;
    array_push(&second->tabs, view);
    app_activate(app, second, 0);
}

// The active pane, of files or of terminals, takes the room of every pane and dock, and gives it
// back the second time. panels_layout ends it when the focus or a dock changes.
static void act_toggle_zoom(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    AppWindow *w = app->win;
    app->dirty = true;
    if (w->zoom.pane) {
        w->zoom.pane = NULL;
        return;
    }
    w->zoom.pane = w->active_pane;
    for (u32 i = 0; i < SIDE_DOCKS; i++) w->zoom.docks[i] = w->docks[i].visible;
    w->zoom.terminal = w->dock_visible;
    // The keys go to the pane, not to a dock it hides.
    app_activate(app, w->active_pane, w->active_pane->active);
}
// --- moving tabs ---------------------------------------------------------------

static void collect_leaves(Pane *p, Pane **out, u32 *n);

static u32 pinned_count(const Pane *p, const Tab *besides) {
    u32 n = 0;
    for (usize i = 0; i < p->tabs.len; i++)
        n += p->tabs.items[i]->pinned && p->tabs.items[i] != besides;
    return n;
}

// Takes a tab out of its pane, which goes away when it was the last one (but the root pane
// and the dock stay).
static Tab *tab_take(App *app, Pane *from, u32 index) {
    Tab *t = from->tabs.items[index];
    array_remove(&from->tabs, index);
    if (from->active >= from->tabs.len && from->active > 0) from->active--;
    if (from->tabs.len == 0 && from != app->win->dock) pane_collapse(app, from);
    return t;
}

// Puts a tab into a pane at an index, kept on its side of the pinned ones.
static void tab_put(App *app, Pane *to, Tab *t, u32 at) {
    u32 pins = pinned_count(to, t);
    at = t->pinned ? MIN(at, pins) : CLAMP(at, pins, (u32)to->tabs.len);
    array_push(&to->tabs, t);
    memmove(to->tabs.items + at + 1, to->tabs.items + at,
            (to->tabs.len - 1 - at) * sizeof *to->tabs.items);
    to->tabs.items[at] = t;
    app_activate(app, to, at);
}

bool app_move_tab(App *app, Pane *from, u32 index, Pane *to, u32 at) {
    if (index >= from->tabs.len || (from == app->win->dock) != (to == app->win->dock)) return false;
    Tab *t = from->tabs.items[index];
    if (from == to) {
        // Taken out first, the places after it move down by one.
        array_remove(&from->tabs, index);
        tab_put(app, to, t, at > index ? at - 1 : at);
        return true;
    }
    tab_take(app, from, index);
    tab_put(app, to, t, at);
    return true;
}

bool app_split_with_tab(App *app, Pane *from, u32 index, Pane *target, DockSide edge) {
    if (index >= from->tabs.len || from == app->win->dock || target == app->win->dock) return false;
    if (from == target && from->tabs.len == 1) return false; // it would leave nothing behind
    Tab *t = tab_take(app, from, index);
    // As a split does, the pane becomes two; its tabs go to one half, this tab to the other.
    Pane *p = target, *old = pane_new(p), *fresh = pane_new(p);
    old->tabs = p->tabs;
    old->active = p->active;
    old->tab_rects = p->tab_rects;
    memset(&p->tabs, 0, sizeof p->tabs);
    memset(&p->tab_rects, 0, sizeof p->tab_rects);
    p->split = true;
    p->dir = edge == DOCK_LEFT || edge == DOCK_RIGHT ? UI_ROW : UI_COLUMN;
    p->ratio = 0.5f;
    bool fresh_first = edge == DOCK_LEFT || edge == DOCK_TOP;
    p->a = fresh_first ? fresh : old;
    p->b = fresh_first ? old : fresh;
    array_push(&fresh->tabs, t);
    app_activate(app, fresh, 0);
    app->win->focus = FOCUS_EDITOR;
    return true;
}

bool app_move_tab_to_window(App *app, Pane *from, u32 index, AppWindow *to, Pane *pane, u32 at) {
    AppWindow *src = app->win;
    if (index >= from->tabs.len || to == src) return false;
    if (from == src->dock) {
        app_set_status(app, "a tab of the dock stays in its window");
        return false;
    }
    if (!to && from == src->root_pane && from->tabs.len == 1) {
        app_set_status(app, "it is the only tab of this window");
        return false;
    }
    Tab *t = from->tabs.items[index];
    if (!to) {
        int x, y, width, height;
        window_frame(src->window, &x, &y, &width, &height, NULL);
        to = app_open_window(app, width, height, x + 28, y + 28);
        app->win = src;
        if (!to) {
            app_set_status(app, "cannot open a new window");
            return false;
        }
        pane = NULL;
    }
    // What this window holds on the tab is let go of, as when it closes.
    if (src->drag_tab == t) src->drag_tab = NULL;
    if (src->tab_drag.tab == t) memset(&src->tab_drag, 0, sizeof src->tab_drag);
    if (src->asked.close_tab == t) src->asked.close_tab = NULL;
    if (src->bars.what == t) src->bars.what = NULL;
    assist_close(app);
    menus_close(app);
    tab_take(app, from, index);
    app->win = to;
    if (!pane || pane == to->dock)
        pane = to->active_pane != to->dock ? to->active_pane : to->last_pane;
    tab_put(app, pane, t, MIN(at, (u32)pane->tabs.len));
    to->focus = FOCUS_EDITOR;
    app->win = src;
    wye_focus_window(app->wye, app, to);
    app->wye->menus_stale = true;
    return true;
}

static void act_move_tab_to_new_window(App *app, int a, int b) {
    NEED_ANY_TAB();
    app_move_tab_to_window(app, app->win->active_pane, app->win->active_pane->active, NULL, NULL,
                           0);
}

// A second window on this project, with nothing open in it yet.
static void act_new_window_on_project(App *app, int a, int b) {
    if (!wye_open_beside(app)) app_set_status(app, "cannot open a new window");
}

static void act_tab_move(App *app, int what, int b) {
    NEED_ANY_TAB();
    Pane *p = app->win->active_pane;
    u32 i = p->active;
    if (what == 0 && i > 0) {
        app_move_tab(app, p, i, p, i - 1);
    } else if (what == 1 && i + 1 < p->tabs.len) {
        app_move_tab(app, p, i, p, i + 2);
    } else if (what == 2) {
        Pane *leaves[64];
        u32 n = 0;
        collect_leaves(app->win->root_pane, leaves, &n);
        for (u32 k = 0; k < n && p != app->win->dock; k++) {
            if (leaves[k] != p) continue;
            Pane *next = leaves[(k + 1) % n];
            if (next == p)
                app_set_status(app, "there is no other pane: split first");
            else
                app_move_tab(app, p, i, next, (u32)next->tabs.len);
            break;
        }
    }
}

static void act_pin(App *app, int a, int b) {
    NEED_ANY_TAB();
    Pane *p = app->win->active_pane;
    tab->pinned = !tab->pinned;
    tab->preview = false; // a tab worth pinning is one to keep
    // A pinned tab joins the pinned ones at the left; unpinned, it goes just after them.
    array_remove(&p->tabs, p->active);
    tab_put(app, p, tab, pinned_count(p, tab));
}

static bool is_first_half(const Pane *p) {
    return p->parent && p->parent->a == p && !p->parent->b->split;
}

void app_open_preview(App *app, Tab *source) {
    OpenDoc *od = source->od;
    TabKind kind = preview_kind(od);
    // The pane to the right, made by a split when there is none.
    if (!is_first_half(app->win->active_pane)) {
        act_split(app, UI_ROW, 0);
        app->win->active_pane = app->win->active_pane->parent->a;
        // The second view of the text a split starts with becomes the preview.
        preview_turn_on(app, app->win->active_pane->parent->b->tabs.items[0]);
    }
    Pane *home = app->win->active_pane, *pane = home->parent->b;
    usize i = 0;
    while (i < pane->tabs.len &&
           (pane->tabs.items[i]->od != od || pane->tabs.items[i]->kind != kind))
        i++;
    if (i == pane->tabs.len) {
        Tab *t = tab_new(app, od);
        preview_turn_on(app, t);
        array_push(&pane->tabs, t);
    }
    app_activate(app, pane, (u32)i);
    app_activate(app, home, home->active); // typing goes on in the text
    app->win->focus = FOCUS_EDITOR;
}

static void collect_leaves(Pane *p, Pane **out, u32 *n) {
    if (p->split) {
        collect_leaves(p->a, out, n);
        collect_leaves(p->b, out, n);
    } else if (*n < 64) {
        out[(*n)++] = p;
    }
}
static void act_next_pane(App *app, int a, int b) {
    Pane *leaves[64];
    u32 n = 0;
    collect_leaves(app->win->root_pane, leaves, &n);
    if (app->win->dock_visible && n < 64) leaves[n++] = app->win->dock;
    for (u32 i = 0; i < n; i++) {
        if (leaves[i] == app->win->active_pane) {
            Pane *next = leaves[(i + 1) % n];
            app_activate(app, next, next->active);
            app->win->focus = FOCUS_EDITOR;
            return;
        }
    }
}
// The side panel that has the keyboard, or SIDE_COUNT.
static SidePanel focused_side(const App *app) {
    switch (app->win->focus) {
    case FOCUS_TREE:
        return SIDE_FILES;
    case FOCUS_GIT:
    case FOCUS_COMMIT:
        return SIDE_GIT;
    case FOCUS_DEBUG:
        return SIDE_DEBUG;
    case FOCUS_COLLAB:
        return SIDE_COLLAB;
    case FOCUS_AGENT:
        return SIDE_AGENT;
    case FOCUS_EXTENSIONS:
        return SIDE_EXTENSIONS;
    case FOCUS_OUTLINE:
        return SIDE_OUTLINE;
    case FOCUS_DATABASE:
        return SIDE_DATABASE;
    default:
        return SIDE_COUNT;
    }
}
DockSide app_panel_dock(const App *app, u32 panel) {
    u8 d = app->settings.panel_dock[panel];
    if (d != DOCK_DEFAULT) return (DockSide)d;
    if (panel == PANEL_TERMINAL) return DOCK_BOTTOM;
    return app->settings.sidebar_right ? DOCK_RIGHT : DOCK_LEFT;
}
SideDock *app_side_dock(App *app, SidePanel panel) {
    return &app->win->docks[app_panel_dock(app, panel) - 1];
}
SideDock *app_dock_at(App *app, f32 x, f32 y) {
    for (u32 i = 0; i < SIDE_DOCKS; i++)
        if (app->win->docks[i].visible && rect_contains(app->win->docks[i].rect, x, y))
            return &app->win->docks[i];
    return NULL;
}
// Takes the keyboard back from a panel in a dock that is no longer visible.
static void focus_out_of_hidden(App *app) {
    SidePanel f = focused_side(app);
    if (f != SIDE_COUNT && !app_side_shown(app, f)) app->win->focus = FOCUS_EDITOR;
}
void app_show_side(App *app, SidePanel panel) {
    SideDock *d = app_side_dock(app, panel);
    d->visible = true;
    d->side = panel;
    focus_out_of_hidden(app); // another panel of that dock may have had the keyboard
    app->dirty = true;
}
void app_hide_side(App *app, SidePanel panel) {
    app_side_dock(app, panel)->visible = false;
    focus_out_of_hidden(app);
    app->dirty = true;
}
void app_docks_init(App *app) {
    for (u32 i = 0; i < SIDE_DOCKS; i++) {
        SideDock *d = &app->win->docks[i];
        *d = (SideDock){0};
        bool across = i + 1 == DOCK_TOP || i + 1 == DOCK_BOTTOM;
        d->size = (across ? 240 : app->settings.sidebar_width) * app->win->scale;
        d->side = SIDE_COUNT;
        for (u32 p = 0; p < SIDE_COUNT && d->side == SIDE_COUNT; p++)
            if (app_panel_dock(app, p) == i + 1) d->side = (SidePanel)p;
        if (d->side == SIDE_COUNT) d->side = SIDE_FILES; // holds no panel: never shown
    }
    app_side_dock(app, SIDE_FILES)->visible = app->settings.show_sidebar && !app->no_project;
}
// The sidebar is the dock of the files.
static void act_sidebar(App *app, int a, int b) {
    SideDock *d = app_side_dock(app, SIDE_FILES);
    if (d->visible) {
        app_hide_side(app, SIDE_FILES);
    } else {
        if (app_side_dock(app, d->side) != d) d->side = SIDE_FILES; // moved elsewhere since
        d->visible = true;
        app->dirty = true;
    }
}
static void act_focus_tree(App *app, int a, int b) {
    app_show_side(app, SIDE_FILES);
    app->win->focus = app->win->focus == FOCUS_TREE ? FOCUS_EDITOR : FOCUS_TREE;
}
bool app_side_shown(const App *app, SidePanel panel) {
    const SideDock *d = &app->win->docks[app_panel_dock(app, panel) - 1];
    return d->visible && d->side == panel;
}
void app_toggle_side(App *app, SidePanel panel, Focus focus) {
    bool here = app_side_shown(app, panel) && app->win->focus == focus;
    app_show_side(app, panel);
    app->win->focus = here ? FOCUS_EDITOR : focus;
    app->dirty = true;
}

// The language of a file whose name does not tell.
static void language_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    NEED_TAB();
    OpenDoc *od = tab->od;
    od->language_chosen = item->ref != 0;
    // Asking the registry prepares the language's queries.
    od->language = item->ref > 1 ? registry_find(app->languages, str_from_cstr(item->label)) : NULL;
    doc_attach_syntax(app, od);
    app_each_editor_tab(app, tab_apply_settings);
}

// A language for a document whose name says nothing, such as the DDL of a table.
void app_set_language(App *app, OpenDoc *od, const char *name) {
    od->language_chosen = true;
    od->language = registry_find(app->languages, str_from_cstr(name));
    doc_attach_syntax(app, od);
    app_each_editor_tab(app, tab_apply_settings);
}

static void act_choose_encoding(App *app, int save, int b) {
    app_choose_encoding(app, save != 0);
}

static void act_choose_language(App *app, int a, int b) {
    NEED_TAB();
    if (tab->od->multi) return;
    array_clear(&app->win->picker.all);
    PickItem automatic = {.label = "automatic", .detail = "by the name of the file"};
    PickItem plain = {.label = "plain text", .ref = 1};
    array_push(&app->win->picker.all, automatic);
    array_push(&app->win->picker.all, plain);
    for (u32 i = 0; i < registry_count(app->languages); i++) {
        const Language *lang = registry_at(app->languages, i);
        Str name = language_name(lang);
        if (!language_has_grammar(lang) || str_eq(name, S("markdown_inline"))) continue;
        PickItem item = {.ref = i + 2};
        snprintf(item.label, sizeof item.label, "%.*s", STR_ARG(name));
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app, "Language of this file", language_answer);
}

// Pickers.
static void command_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    ExtCommandInfo ext_cmd;
    if (item->ref >= app_action_count()) {
        if (ext_command_at(app, item->ref - app_action_count(), &ext_cmd))
            app_run_action(app, ext_cmd.action);
        return;
    }
    app_run_action(app, app_action_name(item->ref));
}
static void act_palette(App *app, int a, int b) {
    picker_open(app, PICK_COMMANDS, "Run a command", command_answer);
}
// "path:line" and "path:line:col" go to that place in the file chosen.
static void file_answer(App *app, const PickItem *item, Str text) {
    u32 line, col;
    project_split_location(str_trim(text), &line, &col);
    assist_push_place(app);
    app_open_path_at(app, item->label, line, col);
}
// The agent is given a file: the one selected in the tree, or one chosen
// from the list of the project's files.
static void agent_file_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    agent_add_file(app, item->label);
}
static void act_agent_add_file(App *app, int from_tree, int b) {
    if (!from_tree) {
        picker_open(app, PICK_FILES, "Add a file to the agent thread", agent_file_answer);
        return;
    }
    const ProjectEntry *e =
        app->win->tree.at_root ? NULL : tree_entry(app, app->win->tree.selected);
    if (!e) {
        app_set_status(app, "select a file in the tree first");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str *several;
    u32 count = tree_targets(app, scratch.arena, &several);
    if (!count) agent_add_file(app, str_cstr(scratch.arena, e->path));
    // The files of a selection of several; its folders are not given.
    for (u32 i = 0; i < count; i++) {
        if (os_file_info(str_cstr(scratch.arena, several[i])).is_dir) continue;
        Str rel = project_rel_path(app->project, app->root, scratch.arena, several[i]);
        agent_add_file(app, str_cstr(scratch.arena, rel));
    }
    scratch_end(scratch);
}
static void act_find_file(App *app, int a, int b) {
    picker_open(app, PICK_FILES, "Open a file", file_answer);
}
static void line_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    NEED_TAB();
    ArenaMark scratch = scratch_begin(NULL);
    long line = strtol(str_cstr(scratch.arena, str_trim(text)), NULL, 10);
    scratch_end(scratch);
    if (line < 1) return;
    const Rope *rope = buf_text(tab->od->doc->buf);
    assist_push_place(app);
    editor_set_cursor(tab->ed, rope_line_start(rope, (u32)MIN(line - 1, 0x7fffffff)));
}
static void act_go_to_line(App *app, int a, int b) {
    if (hex_view_go_to_offset(app)) return; // a hex tab has offsets, not lines
    picker_open(app, PICK_INPUT, "Go to line", line_answer);
}
static void symbol_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    NEED_TAB();
    assist_push_place(app);
    editor_set_cursor(tab->ed, item->ref);
    app->win->focus = FOCUS_EDITOR;
}
static void act_go_to_symbol(App *app, int a, int b) {
    NEED_TAB();
    // Without a grammar the language server's outline has to do.
    const Language *lang = syntax_language(tab->od->syntax);
    if ((!lang || !language_has_grammar(lang)) && tab->od->lsp) {
        act_lsp(app, LSP_SYMBOLS, 0);
        return;
    }
    picker_open(app, PICK_SYMBOLS, "Go to symbol", symbol_answer);
}
static void act_select_node(App *app, int smaller, int b) {
    NEED_TAB();
    if (lspx_select(app, tab, smaller != 0)) return; // the server's ranges, without a grammar
    if (smaller)
        editor_select_smaller_node(tab->ed);
    else
        editor_select_larger_node(tab->ed);
}
static void act_picker_move(App *app, int delta, int b) {
    picker_move(app, delta);
}
static void act_picker_tab(App *app, int delta, int b) {
    UNUSED(b);
    Picker *p = &app->win->picker;
    u32 n = p->tab_count;
    if (n < 2) return;
    picker_set_tab(app, (p->tab + (delta > 0 ? 1 : n - 1)) % n);
}

static void act_picker_confirm(App *app, int a, int b) {
    picker_accept(app);
}

// File tree.
static void act_tree_move(App *app, int delta, int b) {
    tree_rows(app);
    FileTree *t = &app->win->tree;
    if (!t->rows.len) return;
    tree_unmark(app);
    t->at_root = false;
    i64 next = CLAMP((i64)t->selected + delta, 0, (i64)t->rows.len - 1);
    t->selected = (u32)next;
}
static void act_tree_expand(App *app, int expand, int b) {
    const ProjectEntry *e = tree_entry(app, app->win->tree.selected);
    if (!e) return;
    bool open = tree_is_open(app, e);
    if (e->is_dir && open != (expand != 0)) {
        tree_set_expanded(app, e, expand != 0);
    } else if (!expand) {
        // Left on a file or a closed folder goes to its parent: the row above, one level up
        // as drawn, since a chain of folders sharing a row counts as one level.
        const U32Array *depth = &app->win->tree.row_depth;
        u32 at = app->win->tree.selected;
        for (u32 row = at; at < depth->len && row-- > 0;) {
            if (tree_entry(app, row)->is_dir && depth->items[row] + 1 == depth->items[at]) {
                app->win->tree.selected = row;
                break;
            }
        }
    }
}
static void act_tree_open(App *app, int a, int b) {
    tree_activate(app, app->win->tree.selected, false);
}

// Configuration files.
static void act_open_config(App *app, int which, int b) {
    static const char *const names[] = {"settings.json", "keymap.json"};
    static const char *const templates[] = {
        "// Wye settings. Saved changes apply at once.\n{\n"
        "    \"font_size\": 13,\n    \"tab_width\": 4,\n    \"indent_width\": 4,\n"
        "    \"use_tabs\": false,\n    \"soft_wrap\": false,\n    \"show_sidebar\": true,\n"
        "    \"restore_session\": true,\n    \"file_icons\": true,\n    \"tab_icons\": false,\n"
        "    \"inline_blame\": true,\n"
        "    // From language servers (clangd, rust-analyzer, ...):\n"
        "    \"format_on_save\": false,\n    \"inlay_hints\": false,\n"
        "    \"semantic_highlighting\": true,\n"
        "    \"download_language_servers\": true,\n"
        "    // \"wye-dark\", \"wye-light\", another built-in theme (\"catppuccin-mocha\",\n"
        "    // \"gruvbox-light\", \"tokyo-night-storm\"...; see themes.md), or a file in themes/\n"
        "    \"theme\": \"wye-dark\"\n}\n",
        "// Wye keymap. Bindings here win over the defaults; null unbinds.\n"
        "// Contexts: editor, find, picker, tree. Leave it out for anywhere.\n[\n"
        "    {\n        \"context\": \"editor\",\n        \"bindings\": {\n"
        "            // \"cmd-d\": \"select-next-occurrence\"\n        }\n    }\n]\n"};
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = config_dir(scratch.arena);
    mkdir(str_cstr(scratch.arena, dir), 0755);
    char *path =
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/%s", STR_ARG(dir), names[which]));
    if (!os_file_info(path).exists) os_write_file(path, str_from_cstr(templates[which]));
    app_open_path(app, path);
    app->win->focus = FOCUS_EDITOR;
    scratch_end(scratch);
}

static void act_font(App *app, int delta, int b) {
    app->settings.font_size =
        CLAMP(delta == 0 ? 13 : app->settings.font_size + (f32)delta, 6.0f, 72.0f);
    app_update_fonts(app);
    app_each_editor_tab(app, tab_reveal);
}

// Quitting ends every window: the question is asked once, in the window that has the keys,
// about the unsaved files of all of them.
static void quit_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Wye *wye = app->wye;
    if (item->ref == 0) {
        bool clean = true;
        for (usize k = 0; k < wye->apps.len; k++) {
            App *each = wye->apps.items[k];
            act_save_all(each, 1, 0);
            for (usize i = 0; i < each->docs.len; i++)
                clean &= !lost_on_exit(each, each->docs.items[i]);
        }
        if (clean) wye->quit = true;
    } else if (item->ref == 1) {
        wye->quit = true;
    }
}

static void act_quit(App *app, int a, int b) {
    Wye *wye = app->wye;
    u32 unsaved = 0;
    char names[96] = "";
    ArenaMark scratch = scratch_begin(NULL);
    for (usize k = 0; k < wye->apps.len; k++) {
        App *each = wye->apps.items[k];
        if (each->peer.buf) continue;
        for (usize i = 0; i < each->docs.len; i++)
            if (each->docs.items[i]->format_deadline_ns) app_save_now(each, each->docs.items[i]);
        // With hot exit what is unsaved is written down now, and only what could not be is
        // asked about.
        hot_exit_flush(each);
        for (usize i = 0; i < each->docs.len; i++) {
            OpenDoc *od = each->docs.items[i];
            if (!lost_on_exit(each, od)) continue;
            // The first few by name, which is what tells the windows apart.
            Str name = base_name(app_display_path(each, od, scratch.arena));
            usize have = strlen(names);
            if (++unsaved <= 3 && have + name.len + 3 < sizeof names)
                snprintf(names + have, sizeof names - have, "%s%.*s", have ? ", " : "",
                         STR_ARG(name));
        }
    }
    scratch_end(scratch);
    if (unsaved == 0) {
        wye->quit = true;
        return;
    }
    static const char *const choices[] = {"Save all and quit", "Quit without saving", "Cancel"};
    char title[160];
    if (unsaved > 3)
        snprintf(title, sizeof title, "%u files have unsaved changes: %s and %u more", unsaved,
                 names, unsaved - 3);
    else
        snprintf(title, sizeof title, "%u file%s unsaved changes: %s", unsaved,
                 unsaved == 1 ? " has" : "s have", names);
    picker_choice(app, title, choices, 3, quit_answer);
}

static const Action k_actions[] = {
    {"move-left", act_move, MOVE_LEFT, 0},
    {"move-right", act_move, MOVE_RIGHT, 0},
    {"move-up", act_move, MOVE_UP, 0},
    {"move-down", act_move, MOVE_DOWN, 0},
    {"move-word-left", act_move, MOVE_WORD_LEFT, 0},
    {"move-word-right", act_move, MOVE_WORD_RIGHT, 0},
    {"move-line-start", act_move, MOVE_LINE_START, 0},
    {"move-line-end", act_move, MOVE_LINE_END, 0},
    {"move-page-up", act_move, MOVE_PAGE_UP, 0},
    {"move-page-down", act_move, MOVE_PAGE_DOWN, 0},
    {"move-document-start", act_move, MOVE_DOC_START, 0},
    {"move-document-end", act_move, MOVE_DOC_END, 0},
    {"select-left", act_move, MOVE_LEFT, 1},
    {"select-right", act_move, MOVE_RIGHT, 1},
    {"select-up", act_move, MOVE_UP, 1},
    {"select-down", act_move, MOVE_DOWN, 1},
    {"select-word-left", act_move, MOVE_WORD_LEFT, 1},
    {"select-word-right", act_move, MOVE_WORD_RIGHT, 1},
    {"select-line-start", act_move, MOVE_LINE_START, 1},
    {"select-line-end", act_move, MOVE_LINE_END, 1},
    {"select-page-up", act_move, MOVE_PAGE_UP, 1},
    {"select-page-down", act_move, MOVE_PAGE_DOWN, 1},
    {"select-document-start", act_move, MOVE_DOC_START, 1},
    {"select-document-end", act_move, MOVE_DOC_END, 1},
    {"select-all", act_select_all, 0, 0},
    {"delete-left", act_delete, MOVE_LEFT, 0},
    {"delete-right", act_delete, MOVE_RIGHT, 0},
    {"delete-word-left", act_delete, MOVE_WORD_LEFT, 0},
    {"delete-word-right", act_delete, MOVE_WORD_RIGHT, 0},
    {"delete-line-start", act_delete, MOVE_LINE_START, 0},
    {"delete-line-end", act_delete, MOVE_LINE_END, 0},
    {"newline", act_newline, 0, 0},
    {"indent", act_tab, 0, 0},
    {"toggle-comment", act_comment, 0, 0},
    {"move-line-up", act_lines, 0, 0},
    {"move-line-down", act_lines, 1, 0},
    {"duplicate-line-up", act_lines, 2, 0},
    {"duplicate-line-down", act_lines, 3, 0},
    {"delete-line", act_lines, 4, 0},
    {"join-lines", act_lines, 5, 0},
    {"insert-line-above", act_lines, 6, 0},
    {"insert-line-below", act_lines, 7, 0},
    {"toggle-block-comment", act_comment, 1, 0},
    {"outdent", act_tab, 1, 0},
    {"undo", act_undo, 0, 0},
    {"redo", act_undo, 1, 0},
    {"soft-undo", act_undo, 0, 1},
    {"soft-redo", act_undo, 1, 1},
    {"copy", act_copy, 0, 0},
    {"cut", act_copy, 1, 0},
    {"paste", act_paste, 0, 0},
    {"add-cursor-above", act_add_cursor, -1, 0},
    {"add-cursor-below", act_add_cursor, 1, 0},
    {"select-next-occurrence", act_next_occurrence, 0, 0},
    {"skip-occurrence", act_next_occurrence, 1, 0},
    {"expand-selection-to-line", act_expand_selection, 0, 0},
    {"expand-selection-to-brackets", act_expand_selection, 1, 0},
    {"expand-selection-to-indentation", act_expand_selection, 2, 0},
    {"expand-selection-to-tag", act_expand_selection, 3, 0},
    {"transpose", act_transpose, 0, 0},
    {"wrap-paragraph", act_wrap_paragraph, 0, 0},
    {"select-all-occurrences", act_all_occurrences, 0, 0},
    {"find-select-all", act_find_select_all, 0, 0},
    {"select-column-up", act_column, MOVE_UP, 0},
    {"select-column-down", act_column, MOVE_DOWN, 0},
    {"select-column-left", act_column, MOVE_LEFT, 0},
    {"select-column-right", act_column, MOVE_RIGHT, 0},
    {"convert-to-uppercase", act_case, CASE_UPPER, 0},
    {"convert-to-lowercase", act_case, CASE_LOWER, 0},
    {"convert-to-title-case", act_case, CASE_TITLE, 0},
    {"convert-to-snake-case", act_case, CASE_SNAKE, 0},
    {"convert-to-camel-case", act_case, CASE_CAMEL, 0},
    {"convert-to-kebab-case", act_case, CASE_KEBAB, 0},
    {"swap-case", act_case, CASE_SWAP, 0},
    {"sort-lines", act_order_lines, LINES_SORT, 0},
    {"sort-lines-case-insensitive", act_order_lines, LINES_SORT_NOCASE, 0},
    {"reverse-lines", act_order_lines, LINES_REVERSE, 0},
    {"unique-lines", act_order_lines, LINES_UNIQUE, 0},
    {"trim-trailing-whitespace", act_trim, 0, 0},
    {"cancel", act_escape, 0, 0},
    {"find", act_find, 0, 0},
    {"replace", act_find, 1, 0},
    {"find-next", act_find_next, 0, 0},
    {"find-previous", act_find_next, 1, 0},
    {"find-confirm", act_find_enter, 0, 0},
    {"replace-all", act_find_enter, 1, 0},
    {"find-switch-field", act_find_switch, 0, 0},
    {"find-toggle-case", act_find_toggle, FIND_CASE, 0},
    {"find-toggle-word", act_find_toggle, FIND_WORD, 0},
    {"find-toggle-regex", act_find_toggle, FIND_REGEX, 0},
    {"toggle-fold", act_fold, 0, 0},
    {"jump-to-bracket", act_bracket, 0, 0},
    {"toggle-wrap", act_wrap, 0, 0},
    {"scroll-up", act_scroll, -1, 0},
    {"scroll-down", act_scroll, 1, 0},
    {"go-to-line", act_go_to_line, 0, 0},
    {"go-to-symbol", act_go_to_symbol, 0, 0},
    {"select-larger-syntax-node", act_select_node, 0, 0},
    {"select-smaller-syntax-node", act_select_node, 1, 0},
    {"save", act_save, 0, 0},
    {"save-as", act_save_as, 0, 0},
    {"save-all", act_save_all, 0, 0},
    {"reopen-with-encoding", act_choose_encoding, 0, 0},
    {"save-with-encoding", act_choose_encoding, 1, 0},
    {"local-history", act_local_history, LOCALHIST_SHOW, 0},
    {"local-history-restore-deleted", act_local_history, LOCALHIST_DELETED, 0},
    {"local-history-put-label", act_local_history, LOCALHIST_LABEL, 0},
    {"new-file", act_new_file, 0, 0},
    {"new-window", act_new_window, 0, 0},
    {"close-window", act_close_window, 0, 0},
    {"cycle-windows", act_cycle_windows, 0, 0},
    {"minimize-window", act_minimize_window, 0, 0},
    {"bring-all-to-front", act_bring_all_to_front, 0, 0},
    {"move-tab-to-new-window", act_move_tab_to_new_window, 0, 0},
    {"new-window-on-project", act_new_window_on_project, 0, 0},
    {"open-folder-in-new-window", act_file, FILE_OPEN_FOLDER_DIALOG, 1},
    {"open-recent-in-new-window", act_file, FILE_OPEN_RECENT, 1},
    {"toggle-keystrokes", act_toggle_keystrokes, 0, 0},
    {"toggle-shortcut-hints", act_toggle_shortcut_hints, 0, 0},
    {"toggle-zen-mode", act_zen, 0, 0},
    {"modal-editing-off", act_modal_editing, 0, 0},
    {"modal-editing-vim", act_modal_editing, 1, 0},
    {"modal-editing-helix", act_modal_editing, 2, 0},
    {"modal-normal-mode", act_modal_mode, 0, 0},
    {"modal-insert-mode", act_modal_mode, 1, 0},
    {"macro-toggle-recording", act_macro, MACRO_TOGGLE_RECORDING, 0},
    {"macro-play", act_macro, MACRO_PLAY, 0},
    {"macro-save", act_macro, MACRO_SAVE, 0},
    {"macro-run", act_macro, MACRO_RUN, 0},
    {"toggle-performance", act_toggle_performance, 0, 0},
    {"toggle-telemetry", act_telemetry, TELEMETRY_TOGGLE, 0},
    {"telemetry-reports", act_telemetry, TELEMETRY_REPORTS, 0},
    {"telemetry-export", act_telemetry, TELEMETRY_EXPORT, 0},
    {"telemetry-clear", act_telemetry, TELEMETRY_CLEAR, 0},
    {"find-file", act_find_file, 0, 0},
    {"command-palette", act_palette, 0, 0},
    {"focus-next-region", act_a11y, A11Y_ACT_NEXT_REGION, 0},
    {"focus-previous-region", act_a11y, A11Y_ACT_PREVIOUS_REGION, 0},
    {"focus-next-control", act_a11y, A11Y_ACT_NEXT_CONTROL, 0},
    {"focus-previous-control", act_a11y, A11Y_ACT_PREVIOUS_CONTROL, 0},
    {"toggle-tab-moves-focus", act_a11y, A11Y_ACT_TAB_MOVES_FOCUS, 0},
    {"context-menu", act_a11y, A11Y_ACT_CONTEXT_MENU, 0},
    {"read-as-text", act_a11y, A11Y_ACT_READ_AS_TEXT, 0},
    {"accessibility-help", act_a11y, A11Y_ACT_HELP, 0},
    {"accessibility-where", act_a11y, A11Y_ACT_WHERE, 0},
    {"close-tab", act_close_tab, 0, 0},
    {"next-tab", act_cycle_tab, 1, 0},
    {"previous-tab", act_cycle_tab, -1, 0},
    {"tab-switcher", act_tab_switcher, 0, 0},
    {"inline-assist", act_inline_assist, 0, 0},
    {"inline-assist-cancel", act_inline_assist_cancel, 0, 0},
    {"emmet-expand", act_emmet_expand, 0, 0},
    {"emmet-expand-or-tab", act_emmet_expand, 1, 0},
    {"expand-template", act_expand_template, 0, 0},
    {"insert-template", act_insert_template, 0, 0},
    {"surround-with-template", act_surround_with_template, 0, 0},
    {"extract-method", act_extract_method, 0, 0},
    {"change-signature", act_change_signature, 0, 0},
    {"move-definition", act_move_definition, 0, 0},
    {"agent-mention", act_agent_mention, 0, 0},
    {"agent-mention-symbol", act_agent_mention, 1, 0},
    {"agent-mention-thread", act_agent_mention, 2, 0},
    {"agent-mention-rule", act_agent_mention, 3, 0},
    {"agent-slash-command", act_agent_slash, 0, 0},
    {"agent-rules-library", act_agent_rules_library, 0, 0},
    {"agent-web-rules", act_agent_web_rules, 0, 0},
    {"agent-browser-show", act_agent_browser, AGENT_BROWSER_SHOW, 0},
    {"agent-browser-take-over", act_agent_browser, AGENT_BROWSER_TAKE_OVER, 0},
    {"agent-browser-screenshot", act_agent_browser, AGENT_BROWSER_SCREENSHOT, 0},
    {"agent-browser-record", act_agent_browser, AGENT_BROWSER_RECORD, 0},
    {"agent-browser-close", act_agent_browser, AGENT_BROWSER_CLOSE, 0},
    {"agent-new-rule", act_agent_new_rule, 0, 0},
    {"agent-toggle-default-rule", act_agent_toggle_default_rule, 0, 0},
    {"agent-profile", act_agent_profile, 0, 0},
    {"agent-reasoning", act_agent_reasoning, 0, 0},
    {"mcp-servers", act_mcp_servers, 0, 0},
    {"mcp-sign-out", act_mcp_servers, 1, 0},
    {"agent-restore-checkpoint", act_agent_restore_checkpoint, 0, 0},
    {"tab-switcher-previous", act_tab_switcher, 1, 0},
    {"split-right", act_split, UI_ROW, 0},
    {"split-down", act_split, UI_COLUMN, 0},
    {"toggle-zoom", act_toggle_zoom, 0, 0},
    {"focus-next-pane", act_next_pane, 0, 0},
    {"toggle-sidebar", act_sidebar, 0, 0},
    {"toggle-file-sizes", act_toggle_file_sizes, 0, 0},
    {"focus-file-tree", act_focus_tree, 0, 0},
    {"toggle-file-tree", act_status, STATUS_FILES, 0},
    {"toggle-git-panel", act_status, STATUS_GIT, 0},
    {"language-servers", act_status, STATUS_SERVERS, 0},
    {"choose-language", act_choose_language, 0, 0},
    {"picker-next", act_picker_move, 1, 0},
    {"picker-previous", act_picker_move, -1, 0},
    {"picker-confirm", act_picker_confirm, 0, 0},
    {"picker-next-tab", act_picker_tab, 1, 0},
    {"picker-previous-tab", act_picker_tab, -1, 0},
    {"tree-next", act_tree_move, 1, 0},
    {"tree-select-next", act_tree_extend, 1, 0},
    {"tree-select-previous", act_tree_extend, -1, 0},
    {"tree-select-all", act_tree_select_all, 0, 0},
    {"tree-previous", act_tree_move, -1, 0},
    {"tree-expand", act_tree_expand, 1, 0},
    {"tree-collapse", act_tree_expand, 0, 0},
    {"tree-open", act_tree_open, 0, 0},
    {"open-settings", act_open_config, 0, 0},
    {"open-keymap", act_open_config, 1, 0},
    {"open-default-settings", act_open_defaults, 0, 0},
    {"open-settings-editor", act_settings_view, SETTINGS_VIEW_OPEN, 0},
    {"settings-focus-search", act_settings_view, SETTINGS_VIEW_FOCUS_SEARCH, 0},
    {"settings-reset-key", act_settings_view, SETTINGS_VIEW_RESET, 0},
    {"settings-edit-in-json", act_settings_view, SETTINGS_VIEW_EDIT_JSON, 0},
    {"settings-apply", act_settings_view, SETTINGS_VIEW_APPLY, 0},
    {"settings-escape", act_settings_view, SETTINGS_VIEW_ESCAPE, 0},
    {"settings-choose-language", act_settings_view, SETTINGS_VIEW_LANGUAGE, 0},
    {"choose-theme", act_choose_theme, 0, 0},
    {"choose-icon-theme", act_choose_theme, 1, 0},
    {"settings-scroll-up", act_settings_view, SETTINGS_VIEW_SCROLL, -1},
    {"settings-scroll-down", act_settings_view, SETTINGS_VIEW_SCROLL, 1},
    {"settings-page-up", act_settings_view, SETTINGS_VIEW_SCROLL, -2},
    {"settings-page-down", act_settings_view, SETTINGS_VIEW_SCROLL, 2},
    {"open-default-keymap", act_open_defaults, 1, 0},
    {"configure-snippets", act_configure_snippets, 0, 0},
    {"font-bigger", act_font, 1, 0},
    {"font-smaller", act_font, -1, 0},
    {"font-reset", act_font, 0, 0},
    {"complete", act_lsp, LSP_COMPLETE, 0},
    {"completion-next", act_completion, 1, 0},
    {"completion-previous", act_completion, -1, 0},
    {"completion-accept", act_lsp, LSP_ACCEPT, 0},
    {"completion-confirm", act_lsp, LSP_ACCEPT, 1}, // a new line when the word is complete
    {"hover", act_lsp, LSP_HOVER, 0},
    {"signature-help", act_lsp, LSP_SIGNATURE, 0},
    {"go-to-definition", act_lsp, LSP_DEFINITION, 0},
    {"go-to-type-definition", act_lsp, LSP_TYPE_DEFINITION, 0},
    {"go-to-implementation", act_lsp, LSP_IMPLEMENTATION, 0},
    {"find-references", act_lsp, LSP_REFERENCES, 0},
    {"language-server-symbols", act_lsp, LSP_SYMBOLS, 0},
    {"rename", act_lsp, LSP_RENAME, 0},
    {"code-actions", act_lsp, LSP_CODE_ACTION, 0},
    {"format-document", act_lsp, LSP_FORMAT, 0},
    {"problems", act_lsp, LSP_PROBLEMS, 0},
    {"next-problem", act_lsp, LSP_PROBLEM_NEXT, 0},
    {"previous-problem", act_lsp, LSP_PROBLEM_NEXT, 1},
    {"go-back", act_lsp, LSP_BACK, 0},
    {"go-forward", act_lsp, LSP_FORWARD, 0},
    {"toggle-inlay-hints", act_lsp, LSP_TOGGLE_HINTS, 0},
    {"restart-language-servers", act_lsp, LSP_RESTART, 0},
    {"trust-folder", act_lsp, LSP_TRUST, 0},
    {"about", act_about, 0, 0},
    {"check-for-updates", act_update, UPDATE_CHECK, 0},
    {"toggle-update", act_update, UPDATE_TOGGLE, 0},
    {"update-view", act_update, UPDATE_VIEW, 0},
    {"update-copy-command", act_update, UPDATE_COPY, 0},
    {"update-skip", act_update, UPDATE_SKIP, 0},
    {"git-panel", act_git, GIT_PANEL, 0},
    {"git-previous-file", act_git, GIT_UP, 0},
    {"git-next-file", act_git, GIT_DOWN, 0},
    {"git-toggle-staged", act_git, GIT_TOGGLE, 0},
    {"git-open-file-diff", act_git, GIT_OPEN, 0},
    {"git-commit-message", act_git, GIT_MESSAGE, 0},
    {"git-stage-all", act_git, GIT_STAGE_ALL, 0},
    {"git-unstage-all", act_git, GIT_UNSTAGE_ALL, 0},
    {"git-commit", act_git, GIT_COMMIT, 0},
    {"git-project-diff", act_git, GIT_DIFF, 0},
    {"git-stage-hunk", act_git, GIT_STAGE_HUNK, 0},
    {"git-unstage-hunk", act_git, GIT_UNSTAGE_HUNK, 0},
    {"git-revert-hunk", act_git, GIT_REVERT_HUNK, 0},
    {"git-show-change", act_git, GIT_SHOW_HUNK, 0},
    {"git-next-change", act_git, GIT_NEXT_HUNK, 0},
    {"git-previous-change", act_git, GIT_PREVIOUS_HUNK, 0},
    {"git-switch-branch", act_git, GIT_BRANCH, 0},
    {"git-push", act_git, GIT_PUSH, 0},
    {"git-pull", act_git, GIT_PULL, 0},
    {"git-fetch", act_git, GIT_FETCH, 0},
    {"git-file-history", act_git, GIT_HISTORY, 0},
    {"git-restore-file", act_git, GIT_RESTORE, 0},
    {"git-ignore-file", act_git, GIT_IGNORE, 0},
    {"git-amend", act_git, GIT_AMEND, 0},
    {"git-stage-lines", act_git, GIT_STAGE_LINES, 0},
    {"git-stash", act_git, GIT_STASH, 0},
    {"git-stash-pop", act_git, GIT_STASH_POP, 0},
    {"git-stash-apply", act_git, GIT_STASH_APPLY, 0},
    {"git-stash-drop", act_git, GIT_STASH_DROP, 0},
    {"git-mark-resolved", act_git, GIT_MARK_RESOLVED, 0},
    {"git-continue", act_git, GIT_CONTINUE, 0},
    {"git-abort", act_git, GIT_ABORT, 0},
    {"git-log", act_git, GIT_LOG, 0},
    {"git-log-show-commit", act_git, GIT_LOG_SHOW, 0},
    {"git-log-cherry-pick", act_git, GIT_LOG_CHERRY_PICK, 0},
    {"git-log-copy-hash", act_git, GIT_LOG_COPY_HASH, 0},
    {"git-push-force", act_git, GIT_PUSH_FORCE, 0},
    {"git-pull-rebase", act_git, GIT_PULL_BY_REBASE, 0},
    {"git-pull-merge", act_git, GIT_PULL_BY_MERGE, 0},
    {"git-generate-message", act_git, GIT_GENERATE_MESSAGE, 0},
    {"git-show-line-commit", act_git, GIT_LINE_COMMIT, 0},
    {"git-log-search", act_git, GIT_LOG_SEARCH, 0},
    {"git-rebase-interactive", act_git, GIT_REBASE_INTERACTIVE, 0},
    {"rebase-pick", act_git, GIT_REBASE_SET, REBASE_PICK},
    {"rebase-reword", act_git, GIT_REBASE_SET, REBASE_REWORD},
    {"rebase-edit", act_git, GIT_REBASE_SET, REBASE_EDIT},
    {"rebase-squash", act_git, GIT_REBASE_SET, REBASE_SQUASH},
    {"rebase-fixup", act_git, GIT_REBASE_SET, REBASE_FIXUP},
    {"rebase-drop", act_git, GIT_REBASE_SET, REBASE_DROP},
    {"rebase-move-up", act_git, GIT_REBASE_MOVE, -1},
    {"rebase-move-down", act_git, GIT_REBASE_MOVE, 1},
    {"rebase-start", act_git, GIT_REBASE_START, 0},
    {"git-log-compare", act_git, GIT_LOG_COMPARE, 0},
    {"git-line-history", act_git, GIT_LINE_HISTORY, 0},
    {"git-merge-branch", act_git, GIT_MERGE_BRANCH, 0},
    {"git-rebase-branch", act_git, GIT_REBASE_BRANCH, 0},
    {"git-toggle-blame", act_git, GIT_TOGGLE_BLAME, 0},
    {"conflict-use-ours", act_conflict, CONFLICT_ACT_OURS, 0},
    {"conflict-use-theirs", act_conflict, CONFLICT_ACT_THEIRS, 0},
    {"conflict-use-both", act_conflict, CONFLICT_ACT_BOTH, 0},
    {"conflict-use-base", act_conflict, CONFLICT_ACT_BASE, 0},
    {"conflict-resolve-with-agent", act_conflict, CONFLICT_ACT_AGENT, 0},
    {"conflict-next", act_conflict, CONFLICT_ACT_NEXT, 0},
    {"conflict-merge-editor", act_merge, MERGE_TOGGLE, 0},
    {"merge-reset-result", act_merge, MERGE_RESET, 0},
    {"hosting-pull-requests", act_hosting, HOSTING_PULLS, 0},
    {"hosting-refresh", act_hosting, HOSTING_REFRESH, 0},
    {"hosting-submit-review", act_hosting, HOSTING_SUBMIT, 0},
    {"hosting-checks", act_hosting, HOSTING_CHECKS, 0},
    {"hosting-rerun-check", act_hosting, HOSTING_RERUN, 0},
    {"hosting-open-log-line", act_hosting, HOSTING_OPEN_LOG_LINE, 0},
    {"hosting-pull-menu", act_hosting, HOSTING_MENU, 0},
    {"hosting-comment", act_hosting, HOSTING_COMMENT, 0},
    {"conflict-previous", act_conflict, CONFLICT_ACT_PREVIOUS, 0},
    {"toggle-terminal", act_terminal, TERMINAL_TOGGLE, 0},
    {"new-terminal", act_terminal, TERMINAL_NEW, 0},
    {"open-in-terminal", act_terminal, TERMINAL_HERE, 0},
    {"terminal-copy", act_terminal, TERMINAL_COPY, 0},
    {"terminal-paste", act_terminal, TERMINAL_PASTE, 0},
    {"terminal-clear", act_terminal, TERMINAL_CLEAR, 0},
    {"terminal-rename", act_terminal, TERMINAL_RENAME, 0},
    {"terminal-page-up", act_terminal, TERMINAL_PAGE_UP, 0},
    {"terminal-page-down", act_terminal, TERMINAL_PAGE_DOWN, 0},
    {"spawn-task", act_terminal, TASK_SPAWN, 0},
    {"run-last-task", act_terminal, TASK_AGAIN, 0},
    {"run-at-cursor", act_tests, TESTS_RUN_HERE, 0},
    {"debug-at-cursor", act_tests, TESTS_DEBUG_HERE, 0},
    {"run-at-cursor-with-coverage", act_tests, TESTS_COVERAGE_HERE, 0},
    {"python-choose-interpreter", act_python, PYTHON_CHOOSE, 0},
    {"python-refresh-interpreter", act_python, PYTHON_REFRESH, 0},
    {"python-create-environment", act_python, PYTHON_CREATE_ENV, 0},
    {"python-install-dependencies", act_python, PYTHON_INSTALL_DEPS, 0},
    {"python-install-package", act_python, PYTHON_INSTALL_PACKAGE, 0},
    {"python-show-packages", act_python, PYTHON_SHOW_PACKAGES, 0},
    {"python-upgrade-package", act_python, PYTHON_UPGRADE_PACKAGE, 0},
    {"python-uninstall-package", act_python, PYTHON_UNINSTALL_PACKAGE, 0},
    {"notebook-run-cell", act_notebook, NOTEBOOK_RUN, 0},
    {"notebook-run-cell-and-advance", act_notebook, NOTEBOOK_RUN_ADVANCE, 0},
    {"notebook-add-cell-above", act_notebook, NOTEBOOK_ADD_ABOVE, 0},
    {"notebook-add-cell-below", act_notebook, NOTEBOOK_ADD_BELOW, 0},
    {"notebook-delete-cell", act_notebook, NOTEBOOK_DELETE, 0},
    {"notebook-move-cell-up", act_notebook, NOTEBOOK_MOVE_UP, 0},
    {"notebook-move-cell-down", act_notebook, NOTEBOOK_MOVE_DOWN, 0},
    {"notebook-cell-to-code", act_notebook, NOTEBOOK_TO_CODE, 0},
    {"notebook-cell-to-markdown", act_notebook, NOTEBOOK_TO_MARKDOWN, 0},
    {"notebook-clear-outputs", act_notebook, NOTEBOOK_CLEAR_OUTPUTS, 0},
    {"notebook-clear-all-outputs", act_notebook, NOTEBOOK_CLEAR_ALL, 0},
    {"notebook-toggle-raw", act_notebook, NOTEBOOK_TOGGLE_RAW, 0},
    {"notebook-select-previous-cell", act_notebook, NOTEBOOK_SELECT_PREVIOUS, 0},
    {"notebook-select-next-cell", act_notebook, NOTEBOOK_SELECT_NEXT, 0},
    {"notebook-edit-cell", act_notebook, NOTEBOOK_EDIT_CELL, 0},
    {"notebook-leave-cell", act_notebook, NOTEBOOK_LEAVE_CELL, 0},
    {"notebook-run-all-cells", act_notebook_kernel, NOTEBOOK_KERNEL_RUN_ALL, 0},
    {"notebook-interrupt-kernel", act_notebook_kernel, NOTEBOOK_KERNEL_INTERRUPT, 0},
    {"notebook-restart-kernel", act_notebook_kernel, NOTEBOOK_KERNEL_RESTART, 0},
    {"notebook-restart-kernel-and-run-all", act_notebook_kernel, NOTEBOOK_KERNEL_RESTART_RUN_ALL,
     0},
    {"notebook-shut-down-kernel", act_notebook_kernel, NOTEBOOK_KERNEL_SHUT_DOWN, 0},
    {"notebook-submit-input", act_notebook_kernel, NOTEBOOK_KERNEL_SUBMIT_INPUT, 0},
    {"notebook-view-as-table", act_notebook_kernel, NOTEBOOK_KERNEL_VIEW_AS_TABLE, 0},
    {"python-run-cell", act_python, PYTHON_RUN_CELL, 0},
    {"python-run-cell-and-advance", act_python, PYTHON_RUN_CELL_ADVANCE, 0},
    {"python-run-all-cells", act_python, PYTHON_RUN_ALL_CELLS, 0},
    {"python-restart-console", act_python, PYTHON_RESTART_CONSOLE, 0},
    {"test-run-again", act_tests, TESTS_AGAIN, 0},
    {"test-run-failed", act_tests, TESTS_FAILED_AGAIN, 0},
    {"test-results", act_tests, TESTS_RESULTS, 0},
    {"pick-color", act_pick_color, 0, 0},
    {"open-in-hex-editor", act_hex, HEX_OPEN, 0},
    {"hex-left", act_hex, HEX_LEFT, 0},
    {"hex-right", act_hex, HEX_RIGHT, 0},
    {"hex-up", act_hex, HEX_UP, 0},
    {"hex-down", act_hex, HEX_DOWN, 0},
    {"hex-page-up", act_hex, HEX_PAGE_UP, 0},
    {"hex-page-down", act_hex, HEX_PAGE_DOWN, 0},
    {"hex-row-start", act_hex, HEX_ROW_START, 0},
    {"hex-row-end", act_hex, HEX_ROW_END, 0},
    {"hex-file-start", act_hex, HEX_FILE_START, 0},
    {"hex-file-end", act_hex, HEX_FILE_END, 0},
    {"hex-switch-column", act_hex, HEX_SWITCH_COLUMN, 0},
    {"hex-go-to-offset", act_hex, HEX_GO_TO_OFFSET, 0},
    {"bookmark-toggle", act_bookmark, BOOKMARK_TOGGLE, 0},
    {"bookmark-next", act_bookmark, BOOKMARK_NEXT, 0},
    {"bookmark-previous", act_bookmark, BOOKMARK_PREVIOUS, 0},
    {"bookmark-list", act_bookmark, BOOKMARK_LIST, 0},
    {"bookmark-clear-file", act_bookmark, BOOKMARK_CLEAR_FILE, 0},
    {"bookmark-clear-all", act_bookmark, BOOKMARK_CLEAR_ALL, 0},
    {"coverage-load", act_coverage, COVERAGE_LOAD, 0},
    {"coverage-clear", act_coverage, COVERAGE_CLEAR, 0},
    {"coverage-toggle", act_coverage, COVERAGE_TOGGLE, 0},
    {"coverage-open-summary", act_coverage, COVERAGE_SUMMARY, 0},
    {"coverage-next-uncovered", act_coverage, COVERAGE_NEXT, 0},
    {"coverage-previous-uncovered", act_coverage, COVERAGE_PREVIOUS, 0},
    {"coverage-show-line", act_coverage, COVERAGE_SHOW_LINE, 0},
    {"coverage-filter", act_coverage, COVERAGE_FILTER, 0},
    {"coverage-export", act_coverage, COVERAGE_EXPORT, 0},
    {"test-show-failures", act_tests, TESTS_FAILURES, 0},
    {"edit-tasks", act_terminal, TASK_EDIT, 0},
    {"serial-monitor", act_device, DEVICE_MONITOR, 0},
    {"device-flash", act_device, DEVICE_FLASH, 0},
    {"device-flash-stop", act_device, DEVICE_STOP, 0},
    {"find-in-project", act_project_find, PFIND_OPEN, 0},
    {"replace-in-project", act_project_find, PFIND_OPEN, 1},
    {"find-in-folder", act_project_find, PFIND_IN_FOLDER, 0},
    {"project-search", act_project_find, PFIND_RUN, 0},
    {"project-find-next-field", act_project_find, PFIND_NEXT_FIELD, 0},
    {"project-find-previous-field", act_project_find, PFIND_NEXT_FIELD, 1},
    {"project-find-toggle-case", act_project_find, PFIND_TOGGLE, FIND_CASE},
    {"project-find-toggle-word", act_project_find, PFIND_TOGGLE, FIND_WORD},
    {"project-find-toggle-regex", act_project_find, PFIND_TOGGLE, FIND_REGEX},
    {"replace-in-results", act_project_find, PFIND_REPLACE, 0},
    {"project-find-toggle-replace", act_project_find, PFIND_SHOW, 1},
    {"project-find-toggle-filters", act_project_find, PFIND_SHOW, 2},
    {"open-excerpt", act_multi, MULTI_OPEN, 0},
    {"expand-excerpt", act_multi, MULTI_EXPAND, 0},
    {"go-to-project-symbol", act_lsp, LSP_PROJECT_SYMBOLS, 0},
    {"show-incoming-calls", act_lspx, LSPX_INCOMING_CALLS, 0},
    {"show-outgoing-calls", act_lspx, LSPX_OUTGOING_CALLS, 0},
    {"show-supertypes", act_lspx, LSPX_SUPERTYPES, 0},
    {"show-subtypes", act_lspx, LSPX_SUBTYPES, 0},
    {"format-selection", act_lspx, LSPX_FORMAT_SELECTION, 0},
    {"code-lens", act_lspx, LSPX_CODE_LENS, 0},
    {"open-link", act_lspx, LSPX_OPEN_LINK, 0},
    {"spell-suggest", act_spell, SPELL_SUGGEST, 0},
    {"spell-add-word", act_spell, SPELL_ADD, 0},
    {"spell-add-word-to-project", act_spell, SPELL_ADD_PROJECT, 0},
    {"spell-next", act_spell, SPELL_NEXT, 0},
    {"spell-previous", act_spell, SPELL_PREVIOUS, 0},
    {"toggle-spell-check", act_spell, SPELL_TOGGLE, 0},
    {"markdown-preview", act_preview, PREVIEW_OPEN, 0},
    {"markdown-preview-to-the-side", act_preview, PREVIEW_OPEN_SIDE, 0},
    {"preview-up", act_preview, PREVIEW_UP, 0},
    {"preview-down", act_preview, PREVIEW_DOWN, 0},
    {"preview-page-up", act_preview, PREVIEW_PAGE_UP, 0},
    {"preview-page-down", act_preview, PREVIEW_PAGE_DOWN, 0},
    {"preview-top", act_preview, PREVIEW_TOP, 0},
    {"preview-bottom", act_preview, PREVIEW_BOTTOM, 0},
    {"image-zoom-in", act_preview, PREVIEW_ZOOM_IN, 0},
    {"image-zoom-out", act_preview, PREVIEW_ZOOM_OUT, 0},
    {"image-actual-size", act_preview, PREVIEW_ZOOM_RESET, 0},
    {"image-fit", act_preview, PREVIEW_ZOOM_FIT, 0},
    {"pcb-flip", act_pcb, PCB_FLIP, 0},
    {"pcb-whole-board", act_pcb, PCB_WHOLE, 0},
    {"pcb-toggle-copper", act_pcb, PCB_TOGGLE, 0},
    {"pcb-toggle-mask", act_pcb, PCB_TOGGLE, 1},
    {"pcb-toggle-silkscreen", act_pcb, PCB_TOGGLE, 2},
    {"pcb-toggle-paste", act_pcb, PCB_TOGGLE, 3},
    {"pcb-toggle-outline", act_pcb, PCB_TOGGLE, 4},
    {"pcb-toggle-holes", act_pcb, PCB_TOGGLE, 5},
    {"pcb-toggle-drawings", act_pcb, PCB_TOGGLE, 6},
    {"pcb-toggle-inner-layers", act_pcb, PCB_TOGGLE, 7},
    {"mesh-reset-view", act_mesh, 0, 0},
    {"mesh-view-front", act_mesh, 1, 0},
    {"mesh-view-back", act_mesh, 2, 0},
    {"mesh-view-left", act_mesh, 3, 0},
    {"mesh-view-right", act_mesh, 4, 0},
    {"mesh-view-top", act_mesh, 5, 0},
    {"mesh-view-bottom", act_mesh, 6, 0},
    {"menu-next", act_menu, 1, 0},
    {"menu-previous", act_menu, -1, 0},
    {"menu-confirm", act_menu, 0, 0},
    {"open-file", act_file, FILE_OPEN_DIALOG, 0},
    {"open-folder", act_file, FILE_OPEN_FOLDER_DIALOG, 0},
    {"add-folder-to-project", act_folders, 0, 0},
    {"remove-folder-from-project", act_folders, 1, 0},
    {"open-recent", act_file, FILE_OPEN_RECENT, 0},
    {"close-other-tabs", act_file, FILE_CLOSE_OTHERS, 0},
    {"close-tabs-to-the-right", act_file, FILE_CLOSE_RIGHT, 0},
    {"close-all-tabs", act_file, FILE_CLOSE_ALL, 0},
    {"tree-new-file", act_file, FILE_NEW, 0},
    {"tree-new-folder", act_file, FILE_NEW_FOLDER, 0},
    {"tree-rename", act_file, FILE_RENAME, 0},
    {"tree-trash", act_file, FILE_TRASH, 0},
    {"tree-duplicate", act_file, FILE_DUPLICATE, 0},
    {"tree-cut", act_file, FILE_CUT, 0},
    {"tree-copy", act_file, FILE_COPY, 0},
    {"tree-paste", act_file, FILE_PASTE, 0},
    {"copy-path", act_file, FILE_COPY_PATH, 0},
    {"copy-relative-path", act_file, FILE_COPY_RELATIVE_PATH, 0},
    {"reveal-in-file-manager", act_file, FILE_REVEAL, 0},
    {"reveal-in-file-tree", act_file, FILE_REVEAL_IN_TREE, 0},
    // The debugger.
    {"debugger-panel", act_debug, DEBUG_PANEL, 0},
    {"debug-start", act_debug, DEBUG_START, 0},
    {"debug-continue", act_debug, DEBUG_CONTINUE, 0},
    {"debug-pause", act_debug, DEBUG_PAUSE, 0},
    {"debug-stop", act_debug, DEBUG_STOP, 0},
    {"debug-restart", act_debug, DEBUG_RESTART, 0},
    {"debug-step-over", act_debug, DEBUG_STEP_OVER, 0},
    {"debug-step-into", act_debug, DEBUG_STEP_IN, 0},
    {"debug-step-out", act_debug, DEBUG_STEP_OUT, 0},
    {"debug-toggle-breakpoint", act_debug, DEBUG_TOGGLE_BREAKPOINT, 0},
    {"debug-clear-breakpoints", act_debug, DEBUG_CLEAR_BREAKPOINTS, 0},
    {"debug-run-to-cursor", act_debug, DEBUG_RUN_TO_CURSOR, 0},
    {"debug-add-watch", act_debug, DEBUG_ADD_WATCH, 0},
    {"debug-view-as-table", act_debug, DEBUG_VIEW_AS_TABLE, 0},
    {"debug-console", act_debug, DEBUG_CONSOLE, 0},
    {"debug-edit-configurations", act_debug, DEBUG_EDIT_CONFIGURATIONS, 0},
    {"debug-panel-up", act_debug, DEBUG_PANEL_UP, 0},
    {"debug-panel-down", act_debug, DEBUG_PANEL_DOWN, 0},
    {"debug-panel-expand", act_debug, DEBUG_PANEL_EXPAND, 0},
    {"debug-panel-collapse", act_debug, DEBUG_PANEL_COLLAPSE, 0},
    {"debug-panel-activate", act_debug, DEBUG_PANEL_ACTIVATE, 0},
    {"debug-panel-remove", act_debug, DEBUG_PANEL_REMOVE, 0},
    {"debug-evaluate", act_debug, DEBUG_EVALUATE, 0},
    {"debug-history-previous", act_debug, DEBUG_HISTORY_PREVIOUS, 0},
    {"debug-history-next", act_debug, DEBUG_HISTORY_NEXT, 0},
    {"debug-edit-breakpoint", act_debug, DEBUG_EDIT_BREAKPOINT, 0},
    {"debug-add-logpoint", act_debug, DEBUG_ADD_LOGPOINT, 0},
    {"debug-add-function-breakpoint", act_debug, DEBUG_ADD_FUNCTION_BREAKPOINT, 0},
    {"debug-break-on-value-change", act_debug, DEBUG_BREAK_ON_VALUE_CHANGE, 0},
    {"debug-set-value", act_debug, DEBUG_SET_VALUE, 0},
    {"debug-disassembly", act_debug, DEBUG_DISASSEMBLY, 0},
    {"debug-instruction-steps", act_debug, DEBUG_INSTRUCTION_STEPS, 0},
    // Collaboration over the network.
    {"collab-panel", act_collab, COLLAB_PANEL, 0},
    {"collab-share-project", act_collab, COLLAB_SHARE, 0},
    {"collab-join", act_collab, COLLAB_JOIN, 0},
    {"collab-leave", act_collab, COLLAB_LEAVE, 0},
    {"collab-follow", act_collab, COLLAB_FOLLOW, 0},
    {"collab-copy-invitation", act_collab, COLLAB_COPY_INVITE, 0},
    {"collab-toggle-read-only", act_collab, COLLAB_TOGGLE_READ_ONLY, 0},
    {"collab-next-person", act_collab, COLLAB_SELECT, 1},
    {"collab-previous-person", act_collab, COLLAB_SELECT, -1},
    // Remote development: a folder over ssh or in a container.
    {"open-remote-project", act_collab, COLLAB_OPEN_REMOTE, 0},
    // Request files (.http, .rest).
    {"http-send-request", act_http, HTTP_SEND, 0},
    {"http-cancel-request", act_http, HTTP_CANCEL, 0},
    {"http-choose-environment", act_http, HTTP_ENVIRONMENT, 0},
    // Inline completions and the agent.
    {"agent-panel", act_agent, AGENT_PANEL, 0},
    {"agent-new-thread", act_agent, AGENT_NEW_THREAD, 0},
    {"agent-close-thread", act_agent, AGENT_CLOSE_THREAD, 0},
    {"agent-next-thread", act_agent, AGENT_NEXT_THREAD, 0},
    {"agent-move-thread-left", act_agent, AGENT_MOVE_THREAD_LEFT, 0},
    {"agent-move-thread-right", act_agent, AGENT_MOVE_THREAD_RIGHT, 0},
    {"agent-rename-thread", act_agent, AGENT_RENAME_THREAD, 0},
    {"agent-threads", act_agent, AGENT_THREADS, 0},
    {"agent-new-worktree-thread", act_agent, AGENT_NEW_WORKTREE_THREAD, 0},
    {"agent-open-worktree", act_agent, AGENT_OPEN_WORKTREE, 0},
    {"agent-review-worktree", act_agent, AGENT_REVIEW_WORKTREE, 0},
    {"agent-take-work", act_agent, AGENT_TAKE_WORK, 0},
    {"agent-permission-mode", act_agent, AGENT_PERMISSION_MODE, 0},
    {"agent-toggle-plan-mode", act_agent, AGENT_TOGGLE_PLAN_MODE, 0},
    {"agent-trust-folder", act_agent, AGENT_TRUST_FOLDER, 0},
    {"agent-next-attention", act_agent, AGENT_NEXT_ATTENTION, 0},
    {"agent-delete-thread", act_agent, AGENT_DELETE_THREAD, 0},
    {"agent-send", act_agent, AGENT_SEND, 0},
    {"agent-stop", act_agent, AGENT_STOP, 0},
    {"agent-queue-send-now", act_agent, AGENT_QUEUE_SEND_NOW, 0},
    {"agent-queue-edit", act_agent, AGENT_QUEUE_EDIT, 0},
    {"agent-queue-remove", act_agent, AGENT_QUEUE_REMOVE, 0},
    {"agent-queue-clear", act_agent, AGENT_QUEUE_CLEAR, 0},
    {"agent-copy", act_agent, AGENT_COPY, 0},
    {"agent-copy-message", act_agent, AGENT_COPY_MESSAGE, 0},
    {"agent-copy-code", act_agent, AGENT_COPY_CODE, 0},
    {"agent-open-image", act_agent, AGENT_OPEN_IMAGE, 0},
    {"agent-copy-thread", act_agent, AGENT_COPY_THREAD, 0},
    {"agent-edit-message", act_agent, AGENT_EDIT_MESSAGE, 0},
    {"agent-edit-cancel", act_agent, AGENT_EDIT_CANCEL, 0},
    {"agent-add-selection", act_agent, AGENT_ADD_SELECTION, 0},
    {"agent-add-file", act_agent_add_file, 0, 0},
    {"agent-add-tree-file", act_agent_add_file, 1, 0},
    {"agent-review-changes", act_agent, AGENT_REVIEW, 0},
    {"agent-accept-change", act_agent, AGENT_ACCEPT_HUNK, 0},
    {"agent-reject-change", act_agent, AGENT_REJECT_HUNK, 0},
    {"agent-accept-all", act_agent, AGENT_ACCEPT_ALL, 0},
    {"agent-reject-all", act_agent, AGENT_REJECT_ALL, 0},
    {"accept-inline-completion", act_agent, AGENT_ACCEPT_COMPLETION, 0},
    {"toggle-inline-completions", act_agent, AGENT_TOGGLE_COMPLETIONS, 0},
    {"dismiss-inline-completion", act_agent, AGENT_DISMISS_COMPLETION, 0},
    {"agent-choose-model", act_agent, AGENT_CHOOSE, 0},
    {"agent-remove-attachment", act_agent, AGENT_REMOVE_ATTACHMENT, 0},
    {"agent-paste-as-text", act_agent, AGENT_PASTE_TEXT, 0},
    {"agent-open-attachment", act_agent, AGENT_OPEN_ATTACHMENT, 0},
    {"agent-sign-in", act_agent, AGENT_SIGN_IN, 0},
    {"agent-options", act_agent, AGENT_OPTIONS, 0},
    {"agent-undo-change", act_agent, AGENT_UNDO_CHANGE, 0},
    {"agent-follow", act_agent, AGENT_FOLLOW, 0},
    {"agent-plan-proceed", act_agent, AGENT_PLAN_PROCEED, 0},
    {"agent-plan-proceed-in-threads", act_agent, AGENT_PLAN_PROCEED_IN_THREADS, 0},
    {"agent-plan-revise", act_agent, AGENT_PLAN_REVISE, 0},
    {"agent-plan-comment", act_agent, AGENT_PLAN_COMMENT, 0},
    {"agent-plan-open", act_agent, AGENT_PLAN_OPEN, 0},
    {"prediction-accept", act_predict, PREDICT_ACCEPT, 0},
    {"prediction-accept-word", act_predict, PREDICT_ACCEPT_WORD, 0},
    {"prediction-accept-line", act_predict, PREDICT_ACCEPT_LINE, 0},
    {"prediction-dismiss", act_predict, PREDICT_DISMISS, 0},
    {"prediction-show", act_predict, PREDICT_SHOW, 0},
    {"prediction-toggle", act_predict, PREDICT_TOGGLE, 0},
    {"prediction-stats", act_predict, PREDICT_STATS, 0},
    {"prediction-model", act_predict, PREDICT_MODEL, 0},
    {"prediction-restart", act_predict, PREDICT_RESTART, 0},
    {"prediction-delete-models", act_predict, PREDICT_DELETE_MODELS, 0},
    {"prediction-menu", act_predict, PREDICT_MENU, 0},
    // Voice input.
    {"voice-dictate", act_voice, VOICE_DICTATE, 0},
    {"voice-command", act_voice, VOICE_COMMAND, 0},
    {"voice-stop", act_voice, VOICE_STOP, 0},
    {"voice-cancel", act_voice, VOICE_CANCEL, 0},
    {"voice-restart", act_voice, VOICE_RESTART, 0},
    {"voice-delete-models", act_voice, VOICE_DELETE_MODELS, 0},
    {"voice-menu", act_voice, VOICE_MENU, 0},
    // Screen recording.
    {"record-window", act_record, RECORD_WINDOW, 0},
    {"record-tab", act_record, RECORD_TAB, 0},
    {"record-pause", act_record, RECORD_PAUSE, 0},
    {"record-stop", act_record, RECORD_STOP, 0},
    {"record-menu", act_record, RECORD_MENU, 0},
    {"record-reveal", act_record, RECORD_REVEAL, 0},
    {"voice-choose-microphone", act_voice, VOICE_MICROPHONE, 0},
    {"voice-choose-language", act_voice, VOICE_LANGUAGE, 0},
    // Extensions.
    {"extensions", act_ext, EXT_PANEL, 0},
    {"outline-panel", act_outline, OUTLINE_PANEL, 0},
    {"move-tab-left", act_tab_move, 0, 0},
    {"move-tab-right", act_tab_move, 1, 0},
    {"move-tab-to-next-pane", act_tab_move, 2, 0},
    {"pin-tab", act_pin, 0, 0},
    {"outline-next", act_outline, OUTLINE_NEXT, 0},
    {"outline-previous", act_outline, OUTLINE_PREVIOUS, 0},
    {"outline-open", act_outline, OUTLINE_OPEN, 0},
    {"outline-erase", act_outline, OUTLINE_ERASE, 0},
    {"outline-escape", act_outline, OUTLINE_ESCAPE, 0},
    {"install-extension", act_ext, EXT_INSTALL, 0},
    {"reload-extensions", act_ext, EXT_RELOAD, 0},
    {"remove-extension", act_ext, EXT_REMOVE, 0},
    {"extension-next", act_ext, EXT_MOVE, 1},
    {"extension-previous", act_ext, EXT_MOVE, -1},
    {"browse-extensions", act_ext, EXT_BROWSE, 0},
    {"check-extension-updates", act_ext, EXT_CHECK_UPDATES, 0},
    {"update-extension", act_ext, EXT_UPDATE, 0},
    {"toggle-extension", act_ext, EXT_TOGGLE, 0},
    // Data sources: the panel, grids, SQL files.
    {"database-panel", act_database, DB_PANEL, 0},
    {"db-panel-up", act_database, DB_UP, 0},
    {"db-panel-down", act_database, DB_DOWN, 0},
    {"db-panel-expand", act_database, DB_EXPAND, 0},
    {"db-panel-collapse", act_database, DB_COLLAPSE, 0},
    {"db-panel-activate", act_database, DB_ACTIVATE, 0},
    {"db-panel-erase", act_database, DB_ERASE, 0},
    {"db-panel-escape", act_database, DB_ESCAPE, 0},
    {"db-connect", act_database, DB_CONNECT, 0},
    {"db-disconnect", act_database, DB_DISCONNECT, 0},
    {"db-refresh", act_database, DB_REFRESH, 0},
    {"db-new-console", act_database, DB_NEW_CONSOLE, 0},
    {"db-open-table", act_database, DB_OPEN_TABLE, 0},
    {"db-show-ddl", act_database, DB_SHOW_DDL, 0},
    {"db-import", act_database, DB_IMPORT, 0},
    {"db-copy-name", act_database, DB_COPY_NAME, 0},
    {"db-copy-qualified-name", act_database, DB_COPY_QUALIFIED, 0},
    {"db-properties", act_database, DB_PROPERTIES, 0},
    {"db-add-source", act_database, DB_ADD_SOURCE, 0},
    {"db-output", act_database, DB_OUTPUT, 0},
    {"db-run", act_console, CONSOLE_RUN, 0},
    {"db-stop", act_console, CONSOLE_STOP, 0},
    {"db-history", act_console, CONSOLE_HISTORY, 0},
    {"db-explain", act_console, CONSOLE_EXPLAIN, 0},
    {"db-explain-analyze", act_console, CONSOLE_EXPLAIN, 1},
    {"db-plan-compare", act_grid, GRID_PLAN_COMPARE, 0},
    {"db-plan-keep-baseline", act_grid, GRID_PLAN_KEEP, 0},
    {"db-choose-source", act_console, CONSOLE_SOURCE, 0},
    {"db-choose-schema", act_console, CONSOLE_SCHEMA, 0},
    {"grid-up", act_grid, GRID_MOVE, 0},
    {"grid-down", act_grid, GRID_MOVE, 1},
    {"grid-left", act_grid, GRID_MOVE, 2},
    {"grid-right", act_grid, GRID_MOVE, 3},
    {"grid-page-up", act_grid, GRID_MOVE, 4},
    {"grid-page-down", act_grid, GRID_MOVE, 5},
    {"grid-first-row", act_grid, GRID_MOVE, 6},
    {"grid-last-row", act_grid, GRID_MOVE, 7},
    {"grid-first-column", act_grid, GRID_MOVE, 8},
    {"grid-last-column", act_grid, GRID_MOVE, 9},
    {"grid-select-up", act_grid, GRID_MOVE, 0x100},
    {"grid-select-down", act_grid, GRID_MOVE, 0x101},
    {"grid-select-left", act_grid, GRID_MOVE, 0x102},
    {"grid-select-right", act_grid, GRID_MOVE, 0x103},
    {"grid-select-all", act_grid, GRID_SELECT_ALL, 0},
    {"grid-copy", act_grid, GRID_COPY, 0},
    {"grid-copy-csv", act_grid, GRID_COPY, 1},
    {"grid-copy-json", act_grid, GRID_COPY, 2},
    {"grid-copy-insert", act_grid, GRID_COPY, 3},
    {"grid-view-value", act_grid, GRID_VIEW_VALUE, 0},
    {"grid-refresh", act_grid, GRID_REFRESH, 0},
    {"sheet-next", act_sheet, 1, 0},
    {"sheet-previous", act_sheet, -1, 0},
    {"grid-count-rows", act_grid, GRID_COUNT_ROWS, 0},
    {"grid-fetch-all", act_grid, GRID_FETCH_ALL, 0},
    {"grid-export", act_grid, GRID_EXPORT, 0},
    {"grid-import", act_grid, GRID_IMPORT, 0},
    {"grid-edit-cell", act_grid, GRID_EDIT_CELL, 0},
    {"grid-set-null", act_grid, GRID_SET_NULL, 0},
    {"grid-revert-changes", act_grid, GRID_REVERT, 0},
    {"grid-submit-changes", act_grid, GRID_SUBMIT, 0},
    {"grid-add-row", act_grid, GRID_ADD_ROW, 0},
    {"grid-duplicate-row", act_grid, GRID_ADD_ROW, 1},
    {"grid-delete-rows", act_grid, GRID_DELETE_ROWS, 0},
    {"grid-filter", act_grid, GRID_FILTER, 0},
    {"grid-order-by", act_grid, GRID_FILTER, 1},
    {"grid-apply", act_grid, GRID_APPLY, 0},
    {"grid-leave", act_grid, GRID_LEAVE, 0},
    {"grid-next-field", act_grid, GRID_NEXT_FIELD, 0},
    {"review-open", act_review, REVIEW_OPEN, 0},
    {"review-compare", act_review, REVIEW_COMPARE, 0},
    {"review-choose-branch", act_review, REVIEW_CHOOSE_NEWER, 0},
    {"review-choose-base", act_review, REVIEW_CHOOSE_OLDER, 0},
    {"review-layout-unified", act_review, REVIEW_LAYOUT_UNIFIED, 0},
    {"review-layout-split", act_review, REVIEW_LAYOUT_SPLIT, 0},
    {"review-toggle-layout", act_review, REVIEW_TOGGLE_LAYOUT, 0},
    {"review-section-changes", act_review, REVIEW_SECTION, 0},
    {"review-section-commits", act_review, REVIEW_SECTION, 1},
    {"review-section-discussion", act_review, REVIEW_SECTION, 2},
    {"review-filter-unreviewed", act_review, REVIEW_FILTER, 0},
    {"review-filter-reviewed", act_review, REVIEW_FILTER, 1},
    {"review-filter-all", act_review, REVIEW_FILTER, 2},
    {"review-toggle-unchanged", act_review, REVIEW_TOGGLE_UNCHANGED, 0},
    {"review-toggle-change-reviewed", act_review, REVIEW_TOGGLE_HUNK, 0},
    {"review-refresh", act_review, REVIEW_REFRESH, 0},
    {"review-next-file", act_review, REVIEW_NEXT_FILE, 0},
    {"review-previous-file", act_review, REVIEW_PREVIOUS_FILE, 0},
    {"review-next-unreviewed", act_review, REVIEW_NEXT_UNREVIEWED, 0},
    {"review-toggle-reviewed", act_review, REVIEW_TOGGLE_REVIEWED, 0},
    {"review-collapse-all", act_review, REVIEW_COLLAPSE_ALL, 0},
    {"review-expand-all", act_review, REVIEW_EXPAND_ALL, 0},
    {"review-toggle-file", act_review, REVIEW_TOGGLE_FILE, 0},
    {"review-next-change", act_review, REVIEW_NEXT_CHANGE, 0},
    {"review-previous-change", act_review, REVIEW_PREVIOUS_CHANGE, 0},
    {"review-comment", act_review, REVIEW_COMMENT, 0},
    {"review-comment-save", act_review, REVIEW_COMMENT_SAVE, 0},
    {"review-comment-cancel", act_review, REVIEW_COMMENT_CANCEL, 0},
    {"review-next-comment", act_review, REVIEW_NEXT_COMMENT, 0},
    {"review-export-comments", act_review, REVIEW_EXPORT_COMMENTS, 0},
    {"review-send-comments", act_review, REVIEW_SEND_COMMENTS, 0},
    {"review-agent", act_review_agent, REVIEW_AGENT_OPEN, 0},
    {"review-agent-review", act_review_agent, REVIEW_AGENT_REVIEW, 0},
    {"review-agent-explain", act_review_agent, REVIEW_AGENT_EXPLAIN, 0},
    {"review-explain", act_review_agent, REVIEW_AGENT_EXPLAIN_SELECTION, 0},
    {"review-ask", act_review_agent, REVIEW_AGENT_ASK_SELECTION, 0},
    {"review-agent-review-selection", act_review_agent, REVIEW_AGENT_REVIEW_SELECTION, 0},
    {"review-accept-proposal", act_review_agent, REVIEW_AGENT_PROPOSAL, 0},
    {"review-discuss-proposal", act_review_agent, REVIEW_AGENT_PROPOSAL, 1},
    {"review-dismiss-proposal", act_review_agent, REVIEW_AGENT_PROPOSAL, 2},
    {"review-guide", act_review, REVIEW_GUIDE, 0},
    {"review-diff", act_review, REVIEW_DIFF, 0},
    {"review-regenerate-guide", act_review, REVIEW_REGENERATE_GUIDE, 0},
    {"review-next-step", act_review, REVIEW_NEXT_STEP, 0},
    {"review-previous-step", act_review, REVIEW_PREVIOUS_STEP, 0},
    {"review-toggle-files", act_review, REVIEW_TOGGLE_FILES, 0},
    {"review-focus-files", act_review, REVIEW_FOCUS_FILES, 0},
    {"review-list-up", act_review, REVIEW_LIST_UP, 0},
    {"review-list-down", act_review, REVIEW_LIST_DOWN, 0},
    {"review-list-open", act_review, REVIEW_LIST_OPEN, 0},
    {"review-list-leave", act_review, REVIEW_LIST_LEAVE, 0},
    {"review-open-file", act_review, REVIEW_OPEN_FILE, 0},
    {"review-copy-path", act_review, REVIEW_COPY_PATH, 0},
    {"review-stage-file", act_review, REVIEW_STAGE_FILE, 0},
    {"review-revert-file", act_review, REVIEW_REVERT_FILE, 0},
    {"review-file-history", act_review, REVIEW_FILE_HISTORY, 0},
    {"review-preview-file", act_review, REVIEW_PREVIEW_FILE, 0},
    {"review-comment-resolve", act_review, REVIEW_COMMENT_RESOLVE, 0},
    {"review-comment-reply", act_review, REVIEW_COMMENT_REPLY, 0},
    {"review-comment-delete", act_review, REVIEW_COMMENT_DELETE, 0},
    {"review-show-hidden", act_review, REVIEW_SHOW_HIDDEN, 0},
    {"review-toggle-step-reviewed", act_review, REVIEW_TOGGLE_STEP, 0},
    {"compare-files", act_compare, COMPARE_FILES, 0},
    {"compare-with-file", act_compare, COMPARE_WITH_FILE, 0},
    {"compare-with-saved", act_compare, COMPARE_WITH_SAVED, 0},
    {"compare-with-clipboard", act_compare, COMPARE_WITH_CLIPBOARD, 0},
    {"compare-select", act_compare, COMPARE_SELECT, 0},
    {"compare-with-selected", act_compare, COMPARE_WITH_SELECTED, 0},
    {"compare-selected-files", act_compare, COMPARE_SELECTED_FILES, 0},
    {"compare-swap", act_compare, COMPARE_SWAP, 0},
    {"compare-toggle-layout", act_compare, COMPARE_TOGGLE_LAYOUT, 0},
    {"compare-toggle-whitespace", act_compare, COMPARE_TOGGLE_WHITESPACE, 0},
    {"compare-next-change", act_compare, COMPARE_NEXT_CHANGE, 0},
    {"compare-previous-change", act_compare, COMPARE_PREVIOUS_CHANGE, 0},
    {"compare-show-all", act_compare, COMPARE_SHOW_ALL, 0},
    {"compare-copy-patch", act_compare, COMPARE_COPY_PATCH, 0},
    {"compare-open-file", act_compare, COMPARE_OPEN_FILE, 0},
    {"containers-show", act_containers, CONTAINERS_SHOW, CONTAINER_DOCKER},
    {"podman-show", act_containers, CONTAINERS_SHOW, CONTAINER_PODMAN},
    {"project-statistics", act_stats, STATS_SHOW_PROJECT, 0},
    {"folder-statistics", act_stats, STATS_SHOW_FOLDER, 0},
    {"statistics-refresh", act_stats, STATS_REFRESH, 0},
    {"statistics-toggle-ignored", act_stats, STATS_IGNORED, 0},
    {"statistics-up", act_stats, STATS_UP, 0},
    {"statistics-scroll-up", act_stats, STATS_SCROLL, -1},
    {"statistics-scroll-down", act_stats, STATS_SCROLL, 1},
    {"statistics-page-up", act_stats, STATS_SCROLL, -2},
    {"statistics-page-down", act_stats, STATS_SCROLL, 2},
    {"statistics-top", act_stats, STATS_SCROLL, -3},
    {"statistics-bottom", act_stats, STATS_SCROLL, 3},
    {"containers-fit", act_containers, CONTAINERS_FIT, 0},
    {"containers-fit-project", act_containers, CONTAINERS_FIT_PROJECT, 0},
    {"containers-zoom-in", act_containers, CONTAINERS_ZOOM_IN, 0},
    {"containers-zoom-out", act_containers, CONTAINERS_ZOOM_OUT, 0},
    {"containers-lock", act_containers, CONTAINERS_LOCK, 0},
    {"containers-reset-layout", act_containers, CONTAINERS_RESET_LAYOUT, 0},
    {"containers-choose-projects", act_containers, CONTAINERS_CHOOSE_PROJECTS, 0},
    {"containers-refresh", act_containers, CONTAINERS_REFRESH, 0},
    {"containers-left", act_containers, CONTAINERS_MOVE, 0},
    {"containers-right", act_containers, CONTAINERS_MOVE, 1},
    {"containers-up", act_containers, CONTAINERS_MOVE, 2},
    {"containers-down", act_containers, CONTAINERS_MOVE, 3},
    {"containers-open", act_containers, CONTAINERS_OPEN, 0},
    {"containers-erase", act_containers, CONTAINERS_ERASE, 0},
    {"containers-escape", act_containers, CONTAINERS_ESCAPE, 0},
    {"containers-context-menu", act_containers, CONTAINERS_CONTEXT_MENU, 0},
    {"container-start", act_containers, CONTAINER_START, 0},
    {"container-stop", act_containers, CONTAINER_STOP, 0},
    {"container-restart", act_containers, CONTAINER_RESTART, 0},
    {"container-recreate", act_containers, CONTAINER_RECREATE, 0},
    {"container-rebuild", act_containers, CONTAINER_REBUILD, 0},
    {"container-logs", act_containers, CONTAINER_LOGS, 0},
    {"container-shell", act_containers, CONTAINER_SHELL, 0},
    {"container-open-port", act_containers, CONTAINER_OPEN_PORT, 0},
    {"container-open-compose-file", act_containers, CONTAINER_OPEN_COMPOSE_FILE, 0},
    {"container-copy-name", act_containers, CONTAINER_COPY_NAME, 0},
    {"container-copy-id", act_containers, CONTAINER_COPY_ID, 0},
    {"container-remove", act_containers, CONTAINER_REMOVE, 0},
    {"container-info", act_containers, CONTAINER_DETAIL_VIEW, 0},
    {"container-stats", act_containers, CONTAINER_DETAIL_VIEW, 1},
    {"container-env", act_containers, CONTAINER_DETAIL_VIEW, 2},
    {"container-config", act_containers, CONTAINER_DETAIL_VIEW, 3},
    {"compose-up", act_containers, COMPOSE_UP, 0},
    {"compose-restart", act_containers, COMPOSE_RESTART, 0},
    {"compose-pull", act_containers, COMPOSE_PULL, 0},
    {"compose-down", act_containers, COMPOSE_DOWN, 0},
    {"kube-show", act_kube, KUBE_SHOW, 0},
    {"kube-fit", act_kube, KUBE_FIT, 0},
    {"kube-zoom-in", act_kube, KUBE_ZOOM_IN, 0},
    {"kube-zoom-out", act_kube, KUBE_ZOOM_OUT, 0},
    {"kube-refresh", act_kube, KUBE_REFRESH, 0},
    {"kube-choose-context", act_kube, KUBE_CHOOSE_CONTEXT, 0},
    {"kube-open", act_kube, KUBE_OPEN, 0},
    {"kube-info", act_kube, KUBE_VIEW_INFO, 0},
    {"kube-pods", act_kube, KUBE_VIEW_PODS, 0},
    {"kube-events", act_kube, KUBE_VIEW_EVENTS, 0},
    {"kube-logs", act_kube, KUBE_LOGS, 0},
    {"kube-describe", act_kube, KUBE_DESCRIBE, 0},
    {"kube-yaml", act_kube, KUBE_YAML, 0},
    {"kube-copy-name", act_kube, KUBE_COPY_NAME, 0},
    {"kube-left", act_kube, KUBE_LEFT, 0},
    {"kube-right", act_kube, KUBE_RIGHT, 0},
    {"kube-up", act_kube, KUBE_UP, 0},
    {"kube-down", act_kube, KUBE_DOWN, 0},
    {"kube-escape", act_kube, KUBE_ESCAPE, 0},
    {"kube-erase", act_kube, KUBE_BACKSPACE, 0},
    {"quit", act_quit, 0, 0},
};

bool app_action_exists(const char *name) {
    for (usize i = 0; i < ARRAY_LEN(k_actions); i++)
        if (!strcmp(k_actions[i].name, name)) return true;
    // "ext:" is a command of an extension; which ones exist is only known at run time.
    return !strncmp(name, "open-project:", 13) || !strncmp(name, "server-log:", 11) ||
           !strncmp(name, "open-project-in-new-window:", 27) ||
           !strncmp(name, "focus-window:", 13) || !strncmp(name, "add-folder-to-project:", 22) ||
           !strncmp(name, "ext:", 4) || !strncmp(name, "install-extension:", 18) ||
           !strncmp(name, "grid-export:", 12) || !strncmp(name, "grid-import:", 12) ||
           !strncmp(name, "coverage-load:", 14) || !strncmp(name, "review-open:", 12) ||
           !strncmp(name, "container-select:", 17) || !strncmp(name, "open-remote-project:", 20) ||
           !strncmp(name, "compare-files:", 14) || !strncmp(name, "macro-run:", 10) ||
           !strncmp(name, "kube-select:", 12) || !strncmp(name, "kube-context:", 13);
}

u32 app_action_count(void) {
    return ARRAY_LEN(k_actions);
}

const char *app_action_name(u32 index) {
    return k_actions[index].name;
}

// "select-next-occurrence" -> "Select next occurrence"
static void action_title(const char *name, char *out, usize cap) {
    usize i = 0;
    for (; name[i] && i + 1 < cap; i++) out[i] = name[i] == '-' ? ' ' : name[i];
    out[i] = 0;
    if (out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 32);
}

const char *app_binding_for(App *app, const char *action) {
    for (usize i = 0; i < app->keymap.len; i++)
        if (!strcmp(app->keymap.items[i].action, action)) return app->keymap.items[i].keys;
    return NULL;
}

bool app_run_action(App *app, const char *name) {
    // Two actions have an argument: "open-project:/path/to/folder" and
    // "server-log:clangd".
    if (!strncmp(name, "server-log:", 11)) {
        ArenaMark scratch = scratch_begin(NULL);
        char *path =
            str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/logs/%s.log",
                                            STR_ARG(config_dir(scratch.arena)), name + 11));
        if (os_file_info(path).size)
            app_open_path(app, path);
        else
            app_set_status(app, "%s has written no log", name + 11);
        scratch_end(scratch);
        return true;
    }
    if (app_encoding_action(app, name)) return true;
    if (!strncmp(name, "open-project:", 13)) {
        app_request_project(app, name + 13);
        return true;
    }
    if (!strncmp(name, "choose-theme:", 13)) {
        settings_view_set_theme(app, str_from_cstr(name + 13), false);
        return true;
    }
    if (!strncmp(name, "choose-icon-theme:", 18)) {
        settings_view_set_theme(app, str_from_cstr(name + 18), true);
        return true;
    }
    if (!strncmp(name, "settings-choose:", 16)) {
        u32 index;
        if (str_to_u32(str_from_cstr(name + 16), &index)) settings_view_choose(app, index);
        app->dirty = true;
        return true;
    }
    if (!strncmp(name, "open-project-in-new-window:", 27)) {
        if (!wye_open_path(app->wye, name + 27, true, 0))
            app_set_status(app, "cannot open %s in a new window", name + 27);
        return true;
    }
    if (!strncmp(name, "focus-window:", 13)) {
        App *to;
        u32 number;
        AppWindow *w = str_to_u32(str_from_cstr(name + 13), &number)
                           ? wye_window_at(app->wye, number, &to)
                           : NULL;
        if (w)
            wye_focus_window(app->wye, to, w);
        else
            app_set_status(app, "there is no window %s", name + 13);
        return true;
    }
    if (!strncmp(name, "open-remote-project:", 20)) {
        app->dirty = true;
        collab_open_remote(app, name + 20);
        return true;
    }
    if (!strncmp(name, "add-folder-to-project:", 22)) {
        app_add_folder(app, name + 22);
        return true;
    }
    if (!strncmp(name, "review-proposal-", 16)) return review_agent_proposal_action(app, name);
    // "compare-files:OLD|NEW": two paths, which may not hold a "|".
    if (!strncmp(name, "compare-files:", 14)) {
        app->dirty = true;
        const char *bar = strchr(name + 14, '|');
        if (!bar) {
            app_set_status(app, "compare-files: write compare-files:OLD|NEW");
            return true;
        }
        ArenaMark scratch = scratch_begin(NULL);
        char *old_path = str_cstr(scratch.arena, (Str){name + 14, (usize)(bar - name - 14)});
        compare_files(app, old_path, bar + 1);
        scratch_end(scratch);
        return true;
    }
    if (!strncmp(name, "macro-run:", 10)) {
        app->dirty = true;
        return macro_run_named(app, name + 10);
    }
    if (!strncmp(name, "review-open:", 12)) {
        app->dirty = true;
        review_open(app, name + 12, S(""));
        return true;
    }
    if (!strncmp(name, "grid-export:", 12)) {
        app->dirty = true;
        return grid_export_to(app, name + 12);
    }
    if (!strncmp(name, "coverage-load:", 14)) {
        app->dirty = true;
        coverage_load_file(app, name + 14, true);
        return true;
    }
    if (!strncmp(name, "grid-import:", 12)) {
        app->dirty = true;
        return grid_import_from(app, name + 12);
    }
    if (!strncmp(name, "container-select:", 17)) {
        app->dirty = true;
        return containers_select_named(app, name + 17);
    }
    if (!strncmp(name, "kube-select:", 12)) {
        app->dirty = true;
        return kube_select_named(app, name + 12);
    }
    if (!strncmp(name, "kube-context:", 13)) {
        app->dirty = true;
        return kube_use_context(app, name + 13);
    }
    if (!strncmp(name, "install-extension:", 18)) {
        ext_install_folder(app, name + 18);
        app->dirty = true;
        return true;
    }
    if (!strncmp(name, "ext:", 4)) {
        app->dirty = true;
        if (ext_run_action(app, name + 4)) return true;
        app_set_status(app, "no extension offers \"%s\"", name + 4);
        return false;
    }
    for (usize i = 0; i < ARRAY_LEN(k_actions); i++) {
        if (strcmp(k_actions[i].name, name) != 0) continue;
        Editor *ed = app_focused_editor(app);
        if (ed) editor_set_time(ed, app->now_ns / 1000000);
        // The name is the table's: static, as a hang report needs it to be.
        const char *before = tel_activity();
        tel_set_activity(k_actions[i].name);
        u64 started = tel_now();
        k_actions[i].run(app, k_actions[i].a, k_actions[i].b);
        tel_record_since(TEL_ACTION, k_actions[i].name, started);
        tel_set_activity(before);
        app->dirty = true;
        return true;
    }
    app_set_status(app, "unknown action \"%s\"", name);
    return false;
}

static const char *focus_context(const App *app) {
    switch (app->win->focus) {
    case FOCUS_PICKER:
        return "picker";
    case FOCUS_FIND:
    case FOCUS_REPLACE:
        return "find";
    case FOCUS_TREE:
        return "tree";
    case FOCUS_PROJECT_FIND:
        return "project-find";
    case FOCUS_GIT:
        return "git";
    case FOCUS_COMMIT:
        return "commit";
    case FOCUS_DEBUG:
        return "debug";
    case FOCUS_COLLAB:
        return "collab";
    case FOCUS_AGENT:
        return "agent";
    case FOCUS_EXTENSIONS:
        return "extensions";
    case FOCUS_OUTLINE:
        return "outline";
    case FOCUS_DATABASE:
        return "database";
    case FOCUS_REVIEW:
        return review_context((App *)app);
    case FOCUS_COMPARE:
        return "compare-old";
    default: {
        Tab *t = app_active_tab((App *)app);
        if (t && t->kind == TAB_TERMINAL) return "terminal";
        if (t && t->kind == TAB_GRID) return grid_field(t) ? "grid-field" : "grid";
        if (t && t->kind == TAB_CONTAINERS) return "containers";
        if (t && t->kind == TAB_CONTAINER) return "container";
        if (t && t->kind == TAB_KUBE) return "kubernetes";
        if (t && t->kind == TAB_KUBE_OBJECT) return "kubernetes-object";
        if (t && t->kind == TAB_STATS) return "statistics";
        if (t && t->kind == TAB_BROWSER) return "agent-browser";
        if (hex_view_is(t)) return "hex";
        if (t && t->kind == TAB_SETTINGS) return settings_view_context((App *)app);
        if (notebook_is(t)) return notebook_context((App *)app, t);
        if (review_is(t)) return "review";
        if (compare_is(t)) return "compare";
        if (t && t->kind == TAB_TEXT && git_is_log((App *)app, t->od)) return "git-log";
        if (t && t->kind == TAB_TEXT && git_is_rebase((App *)app, t->od)) return "git-rebase";
        if (t && t->kind == TAB_TEXT && hosting_is_log((App *)app, t->od)) return "hosting-log";
        if (t && t->kind == TAB_TEXT && t->od->multi) return "excerpts";
        if (t && t->kind == TAB_TEXT && debug_is_console((App *)app, t->od)) return "debug-console";
        if (t && t->kind == TAB_TEXT && !t->od->multi && console_is_sql((App *)app, t->od))
            return "console";
        if (t && t->kind == TAB_TEXT && http_client_is_request_file(t->od)) return "http";
        if (python_has_cells((App *)app, t)) return "python-cells";
        return !t || t->kind == TAB_TEXT ? "editor" : t->kind == TAB_IMAGE ? "image" : "preview";
    }
    }
}

// Whether a press finds the binding: with no sequence started, a single press or the first of a
// sequence; with one started, only the sequences that start with it and go on with this press.
static bool binding_matches(const App *app, const Binding *b, u32 mods, u32 key) {
    if (app->win->chord.key)
        return b->key1 == app->win->chord.key && b->mods1 == app->win->chord.mods &&
               b->key == key && b->mods == mods;
    return binding_starts_with(b, mods, key);
}

// Runs what a press found: the action, or for the first press of a sequence, the wait for the
// second.
static bool binding_run(App *app, const Binding *b) {
    if (!b->action[0]) return false; // unbound by the user
    if (b->key1 && !app->win->chord.key) {
        app->win->chord.mods = b->mods1;
        app->win->chord.key = b->key1;
        snprintf(app->win->chord.keys, sizeof app->win->chord.keys, "%.*s",
                 (int)(strchr(b->keys, ' ') - b->keys), b->keys);
        app_set_status(app, "%s ...", app->win->chord.keys);
        return true;
    }
    // A key of an open menu moves in it; what is chosen there is noted when it runs.
    if (!app->win->ctx.open) macro_note_action(app, b->action);
    return app_run_action(app, b->action);
}

static bool dispatch_in(App *app, const char *context, bool only, u32 mods, u32 key) {
    for (usize i = 0; i < app->keymap.len; i++) {
        const Binding *b = &app->keymap.items[i];
        if (!binding_matches(app, b, mods, key)) continue;
        if ((b->context[0] || only) && strcmp(b->context, context) != 0) continue;
        return binding_run(app, b);
    }
    return false;
}

// Whether a key has a binding of this context: asked before working out whether it applies.
static bool bound_in(App *app, const char *context, u32 mods, u32 key) {
    for (usize i = 0; i < app->keymap.len; i++) {
        const Binding *b = &app->keymap.items[i];
        if (b->action[0] && !strcmp(b->context, context) && binding_matches(app, b, mods, key))
            return true;
    }
    return false;
}

static bool dispatch_key(App *app, u32 mods, u32 key) {
    // An open context menu takes the keyboard; any other key dismisses it.
    if (app->win->ctx.open) {
        if (!dispatch_in(app, "menu", true, mods, key)) menus_close(app);
        return true;
    }
    // The completion menu takes a few keys and leaves the rest to the editor.
    if (app->assist.menu.open && app->win->focus == FOCUS_EDITOR &&
        dispatch_in(app, "completion", true, mods, key))
        return true;
    // So does a completion shown as ghost text: Tab takes it, Escape drops it.
    if (agent_ghost_shown(app) && app->win->focus == FOCUS_EDITOR &&
        dispatch_in(app, "ghost", true, mods, key))
        return true;
    // Tab expands an Emmet abbreviation that is plainly one.
    if (app->win->focus == FOCUS_EDITOR && !app->win->chord.key &&
        bound_in(app, "emmet", mods, key) && emmet_tab_applies(app) &&
        dispatch_in(app, "emmet", true, mods, key))
        return true;
    // And a live template's abbreviation (refactor.c).
    if (app->win->focus == FOCUS_EDITOR && !app->win->chord.key &&
        bound_in(app, "template", mods, key) && template_tab_applies(app) &&
        dispatch_in(app, "template", true, mods, key))
        return true;
    // Up and Down on the debug console's last line go through what was evaluated.
    if (app->win->focus == FOCUS_EDITOR && !app->win->chord.key &&
        bound_in(app, "debug-history", mods, key) && debug_history_applies(app) &&
        dispatch_in(app, "debug-history", true, mods, key))
        return true;
    // A recording takes Enter and Escape.
    if (voice_listening(app) && dispatch_in(app, "voice", true, mods, key)) return true;
    // And a predicted edit, unless its key has something better to do where the cursor is.
    if (predict_visible(app) && app->win->focus == FOCUS_EDITOR) {
        for (usize i = 0; i < app->keymap.len; i++) {
            const Binding *b = &app->keymap.items[i];
            if (!binding_matches(app, b, mods, key) || strcmp(b->context, "prediction") != 0)
                continue;
            if (b->action[0] && predict_key_applies(app, b->action, mods))
                return binding_run(app, b);
            break;
        }
    }
    // A password being typed: only these keys touch it, and nothing reaches a Buffer.
    if (app->win->picker.open && app->win->focus == FOCUS_PICKER &&
        app->win->picker.kind == PICK_SECRET && !app->win->chord.key) {
        Picker *p = &app->win->picker;
        if (key == KEY_BACKSPACE) {
            if (mods & (MOD_SUPER | MOD_ALT | MOD_CTRL)) p->secret_len = 0;
            while (p->secret_len && ((u8)p->secret[p->secret_len - 1] & 0xC0) == 0x80)
                p->secret_len--;
            if (p->secret_len) p->secret_len--;
            crypto_wipe(p->secret + p->secret_len, sizeof p->secret - p->secret_len);
            app->dirty = true;
            return true;
        }
        if (key == KEY_ENTER && !mods) {
            picker_accept(app);
            return true;
        }
        if (key == KEY_ESCAPE) {
            picker_close(app);
            return true;
        }
    }
    const char *context = focus_context(app);
    if (!strcmp(context, "terminal")) {
        // What the terminal does not keep for itself goes to the program.
        if (dispatch_in(app, context, true, mods, key)) return true;
        // The second press of a sequence is the keymap's, whatever the modifiers.
        if ((mods & MOD_SUPER) || app->win->chord.key)
            return dispatch_in(app, context, false, mods, key);
        return terminal_key(app_active_tab(app), mods, key);
    }
    // The old column of a split comparison is read-only text with the comparison's keys.
    if (!strcmp(context, "compare-old")) {
        if (dispatch_in(app, context, true, mods, key)) return true;
        context = "compare";
    }
    // A comparison is excerpts with keys of its own.
    if (!strcmp(context, "compare")) {
        if (dispatch_in(app, context, true, mods, key)) return true;
        context = "excerpts";
    }
    // A review is excerpts with keys of its own; its comment and filter are fields.
    if (!strcmp(context, "review")) {
        if (dispatch_in(app, context, true, mods, key)) return true;
        context = "excerpts";
    }
    // Excerpts are an editor with a few keys of their own.
    if (!strcmp(context, "excerpts")) {
        if (dispatch_in(app, context, true, mods, key)) return true;
        context = "editor";
    }
    // So is the debug console, a SQL file, a request file and the git log.
    if (!strcmp(context, "debug-console") || !strcmp(context, "console") ||
        !strcmp(context, "http") || !strcmp(context, "python-cells") ||
        !strcmp(context, "notebook-cell") || !strcmp(context, "notebook-input") ||
        !strcmp(context, "git-log") || !strcmp(context, "git-rebase") ||
        !strcmp(context, "hosting-log")) {
        if (dispatch_in(app, context, true, mods, key)) return true;
        context = "editor";
    }
    return dispatch_in(app, context, false, mods, key);
}

bool app_key_press(App *app, u32 mods, u32 key, u32 key_char) {
    // Text comes as an event of its own after a printable key: one a sequence took does not
    // type it. Escape, arrows and the like bring none, so nothing is waited for after them.
    bool types = !(mods & (MOD_SUPER | MOD_CTRL)) && key >= 32 && key < 127;
    app->win->chord.eat_text = false;
    if (!app->win->chord.key && !app->win->ctx.open &&
        modal_editing_key(app, focus_context(app), mods, key, key_char)) {
        // Helix's Alt keys type a character on macOS: not into the text.
        app->win->chord.eat_text = types && (mods & MOD_ALT);
        return true;
    }
    if (!app->win->chord.key) {
        bool found = dispatch_key(app, mods, key) ||
                     (key_char && dispatch_key(app, mods & ~MOD_SHIFT, key_char));
        if (app->win->chord.key) app->win->chord.eat_text = types; // the first press of a sequence
        return found;
    }
    // A modifier pressed on its way to the second key.
    if (key == KEY_UNKNOWN) return true;
    app_set_status(app, ""); // the first press, shown while waiting
    bool found = dispatch_key(app, mods, key) ||
                 (key_char && dispatch_key(app, mods & ~MOD_SHIFT, key_char));
    if (!found && key != KEY_ESCAPE) {
        char name[32];
        if (!key_to_name(key, name, sizeof name)) snprintf(name, sizeof name, "?");
        // Where "cmd" is Control there is no other key to call "ctrl".
        const char *cmd = mods & OS_CMD_MOD ? "cmd-" : "";
        const char *ctrl = OS_MACOS && (mods & MOD_CTRL) ? "ctrl-" : "";
        // The keys as keymap.json writes them.
        app_set_status(app, "%s %s%s%s%s%s is not bound", app->win->chord.keys, ctrl,
                       mods & MOD_ALT ? "alt-" : "", mods & MOD_SHIFT ? "shift-" : "", cmd, name);
    }
    // The sequence ends with this press, found or not; Escape only ends it.
    app->win->chord.key = 0;
    app->win->chord.eat_text = types;
    return true;
}

void app_type_text(App *app, Str s) {
    if (app->win->focus == FOCUS_OUTLINE && !app->win->ctx.open && !app->win->picker.open) {
        outline_type(app, s);
        return;
    }
    if (app->win->focus == FOCUS_DATABASE && !app->win->ctx.open && !app->win->picker.open) {
        database_type(app, s);
        return;
    }
    if (app->win->focus == FOCUS_PICKER && app->win->picker.open &&
        app->win->picker.kind == PICK_SECRET) {
        if (!app->win->ctx.open && utf8_valid(s)) secret_type(app, s);
        return;
    }
    if (!app->win->ctx.open && !app->win->picker.open && containers_type(app, s)) return;
    if (!app->win->ctx.open && !app->win->picker.open && kube_type(app, s)) return;
    if (!app->win->ctx.open && !app->win->picker.open && hex_view_type(app, s)) return;
    Tab *term = app_active_tab(app);
    if (app->win->focus == FOCUS_EDITOR && term && term->kind == TAB_TERMINAL &&
        !app->win->ctx.open) {
        terminal_text(term, s);
        return;
    }
    Editor *ed = app_focused_editor(app);
    if (!ed || s.len == 0 || !utf8_valid(s) || app->win->focus == FOCUS_TREE) return;
    if (app->win->focus == FOCUS_PICKER && app->win->picker.kind == PICK_CHOICE) return;
    if (app->win->ctx.open) {
        menus_close(app);
        return;
    }
    if (review_type(app, s)) return;
    if (modal_editing_text(app, focus_context(app), s)) return;
    editor_set_time(ed, app->now_ns / 1000000);
    if (app->win->focus == FOCUS_EDITOR && app_text_tab(app)) {
        editor_type(ed, s);
        assist_typed(app, s);
        tags_typed(app, s);
    } else {
        editor_insert(ed, s);
        if (app->win->focus == FOCUS_AGENT) agent_context_typed(app, s);
    }
    app->dirty = true;
}

// --- housekeeping ---------------------------------------------------------------

bool app_follow_disk(App *app, OpenDoc *od) {
    // A file still loading is looked at once it is in: its load saw what was on disk.
    if (!od->path || app->peer.od == od || od->load) return false;
    if (doc_disk_state(od->doc) != DISK_MODIFIED) return false;
    if (doc_is_dirty(od->doc)) {
        if (!od->conflict) {
            od->conflict = true;
            app_set_status(app, "%s changed on disk; saving will ask what to do", od->path);
        }
        return false;
    }
    // Nothing to lose: follow the file.
    predict_not_typing(app, od);
    Rope before = rope_clone(buf_text(od->doc->buf));
    bool reloaded = doc_reload(od->doc);
    if (reloaded) {
        localhist_record(app, od, "Changed on disk");
        config_changed(app, od->path);
        agent_disk_changed(app, od, &before);
        app->dirty = true;
    }
    rope_free(&before);
    return reloaded;
}

static void check_disk(App *app) {
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!od->path || app->peer.od == od || od->load) continue;
        DiskState state = doc_disk_state(od->doc);
        if (state == DISK_MODIFIED) {
            app_follow_disk(app, od);
        } else if (state == DISK_DELETED && !od->missing) {
            od->missing = true;
            app_set_status(app, "%s was deleted on disk", od->path);
        } else if (state == DISK_UNCHANGED && od->missing) {
            od->missing = false;
        }
    }
}

void app_reload_config(App *app) {
    load_settings(app);
    load_keymap(app);
    app_apply_settings(app);
}

static void check_config_files(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = config_dir(scratch.arena);
    char *settings =
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/settings.json", STR_ARG(dir)));
    char *keymap =
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/keymap.json", STR_ARG(dir)));
    char *theme = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/themes/%s.json",
                                                  STR_ARG(dir), theme_in_use(app)));
    bool settings_changed = file_mtime(settings) != app->settings_mtime;
    char *icons = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/icon_themes/%s.json",
                                                  STR_ARG(dir), app_icon_theme_in_use(app)));
    bool theme_changed = app->theme_mtime != 0 && file_mtime(theme) != app->theme_mtime;
    bool icons_changed = app->icon_theme_mtime != 0 && file_mtime(icons) != app->icon_theme_mtime;
    if (settings_changed) load_settings(app);
    if (settings_changed || theme_changed) {
        app_apply_settings(app);
    } else if (icons_changed) {
        load_icon_theme(app);
        app->dirty = true;
    }
    if (file_mtime(keymap) != app->keymap_mtime) load_keymap(app);
    scratch_end(scratch);
}

static void share_tick(App *app) {
    if (!app->share) return;
    u64 received = share_received(app->share);
    ShareState state = share_poll(app->share);
    if (share_received(app->share) != received) app->dirty = true;
    if (state == app->share_state) return;
    app->share_state = state;
    if (state == SHARE_CONNECTED && !app->share_od) {
        // The host's file has arrived: show it.
        Document *doc = doc_new(1);
        buf_free(doc->buf);
        doc->buf = share_buffer(app->share);
        OpenDoc *od = doc_add(app, doc, NULL);
        ArenaMark scratch = scratch_begin(NULL);
        od->shared_name = dup_cstr(str_cstr(scratch.arena, share_name(app->share)));
        scratch_end(scratch);
        doc_attach_syntax(app, od);
        app->share_od = od;
        Tab *t = tab_new(app, od);
        array_push(&app->win->active_pane->tabs, t);
        app_activate(app, app->win->active_pane, (u32)app->win->active_pane->tabs.len - 1);
    }
    if (state == SHARE_CONNECTED)
        editor_set_publish_selections(app_view_of(app, app->share_od)->ed, true);
    app_set_status(app, state == SHARE_CONNECTED ? "sharing: connected"
                                                 : "sharing: the other side left");
}

// --- switching project ----------------------------------------------------------

static void switch_project(App *app, const char *path) {
    zen_leave(app); // the window leaves full screen; the docks are made again anyway
    app_shutdown_workspace(app);
    app_drop_other_windows(app); // the session brings them back when it lists them
    usize from = offsetof(App, settings), to = offsetof(App, meter);
    memset((char *)app + from, 0, to - from);
    // And of its window, what it showed of that project: from its layout to zen mode.
    from = offsetof(AppWindow, layout), to = offsetof(AppWindow, hints);
    memset((char *)app->win + from, 0, to - from);
    app->laid_out = NULL;
    app->win->drag_divider = NULL;
    app->win->drag_tab = NULL;
    app->win->drag_side = 0;
    app->untitled_count = 0;
    // What the command line asked for belonged to the first project.
    app->opt.host = app->opt.join = NULL;
    app->opt.demo_peer = false;
    app->opt.start_line = 0;
    app_init_workspace(app, path);
    wye_app_rooted(app);
    if (app->win->fonts) app_update_fonts(app);
    app_set_status(app, "opened %s", app->root);
}

void app_restart_workspace(App *app) {
    char *root = dup_cstr(app->root);
    switch_project(app, root);
    free(root);
}

void app_request_project(App *app, const char *path) {
    free(app->pending_project);
    app->pending_project = dup_cstr(path);
    app->switch_confirmed = false;
    app->dirty = true;
}

static void switch_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (!app->win->asked.switch_to[0] || item->ref == 2) return;
    if (item->ref == 0) {
        act_save_all(app, 1, 0);
        for (usize i = 0; i < app->docs.len; i++)
            if (lost_on_exit(app, app->docs.items[i])) return; // save-all said what is in the way
    }
    app_request_project(app, app->win->asked.switch_to);
    app->switch_confirmed = true;
}

static void project_tick(App *app) {
    if (!app->pending_project) return;
    char *path = app->pending_project;
    bool confirmed = app->switch_confirmed;
    app->pending_project = NULL;
    app->switch_confirmed = false;
    char resolved[PATH_MAX];
    bool ok = realpath(path, resolved) && os_file_info(resolved).is_dir;
    if (!ok) app_set_status(app, "%s is not a folder", path);
    free(path);
    if (!ok) return;
    if (!app->no_project && !strcmp(resolved, app->root)) {
        app_set_status(app, "%s is already open", resolved);
        return;
    }
    // A folder another window shows is brought to the front; and a window that shares its
    // project keeps it, the folder taking a window of its own. So does any window that has a
    // project when "windows.open_in" is "new".
    ArenaMark scratch = scratch_begin(NULL);
    Str root = project_find_root(scratch.arena, resolved);
    bool elsewhere = winset_find_project(app->wye->set, root) != 0 || app->windows.len > 1;
    scratch_end(scratch);
    elsewhere |= !app->no_project && app->settings.windows.open_in == WINDOWS_OPEN_NEW;
    if (elsewhere) {
        wye_open_path(app->wye, resolved, app->windows.len > 1, 0);
        return;
    }
    u32 unsaved = 0;
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i]->format_deadline_ns) app_save_now(app, app->docs.items[i]);
    hot_exit_flush(app);
    for (usize i = 0; i < app->docs.len; i++) unsaved += lost_on_exit(app, app->docs.items[i]);
    if (unsaved && !confirmed) {
        static const char *const choices[] = {"Save all and open the folder",
                                              "Open the folder without saving", "Cancel"};
        snprintf(app->win->asked.switch_to, sizeof app->win->asked.switch_to, "%s", resolved);
        char title[96];
        snprintf(title, sizeof title, "%u file%s unsaved changes", unsaved,
                 unsaved == 1 ? " has" : "s have");
        picker_choice(app, title, choices, 3, switch_answer);
        return;
    }
    switch_project(app, resolved);
}

void app_path_renamed(App *app, const char *from, const char *to) {
    usize n = strlen(from);
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!od->path || strncmp(od->path, from, n) != 0 || (od->path[n] && od->path[n] != '/'))
            continue;
        ArenaMark scratch = scratch_begin(NULL);
        char *moved =
            dup_cstr(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s%s", to, od->path + n)));
        scratch_end(scratch);
        hot_exit_forget(app, od); // kept again under the new path, at the next tick
        free(od->path);
        od->path = moved;
        if (od->doc->path) { // an image's document has none
            free(od->doc->path);
            od->doc->path = dup_cstr(moved);
        }
        doc_attach_syntax(app, od); // the new name may mean another language
    }
    app_each_editor_tab(app, tab_apply_settings);
    app->dirty = true;
}

void app_refresh_fields(App *app) {
    if (app->win->find.open &&
        buf_text_edit_count(app->win->find.query_buf) != app->win->find.seen_query_edits)
        find_refresh(app, true);
    if (app->win->picker.open &&
        buf_text_edit_count(app->win->picker.buf) != app->win->picker.seen_edits)
        picker_refresh(app);
}

void app_tick(App *app) {
    project_tick(app);
    large_tick(app);
    keycast_tick_app(app);
    modal_editing_tick(app);
    if (usage_sample(&app->usage, &app->meter, app->now_ns)) {
        // Who used the processor is looked at only while the performance panel shows it.
        if (app->perf_open) {
            usage_sample_parts(&app->usage, app->pool, app->now_ns);
            perf_sample_memory(app);
        }
        app->dirty = true;
    }
    telemetry_tick(app);
    update_tick(app);
    bool fs = atomic_exchange(&app->fs_changed, false);
    bool git = atomic_exchange(&app->git_changed, false) || fs;
    if (git || app->now_ns - app->disk_checked_ns > 1000000000ull) {
        app->disk_checked_ns = app->now_ns;
        check_disk(app);
        check_config_files(app);
        python_disk_changed(app);
        coverage_disk_changed(app, git);
        if (fs) start_scan(app);
        if (git) git_refresh(app);
    }
    if (app->rescan_wanted && !app->scanning) start_scan(app);
    if (app->now_ns - app->session_saved_ns > 30000000000ull) {
        app->session_saved_ns = app->now_ns;
        app_save_session(app);
    }
    if (app->peer.buf && app->now_ns / 1000000 >= app->peer.next_ms) {
        peer_step(app);
        app->peer.next_ms = app->now_ns / 1000000 + 350;
        app->dirty = true;
    }
    share_tick(app);
    // Syntax trees follow their buffers; a newly installed tree means new colors.
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!od->syntax) continue;
        doc_detect_language(app, od);
        syntax_update(od->syntax);
        if (syntax_generation(od->syntax) != od->syntax_seen) {
            od->syntax_seen = syntax_generation(od->syntax);
            app->dirty = true;
        }
    }
    terminal_tick(app);
    device_tick(app);
    git_tick(app);
    multi_tick(app);
    review_tick(app);
    hosting_tick(app);
    review_agent_tick(app);
    compare_tick(app);
    project_find_tick(app);
    assist_tick(app);
    debug_tick(app);
    collab_tick(app);
    agent_tick(app);
    control_tick(app);
    predict_tick(app);
    voice_tick(app);
    record_tick(app);
    python_tick(app);
    notebook_kernel_tick(app);
    autosave_tick(app);
    hot_exit_tick(app);
    inline_assist_tick(app);
    agent_context_tick(app);
    tags_tick(app);
    tab_switcher_note_active(app);
    ext_tick(app);
    database_tick(app);
    containers_tick(app);
    kube_tick(app);
    http_client_tick(app);
    images_tick(app);
    sheet_view_tick(app);
    bookmarks_tick(app);
    coverage_tick(app);
    app_refresh_fields(app);
    settings_view_tick(app); // after the list: the theme it has selected is the one drawn
    if (app->win->status[0] && app->now_ns > app->win->status_until_ns) {
        app->win->status[0] = 0;
        app->dirty = true;
    }
}

static void wake_window(void *user) {
    platform_wake();
}

void app_window_init(App *app) {
    AppWindow *w = app->win;
    app_docks_init(app);
    w->root_pane = pane_new(NULL);
    w->active_pane = w->last_pane = w->root_pane;
    w->dock = pane_new(NULL);
    w->dock_h = roundf(280 * w->scale);
    w->focus = FOCUS_EDITOR;
    app_window_title(app);
}

Str app_window_name(App *app, AppWindow *w, Arena *arena) {
    UNUSED(w); // the windows of a project have its name
    const char *name = strrchr(app->root, '/');
    return str_from_cstr(
        app->no_project ? "No Folder"
                        : str_cstr(arena, str_from_cstr(name && name[1] ? name + 1 : app->root)));
}

void app_window_title(App *app) {
    app->wye->menus_stale = true; // the Window menu lists it
    const char *name = strrchr(app->root, '/');
    char title[512];
    snprintf(title, sizeof title, "%s - Wye", name && name[1] ? name + 1 : app->root);
    window_set_title(app->win->window, app->no_project ? "Wye" : title);
}

void app_init_workspace(App *app, const char *path) {
    pthread_mutex_init(&app->watch_lock, NULL);
    ArenaMark scratch = scratch_begin(NULL);
    // Built-in grammars, then any the user installed as shared libraries.
    app->languages = registry_new(true);
    registry_load_dir(app->languages,
                      str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/grammars",
                                                      STR_ARG(config_dir(scratch.arena)))));
    const char *start = path ? path : ".";
    app->root = dup_cstr(str_cstr(scratch.arena, project_find_root(scratch.arena, start)));
    // Launched from the Dock or the Finder the working folder is "/": that is
    // not a project. Start with no folder, and relative paths go to the home.
    if (!path && (app->start_empty || !strcmp(app->root, "/"))) {
        const char *home = getenv("HOME");
        free(app->root);
        app->root = dup_cstr(home && *home ? home : "/");
        app->no_project = true;
    }
    assist_init(app);
    // Extensions first: they bring languages and themes the rest may ask for.
    ext_init(app);
    debug_init(app);
    device_init(app);
    tests_init(app);
    bookmarks_init(app);
    coverage_init(app);
    python_init(app);
    collab_init(app);
    agent_init(app);
    predict_init(app);
    mic_init(app);
    voice_init(app);
    record_init(app);
    database_init(app);
    containers_init(app);
    load_settings(app);
    load_keymap(app);
    load_theme(app);
    load_icon_theme(app);
    localhist_init(app); // before the session's files are opened: they get their undo back
    app_window_init(app);

    bool is_file = path && !os_file_info(path).is_dir;
    // --diff opens its comparison whether the path given is a file or the project's folder.
    bool comparing = app->opt.diff_old != NULL;
    bool restored = false;
    if (!is_file && !comparing && app->settings.restore_session && !app->opt.no_session)
        restored = restore_session(app);
    // Unsaved texts the session's tabs did not bring back: after a crash, or of files that
    // had no tab of their own.
    hot_exit_restore(app);
    // The agent's threads come back with the session, and are listed either way.
    if (app->settings.restore_session && !app->opt.no_session) agent_restore_threads(app);
    control_init(app);
    // On the command line a path is relative to the working folder, which need not be the
    // project's root.
    char cwd[PATH_MAX];
    bool have_cwd = getcwd(cwd, sizeof cwd) != NULL;
    if (comparing) {
        const char *old = app->opt.diff_old, *now = app->opt.diff_new;
        if (old[0] != '/' && have_cwd)
            old = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", cwd, old));
        if (now[0] != '/' && have_cwd)
            now = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", cwd, now));
        compare_files(app, old, now);
    } else if (is_file) {
        const char *full = path;
        if (path[0] != '/' && have_cwd)
            full = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", cwd, path));
        Tab *t = app_open_path(app, full);
        if (t && app->opt.start_line > 1 && t->od->load) t->load_line = app->opt.start_line;
        if (t && app->opt.start_line > 1)
            editor_set_cursor(t->ed,
                              rope_line_start(buf_text(t->od->doc->buf), app->opt.start_line - 1));
    }
    if (!app_active_tab(app) && !restored) new_untitled(app);
    Tab *t = app_active_tab(app);
    if (t && app->opt.demo_peer) peer_start(app, t);
    if (t && app->opt.host) {
        Str name = base_name(app_display_path(app, t->od, scratch.arena));
        app->share = share_host(app->opt.host, t->od->doc->buf, name, wake_window, app);
        app->share_od = app->share ? t->od : NULL;
    } else if (app->opt.join) {
        app->share = share_join(app->opt.join, wake_window, app);
    }
    if ((app->opt.host || app->opt.join) && !app->share) {
        fprintf(stderr, "wye: sharing: %s\n", strerror(errno));
        app_set_status(app, "sharing: %s", strerror(errno));
    }
    app->win->focus = FOCUS_EDITOR;

    start_scan(app);
    // An application test changes files with its disk-* commands, which say so themselves;
    // a watcher's late notice would arrive at a moment the test does not control.
    bool watch = !app->opt.test || app->opt.watch;
    if (!app->no_project && watch) app->watcher = watch_start(app->root, on_root_change, app);
    for (u32 i = 0; i < app->folder_count && watch; i++)
        if (!app->folder_watchers[i])
            app->folder_watchers[i] = watch_start(app->folders[i], on_fs_change, app);
    files_recent_add(app);
    scratch_end(scratch);
}

static void pane_free(App *app, Pane *p) {
    if (!p) return;
    if (p->split) {
        pane_free(app, p->a);
        pane_free(app, p->b);
    }
    for (usize i = 0; i < p->tabs.len; i++) tab_free(app, p->tabs.items[i]);
    array_free(&p->tabs);
    array_free(&p->tab_rects);
    array_free(&p->crumb_items);
    free(p);
}

void app_window_free_tabs(App *app) {
    AppWindow *w = app->win;
    pane_free(app, w->dock);
    w->dock = NULL;
    pane_free(app, w->root_pane);
    w->root_pane = w->active_pane = w->last_pane = NULL;
}

void app_window_free(App *app) {
    AppWindow *w = app->win;
    FindBar *f = &w->find;
    editor_free(f->query);
    editor_free(f->replace);
    buf_free(f->query_buf);
    buf_free(f->replace_buf);
    memset(f, 0, sizeof *f);
    editor_free(w->picker.query);
    buf_free(w->picker.buf);
    array_free(&w->picker.items);
    array_free(&w->picker.all);
    memset(&w->picker, 0, sizeof w->picker);
    map_free(&w->tree.expanded);
    tree_unmark(app);
    array_free(&w->tree.marked);
    array_free(&w->tree.rows);
    array_free(&w->tree.row_first);
    array_free(&w->tree.row_depth);
    array_free(&w->outline_panel.rows);
    array_free(&w->switcher.tabs);
    ui_layout_free(&w->layout);
}

void app_shutdown_workspace(App *app) {
    hot_exit_closing(app); // before the session, which lists the untitled tabs it kept
    app_save_session(app);
    watch_stop(app->watcher);
    folders_free(app);
    for (usize i = 0; i < app->changed_paths.len; i++) free(app->changed_paths.items[i]);
    array_free(&app->changed_paths);
    project_find_shutdown(app); // ends a search that is still running
    git_closing(app);
    tree_sizes_drop(app);
    pool_wait_idle(app->pool);
    pool_run_main(app->pool); // a scan that just finished hands over its snapshot
    // That scan may have started a walk for the sizes, which is not left to finish later,
    // in a workspace that is no longer this one.
    tree_sizes_drop(app);
    pool_wait_idle(app->pool);
    pool_run_main(app->pool);
    tree_sizes_drop(app);
    peer_stop(app);
    // While the tabs and documents they point into still exist.
    predict_shutdown(app);
    spell_shutdown(app);
    voice_shutdown(app);
    record_shutdown(app); // the file of a recording that runs is written
    mic_shutdown(app);
    control_shutdown(app);       // its waits name threads
    agent_browser_shutdown(app); // before the threads, whose browsers it asked pictures of
    agent_shutdown(app);
    agent_context_shutdown(app);
    agent_web_shutdown(app);
    inline_assist_shutdown(app);
    refactor_shutdown(app);
    collab_shutdown(app);
    debug_shutdown(app);
    device_shutdown(app);
    http_client_shutdown(app);
    notebook_kernel_shutdown(app); // before its tabs, which look for it as they close
    data_view_shutdown(app);       // its grids then find no view to tell
    sheet_view_shutdown(app);      // the same
    for (usize i = 0; i < app->windows.len; i++) {
        app->win = app->windows.items[i];
        app_window_free_tabs(app);
    }
    tests_shutdown(app); // after the terminals, which may be waited for
    bookmarks_shutdown(app);
    coverage_shutdown(app);
    python_shutdown(app);
    database_shutdown(app);   // after the grids, which give their portals back
    containers_shutdown(app); // after its tabs, which stopped its engine
    kube_shutdown(app);       // after its tabs, which stopped its engine
    stats_shutdown(app);      // after its tab, which stopped its count
    settings_view_shutdown(app);
    modal_editing_shutdown(app); // after the tabs, whose interpreters use it
    share_stop(app);
    assist_shutdown(app);
    menus_shutdown(app);
    git_shutdown(app);
    hosting_shutdown(app);
    review_agent_shutdown(app);
    images_shutdown(app);
    pcbs_shutdown(app);
    meshes_shutdown(app);
    localhist_shutdown(app); // the documents are let go: their undo is kept
    array_free(&app->docs);
    project_snapshot_free(app->project);
    icon_theme_free(app->icon_theme);
    for (usize i = 0; i < app->windows.len; i++) {
        app->win = app->windows.items[i];
        app_window_free(app);
    }
    for (usize i = 0; i < app->file_clip.len; i++) free(app->file_clip.items[i]);
    array_free(&app->file_clip);
    array_free(&app->keymap);
    ext_shutdown(app); // after everything that may use a language it brought
    // What the files kept for the project; each was emptied by its own shutdown above.
    free(app->agent_context), app->agent_context = NULL;
    free(app->control), app->control = NULL;
    free(app->console_confirm), app->console_confirm = NULL;
    free(app->http_client), app->http_client = NULL;
    free(app->grid_export), app->grid_export = NULL;
    free(app->grid_edit), app->grid_edit = NULL;
    free(app->review_agent), app->review_agent = NULL;
    free(app->tag_link), app->tag_link = NULL;
    registry_free(app->languages);
    free(app->root);
    ignore_free(app->watch_exclude); // the watchers are stopped
    app->watch_exclude = NULL;
    pthread_mutex_destroy(&app->watch_lock);
}
