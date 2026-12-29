// Settings, keymap and themes, read from their files (workspace.h): the default key
// bindings, the parsing of key presses, the theme and icon theme in use, and settings.json.
#include "app/workspace.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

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
    {"cmd-shift-backspace", "picker", "picker-remove-item"},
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

i64 app_file_mtime(const char *path) {
    FileInfo info = os_file_info(path);
    return info.exists ? info.mtime_ns : 0;
}

void app_load_keymap(App *app) {
    array_clear(&app->keymap);
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/keymap.json",
                                                 STR_ARG(config_dir(scratch.arena))));
    app->keymap_mtime = app_file_mtime(path);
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

// Whether the binding is never reached: a key goes to the first binding of its presses whose
// context applies, so one before it with the same presses, everywhere or in its context, takes
// them, as "cmd-b": null in keymap.json does.
bool app_binding_hidden(const App *app, const Binding *b) {
    for (const Binding *e = app->keymap.items; e < b; e++) {
        bool same =
            e->mods1 == b->mods1 && e->key1 == b->key1 && e->mods == b->mods && e->key == b->key;
        if (same && (!e->context[0] || !strcmp(e->context, b->context))) return true;
    }
    return false;
}

bool app_binding_keys(App *app, const char *action, u32 *mods, u32 *key) {
    for (usize i = 0; i < app->keymap.len; i++) {
        const Binding *b = &app->keymap.items[i];
        // A menu shows one press: a sequence is not a shortcut it can show.
        if (b->key1 || strcmp(b->action, action) != 0 || app_binding_hidden(app, b)) continue;
        *mods = b->mods;
        *key = b->key;
        return true;
    }
    return false;
}

// The press a binding starts with: its only one, or the first of a sequence.
bool app_binding_starts_with(const Binding *b, u32 mods, u32 key) {
    return b->key1 ? b->key1 == key && b->mods1 == mods : b->key == key && b->mods == mods;
}

bool app_key_bound(App *app, u32 mods, u32 key) {
    for (usize i = 0; i < app->keymap.len; i++)
        if (app_binding_starts_with(&app->keymap.items[i], mods, key) &&
            app->keymap.items[i].action[0])
            return true;
    return false;
}

// The theme drawn: the one a list of themes shows while it is open, else the settings'.
const char *app_theme_in_use(const App *app) {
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
    *mtime = app_file_mtime(path);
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

void app_load_theme(App *app) {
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
    Str name = str_from_cstr(app_theme_in_use(app));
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
void app_load_icon_theme(App *app) {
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
    app->icon_theme_mtime = app_file_mtime(path);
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

void app_load_settings(App *app) {
    char *exclusions = app_dup_cstr(app->settings.file_scan_exclusions);
    char *inclusions = app_dup_cstr(app->settings.file_scan_inclusions);
    settings_default(&app->settings);
    registry_reset_options(app->languages); // overrides removed from the file must not linger
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/settings.json",
                                                 STR_ARG(config_dir(scratch.arena))));
    app->settings_mtime = app_file_mtime(path);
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
        app_rescan(app);
    free(exclusions);
    free(inclusions);
    telemetry_configure(app);
}