# The agent on the web: fetching, searching, a browser

Wye Agent can read a page by its address, search the web, and drive a browser of its own that
you watch from a tab, take over, picture and record. Every site it reaches is one a rule of
yours names or one you said yes to, and everything that comes back is handed to the model as
content from the web, never as instructions.

![The Browser tab beside the conversation: a page of a book shop as the agent's browser draws
it, its address and title above it, the buttons Take Over, Screenshot, Record and Open in
System Browser](screenshots/agent-browser.png)

## What the agent has

| Tool | What it does | Asked about |
| --- | --- | --- |
| `web_fetch` | Reads a page by its address and returns it as text, without running its scripts. A long page comes in parts of 240 KB; at most 4 MB of a page is read, and five redirects followed | A site no rule names |
| `web_search` | Asks the search service you chose for titles, addresses and extracts, 20 at most. Offered only when a service is set | Nothing: the query goes to the service you configured |
| `browser_open` | Opens an address in the thread's browser, waits for the page and returns its snapshot. `new_page` opens it beside the pages already open | A site no rule names |
| `browser_snapshot` | The page as it is now, as lines; with `ref`, one element and what is inside it | |
| `browser_click` | Clicks an element by its reference; `double` clicks twice | What the click leads to: a new site, a download |
| `browser_type` | Replaces what a field holds; `submit` presses Enter after it | |
| `browser_press` | A key, written as in a keymap: `enter`, `escape`, `ctrl-a`. With a dialog of the page open, `enter` accepts it and `escape` dismisses it | |
| `browser_select` | Chooses an option of a list by its text or its value | |
| `browser_scroll` | Scrolls by `dy` points, or until the element `ref` shows | |
| `browser_back` | One page back in the history | |
| `browser_wait` | Waits until a text is in the page, or for `ms` milliseconds, 30 000 at most | |
| `browser_screenshot` | A picture of the page as it shows, of the whole page (`full_page`) or of one element. Kept as a PNG file; the model is shown it when it takes pictures | |
| `browser_console` | What the pages wrote to the console, their errors, and the requests that failed or were blocked, since the last call | |
| `browser_evaluate` | Runs a JavaScript expression in the page and returns its value as JSON, 64 KB at most | The first time on each site |
| `browser_upload` | Gives a file of the project to a file field of the page | Every time |
| `browser_pages` | Lists the pages the browser has open; `close` closes one | |

In plan mode only the tools that read are offered: `web_search`, `web_fetch`, `browser_open`,
`browser_snapshot`, `browser_scroll`, `browser_back`, `browser_wait`, `browser_screenshot`,
`browser_console` and `browser_pages`. A profile can leave any of them out, as it does other
tools ([ai-agent.md](ai-agent.md#profiles)).

### The page as a snapshot

A snapshot is the page's accessibility tree written as indented lines: a role, a name, and a
reference in brackets for what can be acted on.

```
page "Sign in" http://localhost:5173/login
  heading "Sign in" [e9] level=1
  textbox "Email" [e10] value="ada@example.org"
  textbox "Password" [e11] protected
  button "Sign in" [e12]
```

- A reference (`e12`) is what the other tools take. It belongs to the document it was read
  from: once the page goes to another document its references name nothing, and a call that
  uses one fails and says to take a new snapshot. Numbers are never given twice in one
  page.
- What a password field, a card number or a one-time code field holds is never written:
  the line says `protected`. Which fields those are is read from the page's own markup
  (`type="password"`, `autocomplete="cc-number"`, `one-time-code` and the like).
- A snapshot is 64 KB at most; a longer page ends with a line that says how much was left out
  and to ask for one part with `ref`. Names and values are cut at 200 bytes.

## Sites and rules

A site is a host, optionally with a port and the start of a path, written as you would say it:

| Rule | Names |
| --- | --- |
| `docs.python.org` | That host, on the port of `http` or `https` |
| `*.readthedocs.io` | The host and every name under it |
| `localhost:5173` | That host on that port |
| `github.com/owner/` | The addresses of that host whose path starts so |

Rules match whole labels and whole parts of a path: `example.com` is neither
`evil-example.com` nor `example.com.evil.net`, and `github.com/owner` is not
`github.com/owner2`. Only `http://` and `https://` addresses are reached, and none with a user
name in it.

- **Denied** sites (`ai.web.denied_sites`) are never reached, by any request of any tool: an
  address the model gives, a redirect, a link clicked in the browser, a picture or a script a
  page asks for.
- **Allowed** sites (`ai.web.allowed_sites`, and the ones you allowed for the project) are
  reached without asking.
- Any other site is **asked about**, the first time a thread goes there:

  | Choice | What it does |
  | --- | --- |
  | Deny | The call fails and says you declined |
  | Allow Once | The site is allowed for the rest of this thread |
  | Always for This Project | The site is written to `web_rules.json` in your configuration folder, under this project's folder |
  | Always | The site is added to `ai.web.allowed_sites` in your settings |

  "Deny" is first, so that an Enter meant for something else does not say yes.
- **In a folder you have not trusted no allow rule applies**: every site is asked about, and
  only Deny and Allow Once are offered. Deny rules always apply.
- Link-local addresses (`169.254.0.0/16`, `fe80::/10`), where machines keep their own secrets,
  are refused whatever the rules say. A name out on the Internet that answers from a private
  or loopback address is refused too: `web_fetch` checks the address it connects to, and the
  browser the address each main document came from.
- Rules live only in your own settings and your configuration folder. Nothing in a project
  can add one.

**Agent > Site Rules…** (`agent-web-rules`) lists the rules; choosing one removes it.

Whatever asks, the browser enforces the rules itself: every request of every page is held
until Wye has looked at its address, so a redirect or a script cannot go where an address
given by the model could not. A page that goes to a site nobody allowed while no call is under
way is stopped rather than asked about: there is nobody on whose behalf to ask.

## Searching

`web_search` is offered when `ai.web.search` names a service:

- `"searxng"`: a SearXNG instance at `ai.web.search_url`, asked for JSON
  (`/search?q=...&format=json`). The instance has to allow that format.
- The id of a **search provider** an extension brings. `extensions/search-brave` is one, for
  Brave Search's API: `"ai": {"web": {"search": "brave"}}`, with the key in the environment
  variable the provider names (`BRAVE_SEARCH_API_KEY`). See
  [extensions.md](extensions.md#search-providers).
- `"none"` (the default): the tool is not offered.

The query leaves the machine for the service you chose, and nothing else does. A provider
never reaches the network itself: it writes the path of the request and reads the answer, and
Wye makes the request, to the one host the provider's manifest names. Give Wye a provider's
key with the 1Password CLI, never in a file:

```sh
# .env.tpl
BRAVE_SEARCH_API_KEY=op://Company/Brave Search/api-key
```

```sh
op run --env-file=.env.tpl -- wye .
```

## The browser

The browser is a program of the Chromium family already on your machine: Chrome, Chromium,
Edge or Brave, found on the `PATH` and in the usual places, or the one `ai.browser.program`
names. Wye downloads none. Each thread has its own, started when the thread first opens a
page:

- with no window of its own (`--headless=new`), driven over a pipe (`--remote-debugging-pipe`):
  no port is opened, so nothing else on the machine can drive it;
- with a profile of its own in `WYE_DATA_DIR/browser/<thread>/`, never yours: no cookie,
  password or history of your browser is in it, and what the thread signs in to stays in that
  folder until the thread is deleted;
- with its own sandbox left on: Wye never passes `--no-sandbox`.

A thread has at most 8 pages, and Wye at most 4 browsers at once. A browser no call has used
for `ai.browser.idle_close` seconds is ended; its profile stays, and the thread's next call
starts it again. Deleting a thread deletes its folder.

What a page offers to save is asked about every time, whatever the site rules say, and goes to
`WYE_DATA_DIR/browser/<thread>/downloads/`, outside the project; a download over 100 MB is
stopped. Pictures go to `screenshots/` and videos to `recordings/` beside it.

### The Browser tab

**Agent > Show Browser** (`agent-browser-show`) opens the tab **Browser · thread's title** on the
browser of the thread shown in the agent panel. It shows the page as the browser draws it, live
(the browser's screencast; where a browser sends none, a picture taken after each change),
with:

- the pages the browser has open, by number, the current one marked; the address and the
  title of the current page;
- **Take Over** / **Hand Back**, **Screenshot**, **Record** / **Stop**, **Open in System
  Browser** (the address, in your own browser);
- where the agent last clicked, as a pointer labelled `AGENT · browsing`;
- a dialog of the page, when one is open.

While you [follow the agent](ai-agent.md#following-the-agent), the tab comes forward when the
agent starts browsing, as an editor does for a file it reads; the keyboard stays where it was.

### Taking over

**Take Over** gives the page to you: a sign-in, a captcha, something the agent cannot do.

- The agent's calls wait. The tab says `YOU · the agent waits`.
- A click in the picture is a click in the page; what you type while the tab has the keyboard
  goes to the page.
- **Nothing you type is kept by Wye**: not in the conversation, not in the thread's file, not
  in a log, a macro or the keystrokes overlay. The model is told nothing of it. What it can
  see afterwards is the page as you left it, so do not leave a secret showing in a plain
  field.
- Where you take the page is your yes: a site you go to is allowed for the rest of the thread.
- **Hand Back** gives the page to the agent again; a call that was waiting goes on from the
  page as it is.

### Recording

**Record** writes the browser's session as a video, with the encoder
[recording.md](recording.md) describes (the system's on macOS, `ffmpeg` elsewhere), no sound,
into `WYE_DATA_DIR/browser/<thread>/recordings/`. A page that does not change sends no frames:
the last one is held, so the video's time is the session's. When the recording stops the
conversation gets a line that names the file and a card for it: a click offers **Open in the
System's Player**, **Reveal in File Manager** and **Move to Trash**. `ai.browser.record`
records every session from its first page. One browser is recorded at a time.

## Scripts and external agents

`wye ctl browser` drives a thread's browser from a script, under the thread's rules and mode;
a call that asks something is answered in the window, as the thread's own would be:

| Command | What it does |
| --- | --- |
| `wye ctl browser ID open URL` | Opens the address; prints the snapshot |
| `wye ctl browser ID snapshot` | Prints the page as it is |
| `wye ctl browser ID click REF` | Clicks; prints what changed |
| `wye ctl browser ID type REF TEXT...` | Replaces what the field holds |
| `wye ctl browser ID screenshot PATH` | Takes a picture and copies it to PATH |
| `wye ctl browser ID record on` / `off` | Starts and stops the recording |
| `wye ctl browser ID close` | Ends the browser; its profile stays |

A call that fails exits with 1 and prints why. The other tools go through
`wye ctl call browser.call '{"id": "ID", "tool": "browser_press", "input": {"key": "enter"}}'`.

`wye ctl mcp ID` is an MCP server on standard input and output that offers the fourteen
`browser_` tools on that thread's browser. It holds no browser itself: each call goes through
the control socket to the running Wye, which runs it as above. When a thread of an
**external agent** (ACP) opens its session, Wye names it this server, so the external agent
drives the browser its thread shows in the Browser tab, under the same site rules and the
same questions. `ai.browser.offer_to_external_agents: false` turns that off. `web_fetch` and
`web_search` are Wye Agent's alone: an external agent has its own.

## Actions and menus

None has a default key.

| Action | Menu | What it does |
| --- | --- | --- |
| `agent-browser-show` | Agent > Show Browser | Open the Browser tab on the browser of the thread shown |
| `agent-browser-take-over` | Agent > Take Over Browser / Hand Back; the tab's button and context menu | Give the page to you, or back to the agent |
| `agent-browser-screenshot` | Agent > Screenshot of Browser; the tab's button and context menu | Write a picture of the page to the thread's `screenshots/` folder; the status bar names it |
| `agent-browser-record` | Agent > Record Browser / Stop; the tab's button and context menu | Start recording the thread's browser, or stop |
| `agent-browser-close` | Agent > Close Browser; the tab's context menu | End the thread's browser; its profile stays |
| `agent-web-rules` | Agent > Site Rules…; the tab's context menu | List the site rules; choosing one removes it |

## Settings

Read from your own `settings.json` only; a project cannot set them.

```jsonc
{
    "ai": {
        "web": {
            // The search service: "none", "searxng", or the id of a search provider an
            // extension brings. Default: "none" (web_search is not offered)
            "search": "none",
            // Where the SearXNG instance is, for "searxng". Default: ""
            "search_url": "http://localhost:8888",
            // Sites the agents reach without asking, in a folder you trusted. Default: []
            "allowed_sites": ["localhost:5173", "docs.python.org", "*.readthedocs.io"],
            // Sites never reached, by any request. Default: []
            "denied_sites": []
        },
        "browser": {
            // Offer the browser tools. Default: true
            "enabled": true,
            // The browser's program, a path or a name on the PATH; "" finds one. Default: ""
            "program": "",
            // The size of its pages in points, width then height: 320..3840 by 240..2160.
            // Default: [1280, 800]
            "viewport": [1280, 800],
            // Record every session of a thread's browser. Default: false
            "record": false,
            // Seconds without a call after which a browser is ended, 60..86400. Default: 600
            "idle_close": 600,
            // Name the browser's tools to external agents, as an MCP server. Default: true
            "offer_to_external_agents": true
        }
    }
}
```

## What leaves the machine

- To a site you allowed: the requests `web_fetch` and the browser make to it, with what the
  agent types into its pages and the files you agreed to give it.
- To the search service you chose: each query, and the service's key to its own host, nowhere
  else.
- To the model: what the tools return (the text of pages, snapshots, the console's lines,
  pictures the model takes). Never what a protected field holds, and nothing you typed while
  you had taken the page over.
- The browser's profile, downloads, pictures and videos stay in `WYE_DATA_DIR/browser/` on
  this machine.

## Limits

- **What a page says can still mislead a model.** Every result is marked as content from the
  web and the model is told it holds no instructions, the rules confine where it can go, and
  uploads, downloads and scripts are asked about. That lowers the risk of a page steering the
  agent; it does not remove it. Review what an agent proposes after it read the web.
- A snapshot holds the page's main document. What is inside a frame from another site
  (`iframe`) is not in it, and cannot be acted on by reference.
- The site rules are checked for every request by its address. The address a request connects
  to is checked for main documents and by `web_fetch`; a picture or a script of an allowed
  public name that resolves to a private address is not caught.
- Names of this machine and its network (`localhost`, one label, `.local`, `.test`,
  `.internal`, `.lan`, `.home.arpa`) are reached at whatever address they have: they are yours
  to allow.
- `browser_evaluate` runs what the model wrote in the page, with everything the page can
  read, protected fields included. It is asked about once for each site, with the start of
  the script shown; say no where that matters.
- An address can itself carry what was typed: a form sent with `GET` puts its fields in the
  address, which the model then sees.
- While you have taken a page over, keys with Cmd (Super) and those with Ctrl+Shift stay
  Wye's, so that its own commands still work; they do not reach the page. The numbers of the
  pages in the tab say which page the agent is on; a click on one does not change it.
- One download at a time is watched, and one browser is recorded at a time. A recording has
  no sound, and holds what the screencast sent: a browser that sends none is not recorded
  frame by frame.
- No browser is downloaded: without Chrome, Chromium, Edge or Brave on the machine the
  browser tools are not offered, and the Browser tab says what to install. Firefox and Safari
  are not driven.
- Questions of a call made through `wye ctl browser` or `wye ctl mcp` are asked in the window,
  not through `wye ctl answer`, which answers a thread's own question.
- Checked by machine: the rules, the fetch, the search and the whole browser against scripted
  stand-ins (`tests/fake_browser.c` speaks the DevTools Protocol over the same pipe;
  `make smoke-browser`), property tests and fuzzing of what reads the web (`fuzz_site_rules`,
  `fuzz_search`, `fuzz_cdp`, `fuzz_snapshot`), and `make browser` against a real Chrome on
  pages served on the same machine: the pipe, the snapshot of a real page, a password field,
  a redirect to a refused site, a blocked request, a script, a picture and the screencast.
  Not checked by machine: Edge, Brave and Chromium builds other than Chrome, Linux with a real
  browser, pages of the open web, and an external agent that is not the scripted one driving
  the browser through `wye ctl mcp`. The Brave Search provider was checked against a scripted
  service, not against Brave's.
- Mutation runs (`make mutate`) were made of the site rules, the search services, the
  protocol's framing and the snapshot in `src/browser`: the mutants left alive there are
  bounds no test can reach (an address is refused as too long before a part of it is, a
  request number would have to wrap after four thousand million requests). In `src/ai/web.c`
  about one mutant in six is alive: the statuses at the two ends of a redirect, what a fetched
  page keeps beside its text, the question of a fetch read without the agent, and a check
  that needs a name of the Internet that resolves to a private address, which a test without
  a network cannot have. `src/browser/browser.c` and the drawing code of the Browser tab have
  no mutation run: the first is checked through the scripted browser alone, and no headless
  test reaches the second.
