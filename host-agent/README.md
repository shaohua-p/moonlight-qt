# Moonlight Host Agent (Phase 2 skeleton)

Standalone Windows companion service that exposes a small control channel for
Moonlight client plugins. This first cut is the secure transport/session
skeleton: OpenSSL TLS server, per-install token, self-signed certificate
generation + fingerprint output, authenticated JSON-line messages, heartbeat
watchdog and structured logging. CursorMonitor (visibility, transparent cursor,
clip, center-reset heuristic, foreground process/title/fullscreen) is integrated
via `cursor.subscribe`. Privacy / system control are the next Phase 3 steps and
will plug into the same message dispatcher.

## Run

```powershell
# needs Qt bin + OpenSSL DLLs (libssl-3-x64.dll, libcrypto-3-x64.dll) on PATH
D:\Qt\6.12.1\msvc2022_64\bin and ..\libs\windows\lib\x64
MoonlightHostAgent.exe --port 47600 --bind 0.0.0.0 --data-dir <dir>
```

Without `--data-dir` it uses `%APPDATA%/MoonlightPluginProject/MoonlightHostAgent`.
On first start it creates:

* `config.json` — `{ "token": "<64 hex>", "port": 47600, "bind": "0.0.0.0" }`
* `cert.pem` / `key.pem` — 2048-bit RSA self-signed server certificate (5 years)
* prints the **pairing token** and **certificate SHA-256** to the console.

The client should authenticate with `auth.hello` (`payload.token`) and pin the
certificate fingerprint on first connection (TOFU). `Qt's default Windows TLS
backend is Schannel, which cannot act as a TLS server; the agent selects the
OpenSSL backend explicitly (`qopensslbackend.dll` from the Qt SDK).`

## Protocol (newline-delimited JSON envelopes)

Envelope: `{"v":1,"type":"...","id":"req-1","ts":<ms>,"payload":{...}}`

| Client → Agent | Reply | Notes |
|---|---|---|
| `auth.hello` `{token, client}` | `auth.ok` `{ok, agent, version, capabilities[]}` | Invalid token: `auth.error` + disconnect. Must be the first message. |
| `session.heartbeat` | `session.heartbeat.ack` `{time}` | Any authenticated message refreshes the peer's 30s idle watchdog. |
| `system.ping` `{nonce}` | `system.pong` (echo payload + `agentTime`) | Connectivity probe. |
| `cursor.subscribe` `{enable, rateHz}` | `cursor.subscribe.ack` + `cursor.state` | Starts/stops CursorMonitor (1–60 Hz sampling, emitted on change, ≤20 Hz). State: `visible`, `isTransparent`, `clipped`, `clipRect`, `centerResetRate`, `windowTitle`, `processName`, `isFullscreen`. |
| anything else | `error` `{code:"unsupported"}` | Authentication required first (`auth_required` + disconnect otherwise). |

Capabilities announced for now: `session.heartbeat`, `cursor.state`, `system.ping`.
Messages are compact JSON separated by `\n`, max line length 64 KiB.

### Local named pipe

The same JSON-line protocol (including `auth.hello` token check, heartbeat,
ping and `cursor.subscribe`/`cursor.state`) is also served on the Windows named
pipe `\\.\pipe\MoonlightHostAgent-<USERNAME>` via `QLocalServer` with
`UserAccessOption` (current user only). This gives same-machine clients a
local-only control path without TLS. The agent prints the pipe name at startup
and `LocalPipeServer: listening on named pipe ...`. Verified with
`NamedPipeClientStream`: auth.ok, system.pong, cursor.subscribe.ack and a
cursor.state frame with `visible:true / processName:WindowsTerminal.exe`.

## Build

```bat
call vcvarsall.bat AMD64
set PATH=D:\Qt\6.12.1\msvc2022_64\bin;%PATH%
mkdir build\host-agent-release && cd build\host-agent-release
qmake ..\..\host-agent\host-agent.pro CONFIG+=release
nmake release
```

Manual protocol smoke test (PowerShell, warns: validation callback `return $true`
is only for the local test; production client must pin the fingerprint) was run:
TLS 1.3 handshake, wrong-token rejection, `auth.ok`, heartbeat ack, ping/pong
and unsupported-type error all work. A live `cursor.subscribe` returned
`cursor.state` with `visible:true, isTransparent:false, clipped:false,
processName:<foreground exe>, windowTitle:<...>, centerResetRate:0`.

## Not yet done (next commits)

* Named Pipe transport for local-only control and reconnect/backoff polish
* in-stream HUD for plugin panels
* privacy/watchdog/system control providers (Phase 3)
