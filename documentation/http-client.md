# HTTP client

Request files send HTTP requests from the editor and show the answers. A request file is any file whose name ends in `.http` or `.rest`.
It holds one or more requests in plain text, so it can be kept in the project and reviewed like
code. The request goes through Wye's own HTTP client (`https://` through the system's `curl`,
which only does the TLS), and the answer opens in a tab of the dock.

![A request file, and the answer to one of its requests in the dock](screenshots/http-client.png)

## Sending a request

| Where | What |
| --- | --- |
| Cmd+Enter (Ctrl+Enter) in a request file, Run > Send HTTP Request, Send Request at the top of the file's context menu | Sends the request the cursor is in |
| Cmd+. in a request file, Run > Stop HTTP Request | Stops the request on its way |
| Run > HTTP Environment…, Environment… in the context menu | Chooses the environment the variables come from, for this session |

One request is on its way at a time: sending another stops the first. The status bar says
`200 from echo in 12 ms` (the request's name, or its method and URL) once the answer is in, or
why it could not be sent. The keyboard stays in the request file.

The answer opens in the Response tab of the dock, which the next answer replaces:

```text
HTTP/1.1 200 OK  (12 ms, 35 bytes)
POST http://localhost:8080/users
Content-Type: application/json
Content-Length: 35

{
  "id": 7,
  "name": "ada"
}
```

The first line is the status line, the time and the size of the body; then the request as it
was sent, the response's headers, a blank line and the body. A body that is a JSON object or
array is indented two spaces a level, its numbers and strings kept exactly; a body with comments,
a JSON scalar, or one that does not parse, is shown as it came. A body that is not UTF-8 shows as a count of bytes. A body larger than
`max_response_mb` is cut, and the first line says so.

## The file

```http
@host = http://localhost:8080
@token = {{$env API_TOKEN}}

### Get a user
GET {{host}}/users/1
    ?fields=name
    &verbose=true
Accept: application/json
Authorization: Bearer {{token}}

### Create one
# @name create
POST {{host}}/users
Content-Type: application/json

{"name": "{{user}}"}

### A body read from a file
PUT {{host}}/users/1
Content-Type: application/json

< ./user.json
```

| Part | Rule |
| --- | --- |
| `###` | Starts a request. What follows it on the line is the request's name. A file without one is a single request |
| `@name = value` | A variable of the file, on a line of its own before a request line. A later one with the same name wins |
| `#` or `//` at the start of a line | A comment, before the request line or among the headers. In a body it is part of the body |
| `# @name NAME` | Names the request, as `### NAME` does |
| Request line | `METHOD URL`, optionally followed by `HTTP/1.1`. A line with only a URL is a `GET`. Methods are written in capitals: GET, POST, PUT, PATCH, DELETE, HEAD, OPTIONS, TRACE, CONNECT |
| `?a=1`, `&b=2` | Indented lines right after the request line continue its query |
| Headers | `Name: value`, one per line, up to a blank line. At most 64 |
| Body | Everything after the blank line up to the next `###`, without the blank lines around it |
| `< path` | The body is the file at `path`, relative to the request file (or absolute), up to 64 MB |

The cursor can be anywhere in a request's block, from its `###` line to the line before the
next one. Lines above the first request that only define variables are no request.

## Variables

`{{name}}` is replaced in the URL, the headers, the body and the path of `< path`. The value is
looked for in this order:

1. The file's own variables (`@name = value`). A variable's value can use other variables.
2. The chosen environment, from `http-client.env.json` and then
   `http-client.private.env.json`, whose values win.
3. Nothing: the request is not sent, and the status bar names the variable.

| Built-in | Value |
| --- | --- |
| `{{$env NAME}}`, `{{$env.NAME}}`, `{{$processEnv NAME}}` | The environment variable `NAME` of Wye's process |
| `{{$uuid}}`, `{{$random.uuid}}` | A random UUID (version 4) |
| `{{$timestamp}}` | Seconds since 1970 |
| `{{$randomInt}}`, `{{$random.integer}}` | A random integer from 0 to 999 |

Braces that do not close, and braces with no name in them (`{{}}`), are left as they are, so JSON
with `{{` in it is safe.

### Secrets

Do not write a token or a password in a request file. Read it from the environment with
`{{$env NAME}}`, and start Wye with the 1Password CLI so the variable exists only for Wye's
process:

```sh
op run --env-file=.env.tpl -- wye .
```

where `.env.tpl` holds references such as `API_TOKEN=op://Company/Payments-API/token`.
`http-client.private.env.json` is the other place for values you do not want to share; keep it
out of git (add it to `.gitignore`).

### Environments

`http-client.env.json` sits beside the request file or at the root of the project (the folder
of the request file is looked at first). It is an object of environments, each an object of
variables; numbers and booleans are written as text:

```json
{
    "dev":  { "host": "http://localhost:8080", "user": "ada" },
    "prod": { "host": "https://api.example.org", "user": "grace" }
}
```

The environment in use is the `environment` setting, or the one chosen with Run > HTTP
Environment… for the rest of the session ("No environment" chooses none). A request that uses a
variable only an environment defines is not sent while none is chosen.

## Settings

```jsonc
"http_client": {
    // Nothing arrives for this long: the request fails. 1000..600000 (clamped).
    "timeout_ms": 30000,
    // Of a body kept for the Response tab; more is cut. 1..1024 (clamped).
    "max_response_mb": 16,
    // The environment of http-client.env.json that {{name}} uses; "" for none.
    "environment": ""
}
```

## Limits

- Redirects are not followed: a `301` or `302` is shown as the answer, with its `Location`.
- No cookies kept between requests, no response handler scripts (`> {% ... %}`), no
  `>> file` to save an answer, no history of answers: the Response tab holds the last one.
- No multipart bodies built from parts, no GraphQL or WebSocket requests.
- Request files have no colours of their own: there is no `http` grammar.
- `https://` needs `curl` on the PATH (it is there on macOS and most Linux systems).
