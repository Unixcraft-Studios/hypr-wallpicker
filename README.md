# Hypr-wallpicker

<div align="center">
  <img src="./demonstration/logo.png" alt="Hypr-wallpicker Logo" width="250">
</div>

A hexagonal wallpaper picker for Wayland and X11.

![showcase](./demonstration/showcase.gif)

## Features

* **Hexagonal grid UI:** It calculates and renders a proper hexagonal grid for wallpaper thumbnails.
* **Animations:** It provides scale and brightness transitions on mouse hover.
* **Auto-caching**: It automatically resizes, crops, and applies a hex-mask to high-res wallpapers for fast subsequent loads.
* **Transition:** Integrates with `awww` to trigger ripple transitions directly from the absolute screen coordinates of the clicked hex tile.
* **Color extraction support:** It supports `matugen` upon selection to dynamically adjust your system theme color based on the chosen wallpaper.

### Core / Build Dependencies

To build `hypr-wallpicker`, you need:

- GCC (C compiler)
- GNU Make
- CMake
- Git (including submodule support)
- Platform development libraries required by raylib.
- For Wayland builds: `pkg-config`, `wayland-client`, `xkbcommon`, `wayland-scanner`, and `wlr-protocols` development files.

raylib is included as a Git submodule and built automatically. See the [Makefile](Makefile) for the build options.

---

#### Build, Install & Run

Clone the repository with its Git submodules:

```bash
git clone --recurse-submodules https://github.com/Unixcraft-Studios/hypr-wallpicker.git
cd hypr-wallpicker
```

Choose a build for your desktop:

```bash
make BACKEND=wayland   # Native Wayland
make                   # X11 (default)
make BACKEND=both      # Wayland and X11
```

You can run the result with `./wallpicker`. On Hyprland, match the window class `wallpicker` in a fullscreen rule.

#### Install

To install a Wayland build to `/usr/local/bin`:

```bash
sudo make BACKEND=wayland install
```

For an X11 or combined build, use the same `BACKEND` you chose above. To remove the installed binary, run `sudo make uninstall`.

---

#### Run

Run with the default wallpaper directory at `~/Pictures/wallpapers`:

```bash
wallpicker
```

Run with a custom wallpaper directory:

```bash
wallpicker /path/to/wallpapers
```

Use `wallpicker --ui-scale 0.8` for a smaller grid or `--ui-scale 1.25` for a larger one. The default is `1.0`.

The first time you use this program, it will generate cached files of wallpapers.

---

### Runtime Behavior

On Wayland compositors that support layer-shell, such as Hyprland and Sway, the Wayland build sets the selected image as a static wallpaper on all monitors. If another wallpaper service covers it, stop that service.

An executable `~/.config/hypr-wallpicker/apply-wallpaper.sh` takes priority. Use a hook for animated transitions, theming, or your preferred wallpaper tool. On X11, the supplied i3 hook uses `feh`. Outside the native Wayland path, the built-in fallback uses `awww` if available.

---

### Wayland / Hyprland Example Hook

If you use the provided Wayland example hook (designed as a tutorial template), you can easily uncomment sections to enable:

- `awww` **(required)** — apply wallpaper + transition
- `matugen` *(optional)* — generate colors from the selected wallpaper
- `hyprctl` *(optional)* — reload Hyprland
- `makoctl` *(optional)* — reload Mako notifications
- `swaync-client` *(optional)* — reload SwayNC

> The provided Wayland example hook requires `awww`, but it can be replaced by other utils such as `hyprpaper` in your own shell script. 

---

### X11 / i3 Example Hook

If you use the provided X11 example hook, the exact runtime tools depend on your desktop setup and how you choose to manage wallpapers, theming, and bar reloads.

Common options include:

- `i3wm` **(required)**
- `feh` - set wallpaper with the example hook (or adapt it to use `nitrogen`)
- ![Pythonic-Palette-Generator](https://github.com/Unixcraft-Studios/Pythonic-Palette-Generator) / `pywal` *(optional)* - generate colors from the selected wallpaper.
- `rofi` *(optional)* - often used in place of `dmenu`(default).
- `polybar` *(optional)* - often used in place of `i3bar`(default).
- `picom` *(optional but recommended)*
- custom scripts for compositor, monitor/s config(via `xrandr`), bar, or other environment changes should all reside in `~/.config/i3` and be called via i3 through `~/.config`.

> The X11 example hook is a starting point and may need adjustments depending on your environment.
> (only supported environment right now is i3)

---

### Example hook scripts

Example hook scripts are provided in:

`scripts/` in project root.

To use one, copy it to the runtime hook path expected by `hypr-wallpicker`:

`~/.config/hypr-wallpicker/apply-wallpaper.sh`

Wayland/Hyprland example:

```bash
mkdir -p ~/.config/hypr-wallpicker
cp scripts/apply-wallpaper-wayland.example.sh ~/.config/hypr-wallpicker/apply-wallpaper.sh
chmod +x ~/.config/hypr-wallpicker/apply-wallpaper.sh
```
X11/i3 example:

```bash
mkdir -p ~/.config/hypr-wallpicker
cp scripts/apply-wallpaper-x11.example.sh ~/.config/hypr-wallpicker/apply-wallpaper.sh
chmod +x ~/.config/hypr-wallpicker/apply-wallpaper.sh
```

---
