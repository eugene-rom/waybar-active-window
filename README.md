# waybar-active-window

**English** | [Русский](README.ru.md)

A native CFFI widget for Waybar (`cffi/active-window`) written in C++20 and GTK3 for `labwc` and other wlroots-based compositors supporting `wlr-foreign-toplevel-management-unstable-v1`.

![waybar-active-window screenshot](screenshot.png)

## Features
- Active window control buttons: **Close (`×`)**, **Minimize (`–`)**, **Maximize/Restore (`□`/`❐`)**.
- Optional application icon loaded from the current GTK icon theme (or a custom `icon-theme`), resolved via `.desktop` files, `StartupWMClass`, and `app_id`.
- Active window title with automatic ellipsis truncation (`…`) and the full title shown in a tooltip.
- Mouse actions on the title:
  - **Left-click** — Focus the window (when dimmed in per-output `.inactive` state)
  - **Double left-click** — Toggle Maximize / Restore
  - **Middle-click** — Close window
  - **Right-click** — Native GTK context menu (Minimize / Maximize-Restore / Fullscreen / Close)
- Per-output tracking (`"output": "eDP-1"`): tracks the focused or most recently active window on a specific monitor (with `.inactive` CSS class when focus moves to another monitor) and supports monitor hotplug.
- Automatically hides when no window is open/active.
- Runs directly inside Waybar's GTK/GLib event loop with zero polling and no background helper processes.

## Build and Install
Dependencies: `g++`, `gcc`, `make`, `pkg-config`, `libgtk-3-dev`, `libwayland-dev` (`wayland-client` + `wayland-scanner`), and Waybar built with CFFI support.

```bash
make
make install   # installs to ~/.config/waybar/cffi/libwaybar_active_window.so
```

## Configuration

Add the module to `~/.config/waybar/config.jsonc`:
```jsonc
"modules-left": [
  "cffi/active-window"
],

"cffi/active-window": {
  "module_path": "/home/user/.config/waybar/cffi/libwaybar_active_window.so",
  "output": "eDP-1",       // optional: bind to a specific output (omit for global active window)
  "buttons": "always",     // "always" | "maximized" | "never"
  "show-icon": false,
  "icon-size": 22,
  "max-length": 48
  // "icon-theme": "Humanity-Dark"  // optional; defaults to the active GTK icon theme
}
```

### Styling (`~/.config/waybar/style.css`)
Exposed widget IDs and classes:
- `#active-window` (`.inactive` when another monitor is focused in per-output mode)
- `#active-window-buttons`, `#active-window button.win-btn` (`.close`, `.min`, `.max`, `.maximized`)
- `#active-window-title-box`, `#active-window-icon`, `#active-window-title`
- `#active-window-menu`

Minimal CSS example:
```css
#active-window {
  margin: 4px 2px;
  padding: 0 8px 0 4px;
  border-radius: 6px;
  background-color: #242724;
  color: #cdd6cd;
}

#active-window.inactive {
  background-color: #1c1e1c;
}

#active-window.inactive #active-window-title,
#active-window.inactive button.win-btn {
  color: #7f847f;
}

#active-window button.win-btn {
  padding: 0 4px;
  margin: 0 1px;
  min-width: 22px;
  min-height: 22px;
  border-radius: 4px;
  background: transparent;
  background-image: none;
  box-shadow: none;
  text-shadow: none;
  color: #cdd6cd;
  font-weight: bold;
}

#active-window button.win-btn:hover {
  background: #454745;
  background-image: none;
  box-shadow: none;
  color: #ffffff;
}

#active-window button.win-btn.close:hover {
  background: #c01c28;
  background-image: none;
  box-shadow: none;
  color: #ffffff;
}
```

## AI Disclosure
This project was written with AI assistance, reviewed, and tested on real hardware.
