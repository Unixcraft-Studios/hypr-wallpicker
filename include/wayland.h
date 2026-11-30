#ifndef WALLPICKER_WAYLAND_H
#define WALLPICKER_WAYLAND_H

#include <stdbool.h>

void InitWaylandPicker(void);
bool ApplyWaylandWallpaper(const char *path);
int RunWaylandBackground(const char *path);

#endif
