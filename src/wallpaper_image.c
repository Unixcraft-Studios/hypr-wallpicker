#include "wallpaper_image.h"
#include "raylib.h"

#include <stdint.h>

static Image AsRaylibImage(const WallpaperImage *image) {
  return (Image){
      .data = image->pixels,
      .width = image->width,
      .height = image->height,
      .mipmaps = 1,
      .format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8,
  };
}

static bool TakeImage(Image image, WallpaperImage *out) {
  if (!image.data || image.width <= 0 || image.height <= 0 ||
      image.format != PIXELFORMAT_UNCOMPRESSED_R8G8B8A8) {
    if (image.data) UnloadImage(image);
    return false;
  }
  *out = (WallpaperImage){image.data, image.width, image.height};
  return true;
}

bool LoadWallpaperImage(const char *path, WallpaperImage *out) {
  *out = (WallpaperImage){0};
  Image image = LoadImage(path);
  if (!image.data || image.width <= 0 || image.height <= 0) {
    if (image.data) UnloadImage(image);
    return false;
  }

  ImageFormat(&image, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
  return TakeImage(image, out);
}

bool CoverWallpaperImage(const WallpaperImage *source, int width, int height,
                         WallpaperImage *out) {
  *out = (WallpaperImage){0};
  if (!source->pixels || source->width <= 0 || source->height <= 0 ||
      width <= 0 || height <= 0)
    return false;

  // Crop, then resize to avoid allocating unneded space.
  int cw = source->width, ch = source->height;
  int64_t lhs = (int64_t)cw * height;
  int64_t rhs = (int64_t)ch * width;

  if (lhs > rhs)
    cw = (int)((rhs + height / 2) / height);
  else if (lhs < rhs)
    ch = (int)((lhs + width / 2) / width);

  if (cw < 1) cw = 1;
  if (ch < 1) ch = 1;

  Image image = ImageFromImage(AsRaylibImage(source), (Rectangle){
      (source->width - cw) / 2,
      (source->height - ch) / 2,
      cw, ch,
  });

  if (!image.data) return false;
  if (cw != width || ch != height)
    ImageResize(&image, width, height);

  if (image.width != width || image.height != height) {
    if (image.data) UnloadImage(image);
    return false;
  }

  return TakeImage(image, out);
}

void FreeWallpaperImage(WallpaperImage *image) {
  if (image->pixels)
    UnloadImage(AsRaylibImage(image));
  *image = (WallpaperImage){0};
}
