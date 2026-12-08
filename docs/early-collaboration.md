# Early collaboration smoke test

[PROMPT.md](PROMPT.md) asks for this right after phase 4: two Wye instances on the same machine,
connected by a socket with no server, to exercise the CRDT between real processes long before
phase 11. It was skipped at the time and added together with phase 6.

```sh
build/release/wye --host /tmp/wye.sock notes.txt     # shares the file it opens
build/release/wye --join /tmp/wye.sock               # edits it from another window
```

Both windows edit the same text, each with its own undo, and show the other's cursor and
selection in color. The host's file is the one on disk. The guest can keep a copy with Save As.

**How it works** (`src/collab/share.c`). The host listens on a Unix socket only its user can
open. A guest receives the document's original text and its whole history of operations,
rebuilds the buffer under a replica number of its own, and from then on every operation goes
across as it is made, in the binary format of phase 1. Nothing is merged or locked: the CRDT
does it.

**Verified**

- A unit test connects two buffers through a real socket and makes 600 random edits, undos and
  redos on both sides, delivered at random moments. The texts must match. Then the guest
  leaves and another joins.
- `make smoke-share` runs two instances of the application that type at the same time, and
  compares the files they save.

**Left to phase 11**: anything beyond one machine and one guest at a time, encryption,
reconnection, sharing a project, permissions.
