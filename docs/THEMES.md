# Themes (`theme.toml`)

Switchblade reads optional color overrides from `~/.config/switchblade/theme.toml`
(or `$SWITCHBLADE_HOME/config/theme.toml`). When the file is absent, the built-in
dark, light, and Glass presets apply unchanged.

Custom themes are ignored in `--demo` and headless runs. They are reloaded at
launch, whenever user config reloads, on each summon, on `switchblade ctl
reload-theme`, and live on Linux via `inotify` as soon as `theme.toml` or the
active Omarchy theme changes — without restarting or closing the panel, and
without modifying `glass.tsv`.

## Example

Every key is optional. Omitted keys inherit from the active built-in preset.
Keys may live at the top level or under `[colors]` or `[theme]`.

```toml
appearance = "dark"

surface = "#1e1e2e"
surface_elevated = "#313244"
text = "#cdd6f4"
text_muted = "#a6adc8"
accent = "#fab387"
accent_text = "#1e1e2e"
selection = "#45475a"
border = "#cdd6f429"
success = "#a6e3a1"
warning = "#f9e2af"
danger = "#f38ba8"
```

## Keys

Color values use `#RRGGBB` or `#RRGGBBAA` hex strings. With `#RRGGBB`, `surface`
keeps the active Glass preset's opacity; with `#RRGGBBAA`, the alpha byte sets
the opacity directly. Unknown keys, other TOML tables, and malformed lines or
hex values are ignored so a bad edit never breaks the UI.

| Key | Value | Applies to |
| --- | --- | --- |
| `appearance` | `"dark"` or `"light"` | Base polarity and built-in Glass preset form (otherwise derived from `surface` or Settings) |
| `follow_omarchy` | `true` or `false` | Linux only; see below |
| `surface` | hex | Panel background and base/sunken surfaces |
| `surface_elevated` | hex | Raised surfaces, cards, overlays, popovers, and keycaps |
| `text` | hex | Titles and primary text |
| `text_muted` | hex | Secondary and faint text |
| `accent` | hex | Solid accent fills, accent text, links, focus ring, controls, and caret |
| `accent_text` | hex | Text and icons drawn on solid accent surfaces |
| `selection` | hex | Selected row pill and text selection highlight |
| `border` | hex | Panel rim, dividers, and borders |
| `success` | hex | Positive status text and signals |
| `warning` | hex | Warning status text and signals |
| `danger` | hex | Destructive/error text and signals |

## Omarchy on Linux

On Linux, when `theme.toml` does not exist, Switchblade automatically checks the
active Omarchy theme directory and watches it live via `inotify` (zero polling
CPU, no hook required):

1. `$XDG_STATE_HOME/omarchy/current/theme` (default `~/.local/state/omarchy/current/theme`)
2. `$XDG_CONFIG_HOME/omarchy/current/theme` (default `~/.config/omarchy/current/theme`)

In the first matching directory, it reads `switchblade.toml` (same format as
`theme.toml`) if present, otherwise `colors.toml`. Both atomic directory swaps
(`theme.generation` / `theme.name` / `current/theme` replacement), symlink swaps,
and in-place edits trigger an immediate live palette and glass update even while
the panel is visible.

### `colors.toml` token mapping

Switchblade supports both current semantic Omarchy keys and legacy ANSI keys,
with semantic keys taking precedence regardless of order:

| Switchblade slot | `colors.toml` keys (in precedence order) | Fallback |
| --- | --- | --- |
| `appearance` | `mode` (`"dark"` / `"light"`) | Derived from `background` luminance |
| `surface` | `background` | Active preset |
| `surface_elevated` | `lighter_background` | `background` mixed 8% toward `foreground` |
| `text` | `foreground` | Active preset |
| `text_muted` | `muted`, `dark_foreground`, `color8` | `background` mixed 62% toward `foreground` |
| `accent` | `accent` | Active preset |
| `accent_text` | Derived for contrast against `accent` | — |
| `selection` | `selection`, `selection_background` | Active preset |
| `border` | Derived from `foreground` at 16% alpha | — |
| `success` | `green`, `color2` | Active preset |
| `warning` | `yellow`, `color3` | Active preset |
| `danger` | `red`, `color1` | Active preset |

### Precedence

- **No `theme.toml`:** follows the active Omarchy theme automatically.
- **Explicit `theme.toml`:** replaces Omarchy with your file. To keep the
  built-in Switchblade colors on Omarchy, write `follow_omarchy = false`.
- **Layering:** add `follow_omarchy = true` in `theme.toml` to keep following
  Omarchy while overriding only the keys you list.

### Zero-restart reload command and Omarchy `theme-set` hook

You can trigger an immediate live theme reload in a running Switchblade daemon
from scripts, templates, or hooks without restarting:

```sh
switchblade ctl reload-theme
```

If you also want Omarchy's `theme-set` hook pipeline to ping Switchblade
directly (for example after generating a custom `switchblade.toml`), install the
included hook script:

```sh
omarchy hook install theme-set packaging/linux/omarchy-theme-set.d/50-switchblade
```

Or copy `packaging/linux/omarchy-theme-set.d/50-switchblade` to
`~/.config/omarchy/hooks/theme-set.d/50-switchblade` (`chmod +x`). The hook
exits immediately without starting Switchblade if no daemon socket is present.
