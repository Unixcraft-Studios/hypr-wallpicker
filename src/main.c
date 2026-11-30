#define _POSIX_C_SOURCE 200809L

#include "app.h"
#ifdef WALLPICKER_WAYLAND
#include "wayland.h"
#include <string.h>
#endif

int main(int argc, char **argv) {
#ifdef WALLPICKER_WAYLAND
  if (argc == 3 && strcmp(argv[1], "--wayland-background") == 0) {
    return RunWaylandBackground(argv[2]);
  }
#endif
  AppConfig config = AppConfigFromArgs(argc, argv);
  return AppRun(&config);
}
