---
title: WirePlumber
description: Options and usage for the WirePlumber module in mangobar.
---

Shows the default PipeWire sink volume, mute state and Bluetooth marker. It
talks to WirePlumber through its native API (libwireplumber) and updates
immediately on external changes.

```jsonc
"modules-right": ["wireplumber"],

"wireplumber": {
    "format": "{icon} {volume}% {bt}",
    "format-muted": " {volume}% {bt}",
    "format-disconnected": "{icon}",
    "format-icons": {
        "headphone": "󰋋",
        "speaker": "󰓃",
        "bluetooth-earphone": "󰋋",
        "bluetooth-speaker": "󰓃",
        "default": ["󰝟", "󰕿", "󰕾"]
    },
    "icon-bluetooth": "󰂯",
    "scroll-step": 5,
    "max-volume": 150
}
```

## Options

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `format` | string | empty | Normal format (see placeholders). If nothing is set the module shows no text but stays visible |
| `format-muted` | string | `format` | Format used while muted |
| `format-disconnected` | string | `format` | Format used while WirePlumber is unreachable or there is no default sink |
| `tooltip-muted` | string | `tooltip-format` | Tooltip used while muted |
| `tooltip-disconnected` | string | `tooltip-format` | Tooltip used while disconnected |
| `format-icons` | object | see below | Icons per device type (see [Format icons](#format-icons)) |
| `icon-muted` | string | — | Icon used when muted |
| `icon-bluetooth` | string | — | Bluetooth marker shown when the active sink is a BT device |
| `scroll-step` | number | `5` | Percentage points to change per wheel tick |
| `max-volume` | number | `100` | Maximum volume percent reachable by scrolling |
| `on-scroll-up` / `on-scroll-down` | string | — | Custom commands that replace the built-in wheel handling |

The module controls the default sink directly through mangobar's wireplumber
connection (cubic scale, same as `wpctl`). Volumes above 100% are displayed as their actual value. Configuring
either scroll command replaces both built-in scroll directions; commands may
use the other common action options such as `on-click`.

## Format icons

`format-icons` picks the `{icon}` by the type of the active output device.
Each value is either a single icon or an array of level icons (lowest to
highest volume). An entry holds at most 5 icons: the first 5 are used and any
extra icons are ignored.

| Key | Used when the default sink is |
| --- | --- |
| `headphone` | wired headphones/headset |
| `speaker` | speakers |
| `bluetooth-earphone` | a Bluetooth headphone/earphone/headset (`bluetooth-headphone` is accepted as an alias) |
| `bluetooth-speaker` | a Bluetooth speaker |
| `default` | anything else, and any key above that is not set |

The device type is taken from the sink's active port (so switching between
speakers and headphones on the same sound card is detected), then from its
`device.form-factor` and `device.icon-name`. If `default` is omitted the
built-in `["󰝟", "󰕿", "󰕾"]` is used. While muted, `icon-muted` is used instead.

## Placeholders

| Placeholder | Description |
| --- | --- |
| `{}` / `{volume}` / `{percent}` | Volume percent |
| `{icon}` | Icon from `format-icons` for the active device, selected by level |
| `{bt}` / `{bluetooth}` | Bluetooth marker (empty when not a BT sink) |

## Styling

`#wireplumber` styles the module; `#wireplumber.muted` is applied on top of it
while the default sink is muted (it also supports `#wireplumber.muted:hover`).
`#wireplumber.disconnected` is applied while wireplumber is not running, the
connection was lost, or there is no default sink (it also supports
`#wireplumber.disconnected:hover`). In that state `format-disconnected` and
the `default` icon of `format-icons` (nothing if unset) are used, with `{volume}` as `0` and `{bt}` empty.

```css
#wireplumber {
    background: linear-gradient(to top, #e3ac2b, mix(#e3ac2b, #fbf1c7, 0.3));
    color: #1b1a1a;
}

#wireplumber.muted {
    background: #504945;
    color: #a89984;
}

#wireplumber.disconnected {
    background: #3c3836;
    color: #7c6f64;
}
```
