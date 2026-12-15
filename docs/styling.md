---
title: Styling
description: Style mangobar modules using its supported CSS subset.
---

`~/.config/mangobar/style.css` supports a small, focused CSS subset.

## Supported Properties

| Property | Description |
| --- | --- |
| `color` | Foreground color |
| `background` / `background-color` | Background (solid color or `linear-gradient`) |
| `padding` / `padding-left` / `padding-right` | Inner spacing |
| `margin` / `margin-top` / `margin-left` / `margin-right` | Outer spacing |
| `border-radius` | Corner radius (`-1` = pill, `0` = square) |
| `width` | Fixed width of a module or `#tooltip`, not counting its border: the border is added outside it, so the room for text is always `width` minus padding (and margins, for modules) however thick the border is. Shorter text is aligned inside (see `text-align`), longer text is cut with `...` (tooltips wrap). Overrides `min-width` / `max-width`. `auto` or `0` clears it |
| `min-width` | Minimum module width |
| `text-align` | `left`, `center` or `right`: where text sits when the box is wider than the text. Default: centered for tags/layout, left for others. Tooltips: also aligns wrapped/multi-line text (default centered box) |
| `max-width` | Maximum module width; longer text is cut with `...` (tooltips wrap instead). Includes padding and margins, like `min-width` |
| `font-family` / `font-size` | Font settings (global only) |
| `font-weight` | Per module (`#layout { font-weight: bold }` leaves `#tags` alone). Set on `*` or `#bar` it is the default for every module; `#menu` and `#tooltip` have their own |

## Transitions and animations

```css
#tags {
    transition: background 200ms ease, color 200ms ease, border-radius 250ms ease-out;
}
#tags.active { border-radius: 4px; }

@keyframes blink {
    50% { background: #cc241d; color: #fbf1c7; }
}
#tags.urgent { animation: blink 1s ease-in-out infinite; }
```

- Animatable: `color`, `background` (including two-color gradients),
  `border-radius`, `padding`, `margin-left`/`margin-right`, `min-width`.
- `transition: <property|all> <duration> [timing] [delay]`, comma separated (up to 4).
- `animation: <name> <duration> [timing] [delay] [count|infinite] [direction]`,
  one animation per rule.
- Timing: `linear`, `ease`, `ease-in`, `ease-out`, `ease-in-out`,
  `cubic-bezier()`, `steps()`.
- Not supported: longhands such as `transition-duration`, `animation-fill-mode`,
  and animating `#bar`, `#tray`, `#tooltip` or menus.
- `min-width` is still forced to the bar height for `#tags` and `#layout`, as
  before. An explicit `width` is honoured as written, even below the bar height.
- `width` is not animatable, and it overrides `min-width`; to animate a module's
  size, transition `min-width` and leave `width` unset.
- An `infinite` animation keeps redrawing the bar, which is a bit expensive for cpu.

## Colors

Colors can be written as `#hex` values (`#RGB`, `#RRGGBB`, `#AARRGGBB`),
`@define-color` variables, `mix()` / `shade()`, or the keywords `transparent`
and `none` (both fully transparent). Variables may hold any of these, e.g.
`@define-color clear transparent;`. Alpha is honoured on modules, tooltips
and popup menus.

```css
@define-color color-workspace-button-bg #504945;
@define-color color-gradient-fade #fbf1c7;

#tags {
    background-color: @color-workspace-button-bg;
    color: #ebdbb2;
}
```

## Gradients

Backgrounds accept real two-color `linear-gradient`:

```css
background: linear-gradient(to top, #504945, mix(#504945, #fbf1c7, 0.3));
```

Directions: `to top`, `to bottom`, `to left`, `to right` (default `to
bottom`). Color stops can use `@vars` and `mix(color1, color2, ratio)`:

```css
#workspaces button:hover {
    background: linear-gradient(to top, @color-workspace-button-hover-bg, mix(@color-workspace-button-hover-bg, @color-gradient-fade, 0.25));
    color: @color-workspace-button-hover-fg;
}
```

## Selectors

| Selector | Applies to |
| --- | --- |
| `*` | All modules (global defaults) |
| `#module` | A module, e.g. `#cpu`, `#battery`, `#clock.date` |
| `#module.state` | A module state, e.g. `#tags.active`, `#tags.urgent` |
| `#custom-<name>` | A custom module |
| `#workspaces button` | Alias for `#tags` |
| `#workspaces button:hover` | Alias for `#tags:hover` (real hover state) |

CSS priority is `$MANGOBAR_CSS` > `~/.config/mangobar/style.css`.

### Tag states

| State | Meaning |
| --- | --- |
| `#tags.active` | Focused tag |
| `#tags.occupied` | Tag with visible clients |
| `#tags.urgent` | Tag with an urgent client |
| `#tags.empty` | Empty tag |
| `#tags:hover` | Tag under the pointer |

### Network states

States can be combined: a connected wifi link matches both
`#network.connected` and `#network.wifi`.

| State | Meaning |
| --- | --- |
| `#network.connected` | An interface is up (default route present) |
| `#network.disconnected` | No active interface |
| `#network.wifi` | The active interface is wireless |
| `#network.ethernet` | The active interface is wired |

## Full example

See the bundled [`style.css.example`](https://github.com/mangowm/mangobar/blob/main/style.css.example).

## Tooltips

Tooltips are styled with `#tooltip`. Each property falls back to `#bar`, then to
`*`, and then to the built-in defaults, so a tooltip with no rules of its own
follows the bar style.

Supported properties: `color`, `background` (alpha can be used),
`border-color`, `border-radius` (`-1` gives a pill shape), `min-width` (text stays centered),
`padding`, `padding-left`, `padding-right`, `width`, `min-width`, `max-width`, `text-align`,
`font-family`, `font-size` and `font-weight`.
Font settings not set in `#tooltip` follow the bar's global font.

```css
#tooltip {
    background: #201b14;
    color: #c3b695;
    border-color: #8baa9b;
    border-radius: 6px;
    padding-left: 8px;
    padding-right: 8px;
    font-family: "JetBrains Mono";
    font-weight: bold;
    font-size: 12px;
}
```

### Per-module tooltips

Tooltips can be styled per module with descendant (`#cpu #tooltip`) or child
(`#cpu > #tooltip`) selectors. They apply on top of the global `#tooltip` rules,
and support the same properties, including fonts. `#tags` also answers to
`#workspaces`. Selector lists with commas work as usual.

```css
#tooltip { background: #201b14; color: #c3b695; }
#cpu #tooltip, #memory > #tooltip { border-color: #fb4934; font-size: 14px; }
#battery > #tooltip { color: #b8bb26; font-weight: bold; }
```

Other `#a #b` / `#a > #b` selectors are only supported with `#tooltip` as the
last part. `#bar #module` is accepted and treated as `#module`.

## Borders

Modules, the tray and tooltips support borders, all sides at once or each side
separately (top, right, bottom, left):

```css
#cpu     { border: 2px solid #fb4934; }
#clock   { border-bottom: 2px solid @color-accent; }
#battery { border-width: 1px 2px 3px 4px; border-color: #b8bb26; }
#tags.active { border-left: 3px solid #d79921; border-radius: 4px; }
#cpu > #tooltip { border: 2px solid #83a598; }
#memory #tooltip { border-top: 3px solid #fabd2f; border-bottom: none; }
```

| Property | Notes |
| --- | --- |
| `border` | `<width> [style] [color]`; width defaults to 1px, `none` removes it |
| `border-top` / `-right` / `-bottom` / `-left` | Same shorthand for one side |
| `border-width` | 1 to 4 values (top right bottom left), also `border-<side>-width` |
| `border-color` | One color, also `border-<side>-color`; `#hex` or `@var` |
| `border-style` | `none` / `hidden` removes the border; other styles draw solid |

- Borders are drawn inside the box and don't change its size; use `padding` to
  keep text clear of them. (With `width` set the border is added outside the
  width instead, and text is inset by border + padding.)
- Without a color, a module border uses its text color. Tooltips keep their
  default 1px grey border unless set; `border-color` now honors alpha.
- Corners follow `border-radius`; sides with different widths or colors meet on
  a diagonal. Borders are not animatable.

## Hover

Any bar module can have `:hover` rules, applied while the pointer is over it.
They are layered on top of the module's normal style, so only the properties
you list change (tags keep their existing `#tags:hover`).

```css
#cpu:hover, #clock:hover {
    background: shade(@color-bg, 1.3);
    color: #fbf1c7;
    border-bottom: 2px solid #d79921;
    transition: background 150ms ease;
}
```

## Color functions

Anywhere a color is accepted (`color`, `background`, borders, gradient stops):

| Function | Result |
| --- | --- |
| `mix(a, b, t)` | Blend of two colors, `t` from 0 to 1 |
| `shade(color, f)` | GTK-style: lightness and saturation scaled by `f` (`> 1` lighter, `< 1` darker); alpha is kept |

Both take `#hex`, `@variables`, or each other, e.g.
`shade(mix(@a, @b, 0.5), 1.2)`.
