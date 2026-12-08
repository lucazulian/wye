# Phase 11: collaboration over the network

A folder shared with other people: they see its files, open them, type in them at the same time
as the host, see each other's cursors, follow each other, and ask the host's language servers.
The files, the saving and the servers stay on the host. A relay in the middle lets two machines
behind routers reach each other without being able to read what passes.

**Exit criterion** (from [PROMPT.md](PROMPT.md)): two people on different networks edit the same
file for an hour, with a disconnection in the middle, and the texts are the same at the end.
**Approximated, not met as written**: there was one machine and nobody at the keyboards. What was
run instead: `make smoke-collab` (a relay and two windows as three processes, both typing in one
file while the relay hangs up on them four times, the files compared), and `make collab-soak`
(a relay, a host and three guests as five processes, random edits for the time asked, with
connections cut all along, the texts compared). Everything went over 127.0.0.1: no real latency,
no packet loss, no NAT, no second operating system. The numbers are under Verification.

## Using it

| Where | Action |
| --- | --- |
| File > Share Project… | Share the open folder. The invitation is copied to the clipboard |
| File > Join… | Paste an invitation: the file tree and Cmd+P then show the host's files |
| File > Copy Invitation | Host: copy it again |
| File > Stop Sharing or Leave | End it. A guest keeps its open tabs, as copies |
| View > Collab Panel (the people icon) | Who is there, what they look at, the invitation |
| Up, Down, Enter in the panel | Choose somebody; follow them, or stop |
| Right click on somebody | Follow, Make Read-Only or Allow Editing (host), Copy Invitation, Leave |

An invitation is one line, `wye://host:port/<room>#<secret>`. Whoever has it can join, read and
(unless made read-only) write: send it the way a password is sent. It is shown in the host's
panel and nowhere else: not in the status bar, not in a log, not on a command line.

Following somebody opens the file they are in and keeps the cursor on theirs; any key, click or
scroll ends it. Cmd+S on a guest asks the host to write the file; the dot on the tab is the
host's "unsaved". Hover, completion (Ctrl+Space, and while typing), go to definition, the
squiggles and next/previous problem work for a guest and are answered by the host's servers.

Settings, all optional:

```json
"collab": { "relay": "relay.example.org:4747", "name": "Ada", "read_only": false, "listen_port": 0 }
```

Without `relay`, the host runs a relay of its own on `listen_port` (0: any free one) and the
invitation names this machine's address: enough on one network or through a forwarded port.
`read_only` is what a new guest may do. The relay's password, if it has one, is read from the
environment variable `WYE_RELAY_PASSWORD` by the relay, the host and the guests.

Two programs without a window, built on Linux too (no graphics libraries needed):

- `wye-relay [--port N] [--bind ADDRESS] [--port-file FILE]`: the relay, port 4747 by default.
- `wye-host [--relay HOST:PORT | --listen PORT] [--name NAME] [--read-only] [--no-servers]
  [--invite-file FILE] FOLDER`: shares a folder from a machine nobody sits at, language servers
  included. This is remote development: join it from the editor. It prints the invitation once
  on its terminal, or writes it to FILE (mode 0600) instead. Ctrl+C saves what is unsaved.

## Design

- **Shape**: a star. Every guest talks to the host, through the relay; the host applies a
  guest's operations and passes them to the other guests. Buffers are the CRDT of phase 1, so
  nothing is transformed on the way: the host is a meeting point and the owner of the files, not
  an arbiter of order.
- **Layers**, bottom up: `platform/socket` (listen, accept, connect on a thread);
  `collab/crypto` (the primitives); `collab/net` (frames to the relay, the encrypted channel,
  invitations, a link that lives on its own thread); `collab/relay`; `collab/session` (the
  protocol: files, buffers, people, saving, language servers, reconnection); `collab/hosting`
  (a project on disk as a host, for `wye-host`); `app/collab.c` (the window around it). The main
  thread never waits for a socket: links hand over whole messages through a channel.
- **The relay** knows rooms, not text. A link frame is `u32 length, u8 type, payload`, at most
  64 KB. It checks the password by challenge (HMAC-SHA-256 over its nonce and the hello, keyed
  with HKDF of the password), gives a host a room named by 16 random bytes, and copies frames
  between the host and the guests of that room. A host that comes back takes its room again by
  showing a claim derived from the room's secret, which the relay saw when the room was made and
  cannot turn back into the secret. It stops reading from a sender while the receiver's queue
  holds 4 MB, drops connections that stall, stay silent 40 s or do not finish hello in 10 s,
  and forgets a room 10 minutes after its host left.
- **Encryption is end to end, host to each guest**, with nothing but the invitation's secret
  (32 random bytes) shared in advance:
  - guest to host: `"WYS1"`, ephemeral X25519 public key `e_g` (36 bytes);
  - host to guest: `e_h`, `tag_h` (64 bytes); guest to host: `tag_g` (32 bytes);
  - `transcript = SHA-256("wye collab handshake v1" || "WYS1" || e_g || e_h)`;
  - `okm = HKDF-SHA-256(salt = secret, ikm = X25519(own private, their public),
    info = "wye collab keys v1" || transcript)`, 128 bytes: the guest-to-host key, the
    host-to-guest key, the host's tag key, the guest's tag key;
  - `tag_h = HMAC-SHA-256(host tag key, "host\0" || transcript)`, `tag_g` likewise with
    `"guest"`: each proves it knows the secret before anything else is accepted;
  - then records: `u32 length`, then ChaCha20-Poly1305 over `u8 flags, bytes`, with the nonce
    4 zero bytes and a 64-bit counter per direction, and the length as associated data. A record
    carries at most 32 KB; a message is one or more records, the last flagged, 96 MB at most.
  A record that is changed, repeated, dropped or out of order fails its tag and ends the
  connection. Keys are new for every connection, so a recorded session cannot be decrypted with
  the secret alone once the ephemeral keys are gone.
  **All of it is written by hand in `collab/crypto.c` and checked against the vectors of
  RFC 7748, 8439 and 5869. Nobody has audited it.** Tags are compared in constant time; no
  other claim about timing is made. Treat it as protection against a curious relay and a
  passive network, not as a reviewed product.
- **Opening a file**: the guest asks by path; the host answers with the base text and the
  history of operations, then every new one. A guest's buffer is a replica like any other
  (numbers from 16 up; the host is 1). The host only opens paths it has published in the file
  list, which is the project's tree as the host sees it (ignore rules applied).
- **Reconnection**: a link that dies is retried after 0.5 s, doubling to 15 s, with jitter. The
  guest shows who it was with a token from its first welcome and keeps its replica. For each
  open buffer it sends the version vector of its log; the host sends the operations beyond it
  and its own vector; the guest sends what the host lacks. Edits made while cut off are in the
  log, so they travel then. Until a returning guest has asked, the host sends it nothing new for
  that buffer.
  This needed a change in `text/buffer.c`: operations are now stamped with the version of edits
  and undos only. Selections are not logged; before, every operation waited for its author's
  previous one, a lost selection included, and one lost with the connection blocked everything
  after it for good.
- **Permissions**: a read-only guest's edits are refused where they are made (an edit filter on
  its buffers; undo and redo too) and dropped by the host if they arrive anyway; it cannot save.
  Its cursor is still shown. The host changes this per guest, at any time.
- **Language servers**: a guest sends hover, definition and completion requests as an anchor in
  the buffer; the host asks its server at that place and returns plain results (text; path and
  position; items with how many bytes around the place they replace). Diagnostics are sent as
  anchors whenever they change, so they stay on the right text while both sides type.
- **Presence**: everybody reports the shared file in front of them and whom they follow; the
  host sends the list to all. Cursors are the buffers' own selection operations.
- **Untrusted input**: every length is bounded before it is used (names 63 bytes, paths 2 KB,
  100,000 files, 256 open buffers a guest, 128 connections, a file's text 64 MB). A message
  that does not parse ends that guest's connection, never the session. Nobody speaks for
  another replica: the host checks the author of every operation.

## Verification

- `tests/test_net.c`: the RFC vectors; the channel (wrong secret, a changed, repeated, reordered,
  dropped or cut record); relay frames and invitations; a project shared through a relay between
  sessions in one process; resync after a disconnection in both directions; permissions; what a
  guest may not send; wrong secret and wrong password; hover, definition, completion and
  diagnostics through the host with the scripted server; edits that do not wait for a lost
  selection. All pass under ASan+UBSan, and under TSan when run by themselves. The whole TSan
  run of `make test` reports a race inside tree-sitter in `syntax_background_parse`, in code
  this phase did not touch; it does not show when that test runs alone.
- `fuzz/fuzz_net.c`: random and shaped bytes into the frame parser, the invitation parser, both
  sides of the handshake, the record stream, and the session of a host and of a guest.
  523,978 inputs in 60 s under ASan+UBSan (`build/sanopt/fuzz_net --seconds 60`), no failures.
  `fuzz_converge` for 60 s after the change to the buffer: no failures.
- `make smoke-collab`: described above. Checked at the end: the relay hung up on both at least
  three times, all 24 lines of each are in the host's file, the second file has the guest's
  line, the guest's copy and the host's file are the same bytes, neither window printed an
  error. Passes.
- `make collab-soak DURATION=seconds`: run for 300 s with three guests. Each of the four
  made about 6,100 edits, 435 to 504 of each guest's while cut off; the relay hung up on
  everybody 11 times and the guests cut their own connections 17 to 21 times; 48 saves. The
  three files as each guest had them and as the host wrote them: all the same. Five minutes,
  not an hour.
- The panel was looked at in the screenshots the smoke takes (`host-panel.bmp`,
  `guest-panel.bmp`).
- Not verified: a build with gcc on Linux (no Linux machine here; the headless code uses POSIX
  sockets and nothing of macOS); two real networks; a relay on a public address; an hour by
  hand.

## Limits

- The cryptography is hand-written and unaudited (above).
- A relay password is checked by challenge and response: somebody who records the exchange can
  try guesses offline. Use a long random one. It keeps strangers off the relay; it protects no
  text.
- The relay sees who connects, when, to which room, and how much. A room's claim travels in the
  clear on the relay link: somebody who reads it can take the host's place at the relay, which
  ends the session, and still read nothing.
- A guest who may write is trusted like a colleague: it can edit, save, and make the host's
  server work. There is no way to remove one guest; stop sharing and share again, which makes
  a new secret.
- Language servers for a guest: hover, completion, the first definition, diagnostics. No
  signature help, references, rename, code actions, formatting, symbols; completions come
  without their extra edits (imports) and documentation. A guest does not know which characters
  ask the host's server for completions: `.`, `:` and `>` do.
- A guest's file tree is for opening files. Creating, renaming and removing are the host's.
  Search in project, the git panel, the terminal and the debugger still act on the guest's own
  folder.
- After leaving, or when the host closes a file for good, a guest's tab is a copy: Save As keeps
  it, closing it does not ask.
- Following puts the follower's cursor on the other's. It does not follow scrolling without a
  cursor movement, nor into files outside the project.
- The whole file list is sent again when it changes. `wye-host` looks at its folder every 3 s.
- A host that restarts is a new session: guests must join again with the new invitation.
- Not to be combined with `--host`, `--join` or `--demo-peer` on the same file (phase 6's test
  of one shared buffer): a buffer has one listener.
