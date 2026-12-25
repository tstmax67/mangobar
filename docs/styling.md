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
| `font-size` | Per module (`#clock { font-size: 14px }`) and per container (`#modules-left *`, `#modules-left > *`). Set on `*` it is the default size. The font family is set in the config file (`font`), not in CSS |
| `gap` | Space in px between the children of a container (`#modules-left`, `#modules-center`, `#modules-right`) or of the `#workspaces` group (between tag buttons). |
| `font-weight` | Per module (`#layout { font-weight: bold }` leaves `#tags` alone). Set on `*` or `#bar` it is the default for every module; `#menu` and `#tooltip` have their own |

## Containers: `#modules-left`, `#modules-center`, `#modules-right`

```css
#modules-left { background: #282828; padding: 0 6px; border-radius: 10px; }
```

Each is a box around that section's modules (no box without rules or visible
modules). Background, border, padding, margin, width, etc. apply to the box only
and are drawn behind the modules. Nothing is inherited by the modules inside.
`*` reaches containers with the properties they support (gap, background, border, border-radius, padding, margin, width / min / max-width, transition, animation); `#bar *` and `#modules-*` rules override it. `#bar` takes background, border, radius and margin from `*`, `#tooltip` takes color, background, border, radius, padding, width, text-align, and `#workspaces` takes the container set, without any width properties.
`#bar *` is the default style of all three containers: it is applied to each of
them before its own `#modules-*` rule, and every container gets a box (when it
shows modules). It does **not** style the modules inside. To set a default for
modules, use `*` or `#modules-left *` (the modules of one container).

```css
#bar * { background: #282828; padding: 0 6px; border-radius: 10px; }
#modules-right { background: #3c3836; } /* overrides #bar * for this container */
```

`#bar *` has no states: `#bar *:hover` does nothing. States / `:hover` and `margin-top`
are not supported on them.

`width` / `max-width` limit the room for the modules.
A module that does not fit whole is not drawn,
nor are those after it (the tag group counts
as one).

Containers can `match()` each other only, modules cannot `match()` a container.

## Excluding modules from `*`: `:not(#id)`

A `*` rule can skip modules by id, alone or per container; several `:not()`
can be chained:

```css
#modules-left *, #modules-right *:not(#mpd) { text-align: center; }
*:not(#clock):not(#cpu) { color: #ebdbb2; }
```

It applies in every state (`:hover` included). Only ids are supported on `*`;
`:not(.class)` stays for module rules (`#battery:not(.charging)`).

## match(): copy a style from another module

```css
#overview { width: match(#workspaces); padding: match(#tags); }
```

`match(#module)` makes a property take the value of the same property of
another module. Supported: `width`, `min-width`, `padding` (`padding-left`,
`padding-right`), `font-weight`, `color`, `background`, `background-color`,
`text-align`, `border-radius`, `margin` (`margin-left`, `margin-right`),
`max-width`, `transition`, `animation`, and the border properties (`border`,
`border-width`, `border-color` and the per-side `border-top`,
`border-left-width`, `border-bottom-color`, ...). Any other property is ignored with a warning.
`font-size` is not copied,
`margin-top` is not supported because modules
have no top margin. The target can be any module id: `#cpu`, `#mem`, `#network`,
`#clock`, `#clock.date`, `#workspaces`, `#tags`, `#overview`, `#battery`,
`#battery#<name>`, `#custom-<name>`, ... It works in state and `:hover` rules
too (`#overview:hover { min-width: match(#cpu); }`), and a number written after a `match()` replaces
it (the last declaration wins)
Not allowed in `*`, `#bar` or `#tooltip` rules, and `#bar` / `#tooltip` cannot be
targets (ignored with a warning).

| Property | Value taken |
| --- | --- |
| `width`, `min-width` | The target's **outer width in the current layout** (text + padding + margins, or its fixed `width` / `min-width`), measured on every redraw, so it follows the text. For `width`, the module's own border is subtracted, because `width` does not count it |
| `padding`, `font-weight` | The target's resolved value, copied once when the style is loaded. State rules of the target are not followed |
| `margin`, `max-width`, `transition`, `animation` | Same: the target's resolved value. `animation` takes the whole animation (name, duration, ...); a later `animation-*` property replaces the match |
| `color`, `border-radius`, `border-*` | Same: the target's resolved value (borders side by side: `border-left: match(#x)` takes the left width and color of `#x`; an unset border color stays "text color") |
| `background` | The whole background of the target: color and gradient |
| `background-color` | Only the color layer of the target's background (under the module's own gradient, if any). With both, the color is applied after the whole background |
| `text-align` | The target's alignment as drawn, so a target without `text-align` gives `center` for `#tags` / `#layout` / `#overview` and `left` for the others |

What the target's width is:

- **Single module:** the width of its entry. With several instances
  (`battery#BAT0` / `battery#BAT1` under `#battery`, two clocks) the widest.
- **`#workspaces`:** the width of all visible tag buttons (their padding,
  margins and the `#workspaces` gap included), which is always the content
  width of the group: `width` / `min-width` / `max-width` are not supported on
  `#workspaces`. Group margin and padding are not
  part of it. Without a group box (no background, border, padding or margin on
  `#workspaces`) it is just the row of buttons.
- **`#tags`:** the widest visible tag button. Its padding and
  font-weight come from the plain `#tags` rule (not a state).
- **`#overview`:** the overview label.
- **Hidden or empty target: 0** (the module is not shown, its text is empty,
  it is not in the bar).
  The one exception is the tag group while the overview is shown: `#workspaces`
  and `#tags` are measured as if the tags were shown, so
  `#overview { min-width: match(#workspaces) }` gives the label the width of
  the group it replaces instead of always 0.
- `#title` is measured at its natural width, before it is squeezed to fit.
- `#tags` and `#layout` keep their bar-height minimum under `min-width: match()`.
- `width: match()` fixes the box width like a plain `width`: longer text is
  cut with `...`.

Targets that match something themselves are resolved first (chains work).

Loops are ignored: if modules match each other (`#a` -> `#b` -> `#a`, longer
cycles, `#a` matching itself, or `#tags` matching `#workspaces`, which is
sized from its tags), the `match()` values in the loop are dropped, so the
properties keep their other value, and one warning is printed to stderr, e.g.
`mangobar: match() loop: #a -> #b -> #a ignored`. Loops are looked for in the
whole style sheet, whatever state a rule is for. An unknown target is ignored
with one warning too. A warning is printed once, not on every redraw.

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
| `#tray-item` | Every pinned tray icon (see [Tray](modules/tray.md#styling-pinned-items)) |
| `#tray-item.<name>` | One pinned tray icon, by its Id or Title |
| `#tray-popup-item` | The cell behind each icon in the tray popup |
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
`font-size` and `font-weight`.
Font settings not set in `#tooltip` follow the bar's global font. The font family is set only by `font` in the config file.

```css
#tooltip {
    background: #201b14;
    color: #c3b695;
    border-color: #8baa9b;
    border-radius: 6px;
    padding-left: 8px;
    padding-right: 8px;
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

## Panel

| Selector | States | Properties |
| --- | --- | --- |
| `#panel-tab` | `.active`, `:hover` | `margin`, `padding` (without `:hover` / `:focus`), `border-*`, `background`, `background-color`, `color`, `font-size`, `font-weight` |
| `#panel-button` | `:hover` | `border-*`, `background`, `background-color`, `color`, `font-size`, `font-weight` |
| `#panel-button-forget`, `-connect`, `-cancel`, `-qr`, `-pair`, `-unpair`, `-confirm` | `:hover` | `border-*`, `background`, `background-color`, `color`, `font-size`, `font-weight`; override `#panel-button` |
| `#panel-search` | `:hover`, `:focus` | same; `color` / `font-*` only without a state |
| `#panel-password` | `:focus` | same as `#panel-search` |
| `#panel-password-eye` | `:hover` | `color`, `font-size`, `font-weight`, `border-*`, `background`, `background-color` |
| `#panel-copy`, `#panel-disconnect` | `:hover` | same as `#panel-password-eye` |
| `#panel-header` | | `color`, `font-size`, `font-weight` |
| `#panel-subheader` | | `color`, `font-size`, `font-weight` |
| `#panel-status` | | `color`, `font-size`, `font-weight` |
| `#panel-dns` (whole table) | | `border-*`; radius rounds the outer corners only, row dividers follow the top border |
| `#panel-dns-row` | | `background`, `background-color` |
| `#panel-dns-row-name`, `#panel-dns-row-value` (left, right text) | | `color`, `font-*` |
| `#panel-entry` | `.open`, `:hover` | `border-*`, `background`, `background-color` |
| `#panel-info` | | `border-*`, `background`, `background-color` |
| `#panel-info-text` | `:hover` | `color`, `font-size`, `font-weight` |
| `#panel-entry-icon`, `#panel-entry-icon-right`, `#panel-entry-title`, `#panel-entry-sub` | | `color`, `font-size`, `font-weight` |
| `#panel-refresh` | `:hover`, `.disabled` | `color`, `font-size`, `border-*`, `background`, `background-color` |
| `#panel` | | `border-*`, `background`, `background-color`, `margin`, `padding` |
| `#panel-toggle` | `.active` (on), `:hover`, `.disabled`, `.busy` | `border-*`, `background`, `background-color` |
| `#panel-toggle-knob` | `.active` (on), `:hover`, `.disabled`, `.busy` | same |

`margin-top` is the gap below the bar, the other sides are the
minimum distance to the screen edge.
A toggle that is off uses `.disabled` too, and can still be clicked to turn
it on. A toggle is `.busy` while switching and ignores clicks; `.disabled` styles
apply to it too, with `.busy` on top.

```css
#panel-tab { color: #908caa; border-radius: 8px; }
#panel-tab.active { background: #8b5cf6; color: #ffffff; }
#panel-tab:hover { border: 1px solid #c4a7e7; }
#panel-search:focus { border: 1px solid #8b5cf6; }
#panel-header { font-size: 16px; }
#panel-subheader { color: #c4a7e7; }
#panel-refresh.disabled { color: #56526e; }
#panel-refresh:hover { background: #393552; }
#panel { border-radius: 12px; padding: 12px; margin: 6px 8px; }
#panel-toggle { border-radius: 10px; }
#panel-toggle.active { background: #8b5cf6; }
#panel-toggle-knob { border-radius: 8px; background: #ffffff; }
```
