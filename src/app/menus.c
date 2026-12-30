// The menu bar and the context menus. Both only name actions: what an item
// does, and its shortcut, come from the action table and the keymap.
//
// When a phase adds actions a user should find, add them to k_bar and, where
// they apply to what is under the pointer, to a context menu below.
#include "app/app.h"

#include "base/arena.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REVEAL (OS_MACOS ? "Reveal in Finder" : "Reveal in File Manager")

typedef struct MenuDef {
    u8 level;
    const char *title; // "-" is a separator
    const char *action;
} MenuDef;

// The menu bar. "@recent" stands for the recent folders.
static const MenuDef k_bar[] = {
    {0, "Wye", NULL},
    {1, "About Wye", "about"},
    {1, "Check for Updates…", "check-for-updates"},
    {1, "Clean Up Files…", "clean-up-files"},
    {1, "-", NULL},
    {1, "Settings", NULL},
    {2, "Settings Editor…", "open-settings-editor"},
    {2, "Open Settings", "open-settings"},
    {2, "Open Default Settings", "open-default-settings"},
    {2, "Open Keymap", "open-keymap"},
    {2, "Open Default Keymap", "open-default-keymap"},
    {2, "Key Bindings…", "edit-key-bindings"},
    {2, "Configure Snippets", "configure-snippets"},
    {2, "-", NULL},
    {2, "Theme…", "choose-theme"},
    {2, "Icon Theme…", "choose-icon-theme"},
    {1, "Extensions", NULL},
    {2, "Show Extensions", "extensions"},
    {2, "Install Extension from Folder…", "install-extension"},
    {2, "Browse Registry…", "browse-extensions"},
    {2, "Check for Updates", "check-extension-updates"},
    {2, "Update Extension", "update-extension"},
    {2, "Turn Extension Off or On", "toggle-extension"},
    {2, "Reload Extensions", "reload-extensions"},
    {2, "@extensions", NULL},
    {1, "-", NULL},
    {1, "Hide Wye", "native:hide"},
    {1, "Hide Others", "native:hide-others"},
    {1, "Show All", "native:show-all"},
    {1, "-", NULL},
    {1, "Quit Wye", "quit"},

    {0, "File", NULL},
    {1, "New File", "new-file"},
    {1, "New Window", "new-window"},
    {1, "New Window on This Project", "new-window-on-project"},
    {1, "-", NULL},
    {1, "Open File…", "open-file"},
    {1, "Open Folder…", "open-folder"},
    {1, "Open Folder in New Window…", "open-folder-in-new-window"},
    {1, "Open Remote Project…", "open-remote-project"},
    {1, "Add Folder to Project…", "add-folder-to-project"},
    {1, "Open Recent", NULL},
    {2, "@recent", NULL},
    {1, "Open Recent in New Window…", "open-recent-in-new-window"},
    {1, "-", NULL},
    {1, "Save", "save"},
    {1, "Save As…", "save-as"},
    {1, "Save All", "save-all"},
    {1, "Reopen with Encoding…", "reopen-with-encoding"},
    {1, "Save with Encoding…", "save-with-encoding"},
    {1, "Open in Hex Editor", "open-in-hex-editor"},
    {1, "Local History", NULL},
    {2, "Show Local History…", "local-history"},
    {2, "Restore Deleted File…", "local-history-restore-deleted"},
    {2, "Put Label…", "local-history-put-label"},
    {1, "Compare", NULL},
    {2, "Compare Files…", "compare-files"},
    {2, "Compare Active File with…", "compare-with-file"},
    {2, "Compare with Saved", "compare-with-saved"},
    {2, "Compare with Clipboard", "compare-with-clipboard"},
    {2, "Select for Compare", "compare-select"},
    {2, "Compare with Selected", "compare-with-selected"},
    {2, "-", NULL},
    {2, "Next Change", "compare-next-change"},
    {2, "Previous Change", "compare-previous-change"},
    {2, "Split or Unified", "compare-toggle-layout"},
    {2, "Ignore Whitespace", "compare-toggle-whitespace"},
    {2, "Swap Sides", "compare-swap"},
    {2, "Show All Lines", "compare-show-all"},
    {2, "Copy as Patch", "compare-copy-patch"},
    {2, "Open File", "compare-open-file"},
    {1, "-", NULL},
    {1, "Share Project…", "collab-share-project"},
    {1, "Join…", "collab-join"},
    {1, "Copy Invitation", "collab-copy-invitation"},
    {1, "Stop Sharing or Leave", "collab-leave"},
    {1, "-", NULL},
    {1, "Close Tab", "close-tab"},
    {1, "Close Other Tabs", "close-other-tabs"},
    {1, "Close All Tabs", "close-all-tabs"},

    {0, "Edit", NULL},
    {1, "Undo", "undo"},
    {1, "Redo", "redo"},
    {1, "Soft Undo", "soft-undo"},
    {1, "Soft Redo", "soft-redo"},
    {1, "-", NULL},
    {1, "Cut", "cut"},
    {1, "Copy", "copy"},
    {1, "Paste", "paste"},
    {1, "-", NULL},
    {1, "Find", "find"},
    {1, "Replace", "replace"},
    {1, "Find in Project", "find-in-project"},
    {1, "Replace in Project", "replace-in-project"},
    {1, "Find Next", "find-next"},
    {1, "Find Previous", "find-previous"},
    {1, "-", NULL},
    {1, "Toggle Comment", "toggle-comment"},
    {1, "Toggle Block Comment", "toggle-block-comment"},
    {1, "Lines", NULL},
    {2, "Move Line Up", "move-line-up"},
    {2, "Move Line Down", "move-line-down"},
    {2, "Duplicate Line Up", "duplicate-line-up"},
    {2, "Duplicate Line Down", "duplicate-line-down"},
    {2, "Delete Line", "delete-line"},
    {2, "Join Lines", "join-lines"},
    {2, "Wrap Paragraph", "wrap-paragraph"},
    {2, "-", NULL},
    {2, "Insert Line Above", "insert-line-above"},
    {2, "Insert Line Below", "insert-line-below"},
    {2, "-", NULL},
    {2, "Sort Lines", "sort-lines"},
    {2, "Sort Lines, Ignoring Case", "sort-lines-case-insensitive"},
    {2, "Reverse Lines", "reverse-lines"},
    {2, "Remove Duplicate Lines", "unique-lines"},
    {2, "Trim Trailing Whitespace", "trim-trailing-whitespace"},
    {1, "Transform", NULL},
    {2, "UPPERCASE", "convert-to-uppercase"},
    {2, "lowercase", "convert-to-lowercase"},
    {2, "Title Case", "convert-to-title-case"},
    {2, "snake_case", "convert-to-snake-case"},
    {2, "camelCase", "convert-to-camel-case"},
    {2, "kebab-case", "convert-to-kebab-case"},
    {2, "sWAP cASE", "swap-case"},
    {2, "-", NULL},
    {2, "Transpose", "transpose"},
    {1, "-", NULL},
    {1, "Pick Color…", "pick-color"},
    {1, "Rename Symbol…", "rename"},
    {1, "Format Document", "format-document"},
    {1, "Format Selection", "format-selection"},
    {1, "Code Actions…", "code-actions"},
    {1, "Code Lens…", "code-lens"},
    {1, "Refactor", NULL},
    {2, "Extract Method…", "extract-method"},
    {2, "Change Signature…", "change-signature"},
    {2, "Move…", "move-definition"},
    {1, "Templates", NULL},
    {2, "Expand Template", "expand-template"},
    {2, "Insert Template…", "insert-template"},
    {2, "Surround With…", "surround-with-template"},
    {1, "Inline Assist…", "inline-assist"},
    {1, "Expand Emmet Abbreviation", "emmet-expand"},
    {1, "Spelling", NULL},
    {2, "Spelling Suggestions…", "spell-suggest"},
    {2, "Add to Dictionary", "spell-add-word"},
    {2, "Add to Project Dictionary", "spell-add-word-to-project"},
    {2, "Next Misspelling", "spell-next"},
    {2, "Previous Misspelling", "spell-previous"},
    {2, "Check Spelling", "toggle-spell-check"},
    {1, "Macros", NULL},
    {2, "Start or Stop Recording", "macro-toggle-recording"},
    {2, "Play Back", "macro-play"},
    {2, "Save…", "macro-save"},
    {2, "Run…", "macro-run"},
    {1, "-", NULL},
    {1, "Modal Editing", NULL},
    {2, "Off", "modal-editing-off"},
    {2, "Vim", "modal-editing-vim"},
    {2, "Helix", "modal-editing-helix"},
    {2, "-", NULL},
    {2, "Normal Mode", "modal-normal-mode"},
    {2, "Insert Mode", "modal-insert-mode"},
    {1, "Edit Predictions", NULL},
    {2, "Accept", "prediction-accept"},
    {2, "Accept Word", "prediction-accept-word"},
    {2, "Accept Line", "prediction-accept-line"},
    {2, "Dismiss", "prediction-dismiss"},
    {2, "Predict Here", "prediction-show"},
    {2, "Turn On or Off", "prediction-toggle"},
    {2, "Choose Model…", "prediction-model"},
    {2, "Restart the Model's Server", "prediction-restart"},
    {2, "Show Statistics", "prediction-stats"},
    {2, "Delete Downloaded Models…", "prediction-delete-models"},
    {1, "Voice", NULL},
    {2, "Dictate", "voice-dictate"},
    {2, "Voice Command", "voice-command"},
    {2, "Stop and Transcribe", "voice-stop"},
    {2, "Cancel Recording", "voice-cancel"},
    {2, "Choose Microphone…", "voice-choose-microphone"},
    {2, "Choose Language…", "voice-choose-language"},
    {2, "Restart the Voice Server", "voice-restart"},
    {2, "Delete Downloaded Voice Models…", "voice-delete-models"},

    {0, "Selection", NULL},
    {1, "Select All", "select-all"},
    {1, "Expand Selection", "select-larger-syntax-node"},
    {1, "Shrink Selection", "select-smaller-syntax-node"},
    {1, "Expand Selection To", NULL},
    {2, "Line", "expand-selection-to-line"},
    {2, "Brackets", "expand-selection-to-brackets"},
    {2, "Indentation", "expand-selection-to-indentation"},
    {2, "Tag", "expand-selection-to-tag"},
    {1, "-", NULL},
    {1, "Add Cursor Above", "add-cursor-above"},
    {1, "Add Cursor Below", "add-cursor-below"},
    {1, "Select Next Occurrence", "select-next-occurrence"},
    {1, "Skip Occurrence", "skip-occurrence"},
    {1, "Select All Occurrences", "select-all-occurrences"},
    {1, "Column Selection", NULL},
    {2, "Up", "select-column-up"},
    {2, "Down", "select-column-down"},
    {2, "Left", "select-column-left"},
    {2, "Right", "select-column-right"},

    {0, "View", NULL},
    {1, "Zoom In", "font-bigger"},
    {1, "Zoom Out", "font-smaller"},
    {1, "Reset Zoom", "font-reset"},
    {1, "-", NULL},
    {1, "Toggle Sidebar", "toggle-sidebar"},
    {1, "File Tree", "focus-file-tree"},
    {1, "File Sizes in the Tree", "toggle-file-sizes"},
    {1, "Editor Layout", NULL},
    {2, "Split Right", "split-right"},
    {2, "Split Down", "split-down"},
    {2, "Focus Next Pane", "focus-next-pane"},
    {2, "-", NULL},
    {2, "Pin or Unpin Tab", "pin-tab"},
    {2, "Move Tab Left", "move-tab-left"},
    {2, "Move Tab Right", "move-tab-right"},
    {2, "Move Tab to Next Pane", "move-tab-to-next-pane"},
    {2, "Move Tab to New Window", "move-tab-to-new-window"},
    {1, "-", NULL},
    {1, "Preview", "markdown-preview"},
    {1, "Preview to the Side", "markdown-preview-to-the-side"},
    {1, "Spreadsheet", NULL},
    {2, "Next Sheet", "sheet-next"},
    {2, "Previous Sheet", "sheet-previous"},
    {1, "Circuit Board", NULL},
    {2, "Other Side", "pcb-flip"},
    {2, "Whole Board", "pcb-whole-board"},
    {2, "-", NULL},
    {2, "Copper", "pcb-toggle-copper"},
    {2, "Inner Layers", "pcb-toggle-inner-layers"},
    {2, "Solder Mask", "pcb-toggle-mask"},
    {2, "Silkscreen", "pcb-toggle-silkscreen"},
    {2, "Paste", "pcb-toggle-paste"},
    {2, "Outline", "pcb-toggle-outline"},
    {2, "Holes", "pcb-toggle-holes"},
    {2, "Drawings", "pcb-toggle-drawings"},
    {1, "3D Model", NULL},
    {2, "Reset View", "mesh-reset-view"},
    {2, "-", NULL},
    {2, "Front", "mesh-view-front"},
    {2, "Back", "mesh-view-back"},
    {2, "Left", "mesh-view-left"},
    {2, "Right", "mesh-view-right"},
    {2, "Top", "mesh-view-top"},
    {2, "Bottom", "mesh-view-bottom"},
    {1, "-", NULL},
    {1, "Toggle Soft Wrap", "toggle-wrap"},
    {1, "Toggle Minimap", "toggle-minimap"},
    {1, "Toggle Fold", "toggle-fold"},
    {1, "Toggle Inlay Hints", "toggle-inlay-hints"},
    {1, "Toggle Keystrokes", "toggle-keystrokes"},
    {1, "Shortcut Hints", "toggle-shortcut-hints"},
    {1, "Performance", "toggle-performance"},
    {1, "Telemetry", "toggle-telemetry"},
    {1, "-", NULL},
    {1, "Terminal Panel", "toggle-terminal"},
    {1, "Outline Panel", "outline-panel"},
    {1, "Git Panel", "git-panel"},
    {1, "Debugger Panel", "debugger-panel"},
    {1, "Collab Panel", "collab-panel"},
    {1, "Agent Panel", "agent-panel"},
    {1, "Database Panel", "database-panel"},
    {1, "Containers", "containers-show"},
    {1, "Podman", "podman-show"},
    {1, "Kubernetes", "kube-show"},
    {1, "Project Statistics", "project-statistics"},
    {1, "Review Changes", "git-project-diff"},
    {1, "Problems", "problems"},
    {1, "Language Servers", "language-servers"},
    {1, "Change Language…", "choose-language"},
    {1, "Theme…", "choose-theme"},
    {1, "Icon Theme…", "choose-icon-theme"},
    {1, "-", NULL},
    {1, "Zen Mode", "toggle-zen-mode"},
    {1, "Zoom Pane", "toggle-zoom"},
    {1, "Enter Full Screen", "native:fullscreen"},
    {1, "-", NULL},
    {1, "Record Window", "record-window"},
    {1, "Record Tab", "record-tab"},
    {1, "Pause Recording", "record-pause"},
    {1, "Stop Recording", "record-stop"},

    {0, "Go", NULL},
    {1, "Back", "go-back"},
    {1, "Forward", "go-forward"},
    {1, "-", NULL},
    {1, "Command Palette…", "command-palette"},
    {1, "-", NULL},
    {1, "Go to File…", "find-file"},
    {1, "Go to Symbol in Editor…", "go-to-symbol"},
    {1, "Go to Symbol in Project…", "go-to-project-symbol"},
    {1, "Go to Line…", "go-to-line"},
    {1, "-", NULL},
    {1, "Go to Definition", "go-to-definition"},
    {1, "Go to Type Definition", "go-to-type-definition"},
    {1, "Go to Implementation", "go-to-implementation"},
    {1, "Find All References", "find-references"},
    {1, "Show Callers", "show-incoming-calls"},
    {1, "Show Calls", "show-outgoing-calls"},
    {1, "Show Supertypes", "show-supertypes"},
    {1, "Show Subtypes", "show-subtypes"},
    {1, "Open Link", "open-link"},
    {1, "-", NULL},
    {1, "Next Problem", "next-problem"},
    {1, "Previous Problem", "previous-problem"},
    {1, "-", NULL},
    {1, "Bookmarks", NULL},
    {2, "Toggle Bookmark", "bookmark-toggle"},
    {2, "Next Bookmark", "bookmark-next"},
    {2, "Previous Bookmark", "bookmark-previous"},
    {2, "All Bookmarks…", "bookmark-list"},
    {2, "-", NULL},
    {2, "Clear Bookmarks in File", "bookmark-clear-file"},
    {2, "Clear All Bookmarks", "bookmark-clear-all"},
    {1, "-", NULL},
    {1, "Go to Matching Bracket", "jump-to-bracket"},
    {1, "Next Tab", "next-tab"},
    {1, "Previous Tab", "previous-tab"},
    {1, "Switch Tab…", "tab-switcher"},

    {0, "Git", NULL},
    {1, "Stage Change", "git-stage-hunk"},
    {1, "Stage Selected Lines", "git-stage-lines"},
    {1, "Unstage Change", "git-unstage-hunk"},
    {1, "Unstage Selected Lines", "git-unstage-lines"},
    {1, "Revert Change", "git-revert-hunk"},
    {1, "Show Change", "git-show-change"},
    {1, "Next Change", "git-next-change"},
    {1, "Previous Change", "git-previous-change"},
    {1, "-", NULL},
    {1, "Merge Editor", "conflict-merge-editor"},
    {1, "Reset Result to Conflicts", "merge-reset-result"},
    {1, "Next Conflict", "conflict-next"},
    {1, "Previous Conflict", "conflict-previous"},
    {1, "Use Ours", "conflict-use-ours"},
    {1, "Use Theirs", "conflict-use-theirs"},
    {1, "Use Both", "conflict-use-both"},
    {1, "Use Base", "conflict-use-base"},
    {1, "Resolve Conflict with Agent", "conflict-resolve-with-agent"},
    {1, "Mark Resolved", "git-mark-resolved"},
    {1, "Continue Merge or Rebase", "git-continue"},
    {1, "Abort Merge or Rebase…", "git-abort"},
    {1, "-", NULL},
    {1, "Stage All", "git-stage-all"},
    {1, "Write Commit Message", "git-generate-message"},
    {1, "Commit", "git-commit"},
    {1, "Amend Last Commit", "git-amend"},
    {1, "Switch Branch…", "git-switch-branch"},
    {1, "Merge Branch…", "git-merge-branch"},
    {1, "Rebase onto Branch…", "git-rebase-branch"},
    {1, "Interactive Rebase…", "git-rebase-interactive"},
    {1, "Start Rebase", "rebase-start"},
    {1, "-", NULL},
    {1, "Stash Changes", "git-stash"},
    {1, "Pop Stash…", "git-stash-pop"},
    {1, "Apply Stash…", "git-stash-apply"},
    {1, "Drop Stash…", "git-stash-drop"},
    {1, "-", NULL},
    {1, "Show Blame Column", "git-toggle-blame"},
    {1, "Show Commit of Line", "git-show-line-commit"},
    {1, "Log", "git-log"},
    {1, "Show Commit", "git-log-show-commit"},
    {1, "Cherry-Pick Commit", "git-log-cherry-pick"},
    {1, "Copy Commit Hash", "git-log-copy-hash"},
    {1, "Search Log…", "git-log-search"},
    {1, "Compare Selected Commits", "git-log-compare"},
    {1, "History of Selected Lines", "git-line-history"},
    {1, "-", NULL},
    {1, "Pull Requests…", "hosting-pull-requests"},
    {1, "Submit Review…", "hosting-submit-review"},
    {1, "Comment on Pull Request…", "hosting-comment"},
    {1, "Refresh Pull Request", "hosting-refresh"},
    {1, "Checks…", "hosting-checks"},
    {1, "Open File of Log Line", "hosting-open-log-line"},
    {1, "Run Check Again…", "hosting-rerun-check"},
    {1, "-", NULL},
    {1, "Review Changes", "git-project-diff"},
    {1, "Review Against Default Branch", "review-open:merge-base"},
    {1, "Review Against…", "review-open"},
    {1, "Compare Branches", "review-compare"},
    {1, "Review Another Branch…", "review-choose-branch"},
    {1, "Compare with Another Branch…", "review-choose-base"},
    {1, "Review: Changes", "review-section-changes"},
    {1, "Review: Commits", "review-section-commits"},
    {1, "Review: Discussion", "review-section-discussion"},
    {1, "Review: Unreviewed Changes", "review-filter-unreviewed"},
    {1, "Review: Reviewed Changes", "review-filter-reviewed"},
    {1, "Review: All Changes", "review-filter-all"},
    {1, "Review: Show Unchanged Lines", "review-toggle-unchanged"},
    {1, "Review Guide", "review-guide"},
    {1, "Review Side by Side", "review-toggle-layout"},
    {1, "Next Unreviewed File", "review-next-unreviewed"},
    {1, "Export Review Comments", "review-export-comments"},
    {1, "Send Review Comments to Agent", "review-send-comments"},
    {1, "Talk with Agent About Review", "review-agent"},
    {1, "Ask Agent for a Review", "review-agent-review"},
    {1, "Ask Agent to Explain the Change", "review-agent-explain"},
    {1, "-", NULL},
    {1, "Fetch", "git-fetch"},
    {1, "Pull", "git-pull"},
    {1, "Pull with Rebase", "git-pull-rebase"},
    {1, "Pull with Merge", "git-pull-merge"},
    {1, "Push", "git-push"},
    {1, "Force Push…", "git-push-force"},

    {0, "Run", NULL},
    {1, "Spawn Task…", "spawn-task"},
    {1, "Run Last Task Again", "run-last-task"},
    {1, "Edit Project Tasks", "edit-tasks"},
    {1, "-", NULL},
    {1, "Run at Cursor", "run-at-cursor"},
    {1, "Run with Coverage at Cursor", "run-at-cursor-with-coverage"},
    {1, "Debug at Cursor", "debug-at-cursor"},
    {1, "Run Last Tests Again", "test-run-again"},
    {1, "Run Failed Tests Again", "test-run-failed"},
    {1, "Test Results…", "test-results"},
    {1, "Show Test Failures", "test-show-failures"},
    {1, "Coverage", NULL},
    {2, "Summary", "coverage-open-summary"},
    {2, "Load Report…", "coverage-load"},
    {2, "Clear", "coverage-clear"},
    {2, "Show in Editor", "coverage-toggle"},
    {2, "-", NULL},
    {2, "Next Uncovered Line", "coverage-next-uncovered"},
    {2, "Previous Uncovered Line", "coverage-previous-uncovered"},
    {2, "Show Line's Counts", "coverage-show-line"},
    {2, "-", NULL},
    {2, "Filter Summary…", "coverage-filter"},
    {2, "Export as LCOV…", "coverage-export"},
    {1, "-", NULL},
    {1, "Python Interpreter…", "python-choose-interpreter"},
    {1, "Create Python Environment", "python-create-environment"},
    {1, "Install Python Dependencies", "python-install-dependencies"},
    {1, "Install Python Package…", "python-install-package"},
    {1, "Python Packages", "python-show-packages"},
    {1, "Notebook", NULL},
    {2, "Run Cell", "notebook-run-cell"},
    {2, "Run Cell and Advance", "notebook-run-cell-and-advance"},
    {2, "Run All Cells", "notebook-run-all-cells"},
    {2, "Interrupt Kernel", "notebook-interrupt-kernel"},
    {2, "Restart Kernel", "notebook-restart-kernel"},
    {2, "Restart Kernel and Run All Cells", "notebook-restart-kernel-and-run-all"},
    {2, "Shut Down Kernel", "notebook-shut-down-kernel"},
    {2, "View as Table…", "notebook-view-as-table"},
    {2, "-", NULL},
    {2, "Add Cell Above", "notebook-add-cell-above"},
    {2, "Add Cell Below", "notebook-add-cell-below"},
    {2, "Delete Cell", "notebook-delete-cell"},
    {2, "Move Cell Up", "notebook-move-cell-up"},
    {2, "Move Cell Down", "notebook-move-cell-down"},
    {2, "Change Cell to Code", "notebook-cell-to-code"},
    {2, "Change Cell to Markdown", "notebook-cell-to-markdown"},
    {2, "-", NULL},
    {2, "Clear Outputs", "notebook-clear-outputs"},
    {2, "Clear All Outputs", "notebook-clear-all-outputs"},
    {2, "-", NULL},
    {2, "Show Notebook as JSON", "notebook-toggle-raw"},
    {1, "Run Python Cell", "python-run-cell"},
    {1, "Run Python Cell and Advance", "python-run-cell-and-advance"},
    {1, "Run All Python Cells", "python-run-all-cells"},
    {1, "Restart Python Console", "python-restart-console"},
    {1, "-", NULL},
    {1, "Start Debugging", "debug-start"},
    {1, "Continue", "debug-continue"},
    {1, "Pause", "debug-pause"},
    {1, "Stop Debugging", "debug-stop"},
    {1, "Restart Debugging", "debug-restart"},
    {1, "-", NULL},
    {1, "Step Over", "debug-step-over"},
    {1, "Step Into", "debug-step-into"},
    {1, "Step Out", "debug-step-out"},
    {1, "Run to Cursor", "debug-run-to-cursor"},
    {1, "Step by Instruction", "debug-instruction-steps"},
    {1, "Show Disassembly", "debug-disassembly"},
    {1, "-", NULL},
    {1, "Toggle Breakpoint", "debug-toggle-breakpoint"},
    {1, "Edit Breakpoint…", "debug-edit-breakpoint"},
    {1, "Add Logpoint…", "debug-add-logpoint"},
    {1, "Add Function Breakpoint…", "debug-add-function-breakpoint"},
    {1, "Clear All Breakpoints", "debug-clear-breakpoints"},
    {1, "Add Watch…", "debug-add-watch"},
    {1, "Set Value…", "debug-set-value"},
    {1, "Break When Value Changes", "debug-break-on-value-change"},
    {1, "View Variable as Table", "debug-view-as-table"},
    {1, "Edit Debug Configurations", "debug-edit-configurations"},
    {1, "-", NULL},
    {1, "Send HTTP Request", "http-send-request"},
    {1, "Stop HTTP Request", "http-cancel-request"},
    {1, "HTTP Environment…", "http-choose-environment"},
    {1, "-", NULL},
    {1, "New Terminal", "new-terminal"},
    {1, "Open in Terminal", "open-in-terminal"},
    {1, "-", NULL},
    {1, "Serial Monitor…", "serial-monitor"},
    {1, "Flash Firmware…", "device-flash"},
    {1, "Stop Flashing", "device-flash-stop"},

    {0, "Agent", NULL},
    {1, "Agent Panel", "agent-panel"},
    {1, "New Thread", "agent-new-thread"},
    {1, "New Thread in Worktree…", "agent-new-worktree-thread"},
    {1, "Threads…", "agent-threads"},
    {1, "Search Threads…", "agent-search-threads"},
    {1, "Next Thread Needing You", "agent-next-attention"},
    {1, "-", NULL},
    {1, "Rename Thread…", "agent-rename-thread"},
    {1, "Move Thread Left", "agent-move-thread-left"},
    {1, "Move Thread Right", "agent-move-thread-right"},
    {1, "Copy Thread", "agent-copy-thread"},
    {1, "Compact Thread", "agent-compact-thread"},
    {1, "Find in Thread…", "agent-find"},
    {1, "Pin or Unpin Message", "agent-pin-message"},
    {1, "Pinned Messages…", "agent-pinned-messages"},
    {1, "Close Thread", "agent-close-thread"},
    {1, "Delete Thread…", "agent-delete-thread"},
    {1, "Open Worktree in New Window", "agent-open-worktree"},
    {1, "Review Thread's Branch", "agent-review-worktree"},
    {1, "Take Thread's Work…", "agent-take-work"},
    {1, "-", NULL},
    {1, "Permission Mode…", "agent-permission-mode"},
    {1, "Plan Mode On/Off", "agent-toggle-plan-mode"},
    {1, "Comment on Plan…", "agent-plan-comment"},
    {1, "Revise Plan", "agent-plan-revise"},
    {1, "Proceed with Plan", "agent-plan-proceed"},
    {1, "Proceed with Plan in Threads", "agent-plan-proceed-in-threads"},
    {1, "Open Plan", "agent-plan-open"},
    {1, "Follow Agent On/Off", "agent-follow"},
    {1, "Undo Agent Change", "agent-undo-change"},
    {1, "Restore Checkpoint", "agent-restore-checkpoint"},
    {1, "Profile…", "agent-profile"},
    {1, "Reasoning Effort…", "agent-reasoning"},
    {1, "Let Agents Run Commands Here…", "agent-trust-folder"},
    {1, "Site Rules…", "agent-web-rules"},
    {1, "Show Browser", "agent-browser-show"},
    {1, "Take Over Browser / Hand Back", "agent-browser-take-over"},
    {1, "Screenshot of Browser", "agent-browser-screenshot"},
    {1, "Record Browser / Stop", "agent-browser-record"},
    {1, "Close Browser", "agent-browser-close"},
    {1, "Sign In to Agent…", "agent-sign-in"},
    {1, "MCP Servers…", "mcp-servers"},
    {1, "Sign Out of MCP Server…", "mcp-sign-out"},
    {1, "-", NULL},
    {1, "Mention…", "agent-mention"},
    {1, "Slash Command…", "agent-slash-command"},
    {1, "Rules Library…", "agent-rules-library"},
    {1, "New Rule…", "agent-new-rule"},
    {1, "Default Rule On/Off", "agent-toggle-default-rule"},
    {1, "-", NULL},
    {1, "Talk About Review", "review-agent"},
    {1, "Ask for a Review", "review-agent-review"},
    {1, "Explain the Change", "review-agent-explain"},
    {1, "-", NULL},
    {1, "Review Agent Changes", "agent-review-changes"},
    {1, "Accept All Changes", "agent-accept-all"},
    {1, "Reject All Changes", "agent-reject-all"},

    {0, "Database", NULL},
    {1, "Database Panel", "database-panel"},
    {1, "New Data Source…", "db-add-source"},
    {1, "-", NULL},
    {1, "Run Statement", "db-run"},
    {1, "Explain Plan", "db-explain"},
    {1, "Explain Analyze", "db-explain-analyze"},
    {1, "Stop", "db-stop"},
    {1, "Choose Data Source…", "db-choose-source"},
    {1, "Choose Schema…", "db-choose-schema"},
    {1, "History…", "db-history"},
    {1, "-", NULL},
    {1, "Connect", "db-connect"},
    {1, "Disconnect", "db-disconnect"},
    {1, "Refresh", "db-refresh"},
    {1, "New Query Console", "db-new-console"},
    {1, "Open Table", "db-open-table"},
    {1, "Show DDL", "db-show-ddl"},
    {1, "Properties", "db-properties"},
    {1, "Export Data…", "grid-export"},
    {1, "Import Data…", "grid-import"},
    {1, "-", NULL},
    {1, "Edit Cell", "grid-edit-cell"},
    {1, "Set NULL", "grid-set-null"},
    {1, "Add Row", "grid-add-row"},
    {1, "Duplicate Row", "grid-duplicate-row"},
    {1, "Delete Rows", "grid-delete-rows"},
    {1, "Revert Changes", "grid-revert-changes"},
    {1, "Submit Changes…", "grid-submit-changes"},
    {1, "-", NULL},
    {1, "Compare Plan with Baseline", "db-plan-compare"},
    {1, "Keep Plan as Baseline", "db-plan-keep-baseline"},
    {1, "-", NULL},
    {1, "Output", "db-output"},

    {0, "Containers", NULL},
    {1, "Show Containers", "containers-show"},
    {1, "Show Podman", "podman-show"},
    {1, "Choose Projects…", "containers-choose-projects"},
    {1, "Refresh", "containers-refresh"},
    {1, "-", NULL},
    {1, "Fit", "containers-fit"},
    {1, "Zoom In", "containers-zoom-in"},
    {1, "Zoom Out", "containers-zoom-out"},
    {1, "Lock Layout", "containers-lock"},
    {1, "Reset Layout", "containers-reset-layout"},
    {1, "-", NULL},
    {1, "Start", "container-start"},
    {1, "Stop", "container-stop"},
    {1, "Restart", "container-restart"},
    {1, "Recreate", "container-recreate"},
    {1, "Rebuild", "container-rebuild"},
    {1, "Remove…", "container-remove"},
    {1, "-", NULL},
    {1, "Show Logs", "container-logs"},
    {1, "Open Shell", "container-shell"},
    {1, "Open Port in Browser", "container-open-port"},
    {1, "Open Compose File", "container-open-compose-file"},
    {1, "Copy Name", "container-copy-name"},
    {1, "Copy ID", "container-copy-id"},
    {1, "Detail", NULL},
    {2, "Info", "container-info"},
    {2, "Stats", "container-stats"},
    {2, "Env", "container-env"},
    {2, "Config", "container-config"},
    {1, "-", NULL},
    {1, "Compose Up", "compose-up"},
    {1, "Compose Restart", "compose-restart"},
    {1, "Compose Pull", "compose-pull"},
    {1, "Compose Down…", "compose-down"},

    {0, "Kubernetes", NULL},
    {1, "Show Kubernetes", "kube-show"},
    {1, "Choose Context…", "kube-choose-context"},
    {1, "Refresh", "kube-refresh"},
    {1, "-", NULL},
    {1, "Fit", "kube-fit"},
    {1, "Zoom In", "kube-zoom-in"},
    {1, "Zoom Out", "kube-zoom-out"},
    {1, "-", NULL},
    {1, "Show Detail", "kube-open"},
    {1, "Show Logs", "kube-logs"},
    {1, "Describe", "kube-describe"},
    {1, "Show YAML", "kube-yaml"},
    {1, "Copy Name", "kube-copy-name"},
    {1, "Detail", NULL},
    {2, "Info", "kube-info"},
    {2, "Pods", "kube-pods"},
    {2, "Events", "kube-events"},

    {0, "Window", NULL},
    {1, "Minimize", "minimize-window"},
    {1, "Zoom", "native:zoom"},
    {1, "-", NULL},
    {1, "Cycle Windows", "cycle-windows"},
    {1, "Move Tab to New Window", "move-tab-to-new-window"},
    {1, "Close Window", "close-window"},
    {1, "-", NULL},
    {1, "Bring All to Front", "bring-all-to-front"},
    {1, "-", NULL},
    {1, "@windows", NULL},

    {0, "Help", NULL},
    {1, "Show All Commands…", "command-palette"},
    {1, "Accessibility Help", "accessibility-help"},
    {1, "Accessibility", NULL},
    {2, "Focus Next Region", "focus-next-region"},
    {2, "Focus Previous Region", "focus-previous-region"},
    {2, "Focus Next Control", "focus-next-control"},
    {2, "Focus Previous Control", "focus-previous-control"},
    {2, "Tab Moves Focus", "toggle-tab-moves-focus"},
    {2, "-", NULL},
    {2, "Context Menu", "context-menu"},
    {2, "Read as Text", "read-as-text"},
    {2, "Where Is the Focus", "accessibility-where"},
    {1, "Trust This Folder…", "trust-folder"},
    {1, "Restart Language Servers", "restart-language-servers"},
};

// Context menus: a label and an action per row.
typedef struct RowDef {
    const char *label, *action;
} RowDef;

static const RowDef k_editor_menu[] = {
    {"Read as Text", "read-as-text"},
    {"Open File at This Line", "open-excerpt"},
    {"Go to Definition", "go-to-definition"},
    {"Go to Type Definition", "go-to-type-definition"},
    {"Go to Implementation", "go-to-implementation"},
    {"Find All References", "find-references"},
    {"Show Callers", "show-incoming-calls"},
    {"Show Supertypes", "show-supertypes"},
    {"-", NULL},
    {"Pick Color…", "pick-color"},
    {"Rename Symbol…", "rename"},
    {"Format Document", "format-document"},
    {"Format Selection", "format-selection"},
    {"Code Actions…", "code-actions"},
    {"Code Lens…", "code-lens"},
    {"Extract Method…", "extract-method"},
    {"Change Signature…", "change-signature"},
    {"Move…", "move-definition"},
    {"Surround With…", "surround-with-template"},
    {"Inline Assist…", "inline-assist"},
    {"-", NULL},
    {"Show Change", "git-show-change"},
    {"Stage Change", "git-stage-hunk"},
    {"Stage Selected Lines", "git-stage-lines"},
    {"Unstage Selected Lines", "git-unstage-lines"},
    {"Revert Change", "git-revert-hunk"},
    {"-", NULL},
    {"Toggle Breakpoint", "debug-toggle-breakpoint"},
    {"Edit Breakpoint…", "debug-edit-breakpoint"},
    {"Add Logpoint…", "debug-add-logpoint"},
    {"Run to Cursor", "debug-run-to-cursor"},
    {"Toggle Bookmark", "bookmark-toggle"},
    {"Run This Line's Test or Program", "run-at-cursor"},
    {"Run This Line's Test with Coverage", "run-at-cursor-with-coverage"},
    {"Debug This Line's Test or Program", "debug-at-cursor"},
    {"-", NULL},
    {"Add to Agent Thread", "agent-add-selection"},
    {"-", NULL},
    {"Toggle Comment", "toggle-comment"},
    {"Select All Occurrences", "select-all-occurrences"},
    {"UPPERCASE", "convert-to-uppercase"},
    {"lowercase", "convert-to-lowercase"},
    {"-", NULL},
    {"Cut", "cut"},
    {"Copy", "copy"},
    {"Paste", "paste"},
    {"-", NULL},
    {"Preview", "markdown-preview"},
    {"Copy Path", "copy-path"},
    {REVEAL, "reveal-in-file-manager"},
    {"Open in Terminal", "open-in-terminal"},
    {"Reveal in File Tree", "reveal-in-file-tree"},
};

// Above the editor's own rows when the click is on a misspelled word.
// On a ▶ of the gutter: what it runs, and how.
static const RowDef k_run_menu[] = {
    {"Run", "run-at-cursor"},
    {"Run with Coverage", "run-at-cursor-with-coverage"},
    {"Debug", "debug-at-cursor"},
};

static const RowDef k_spell_menu[] = {
    {"Spelling Suggestions…", "spell-suggest"},
    {"Add to Dictionary", "spell-add-word"},
    {"Add to Project Dictionary", "spell-add-word-to-project"},
    {"-", NULL},
};

// Above the editor's own rows in the git log.
static const RowDef k_log_menu[] = {
    {"Show Commit", "git-log-show-commit"},
    {"Cherry-Pick Commit", "git-log-cherry-pick"},
    {"Copy Commit Hash", "git-log-copy-hash"},
    {"Compare Selected Commits", "git-log-compare"},
    {"Search Log…", "git-log-search"},
    {"Rebase Interactively from Here", "git-rebase-interactive"},
    {"-", NULL},
};

// Above the editor's own rows in the log of a check.
static const RowDef k_check_log_menu[] = {
    {"Open File of Log Line", "hosting-open-log-line"},
    {"Run Check Again…", "hosting-rerun-check"},
    {"Checks…", "hosting-checks"},
    {"-", NULL},
};

// Above the editor's own rows in the list of an interactive rebase.
static const RowDef k_rebase_menu[] = {
    {"Pick", "rebase-pick"},
    {"Reword", "rebase-reword"},
    {"Edit", "rebase-edit"},
    {"Squash into Previous", "rebase-squash"},
    {"Fixup into Previous", "rebase-fixup"},
    {"Drop", "rebase-drop"},
    {"-", NULL},
    {"Move Up", "rebase-move-up"},
    {"Move Down", "rebase-move-down"},
    {"-", NULL},
    {"Start Rebase", "rebase-start"},
    {"-", NULL},
};

// Above the editor's own rows when the click is in a merge conflict.
static const RowDef k_conflict_menu[] = {
    {"Use Ours", "conflict-use-ours"},
    {"Use Theirs", "conflict-use-theirs"},
    {"Use Both", "conflict-use-both"},
    {"Use Base", "conflict-use-base"},
    {"Resolve Conflict with Agent", "conflict-resolve-with-agent"},
    {"-", NULL},
};

// A comparison of two files: moving between changes, how it is shown, the new side's file.
static const RowDef k_compare_menu[] = {
    {"Next Change", "compare-next-change"},
    {"Previous Change", "compare-previous-change"},
    {"-", NULL},
    {"Split or Unified", "compare-toggle-layout"},
    {"Ignore Whitespace", "compare-toggle-whitespace"},
    {"Swap Sides", "compare-swap"},
    {"Show All Lines", "compare-show-all"},
    {"-", NULL},
    {"Copy", "copy"},
    {"Copy as Patch", "compare-copy-patch"},
    {"Open File", "compare-open-file"},
};

// The review of a change: about the file under the pointer, then the view.
static const RowDef k_review_menu[] = {
    {"Comment on These Lines", "review-comment"},
    {"Explain with Agent", "review-explain"},
    {"Ask Agent About This", "review-ask"},
    {"Review with Agent", "review-agent-review-selection"},
    {"Next Comment", "review-next-comment"},
    {"Reply to Comment", "review-comment-reply"},
    {"Resolve or Reopen Comment", "review-comment-resolve"},
    {"Delete Comment", "review-comment-delete"},
    {"Accept Proposal", "review-accept-proposal"},
    {"Discuss Proposal", "review-discuss-proposal"},
    {"Dismiss Proposal", "review-dismiss-proposal"},
    {"Show What Is Folded Here", "review-show-hidden"},
    {"Mark Step Reviewed", "review-toggle-step-reviewed"},
    {"Mark Change Reviewed", "review-toggle-change-reviewed"},
    {"Mark File Reviewed", "review-toggle-reviewed"},
    {"Fold File", "review-toggle-file"},
    {"-", NULL},
    {"Open File", "review-open-file"},
    {"Copy Path", "review-copy-path"},
    {"File History", "review-file-history"},
    {"Preview File", "review-preview-file"},
    {"Stage File", "review-stage-file"},
    {"Revert File…", "review-revert-file"},
    {"-", NULL},
    {"Review Another Branch…", "review-choose-branch"},
    {"Compare with Another Branch…", "review-choose-base"},
    {"Unreviewed Changes", "review-filter-unreviewed"},
    {"Reviewed Changes", "review-filter-reviewed"},
    {"All Changes", "review-filter-all"},
    {"Show or Hide Unchanged Lines", "review-toggle-unchanged"},
    {"Commits", "review-section-commits"},
    {"Discussion", "review-section-discussion"},
    {"Unified Layout", "review-layout-unified"},
    {"Split Layout", "review-layout-split"},
    {"Collapse All Files", "review-collapse-all"},
    {"Expand All Files", "review-expand-all"},
    {"Next Unreviewed File", "review-next-unreviewed"},
    {"-", NULL},
    {"Copy", "copy"},
    {"Export Comments", "review-export-comments"},
    {"Send Comments to Agent", "review-send-comments"},
    {"Refresh", "review-refresh"},
};

// First in the menu of a SQL file.
static const RowDef k_sql_menu[] = {
    {"Run Statement", "db-run"},
    {"Explain Plan", "db-explain"},
    {"Explain Analyze", "db-explain-analyze"},
    {"Stop", "db-stop"},
    {"Choose Data Source…", "db-choose-source"},
    {"Choose Schema…", "db-choose-schema"},
    {"History…", "db-history"},
    {"-", NULL},
};

// First in the menu of a Python file.
static const RowDef k_python_menu[] = {
    {"Run Cell", "python-run-cell"},
    {"Run Cell and Advance", "python-run-cell-and-advance"},
    {"Run All Cells", "python-run-all-cells"},
    {"Restart Python Console", "python-restart-console"},
    {"-", NULL},
};

// First in the menu of a request file (.http, .rest).
static const RowDef k_http_menu[] = {
    {"Send Request", "http-send-request"},
    {"Stop Request", "http-cancel-request"},
    {"Environment…", "http-choose-environment"},
    {"-", NULL},
};

// A table or a query result.
static const RowDef k_grid_menu[] = {
    {"Copy", "grid-copy"},
    {"Copy as CSV", "grid-copy-csv"},
    {"Copy as JSON", "grid-copy-json"},
    {"Copy as INSERT", "grid-copy-insert"},
    {"Select All", "grid-select-all"},
    {"Export Data…", "grid-export"},
    {"Import Data…", "grid-import"},
    {"-", NULL},
    {"View Value", "grid-view-value"},
    {"Edit Cell", "grid-edit-cell"},
    {"Set NULL", "grid-set-null"},
    {"Add Row", "grid-add-row"},
    {"Duplicate Row", "grid-duplicate-row"},
    {"Delete Rows", "grid-delete-rows"},
    {"Revert Changes", "grid-revert-changes"},
    {"Submit Changes…", "grid-submit-changes"},
    {"-", NULL},
    {"Refresh", "grid-refresh"},
    {"Count Rows", "grid-count-rows"},
    {"Fetch All Rows", "grid-fetch-all"},
    {"Filter (WHERE)", "grid-filter"},
    {"Order By", "grid-order-by"},
    {"Stop", "db-stop"},
    {"-", NULL},
    {"Pin Result", "pin-tab"},
};

// A spreadsheet's table, read-only: what is copied and exported, its sheets, its file.
static const RowDef k_sheet_menu[] = {
    {"Copy", "grid-copy"},
    {"Copy as CSV", "grid-copy-csv"},
    {"Copy as JSON", "grid-copy-json"},
    {"Select All", "grid-select-all"},
    {"View Value", "grid-view-value"},
    {"Export Data…", "grid-export"},
    {"-", NULL},
    {"Next Sheet", "sheet-next"},
    {"Previous Sheet", "sheet-previous"},
    {"Refresh", "grid-refresh"},
    {"-", NULL},
    {"Copy Path", "copy-path"},
    {REVEAL, "reveal-in-file-manager"},
    {"Reveal in File Tree", "reveal-in-file-tree"},
};

// A CSV file's table: the same, and the way back to its text.
static const RowDef k_csv_menu[] = {
    {"Edit CSV", "markdown-preview"},
    {"-", NULL},
    {"Copy", "grid-copy"},
    {"Copy as CSV", "grid-copy-csv"},
    {"Copy as JSON", "grid-copy-json"},
    {"Select All", "grid-select-all"},
    {"View Value", "grid-view-value"},
    {"Export Data…", "grid-export"},
    {"-", NULL},
    {"Copy Path", "copy-path"},
    {REVEAL, "reveal-in-file-manager"},
    {"Reveal in File Tree", "reveal-in-file-tree"},
};

// The menu of the list of a Python environment's packages.
static const RowDef k_packages_menu[] = {
    {"Upgrade", "python-upgrade-package"},
    {"Uninstall…", "python-uninstall-package"},
    {"Install Package…", "python-install-package"},
    {"-", NULL},
    {"Copy", "grid-copy"},
    {"Copy as CSV", "grid-copy-csv"},
    {"Select All", "grid-select-all"},
    {"-", NULL},
    {"Refresh", "grid-refresh"},
};

// The menu of a query plan, which is a grid without cells.
static const RowDef k_plan_menu[] = {
    {"Copy Plan", "grid-copy"},
    {"Open as Text", "grid-view-value"},
    {"-", NULL},
    {"Compare with Baseline", "db-plan-compare"},
    {"Keep as Baseline", "db-plan-keep-baseline"},
    {"Stop", "db-stop"},
    {"-", NULL},
    {"Pin Plan", "pin-tab"},
};

// clang-format off
static const RowDef k_terminal_menu[] = {
    {"Copy", "terminal-copy"},
    {"Paste", "terminal-paste"},
    {"Find", "find"},
    {"Clear", "terminal-clear"},
    {"Inline Assist…", "inline-assist"},
    {"-", NULL},
    {"New Terminal", "new-terminal"},
    {"Rename…", "terminal-rename"},
    {"Close", "close-tab"},
};
// clang-format on

static const RowDef k_preview_menu[] = {
    {"Edit Markdown", "markdown-preview"},
    {"-", NULL},
    {"Copy", "copy"},
    {"Select All", "select-all"},
    {"-", NULL},
    {"Copy Path", "copy-path"},
    {REVEAL, "reveal-in-file-manager"},
    {"Open in Terminal", "open-in-terminal"},
    {"Reveal in File Tree", "reveal-in-file-tree"},
};

// A receipt's text as it prints: the same, with the way back to the records.
static const RowDef k_receipt_menu[] = {
    {"Edit Text", "markdown-preview"},
    {"-", NULL},
    {"Copy", "copy"},
    {"Select All", "select-all"},
    {"-", NULL},
    {"Copy Path", "copy-path"},
    {REVEAL, "reveal-in-file-manager"},
    {"Open in Terminal", "open-in-terminal"},
    {"Reveal in File Tree", "reveal-in-file-tree"},
};

// An SVG's picture: the image's commands, and the way back to its text.
static const RowDef k_svg_menu[] = {
    {"Edit SVG", "markdown-preview"},
    {"-", NULL},
    {"Zoom In", "image-zoom-in"},
    {"Zoom Out", "image-zoom-out"},
    {"Actual Size", "image-actual-size"},
    {"Fit to View", "image-fit"},
    {"-", NULL},
    {"Copy Path", "copy-path"},
    {REVEAL, "reveal-in-file-manager"},
    {"Open in Terminal", "open-in-terminal"},
    {"Reveal in File Tree", "reveal-in-file-tree"},
};

// A circuit board's picture: the way back to its text, the image's commands and its own.
static const RowDef k_pcb_menu[] = {
    {"Edit Text", "markdown-preview"},
    {"-", NULL},
    {"Zoom In", "image-zoom-in"},
    {"Zoom Out", "image-zoom-out"},
    {"Actual Size", "image-actual-size"},
    {"Fit to View", "image-fit"},
    {"-", NULL},
    {"Other Side", "pcb-flip"},
    {"Whole Board", "pcb-whole-board"},
    {"-", NULL},
    {"Copper", "pcb-toggle-copper"},
    {"Inner Layers", "pcb-toggle-inner-layers"},
    {"Solder Mask", "pcb-toggle-mask"},
    {"Silkscreen", "pcb-toggle-silkscreen"},
    {"Paste", "pcb-toggle-paste"},
    {"Outline", "pcb-toggle-outline"},
    {"Holes", "pcb-toggle-holes"},
    {"Drawings", "pcb-toggle-drawings"},
    {"-", NULL},
    {"Copy Path", "copy-path"},
    {REVEAL, "reveal-in-file-manager"},
    {"Reveal in File Tree", "reveal-in-file-tree"},
};

// A model's views and the image's commands, for an STL file in its binary form: there is no
// text to go back to.
#define MESH_ROWS                                                                                  \
    {"Zoom In", "image-zoom-in"}, {"Zoom Out", "image-zoom-out"}, {"Fit to View", "image-fit"},    \
        {"-", NULL}, {"Reset View", "mesh-reset-view"}, {"Front", "mesh-view-front"},              \
        {"Back", "mesh-view-back"}, {"Left", "mesh-view-left"}, {"Right", "mesh-view-right"},      \
        {"Top", "mesh-view-top"}, {"Bottom", "mesh-view-bottom"}, {"-", NULL},                     \
        {"Copy Path", "copy-path"}, {REVEAL, "reveal-in-file-manager"},                            \
        {"Reveal in File Tree", "reveal-in-file-tree"}

static const RowDef k_mesh_menu[] = {MESH_ROWS};

// The same for one in its text form, with the way back to the text.
static const RowDef k_mesh_text_menu[] = {
    {"Edit Text", "markdown-preview"}, {"-", NULL}, MESH_ROWS};

static const RowDef k_image_menu[] = {
    {"Zoom In", "image-zoom-in"},
    {"Zoom Out", "image-zoom-out"},
    {"Actual Size", "image-actual-size"},
    {"Fit to View", "image-fit"},
    {"-", NULL},
    {"Copy Path", "copy-path"},
    {REVEAL, "reveal-in-file-manager"},
    {"Open in Terminal", "open-in-terminal"},
    {"Reveal in File Tree", "reveal-in-file-tree"},
};

static const RowDef k_tab_menu[] = {
    {"Close", "close-tab"},
    {"Close Others", "close-other-tabs"},
    {"Close to the Right", "close-tabs-to-the-right"},
    {"Close All", "close-all-tabs"},
    {"-", NULL},
    {"Copy Path", "copy-path"},
    {"Copy Relative Path", "copy-relative-path"},
    {"-", NULL},
    {REVEAL, "reveal-in-file-manager"},
    {"Open in Terminal", "open-in-terminal"},
    {"Reveal in File Tree", "reveal-in-file-tree"},
    {"Show Local History…", "local-history"},
    {"Open in Hex Editor", "open-in-hex-editor"},
    {"-", NULL},
    {"Compare with Saved", "compare-with-saved"},
    {"Compare with Clipboard", "compare-with-clipboard"},
    {"Compare with…", "compare-with-file"},
    {"Select for Compare", "compare-select"},
    {"Compare with Selected", "compare-with-selected"},
    {"-", NULL},
    {"Pin or Unpin Tab", "pin-tab"},
    {"Move Tab Left", "move-tab-left"},
    {"Move Tab Right", "move-tab-right"},
    {"Move Tab to Next Pane", "move-tab-to-next-pane"},
    {"Move Tab to New Window", "move-tab-to-new-window"},
    {"-", NULL},
    {"Split Right", "split-right"},
    {"Split Down", "split-down"},
    {"Zoom Pane", "toggle-zoom"},
    {"-", NULL},
    {"Record Tab", "record-tab"},
};

// The menu of a notebook's cell.
static const RowDef k_notebook_menu[] = {
    {"Run Cell", "notebook-run-cell"},
    {"Run Cell and Advance", "notebook-run-cell-and-advance"},
    {"Run All Cells", "notebook-run-all-cells"},
    {"Interrupt Kernel", "notebook-interrupt-kernel"},
    {"Restart Kernel", "notebook-restart-kernel"},
    {"View as Table…", "notebook-view-as-table"},
    {"-", NULL},
    {"Add Cell Above", "notebook-add-cell-above"},
    {"Add Cell Below", "notebook-add-cell-below"},
    {"Delete Cell", "notebook-delete-cell"},
    {"Move Cell Up", "notebook-move-cell-up"},
    {"Move Cell Down", "notebook-move-cell-down"},
    {"-", NULL},
    {"Change Cell to Code", "notebook-cell-to-code"},
    {"Change Cell to Markdown", "notebook-cell-to-markdown"},
    {"-", NULL},
    {"Clear Outputs", "notebook-clear-outputs"},
    {"Clear All Outputs", "notebook-clear-all-outputs"},
    {"-", NULL},
    {"Copy", "copy"},
    {"Paste", "paste"},
    {"-", NULL},
    {"Show Notebook as JSON", "notebook-toggle-raw"},
};

static const RowDef k_settings_menu[] = {
    {"Search Settings", "settings-focus-search"},
    {"Reset to Default", "settings-reset-key"},
    {"Edit in settings.json", "settings-edit-in-json"},
    {"Settings of a Language…", "settings-choose-language"},
};

static const RowDef k_stats_menu[] = {
    {"Refresh", "statistics-refresh"},
    {"Include Ignored Files", "statistics-toggle-ignored"},
    {"Up One Folder", "statistics-up"},
};

static const RowDef k_browser_menu[] = {
    {"Take Over / Hand Back", "agent-browser-take-over"},
    {"Screenshot", "agent-browser-screenshot"},
    {"Record / Stop", "agent-browser-record"},
    {"Close Browser", "agent-browser-close"},
    {"Site Rules…", "agent-web-rules"},
};

static const RowDef k_hex_menu[] = {
    {"Undo", "undo"},
    {"Redo", "redo"},
    {"-", NULL},
    {"Go to Offset…", "hex-go-to-offset"},
    {"Switch Column", "hex-switch-column"},
    {"-", NULL},
    {"Save", "save"},
};

static const RowDef k_tree_menu[] = {
    {"New File…", "tree-new-file"},
    {"New Folder…", "tree-new-folder"},
    {"-", NULL},
    {"Find in Folder…", "find-in-folder"},
    {"Folder Statistics", "folder-statistics"},
    {REVEAL, "reveal-in-file-manager"},
    {"Open in Terminal", "open-in-terminal"},
    {"Add to Agent Thread", "agent-add-tree-file"},
    {"Open in Hex Editor", "open-in-hex-editor"},
    {"-", NULL},
    {"Copy Path", "copy-path"},
    {"Copy Relative Path", "copy-relative-path"},
    {"-", NULL},
    {"Restore File", "git-restore-file"},
    {"Add to .gitignore", "git-ignore-file"},
    {"View History", "git-file-history"},
    {"Show Local History…", "local-history"},
    {"Restore Deleted File…", "local-history-restore-deleted"},
    {"-", NULL},
    {"Select for Compare", "compare-select"},
    {"Compare with Selected", "compare-with-selected"},
    {"Compare Selected Files", "compare-selected-files"},
    {"-", NULL},
    {"Add Folder to Project…", "add-folder-to-project"},
    {"Remove Folder from Project", "remove-folder-from-project"},
    {"-", NULL},
    {"Show or Hide File Sizes", "toggle-file-sizes"},
    {"-", NULL},
    {"Cut", "tree-cut"},
    {"Copy", "tree-copy"},
    {"Paste", "tree-paste"},
    {"Duplicate", "tree-duplicate"},
    {"-", NULL},
    {"Rename…", "tree-rename"},
    {"Move to Trash", "tree-trash"},
};

// --- what can be done right now -------------------------------------------------

static bool one_of(const char *name, const char *const *list, usize n) {
    for (usize i = 0; i < n; i++)
        if (!strcmp(name, list[i])) return true;
    return false;
}

bool menus_enabled(App *app, const char *action) {
    static const struct {
        const char *action, *capability;
    } lsp[] = {{"go-to-definition", "definitionProvider"},
               {"go-to-type-definition", "typeDefinitionProvider"},
               {"go-to-implementation", "implementationProvider"},
               {"find-references", "referencesProvider"},
               {"rename", "renameProvider"},
               {"format-document", "documentFormattingProvider"},
               {"code-actions", "codeActionProvider"},
               {"hover", "hoverProvider"},
               {"signature-help", "signatureHelpProvider"},
               {"complete", "completionProvider"},
               {"language-server-symbols", "documentSymbolProvider"},
               {"show-incoming-calls", "callHierarchyProvider"},
               {"show-outgoing-calls", "callHierarchyProvider"},
               {"show-supertypes", "typeHierarchyProvider"},
               {"show-subtypes", "typeHierarchyProvider"},
               {"format-selection", "documentRangeFormattingProvider"},
               {"code-lens", "codeLensProvider"},
               {"open-link", "documentLinkProvider"}};
    static const char *const needs_tab[] = {"save",
                                            "save-as",
                                            "close-tab",
                                            "close-all-tabs",
                                            "find",
                                            "replace",
                                            "find-next",
                                            "find-previous",
                                            "split-right",
                                            "split-down",
                                            "toggle-wrap",
                                            "toggle-fold",
                                            "go-to-line",
                                            "go-to-symbol",
                                            "jump-to-bracket",
                                            "toggle-comment",
                                            "toggle-block-comment",
                                            "move-line-up",
                                            "move-line-down",
                                            "duplicate-line-up",
                                            "duplicate-line-down",
                                            "delete-line",
                                            "join-lines",
                                            "insert-line-above",
                                            "insert-line-below",
                                            "add-cursor-above",
                                            "add-cursor-below",
                                            "select-next-occurrence",
                                            "select-all-occurrences",
                                            "select-column-up",
                                            "select-column-down",
                                            "select-column-left",
                                            "select-column-right",
                                            "convert-to-uppercase",
                                            "convert-to-lowercase",
                                            "convert-to-title-case",
                                            "convert-to-snake-case",
                                            "convert-to-camel-case",
                                            "convert-to-kebab-case",
                                            "sort-lines",
                                            "sort-lines-case-insensitive",
                                            "reverse-lines",
                                            "unique-lines",
                                            "trim-trailing-whitespace",
                                            "select-larger-syntax-node",
                                            "select-smaller-syntax-node",
                                            "next-problem",
                                            "previous-problem",
                                            "pin-tab",
                                            "move-tab-left",
                                            "move-tab-right",
                                            "move-tab-to-next-pane",
                                            "move-tab-to-new-window"};
    static const char *const any_tab[] = {"save",
                                          "save-as",
                                          "close-tab",
                                          "close-all-tabs",
                                          "split-right",
                                          "split-down",
                                          "pin-tab",
                                          "move-tab-left",
                                          "move-tab-right",
                                          "move-tab-to-next-pane",
                                          "move-tab-to-new-window"};
    static const char *const needs_editor[] = {"cut", "copy", "paste", "select-all"};
    static const char *const needs_file[] = {"copy-path", "copy-relative-path",
                                             "reveal-in-file-manager"};
    Tab *tab = app_active_tab(app);
    Pane *pane = app->win->active_pane;
    Editor *ed = app_focused_editor(app);
    if (app->win->picker.open)
        ed = app->win->picker.query; // menus are not reachable below a question
    // The later phases answer for their own actions.
    static const char *const console_actions[] = {
        "db-run",           "db-stop",          "db-history",        "db-explain",
        "db-choose-source", "db-choose-schema", "db-explain-analyze"};
    if (one_of(action, console_actions, ARRAY_LEN(console_actions)))
        return console_enabled(app, action);
    if (!strncmp(action, "grid-", 5) || !strncmp(action, "db-plan-", 8))
        return grid_enabled(app, action);
    if (!strncmp(action, "sheet-", 6)) return sheet_view_enabled(app, action);
    if (!strncmp(action, "container", 9) || !strncmp(action, "compose-", 8))
        return containers_enabled(app, action);
    if (!strncmp(action, "kube-", 5)) return kube_enabled(app, action);
    if (!strncmp(action, "review-agent", 12) || !strcmp(action, "review-explain") ||
        !strcmp(action, "review-ask") || str_ends_with(str_from_cstr(action), S("-proposal")))
        return review_agent_enabled(app, action);
    if (!strncmp(action, "review-", 7)) return review_enabled(app, action);
    if (!strncmp(action, "compare-", 8)) return compare_enabled(app, action);
    if (!strncmp(action, "python-", 7)) return python_enabled(app, action);
    if (!strncmp(action, "bookmark-", 9)) return bookmarks_enabled(app, action);
    if (!strncmp(action, "hex-", 4) || !strcmp(action, "open-in-hex-editor") ||
        (hex_view_is(tab) &&
         (!strcmp(action, "undo") || !strcmp(action, "redo") || !strcmp(action, "go-to-line"))))
        return hex_view_enabled(app, action);
    if (!strncmp(action, "coverage-", 9)) return coverage_enabled(app, action);
    if (!strncmp(action, "test-", 5) || !strcmp(action, "run-at-cursor") ||
        !strcmp(action, "run-at-cursor-with-coverage") || !strcmp(action, "debug-at-cursor"))
        return tests_enabled(app, action);
    if (!strncmp(action, "db-", 3) || !strcmp(action, "database-panel"))
        return database_enabled(app, action);
    if (!strncmp(action, "debug-", 6) || !strcmp(action, "debugger-panel"))
        return debug_enabled(app, action);
    if (!strncmp(action, "collab-", 7) || !strcmp(action, "open-remote-project"))
        return collab_enabled(app, action);
    if (!strncmp(action, "http-", 5)) return http_client_enabled(app, action);
    if (!strcmp(action, "prediction-dismiss") || !strncmp(action, "prediction-accept", 17))
        return predict_visible(app);
    if (!strncmp(action, "voice-", 6)) return voice_action_enabled(app, action);
    if (!strncmp(action, "record-", 7)) return record_enabled(app, action);
    if (!strncmp(action, "macro-", 6)) return macro_enabled(app, action);
    if (!strncmp(action, "agent-", 6) || strstr(action, "inline-completion"))
        return agent_enabled(app, action);
    if (!strncmp(action, "ext:", 4) || strstr(action, "extension")) return ext_enabled(app, action);
    // The links of a hover or of completion documentation are opened from Go > Open Link too.
    if (!strcmp(action, "open-link") && app->assist.links.len) return true;
    if (refactor_enabled(app, action)) return true;
    for (usize i = 0; i < ARRAY_LEN(lsp); i++)
        if (!strcmp(action, lsp[i].action))
            return tab && lsp_doc_can(tab->od->lsp, lsp[i].capability);
    if (!strncmp(action, "markdown-preview", 16)) return preview_available(app);
    if (!strncmp(action, "pcb-", 4)) return pcb_enabled(app);
    if (!strncmp(action, "mesh-", 5)) return mesh_enabled(app);
    // A terminal's output can be searched, and so can the agent's conversation: from its
    // panel, or while the find bar is on it.
    static const char *const searching[] = {"find", "find-next", "find-previous"};
    bool in_agent = app->win->find.open ? app->win->find.agent : app->win->focus == FOCUS_AGENT;
    if (((tab && tab->kind == TAB_TERMINAL) || in_agent) &&
        one_of(action, searching, ARRAY_LEN(searching)))
        return true;
    if (one_of(action, needs_tab, ARRAY_LEN(needs_tab)))
        return tab && (tab->kind == TAB_TEXT || one_of(action, any_tab, ARRAY_LEN(any_tab)));
    // A Markdown preview has text to select and copy, and nothing to edit.
    if (tab && tab->kind == TAB_MARKDOWN && app->win->focus == FOCUS_EDITOR &&
        !app->win->picker.open) {
        if (!strcmp(action, "copy")) return markdown_has_selection(tab);
        if (!strcmp(action, "select-all")) return true;
    }
    if (one_of(action, needs_editor, ARRAY_LEN(needs_editor))) return ed != NULL;
    if (!strcmp(action, "undo")) return ed && buf_can_undo(editor_buffer(ed));
    if (!strcmp(action, "redo")) return ed && buf_can_redo(editor_buffer(ed));
    if (!strcmp(action, "close-other-tabs") || !strcmp(action, "next-tab") ||
        !strcmp(action, "previous-tab"))
        return pane && pane->tabs.len > 1;
    if (!strcmp(action, "close-tabs-to-the-right"))
        return pane && pane->active + 1 < pane->tabs.len;
    if (!strcmp(action, "focus-next-pane"))
        return app->win->root_pane && app->win->root_pane->split;
    if (!strcmp(action, "go-back")) return app->assist.back.len > 0;
    if (!strcmp(action, "go-forward")) return app->assist.forward.len > 0;
    if (!strcmp(action, "problems") || !strcmp(action, "restart-language-servers"))
        return app->lsp != NULL;
    if (!strcmp(action, "git-stage-hunk") || !strcmp(action, "git-unstage-hunk") ||
        !strcmp(action, "git-revert-hunk") || !strcmp(action, "git-show-change"))
        return git_hunk_here(app);
    if (!strcmp(action, "git-stage-lines") || !strcmp(action, "git-unstage-lines"))
        return git_hunk_here(app);
    if (!strncmp(action, "spell-", 6) || !strcmp(action, "toggle-spell-check"))
        return spell_enabled(app, action);
    if (!strcmp(action, "conflict-merge-editor") || !strcmp(action, "merge-reset-result"))
        return merge_enabled(app, action);
    if (!strncmp(action, "hosting-", 8)) return hosting_enabled(app, action);
    if (!strncmp(action, "rebase-", 7)) {
        Tab *t = app_text_tab(app);
        return t && git_is_rebase(app, t->od);
    }
    if (!strncmp(action, "git-", 4))
        return !strcmp(action, "git-panel") ? !app->no_project : git_enabled(app, action);
    if (!strncmp(action, "conflict-", 9)) return conflict_enabled(app, action);
    if (!strncmp(action, "notebook-", 9)) return notebook_enabled(app, action);
    if (!strncmp(action, "settings-", 9) || !strcmp(action, "open-settings-editor"))
        return settings_view_enabled(app, action);
    if (!strncmp(action, "statistics-", 11) || !strcmp(action, "project-statistics") ||
        !strcmp(action, "folder-statistics"))
        return stats_enabled(app, action);
    if (!strncmp(action, "agent-browser-", 14)) return agent_browser_enabled(app, action);
    if (!strncmp(action, "local-history", 13)) return localhist_enabled(app, action);
    if (!strcmp(action, "terminal-copy")) return tab && terminal_has_selection(tab);
    if (!strcmp(action, "open-excerpt")) return tab && tab->od->multi;
    if (!strcmp(action, "trust-folder"))
        return (app->lsp && lsp_wants_trust(app->lsp)) || app->git.refused[0];
    if (!strcmp(action, "reveal-in-file-tree")) return tab && tab->od->path && app->project != NULL;
    if (!strcmp(action, "tree-new-file") || !strcmp(action, "tree-new-folder") ||
        !strcmp(action, "find-in-project") || !strcmp(action, "replace-in-project") ||
        !strcmp(action, "find-in-folder") || !strcmp(action, "toggle-sidebar") ||
        !strcmp(action, "focus-file-tree") || !strcmp(action, "add-folder-to-project"))
        return !app->no_project;
    if (!strcmp(action, "remove-folder-from-project")) return app_folder_selected(app);
    bool file = one_of(action, needs_file, ARRAY_LEN(needs_file));
    // Renaming is of one entry at a time.
    if (!strcmp(action, "tree-rename") && app->win->focus == FOCUS_TREE && tree_marked_count(app))
        return false;
    if (file || !strcmp(action, "tree-rename") || !strcmp(action, "tree-trash")) {
        ArenaMark scratch = scratch_begin(NULL);
        Str abs;
        bool is_dir, is_root;
        bool ok = files_target(app, scratch.arena, &abs, &is_dir, &is_root);
        scratch_end(scratch);
        return ok && (file || (app->win->focus == FOCUS_TREE && !is_root));
    }
    return true;
}

// --- the menu bar ---------------------------------------------------------------

// The menu bar is the process's: its items are those of the window in front.
static bool enabled_cb(void *user, const char *action) {
    Wye *wye = user;
    // With no window open (macOS keeps Wye running) what opens one can still be chosen.
    if (!wye->front)
        return !strcmp(action, "new-window") || !strcmp(action, "open-folder") ||
               !strcmp(action, "open-file") || !strcmp(action, "open-recent") ||
               !strcmp(action, "quit") || !strncmp(action, "open-project:", 13);
    return menus_enabled(wye->front, action);
}

Str app_home_relative(Arena *arena, const char *path) {
    const char *home = getenv("HOME");
    usize n = home ? strlen(home) : 0;
    if (n > 1 && !strncmp(path, home, n) && path[n] == '/') return str_fmt(arena, "~%s", path + n);
    return str_from_cstr(path);
}

typedef Array(MenuItem) MenuItems;

// Where a command of an extension asked to be: "Extensions" (and the
// application menu itself) is the submenu under Wye > Extensions.
static const char *ext_menu_name(const ExtCommandInfo *c) {
    return !strcmp(c->menu, "Wye") ? "Extensions" : c->menu;
}

static bool is_bar_menu(const char *name) {
    for (usize i = 0; i < ARRAY_LEN(k_bar); i++)
        if (k_bar[i].level == 0 && !strcmp(k_bar[i].title, name)) return true;
    return false;
}

// Appends the commands extensions placed in `menu`, after a separator.
static void ext_menu_items(App *app, Arena *arena, const char *menu, u8 level, bool separator,
                           MenuItems *items) {
    ExtCommandInfo c;
    for (u32 i = 0; ext_command_at(app, i, &c); i++) {
        if (!c.menu[0] || strcmp(ext_menu_name(&c), menu) != 0) continue;
        if (separator) {
            MenuItem line = {.level = level, .separator = true, .title = "-"};
            array_push(items, line);
            separator = false;
        }
        MenuItem it = {.level = level,
                       .title = str_cstr(arena, str_from_cstr(c.title)),
                       .action = str_cstr(arena, str_from_cstr(c.action))};
        app_binding_keys(app, c.action, &it.mods, &it.key);
        array_push(items, it);
    }
}

// The menus extensions asked for that the bar does not have, each once.
static void ext_new_menus(App *app, Arena *arena, MenuItems *items) {
    ExtCommandInfo c, earlier;
    for (u32 i = 0; ext_command_at(app, i, &c); i++) {
        const char *menu = ext_menu_name(&c);
        if (!menu[0] || !strcmp(menu, "Extensions") || is_bar_menu(menu)) continue;
        bool seen = false;
        for (u32 k = 0; k < i && ext_command_at(app, k, &earlier); k++)
            seen |= !strcmp(ext_menu_name(&earlier), menu);
        if (seen) continue;
        MenuItem top = {.level = 0, .title = str_cstr(arena, str_from_cstr(menu))};
        array_push(items, top);
        ext_menu_items(app, arena, menu, 1, false, items);
    }
}

// The action of an extension's command, by its path in the menu bar.
static const char *ext_menu_action(App *app, const char *path) {
    ExtCommandInfo c;
    for (u32 i = 0; ext_command_at(app, i, &c); i++) {
        const char *menu = ext_menu_name(&c);
        char full[160];
        if (!menu[0]) continue;
        if (!strcmp(menu, "Extensions"))
            snprintf(full, sizeof full, "Wye > Extensions > %s", c.title);
        else
            snprintf(full, sizeof full, "%s > %s", menu, c.title);
        if (!strcmp(full, path)) return c.action;
    }
    return NULL;
}

void menus_build(App *app) {
    // System shortcuts, shown unless the keymap uses the keys for something.
    static const struct {
        const char *action;
        u32 mods, key;
    } native_keys[] = {{"native:hide", MOD_SUPER, 'h'},
                       {"native:hide-others", MOD_SUPER | MOD_ALT, 'h'},
                       {"native:fullscreen", MOD_SUPER | MOD_CTRL, 'f'}};
    Arena *arena = arena_new(0);
    MenuItems items = {0};
    const char *filling = NULL; // the menu of the bar that items are going to
    for (usize i = 0; i < ARRAY_LEN(k_bar); i++) {
        const MenuDef *d = &k_bar[i];
        if (d->level == 0) {
            // The end of a menu: what extensions add to it; their own menus
            // go before Window, as an application's do.
            if (filling) ext_menu_items(app, arena, filling, 1, true, &items);
            if (!strcmp(d->title, "Window")) ext_new_menus(app, arena, &items);
            filling = d->title;
        }
        if (!strcmp(d->title, "@recent")) {
            for (usize r = 0; r < app->recent.len; r++) {
                const char *path = app->recent.items[r];
                MenuItem it = {.level = d->level,
                               .title = str_cstr(arena, app_home_relative(arena, path)),
                               .action = str_cstr(arena, str_fmt(arena, "open-project:%s", path))};
                array_push(&items, it);
            }
            if (!app->recent.len) {
                MenuItem none = {.level = d->level, .title = "No Recent Folders"};
                array_push(&items, none);
            }
            continue;
        }
        // Every window of the process, by its title, the one in front marked.
        if (!strcmp(d->title, "@windows")) {
            App *other;
            AppWindow *w;
            for (u32 n = 1; (w = wye_window_at(app->wye, n, &other)) != NULL; n++) {
                Str name = app_window_name(other, w, arena);
                bool front = other == app && w == app->win;
                MenuItem it = {.level = d->level,
                               .title = str_cstr(arena, str_fmt(arena, "%s%.*s", front ? "✓ " : "",
                                                                STR_ARG(name))),
                               .action = str_cstr(arena, str_fmt(arena, "focus-window:%u", n))};
                array_push(&items, it);
            }
            continue;
        }
        // The commands extensions place in the menu: extensions.c lists them.
        if (!strcmp(d->title, "@extensions")) {
            ext_menu_items(app, arena, "Extensions", d->level, true, &items);
            continue;
        }
        MenuItem it = {.level = d->level,
                       .separator = !strcmp(d->title, "-"),
                       .title = d->title,
                       .action = d->action};
        if (d->action && !strncmp(d->action, "native:", 7)) {
            for (usize k = 0; k < ARRAY_LEN(native_keys); k++)
                if (!strcmp(d->action, native_keys[k].action) &&
                    !app_key_bound(app, native_keys[k].mods, native_keys[k].key))
                    it.mods = native_keys[k].mods, it.key = native_keys[k].key;
        } else if (d->action) {
            ASSERT(app_action_exists(d->action)); // a menu item that would do nothing
            app_binding_keys(app, d->action, &it.mods, &it.key);
        }
        array_push(&items, it);
    }
    if (filling) ext_menu_items(app, arena, filling, 1, true, &items);
    window_set_menus(app->win->window, items.items, (u32)items.len, enabled_cb, app->wye);
    app->wye->menus_for = app;
    app->wye->menus_stale = false;
    array_free(&items);
    arena_free(arena);
}

void menus_click(App *app, const char *path) {
    // Find it in the table first, so a script fails the same way everywhere.
    const char *action = NULL, *rest = path;
    u8 level = 0;
    for (usize i = 0; i < ARRAY_LEN(k_bar) && *rest; i++) {
        const MenuDef *d = &k_bar[i];
        usize n = strlen(d->title);
        if (d->level < level) break; // left the menu being searched
        if (d->level != level || strncmp(rest, d->title, n) != 0) continue;
        if (!rest[n]) {
            action = d->action;
            rest += n;
        } else if (!strncmp(rest + n, " > ", 3)) {
            rest += n + 3;
            level++;
        }
    }
    if (!action || *rest) {
        // Not an item of the table: one an extension added?
        const char *ext = ext_menu_action(app, path);
        if (ext) action = ext, rest = "";
    }
    if (!action || *rest || !strncmp(action, "native:", 7)) {
        fprintf(stderr, "script: no menu item \"%s\"\n", path);
        return;
    }
    int result = window_menu_click(app->win->window, path);
    if (result == 2 || (result == 0 && !menus_enabled(app, action)))
        fprintf(stderr, "script: menu item \"%s\" is disabled\n", path);
    else if (result == 0) {
        // No menu bar on this platform: the item is run as choosing it would.
        macro_note_action(app, action);
        app_run_action(app, action);
    }
}

// --- context menus --------------------------------------------------------------

// "alt-cmd-left" as the platform writes shortcuts.
static void press_label(const char *keys, char *out, usize cap) {
    static const char *const mac_mods[] = {"ctrl", "⌃", "alt", "⌥", "shift", "⇧", "cmd", "⌘"};
    static const char *const mac_names[] = {
        "enter", "↩", "tab",   "⇥", "backspace", "⌫", "delete", "⌦", "escape", "⎋",
        "left",  "←", "right", "→", "up",        "↑", "down",   "↓", "space",  "Space"};
    static const char *const other_mods[] = {"cmd", "Ctrl+", "ctrl",  "Ctrl+",
                                             "alt", "Alt+",  "shift", "Shift+"};
    static const char *const other_names[] = {"enter",     "Enter",     "tab",    "Tab",
                                              "backspace", "Backspace", "delete", "Del",
                                              "escape",    "Esc",       "space",  "Space"};
    const char *const *mods = OS_MACOS ? mac_mods : other_mods;
    const char *const *names = OS_MACOS ? mac_names : other_names;
    usize mod_count = OS_MACOS ? ARRAY_LEN(mac_mods) : ARRAY_LEN(other_mods);
    usize name_count = OS_MACOS ? ARRAY_LEN(mac_names) : ARRAY_LEN(other_names);
    // The last part is the key, and the key may be "-" itself.
    const char *key = keys;
    for (const char *dash; (dash = strchr(key, '-')) != NULL && dash != key && dash[1];)
        key = dash + 1;
    usize o = 0;
    out[0] = 0;
    // Modifiers in the order the platform writes them, whatever the keymap's.
    for (usize m = 0; m < mod_count && o < cap; m += 2) {
        usize n = strlen(mods[m]);
        for (const char *p = keys; p < key; p = strchr(p, '-') + 1) {
            if (strncmp(p, mods[m], n) != 0 || p[n] != '-') continue;
            if (!strstr(out, mods[m + 1]))
                o += (usize)snprintf(out + o, cap - o, "%s", mods[m + 1]);
            break;
        }
    }
    const char *text = NULL;
    for (usize i = 0; i < name_count && !text; i += 2)
        if (!strcmp(key, names[i])) text = names[i + 1];
    char upper[16];
    if (!text) {
        snprintf(upper, sizeof upper, "%s", key);
        for (char *c = upper; *c; c++)
            if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 32);
        text = upper;
    }
    if (o < cap) snprintf(out + o, cap - o, "%s", text);
}

// A press, or a sequence of two, "cmd-k cmd-s": each press labelled, a space between them.
static void keys_label(const char *keys, char *out, usize cap) {
    const char *space = strchr(keys, ' ');
    if (!space) {
        press_label(keys, out, cap);
        return;
    }
    char first[40], label[32];
    snprintf(first, sizeof first, "%.*s", (int)(space - keys), keys);
    press_label(first, out, cap);
    press_label(space + 1, label, sizeof label);
    usize o = strlen(out);
    if (o < cap) snprintf(out + o, cap - o, " %s", label);
}

void menus_close(App *app) {
    if (app->win->ctx.open) app->dirty = true;
    app->win->ctx.open = false;
}

void menus_shutdown(App *app) {
    array_free(&app->win->ctx.rows);
    app->win->ctx.open = false;
}

static f32 row_height(const App *app, const MenuRow *row) {
    return row->separator ? px(app, 9) : app->win->ctx.row_h;
}

static void ctx_open(App *app, f32 x, f32 y, const RowDef *defs, usize count) {
    ContextMenu *m = &app->win->ctx;
    FontMetrics fm = fontset_metrics(app->win->ui_fonts);
    array_clear(&m->rows);
    m->row_h = fm.line_height + px(app, 6);
    m->keys_w = 0;
    f32 label_w = 0, h = px(app, 8);
    for (usize i = 0; i < count; i++) {
        MenuRow row = {.separator = !strcmp(defs[i].label, "-")};
        if (!row.separator) {
            snprintf(row.label, sizeof row.label, "%s", defs[i].label);
            snprintf(row.action, sizeof row.action, "%s", defs[i].action);
            row.enabled = menus_enabled(app, row.action);
            const char *keys = app_binding_for(app, row.action);
            if (keys) keys_label(keys, row.keys, sizeof row.keys);
            label_w = MAX(label_w, text_width(app->win->ui_fonts, str_from_cstr(row.label)));
            m->keys_w = MAX(m->keys_w, text_width(app->win->ui_fonts, str_from_cstr(row.keys)));
        }
        h += row_height(app, &row);
        array_push(&m->rows, row);
    }
    f32 w = ceilf(label_w + m->keys_w) + px(app, m->keys_w > 0 ? 56 : 28);
    // Kept inside the window, opening upwards near the bottom edge.
    x = MAX(MIN(x, (f32)app->win->fb_w - w - px(app, 4)), 0);
    if (y + h > (f32)app->win->fb_h - px(app, 4)) y = MAX(y - h, 0);
    m->rect = (RectF){roundf(x), roundf(y), w, h};
    m->selected = -1;
    m->open = true;
    app->dirty = true;
}

void menus_open_rows(App *app, f32 x, f32 y, const MenuRowDef *rows, usize count) {
    ArenaMark scratch = scratch_begin(NULL);
    RowDef *defs = arena_alloc_n(scratch.arena, RowDef, count + 1);
    for (usize i = 0; i < count; i++) defs[i] = (RowDef){rows[i].label, rows[i].action};
    ctx_open(app, x, y, defs, count);
    scratch_end(scratch);
}

void menus_keys(App *app, const char *action, char *out, usize cap) {
    const char *keys = app_binding_for(app, action);
    out[0] = 0;
    if (keys) keys_label(keys, out, cap);
}

// Each server and what it is doing; choosing one opens its log.
void menus_open_servers(App *app, f32 x, f32 y) {
    ArenaMark scratch = scratch_begin(NULL);
    LspServerInfo *servers = NULL;
    u32 n = app->lsp ? MIN(lsp_servers(app->lsp, scratch.arena, &servers), 24) : 0, rows = 0;
    RowDef *defs = arena_alloc_n(scratch.arena, RowDef, n + 6);
    for (u32 i = 0; i < n; i++) {
        Str what = servers[i].what.len ? servers[i].what : S("running");
        // Labels are short: cut between characters.
        usize len = MIN(what.len, 40);
        while (len > 0 && len < what.len && ((u8)what.ptr[len] & 0xC0) == 0x80) len--;
        Str label = str_fmt(scratch.arena, "%.*s: %.*s", (int)MIN(servers[i].name.len, 20),
                            servers[i].name.ptr, (int)len, what.ptr);
        Str action = str_fmt(scratch.arena, "server-log:%.*s", STR_ARG(servers[i].name));
        defs[rows++] = (RowDef){str_cstr(scratch.arena, label), str_cstr(scratch.arena, action)};
    }
    if (n) defs[rows++] = (RowDef){"-", NULL};
    defs[rows++] = (RowDef){"Restart Language Servers", "restart-language-servers"};
    defs[rows++] = (RowDef){"Trust This Folder", "trust-folder"};
    defs[rows++] = (RowDef){"Toggle Inlay Hints", "toggle-inlay-hints"};
    ctx_open(app, x, y, defs, rows);
    scratch_end(scratch);
}

// The menu of the status bar's voice input segment.
void menus_open_voice(App *app, f32 x, f32 y, bool listening, const char *microphone,
                      const char *language) {
    // The device and the language in use, cut to fit a row.
    char mic[64], lang[64];
    snprintf(mic, sizeof mic, "Microphone: %.40s…", microphone[0] ? microphone : "Default");
    snprintf(lang, sizeof lang, "Language: %.40s…", language);
    const RowDef defs[] = {
        {listening ? "Stop and Transcribe" : "Dictate", listening ? "voice-stop" : "voice-dictate"},
        {"Voice Command", "voice-command"},
        {"Cancel Recording", "voice-cancel"},
        {"-", NULL},
        {mic, "voice-choose-microphone"},
        {lang, "voice-choose-language"},
        {"-", NULL},
        {"Restart the Voice Server", "voice-restart"},
        {"Delete Downloaded Voice Models...", "voice-delete-models"},
    };
    ctx_open(app, x, y, defs, ARRAY_LEN(defs));
}

// The menu of the status bar's edit prediction segment.
void menus_open_predict(App *app, f32 x, f32 y, bool on) {
    const RowDef defs[] = {
        {"Choose Model...", "prediction-model"},
        {on ? "Pause Edit Predictions" : "Turn On Edit Predictions", "prediction-toggle"},
        {"Predict Here", "prediction-show"},
        {"Restart the Model's Server", "prediction-restart"},
        {"-", NULL},
        {"Show Statistics", "prediction-stats"},
        {"Delete Downloaded Models...", "prediction-delete-models"},
    };
    ctx_open(app, x, y, defs, ARRAY_LEN(defs));
}

static i32 row_at(const App *app, f32 x, f32 y) {
    const ContextMenu *m = &app->win->ctx;
    if (!rect_contains(m->rect, x, y)) return -1;
    f32 top = m->rect.y + px(app, 4);
    for (usize i = 0; i < m->rows.len; i++) {
        f32 h = row_height(app, &m->rows.items[i]);
        if (y >= top && y < top + h)
            return m->rows.items[i].separator || !m->rows.items[i].enabled ? -1 : (i32)i;
        top += h;
    }
    return -1;
}

// For tests: the rows of the open context menu, "-" for a separator and "(off)" after a row
// that cannot be chosen; "closed" when none is open.
Str menus_context_text(App *app, Arena *arena) {
    const ContextMenu *m = &app->win->ctx;
    if (!m->open) return S("closed");
    Str out = S("");
    for (usize i = 0; i < m->rows.len; i++) {
        const MenuRow *row = &m->rows.items[i];
        out = str_fmt(arena, "%.*s%s%s%s", STR_ARG(out), i ? ", " : "",
                      row->separator ? "-" : row->label,
                      row->separator || row->enabled ? "" : " (off)");
    }
    return out;
}

// The rectangle of the open context menu's row with that label; empty when there is none.
RectF menus_context_row(App *app, Str label) {
    const ContextMenu *m = &app->win->ctx;
    if (!m->open) return (RectF){0};
    f32 top = m->rect.y + px(app, 4);
    for (usize i = 0; i < m->rows.len; i++) {
        f32 h = row_height(app, &m->rows.items[i]);
        if (!m->rows.items[i].separator && str_eq(str_from_cstr(m->rows.items[i].label), label))
            return (RectF){m->rect.x, top, m->rect.w, h};
        top += h;
    }
    return (RectF){0};
}

static void ctx_run(App *app, i32 index) {
    ContextMenu *m = &app->win->ctx;
    if (index < 0 || (usize)index >= m->rows.len) return;
    char action[sizeof m->rows.items[0].action];
    memcpy(action, m->rows.items[index].action, sizeof action);
    menus_close(app);
    macro_note_action(app, action);
    app_run_action(app, action);
}

void act_menu(App *app, int what, int b) {
    UNUSED(b);
    ContextMenu *m = &app->win->ctx;
    if (!m->open) return;
    if (what == 0) {
        ctx_run(app, m->selected);
        return;
    }
    i32 n = (i32)m->rows.len, at = m->selected;
    for (i32 step = 0; step < n; step++) {
        at = at < 0 ? (what > 0 ? 0 : n - 1) : (at + what + n) % n;
        if (!m->rows.items[at].separator && m->rows.items[at].enabled) {
            m->selected = at;
            return;
        }
    }
}

void menus_mouse_move(App *app, f32 x, f32 y) {
    ContextMenu *m = &app->win->ctx;
    if (!m->open) return;
    i32 row = row_at(app, x, y);
    if (row != m->selected && (row >= 0 || rect_contains(m->rect, x, y))) {
        m->selected = row;
        app->dirty = true;
    }
}

bool menus_mouse_down(App *app, const Event *ev) {
    ContextMenu *m = &app->win->ctx;
    if (!m->open) return false;
    if (rect_contains(m->rect, ev->x, ev->y)) {
        if (ev->button == 1) ctx_run(app, row_at(app, ev->x, ev->y));
        return true;
    }
    menus_close(app);
    // A click outside only dismisses the menu; the right button opens another.
    return ev->button != 3;
}

void menus_context(App *app, const Event *ev) {
    f32 x = ev->x, y = ev->y;
    if (app->win->picker.open) return;
    assist_close(app);
    SideDock *dock = app_dock_at(app, x, y);
    if (dock && dock->side > SIDE_GIT) {
        switch (dock->side) {
        case SIDE_DEBUG:
            debug_panel_context(app, ev);
            break;
        case SIDE_COLLAB:
            collab_panel_context(app, ev);
            break;
        case SIDE_AGENT:
            agent_panel_context(app, ev);
            break;
        case SIDE_OUTLINE:
            break; // nothing to do to a symbol but go to it
        case SIDE_DATABASE:
            database_panel_context(app, ev);
            break;
        default:
            ext_panel_context(app, ev);
        }
        return;
    }
    if (dock) {
        FileTree *t = &app->win->tree;
        if (app->no_project) return;
        tree_rows(app);
        u32 row = rect_contains(t->rect, x, y) && t->row_h > 0
                      ? (u32)(((f64)(y - t->rect.y) + t->scroll) / t->row_h)
                      : UINT32_MAX;
        // Below the last row the menu is about the project folder.
        t->at_root = row >= t->rows.len;
        // On a row of a selection of several, the menu is about all of them.
        if (t->at_root || !tree_row_marked(app, row)) tree_unmark(app);
        if (!t->at_root) t->selected = row;
        app->win->focus = FOCUS_TREE;
        ctx_open(app, x, y, k_tree_menu, ARRAY_LEN(k_tree_menu));
        return;
    }
    Pane *pane = app_pane_at(app, x, y);
    if (!pane || !pane->tabs.len) return;
    if (rect_contains(pane->tabbar, x, y)) {
        for (usize i = 0; i < pane->tab_rects.len; i++) {
            if (!rect_contains(pane->tab_rects.items[i], x, y)) continue;
            app_activate(app, pane, (u32)i);
            app->win->focus = FOCUS_EDITOR;
            if (pane == app->win->dock && pane->tabs.items[i]->kind == TAB_TERMINAL)
                ctx_open(app, x, y, k_terminal_menu, ARRAY_LEN(k_terminal_menu));
            else
                ctx_open(app, x, y, k_tab_menu, ARRAY_LEN(k_tab_menu));
            return;
        }
        return;
    }
    if (!rect_contains(pane->content, x, y)) return;
    app_activate(app, pane, pane->active);
    app->win->focus = FOCUS_EDITOR;
    Tab *t = pane->tabs.items[pane->active];
    if (t->kind == TAB_TERMINAL) {
        ctx_open(app, x, y, k_terminal_menu, ARRAY_LEN(k_terminal_menu));
        return;
    }
    if (t->kind == TAB_MARKDOWN && preview_is_receipt(t->od)) {
        ctx_open(app, x, y, k_receipt_menu, ARRAY_LEN(k_receipt_menu));
        return;
    }
    if (t->kind == TAB_MARKDOWN) {
        ctx_open(app, x, y, k_preview_menu, ARRAY_LEN(k_preview_menu));
        return;
    }
    if (t->kind == TAB_IMAGE && preview_is_svg(t->od)) {
        ctx_open(app, x, y, k_svg_menu, ARRAY_LEN(k_svg_menu));
        return;
    }
    if (t->kind == TAB_IMAGE && preview_is_pcb(t->od)) {
        ctx_open(app, x, y, k_pcb_menu, ARRAY_LEN(k_pcb_menu));
        return;
    }
    if (t->kind == TAB_IMAGE && preview_is_mesh(t->od)) {
        if (t->od->binary)
            ctx_open(app, x, y, k_mesh_menu, ARRAY_LEN(k_mesh_menu));
        else
            ctx_open(app, x, y, k_mesh_text_menu, ARRAY_LEN(k_mesh_text_menu));
        return;
    }
    if (t->kind == TAB_IMAGE) {
        ctx_open(app, x, y, k_image_menu, ARRAY_LEN(k_image_menu));
        return;
    }
    if (t->kind == TAB_GRID && grid_is_plan(t)) {
        ctx_open(app, x, y, k_plan_menu, ARRAY_LEN(k_plan_menu));
        return;
    }
    if (python_packages_tab(t)) {
        ctx_open(app, x, y, k_packages_menu, ARRAY_LEN(k_packages_menu));
        return;
    }
    if (sheet_view_tab(app, t)) {
        if (sheet_is_csv(t->od))
            ctx_open(app, x, y, k_csv_menu, ARRAY_LEN(k_csv_menu));
        else
            ctx_open(app, x, y, k_sheet_menu, ARRAY_LEN(k_sheet_menu));
        return;
    }
    if (t->kind == TAB_GRID) {
        ctx_open(app, x, y, k_grid_menu, ARRAY_LEN(k_grid_menu));
        return;
    }
    if (t->kind == TAB_CONTAINERS || t->kind == TAB_CONTAINER) {
        containers_context(app, t, ev);
        return;
    }
    if (t->kind == TAB_KUBE || t->kind == TAB_KUBE_OBJECT) {
        kube_context(app, t, ev);
        return;
    }
    if (t->kind == TAB_STATS) {
        ctx_open(app, x, y, k_stats_menu, ARRAY_LEN(k_stats_menu));
        return;
    }
    if (t->kind == TAB_BROWSER) {
        ctx_open(app, x, y, k_browser_menu, ARRAY_LEN(k_browser_menu));
        return;
    }
    if (t->kind == TAB_SETTINGS) {
        ctx_open(app, x, y, k_settings_menu, ARRAY_LEN(k_settings_menu));
        return;
    }
    if (t->kind == TAB_NOTEBOOK) {
        // On the cell under the pointer, which the click selects.
        Event down = *ev;
        down.button = 1;
        down.clicks = 1;
        notebook_mouse_down(app, t, &down);
        notebook_mouse_up(app, t);
        ctx_open(app, x, y, k_notebook_menu, ARRAY_LEN(k_notebook_menu));
        return;
    }
    if (hex_view_is(t)) {
        hex_view_mouse_down(app, t, ev); // on the byte under the pointer
        ctx_open(app, x, y, k_hex_menu, ARRAY_LEN(k_hex_menu));
        return;
    }
    if (compare_is(t)) {
        if (rect_contains(t->view.area, x, y)) {
            u32 at = eview_hit(&t->view, x, y);
            SelRange sel = editor_primary(t->ed);
            if (!(sel.end > sel.start && at >= sel.start && at <= sel.end))
                editor_set_cursor(t->ed, at);
            app->win->focus = FOCUS_EDITOR;
        } else if (compare_editor(app)) {
            app->win->focus = FOCUS_COMPARE; // Copy takes the old column's selection
        }
        ctx_open(app, x, y, k_compare_menu, ARRAY_LEN(k_compare_menu));
        return;
    }
    if (review_is(t)) {
        u32 at = eview_hit(&t->view, x, y);
        SelRange sel = editor_primary(t->ed);
        if (!(sel.end > sel.start && at >= sel.start && at <= sel.end))
            editor_set_cursor(t->ed, at);
        ctx_open(app, x, y, k_review_menu, ARRAY_LEN(k_review_menu));
        return;
    }
    // Outside the selections the cursor moves there, so that the commands are
    // about what was clicked.
    u32 offset = eview_hit(&t->view, x, y);
    if (!t->od->multi && eview_run_at(&t->view, x, y, app->win->scale)) {
        editor_set_cursor(t->ed, offset);
        ctx_open(app, x, y, k_run_menu, ARRAY_LEN(k_run_menu));
        return;
    }
    bool inside = false;
    for (u32 i = 0; i < editor_sel_count(t->ed); i++) {
        SelRange s = editor_sel(t->ed, i);
        inside |= s.end > s.start && offset >= s.start && offset <= s.end;
    }
    if (!inside) editor_set_cursor(t->ed, offset);
    if (!t->od->multi && conflict_enabled(app, "conflict-use-ours")) {
        RowDef rows[ARRAY_LEN(k_conflict_menu) + ARRAY_LEN(k_editor_menu)];
        memcpy(rows, k_conflict_menu, sizeof k_conflict_menu);
        memcpy(rows + ARRAY_LEN(k_conflict_menu), k_editor_menu, sizeof k_editor_menu);
        ctx_open(app, x, y, rows, ARRAY_LEN(rows));
        return;
    }
    if (!t->od->multi && console_is_sql(app, t->od)) {
        RowDef rows[ARRAY_LEN(k_sql_menu) + ARRAY_LEN(k_editor_menu)];
        memcpy(rows, k_sql_menu, sizeof k_sql_menu);
        memcpy(rows + ARRAY_LEN(k_sql_menu), k_editor_menu, sizeof k_editor_menu);
        ctx_open(app, x, y, rows, ARRAY_LEN(rows));
        return;
    }
    u32 miss_start, miss_end;
    if (!t->od->multi && spell_misspelled_at(app, t, offset, &miss_start, &miss_end)) {
        RowDef rows[ARRAY_LEN(k_spell_menu) + ARRAY_LEN(k_editor_menu)];
        memcpy(rows, k_spell_menu, sizeof k_spell_menu);
        memcpy(rows + ARRAY_LEN(k_spell_menu), k_editor_menu, sizeof k_editor_menu);
        ctx_open(app, x, y, rows, ARRAY_LEN(rows));
        return;
    }
    if (git_is_rebase(app, t->od)) {
        RowDef rows[ARRAY_LEN(k_rebase_menu) + ARRAY_LEN(k_editor_menu)];
        memcpy(rows, k_rebase_menu, sizeof k_rebase_menu);
        memcpy(rows + ARRAY_LEN(k_rebase_menu), k_editor_menu, sizeof k_editor_menu);
        ctx_open(app, x, y, rows, ARRAY_LEN(rows));
        return;
    }
    if (hosting_is_log(app, t->od)) {
        RowDef rows[ARRAY_LEN(k_check_log_menu) + ARRAY_LEN(k_editor_menu)];
        memcpy(rows, k_check_log_menu, sizeof k_check_log_menu);
        memcpy(rows + ARRAY_LEN(k_check_log_menu), k_editor_menu, sizeof k_editor_menu);
        ctx_open(app, x, y, rows, ARRAY_LEN(rows));
        return;
    }
    if (git_is_log(app, t->od)) {
        RowDef rows[ARRAY_LEN(k_log_menu) + ARRAY_LEN(k_editor_menu)];
        memcpy(rows, k_log_menu, sizeof k_log_menu);
        memcpy(rows + ARRAY_LEN(k_log_menu), k_editor_menu, sizeof k_editor_menu);
        ctx_open(app, x, y, rows, ARRAY_LEN(rows));
        return;
    }
    if (http_client_is_request_file(t->od)) {
        RowDef rows[ARRAY_LEN(k_http_menu) + ARRAY_LEN(k_editor_menu)];
        memcpy(rows, k_http_menu, sizeof k_http_menu);
        memcpy(rows + ARRAY_LEN(k_http_menu), k_editor_menu, sizeof k_editor_menu);
        ctx_open(app, x, y, rows, ARRAY_LEN(rows));
        return;
    }
    if (python_enabled(app, "python-run-cell")) {
        RowDef rows[ARRAY_LEN(k_python_menu) + ARRAY_LEN(k_editor_menu)];
        memcpy(rows, k_python_menu, sizeof k_python_menu);
        memcpy(rows + ARRAY_LEN(k_python_menu), k_editor_menu, sizeof k_editor_menu);
        ctx_open(app, x, y, rows, ARRAY_LEN(rows));
        return;
    }
    ctx_open(app, x, y, k_editor_menu, ARRAY_LEN(k_editor_menu));
}

void menus_draw(App *app) {
    ContextMenu *m = &app->win->ctx;
    if (!m->open) return;
    Renderer *r = app->win->renderer;
    FontMetrics fm = fontset_metrics(app->win->ui_fonts);
    Color fill = g_theme.popup;
    fill.a = 1;
    gfx_rect_styled(r, m->rect, fill, px(app, UI_RADIUS_CARD), ui_hair(app), g_theme.popup_border);
    f32 pad = px(app, UI_CARD_PAD), y = m->rect.y + px(app, 4);
    f32 left = m->rect.x, right = m->rect.x + m->rect.w;
    A11yNode *menu = a11y_group(app, S("context-menu"), A11Y_MENU, S("Menu"), m->rect);
    if (menu) menu->state |= A11Y_MODAL;
    u32 items = 0, item = 0;
    for (usize i = 0; i < m->rows.len; i++) items += !m->rows.items[i].separator;
    for (usize i = 0; i < m->rows.len; i++) {
        const MenuRow *row = &m->rows.items[i];
        f32 h = row_height(app, row);
        if (!row->separator) {
            A11yNode *n = a11y_node(app, S(""), A11Y_MENU_ITEM, str_from_cstr(row->label),
                                    (RectF){left, y, m->rect.w, h});
            if (n) {
                n->actions = A11Y_PRESS;
                n->index = ++item;
                n->count = items;
                n->shortcut = a11y_str(a11y_tree(app), str_from_cstr(row->keys));
                if (!row->enabled) n->state |= A11Y_DISABLED;
                if ((i32)i == m->selected) n->state |= A11Y_SELECTED;
            }
        }
        if (row->separator) {
            gfx_rect(r,
                     (RectF){left + px(app, 8), roundf(y + h * 0.5f), m->rect.w - px(app, 16),
                             ui_hair(app)},
                     g_theme.panel_border);
        } else {
            if ((i32)i == m->selected)
                gfx_rect_styled(r, (RectF){left + px(app, 4), y, m->rect.w - px(app, 8), h},
                                g_theme.selection, px(app, UI_RADIUS), 0, g_theme.selection);
            f32 baseline = y + roundf((h - fm.line_height) * 0.5f) + fm.baseline;
            draw_text(r, app->win->ui_fonts, str_from_cstr(row->label), left + pad, baseline,
                      row->enabled ? g_theme.text : g_theme.dim, left, right - pad);
            Str keys = str_from_cstr(row->keys);
            draw_text(r, app->win->ui_fonts, keys,
                      right - pad - ceilf(text_width(app->win->ui_fonts, keys)), baseline,
                      row->enabled ? g_theme.inlay : g_theme.dim, left, right);
        }
        y += h;
    }
    a11y_group_end(app);
}
