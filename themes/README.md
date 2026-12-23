# Desktop themes

Each theme is one file, `themes/<name>/theme.toml`. It sets every colour
on the desktop (terminal, bar, launcher, notifications, lock screen, power
menu, editor, prompt), plus the wallpaper, the nvim colorscheme and Claude Code's theme.

Themes: `navy-gold`, `paper` (light), `gruvbox`.

## Applying a theme

```sh
~/.config/themes/apply paper   # switch to a theme
~/.config/themes/apply         # re-apply the current one (after editing it)
~/.config/themes/apply --list  # list the themes
~/.config/themes/pick          # choose one with rofi (Super+T)
```

`apply` writes each app's colour file from `templates/`, then reloads what
can be reloaded:

| App | Generated file | Picks it up |
|---|---|---|
| kitty | `kitty/theme.conf` | live |
| waybar | `waybar/colors.css` | live |
| niri | `niri/colors.kdl` | live |
| mako | `mako/config` | live |
| rofi (launcher, wallpaper picker) | `rofi/colors.rasi` | next open |
| fuzzel (Wi-Fi menu) | `fuzzel/colors.ini` | next open |
| wlogout (power menu) | `wlogout/colors.css` | next open |
| clipse | `clipse/custom_theme.json` | next open |
| yazi | `yazi/theme.toml` | next start |
| nvim | `nvim/colors/<theme>.lua`, `nvim/lua/config/palette.lua` | live, in every open nvim |
| lock screen | `themes/colors.sh` | next lock |
| powerlevel10k | `themes/p10k.zsh` | new shells (`exec zsh` in an open one) |
| Claude Code | `theme` in `~/.claude/settings.json` | next start, or `/config` |
| Chromium, Chrome | `themes/browser-policy.json` | live |
| Firefox | `themes/firefox/userChrome.css`, `userContent.css` | next start |
| light/dark preference (GTK apps, websites) | `color-scheme` in gsettings | live |
| wallpaper | via `~/.local/bin/wallpaper` | live |

`mako/config` is generated whole, so change its non-colour settings in
`templates/mako`. Don't edit any generated file by hand: the next `apply`
overwrites it. Change the template or the theme instead.

`themes/current` holds the name of the active theme.

## Shell setup (needed once per machine)

The prompt colours come from `themes/shell.sh`, which `~/.zshrc` has to
source **after** `~/.p10k.zsh`:

```zsh
[[ ! -f ~/.p10k.zsh ]] || source ~/.p10k.zsh
[[ ! -f ~/.config/themes/shell.sh ]] || source ~/.config/themes/shell.sh
```

`~/.zshrc` isn't in this repo, so add that line by hand on a new machine.
Anything else the shell needs from the theme goes in `shell.sh`, so
`~/.zshrc` keeps this single line.

## Browser setup (needed once per machine)

```sh
~/.config/themes/setup-browsers FIREFOX_PROFILE_DIR
```

The profile folder is in `about:support`, under "Profile Directory". The
script links the generated files into that profile and into the policy
folders of Chromium and Chrome in `/etc` (with sudo). Both then say they are
"managed by your organization", because the colour is set by a policy.

## Making a theme

Copy a theme folder, edit its `theme.toml` and apply it by the folder's name:

```sh
cp -r ~/.config/themes/navy-gold ~/.config/themes/mytheme
~/.config/themes/apply mytheme
```

A theme has:

- **Top-level settings**
  - `mode`: `"light"` or `"dark"` (the desktop's `color-scheme` and nvim's background).
  - `nvim_colorscheme`: the theme's own name, to use the colorscheme `apply`
    generates for it, or any installed one (e.g. `"tokyonight"`).
  - `wallpaper` (optional): an image path, `~` allowed.
  - `claude_theme` (optional): `dark`, `light`, `dark-ansi` or
    `light-ansi`. The `-ansi` ones use the terminal colours, so they follow
    the theme.
- **`[colors]`**: `bg`, `surface`, `overlay`, `fg`, `subtle`, `accent`,
  `accent2`, `urgent`, `warning`, `success`, `info`, `term_fg`, `shadow`.
  All `#rrggbb`.
- **`[terminal]`**: the 16 terminal colours, `color0` to `color15`.
  Programs use these too: colour 4 is folders in `ls` and yazi, function
  names in nvim and the prompt's directory segment; colour 2 is the prompt's
  logo segment.
- **`[alpha]`**: opacities from 0 to 1: `window`, `popup`, `notify`,
  `panel`, `ring`, `faint`, `soft`, `dim`, `shadow`, `shadow_soft`.

Every key is required: `apply` stops with an error naming any key a template
uses that the theme lacks, before writing anything.

## Templates

Templates are the app files with placeholders:

| Placeholder | Gives |
|---|---|
| `{{name}}` | `#rrggbb` (a key of `[colors]` or `[terminal]`) |
| `{{name\|hex}}` | `rrggbb` |
| `{{name\|rgb}}` | `r, g, b` |
| `{{name\|rgba:A}}` | `rgba(r, g, b, A)` |
| `{{name\|alpha:A}}` | `#rrggbbaa` |
| `{{name\|hexa:A}}` | `rrggbbaa` |
| `{{alpha\|A}}` | the opacity alone, e.g. `0.85` |
| `{{theme}}` | the theme's name |
| `{{key}}` | a top-level text setting, e.g. `{{mode}}` |

`A` is a number or a key of `[alpha]`. To theme another app, add a template
and its target file to `TARGETS` in `apply`, and a reload command to
`reload()` if the app can reload live.
