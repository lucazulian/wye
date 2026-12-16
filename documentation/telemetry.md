# Telemetry

Wye can measure itself: how long the editor takes to answer a key, how long each command,
parse, language server request and scan takes, and what went wrong. It can also write a
report when it crashes or when its main thread stops answering. All of this stays on the
machine. Nothing is sent anywhere, and both parts are off until the settings turn them on.

## Settings

```jsonc
{
    "telemetry": {
        "metrics": false,     // latencies, counts and gauges, in memory for the session;
                              // default: false
        "diagnostics": false, // the event log, and crash and hang reports on disk;
                              // default: false
        "hang_ms": 2000,      // the main thread busy this long is a hang: 100..600000 ms,
                              // 0 for no hang reports; default: 2000
        "status_bar": true    // the Telemetry button at the right of the status bar, while metrics or
                              // diagnostics are on; default: true
    }
}
```

`"telemetry": true` turns both on with the other keys at their defaults, and `false` turns
both off. A change to the file applies at once. Turning diagnostics off stops the watchdog
and removes the crash handler.

## Using it

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `toggle-telemetry` | | View > Telemetry; a click on the Telemetry button | Show or hide the telemetry panel |
| `telemetry-reports` | | | Open the panel on its Reports page |
| `telemetry-export` | | The panel's Export button | Write everything measured to a JSON file and open it |
| `telemetry-clear` | | The panel's Clear button | Forget every series and event of this session |

While metrics or diagnostics are on, the status bar has a **Telemetry** button left of the CPU
and memory meter. With metrics on it shows the 95th percentile of *input to frame*: the time
from a key, a click or a scroll to the frame that shows its effect. It turns yellow above
16 ms and red above 50 ms. A warning sign and a number follow it when warnings or errors
were logged since the panel was last opened.

The panel opens above the status bar, in the same place as the performance panel; opening one
closes the other. Escape or a click elsewhere closes it, and the wheel scrolls its lists. It
has three pages.

**Metrics.** A chart of the chosen series on top: its last 120 samples on the left, with the
samples above its 95th percentile in yellow, and for a latency how all its samples spread, as
a histogram from the fastest to the slowest. Below the chart is a table of every series,
under the name of its group. A latency shows its count, average, median, 95th percentile and
maximum. A counter shows its total, and a gauge its latest value and maximum. The last column
is a small graph of the recent samples. A click on a row shows that series in the chart.

**Events.** The event log, newest first: time, level (`info`, `warn`, `error`), group and
text. It keeps the last 256 events, and says how many older ones were pushed out.

**Reports.** The crash and hang reports in the diagnostics folder, newest first; a click opens
one in the editor. Above them are the earlier sessions that did not end cleanly: a session
that crashed, or was killed. At start Wye also says so in the status bar.

## What is measured

| Group | Series | Kind |
| --- | --- | --- |
| `editor` | `input to frame` | latency |
| `app` | `frame` (time to build a frame), `frames over budget` (over 8 ms) | latency, counter |
| `action` | one per command run, by its name (`save`, `find-file`...) | latency |
| `syntax` | `parse LANGUAGE`, each background parse | latency |
| `lsp` | `SERVER METHOD` per request (`clangd completion`), `SERVER start`, `request errors`, `server crashes` | latency, counter |
| `project` | `scan`, `files` | latency, gauge |
| `git` | `status`, `changed files` | latency, gauge |
| `system` | `cpu %`, `memory MB` (the status bar meters), `hangs`, `main thread blocked` | gauge, counter, latency |

Events are logged when a language server starts, stops, keeps stopping or refuses to start,
when a frame takes more than 250 ms, when the main thread is blocked and when it recovers,
and when an earlier session did not end cleanly. Names and events never hold file paths or
file contents.

## Files

Diagnostics write to the `diagnostics` folder of the data folder (`$WYE_DATA_DIR`, else
`<config>/data`, else `$XDG_DATA_HOME/wye`, else `~/.local/share/wye`):

| File | When |
| --- | --- |
| `session-PID.lock` | While a session with diagnostics on runs; removed when it ends cleanly |
| `crash-PID-TIME.txt` | Written by the crash handler: the signal, the faulting address, a backtrace, the failed assertion if any, what the main thread was doing, the last 40 events |
| `hang-PID-TIME.txt` | Written when the main thread has been busy for `hang_ms`: the main thread's backtrace, what it was doing, the last 40 events |

Each report begins with the version of Wye and the system. The newest 20 reports are kept and
older ones are removed. Export writes `telemetry/telemetry-YYYYMMDD-HHMMSS.json` in the data
folder: every series with its histogram and recent samples, and every event, in a versioned
format (`"format": "wye-telemetry", "version": 1`).

## Limits

- Metrics are kept in memory for the session only; they are not read back at the next start.
- At most 512 series. A series' name is cut at 63 bytes, an event's text at 191.
- The watchdog measures time spent busy, not time spent waiting for input: an editor left
  idle is not hung. It reports a hang once, and logs how long it lasted when it ends.
- A crash report has the backtrace of the thread that crashed; a hang report has the main
  thread's. On systems without `backtrace` (not macOS or glibc) a report says so instead.
- Programs Wye starts (language servers, terminals, agents) are measured only by how long
  Wye waits for them.
