# Phase 12b: Voice input

Speech as input: what is said is typed where the keyboard is (dictation), or read as a command
that runs one of Wye's named actions. Speech is turned into text by Whisper, by default a
`whisper-server` (whisper.cpp) that Wye runs on the machine, so the audio does not leave it. It
is not one of the phases of [PROMPT.md](PROMPT.md): it sits beside edit predictions (12a),
whose downloads it reuses. The page for the person using it is
[documentation/voice-input.md](../documentation/voice-input.md).

**Exit criteria**:

| Criterion | State |
| --- | --- |
| Off unless the person's own settings turn it on; a project cannot | **Met**: `voice_configure` reads only the configuration folder's `settings.json`, as edit predictions do; `voice_settings_defaults`. |
| A dictation is typed at the cursor as one edit | **Met with the scripted server**: `make smoke-voice` checks the file afterwards. |
| "go to line N", "delete line", "save" run their actions, in English and in Italian | **Met with the scripted server** (`make smoke-voice`) and `voice_command_builtin_phrases`. |
| What matches no command is not lost | **Met**: it goes to the command palette (or the agent); `make smoke-voice`. |
| The audio stays on the machine with the default settings | **Met by design**: the server listens on 127.0.0.1 and the only download is the model, checked against a pinned SHA-256. `"engine": "api"` must be chosen, and plain http is refused unless it is local. |
| The microphone is open only while recording, never for a hidden window | **Met by design**: `window_audio_open` refuses a hidden window; the device is closed when the recording ends. Not shown on a real machine. |
| A real model transcribes real speech | **Shown with synthetic speech** (macOS `say`, Italian and English): the hidden editor, with Homebrew's `whisper-server` 1.9.6 and the `tiny` model it downloaded after asking, went to line 42 on "Vai alla riga 42" and typed a dictated sentence there. A `whisper-server` Wye built from source answered the same. |
| Without whisper-server installed, Wye gets it after asking | **Shown on macOS**: the real source downloaded, checked and built with `cmake` (37 s on an M3 Pro), then transcribing. The Linux release builds were checked for their sums and contents, not run. |
| The same from a real microphone | **Not shown**: no recording from a microphone was made where this was built. |
| `make test`, `make smoke-voice` pass, `fuzz_voice` for 30 s | See Verification. |

## Using it

| Key | Action | Menu | What it does |
| --- | --- | --- | --- |
| Ctrl+Alt+D | `voice-dictate` | Edit > Voice > Dictate | Start dictating; again, stop and type. Held: push-to-talk |
| Ctrl+Alt+C | `voice-command` | Edit > Voice > Voice Command | Start a spoken command; again, stop and run it. Held: push-to-talk |
| Enter while recording | `voice-stop` | Edit > Voice > Stop and Transcribe | End the recording and send it |
| Escape while recording | `voice-cancel` | Edit > Voice > Cancel Recording | Drop the recording, or the transcription under way |
| | `voice-restart` | Edit > Voice > Restart the Voice Server | Start `whisper-server` again |
| | `voice-delete-models` | Edit > Voice > Delete Downloaded Voice Models… | Delete the Whisper models (asks first) |
| | `voice-menu` | the status bar segment | Its menu |

Enter and Escape are the keymap context `voice`, looked at while a recording is under way,
after the completion menu and the ghost text and before an edit prediction. The settings are
under `"voice"`; every key, with its default and range, is in
[settings.example.jsonc](settings.example.jsonc) and on the user page.

## Design

- **Headless and drawn.** `src/voice` (library `wye_voice`) holds everything that can be tested
  without a window: the settings and the table of models (`settings.c`), WAV files and the
  listener (`audio.c`), the request and its answer (`transcribe.c`), commands, dictation and
  the vocabulary hint (`command.c`), and `whisper-server` (`server.c`). `src/app/voice.c` records,
  decides what to do with the text, and draws the status bar segment. The microphone is three
  functions of `platform/window.h`, in `window_sdl.c`: SDL3 opens the default recording device
  and converts whatever it gives to 16-bit mono at 16 kHz.
- **The listener** cuts the audio into 20 ms frames and calls a frame speech when its RMS is
  above 500 and three times the background. The background is the quietest the frames have been
  lately: it follows a drop at once and rises by 1% a frame, so a steady noise becomes the
  background in a few seconds while the pauses between words keep it low, and it starts as a
  quiet room so that speech from the first frame (push-to-talk) is heard. What was taken for
  speech before the background was known, and turns out no louder than it, is forgotten. A
  recording ends after 100 ms of speech and `silence_ms` of silence, after `max_seconds`, or
  after 10 s with no speech (then nothing is sent). Only the speech and 300 ms around it go to
  the server, which keeps Whisper from inventing words in silence.
- **The server** is a child of the window, in its own process group, started the first time a
  recording begins: `whisper-server -m MODEL --host 127.0.0.1 --port PORT -l LANGUAGE`, with a
  port that `bind` just found free. `/health` is asked until it says 200 (a 404 from a server
  too old to have it also counts, as those only listen once loaded). A request that gets no
  answer at all makes the thread look at the server and start it again when it is gone; three
  restarts in three minutes and it gives up, naming the log. Unlike `llama-server`, it is not
  shared between windows: models are small and a child is simpler to stop. The model is
  downloaded with `predict_fetch` (resume, free space, pinned SHA-256), after the person agreed
  to the size.
- **Getting whisper-server**, in this order: `server_path`; one Wye got before, in
  `<data>/voice/whisper-b5907`; one on the PATH or in the usual folders (Homebrew's); then, with
  `download` on and after asking, whisper.cpp's release build for the machine (it publishes them
  for Linux x86-64 and ARM64 only; run with `LD_LIBRARY_PATH` at its folder, where its libraries
  are), or else its source, a GitHub archive of the tag at a pinned sum, built with `cmake`
  (static, examples on, tests, SDL and curl off, `--target whisper-server`). The build's output
  goes to `whisper-build.log`; the source and build folders are removed after. A lock file keeps
  two windows from doing it twice. `voice_server_plan` says beforehand which way it will be and
  what it costs, without doing anything, so the application can ask; with no way at all and
  Homebrew installed, the application offers `brew install whisper.cpp` in a terminal tab.
- **The request** is `multipart/form-data` with the WAV file last, `response_format=json`,
  `temperature=0`, the language, and with `vocabulary` a prompt of the names near the cursor
  (identifiers with `_` or capitals inside, nearest first, at most 30 and 400 bytes), so that
  Whisper spells `buf_insert` as the code does. The `api` engine sends the same to OpenAI's
  `/v1/audio/transcriptions` with `model`, no `language` for `auto`, and the key from the
  variable `api_key_env` names. It goes through `src/net/http` (curl for https). Both answer
  `{"text": ...}`; errors in either shape are read.
- **Commands** are read from the transcript normalised (lower case, punctuation as spaces).
  The person's phrases come first, then the longest built-in phrase that fits, then the name of
  an action said as words. The words after a phrase are taken from the transcript as it was,
  through a map from normalised to original offsets, so "Open main.c." gives `main.c`. A
  command is an action, words typed where that action put the keyboard, and an action after
  them: "go to line 12" is `go-to-line`, `12`, `picker-confirm`; nothing is reachable by voice
  that is not a named action. Numbers are read in digits or words, English or Italian, the
  Italian ones also run together ("duecentoquindici").
- **Dictation** goes through `app_type_text`, the path of typed text, so it is one edit wherever
  the keyboard is, and an `Operation` like any other in a shared buffer. Annotations Whisper
  writes for non-speech are dropped only when they stand alone and look like one (`[Music]`,
  `(silence)`), never `a[i]` or `f(x)`.
- **Push-to-talk** needs no setting: the key that started a recording is remembered, its repeats
  are swallowed, and letting it go after 0.4 s or more ends the recording.
- **Trust.** Settings come from the person's own file only. Audio leaves the machine only with
  `"engine": "api"`, to an https address, or http on the loopback. The transcript is text to
  type or to compare against phrases; it never names a program to run.

## Verification

- `build/debug/wye_tests voice_`: 27 tests. Settings (defaults, clamping, each mistake turning
  it off, phrases, what restarts the server), the table of models; WAV (round trip, 48 kHz
  stereo converted, what is refused, a data chunk cut short); the listener (speech then silence
  with the padding, speech from the first frame, a steady noise, nothing heard, the length
  limit); commands in both languages, arguments as said, courtesy words, phrases of one's own,
  action names, numbers; dictation (spacing, spoken line breaks, annotations); the vocabulary;
  the answer in its three shapes; the request body of both engines and a boundary that clashes
  with the audio; against `tests/fake_whisper.c` started through `server_path`: a model that
  loads slowly, transcripts in order, the fields sent, OpenAI's API with a good and a bad key,
  a server answering 500, a missing program, a missing model, downloads off; deleting models.
  Getting the server: each way of the plan; a release build downloaded from a local mirror,
  unpacked, used and found again, and one whose sum is wrong never unpacked; a source built
  with the real `cmake` (a project that copies the fake) and its folders removed, and one that
  does not build naming its log.
- `make smoke-voice`: the real editor, hidden, with `fake_whisper` as `whisper-server` and
  `tests/data/voice/speech.wav` played in place of the microphone (`voice-audio`), each
  recording ended by the silence after it. A dictation at the end of a file; "Go to line 3.",
  "Delete line." and "Save." as commands; words matching no command opening the palette; a
  recording dropped with Escape. The file is compared afterwards; the fake's log must show five
  requests; no server may be left.
- `fuzz_voice`: WAV decoding (a decoded file encodes and decodes to the same samples), the
  listener on it, the answer parser, the command reader, the dictation, the vocabulary and
  the number reader on arbitrary bytes, with UTF-8 kept valid. 30 s with the bundled driver.
- Real runs, outside the checks: `whisper-server` built by hand from the pinned source with
  the same flags, started with Wye's arguments, answered `/health` and transcribed "Open the
  file main.c and go to line 12." and "Vai alla riga 42." from `say`; the `tiny` model
  downloaded matched its pinned sum; the hidden editor did the rest as said in the exit
  criteria; a throwaway program using `src/voice` with the PATH ignored downloaded the source,
  built it and transcribed.
- The question before a download was looked at on a screenshot.
- The status bar segment was looked at on a screenshot of a hidden run while recording
  (`Dictating 0:00`, in the theme's `bad` color).

## Limits

- Never run with a real microphone: the listener's thresholds are tuned on synthetic audio.
  Only `tiny` of the models was downloaded; the others' sums come from Hugging Face's API.
- The Linux release builds were not run; their library path is an assumption about how they
  are linked.
- GitHub does not promise that an archive of a tag keeps the same bytes: if it changes, the sum
  no longer matches and the build is refused until the table is updated.
- No streaming: the text arrives when the recording ends.
- On macOS without `cmake`, and on other systems than macOS and Linux, `whisper-server` has to
  be installed by hand.
- The system's default microphone only; no setting chooses another device. No level meter.
- One server per window.
- Dictation goes where the keyboard is when the transcript arrives, not where it was when the
  recording began.
- Code is not dictated symbol by symbol; "ask ..." sends a description to the agent instead.
- The phrases are English and Italian only; other languages need `commands` of one's own.
