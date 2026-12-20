# Moonlight plugins

Each plugin lives in `plugins/<plugin-id>/` and consists of a `manifest.json`
plus a Lua entry script (default `main.lua`). Built-in plugins are copied next
to `Moonlight.exe` by `scripts/build-arch.bat`; for development runs the host
also looks for `./plugins` relative to the current working directory.
Set `MOONLIGHT_PLUGIN_DIR` to override the plugin directory.

```json
{
  "id": "shortcut-filter",
  "name": "系统快捷键过滤",
  "version": "0.1.0",
  "apiVersion": "1.0",
  "entry": "main.lua",
  "requiresHostAgent": false,
  "capabilities": ["input.shortcut_rules", "ui.panel"],
  "defaultEnabled": true,
  "description": "…"
}
```

The host keeps plugin configuration in
`%APPDATA%/Moonlight Game Streaming Project/Moonlight/plugins/config/<id>.json`
(per-plugin `moonlight.config` keys) and enabled overrides in `plugins/state.json`.

## Lua sandbox (Plugin API 1.0, Phase 1)

Lua 5.4 script state is per plugin. `io`, `os`, `package` and `debug` are not
opened; `dofile`/`loadfile`/`load`/`require` are removed and `print` is routed
to the plugin log. Each state is limited to 16 MiB and every entry/handler call
runs under an instruction-count time budget (2 s init, 250 ms handler). A script
error disables only that plugin and is shown in the settings page.

Available functions:

| API | Description |
|---|---|
| `moonlight.on(event, function(payload) ... end)` | Register an event handler. `payload` is always one Lua table. |
| `moonlight.log.debug/info/warn/error(...)` | Write to Moonlight's log with a `[plugin:<id>]` prefix. |
| `moonlight.config.get(key, default)` / `.set(key, value)` | Read/write the plugin's JSON config (values are JSON-converted). |
| `moonlight.input.set_shortcut_rules(spec)` | Install the shortcut filter table (see below). Returns `true` or `nil, error`. |
| `moonlight.input.is_valid_shortcut(text)` | Validate a combo string with the native parser. |
| `moonlight.input.release_modifiers()` | Ask the input handler to release all remotely held keys. |
| `moonlight.ui.panel(schema)` | Register/replace this plugin's declarative panel. Returns `true` or `nil, error`. |
| `moonlight.ui.set_value(panel_id, item_id, value)` | Update a panel item's `value`; QML refreshes immediately. |
| `moonlight.ui.notify(level, text)` | Show a transient message above the panel (`info`/`warn`/`error`). |

Host events currently raised: `ui_changed` (`payload = {panel, item, value}`),
`ui_action` (`payload = {panel, item}` for buttons). `PluginHost::dispatchEvent`
is available for future session/host events but session lifecycle events are
not wired in Phase 1.

## Declarative panel schema

```lua
moonlight.ui.panel({
  id = "shortcut-filter",
  title = "系统快捷键过滤",
  items = {
    { id="status", type="status", label="当前状态", value="…" },
    { id="mode", type="select", label="过滤模式", value="allowlist", options={
        { value="allowlist", label="白名单放行" }, { value="blocklist", label="黑名单捕获" } } },
    { id="rules", type="list", label="例外快捷键列表", value={"Alt+Tab"}, placeholder="例如 Alt+Tab" },
    { id="add", type="keybind", label="录入快捷键", value="", placeholder="点击后按下组合键" },
    { id="reset", type="button", label="恢复默认配置", danger=false },
  },
})
```

Supported item types: `status`, `toggle`, `select`, `list`, `keybind`,
`button`, plus `text`, `number`, `slider`. A `keybind` item is a one-shot
recorder: after recording, its `value` becomes e.g. `Ctrl+Shift+K` and the
plugin receives a `ui_changed` event; the plugin is expected to clear the item
with `set_value` after consuming it. A `list` control edits an array of strings
(add via text field, remove via the ✕ button) and sends the whole new array in
`ui_changed`.

## Shortcut rule table

`moonlight.input.set_shortcut_rules` accepts:

```lua
{
  default_action = "remote",      -- "local" or "remote"
  rules = {
    { combo = "Alt+Tab", action = "local" },   -- "local" | "remote" | "consume"
  },
}
```

Combo syntax is case-insensitive: modifiers `Ctrl/Control`, `Alt`, `Shift`,
`Win/Windows/Meta/Super/Gui` followed by one key (`A-Z`, `0-9`, `F1-F24`,
`Tab`, `Esc`, `Space`, `Enter`, `Backspace`, `Delete`, `Insert`, `Home`, `End`,
`PageUp`, `PageDown`, arrows, `PrintScreen`, numpad, punctuation names, media
keys…). Keys such as `Ctrl+Alt+Del` and `Win+L` are handled by the Windows
secure desktop and cannot be intercepted by a `WH_KEYBOARD_LL` hook.

On Windows, when at least one plugin has installed a rule table, the plugin
host takes over "Capture system keyboard shortcuts" from SDL with its own
low-level hook (`app/plugins/input_hook_win.cpp`). Rule lookup is O(1) in the
hook callback; no Lua runs there. Captured keys are converted to SDL keyboard
events using the same Windows scan-code mapping as SDL and pushed into Moonlight's
regular event queue. Local shortcuts are passed through to the OS, and any
modifier used by a local rule is allowed through to the OS as well.

With the built-in `shortcut-filter` plugin:

* `allowlist` (default): system shortcuts are captured for the remote host;
  listed shortcuts are allowed through to the local OS.
* `blocklist`: shortcuts go to the local OS; only listed shortcuts are captured
  for the remote host.

## Build and tests

See `docs/implementation-status.md` in the workspace root for the exact local
toolchain commands. The automated plugin tests live in `tests/plugin_tests/`.

### Test-only environment switches

The Windows low-level hook ignores `LLKHF_INJECTED` events by default (so local
automation can never be captured accidentally). For automated end-to-end tests
the hook has two opt-in debug switches, both **off by default**:

* `MOONLIGHT_PLUGIN_ALLOW_SYNTHETIC_INPUT=1` — let `SendInput`-generated keys
  run through the same decision path as real hardware.
* `MOONLIGHT_PLUGIN_HOOK_TRACE=1` — write every key decision (`capture` /
  `pass-to-os` / `action=remote|local|consume`) to the Moonlight log.

Real-stream tests through Tailscale (`office-pc`, Desktop) verified: Win+R is
captured and opens Run on the remote desktop; typing `cmd` + Enter opens a
remote command prompt and `echo …` round-trips; in allowlist mode an
`Ctrl+Shift+Esc` rule opens the **local** Task Manager only, `Alt+Tab` switches
local windows only; in blocklist mode a `Ctrl+Esc` rule opens the Start menu on
the remote only. See `docs/screenshots/stream-*.png`.

Known Phase 1 limitations: no Host Agent / cursor / privacy plugins yet; session
lifecycle events are not broadcast yet; modifiers that are passed to the OS for
a local rule can still produce Windows' own bare-key side effects if a *remote*
rule using the same modifier is combined (e.g. local Win+G plus remote Win+D or
a blocklist Win+R rule); full-screen and multi-monitor edge cases of the
low-level hook are untested; a macro that very rapidly toggles a rule table
would race with the hook thread (rule changes are intended to happen from the
settings UI outside a stream). `Ctrl+Alt+Del` and `Win+L` are handled by the
Windows secure desktop and cannot be intercepted by `WH_KEYBOARD_LL`.
