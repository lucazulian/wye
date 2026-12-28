# Voice input

Wye can take what you say as text to type (dictation) or as a command ("go to line 42",
"open main.c", "save"). Speech is turned into text by Whisper: by default a `whisper-server`
running on your own machine, so the audio never leaves it. A service that speaks OpenAI's
transcription API can be used instead.

![A sentence dictated into a file, and Dictating in the status bar](screenshots/voice-input.png)

Voice input is **off by default**. Keys are written for macOS. On Linux, Cmd is Control.

## Turning it on

1. Set `"voice": { "enabled": true }` in your own `settings.json` (see [settings.md](settings.md)).
   A project's settings cannot turn it on.
2. Press Ctrl+Alt+D and speak. The first time, Wye says what it has to get and how large it is,
   and asks before doing it: the model (148 MB for the default, `base`) and, when it is not
   installed, `whisper-server` (see below).

### Where whisper-server comes from

Wye runs whisper.cpp's `whisper-server`. It uses the first of these that there is:

| Where | When |
| --- | --- |
| `server_path` | When the setting names one |
| `voice/whisper-b5907/` in the data folder | Wye got it before |
| The `PATH`, or the folders tools are usually in | Installed by hand: `brew install whisper.cpp` on macOS, a package or a build of your own on Linux |
| A download (Linux x86-64 and ARM64) | whisper.cpp's own release build, 10 or 5 MB |
| A build from source (macOS) | whisper.cpp's source (10 MB) compiled with `cmake`, about a minute; needs `cmake` and the Xcode Command Line Tools |

The last two happen only after you agree, and only while `download` is on. When none of them is
possible (no `cmake`), Wye offers to run `brew install whisper.cpp` in a terminal of the dock,
when Homebrew is installed; start dictating again once it is done.

On macOS the system asks once whether Wye may use the microphone. The question names the
application that started Wye: Wye itself when it runs as `Wye.app`, your terminal when it runs
from one. The microphone is open only while Wye records, and the status bar says so in red. A
hidden window (`--hidden`, the scripted checks) never opens it.

### Choosing the microphone

By default Wye records from the system's default input, the one chosen in System Settings >
Sound > Input, and follows it when it changes. To record from another device, such as an
external microphone while the Mac's own stays the system default, choose it from the list:
click the status bar segment, then **Microphone: …** (it names the device in use), or Edit >
Voice > Choose Microphone…, or `voice-choose-microphone` from the command palette. The list has
System Default first, then every recording device connected now, the one in use marked
"(in use)". A choice made during a recording takes effect at once, and the recording goes on.

The choice is kept in `voice/choices.json` in Wye's data folder, so it survives a restart,
and it holds until you choose again or change the `"microphone"` setting. A chosen device that
is not connected when you record (an unplugged USB microphone) is not an error: the default
microphone records instead, and the status line says so.

### Choosing the language

With `"language": "auto"`, the default, Whisper guesses the language from the first seconds of
each recording. On short recordings, or with names of code in English, it often guesses
English, and Italian then comes out badly. Name the language you speak instead: click the
status bar segment, then **Language: …**, or Edit > Voice > Choose Language…
(`voice-choose-language`). The list has Automatic, then about twenty common languages; the
`"language"` setting takes any code Whisper knows. The choice applies from the next
recording, without restarting the server, and is kept beside the microphone's, holding until
you choose again or change the `"language"` setting.

The models whose names end in `.en` know only English: with one of them, choosing another
language is refused by the model, and the status line says so. For dictation in another
language than English, `"model": "small"` is much better than the default `"base"`, and
`"large-v3-turbo-q5_0"` better still. `"models"` gives a language its own model (see
[Models](#models)).

Every download (the model, whisper.cpp's release build or its source) is checked against a
SHA-256 sum pinned in Wye and deleted when it does not match; nothing is unpacked or built from
it before. A download that is interrupted resumes next
time. The data folder is `$WYE_DATA_DIR`, else `$WYE_CONFIG_DIR/data`, else `$XDG_DATA_HOME/wye`,
else `~/.local/share/wye`.

| Path | What it holds |
| --- | --- |
| `voice/models/` | The downloaded Whisper models |
| `voice/whisper-b5907/` | The `whisper-server` Wye downloaded or built |
| `voice/whisper-build.log` | What `cmake` and the compilers printed during the last build |
| `voice/whisper-server.log` | What the server printed the last time it ran |

## Models

| `model` | Download | Notes |
| --- | --- | --- |
| `tiny` | 78 MB | The fastest; makes mistakes |
| `base` (default) | 148 MB | Quick, good enough for short commands; every language |
| `base.en` | 148 MB | English only, better at it than `base` |
| `small` | 488 MB | Good dictation in most languages |
| `small.en` | 488 MB | English only |
| `large-v3-turbo-q5_0` | 574 MB | The most accurate; wants a GPU or Apple silicon |

`model_path` names a ggml model file of your own instead (any file whisper.cpp reads), for
every language.

### A model for each language

`"models"` gives some languages a model of their own, used when that language is the one
spoken (from the `"language"` setting or Choose Language…). Every other language, and
`"auto"`, uses `"model"`:

```jsonc
"voice": {
    "model": "base",                       // English, Automatic and any other language
    "models": { "it": "large-v3-turbo-q5_0" }
}
```

With Italian chosen, the next recording starts whisper-server again with the Italian model;
choosing a language whose model is the one running does not. A model that is not there yet is
downloaded after asking, as the first one was. Each model loaded takes its size in memory again
while it runs: only one runs at a time.

### Speaking more than one language

If you dictate sometimes in one language and sometimes in another, leave `"language"` out (it
is `"auto"` by default) and pick the language from the list before you dictate: Language: …
in the status bar segment's menu, or Edit > Voice > Choose Language…. The choice is not reset
after a dictation: it stays until you choose again, across restarts too. Automatic still works,
but on short recordings Whisper may guess the wrong language.

Two ways to set the models:

```jsonc
// One model for every language: switching language never restarts the server.
"voice": {
    "enabled": true,
    "model": "large-v3-turbo-q5_0"
}
```

```jsonc
// The most accurate model for Italian, a lighter one for English and the rest. Switching
// between Italian and English restarts the server with the other model, which takes a few
// seconds before the first dictation after the switch.
"voice": {
    "enabled": true,
    "model": "small",
    "models": { "it": "large-v3-turbo-q5_0" }
}
```

## Using it

### Dictation and commands

- **Dictation** (Ctrl+Alt+D): what you say is typed where the keyboard is: the editor, a field
  of the picker or the find bar, the agent panel's message box, the terminal. It is one edit,
  undone with Cmd+Z like any typing.
  - Say "new line" or "a capo" for a line break, "new paragraph" or "nuovo paragrafo" for two.
  - A space is put in front of the text when it would otherwise run into the word before.
  - What Whisper writes for what is not speech (`[BLANK_AUDIO]`, `(music)`) is left out.
- **Commands** (Ctrl+Alt+C): what you say is read as one of the phrases below, in English or in
  Italian, or as the name of an action said as words ("toggle soft wrap" runs
  `toggle-soft-wrap`).

Recording ends by itself after `silence_ms` of silence following speech, or when you press the
shortcut again, or Enter. Escape drops it. Hold the shortcut while you speak and let go when you
are done (push-to-talk): held for 0.4 s or longer, letting go ends the recording. Pressing the
other shortcut while recording keeps the same recording, read the other way.

A recording with no speech in it is not sent. Neither is one that stays silent for 10 seconds,
which then ends by itself. A recording lasts at most `max_seconds`.

### Spoken commands

Words after a phrase are taken as you said them, without the final full stop or quotes around
them, so "Open main.c." opens `main.c`. Numbers can be said in digits or in words, in English or
in Italian ("forty two", "quarantadue").

| Say | Or | Does |
| --- | --- | --- |
| "go to line N", "line N" | "vai alla riga N", "riga N" | `go-to-line` to line N |
| "open NAME", "open file NAME" | "apri NAME", "apri il file NAME" | `find-file` with NAME, the first match opened |
| "go to symbol NAME" | "vai al simbolo NAME" | `go-to-symbol` with NAME, the first match chosen |
| "find TEXT", "search for TEXT" | "cerca TEXT" | `find` with TEXT in the find bar |
| "find in project TEXT", "search project for TEXT" | "cerca nel progetto TEXT" | `find-in-project`, then searches |
| "run command TEXT", "command TEXT" | "esegui comando TEXT", "comando TEXT" | The command palette with TEXT, the first match run |
| "type TEXT", "write TEXT" | "scrivi TEXT", "digita TEXT" | Types TEXT, as dictation would |
| "ask TEXT", "ask the agent TEXT" | "chiedi TEXT", "chiedi all'agente TEXT" | Sends TEXT to the agent panel |
| "save", "save all" | "salva", "salva tutto" | `save`, `save-all` |
| "undo", "redo" | "annulla", "ripeti" | `undo`, `redo` |
| "copy", "cut", "paste", "select all" | "copia", "taglia", "incolla", "seleziona tutto" | The same actions |
| "close tab", "close" | "chiudi", "chiudi scheda" | `close-tab` |
| "new file", "new terminal" | "nuovo file", "nuovo terminale" | `new-file`, `new-terminal` |
| "format", "format document" | "formatta" | `format-document` |
| "comment", "toggle comment" | "commenta" | `toggle-comment` |
| "go to definition", "find references", "rename" | "vai alla definizione", "trova riferimenti", "rinomina" | The language server's |
| "next tab", "previous tab", "go back" | "scheda successiva", "scheda precedente", "torna indietro" | `next-tab`, `previous-tab`, `go-back` |
| "terminal", "file tree", "split right" | "terminale", "albero dei file", "dividi a destra" | `toggle-terminal`, `toggle-file-tree`, `split-right` |
| "delete line", "duplicate line" | "cancella riga", "duplica riga" | `delete-line`, `duplicate-line-down` |
| "next problem", "next error" | "prossimo errore" | `next-problem` |
| "go to top", "go to bottom" | "vai all'inizio", "vai alla fine" | `move-document-start`, `move-document-end` |
| "command palette", "agent panel", "git panel" | "pannello agente", "pannello git" | The same panels |

"Please" and "per favore" at either end are ignored. Your own phrases, in `commands`, are looked
at before these. What matches nothing goes to `fallback`: by default the command palette opens
with the words typed in it, so you can pick.

### Keys

| Key | Action | What it does |
| --- | --- | --- |
| Ctrl+Alt+D | `voice-dictate` | Start dictating; again, stop and type. Held: push-to-talk |
| Ctrl+Alt+C | `voice-command` | Start a spoken command; again, stop and run it. Held: push-to-talk |
| Enter | `voice-stop` | While recording (keymap context `voice`): stop and transcribe |
| Escape | `voice-cancel` | While recording (keymap context `voice`): drop the recording |

### Actions and menus

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `voice-dictate` | Ctrl+Alt+D | Edit > Voice > Dictate | Dictate, or stop dictating |
| `voice-command` | Ctrl+Alt+C | Edit > Voice > Voice Command | Give a spoken command, or stop |
| `voice-stop` | Enter while recording | Edit > Voice > Stop and Transcribe | End the recording and send it |
| `voice-cancel` | Escape while recording | Edit > Voice > Cancel Recording | Drop the recording, or the transcription under way |
| `voice-restart` | | Edit > Voice > Restart the Voice Server | Start `whisper-server` again |
| `voice-delete-models` | | Edit > Voice > Delete Downloaded Voice Models… | Delete every downloaded Whisper model (asks first) |
| `voice-choose-microphone` | | Edit > Voice > Choose Microphone…; Microphone: … in the status bar menu | Choose the recording device from a list |
| `voice-choose-language` | | Edit > Voice > Choose Language…; Language: … in the status bar menu | Choose the language spoken from a list |
| `voice-menu` | | Click on the status bar segment | Open the menu below |

### The status bar

While voice input is on, a segment on the right of the status bar says what it is doing: a
microphone icon when idle (its tooltip is Voice Input), `Dictating 0:04` or `Listening 0:04` in
red while recording, `Transcribing...`, `Voice: downloading 42%`, `Voice: starting`, and
`Voice: failed` in red, with the reason in the status line. Clicking it opens a menu: Dictate (or Stop and Transcribe),
Voice Command, Cancel Recording, Microphone: (the device in use)…, Language: (the language
in use)…, Restart the Voice Server,
Delete Downloaded Voice Models….

## Settings

All keys are optional, under `"voice"` in your own `settings.json`.

```jsonc
{
    "voice": {
        // Turn voice input on. Default: false.
        "enabled": false,
        // "whisper" (default): a whisper-server Wye starts on this machine.
        // "api": a service that speaks OpenAI's /v1/audio/transcriptions (see api_url).
        "engine": "whisper",
        // The Whisper model: "tiny", "base" (default), "base.en", "small", "small.en",
        // "large-v3-turbo-q5_0".
        "model": "base",
        // The language spoken: "auto" (default) or a code of two or three letters ("en", "it").
        // A language chosen from the list (Choose Language…) wins until this setting changes.
        "language": "auto",
        // A model for some languages, instead of "model" when that language is spoken:
        // "code": "model name", at most 16. Default: {}.
        "models": { "it": "large-v3-turbo-q5_0" },
        // false: never download nor build; use only a model already in the data folder and a
        // whisper-server already there. Default: true.
        "download": true,
        // whisper-server to run. Default: "" (the one Wye got, else the PATH and the usual
        // folders, else downloaded on Linux or built from source on macOS, after asking).
        "server_path": "",
        // A ggml model file of your own, instead of "model". Default: "".
        "model_path": "",
        // With "engine": "api": the full address of the transcription endpoint. https://, or
        // http:// only on this machine (127.x.x.x, localhost, ::1). Default: "".
        "api_url": "",
        // With "engine": "api": the model name sent. Default: "whisper-1".
        "api_model": "whisper-1",
        // With "engine": "api": the environment variable that holds the key, sent as
        // "Authorization: Bearer". Default: "" (no key sent).
        "api_key_env": "",
        // Silence after speech that ends a recording, in ms, 0..10000 (clamped).
        // 0: a recording ends only when you stop it. Default: 1200.
        "silence_ms": 1200,
        // The longest recording, in seconds, 5..600 (clamped). Default: 60.
        "max_seconds": 60,
        // What a spoken command that matches nothing does: "palette" (default, the command
        // palette with the words typed in it), "agent" (sent to the agent panel) or "none".
        "fallback": "palette",
        // Send the names near the cursor (identifiers with "_" or capitals inside) with the
        // audio, so that Whisper spells them as the code does. Default: true.
        "vocabulary": true,
        // The recording device, by the name the system shows for it, such as "MacBook Pro
        // Microphone" or "USB Audio Device". "" (default): the system's default input. A
        // device chosen from the list (Choose Microphone…) wins until this setting changes.
        "microphone": "",
        // Phrases of your own, looked at before the built-in ones: "phrase": "action".
        // "{text}" at the end takes the words that follow, typed after the action runs.
        // Default: {}.
        "commands": {
            // "build it": "run-last-task",
            // "note {text}": "agent-panel",
        },
    },
}
```

A setting that is wrong (an unknown `engine`, `model` or `fallback`, a `language` that is not a
code, `"engine": "api"` without an `api_url`, an `api_url` over plain http to another machine)
turns voice input off, and the status bar says why.

With `"engine": "api"`, the audio is sent to that address. Run Wye with the key in the
environment, for example through the 1Password CLI:

```sh
op run --env-file=.env.tpl -- build/release/wye .
```

where `.env.tpl` holds `OPENAI_API_KEY=op://Company/OpenAI/api-key` and the settings say
`"api_key_env": "OPENAI_API_KEY"`.

## How it works

- **Recording**: the chosen microphone, or the system's default, converted by SDL to 16-bit mono at 16 kHz. Wye tells
  speech from the room by its loudness against the quietest of the last few seconds, so a fan
  heard from the start is not taken for speech. Only the part with speech in it, with 0.3 s
  around it, is sent.
- **The server**: `whisper-server -m MODEL --host 127.0.0.1 --port PORT -l LANGUAGE`, on a port
  that was free, started the first time you record and stopped when the window closes. It is
  asked for `/health` until its model is loaded. A server that stops is started again; after
  three restarts in three minutes Wye gives up and names the log.
- **The request**: the audio as a WAV file, with the language, `"temperature": 0` and, when
  `vocabulary` is on, a hint such as `Names: buf_insert, AnchorSet.`. Nothing of the file but
  those names is sent. An answer is waited for up to two minutes.
- **What comes back** is only ever text: typed as you would type it, or read as one of the
  phrases. A command runs a named action, the same one a key or a menu runs.

## Limits

- The text arrives when you stop speaking, not word by word as you speak.
- On macOS without `cmake`, `whisper-server` has to be installed by hand (Homebrew, offered).
  On systems other than macOS and Linux x86-64 and ARM64, too.
- A `whisper-server` installed by hand is used as it is: its version is whatever was installed.
- Devices are known by name: two devices with the same name cannot be told apart, and the
  first one is used. The list is read when it opens; a device plugged in while it is open
  appears the next time.
- There is no level meter to check that the chosen microphone hears you.
- Each window starts its own server, with its own copy of the model in memory.
- Dictation types where the keyboard is when the text arrives. If you move the cursor or the
  focus while it is being transcribed, it goes there.
- Code is best dictated as words or described to the agent ("ask ..."): symbols spoken one by
  one ("open parenthesis") are typed as words.
