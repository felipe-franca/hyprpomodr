# Hyprpomodr

A pomodoro timer for Hyprland and Waybar, written in C++23. It is a small background daemon (`pomod`) with a command-line client (`pomo`).

- **Waybar module**: live `mm:ss` that updates when the timer changes, with no polling. Tooltip, CSS classes and click actions included.
- **Tray icon**: talks to Waybar's `tray` module directly. The icon is a pie showing the time left, colored by phase. Left click starts or pauses, middle click skips, right click opens a menu.
- **Customizable timer**: focus, short break and long break lengths, a long break every N sessions, auto-start options and a daily goal.
- **Sounds**: one per event (focus/break start and end, pause, resume), played with `pw-play` or `paplay`, or any player you configure.
- **Notifications**: a desktop notification with a "Start …" button, plus an optional Hyprland overlay (`hyprctl notify`).
- **Statistics**: today, this week, last 30 days, all time, streaks, completion rate, peak hour and a daily bar chart.
- **Hooks**: shell commands on events, for example do-not-disturb during focus or moving to a break workspace.
- **Robust**: one instance only, and an unfinished phase comes back paused after a restart or crash. The timer uses a clock that stops during suspend, so it doesn't run while the machine sleeps.

## Build & install

Requirements: g++ ≥ 13 or clang ≥ 17, CMake ≥ 3.20, and sdbus-c++ ≥ 2.0 (`sudo apt install libsdbus-c++-dev`).

```sh
cmake -S . -B build -G Ninja -DCMAKE_INSTALL_PREFIX=$HOME/.local
cmake --build build
cmake --install build      # -> ~/.local/bin/{pomod,pomo}
```

## Setup

1. **Hyprland** (`~/.config/hypr/hyprland.conf`): copy the lines from `contrib/hyprland.conf` (`exec-once = pomod` plus the keybinds).
2. **Waybar**: add `contrib/waybar-module.jsonc` to your config and `"custom/pomo"` to a modules list. Add `contrib/waybar-style.css` to your `style.css`. Keep the `"tray"` module if you want the icon.
3. **hypridle** (optional): use `contrib/hypridle.conf` to pause automatically when you're idle.

## Usage

```sh
pomo                     # status
pomo toggle | skip | reset | stop
pomo set focus 50m       # also: short_break, long_break, long_break_every, daily_goal, ...
pomo set --list
pomo stats --days 14
pomo stats --json
pomo sound focus_end     # preview a sound
```

## Files

| What | Where |
|---|---|
| Config | `~/.config/pomo/config.ini` (reloaded automatically when it changes) |
| History | `~/.local/share/pomo/history.tsv` |
| State | `~/.local/state/pomo/state` |
| Socket | `$XDG_RUNTIME_DIR/pomo.sock` |

## Socket protocol

The daemon reads one line per connection: `toggle`, `start`, `pause`, `skip`, `reset`, `stop`, `idle`, `active`, `status`, `status-json`, `sound <event>`, `reload` or `quit`. It replies with one line. `waybar` keeps the connection open and sends a JSON line on every change.

## Uninstall

### 1. Stop the daemon

```sh
pomo quit                # or: pkill -x pomod
```

If you set hooks that change system state, undo them first. For example, if `hooks.focus_start` turns on do-not-disturb, turn it off with `swaync-client --dnd-off`.

### 2. Remove the integration from your configs

Delete the lines you added during [Setup](#setup):

- **Hyprland** (`~/.config/hypr/hyprland.conf`): `exec-once = pomod` and the `pomo` keybinds.
- **Waybar** (`~/.config/waybar/config.jsonc`): the `"custom/pomo"` block, and `"custom/pomo"` in your modules list. Also remove the `#custom-pomo` rules from `style.css`.
- **hypridle** (`~/.config/hypr/hypridle.conf`): the listener that runs `pomo idle` / `pomo active`.

Then reload them:

```sh
hyprctl reload
pkill -SIGUSR2 waybar    # reloads Waybar's config and style
pkill -x hypridle; hyprctl dispatch exec hypridle
```

### 3. Remove the installed files

From the source directory, use the list of files CMake installed:

```sh
xargs rm -fv < build/install_manifest.txt
rmdir ~/.local/share/pomo/contrib 2>/dev/null
```

If the `build/` directory is gone, remove the files by hand:

```sh
rm -fv ~/.local/bin/pomod ~/.local/bin/pomo
rm -rfv ~/.local/share/pomo/contrib
```

### 4. Remove your data (optional)

This step deletes your settings and your **whole statistics history**. Keep a copy of `history.tsv` if you might want it later.

```sh
rm -rfv ~/.config/pomo           # config.ini
rm -rfv ~/.local/share/pomo      # history.tsv (statistics)
rm -rfv ~/.local/state/pomo      # saved timer state
rm -fv "$XDG_RUNTIME_DIR/pomo.sock"
```

### 5. Remove the source (optional)

```sh
rm -rf ~/Develop/pomo
```
