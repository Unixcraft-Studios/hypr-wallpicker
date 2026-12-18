#define _POSIX_C_SOURCE 200809L

#include "x11.h"
#include "wallpaper_image.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrandr.h>

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  Display *display;
  Window root;
  XWindowAttributes attrs;
  XRRMonitorInfo *monitors;
  int count;
} X11Desktop;

typedef struct {
  const char *name;
  const char *path;
  bool matched;
} MonitorOverride;

/* This backend runs synchronously, after the picker shuts down.
 * Asynchronous X errors are collected at XSync boundaries. */
static int x_error;

static int CatchXError(Display *display, XErrorEvent *event) {
  (void)display;
  x_error = event->error_code;
  return 0;
}

static bool SyncX(Display *display, const char *operation) {
  XSync(display, False);
  if (!x_error) return true;

  char message[256];
  XGetErrorText(display, x_error, message, sizeof(message));
  fprintf(stderr, "X11: %s: %s\n", operation, message);
  x_error = 0;
  return false;
}

static bool ReadDesktop(X11Desktop *desktop) {
  Display *d = desktop->display;
  int event_base, error_base, major, minor;
  if (!XRRQueryExtension(d, &event_base, &error_base) ||
      !XRRQueryVersion(d, &major, &minor) ||
      major < 1 || (major == 1 && minor < 5)) {
    fprintf(stderr, "X11: RandR 1.5 or newer is required\n");
    return false;
  }

  desktop->root = DefaultRootWindow(d);
  if (!XGetWindowAttributes(d, desktop->root, &desktop->attrs))
    return false;

  desktop->monitors = XRRGetMonitors(d, desktop->root, True, &desktop->count);
  if (!desktop->monitors || desktop->count <= 0) {
    fprintf(stderr, "X11: no active RandR monitors\n");
    return false;
  }

  return true;
}

static void PrintMonitor(Display *d, const XRRMonitorInfo *monitor) {
  char *name = XGetAtomName(d, monitor->name);
  printf("X11: %s %dx%d%+d%+d%s\n",
         name ? name : "(unnamed)", monitor->width, monitor->height,
         monitor->x, monitor->y, monitor->primary ? " primary" : "");
  if (name) XFree(name);
}

int ListX11Monitors(void) {
  X11Desktop desktop = {.display = XOpenDisplay(NULL)};
  if (!desktop.display) {
    fprintf(stderr, "X11: cannot open DISPLAY\n");
    return 1;
  }

  bool ok = ReadDesktop(&desktop);
  if (ok) {
    printf("X11: root %dx%d\n", desktop.attrs.width, desktop.attrs.height);
    for (int i = 0; i < desktop.count; i++)
      PrintMonitor(desktop.display, &desktop.monitors[i]);
  }

  if (desktop.monitors) XRRFreeMonitors(desktop.monitors);
  XCloseDisplay(desktop.display);
  return ok ? 0 : 1;
}

void FreeX11Selection(X11Selection *selection) {
  for (int i = 0; i < selection->count; i++) {
    free(selection->items[i].name);
    free(selection->items[i].path);
  }
  free(selection->items);
  *selection = (X11Selection){0};
}

bool GetX11Selection(X11Selection *selection) {
  *selection = (X11Selection){0};
  X11Desktop desktop = {.display = XOpenDisplay(NULL)};
  if (!desktop.display) {
    fprintf(stderr, "X11: cannot open DISPLAY\n");
    return false;
  }

  bool ok = ReadDesktop(&desktop);
  if (ok) {
    selection->items = calloc((size_t)desktop.count, sizeof(*selection->items));
    ok = selection->items != NULL;
  }
  if (ok) {
    selection->count = desktop.count;
    for (int i = 0; i < desktop.count; i++) {
      const XRRMonitorInfo *m = &desktop.monitors[i];
      char *name = XGetAtomName(desktop.display, m->name);
      char *copy = name ? strdup(name) : NULL;
      if (name) XFree(name);
      if (!copy) {
        ok = false;
        break;
      }
      selection->items[i] = (X11MonitorSelection){
          .name = copy, .x = m->x, .y = m->y,
          .width = m->width, .height = m->height,
          .primary = m->primary,
      };
    }
  }
  if (desktop.monitors) XRRFreeMonitors(desktop.monitors);
  XCloseDisplay(desktop.display);
  if (!ok) FreeX11Selection(selection);
  return ok;
}

static bool SameMonitor(const XRRMonitorInfo *a, const XRRMonitorInfo *b) {
  return a->name == b->name &&
         a->x == b->x && a->y == b->y &&
         a->width == b->width && a->height == b->height;
}

static bool TopologyUnchanged(const X11Desktop *desktop) {
  XWindowAttributes attrs;
  Display *d = desktop->display;
  if (!XGetWindowAttributes(d, desktop->root, &attrs) ||
      attrs.width != desktop->attrs.width ||
      attrs.height != desktop->attrs.height ||
      attrs.depth != desktop->attrs.depth ||
      attrs.visual != desktop->attrs.visual)
    return false;

  int count = 0;
  XRRMonitorInfo *monitors = XRRGetMonitors(d, desktop->root, True, &count);
  bool same = monitors && count == desktop->count;
  for (int i = 0; same && i < desktop->count; i++) {
    bool found = false;
    for (int j = 0; j < count; j++) {
      if (SameMonitor(&desktop->monitors[i], &monitors[j])) {
        found = true;
        break;
      }
    }
    if (!found) same = false;
  }
  if (monitors) XRRFreeMonitors(monitors);
  return same;
}

static bool ValidMonitor(const X11Desktop *desktop, const XRRMonitorInfo *m) {
  return m->x >= 0 && m->y >= 0 && m->width > 0 && m->height > 0 &&
         (int64_t)m->x + m->width <= desktop->attrs.width &&
         (int64_t)m->y + m->height <= desktop->attrs.height;
}

/* Scale each RGB channel to its native TrueColor visual mask instead
 * of assuming every X server uses 0x00RRGGBB pixels. */
static unsigned long PackChannel(unsigned char value, unsigned long mask) {
  unsigned shift = 0;
  while (!(mask & 1UL)) {
    shift++;
    mask >>= 1;
  }
  return (unsigned long)(((uint64_t)value * mask + 127) / 255) << shift;
}

static bool ValidMask(unsigned long mask) {
  if (!mask || mask > UINT32_MAX) return false;
  while (!(mask & 1UL)) mask >>= 1;
  return (mask & (mask + 1UL)) == 0;
}

static bool ValidVisual(const Visual *visual) {
  unsigned long r = visual->red_mask;
  unsigned long g = visual->green_mask;
  unsigned long b = visual->blue_mask;
  return visual->class == TrueColor && ValidMask(r) &&
         ValidMask(g) && ValidMask(b) &&
         !(r & g) && !(r & b) && !(g & b);
}

static bool UploadMonitor(const X11Desktop *desktop, Pixmap pixmap, GC gc,
                          const XRRMonitorInfo *monitor,
                          const WallpaperImage *image) {
  /* Reject mismatched dimensions instead of stretching or spilling pixels
   * onto another monitor. The producer must fit the live XRandR rectangle. */
  if (!image->pixels || image->width != monitor->width ||
      image->height != monitor->height)
    return false;

  Display *d = desktop->display;
  XImage *xi = XCreateImage(d, desktop->attrs.visual, desktop->attrs.depth,
                            ZPixmap, 0, NULL, image->width, image->height, 32, 0);
  if (!xi || xi->bytes_per_line <= 0 ||
      (size_t)xi->bytes_per_line > SIZE_MAX / (size_t)image->height) {
    if (xi) XDestroyImage(xi);
    return false;
  }

  xi->data = calloc((size_t)xi->bytes_per_line, (size_t)image->height);
  if (!xi->data) {
    XDestroyImage(xi);
    return false;
  }

  /* LUTs avoid mask/shift calculation per channel per pixel. */
  unsigned long red[256], green[256], blue[256];
  const Visual *visual = desktop->attrs.visual;
  for (unsigned i = 0; i < 256; i++) {
    red[i] = PackChannel((unsigned char)i, visual->red_mask);
    green[i] = PackChannel((unsigned char)i, visual->green_mask);
    blue[i] = PackChannel((unsigned char)i, visual->blue_mask);
  }

  const unsigned char *pixel = image->pixels;
  for (int y = 0; y < image->height; y++) {
    for (int x = 0; x < image->width; x++, pixel += 4) {
      /* Flatten transparent input over black. */
      unsigned a = pixel[3];
      unsigned long rgb = red[(pixel[0] * a + 127) / 255] |
                          green[(pixel[1] * a + 127) / 255] |
                          blue[(pixel[2] * a + 127) / 255];
      XPutPixel(xi, x, y, rgb);
    }
  }

  XPutImage(d, pixmap, gc, xi, 0, 0, monitor->x, monitor->y,
            image->width, image->height);
  XDestroyImage(xi);
  return true;
}

static Pixmap GetPixmapProperty(Display *d, Window root, Atom property) {
  Atom type;
  int format;
  unsigned long count, after;
  unsigned char *data = NULL;
  Pixmap pixmap = None;

  if (XGetWindowProperty(d, root, property, 0, 1, False, XA_PIXMAP,
                         &type, &format, &count, &after, &data) == Success &&
      type == XA_PIXMAP && format == 32 && count == 1 && after == 0 && data)
    pixmap = *(unsigned long *)data;

  if (data) XFree(data);
  return pixmap;
}

/* Publish only after every monitor has been prepared successfully.
 * The caller owns a dedicated X connection containing only this pixmap
 * (the GC has already been freed). */
static bool PublishPixmap(X11Desktop *desktop, Pixmap pixmap, bool *retained) {
  Display *d = desktop->display;
  Window root = desktop->root;
  Atom root_atom = XInternAtom(d, "_XROOTPMAP_ID", False);
  Atom eset_atom = XInternAtom(d, "ESETROOT_PMAP_ID", False);
  Atom own_atom = XInternAtom(d, "_WALLPICKER_ROOT_PIXMAP", False);
  if (!root_atom || !eset_atom || !own_atom)
    return false;

  /* Keep this grab short: never decode or upload images while grabbed.
   * XCloseDisplay releases the grab on success, after retaining resources. */
  XGrabServer(d);
  if (!TopologyUnchanged(desktop) || !SyncX(d, "check topology")) {
    fprintf(stderr, "X11: monitor layout changed; retry wallpaper application\n");
    XUngrabServer(d);
    return false;
  }

  Pixmap old = GetPixmapProperty(d, root, root_atom);
  Pixmap eset = GetPixmapProperty(d, root, eset_atom);
  Pixmap owned = GetPixmapProperty(d, root, own_atom);

  XSetCloseDownMode(d, RetainPermanent);
  if (!SyncX(d, "retain pixmap")) {
    XSetCloseDownMode(d, DestroyAll);
    XUngrabServer(d);
    return false;
  }
  *retained = true;

  XSetWindowBackgroundPixmap(d, root, pixmap);
  XChangeProperty(d, root, root_atom, XA_PIXMAP, 32, PropModeReplace,
                  (unsigned char *)&pixmap, 1);
  XChangeProperty(d, root, eset_atom, XA_PIXMAP, 32, PropModeReplace,
                  (unsigned char *)&pixmap, 1);
  XChangeProperty(d, root, own_atom, XA_PIXMAP, 32, PropModeReplace,
                  (unsigned char *)&pixmap, 1);
  XClearWindow(d, root);

  if (!SyncX(d, "publish root pixmap")) {
    /* Do not destroy a pixmap that the root may already reference. */
    XUngrabServer(d);
    return false;
  }

  /* Retire only a previous wallpicker resource, never a foreign client.
   * A stale ID is harmless: its X error is collected here. */
  if (old != None && old != pixmap && old == eset && old == owned) {
    XKillClient(d, old);
    (void)SyncX(d, "retire previous wallpicker pixmap");
  }

  return true;
}

static const char *MonitorPath(Display *d, const XRRMonitorInfo *monitor,
                               const char *fallback, MonitorOverride *overrides,
                               int count) {
  if (!count) return fallback;
  char *name = XGetAtomName(d, monitor->name);
  if (!name) return NULL;

  const char *path = fallback;
  for (int i = 0; i < count; i++) {
    if (!strcmp(name, overrides[i].name)) {
      overrides[i].matched = true;
      path = overrides[i].path;
      break;
    }
  }
  XFree(name);
  return path;
}

static bool ApplyDesktop(const char *path, MonitorOverride *overrides, int count) {
  X11Desktop desktop = {.display = XOpenDisplay(NULL)};
  if (!desktop.display) {
    fprintf(stderr, "X11: cannot open DISPLAY\n");
    return false;
  }

  Display *d = desktop.display;
  int (*previous_handler)(Display *, XErrorEvent *) = XSetErrorHandler(CatchXError);
  x_error = 0;
  Pixmap pixmap = None;
  GC gc = NULL;
  WallpaperImage source = {0};
  WallpaperImage fitted = {0};
  const char **paths = NULL;
  bool ok = false, retained = false;

  const char *backend = getenv("WALLPICKER_IMAGE_BACKEND");
  bool use_ffmpeg = backend && !strcmp(backend, "ffmpeg");
  if (backend && backend[0] && !use_ffmpeg && strcmp(backend, "raylib")) {
    fprintf(stderr, "X11: WALLPICKER_IMAGE_BACKEND must be raylib or ffmpeg\n");
    goto done;
  }

  if (!ReadDesktop(&desktop) || !SyncX(d, "discover monitors"))
    goto done;

  /* Destination X11 request coordinates are signed 16-bit. Refuse rather
   * than wrap an unusually large virtual desktop. */
  if (desktop.attrs.width <= 0 || desktop.attrs.height <= 0 ||
      desktop.attrs.width > INT16_MAX || desktop.attrs.height > INT16_MAX ||
      !ValidVisual(desktop.attrs.visual)) {
    fprintf(stderr, "X11: unsupported root size or non-TrueColor visual\n");
    goto done;
  }

  printf("X11: root %dx%d\n", desktop.attrs.width, desktop.attrs.height);
  paths = calloc((size_t)desktop.count, sizeof(*paths));
  if (!paths) goto done;

  for (int i = 0; i < desktop.count; i++) {
    XRRMonitorInfo *m = &desktop.monitors[i];
    PrintMonitor(d, m);
    if (!ValidMonitor(&desktop, m)) {
      fprintf(stderr, "X11: monitor outside root bounds; refusing to apply\n");
      goto done;
    }
    paths[i] = MonitorPath(d, m, path, overrides, count);
    if (!paths[i]) {
      fprintf(stderr, "X11: no wallpaper assigned to an active monitor; retry selection\n");
      goto done;
    }

    /* Cloned monitors may overlap exactly. Two distinct images cannot
     * occupy the same root pixels; reject ambiguous layouts. */
    for (int j = 0; j < i; j++) {
      XRRMonitorInfo *other = &desktop.monitors[j];
      bool overlap = m->x < other->x + other->width &&
                     other->x < m->x + m->width &&
                     m->y < other->y + other->height &&
                     other->y < m->y + m->height;
      bool same_rect = m->x == other->x && m->y == other->y &&
                       m->width == other->width && m->height == other->height;
      if (overlap && (!same_rect || strcmp(paths[i], paths[j]))) {
        fprintf(stderr, "X11: overlapping monitor regions are ambiguous\n");
        goto done;
      }
    }
  }
  for (int i = 0; i < count; i++) {
    if (!overrides[i].matched) {
      fprintf(stderr, "X11: unknown active monitor: %s\n", overrides[i].name);
      goto done;
    }
  }

  pixmap = XCreatePixmap(d, desktop.root, desktop.attrs.width,
                          desktop.attrs.height, desktop.attrs.depth);
  if (!pixmap || !SyncX(d, "create root pixmap")) goto done;

  gc = XCreateGC(d, pixmap, 0, NULL);
  if (!gc || !SyncX(d, "create GC")) goto done;

  /* Black-fill unused gaps in the virtual desktop. */
  XSetForeground(d, gc, 0);
  XFillRectangle(d, pixmap, gc, 0, 0,
                 desktop.attrs.width, desktop.attrs.height);

  const char *loaded = NULL;
  for (int i = 0; i < desktop.count; i++) {
    const XRRMonitorInfo *m = &desktop.monitors[i];
    /* RandR monitor dimensions are already in root coordinates, including
     * portrait/rotation. Never swap these dimensions or use GUI geometry. */
    bool prepared;
    if (use_ffmpeg) {
      prepared = CoverWallpaperFFmpeg(paths[i], m->width, m->height, &fitted);
    } else {
      if (!loaded || strcmp(loaded, paths[i])) {
        FreeWallpaperImage(&source);
        if (!LoadWallpaperImage(paths[i], &source)) {
          fprintf(stderr, "X11: cannot decode %s\n", paths[i]);
          goto done;
        }
        loaded = paths[i];
      }
      prepared = CoverWallpaperImage(&source, m->width, m->height, &fitted);
    }

    if (!prepared || !UploadMonitor(&desktop, pixmap, gc, m, &fitted) ||
        !SyncX(d, "upload wallpaper")) {
      fprintf(stderr, "X11: failed to fit %s to %dx%d%+d%+d\n",
              paths[i], m->width, m->height, m->x, m->y);
      goto done;
    }

    printf("X11: fitted %dx%d%+d%+d via %s: %s\n", fitted.width,
           fitted.height, m->x, m->y, use_ffmpeg ? "ffmpeg" : "raylib", paths[i]);
    FreeWallpaperImage(&fitted);
  }

  XFreeGC(d, gc);
  gc = NULL;
  if (!SyncX(d, "finish rendering")) goto done;
  ok = PublishPixmap(&desktop, pixmap, &retained);

done:
  if (gc) XFreeGC(d, gc);
  if (pixmap && !retained) XFreePixmap(d, pixmap);
  FreeWallpaperImage(&fitted);
  FreeWallpaperImage(&source);
  free(paths);
  if (desktop.monitors) XRRFreeMonitors(desktop.monitors);
  XCloseDisplay(d);
  XSetErrorHandler(previous_handler);
  if (ok) printf("X11: wallpaper applied\n");
  return ok;
}

bool ApplyX11Selection(const X11Selection *selection) {
  if (selection->count <= 0 || !selection->items)
    return false;

  MonitorOverride *overrides = calloc((size_t)selection->count,
                                       sizeof(*overrides));
  if (!overrides) return false;

  bool ok = true;
  for (int i = 0; i < selection->count; i++) {
    const X11MonitorSelection *m = &selection->items[i];
    if (!m->name || !m->path) {
      ok = false;
      break;
    }
    overrides[i].name = m->name;
    overrides[i].path = m->path;
  }
  /* No fallback: all currently active monitors must be assigned exactly
   * once. ApplyDesktop queries the current geometry by monitor name. */
  if (ok) ok = ApplyDesktop(NULL, overrides, selection->count);
  free(overrides);
  return ok;
}

bool ApplyX11Wallpaper(const char *path) {
  return ApplyDesktop(path, NULL, 0);
}

int RunX11Background(int argc, char **argv) {
  if (argc < 1 || argc % 2 == 0) {
    fprintf(stderr, "Usage: wallpicker --x11-background IMAGE [MONITOR IMAGE ...]\n");
    return 1;
  }

  int count = (argc - 1) / 2;
  if (!count) return ApplyX11Wallpaper(argv[0]) ? 0 : 1;

  MonitorOverride *overrides = calloc((size_t)count, sizeof(*overrides));
  if (!overrides) return 1;
  for (int i = 0; i < count; i++) {
    overrides[i].name = argv[1 + 2 * i];
    overrides[i].path = argv[2 + 2 * i];
    for (int j = 0; j < i; j++) {
      if (!strcmp(overrides[i].name, overrides[j].name)) {
        fprintf(stderr, "X11: duplicate monitor override: %s\n", overrides[i].name);
        free(overrides);
        return 1;
      }
    }
  }
  bool ok = ApplyDesktop(argv[0], overrides, count);
  free(overrides);
  return ok ? 0 : 1;
}
