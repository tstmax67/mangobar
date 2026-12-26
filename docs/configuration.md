---
title: Configuration
description: Configure the bar and its modules using JSONC.
---

The configuration is a JSONC file (JSON with `//` comments and trailing
commas allowed). mangobar reads it from `$MANGOBAR_CONFIG` or
`~/.config/mangobar/config.jsonc`.

For multi-monitor setups the top level may also be an **array of
profiles**, each bound to one or more outputs by name, so every monitor can
have its own modules, height and formats. See
[Multi-Monitor Configuration](/bar/multi-monitor-configuration) for the
profile syntax and examples.

## Bar Options

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `height` | int | `30` | Bar height in logical pixels |
| `layer` | string | `top` | Layer: `top`, `overlay` or `bottom` |
| `font` | string | `Maple Mono NF CN:style=Bold:size=24` | Font family: a fontconfig name, or a font file path (starts with `/`, `~` or `./`, or ends in `.ttf`/`.otf`; optional `:size=N`). The only place the family is set: `font-family` is not accepted in CSS |
| `buffer-scale` | int | `1` | HiDPI multiplier on top of the output's Wayland scale; leave `1` to follow the display scale automatically |
| `css` / `style` | string | — | Path to the CSS style file (overrides the default location) |
| `ellipsis` | string | `...` | Marker for text cut by `max-length` / CSS `max-width` / CSS `width`; `""` cuts without a marker (see [`ellipsis`](#ellipsis)) |
| `scroll-interval` | int (ms) | `0` | Debounce window for scroll actions (see below) |
| `hover-delay` | int (ms) | `500` | How long the pointer must rest on a module before its [`format-hover`](#format-hover) shows; `0` is immediate, at most `60000`. Does not change the tooltip delay |
| `smooth-scrolling-threshold` | float | `5.0` | Pointer-axis distance that produces one synthetic scroll step |
| `sys-interval` | int (s) | `2` | Default refresh interval for polled modules (`cpu`, `memory`, `network`, `battery`, `clock`) |
| `modules-left` | array | — | Modules anchored to the left edge |
| `modules-center` | array | — | Modules forced to the true screen center |
| `modules-right` | array | — | Modules anchored to the right edge |

### Empty-space actions

`on-click`, `on-click-middle`, `on-click-right`, `on-scroll-up` and
`on-scroll-down` set at the top level apply to the empty space of the bar, the
area not covered by any module. They use the same command syntax as
[Module actions](#module-actions). The top-level `scroll-interval` and
`smooth-scrolling-threshold` apply to these scrolls. A tap on a touchscreen
counts as a left click.

```jsonc
{
    "on-click-right": "wlogout",
    "on-scroll-up": "mmsg dispatch viewtoleft_have_client",
    "on-scroll-down": "mmsg dispatch viewtoright_have_client"
}
```

In a multi-monitor profile array, set them in each profile that needs them.

### Module placement

Any module can be placed in `modules-left`, `modules-center` or
`modules-right`. When `modules-center` is non-empty, those modules are
centered and the left/right groups only take the remaining space on their
own side. Without center modules the left group expands toward the right
group (the window module absorbs the squeeze).

```jsonc
{
    "modules-left": ["workspaces", "layout", "window"],
    "modules-center": [],
    "modules-right": ["memory", "wireplumber", "battery", "clock#time"]
}
```

## Layouts

A layout is a set of modules-left/center/right section. List them in `layouts`
(up to 9); the first one is the default. Module settings are shared by all
layouts. A module listed in different containers is styled by the first layout that
lists it.

A config without `layouts` can keep using top-level `modules-*` lists as its only
layout. When `layouts` is present, top-level `modules-*` lists are ignored.

`"layout/<name>"` in a `modules-*` list inserts, at that position, the modules of
the same list from the layout called `<name>` (`modules-left` copies its
`modules-left`, and so on). Add `:left`, `:center` or `:right` to copy a specific
list instead, e.g. `"layout/extra:left"`. References may nest; unknown names and cycles are
skipped.

```jsonc
"layouts": [
    { "name": "main", "modules-right": ["cpu", "layout/extra", "clock#time"] },
    { "name": "stats", "modules-right": ["memory", "battery"] }
]
```

Here `main` shows `cpu`, `memory`, `battery`, `clock#time`.

Switch with the action `@layout:next`, `@layout:prev`, `@layout:default` or
`@layout:<name>` in any `on-click*` / `on-scroll*` key, or send `SIGUSR2` for
the next layout on all bars (`pkill -USR2 -x mangobar`).

To run something and then switch, write the layout first and the command after a
`;`, e.g. `"on-click": "@layout:system; notify-send hi"`. The bar starts the
command and switches without waiting for it to finish.

Switching rolls the bar vertically: `next` rolls up and `prev` rolls down. A
side (left, center or right) with the same modules in the same order in both
layouts does not move. Tune it with `layout-rotate`:

| Key | Default | Values |
|-----|---------|--------|
| `duration` | `120` | ms, up to 5000; `0` is instant |
| `easing` | `"ease-in-out"` | `linear`, `ease`, `ease-in`, `ease-out`, `ease-in-out` |
| `interval` | `0` | seconds between automatic switches; `0` is off |
| `pause-on-hover` | `true` | hold the layout while the pointer is on the bar |

```jsonc
"layouts": [
    { "name": "main", "modules-left": ["workspaces"], "modules-right": ["clock#time"] },
    { "name": "system", "modules-right": ["cpu", "memory"] }
]
```

## Common Module Options

Every module accepts the following options:

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `format` | string | module-specific | Display format; see each module page for placeholders |
| `format-alt` | string | — | Alternate format; a left click toggles between the two |
| `format-hover` | string | — | Format shown while the module is hovered; see [`format-hover`](#format-hover) |
| `max-length` | int (px) | `0` (unlimited) | Maximum rendered text width in pixels; longer text is cut and marked with the `ellipsis` |
| `ellipsis` | string | global value | Marker appended to text cut by `max-length` or CSS `width`/`max-width`; overrides the global `ellipsis` |
| `scroll-interval` | int (ms) | global value | Per-module scroll debounce override |
| `smooth-scrolling-threshold` | float | global value | Per-module smooth-scroll threshold override |
| `on-click` | string | — | Command run on left click |
| `on-click-middle` | string | — | Command run on middle click |
| `on-click-right` | string | — | Command run on right click |
| `on-scroll-up` | string | — | Command run on scroll up |
| `on-scroll-down` | string | — | Command run on scroll down |

See [Module actions](#module-actions) for the command syntax.

### `max-length`

`max-length` limits the **rendered pixel width** of the module text
(`0` = unlimited). Truncated text gets the configured [`ellipsis`](#ellipsis) suffix (`...` by default).

```jsonc
"window": {
    "format": "{}",
    "max-length": 300
}
```

### `ellipsis`

String used to mark text that is cut to fit `max-length` (or a CSS `width` /
`max-width`). It can be set at the top level for every module and overridden
per module. The default is `...`; an empty string cuts the text without any
marker. The marker's width counts towards the limit.

```jsonc
{
    "ellipsis": "…",
    "window": { "max-length": 300 },
    "mpd": { "max-length": 200, "ellipsis": " >" },
    "clock": { "ellipsis": "" }
}
```

### `scroll-interval`

Debounces repeated scroll events: scrolls inside the interval keep resetting
the timer, so a continuous scroll only triggers once. It can be set at the
top level or per module:

```jsonc
"workspaces": {
    "scroll-interval": 100,
    "on-scroll-up": "mmsg dispatch viewtoleft_have_client",
    "on-scroll-down": "mmsg dispatch viewtoright_have_client"
}
```

### `smooth-scrolling-threshold`

Controls how much continuous pointer-axis motion (e.g. a touchpad two-finger
gesture) produces one scroll action. Motion is accumulated independently for
horizontal and vertical axes; amounts below the threshold are kept for the
next frame. Discrete mouse-wheel steps always use their protocol-provided
step count.

```jsonc
"backlight": { "smooth-scrolling-threshold": 5.0 }
```

### `interval` (polled modules)

The `cpu`, `memory` and `network` modules refresh on a fixed interval. Set
`interval` (seconds) on a module to override the global `sys-interval` for
that module only; `0` or an omitted key falls back to the global value.

```jsonc
"sys-interval": 2,      // default for every polled module

"cpu":     { "format": " {load}%", "interval": 1 },
"memory":  { "format": " {}%",     "interval": 5 },
"network": { "format": " {ifname}", "format-alt": "↓{down} ↑{up}", "interval": 1 }
```

`cpu` usage is a rate averaged over the interval, and `network` up/down
speeds are averaged over the interval as well, so larger intervals give
steadier readings. The `network` module additionally re-detects its interface
immediately on network `udev` events, so a link change does not have to wait
for the next interval. Modules not listed above ignore `interval`:
`wireplumber` and `backlight` update on system events, while `battery` and
`clock` follow the global `sys-interval`.

### `format-alt`

Any module with a `format` can define `format-alt`; a left click toggles
between the two formats (the module's `on-click` command still runs if
configured).

```jsonc
"network": {
    "format": "{icon} {ifname}",
    "format-alt": "↓{down} ↑{up}"
}
```

### `format-hover`

`format-hover` replaces a module's text once the pointer has rested on it for
`hover-delay` milliseconds, and the normal text returns when the pointer
leaves. It takes the same placeholders as that module's `format`.

```jsonc
"hover-delay": 800,
"cpu":        { "format": " {load}%", "format-hover": "load {load}" },
"clock#time": { "format": " {:L%H:%M}", "format-hover": " {:L%H:%M:%S}" }
```

- Works on every text module, including `clock#date`, `battery#<device>`
  (which falls back to `battery`) and `custom/<name>` (`{}` is the command
  output). `workspaces` and `tray` do not support it.
- While shown it takes precedence over `format-alt` and the state formats
  (`format-muted`, `format-wifi`, ...).
- A click brings the normal text back until the pointer leaves the module and
  returns. Scrolling keeps the hover text.
- The module grows to fit longer text but does not shrink below its previous
  width, so it cannot move out from under the pointer. `max-length` and CSS
  `width` / `max-width` still apply.
- A tooltip, if the module has one, still appears on its own delay.

## Example

See the bundled [`config.jsonc`](https://github.com/mangowm/mangobar/blob/main/config.jsonc)
for a complete example, and [Styling](/bar/styling) for the CSS side.

## Module actions

Actions are configured through each module's `on-click` / `on-click-middle` /
`on-click-right` / `on-scroll-up` / `on-scroll-down` fields.

| Command | Behavior |
| --- | --- |
| `@view` | Switch to a tag over IPC (tags module) |
| `@toggle` | Toggle a tag over IPC (tags module) |
| `@mute` | Toggle mute of the default audio sink (wireplumber module) |
| `@switch` | Cycle the default audio output: next available port of the current device, then the next sink, wrapping around (wireplumber module) |
| `@ipc:xxx` | Send `xxx` verbatim over the compositor IPC socket |
| anything else | Run via `/bin/sh -c` |

```jsonc
"layout": {
    "format": "{}"
},
"window": {
    "format": "{}",
    "on-click": "bash ~/.config/mango/scripts/screenshot.sh",
    "on-click-right": "python /home/wrq/tool/ocr.py"
},
"workspaces": {
    "on-click": "activate",
    "on-click-right": "toggle",
    "on-scroll-up": "mmsg dispatch viewtoleft_have_client",
    "on-scroll-down": "mmsg dispatch viewtoright_have_client"
}
```

`@ipc:` commands are useful for controlling the compositor directly, e.g.

```jsonc
"tags": {
    "on-click": "activate",
    "on-click-right": "toggle"
}
```

The special `activate` / `toggle` values are translated to the mangowm IPC
commands `@view` and `@toggle` respectively.

## Tooltips

Hovering a module shows a tooltip right under it.
Every module accepts these options:

| Option | Type | Description |
| --- | --- | --- |
| `tooltip-format` | string | Tooltip text; supports the module's own placeholders and `\n` for new lines |
| `tooltip` | bool | Set to `false` to disable the tooltip for this module |
| `tooltip-max-length` | int (chars) | Max characters per tooltip line for this module; longer lines are cut with the `ellipsis`. `0` = unlimited. Overrides the global value |

The same `tooltip-max-length` key at the top level of the config sets the
default for all modules (default `0`, unlimited).

`clock` / `clock#date` uses the same `{:%...}` syntax as `format`. `tags` adds
`{tag}` and `{state}` (`active`, `occupied`, `empty`, `urgent`, `overview`),
`title` adds `{appid}`, and custom modules have `{text}`. `tray` has no `tooltip-format`: its items use `item-tooltip-format` (with `{id}`, `{name}` and `{title}`), see [Tray](modules/tray.md).

Only `clock`, `window` and `network` show a built-in tooltip by default;
all other modules only display it when `tooltip-format` is set.

```jsonc
"cpu": { "format": "{usage}%", "tooltip-format": "Load: {load}" },
"battery": { "tooltip-format": "{status}, {percent}%" }
```

## Hot reload

mangobar can re-apply the config and style without restarting the bar
Hot reload is off by default; enable them with a top-level options:

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `hot-reload-config` | bool | `false` | Reload when the config file changes |
| `hot-reload-style` | bool | `false` | Reload when the CSS file (or a CSS `@import`) changes |

```jsonc
{
  "hot-reload-config": true,
  "hot-reload-style": true
}
```

With this option off, changes to the file are ignored until the next restart
or `SIGUSR1`. In profile mode (a root array) the options are read from the first profile.

Send `SIGUSR1` to reload both at any time, regardless of these options:

```sh
pkill -USR1 mangobar
```

The new files are parsed first and only swapped in if they are valid. If the
config or CSS has an error, the bar keeps running with the previous settings
and the reason is printed to stderr. Symlinked files (dotfile managers, Nix)
are followed, and editors that save through a temporary file work too.

Keep in mind:

- Format-alt toggles are reset on reload.
- Custom module commands run again right after a reload; their last output is
  kept meanwhile.
- The built-in default config/style is used (and reloaded on `SIGUSR1`) when no
  file is found at startup; files created later are not picked up on their own.
