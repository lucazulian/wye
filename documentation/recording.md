# Screen recording

Wye can record its window, or the pane of one tab, as a video file with the microphone as its
sound. The pictures come from Wye's own renderer, not from a capture of the screen: the
recording needs no permission to record the screen, other windows never get into it, and a
frame is written only when Wye draws one.

![The window being recorded: REC with the time, pause and stop in the status bar](screenshots/recording.png)

## Using it

| Action | Menu | What it does |
| --- | --- | --- |
| `record-window` | View > Record Window; the status bar's record button | Starts recording the whole window |
| `record-tab` | View > Record Tab; a tab's context menu > Record Tab; the status bar's record button | Starts recording the pane of the active tab |
| `record-pause` | View > Pause Recording; the pause and play buttons | Pauses the recording, or goes on with it |
| `record-stop` | View > Stop Recording; the stop button, or a click on the red mark | Stops, writes the file, and offers to show it |
| `record-menu` | The status bar's record button | The menu of that button: Record Window, Record Tab, Reveal Last Recording |
| `record-reveal` | Reveal Last Recording, in that menu | Shows the last file written in the file manager |

None of them has a default key; give them one in `keymap.json` (see [Keymap](keymap.md)).

While nothing is recorded, the status bar has a red record button (a ring), next to the zen
mode button; `record.button: false` hides it. A click on it opens a small menu with Record
Window and Record Tab.

While a recording runs, the status bar's right end shows, in this order:

- a red stop button;
- a pause button, which becomes a play button while the recording is paused;
- a red mark with a blinking dot and the time recorded, `REC 0:07`, `REC 12:34`, `REC 1:02:03`.
  While paused it is amber and reads `Paused 0:07`. A click on it stops the recording.

The time recorded leaves out the pauses: it is the length of the video. When the status bar is
hidden (`status_bar.show: false`, or zen mode with `zen_mode.hide_status_bar`), the same mark and buttons float in a card at
the window's bottom right corner, so a recording that runs can always be seen and stopped.

A tab being recorded has a red outline (amber while paused) drawn just outside its pane, so the
outline itself is not in the video. If that pane is closed, the recording stops by itself and
the message says so.

A recording is of the window it was started in. With several windows on the project, every one
of them shows the controls in its status bar, and Stop Recording stops it from any of them; the
red outline of a tab and the floating card are drawn in the recorded window only. Closing that
window stops the recording and writes the file (the message ends with "its window was closed").

When the recording stops, the status bar says "recording: writing the file", then "recording
saved as NAME", and a question offers to reveal the file in the file manager (Finder on macOS).
If the encoder failed, the status bar says "recording failed: ..." and why.
Quitting Wye while recording stops the recording and waits for the file to be written.

### What is recorded

- **The picture.** The window, or the active tab's pane, at the size of its pixels (Retina
  pixels on macOS), as large as 3840 x 2160; a larger window is scaled down. Sides are made
  even, as encoders need. If the window or the pane changes size during the recording, the
  new picture is scaled to fit the video's size, centred, with the theme's background around
  it.
- **The pointer.** With `record.cursor`, an arrow is drawn into each frame where the mouse was
  when the frame was drawn.
- **The frames.** A frame is taken only when Wye draws one, at most `record.fps` times a
  second. When nothing changes, nothing is written, and the last picture stays in the video for
  as long as nothing changed. A change that comes too soon after the last frame is drawn again
  when its turn comes, so the video always ends on what the window showed.
- **The sound.** With `record.audio`, the microphone is recorded, 16 kHz mono, the same stream
  voice input uses (see [Voice input](voice-input.md)): the two can run at once and share the
  device. If the microphone cannot be opened, the recording goes on without sound and the
  status bar says why ("no sound: ...").
- **Pauses.** Neither picture nor sound is kept while paused; the video goes on from where it
  stopped.

The file is an `.mp4` named `Wye Recording 2026-12-17 at 15.04.05.mp4`, with ` 2`, ` 3`... added
when that name is taken, in `record.folder`.

### Encoders

| Platform | `record.encoder` | What writes the file |
| --- | --- | --- |
| macOS | `"auto"` | AVFoundation: H.264 and AAC |
| macOS, Linux | `"ffmpeg"` (always on Linux) | The `ffmpeg` program: H.264 (`libx264`) when that ffmpeg has it, MPEG-4 Part 2 otherwise; the sound AAC |

On Linux, `ffmpeg` must be installed (`apt install ffmpeg`, `dnf install ffmpeg`); without it
the recording does not start and the status bar says so. Wye sends it the frames as they are
drawn, with their times, so the video has the same pauses and pace as the screen had. What
ffmpeg prints goes to `record-ffmpeg.log` in Wye's data folder (see
[Settings](settings.md)).

## Settings

```jsonc
{
    "record": {
        "fps": 30,          // the most frames a second, 10..60; default: 30
        "audio": true,      // the microphone as the sound; default: true
        "device": "",       // the microphone by name; default: "" (the system's default)
        "folder": "",       // where videos go; default: "" (~/Movies, else ~/Videos, else
                            // the home folder). "~/..." is in the home folder, a relative
                            // path is in the project
        "cursor": true,     // draw the mouse pointer into the video; default: true
        "button": true,     // the record button in the status bar while nothing is
                            // recorded; default: true. The controls of a recording that
                            // runs are always shown
        "encoder": "auto",  // "auto" (AVFoundation on macOS, ffmpeg elsewhere) or
                            // "ffmpeg"; default: "auto"
        "ffmpeg": "",       // the ffmpeg program: a path or a name on the PATH; default: ""
                            // ("ffmpeg")
    },
}
```

An `fps` outside its range is brought back into it. An `encoder` that is not one of the two
names keeps the previous value. A `device` that is not connected is replaced by the default
microphone, and the status bar says so.

## Limits

- Only Wye's window is recorded: the macOS menu bar, the system's dialogs (Open, Save) and other
  applications are not in the video, even when they cover the window.
- The pointer is the one arrow Wye draws, at the place Wye last saw the mouse: the system's
  other pointer shapes (the I-beam, a resize pointer) are not shown, and a pointer outside the
  window is not drawn.
- The sound is the microphone alone, 16 kHz mono: enough for speech, not for music. The sound
  Wye or other applications play is not recorded.
- The microphone is shared with voice input. Whichever of the two opens it first chooses the
  device; the other hears the same one until both have let go.
- A hidden window (`--hidden`, the tests) never opens the microphone: a script's WAV file
  (`voice-audio`) stands for it, and without one the video has no sound.
- When the encoder cannot keep up, frames are dropped, not queued without end: at most four wait
  to be encoded. `record-state` in a script reports how many were dropped.
- On Linux the video is H.264 only if the installed ffmpeg was built with `libx264`; otherwise
  it is MPEG-4 Part 2, which plays in QuickTime, VLC and browsers' players that read it, but
  is larger.
- One recording at a time for a project, whatever its number of windows: Record Window and
  Record Tab are greyed out while one runs. Two projects in two windows can each record.
- The microphone is opened on the window that first asked for it. Closing that window lets it
  go: the sound of a recording that goes on in another window ends there, and its picture goes
  on alone.
- Tests: the clock, the geometry, the file names, the Matroska stream sent to ffmpeg and the
  writer have example and property tests, and `record.c` and `mkv.c` mutation runs. The
  application tests (`tests/app/record/`) drive the actions, menus, controls and microphone
  against a scripted ffmpeg (`tests/fake_ffmpeg.c`). `make smoke-record` records with the real
  encoder and checks the files with `record_check`, then encodes 10 minutes with a pause and
  requires picture and sound to end within 100 ms of each other. Whether a person finds the
  videos right (colors, sharpness, sound) has been looked at on macOS only; the AVFoundation
  and ffmpeg encoders were checked by machine on macOS, the ffmpeg path not yet on a Linux
  desktop. The drawing of the controls is not reached by headless tests.
