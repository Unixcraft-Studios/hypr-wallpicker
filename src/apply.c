#define _POSIX_C_SOURCE 200809L

#include "apply.h"
#ifdef WALLPICKER_X11
#include "x11.h"
#endif
#ifdef WALLPICKER_WAYLAND
#include "wayland.h"
#endif

#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static bool GetUserHook(char *hook_path, size_t size) {
  const char *home = getenv("HOME");
  if (home == NULL) {
    return false;
  }

  int n = snprintf(hook_path, size,
                   "%s/.config/hypr-wallpicker/apply-wallpaper.sh", home);

  if (n < 0 || (size_t)n >= size) {
    return false;
  }

  return access(hook_path, X_OK) == 0;
}

bool HasWallpaperHook(void) {
  char path[PATH_MAX];
  return GetUserHook(path, sizeof(path));
}

static bool RunBuiltinFallback(const char *wall_path, const char *relX_str,
                               const char *relY_str) {

  char script[] =
      "if command -v awww >/dev/null 2>&1; then "
      "  awww img \"$1\" --transition-type grow --transition-pos \"$2,$3\" "
      "    --transition-step 30 --transition-duration 1.2 "
      "    --transition-fps 60; "
      "fi; "

      //        ***LEGACY FALLBACK LEFT IN FOR NOW***

      /*    "mkdir -p \"$HOME/.config/hypr\"; "
            "ln -sfn \"$1\" \"$HOME/.config/hypr/current_wallpaper.png\"; "
            "if command -v matugen >/dev/null 2>&1; then "
            "  matugen image \"$1\" --source-color-index 0; "
            "fi; "
            "command -v makoctl >/dev/null 2>&1 && makoctl reload; "
            "command -v hyprctl >/dev/null 2>&1 && hyprctl reload; "
            "if [ -x \"$HOME/.config/waybar/scripts/reload-waybar.sh\" ]; then "
            "  \"$HOME/.config/waybar/scripts/reload-waybar.sh\"; "
            "fi"
      */
      ;

  execl("/bin/sh", "sh", "-c", script, "--", wall_path, relX_str, relY_str,
        NULL);

  perror("execl built-in fallback failed");
  return false;
}

bool ApplyWallpaper(const char *wall_path, float rel_x, float rel_y,
                    bool wayland_session) {
  char hook_path[PATH_MAX];
  bool has_hook = GetUserHook(hook_path, sizeof(hook_path));
#ifdef WALLPICKER_WAYLAND
  if (!has_hook && wayland_session) {
    return ApplyWaylandWallpaper(wall_path);
  }
#else
  (void)wayland_session;
#endif
#ifdef WALLPICKER_X11
  if (!has_hook && !wayland_session) {
    return ApplyX11Wallpaper(wall_path);
  }
#endif
  char relX_str[32];
  char relY_str[32];

  snprintf(relX_str, sizeof(relX_str), "%.3f", rel_x);
  snprintf(relY_str, sizeof(relY_str), "%.3f", rel_y);

  pid_t pid = fork();

  if (pid == 0) {
    if (has_hook) {
      execl("/bin/sh", "sh", hook_path, wall_path, relX_str, relY_str, NULL);
      perror("execl user hook failed");
    }
    RunBuiltinFallback(wall_path, relX_str, relY_str);

    _exit(1);
  } else if (pid < 0) {
    perror("fork failed");
    return false;
  }

  printf("Wallpaper change triggered: %s\n", wall_path);
  return true;
}
