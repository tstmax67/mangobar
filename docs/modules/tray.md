---
title: Tray
description: Options and usage for the Tray module in mangobar.
---

StatusNotifierItem system tray (DBusMenu), with a side-opening context menu.
The bar shows a single button; clicking it opens a popup grid of the tray icons
(below the bar; above it for a bottom bar). Individual items can be pinned to
the bar itself or hidden completely (see `pinned` / `hidden` below). Left/middle-click an icon to activate
it, right-click to open its menu; clicking outside closes the popup.

```jsonc
"modules-right": ["tray"],

"tray": {
    "icon-size": 25,
    "pinned": ["nm-applet", "blueman*"],
    "hidden": ["Steam"]
}
```

## Options

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `icon-size` | int (px) | auto | Tray icon size |
| `hide-empty` | bool | `true` | Hide the button while the popup has no icons (nothing in the tray, or every item is pinned / hidden). Set it to `false` to keep the button; clicking it still toggles `format-open` / `format-closed` and the `open` state, but never shows an empty popup |
| `format-open` | string | `▴` | Button text while the popup is open |
| `format-closed` | string | `▾` | Button text while the popup is closed |
| `pinned` | string array | `[]` | Items shown as icons in the bar instead of the popup |
| `pinned-position` | `"left"` \| `"right"` | `"right"` | Side of the popup button the pinned icons are drawn on |
| `hidden` | string array | `[]` | Items shown nowhere; wins over `pinned` |
| `item-tooltip-format` | string | none | Tooltip of a pinned icon or a popup icon; placeholders `{id}`, `{name}`, `{title}` |

## Pinned and hidden items

Each entry in `pinned` / `hidden` is a pattern matched against the item's
StatusNotifierItem `Id` and `Title`. Matching is case-insensitive and supports
`*` and `?` wildcards, so `"discord*"` catches `discord1`, `discord2`, ...
Both options must be arrays;

Pinned icons are drawn in the bar, right of the popup button (left of it with
`"pinned-position": "left"`), and behave like
popup icons (left/middle-click activates, right-click opens the menu). The
button is only shown while at least one item is left for the popup. Hidden
items are only hidden from the bar; the application keeps running.

To find an item's name, set an item tooltip that shows it:

```jsonc
"tray": { "item-tooltip-format": "{name} ({title}) {id}" }
```

It is shown while hovering a pinned icon (under it) 
or an icon in the popup (under the popup).

`icon-size` also applies to pinned icons (default: two thirds of the bar
height). Their shared box is styled with `#tray`, like the button, unless you
style them one by one with `#tray-item` (see below).

## Styling

```css
#tray {
    background: linear-gradient(to top, #504945, mix(#504945, #fbf1c7, 0.3));
}
```

## Styling the button

While the popup is open the button gets the `open` class:

```css
#tray.open { background: #504945; }
#tray.open:hover { background: #665c54; }
```

## Styling pinned items

Each pinned icon sits in its own box, styled like a module with `#tray-item`.
Add a class of it's `Id` or `Title` to style one item,
lowercased, with every character outside `a-z 0-9 _ -` replaced by `-` (`Steam`
is `.steam`, `org.kde.foo` is `.org-kde-foo`). Use the tooltip above to see the
names. `:hover` works on both forms.

```css
#tray-item { background: #3c3836; border-radius: 6px; padding: 0 4px; }
#tray-item:hover { background: #504945; }
#tray-item.blueman { background: #458588; }
#tray-item.nm-applet:hover { border: 1px solid #b8bb26; }
```

| Property | Description |
| --- | --- |
| `background` | Solid color (gradients are not drawn) |
| `border`, `border-color`, `border-width`, per-side variants | Border |
| `border-radius` | Corner radius (`-1` = pill) |
| `padding-left` / `padding-right` (or `padding`) | Space between the box edge and the icon |
| `margin-left` / `margin-right` (or `margin`) | Space outside the box |

`width`, `min-width` and `max-width` (including `match()` of them) have no effect
on `#tray-item`: the box is always the icon plus its padding. Use `padding` to
make it wider, or `icon-size` in the module options to change the icon.

### Transitions and animations

`#tray-item` takes `transition` and `animation` (with `@keyframes`) like the
other modules, and animates the same properties they do:

| Animatable | Notes |
| --- | --- |
| `background` / `background-color` | Solid color (the gradient start is used) |
| `border-radius` | `-1` (pill) is treated as half the bar height |
| `padding-left` / `padding-right` / `padding` | Neighbouring icons move with the box |
| `margin-left` / `margin-right` / `margin` | Same |

`color` is accepted but does nothing here, since the icon is a bitmap.

```css
#tray-item {
    background: #3c3836;
    border-radius: 6px;
    padding: 0 4px;
    transition: background 150ms ease, border-radius 150ms ease, padding 150ms ease;
}
#tray-item:hover { background: #504945; border-radius: 10px; padding: 0 8px; }
#tray-item.nm-applet { animation: pulse 1.2s ease-in-out infinite; }

@keyframes pulse {
    50% { background: #458588; }
}
```

`#tray` styles only the popup button.
The icons are separated by a fixed 4px gap.

The popup is styled with `#tray-popup`, like `#tooltip`.

| Property | Description |
| --- | --- |
| `background` | Popup background (alpha works) |
| `border`, `border-color`, `border-width`, per-side variants | Border |
| `border-radius` | Corner radius (`-1` = pill); default `0` |
| `padding` | CSS order `top right bottom left` (also `padding-top` etc.) |
| `margin` | CSS order `top right bottom left` (also `margin-top` etc.). Top = distance below the bar (default `2px`, like tooltips); left / right shift the popup horizontally and keep it that far from the screen edge; bottom keeps it that far above the screen bottom |
| `gap` | Space between icons (default `0`) |

### Popup icons

Each icon in the popup sits in a square cell, styled with `#tray-popup-item`
(and `#tray-popup-item:hover` for the cell under the pointer). Only these three
properties are used:

| Property | Description |
| --- | --- |
| `background` | Cell color (alpha works; none by default) |
| `border`, `border-color`, `border-width`, per-side variants | Border (none by default) |
| `border-radius` | Corner radius (`-1` = pill); default `0` |

`width`, `min-width` and `max-width` have no effect on `#tray-popup`; the popup is sized by its icons, at most 6 per row.

```css
#tray-popup-item { border-radius: 6px; }
#tray-popup-item:hover { background: #504945; border: 1px solid #8baa9b; }
```

```css
#tray-popup {
    background: #201b14;
    border: 1px solid #8baa9b;
    border-radius: 8px;
    padding: 6px 8px;
    margin-top: 4px;
    gap: 4px;
}
```

### Context menu

The right-click menu is styled like `#tooltip`, limited to what a menu draws.
`#menu` takes `background`, `color`, `border` (per side), `border-radius`
(`-1` = pill) and `padding`; `#menuitem` takes `color`, `background` and `border-radius`, with
`#menuitem:hover` for the row under the pointer (`*:hover` applies first).

```css
#menu { background: #201b14; border: 1px solid #8baa9b; border-radius: 10px; padding: 4px; }
#menuitem { color: #ebdbb2; border-radius: 6px; }
#menuitem:hover { background: #504945; }
```
