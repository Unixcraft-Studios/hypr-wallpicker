#define _GNU_SOURCE

#include "wayland.h"
#include "raylib.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-client.h>

#define WAYLAND_READY_FD 3

extern char **environ;

extern unsigned char *stbi_load_from_file(FILE *f, int *x, int *y, int *comp,
                                          int req_comp);
extern void stbi_image_free(void *retval_from_stbi_load);
extern unsigned char *stbir_resize_uint8_linear(const unsigned char *in, int iw,
                                                int ih, int in_stride,
                                                unsigned char *out, int ow,
                                                int oh, int out_stride,
                                                int pixel_type);

// layer-shell references xdg_popup_interface for its unused popup request.
__attribute__((visibility("hidden"))) const struct wl_interface
    xdg_popup_interface = {"xdg_popup", 1, 0, NULL, 0, NULL};

static GLFWframebuffersizefun prev_fb_cb;

void __real_glfwDefaultWindowHints(void);
void __wrap_glfwDefaultWindowHints(void) {
  __real_glfwDefaultWindowHints();
  if (glfwGetPlatform() == GLFW_PLATFORM_WAYLAND)
    glfwWindowHintString(GLFW_WAYLAND_APP_ID, "wallpicker");
}

static void SyncWaylandMouseScale(GLFWwindow *window) {
  int window_width = 0, window_height = 0;
  int pixel_width = 0, pixel_height = 0;
  glfwGetWindowSize(window, &window_width, &window_height);
  glfwGetFramebufferSize(window, &pixel_width, &pixel_height);
  if (window_width > 0 && window_height > 0) {
    SetMouseScale((float)pixel_width / window_width,
                  (float)pixel_height / window_height);
  }
}

static void OnFramebufferSize(GLFWwindow *w, int pw, int ph) {
  if (prev_fb_cb) prev_fb_cb(w, pw, ph);
  SyncWaylandMouseScale(w);
}

void InitWaylandPicker(void) {
  if (glfwGetPlatform() != GLFW_PLATFORM_WAYLAND) return;
  GLFWwindow *w = glfwGetCurrentContext();
  if (!w) return;
  GLFWframebuffersizefun cb = glfwSetFramebufferSizeCallback(w, OnFramebufferSize);
  if (cb != OnFramebufferSize) prev_fb_cb = cb;
  SyncWaylandMouseScale(w);
}

typedef struct {
  struct wl_list link;
  uint32_t id, width, height;
  int scale;
  bool dirty;
  struct wl_output *output;
  struct wl_surface *surface;
  struct zwlr_layer_surface_v1 *layer;
  struct wl_buffer *pending;
} Output;

typedef struct {
  struct wl_display *display;
  struct wl_registry *registry;
  struct wl_compositor *compositor;
  struct wl_shm *shm;
  struct zwlr_layer_shell_v1 *shell;
  struct wl_list outputs;
  int source_fd;
  bool failed;
} Background;

static struct wl_buffer *CreateBuffer(struct wl_shm *shm, uint64_t w, uint64_t h,
                                      const unsigned char *src, int sw, int sh,
                                      int comp) {
  if (sw <= 0 || sh <= 0 || comp < 1 || comp > 4 || !w || !h ||
      w > INT32_MAX / 4 || h > INT32_MAX / (w * 4))
    return NULL;

  int cw = sw, ch = sh;
  uint64_t lhs = (uint64_t)sw * h, rhs = (uint64_t)sh * w;
  if (lhs > rhs) cw = (int)((rhs + h / 2) / h);
  else if (lhs < rhs) ch = (int)((lhs + w / 2) / w);
  if (cw < 1) cw = 1;
  if (ch < 1) ch = 1;

  size_t count = (size_t)(w * h), size = count * 4;
  int fd = memfd_create("wallpicker-background", MFD_CLOEXEC);
  unsigned char *map = MAP_FAILED;
  struct wl_buffer *buf = NULL;
  if (fd >= 0 && ftruncate(fd, (off_t)size) == 0)
    map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (map == MAP_FAILED) goto cleanup;

  size_t crop_x = (size_t)((sw - cw) / 2);
  size_t crop_y = (size_t)((sh - ch) / 2);
  const unsigned char *crop = src + (crop_y * (size_t)sw + crop_x) * (size_t)comp;
  if (!stbir_resize_uint8_linear(crop, cw, ch, sw * comp, map, (int)w, (int)h,
                                 0, comp))
    goto cleanup;

  // Pack backwards to preserve unread pixels.
  if (comp == 3) {
    for (size_t i = count; i-- > 0;) {
      const unsigned char *p = map + i * 3;
      uint32_t px = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
      memcpy(map + i * 4, &px, 4);
    }
  } else {
    for (size_t i = count; i-- > 0;) {
      const unsigned char *p = map + i * (size_t)comp;
      unsigned r = p[0], g = comp >= 3 ? p[1] : r, b = comp >= 3 ? p[2] : r;
      unsigned a = (comp == 2 || comp == 4) ? p[comp - 1] : 255;
      uint32_t px = a == 255
          ? ((uint32_t)r << 16 | (uint32_t)g << 8 | b)
          : ((uint32_t)(r * a / 255) << 16 | (uint32_t)(g * a / 255) << 8 |
             (b * a / 255));
      memcpy(map + i * 4, &px, 4);
    }
  }

  struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int)size);
  if (pool) {
    buf = wl_shm_pool_create_buffer(pool, 0, (int)w, (int)h, (int)(w * 4),
                                    WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
  }
cleanup:
  if (map != MAP_FAILED) munmap(map, size);
  if (fd >= 0) close(fd);
  return buf;
}

static bool DrawSource(Background *bg, bool all_outputs) {
  int dup_fd = dup(bg->source_fd);
  if (dup_fd < 0) return false;
  if (lseek(dup_fd, 0, SEEK_SET) < 0) { close(dup_fd); return false; }
  FILE *f = fdopen(dup_fd, "rb");
  if (!f) { close(dup_fd); return false; }
  int sw = 0, sh = 0, comp = 0;
  unsigned char *src = stbi_load_from_file(f, &sw, &sh, &comp, 0);
  fclose(f);
  if (!src) return false;

  Output *out;
  bool ok = true;
  wl_list_for_each(out, &bg->outputs, link) {
    if ((!all_outputs && !out->dirty) || !out->width || !out->height ||
        out->scale <= 0)
      continue;
    out->pending = CreateBuffer(bg->shm, (uint64_t)out->width * out->scale,
                                (uint64_t)out->height * out->scale, src, sw, sh,
                                comp);
    if (!out->pending) { ok = false; break; }
  }
  stbi_image_free(src);
#ifdef __GLIBC__
  malloc_trim(0);
#endif

  wl_list_for_each(out, &bg->outputs, link) {
    if (!out->pending) continue;
    if (ok) {
      wl_surface_set_buffer_scale(out->surface, out->scale);
      wl_surface_attach(out->surface, out->pending, 0, 0);
      wl_surface_damage(out->surface, 0, 0, INT32_MAX, INT32_MAX);
      wl_surface_commit(out->surface);
      out->dirty = false;
    }
    wl_buffer_destroy(out->pending);
    out->pending = NULL;
  }
  return ok;
}

static void DestroyOutput(Output *out) {
  wl_list_remove(&out->link);
  if (out->layer) zwlr_layer_surface_v1_destroy(out->layer);
  if (out->surface) wl_surface_destroy(out->surface);
  wl_output_destroy(out->output);
  free(out);
}

static void LayerConfigured(void *data, struct zwlr_layer_surface_v1 *layer,
                            uint32_t serial, uint32_t w, uint32_t h) {
  Output *out = data;
  zwlr_layer_surface_v1_ack_configure(layer, serial);
  if (w != out->width || h != out->height) {
    out->width = w;
    out->height = h;
    out->dirty = true;
  } else if (out->width && out->height) {
    wl_surface_commit(out->surface);
  }
}

static void LayerClosed(void *data, struct zwlr_layer_surface_v1 *layer) {
  (void)layer;
  DestroyOutput(data);
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
    .configure = LayerConfigured, .closed = LayerClosed,
};

static void IgnoreGeom(void *d, struct wl_output *o, int32_t x, int32_t y,
                       int32_t w, int32_t h, int32_t s, const char *mk,
                       const char *md, int32_t tr) {
  (void)d; (void)o; (void)x; (void)y; (void)w;
  (void)h; (void)s; (void)mk; (void)md; (void)tr;
}
static void IgnoreMode(void *d, struct wl_output *o, uint32_t f, int32_t w,
                       int32_t h, int32_t r) {
  (void)d; (void)o; (void)f; (void)w; (void)h; (void)r;
}
static void IgnoreDone(void *d, struct wl_output *o) { (void)d; (void)o; }

static void OutputScale(void *data, struct wl_output *o, int32_t scale) {
  (void)o;
  Output *out = data;
  if (scale > 0 && scale != out->scale) { out->scale = scale; out->dirty = true; }
}

static const struct wl_output_listener output_listener = {
    .geometry = IgnoreGeom, .mode = IgnoreMode,
    .done = IgnoreDone, .scale = OutputScale,
};

static void RegistryGlobal(void *data, struct wl_registry *reg, uint32_t name,
                           const char *iface, uint32_t ver) {
  Background *bg = data;
  if (!strcmp(iface, wl_compositor_interface.name) && ver >= 3) {
    bg->compositor = wl_registry_bind(reg, name, &wl_compositor_interface, 3);
  } else if (!strcmp(iface, wl_shm_interface.name)) {
    bg->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
  } else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name)) {
    bg->shell = wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, 1);
  } else if (!strcmp(iface, wl_output_interface.name) && ver >= 2) {
    Output *out = calloc(1, sizeof(*out));
    if (!out) { bg->failed = true; return; }
    out->id = name;
    out->scale = 1;
    out->output = wl_registry_bind(reg, name, &wl_output_interface, 2);
    wl_output_add_listener(out->output, &output_listener, out);
    wl_list_insert(&bg->outputs, &out->link);
  }
}

static void RegistryRemoved(void *data, struct wl_registry *reg, uint32_t name) {
  (void)reg;
  Background *bg = data;
  Output *out, *next;
  wl_list_for_each_safe(out, next, &bg->outputs, link)
    if (out->id == name) DestroyOutput(out);
}

static const struct wl_registry_listener registry_listener = {
    .global = RegistryGlobal, .global_remove = RegistryRemoved,
};

static void CreateSurfaces(Background *bg) {
  const uint32_t all_edges = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                             ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                             ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                             ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
  Output *out;
  wl_list_for_each(out, &bg->outputs, link) {
    if (out->surface) continue;
    out->surface = wl_compositor_create_surface(bg->compositor);
    struct wl_region *region = wl_compositor_create_region(bg->compositor);
    wl_surface_set_input_region(out->surface, region);
    wl_region_add(region, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_set_opaque_region(out->surface, region);
    wl_region_destroy(region);
    out->layer = zwlr_layer_shell_v1_get_layer_surface(
        bg->shell, out->surface, out->output,
        ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "wallpicker-background");
    zwlr_layer_surface_v1_set_anchor(out->layer, all_edges);
    zwlr_layer_surface_v1_set_exclusive_zone(out->layer, -1);
    zwlr_layer_surface_v1_add_listener(out->layer, &layer_listener, out);
    wl_surface_commit(out->surface);
  }
}

int RunWaylandBackground(const char *path) {
  struct stat ready_st;
  bool has_ready =
      fstat(WAYLAND_READY_FD, &ready_st) == 0 && S_ISFIFO(ready_st.st_mode);
  setsid();
  signal(SIGTERM, SIG_DFL);
  signal(SIGINT, SIG_DFL);
  signal(SIGPIPE, SIG_IGN);

  Background bg = {.source_fd = open(path, O_RDONLY | O_CLOEXEC)};
  wl_list_init(&bg.outputs);
  if (bg.source_fd < 0) { perror("Error: cannot open wallpaper"); goto fail; }
  bg.display = wl_display_connect(NULL);
  if (!bg.display) goto wl_fail;
  bg.registry = wl_display_get_registry(bg.display);
  wl_registry_add_listener(bg.registry, &registry_listener, &bg);
  if (wl_display_roundtrip(bg.display) < 0 || bg.failed || !bg.compositor ||
      !bg.shm || !bg.shell)
    goto wl_fail;
  CreateSurfaces(&bg);
  if (wl_display_roundtrip(bg.display) < 0) goto wl_fail;
  if (!DrawSource(&bg, true) || wl_display_roundtrip(bg.display) < 0) {
    fprintf(stderr, "Error: failed to render wallpaper: %s\n", path);
    goto fail;
  }

  if (has_ready) {
    char ok = 1;
    if (write(WAYLAND_READY_FD, &ok, 1) < 0) {}
    close(WAYLAND_READY_FD);
    has_ready = false;
  }

  while (!bg.failed) {
    CreateSurfaces(&bg);
    Output *out;
    wl_list_for_each(out, &bg.outputs, link) {
      if (out->dirty && out->width && out->height) {
        if (!DrawSource(&bg, false))
          wl_list_for_each(out, &bg.outputs, link) out->dirty = false;
        break;
      }
    }
    if (wl_display_dispatch(bg.display) < 0) break;
  }
  goto cleanup;

wl_fail:
  fprintf(stderr, "Error: Wayland wallpaper backend failed (requires wlr-layer-shell)\n");
fail:
  bg.failed = true;
  if (has_ready) close(WAYLAND_READY_FD);
cleanup:
  Output *out, *next;
  wl_list_for_each_safe(out, next, &bg.outputs, link) DestroyOutput(out);
  if (bg.source_fd >= 0) close(bg.source_fd);
  if (bg.shell) wl_proxy_destroy((struct wl_proxy *)bg.shell);
  if (bg.shm) wl_shm_destroy(bg.shm);
  if (bg.compositor) wl_compositor_destroy(bg.compositor);
  if (bg.registry) wl_registry_destroy(bg.registry);
  if (bg.display) wl_display_disconnect(bg.display);
  return bg.failed ? 1 : 0;
}

static bool IsWallpickerBackground(pid_t pid) {
  static const char expected[] = "wallpicker\0--wayland-background";
  char path[64], cmd[sizeof(expected)];
  snprintf(path, sizeof(path), "/proc/%ld/cmdline", (long)pid);
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  ssize_t n = read(fd, cmd, sizeof(cmd));
  close(fd);
  return n == (ssize_t)sizeof(cmd) && memcmp(cmd, expected, sizeof(cmd)) == 0;
}

bool ApplyWaylandWallpaper(const char *path) {
  const char *rt = getenv("XDG_RUNTIME_DIR");
  const char *disp = getenv("WAYLAND_DISPLAY");
  const char *slash = disp ? strrchr(disp, '/') : NULL;
  const char *base = slash ? slash + 1 : disp;
  char pid_path[PATH_MAX];
  int pn = (rt && rt[0] && base && base[0])
      ? snprintf(pid_path, sizeof(pid_path), "%s/wallpicker-%s.pid", rt, base)
      : -1;
  if (pn < 0 || (size_t)pn >= sizeof(pid_path)) {
    fprintf(stderr, "Error: Wayland wallpaper needs XDG_RUNTIME_DIR and WAYLAND_DISPLAY\n");
    return false;
  }

  int pid_fd = open(pid_path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
  int ready[2] = {-1, -1};
  pid_t pid = -1;
  bool ok = false;
  if (pid_fd < 0 || flock(pid_fd, LOCK_EX) < 0) {
    perror(pid_path);
    goto done;
  }
  if (pipe2(ready, O_CLOEXEC) < 0) {
    perror("Error creating wallpaper ready pipe");
    goto done;
  }

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, ready[1], WAYLAND_READY_FD);
  if (ready[1] != WAYLAND_READY_FD)
    posix_spawn_file_actions_addclose(&actions, ready[1]);
  posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
  char *args[] = {"wallpicker", "--wayland-background", (char *)path, NULL};
  int err = posix_spawn(&pid, "/proc/self/exe", &actions, NULL, args, environ);
  posix_spawn_file_actions_destroy(&actions);
  close(ready[1]);
  ready[1] = -1;

  if (err != 0) {
    fprintf(stderr, "Error starting wallpaper background: %s\n", strerror(err));
    pid = -1;
    goto done;
  }
  char status = 0;
  ssize_t n;
  do { n = read(ready[0], &status, 1); } while (n < 0 && errno == EINTR);
  ok = n == 1 && status == 1;
  if (n < 0) perror("Error reading wallpaper ready pipe");
  else if (!ok) fprintf(stderr, "Error: wallpaper background did not report ready\n");
  if (ok) {
    char buf[32] = {0};
    if (read(pid_fd, buf, sizeof(buf) - 1) > 0) {
      pid_t old = (pid_t)strtol(buf, NULL, 10);
      if (old > 1 && old != pid && IsWallpickerBackground(old))
        kill(old, SIGTERM);
    }
    if (lseek(pid_fd, 0, SEEK_SET) == 0 && ftruncate(pid_fd, 0) == 0)
      dprintf(pid_fd, "%ld\n", (long)pid);
  }
done:
  if (ready[0] >= 0) close(ready[0]);
  if (ready[1] >= 0) close(ready[1]);
  if (pid_fd >= 0) close(pid_fd);
  if (!ok && pid > 0) waitpid(pid, NULL, WNOHANG);
  if (ok) printf("Wallpaper change triggered: %s\n", path);
  return ok;
}
