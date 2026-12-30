# Collaboration

Wye lets several people edit the same files at the same time. One person, the host, shares a
project folder. The others, the guests, join it from their own Wye: they see the host's files,
open them, type in them, see each other's cursors and can follow each other. The files, saving
and the language servers stay on the host's machine.

![A shared project seen by its host: the invitation, the two people, and the guest's selection in the file](screenshots/collaboration.png)

There are two ways to share:

- **A project over the network**: the normal way, described in most of this page. It goes
  through a relay, is encrypted end to end, survives lost connections, and supports read-only
  guests.
- **One file between two windows on the same machine** (`--host` / `--join`): a simpler, older
  mechanism, mostly useful for trying things out. See
  [One file on one machine](#one-file-on-one-machine).

Keys are written for macOS. On Linux, Cmd is Control.

## Using it

### Sharing a project

1. Open a folder (File > Open Folder…).
2. Choose **File > Share Project…**.
3. Wye starts the session, opens the Collab panel and copies the invitation to the clipboard.
4. Send the invitation to the people you want to invite.

The invitation stays visible in the Collab panel while you share. **File > Copy Invitation**
copies it again.

### Joining

1. Choose **File > Join…**.
2. Paste the invitation into the field and press Enter.

The file tree and Go to File (Cmd+P) then list the host's files. Opening one asks the host for
it. Your own folder comes back in the tree when you leave.

### The invitation

An invitation is one line:

```
wye://HOST:PORT/ROOM#SECRET
```

- `HOST:PORT` is the relay (or the host's own address when there is no relay).
- `ROOM` is 16 random bytes in hexadecimal, chosen when sharing starts.
- `SECRET` is 32 random bytes in hexadecimal, the key everything else is derived from.

Whoever has the invitation can join, read every shared file and, unless guests are read-only,
edit and save them. Send it the way you would send a password. Wye shows it only in the host's
Collab panel and puts it on the clipboard; it is not written to the status bar or a log.

Each time you share, a new room and secret are made. To shut somebody out, stop sharing and
share again: the old invitation no longer works.

### Ending a session

**File > Stop Sharing or Leave** ends it. On the host, the guests are disconnected. On a guest,
the tabs of shared files stay open as copies: Save As keeps one, closing one does not ask.

### Actions, keys and menus

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `collab-share-project` | | File > Share Project… | Share the open folder and copy the invitation |
| `collab-join` | | File > Join… | Ask for an invitation and join |
| `collab-copy-invitation` | | File > Copy Invitation | Host only: copy the invitation again |
| `collab-leave` | | File > Stop Sharing or Leave | End the session |
| `collab-panel` | | View > Collab Panel | Show or hide the Collab panel |
| `collab-follow` | Enter (in the panel) | Panel context menu: Follow, Stop Following | Follow the selected person, or stop |
| `collab-toggle-read-only` | | Panel context menu: Make Read-Only, Allow Editing | Host only: change what the selected guest may do |
| `collab-next-person` | Down (in the panel) | | Select the next person |
| `collab-previous-person` | Up (in the panel) | | Select the previous person |

The Collab panel also has a people icon in the status bar. Right-clicking in the panel opens a
menu with the actions that apply: Follow or Stop Following, Make Read-Only or Allow Editing
(host), Copy Invitation (host), Stop Sharing or Leave; when there is no session, Share Project…
and Join….

### The Collab panel

When nothing is shared, the panel has two buttons: Share Project and Join….

During a session it shows:

- whether you are the host ("Sharing this project") or a guest ("In a shared project");
- the state of the connection: connected, connecting, or offline and trying again, with the
  reason;
- for a read-only guest: "The host lets you read, not edit.";
- for the host: the invitation and a Copy Invitation button;
- the people, each with tags: `(you)`, `host`, `read-only`, `away` (disconnected), `following`;
  and under each name the shared file they are looking at, or whom they follow;
- a Stop Sharing (host) or Leave (guest) button.

### Following somebody

Select a person and press Enter, or right-click them and choose Follow. Wye opens the file they
are in and keeps your cursor on theirs. Any key, click or scroll stops following. Following also
stops when they leave.

### What a guest can do

- Open, edit and save the host's files. Cmd+S on a guest asks the host to write the file. The
  dot on the tab shows the host's unsaved state. A save the host refuses says why in the
  guest's status bar ("not saved: ..."): the file's encoding cannot write a character of the
  text, the file cannot be written, or it changed on disk since the host read it (see
  [A file changed on disk](#a-file-changed-on-disk)).
- Use the host's language servers: hover, completion (Ctrl+Space, and while typing), go to
  definition, and the diagnostics (squiggles, next and previous problem).
- See every other person's cursor and selection in their own color.

A guest cannot create, rename or delete files in the shared project. Project search, the git
panel, the terminal and the debugger still act on the guest's own folder, not the host's.

### Read-only guests

A read-only guest can open and read files and its cursor is still shown, but its edits, undo and
redo are refused, and it cannot save. The host decides:

- for every new guest, with the `collab.read_only` setting (or `--read-only` for `wye-host`);
- for one guest at any time, with Make Read-Only or Allow Editing in the panel's context menu.

### Remote cursors

Other people's cursors and selections are drawn in six colors taken from the theme, `remote0`
to `remote5` (see [themes.md](themes.md)).

## Settings

All keys are optional. They are read from `settings.json` in the configuration folder (see
[settings.md](settings.md)).

```jsonc
{
    "collab": {
        // The relay to go through, as "host:port". Default: "" (none). Without a relay the
        // host runs a small relay of its own, and the invitation names this machine's address.
        "relay": "relay.example.com:4747",
        // Your name, as the others see it. At most 63 bytes.
        // Default: the USER environment variable, else "someone".
        "name": "Ada",
        // Whether new guests may only read. Default: false.
        "read_only": false,
        // Without "relay": the port the host's own relay listens on, 1..65535.
        // Default: 0, any free port. A value outside 1..65535 also means any free port.
        "listen_port": 0,
    },
}
```

Remote cursor colors are theme colors (`remote0`..`remote5`), set in a theme or in
`theme_overrides`.

## Without a relay, with a relay

**Without `relay`**, the host's Wye listens on `listen_port` (any free port when 0) and the
invitation names the host machine's address. This is enough on one network, or through a port
forwarded on the router. This built-in relay serves this one session and has no password.

**With `relay`**, the host and the guests all connect out to a relay, so two machines behind
routers can reach each other. Run one with `wye-relay` on a machine both can reach.

## The relay: `wye-relay`

```sh
wye-relay [--port N] [--bind ADDRESS] [--port-file FILE]
```

| Flag | Meaning |
| --- | --- |
| `--port N` | The port to listen on. Default: 4747. 0 picks a free port |
| `--bind ADDRESS` | The address to listen on. Default: all addresses |
| `--port-file FILE` | Write the port actually used to FILE (useful with `--port 0`) |

It prints `wye-relay: listening on port N` (and `, with a password` when one is set) and runs
until Ctrl+C or SIGTERM.

The relay knows rooms, not text: it copies encrypted bytes between the host and the guests of a
room and cannot read them. It drops connections that are silent for 60 seconds, that take
nothing of what is queued for them for 30 seconds, or that do not finish their greeting in 10
seconds, and forgets a room 10 minutes after its host left. Wye, for its part, gives up on a
relay it has not heard for 40 seconds (it sends a ping every 10) and connects again.

`wye-relay` needs no graphics libraries and builds on Linux too. There is no TLS on the relay
connection itself; what travels over it is encrypted by the hosts and guests (see
[Encryption](#encryption)).

### A relay password

A relay can ask for a password, so that strangers cannot use it. The password is read from the
environment variable `WYE_RELAY_PASSWORD`, never from the command line or the settings: by the
relay, by the host and by every guest. Set the same value everywhere. With the 1Password CLI:

```sh
# .env.tpl, which holds a reference, not the password:
WYE_RELAY_PASSWORD=op://Company/Wye relay/password
```

```sh
op run --env-file=.env.tpl -- wye-relay --port 4747
op run --env-file=.env.tpl -- wye .
```

The password keeps strangers off the relay. It does not protect the text: the invitation's
secret does that.

## Hosting without a window: `wye-host`

`wye-host` shares a folder from a machine nobody sits at, language servers included. Guests join
it from their editor. File > Open Remote Project… does the same over ssh or `docker exec`
without a relay or an invitation to pass around: see [Remote development](remote-development.md).

```sh
wye-host [--relay HOST:PORT | --listen PORT] [--name NAME] [--read-only] [--no-servers]
         [--invite-file FILE] FOLDER
```

| Flag | Meaning |
| --- | --- |
| `--relay HOST:PORT` | Go through this relay |
| `--listen PORT` | Without a relay: listen on this port (default 0, any free one) |
| `--name NAME` | The host's name in the panel. Default: `host` |
| `--read-only` | New guests may only read |
| `--no-servers` | Do not start language servers |
| `--invite-file FILE` | Write the invitation to FILE (readable by you only) instead of printing it |

It prints the invitation once, then a line each time the number of guests changes. It checks the
folder for new and removed files every 3 seconds. On Ctrl+C it saves the files guests changed
and did not save, then exits. The relay password, if any, comes from `WYE_RELAY_PASSWORD`.

### A file changed on disk

`wye-host` looks at the files it has open once a second. A file changed by a build, by git or
by another program is read again when nobody has unsaved changes in it. When somebody has, the
text of the guests stays as it is, and the file is not written over:

- a guest's save is refused with "not saved: the file changed on disk since it was read". The
  file on disk and the text in the editors are both kept. Undoing the unsaved changes lets the
  host read the file again; nothing asks a guest which of the two to keep;
- when `wye-host` ends, a file it cannot save (changed on disk meanwhile, not writable, or in
  an encoding that cannot write a character of the text) is left as it is on disk. Its text is
  kept in the configuration folder of the machine `wye-host` runs on, as
  [hot exit](hot-exit.md) keeps unsaved texts: a Wye that opens the folder there shows it in a
  tab, with its unsaved changes, and tells that the file changed on disk. `wye-host` prints
  one line for each such file, and where the texts are.

`wye-host` says "saved N files" only of files it wrote. It exits with status 1 when a file
with unsaved changes was not written, whether or not its text could be kept, and with 0 when
everything was saved. A text is not kept when one is kept for the same file already, or when
it is over 32 MB: that file is then told as "not saved, and the text could not be kept".

## Reconnection

A connection that drops is tried again after 0.5 seconds, then after waits that double up to
15 seconds. The panel shows "offline, trying again". Edits made while cut off are kept, and are
exchanged when the connection is back, in both directions. Nothing has to be done by hand.

A host that quits or restarts ends the session: guests must join again with the new invitation.

## Encryption

Everything between the host and each guest is encrypted end to end. The relay passes it on but
cannot read it.

- The only thing shared in advance is the invitation's secret.
- Each connection starts with a key exchange (X25519) and both sides prove that they know the
  secret before anything else is accepted. A wrong secret is refused.
- Messages are then sealed with ChaCha20-Poly1305, with keys derived by HKDF-SHA-256 and new for
  every connection. A message that is changed, repeated, dropped or reordered ends the
  connection.
- Because keys are new for every connection, a recorded session cannot be decrypted later with
  the secret alone.

All of this is written by hand in Wye and checked against the published test vectors (RFC 7748,
8439 and 5869). **Nobody has audited it.** Treat it as protection against a curious relay and a
passive network, not as a reviewed product.

What the relay can see: who connects, when, to which room and how much data. A room's claim (the
proof a returning host shows) travels without encryption on the relay link: somebody who reads
it can take the host's place at the relay, which ends the session, but still reads nothing.

## Trust and safety

- A guest who may edit is trusted like a colleague: it can change and save the host's files,
  and its requests make the host's language servers work.
- The host only serves the files it lists, which is the project's tree as the host sees it, with
  the ignore rules applied.
- Everything a guest sends is checked and bounded (names, paths, sizes, counts). A message that
  does not parse ends that guest's connection, not the session. The host checks the author of
  every edit, so nobody can type in another person's name.
- Language servers on the host follow the host's own trust rules (see
  [language-servers.md](language-servers.md)).

## One file on one machine

Two Wye windows on the same machine can share one file through a Unix socket, with no relay and
no network:

```sh
wye --host /tmp/wye.sock notes.txt   # shares the file it opens
wye --join /tmp/wye.sock             # edits it from another window
```

| Flag | Meaning |
| --- | --- |
| `--host SOCKET` | Share the file this window opens with another Wye on this machine |
| `--join SOCKET` | Edit the file another Wye shares at SOCKET |

Only your own user can connect to the socket. Each side has its own undo and sees the other's
cursor. The host's file is the one on disk; the guest can keep a copy with Save As. One guest at
a time; there is no encryption and no reconnection. Do not combine it with Share Project on the
same file.

## Environment variables

| Variable | Used by | Meaning |
| --- | --- | --- |
| `WYE_RELAY_PASSWORD` | `wye`, `wye-relay`, `wye-host` | The relay's password |
| `WYE_COLLAB_INVITE_FILE` | `wye` (host) | When set, Share Project and Copy Invitation write the invitation to this file (mode 0600) instead of the clipboard. Meant for scripts and tests |
| `USER` | `wye` | The default `collab.name` |

## Limits

- The cryptography is hand-written and unaudited.
- A relay password is checked by challenge and response: somebody who records the exchange can
  try guesses offline. Use a long random one.
- When the host shares without a relay, the built-in relay has no password. Leave
  `WYE_RELAY_PASSWORD` unset on the host and the guests in that case, or the connection is
  refused.
- One guest cannot be removed on its own: stop sharing and share again.
- Language servers for a guest: hover, completion, the first definition and diagnostics only. No
  signature help, references, rename, code actions, formatting or symbols. Completions come
  without extra edits (such as imports) or documentation. A guest's completion is triggered by
  `.`, `:` and `>`, whatever the language.
- Guests cannot create, rename or delete files. Search, git, terminal and debugger act on the
  guest's own folder.
- Following moves your cursor to theirs; it does not follow scrolling alone, or files outside
  the project.
- The whole file list is sent again when it changes.
- A host that restarts is a new session.
- A guest cannot write over a file that changed on disk under unsaved changes, nor read it
  again without undoing them: only the person at the host, or the Wye that opens the folder
  after `wye-host` ended, chooses between the two texts.
- `--host` / `--join` share one file between two windows of one machine only.
- Tested between processes on one machine (127.0.0.1); not across two real networks.
