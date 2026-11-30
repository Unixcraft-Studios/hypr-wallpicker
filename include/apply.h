#ifndef APPLY_H
#define APPLY_H

#include <stdbool.h>

bool ApplyWallpaper(const char *wall_path, float rel_x, float rel_y,
                    bool wayland_session);

#endif
