#define _POSIX_C_SOURCE 200809L

#include "app.h"
#ifdef WALLPICKER_X11
#include "x11.h"
#include <stdio.h>
#endif

#if defined(WALLPICKER_X11) || defined(WALLPICKER_WAYLAND)
#include <string.h>
#endif

#ifdef WALLPICKER_WAYLAND
#include "wayland.h"
#endif

int main(int argc, char **argv) {
#ifdef WALLPICKER_X11
  if (argc >= 2 && (!strcmp(argv[1], "--x11-background") ||
                    !strcmp(argv[1], "--x11-monitors") ||
                    !strcmp(argv[1], "--x11-restore"))) {
    if (DetectSessionBackend() != SESSION_BACKEND_X11) {
      fprintf(stderr, "Error: native X11 session required\n");
      return 1;
    }
    if (!strcmp(argv[1], "--x11-monitors")) {
      if (argc != 2) {
        fprintf(stderr, "Usage: wallpicker --x11-monitors\n");
        return 1;
      }
      return ListX11Monitors();
    }
    if (!strcmp(argv[1], "--x11-restore")) {
      if (argc != 2) {
        fprintf(stderr, "Usage: wallpicker --x11-restore\n");
        return 1;
      }
      return RestoreX11Selection();
    }
    return RunX11Background(argc - 2, argv + 2);
  }
#endif

#ifdef WALLPICKER_WAYLAND
  if (argc == 3 && strcmp(argv[1], "--wayland-background") == 0) {
    return RunWaylandBackground(argv[2]);
  }
#endif
  AppConfig config = AppConfigFromArgs(argc, argv);
  
  return AppRun(&config);
}
