---
title: MPD
description: Options and usage for the MPD module in mangobar.
---

Shows the Music Player Daemon status. The module keeps one connection (unix
socket or TCP) and only wakes up when MPD reports a change. While MPD is
unreachable it retries every `retry-interval` seconds (5 by default).

```jsonc
"modules-right": ["mpd"],

"mpd": {
    "format": "{stateIcon} {artist} - {title} ({elapsedTime:%M:%S}/{totalTime:%M:%S})",
    "format-stopped": "{stateIcon} {consumeIcon}{randomIcon}{repeatIcon}{singleIcon}Stopped",
    "format-disconnected": "{stateIcon} MPD off",
    "tooltip-format": "{album} ({date})",
    "tooltip-format-stopped": "Nothing playing",
    "tooltip-format-disconnected": "MPD is not running",
    "state-icons": { "playing": "", "paused": "", "stopped": "", "disconnected": "" },
    "random-icons": { "on": " ", "off": "" },
    "single-icons": { "on": "1 ", "oneshot": "o ", "off": "" },
    "on-click": "mpc toggle"
}
```

## Options

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `server` | string | `$MPD_HOST`, else `$XDG_RUNTIME_DIR/mpd/socket`, else `localhost` | Unix socket path (starts with `/` or `@`) or host. `password@host` is accepted |
| `port` | int | `$MPD_PORT` or `6600` | TCP port |
| `password` | string | | MPD password |
| `retry-interval` | int | `5` | Seconds between reconnect attempts while MPD is unreachable (minimum 1) |
| `connect-timeout` | int | `30` | Seconds a connect / handshake step may take before it is abandoned and retried. `0` disables it |
| `playing-interval` | int | `1000` | Milliseconds between status re-reads while playing, used only while a format shows `{elapsedTime}`. MPD sends no event for a seek, so this is how a seek shows up; lower it for a faster reaction, raise it for fewer wake-ups (minimum 50) |
| `format` | string | empty | Format while playing, and the fallback for every state without its own format. Empty shows nothing |
| `format-paused` | string | empty | Format while paused; unset uses `format` |
| `format-stopped` | string | empty | Format while stopped; unset uses `format` |
| `format-disconnected` | string | empty | Format while MPD is unreachable; unset uses `format` |
| `tooltip-format` | string | | Tooltip while playing; also the fallback for the tooltips below |
| `tooltip-format-paused` | string | | Tooltip while paused |
| `tooltip-format-stopped` | string | | Tooltip while stopped |
| `tooltip-format-disconnected` | string | | Tooltip while disconnected |
| `format-alt` | string | | Format toggled by `alt` actions (playing / paused) |
| `unknown-tag` | string | `N/A` | Text for a missing tag |
| `state-icons` | object | `▶` / `⏸` / empty / empty | `playing`, `paused`, `stopped`, `disconnected` |
| `consume-icons`, `random-icons`, `repeat-icons` | object | empty | `on`, `off` |
| `single-icons` | object | empty | `on`, `off`, `oneshot` |

A refused password is retried at every 30 seconds. Connection problems
are reported on terminal. TCP connections use keepalive (30s
idle), so a dead server is noticed while idle.

```jsonc
"mpd": {
    "server": "music.lan",
    "password": "secret",
    "retry-interval": 2
}
```

## Placeholders

Playing / paused: `{artist}`, `{albumArtist}`, `{album}`, `{title}`,
`{date}`, `{volume}`, `{elapsedTime}`, `{totalTime}`, `{songPosition}`,
`{queueLength}`, `{uri}`, `{filename}`, `{stateIcon}`, `{consumeIcon}`,
`{randomIcon}`, `{repeatIcon}`, `{singleIcon}`.

`{elapsedTime}` and `{totalTime}` take a `strftime` spec, e.g.
`{elapsedTime:%M:%S}` (default `%H:%M:%S`).

Stopped: only `{stateIcon}` (the `stopped` icon), `{consumeIcon}`,
`{randomIcon}`, `{repeatIcon}` and `{singleIcon}`. Disconnected: only
`{stateIcon}` (the `disconnected` icon); no other placeholder has a value.

When `format-stopped` / `format-disconnected` are not set, `format` is used and
those placeholders simply come out empty, so a `format` of
`{stateIcon} {artist} - {title}` shows just the icon. Set the per-state formats
to show something else. With no `format` at all the module shows nothing.

## Styling

```css
#mpd { color: #ebdbb2; }
#mpd.playing { color: #b8bb26; }
#mpd.paused { color: #fabd2f; }
#mpd.stopped { color: #928374; }
#mpd.disconnected { color: #fb4934; }
#mpd.random { }  /* also .consume and .repeat */
```
