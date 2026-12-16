---
title: Battery
description: Options and usage for the Battery module in mangobar.
---

Shows charge percent and status, read from upower over d-bus. The first
power-supply battery upower reports is used unless `device` is set or
with class `battery#BAT0`, `battery#BAT1`. If no battery is found, or upower
is missing or not running, a warning is printed to stderr and the module stays
visible but empty.

```jsonc
"battery": {
    "format": "{percent}%",
    "hide-on-ac": false
}
```

## Options

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `format` | string | `{percent}%` | Display format (see placeholders) |
| `icons` | string array | none (`{icon}` is empty) | Icons shown by charge level while discharging |
| `icon-charging` | string | follows `icons` | Icon used while charging |
| `icon-full` | string | follows `icons` | Icon used when full |
| `icon-ac` | string | follows `icons` | Plug icon shown when on AC |
| `device` | string | first battery | UPower battery to use: native name (`BAT0`) or object path; `battery#BAT0` sets it implicitly |
| `hide-on-ac` | bool | `false` | Hide the module entirely while plugged in |

## Placeholders

| Placeholder | Description |
| --- | --- |
| `{}` / `{percent}` | Charge percent |
| `{icon}` | Icon by state / level |
| `{status}` | e.g. `Charging, 1 hour 5 minutes until full`, `Fully charged`, `Plugged in, not charging`, etc |
| `{power}` | Power in watts (charge/discharge rate) |
| `{ac}` | AC plug icon when plugged in |

## Styling

```css
#battery {
    background: linear-gradient(to top, #b8bb26, mix(#b8bb26, #fbf1c7, 0.3));
    color: #1b1a1a;
}
```
