# CustardBars

Title bars for Hyprland windows, floating ones by default. Drag a window by its
bar; its buttons can carry pictures as well as text. A see-through bar blurs
what is behind it the way Hyprland blurs behind the window, and a bar can cast
the hard drop shadow of neubrutalism. hyprcustard writes its settings to match
the app's style, but the plugin works on its own.

CustardBars began as [hyprbars](https://github.com/hyprwm/hyprland-plugins)
(BSD-3-Clause, see `LICENSE`). It differs from hyprbars as follows:

- Bars go on floating windows only, unless `floating_only` is off. A window
  gains or loses its bar as it floats or tiles.
- The blur behind a see-through bar is the one Hyprland draws behind the window,
  as large and as strong, so nothing steps where the two meet. Hyprland blurs
  less behind a window the more see-through it is, but always in full behind a
  bar drawn as a plain box.
- An unfocused window's bar dims with it (`decoration:dim_inactive`), by the
  same amount as the window, unless `dim_with_window` is off or a `no_dim`
  rule keeps the window bright. Hyprland itself dims the window and the blur
  behind it, never its decorations; a see-through bar's blur is dimmed too, so
  it goes on matching a see-through window.
- No line of the desktop shows between a bar and the rounded top corners of its
  window, where Hyprland's blur behind the window would draw over the bar.
- Buttons can show a PNG, tinted in the button's foreground color, or a
  second icon while the window is maximized, floating, fullscreen or pinned.
- A button acts when the mouse is released over it, so a press can be taken
  back by moving off the button first. It shows when it is under the pointer
  and when it is held down. Only the left button presses buttons and drags, and
  a bind of yours on a mouse button (SUPER and drag, say) works over the bar.
- A bar that is not drawn takes no clicks: on an undecorated or fullscreen
  window, or behind a lock screen.
- Buttons can have a border, a corner radius, and a hard or soft shadow.
- A bar can have a separator line, and its window a hard drop shadow.

## Install

```sh
hyprpm add https://github.com/ManofJELLO/HyprWindowShade
hyprpm enable CustardBars
```

## Configure (Lua)

```lua
hl.config({ plugin = { custardbars = {
    bar_height = 32,
    bar_color = "rgba(16c682ff)",
    col = { text = "rgba(000000ff)", button_border = "rgba(000000ff)" },
    button_radius = 4, button_border_size = 2,
    button_shadow = "hard", button_shadow_offset = 2, button_hover_lift = 2,
    window_shadow_offset = 6,
} } })

hl.plugin.custardbars.add_button({
    size = 21, bg_color = "rgba(fb4934ff)", fg_color = "rgba(000000ff)",
    image = "~/.local/share/icons/close.png",
    action = "hyprctl dispatch 'hl.dsp.window.close()'",
})
hl.plugin.custardbars.add_button({
    size = 21, icon = "□", icon_active = "▣", active_when = "maximized",
    action = "hyprctl dispatch 'hl.dsp.window.fullscreen({ mode = \"maximized\", action = \"toggle\" })'",
})
```

The first button added sits at the bar's end; later ones sit inward of it.

### `add_button` fields

| field | |
|---|---|
| `size` | required; the button's width and height |
| `action` | the command it runs |
| `bg_color`, `fg_color` | its face, and its icon (when no fg_color is given, black or white, whichever is plainer on the face) |
| `icon` | text, drawn in the bar's font |
| `image` | a PNG; its alpha is drawn in `fg_color` unless `tint = false`. Scaled by whole steps without smoothing when it can be, so pixel art stays sharp |
| `icon_size` | the icon's height; 0.62 × size when left out |
| `icon_active`, `image_active`, `active_when` | shown instead while the window is `maximized`, `floating`, `fullscreen` or `pinned` |

`hl.plugin.custardbars.set_title(window, "text")` puts a fixed title on a
window's bar; `set_title(window)` gives the window's own back.

### Options (`plugin:custardbars:`)

| option | default | |
|---|---|---|
| `enabled` | true | |
| `floating_only` | true | bars on floating windows only |
| `dim_with_window` | true | dim the bar with its window |
| `bar_height` | 30 | |
| `bar_color` | 0xff2b2b2b | |
| `bar_blur` | false | blur behind a see-through bar |
| `bar_title_enabled` | true | |
| `bar_text_font`, `bar_text_size`, `bar_text_weight` | Sans, 11, 400 | |
| `bar_text_align` | center | left or center |
| `col.text` | 0xffffffff | |
| `bar_buttons_alignment` | right | right or left |
| `bar_padding`, `bar_button_padding` | 10, 6 | |
| `bar_part_of_window` | true | |
| `bar_precedence_over_border` | true | |
| `separator_size`, `col.separator` | 0, black | the line along the bar's bottom |
| `button_radius` | -1 | -1 for round buttons |
| `button_border_size`, `col.button_border` | 0, black | |
| `button_shadow` | none | none, hard, or soft (neumorphic: dark below right, lit above left) |
| `button_shadow_offset`, `button_shadow_range` | 2, 4 | the range is the softness of a soft shadow |
| `col.button_shadow`, `col.button_shadow_light` | black, 0x30ffffff | |
| `button_hover_lift` | 0 | with a hard shadow: how far a button under the pointer rises off it. A held button is pushed into it |
| `col.button_hover`, `col.button_pressed` | 0 | laid over a button under the pointer, or held down |
| `inactive_button_color` | 0 | button faces on unfocused windows; 0 for their own |
| `icon_on_hover`, `buttons_on_hover` | false | |
| `window_shadow_offset`, `col.window_shadow` | 0, black | a hard drop shadow under a window with a bar |
| `on_double_click` | | a command |

### Window rules

`custardbars:no_bar`, `custardbars:bar_color` and `custardbars:title_color`.
