#define _GNU_SOURCE

#include "wallpaper_image.h"
#include "raylib.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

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

  // Crop first, then resize, minimize allocated space.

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

/* Read exactly one packed RGBA frame and require EOF. FFmpeg's exit
 * status is checked separately before the pixel buffer is accepted. */
static bool ReadFrame(int fd, unsigned char *pixels, size_t size) {
  size_t total = 0;
  while (total < size) {
    size_t chunk = size - total;
    if (chunk > 1024 * 1024) chunk = 1024 * 1024;
    ssize_t n = read(fd, pixels + total, chunk);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    total += (size_t)n;
  }

  unsigned char extra;
  ssize_t n;
  do {
    n = read(fd, &extra, 1);
  } while (n < 0 && errno == EINTR);
  return n == 0;
}

bool CoverWallpaperFFmpeg(const char *path, int width, int height,
                          WallpaperImage *out) {
  *out = (WallpaperImage){0};
  if (!path || width <= 0 || height <= 0)
    return false;

  uint64_t count = (uint64_t)width * height;
  /* raylib MemAlloc accepts an unsigned int byte count. */
  if (count > UINT_MAX / 4U || count > SIZE_MAX / 4U)
    return false;
  size_t size = (size_t)count * 4U;

  char *absolute = realpath(path, NULL);
  if (!absolute) {
    perror(path);
    return false;
  }
  struct stat st;
  if (stat(absolute, &st) != 0 || !S_ISREG(st.st_mode)) {
    fprintf(stderr, "FFmpeg: wallpaper must be a regular file: %s\n", absolute);
    free(absolute);
    return false;
  }

  /* XRandR reports screen-space rectangle after output
   * rotation. Fit to that rectangle, do not transpose for its rotation.
   * Square-pixel still images, Lanczos scale, exact central crop. */
  char filter[256];
  int len = snprintf(filter, sizeof(filter),
      "format=rgba,setsar=1,"
      "scale=w=%d:h=%d:force_original_aspect_ratio=increase:"
      "flags=lanczos+accurate_rnd,"
      "crop=w=%d:h=%d:x=(iw-ow)/2:y=(ih-oh)/2:exact=1,setsar=1",
      width, height, width, height);
  if (len < 0 || (size_t)len >= sizeof(filter)) {
    free(absolute);
    return false;
  }

  unsigned char *pixels = MemAlloc((unsigned int)size);
  if (!pixels) {
    free(absolute);
    return false;
  }

  int pipefd[2];
  if (pipe2(pipefd, O_CLOEXEC) != 0) {
    perror("FFmpeg: pipe");
    MemFree(pixels);
    free(absolute);
    return false;
  }

  /* No shell, temporary image files or filename interpolation. image2
   * reads a single regular image (including filenames containing '%'). */
  char *args[] = {
      "ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error",
      "-protocol_whitelist", "file,pipe", "-f", "image2",
      "-pattern_type", "none", "-i", absolute,
      "-map", "0:v:0", "-an", "-sn", "-dn",
      "-filter_threads", "1", "-vf", filter,
      "-frames:v", "1", "-pix_fmt", "rgba", "-c:v", "rawvideo",
      "-threads", "1", "-f", "rawvideo", "pipe:1", NULL,
  };

  posix_spawn_file_actions_t actions;
  int action_error = posix_spawn_file_actions_init(&actions);
  bool initialized = action_error == 0;
  if (!action_error)
    action_error = posix_spawn_file_actions_addclose(&actions, pipefd[0]);
  if (!action_error)
    action_error = posix_spawn_file_actions_adddup2(&actions, pipefd[1],
                                                  STDOUT_FILENO);
  if (!action_error && pipefd[1] != STDOUT_FILENO)
    action_error = posix_spawn_file_actions_addclose(&actions, pipefd[1]);

  pid_t pid = -1;
  int error = action_error;
  if (!error)
    error = posix_spawnp(&pid, "ffmpeg", &actions, NULL, args, environ);
  if (initialized) posix_spawn_file_actions_destroy(&actions);
  close(pipefd[1]);
  free(absolute);
  if (error) {
    close(pipefd[0]);
    fprintf(stderr, "FFmpeg: unable to start: %s\n", strerror(error));
    MemFree(pixels);
    return false;
  }

  bool complete = ReadFrame(pipefd[0], pixels, size);
  close(pipefd[0]);

  int status = 0;
  pid_t waited;
  do {
    waited = waitpid(pid, &status, 0);
  } while (waited < 0 && errno == EINTR);

  if (!complete || waited != pid || !WIFEXITED(status) ||
      WEXITSTATUS(status) != 0) {
    fprintf(stderr, "FFmpeg: failed to produce one %dx%d RGBA frame\n",
            width, height);
    MemFree(pixels);
    return false;
  }

  *out = (WallpaperImage){pixels, width, height};
  return true;
}

void FreeWallpaperImage(WallpaperImage *image) {
  if (image->pixels)
    UnloadImage(AsRaylibImage(image));
  *image = (WallpaperImage){0};
}
