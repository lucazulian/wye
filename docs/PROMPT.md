## Ground rules

Wye is a code editor written from scratch in C, with real-time collaboration planned from day one. The plan has 13 phases in four stages, and every phase leaves a working editor; later phases (14 and 15) have plans of their own, listed at the end of the stages.

**Language and dependencies**

- C11, a single executable, sanitizers on during development. Two exceptions, both macOS only: the menu bar needs Cocoa, so one Objective-C file lives in the platform layer, and Metal has no C interface, so the Metal renderer is a second one in `src/gfx`.
- Allowed libraries: windowing and events (SDL or GLFW), a graphics API, FreeType and HarfBuzz for fonts, tree-sitter, a JSON library, and OpenSSL 3 for TLS.
- OpenSSL is used only through `src/platform/tls.{c,h}`: no other file includes its headers, and nothing but TLS is taken from it (the hashes and ciphers Wye needs stay its own). It was added for the database connections of [DATA_SOURCE_PROMPT.md](DATA_SOURCE_PROMPT.md), whose protocol negotiates TLS inside its own connection. HTTPS keeps going through `curl` until there is a reason to move it.
- Everything else is written by hand: buffer, text rendering, UI, LSP client, network protocol.

**What including collaboration changes**

- The buffer is a CRDT from phase 1. Even locally, the editor works as one replica among possible others.
- No module keeps numeric offsets across edits: positions are anchors.
- Undo is made of operations and only reverts the local replica's own changes.
- Every operation is serializable from the start. Networking arrives in phase 11, but two in-memory replicas are tested as early as phase 1.

**Rules for the whole project**

- Text and language modules do not depend on graphics or UI, so they can be tested without a window.
- Background work receives immutable snapshots of the buffer, never the live buffer.
- Every command is a named action, callable from the keymap, the palette, extensions and agents.
- Commands a user should find are also in the menus. A phase that adds such commands adds them to the menu bar, and to the context menu of what they act on (editor, tab, file tree, and the panels that come later). The tables are in `src/app/menus.c`.

## Architecture

The code is split into ten stacked modules: each one uses only the modules above it in this list.

1. **base**: arenas, strings, Unicode, collections, thread pool.
2. **platform**: window, input, files, processes, sockets.
3. **text**: metric tree, CRDT buffer, anchors, undo, snapshots.
4. **language**: tree-sitter and the LSP client.
5. **display**: display map (wrap, folds, inlays) and multibuffer.
6. **gfx**: renderer, fonts, glyph atlas.
7. **ui**: layout, focus, actions, keymap.
8. **workspace**: panes, project, file tree, search.
9. **features**: terminal, git, debugger, AI.
10. **collab**: network protocol, presence, server.

Modules 1-5 never touch graphics. They run in tests, and one day they will run in the collaboration server and in the headless remote instance.

## Stage 1: text editor (phases 0-4)

The stage ends when Wye is developed inside Wye. It is the only stage to plan in detail right now.

### Phase 0: foundations

- One-command build, test runner, fuzzing harness.
- ASan, UBSan and TSan on from day one.
- Arena allocator, length-prefixed strings, dynamic arrays, hash map.
- UTF-8: decoding, validation, grapheme clusters.
- Platform layer: window, event loop, timers, files, clipboard.
- Thread pool with a job queue and a channel back to the main thread.

**Done when** a window opens and redraws at the display refresh rate, and tests and sanitizers run with one command.

### Phase 1: CRDT buffer (headless)

This is the longest and most important phase. Build it in five steps, each with its own tests.

1. **Metric tree.** A generic B-tree whose nodes aggregate a summary of their children: bytes, characters, lines, UTF-16 units. Immutable, reference-counted nodes, so a snapshot costs one copy of the root.
2. **Rope.** Text as the leaves of the tree. Conversions between offset, line/column and UTF-16 position.
3. **Single-replica buffer.** Every insertion becomes a fragment with an identifier (replica, counter). Deletions mark fragments as not visible, and deleted text is kept in a separate rope. A second tree keeps fragments in document order.
4. **Multiple replicas.** A Lamport clock and a version vector per replica. An ordering rule for concurrent insertions at the same position. Operations that arrive before their dependencies are deferred. A binary format for operations.
5. **Anchors, selections, undo.** An anchor is (insertion identifier, offset, bias). Selections are pairs of anchors, including those of other replicas. Undo groups edits into transactions and is itself an operation that propagates.

Alongside the buffer: load and save, line endings, dirty state, detection of changes on disk.

The test that matters is convergence. N in-memory replicas receive random operations, delivered in random order, and must end up with the same text. Write it in step 4 and keep it running for the whole project.

**Done when** the convergence fuzz test with 5 replicas runs for hours with no divergence and no sanitizer errors.

### Phase 2: rendering

- GPU backend with one shader for rectangles (filled, rounded, bordered) and one for glyphs.
- Glyph rasterization and atlas, with caching.
- Per-line text shaping, with caching and fallback fonts.
- HiDPI and subpixel positioning.
- Drawing only the visible lines, smooth scrolling.
- An always-on frame-time meter.

**Done when** a file opens read-only and scrolls without dropping frames, with frame time under 8 ms.

### Phase 3: editor view

- Layered display map: tabs, soft wrap, folds, inlays. Each layer is a metric tree that converts coordinates.
- Keyboard, text input and IME.
- Mouse: click, drag, double and triple click.
- Multiple cursors, movement by grapheme, word, line.
- Clipboard, autoscroll, line numbers, gutter.
- Find and replace in the buffer.
- Auto-indent and bracket matching.
- Drawing of remote selections, one color per replica. Cheap now, and needed in phase 11.

**Done when** writing is comfortable in a file with emoji, CJK characters and combining accents.

### Phase 4: UI and workspace

- Mini UI framework: flexbox-style layout, focus, events.
- Named actions, keymap with contexts, command palette.
- Settings and themes from files, reloaded on save.
- Panes, splits, tabs. One buffer per file, multiple views on the same buffer.
- Background project scan, .gitignore rules, file watching.
- File tree and fuzzy finder.
- Menu bar (native on macOS) and context menus, built from the named actions.
- Open file and open folder dialogs, recent folders, switching project in the same window.
- Creating, renaming and trashing files from the file tree.
- Saving, conflicts with the file on disk, session restore.

**Done when** Wye has been developed inside Wye for a full week.

### Early collaboration smoke test

Right after phase 4, connect two Wye instances on the same machine, with a socket and no server. It takes a few days and exercises the CRDT for real, years before phase 11.

## Stage 2: code editor (phases 5-7)

The stage ends when a project-wide rename or find-and-replace can be done from a single view.

### Phase 5: syntax

- Tree-sitter grammars, first compiled into the executable, then loaded as libraries.
- Background parsing on a snapshot, incremental reparse on every edit.
- Query-based highlighting, mapped to theme colors.
- Language injections, indentation and folding from queries.
- File outline, syntax-aware selection that grows and shrinks.
- Language registry with per-language settings.

**Done when** highlighting stays correct while typing in a 50,000-line file, with no dropped frames.

### Phase 6: LSP

- Language servers started as child processes, restarted on crash.
- JSON-RPC over stdio: requests, responses, notifications, cancellation.
- Incremental document sync driven by buffer operations.
- Diagnostics stored as anchors.
- Completion with snippets, hover, signature help.
- Go to definition, references, document symbols.
- Rename and code actions: edits across several buffers in a single transaction.
- Format on save, inlay hints as a display map layer.

**Done when** completion, diagnostics and rename work with clangd on Wye's own code.

### Phase 7: project and multibuffer

- Multi-threaded project search, literal and regular expression.
- Multibuffer: a view made of excerpts from several buffers, delimited by anchors. An edit in an excerpt changes the source buffer.
- Search results, project diagnostics and references shown in a multibuffer.
- Project-wide replace, workspace symbol search.
- Menus: Find in Project and Replace in Project under Edit, Go to Symbol in Project under Go, Find in Folder in the file tree's menu.

**Done when** a replacement across 20 files can be reviewed and corrected from a single multibuffer.

## Stage 3: IDE (phases 8-10)

The stage ends when a full working session, from writing to committing and debugging, never requires leaving Wye.

### Phase 8: terminal and tasks

- Pseudo-terminal and shell process management.
- Escape sequence parser and a cell grid with scrollback.
- Drawing through the editor's glyph pipeline, selection and copy.
- Tasks defined in a configuration file, run in a terminal pane.
- Menus: Terminal Panel under View, a Run menu with Spawn Task, Open in Terminal in the menus of the editor, the tabs and the file tree, and a context menu for the terminal (copy, paste, clear).

**Done when** the Wye build and a full-screen program such as htop run flawlessly in the integrated terminal.

### Phase 9: git

- Repository status and a diff between buffer and HEAD, shown in the gutter.
- Stage and revert per hunk.
- Inline blame, branch switching.
- Git panel with commit, and a diff view built on the multibuffer.
- Menus: Git Panel under View, stage and revert in the editor's menu on a changed hunk, and the git entries of the file tree's menu (restore, add to .gitignore, history).

**Done when** Wye's commits are staged and made from the git panel.

### Phase 10: debugger

- DAP client, reusing the JSON-RPC layer from phase 6.
- Breakpoints stored as anchors.
- Launch configurations, panels for stack, variables and watches.
- Stepping and a debug console.
- Menus: the debugger's entries in the Run menu (start, continue, step, breakpoints), Debugger Panel under View, Run to Cursor and Toggle Breakpoint in the editor's menu.

**Done when** a Wye crash is investigated with Wye's own debugger.

### Vim mode (optional)

It can be built at any point after phase 4. For daily Vim users it goes right after, otherwise self-hosting will not hold. It adds nothing to the menus, which keep working and show the keys of the active mode.

## Stage 4: collaboration, AI, extensions (phases 11-13)

The three phases are independent and can be done in whichever order is most interesting.

### Phase 11: networked collaboration

The buffer has been a CRDT since phase 1, so this phase only adds what surrounds it.

1. **Transport.** An encrypted connection between instances and a message format. Buffer operations already have their binary format.
2. **Relay server.** A small process that authenticates, manages rooms and forwards messages. It does not interpret the text.
3. **Project sharing.** The host exposes the file tree. A guest opens buffers by receiving the initial state and then the operations. Saving happens on the host's machine.
4. **Presence.** Participant list, colored cursors and selections, a "follow" feature.
5. **LSP through the host.** A guest's requests are forwarded to the language servers on the sharing machine.
6. **Reconnection.** After an interruption, replicas resynchronize by comparing version vectors.
7. **Permissions.** Read-only or read-write guests.
8. **Menus.** Share Project and Join under File, Collab Panel under View, Follow in the participant list's context menu.

The same architecture gives remote development: a headless instance on the server acts as host, the local one as guest.

**Done when** two people on different networks edit the same file for an hour, with a disconnection in the middle, and the texts match.

### Phase 12: AI

- HTTP client with streaming responses.
- Inline completion shown as ghost text, through the display map's inlay layer.
- Agent panel: conversation, tool calls, proposed edits as reviewable diffs in a multibuffer.
- MCP client and support for external agents.
- Menus: Agent Panel under View, Add to Agent Thread in the editor's menu when text is selected.

**Done when** an agent proposes a multi-file change and it can be accepted hunk by hunk.

### Phase 13: extensions

- Embedded WASM runtime.
- Extension API: languages (grammar, queries, LSP configuration), themes, commands.
- Installation from a local folder; a public registry only if needed.
- Menus: Extensions under the application menu; an extension's commands can be placed in a menu by the extension itself.

**Done when** support for a new language can be added without recompiling Wye.

## Later phases (14-15)

Phases after the four stages are planned each in a document of their own, with its analysis, its decisions and the prompt for the agent that builds it. They follow the ground rules above: the logic in a headless module with tests and a fuzz target, only what is drawn in `src/app`, every command a named action in the menus.

### Phase 14: data sources

PostgreSQL after DataGrip: connections chosen by name, a Database panel, table grids, SQL consoles with safety rules. Plan in [DATA_SOURCE_PROMPT.md](DATA_SOURCE_PROMPT.md), built as `src/db`, described in [phase-14-data-sources.md](phase-14-data-sources.md).

**Done when** the items of its exit criterion hold against a real PostgreSQL over TLS, with the password from 1Password found in no file, log or process list.

### Phase 15: containers

Docker and Docker Compose after ContainerFlow: a tab that draws the machine's containers as a graph, one box per Compose project, one card per container with its state, ports, CPU and memory, and the links between them coloured by kind (database, cache, broker, proxy); a detail in the dock with logs and a shell; start, stop, restart, recreate, rebuild and remove. Plan in [CONTAINERS_PROMPT.md](CONTAINERS_PROMPT.md), built as `src/net`, `src/docker`, `src/app/containers.c` and `src/app/container_detail.c`, described in [phase-15-containers.md](phase-15-containers.md).

1. **C0, the move.** The HTTP client and `spawn` from `src/ai` to `src/net` (`wye_net`), so a headless module can use them without linking the AI.
2. **C1, the model.** `src/docker`: where Docker listens, decoders of the Engine API's replies, Compose projects, inferred links and their kinds.
3. **C2, the layout.** Layers, ordering, packing of projects, orthogonal routing of links: pure geometry.
4. **C3, the engine.** Requests over the Unix socket polled by the main thread, the events stream, one-shot stats; a scripted daemon, `tests/fake_docker.c`.
5. **C4, the tab.** `TAB_CONTAINERS`: pan, zoom, levels of detail, minimap, legend, flash on events.
6. **C5, detail and actions.** The dock tab, masked environment values, logs and shells as terminal tabs, Compose commands only in a trusted folder, confirmations for remove and down.
7. **C6, checks and documents.** `make smoke-containers`, `make docker`, the user documentation.
8. **Menus.** Containers under View and a Containers menu in the bar; context menus on cards and on project boxes.

**Done when** `make smoke-containers`, against a scripted daemon serving 34 containers in 9 projects, finds every project, card and link, stops a container and sees it stopped within 1 s, reads its logs, declines to remove it, and leaves no environment value in any file; and 200 containers draw under 8 ms.

## Open decisions and risks

Five decisions are still open, the first to be made before phase 0, and four risks need watching.

**Decisions**

All five are settled; the reasons are in the README and in the document of the phase that
made each choice.

- [x] Primary platform: macOS, kept portable to Linux. Graphics API: Metal on macOS, OpenGL 3.3 core elsewhere (first OpenGL alone; Metal came later, see phase 2).
- [x] Windowing library: SDL3.
- [x] Immediate-mode or retained UI: immediate mode.
- [x] Format for settings and keymap: JSON with comments.
- [x] Regular expressions: a hand-written engine (`src/base/regex.c`).

**Risks**

- **Phase 1 is long and shows nothing on screen.** With the CRDT, weeks or months pass before the first pixel. Mitigation: a small terminal front end to use the buffer, or alternating phase 1 and phase 2.
- **Memory bugs in shared trees.** Reference counting and immutable nodes in C are fertile ground for use-after-free. Mitigation: continuous fuzzing under sanitizers, from day one.
- **Text rendering never ends.** Ligatures, fallback fonts, emoji, right-to-left text. Mitigation: decide early what stays out; bidirectional text can wait.
- **Scope.** Working evenings, stage 1 is on the order of months and the other three together on the order of years. Mitigation: plan only the current stage in detail and keep the rest as a map.

## Reading list

Grouped by the phase each item prepares for. Titles and authors are given so they can be searched; links are left out on purpose until each one is checked.

### Start here

Six items that shape the whole project. Read them before writing any code.

1. Raph Levien, "xi-editor retrospective" (blog). What went wrong in an ambitious editor: async everywhere, CRDTs, process boundaries.
2. Zed blog, "Rope & SumTree". The data structure behind most of Zed.
3. Zed blog, "How CRDTs make multiplayer text editing part of Zed's DNA". The buffer model this plan follows.
4. Ryan Fleury, "Untangling Lifetimes: The Arena Allocator" (blog). The memory model for the C code.
5. Aria Beingessner, "Text Rendering Hates You", and Robert Lord, "Text Editing Hates You Too" (blogs). Everything that will go wrong with text.
6. Craig Finseth, *The Craft of Text Editing* (book, free online). Dated, but the concepts hold.

### C style and foundations (phase 0)

- Chris Wellons, nullprogram.com: the posts on arena allocators, length-prefixed strings and his personal C style.
- Ryan Fleury, the rest of the memory and codebase-structure posts on his blog.
- Jens Gustedt, *Modern C* (book, free online). For C11 atomics, threads and current idioms.
- David Hanson, *C Interfaces and Implementations* (book). Module design in C.
- Jeff Preshing, "An Introduction to Lock-Free Programming" and the posts on atomics (blog). Needed for atomic reference counts and job queues.
- "UTF-8 Everywhere" (manifesto site).
- Unicode Standard Annex #29, "Unicode Text Segmentation". Grapheme clusters and word boundaries.
- Code: RAD Debugger (Epic Games Tools). A real C application with arenas, its own UI, GPU text and async work.

### Text buffers (phase 1, steps 1-2)

- Charles Crowley, "Data Structures for Text Sequences" (paper, 1998). The survey of all the options.
- Boehm, Atkinson, Plass, "Ropes: an Alternative to Strings" (paper, 1995).
- Raph Levien, "Rope science" series (xi-editor docs). Metrics on trees, line breaking as a monoid.
- VS Code blog, "Text Buffer Reimplementation". The piece-table route and why they took it.
- Cameron DaCamara, "Text Editor Data Structures" (blog).
- Chris Okasaki, *Purely Functional Data Structures* (book). Background for immutable, shared trees.
- Code: `ropey` (Rust rope), Zed's `sum_tree` and `rope` crates, `vis` (C, piece table).

### CRDTs (phase 1, steps 3-5)

- Martin Kleppmann, "CRDTs: The Hard Parts" (talk). The best overview of what is actually difficult.
- Roh et al., "Replicated abstract data types: Building blocks for collaborative applications" (paper, 2011). RGA, the family Zed's buffer belongs to.
- Kleppmann et al., "Interleaving anomalies in collaborative text editors" (paper, 2019). Why the ordering rule for concurrent inserts matters.
- Weidner and Kleppmann, "The Art of the Fugue: Minimizing Interleaving in Collaborative Text Editing" (paper).
- Seph Gentle, "5000x faster CRDTs: An Adventure in Optimization" (blog). How to make a text CRDT fast.
- Gentle and Kleppmann, "Collaborative Text Editing with Eg-walker: Better, Faster, Smaller" (paper). A different design worth knowing before committing.
- Matthew Weidner, "CRDT Survey" series (blog).
- xi-editor docs, "CRDT - The Xi Text Engine".
- Code: Zed's `text` crate (fragments, anchors, undo map, deferred operations). The primary reference for this phase.
- Code: Neovim `marktree.c`. Positions that survive edits, in C.

### Rendering (phase 2)

- Zed blog, "Leveraging Rust and the GPU to render user interfaces at 120 FPS". Quads, glyph atlas, SDF shaders.
- Raph Levien, "Text layout is a loose hierarchy of segmentation" (blog).
- HarfBuzz manual and FreeType tutorial (official docs).
- Inigo Quilez, "2D distance functions" (article). Rounded rectangles and borders in a shader.
- Chris Green, "Improved Alpha-Tested Magnification for Vector Textures and Special Effects" (Valve paper). Optional, for SDF glyphs.
- Unicode Standard Annex #14, "Unicode Line Breaking Algorithm".

### Editor view and UI (phases 3-4)

- Casey Muratori, "Immediate-Mode Graphical User Interfaces" (talk, 2005).
- Ryan Fleury, the "UI" series (blog). Layout, interaction and rendering for a hand-made UI.
- Code: Zed's `editor` crate, the `display_map` module. The layered coordinate mapping of phase 3.
- Code: `Clay` (C layout library), `microui` and `lite` by rxi. Small enough to read whole.
- Russ Cox, "Regular Expression Matching Can Be Simple And Fast" (article). For in-buffer search.
- Forrest Smith, "Reverse Engineering Sublime Text's Fuzzy Match" (blog), and the scoring algorithm in fzf's source. For the fuzzy finder.
- "Build Your Own Text Editor" (the kilo tutorial) and antirez's `kilo`. A weekend warm-up.

### Syntax and language servers (phases 5-7)

- Max Brunsfeld, "Tree-sitter: a new parsing system for programming tools" (talk, Strange Loop 2018).
- Tree-sitter documentation: using parsers, queries, syntax highlighting.
- Zed blog, "Enabling low-latency, syntax-aware editing using Tree-sitter".
- Language Server Protocol specification (official site).
- Code: Helix. Compact rope + tree-sitter + LSP integration, easier to read than Zed.
- Code: Zed's `multi_buffer` crate, for phase 7.

### Terminal, git, debugger (phases 8-10)

- Paul Williams, "A parser for DEC's ANSI-compatible video terminals" (vt100.net). The escape-sequence state machine.
- "XTerm Control Sequences" (reference document).
- Code: `libvterm`, and Ghostty for a modern terminal core.
- Eugene Myers, "An O(ND) Difference Algorithm and Its Variations" (paper, 1986).
- James Coglan, "The Myers diff algorithm" series (blog) and *Building Git* (book).
- Debug Adapter Protocol specification (official site).

### Collaboration, AI, extensions (phases 11-13)

- Code: Zed's `collab` and `rpc` crates. Rooms, project sharing, follow.
- Model Context Protocol specification and Agent Client Protocol documentation.
- WebAssembly runtime docs: the Wasmtime C API or `wasm3`.

### Data sources and containers (phases 14-15)

- PostgreSQL documentation, "Frontend/Backend Protocol" chapter.
- Docker Engine API reference, version 1.41; the `docker stats` reference for how CPU and memory are computed; Docker contexts.
- Docker Compose's labels (`pkg/api/labels.go` in the Compose repository).
- Emden Gansner et al., "A Technique for Drawing Directed Graphs" (paper, 1993): layers, ordering by barycentre, the method `layout.c` follows.
