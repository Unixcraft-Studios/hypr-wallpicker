#ifndef WALLPICKER_IMAGE_H
#define WALLPICKER_IMAGE_H

#include <stdbool.h>

/* CPU-side RGBA8 image. No window-system or GL types cross this boundary. */
typedef struct {
  unsigned char *pixels;
  int width;
  int height;
} WallpaperImage;

bool LoadWallpaperImage(const char *path, WallpaperImage *out);
bool CoverWallpaperImage(const WallpaperImage *source, int width, int height,
                         WallpaperImage *out);
/* Optional FFmpeg CLI path. Decodes and fits directly to a monitor-sized
 * RGBA8 buffer; requires ffmpeg on PATH, never an OpenGL context. */
bool CoverWallpaperFFmpeg(const char *path, int width, int height,
                          WallpaperImage *out);
void FreeWallpaperImage(WallpaperImage *image);

#endif
