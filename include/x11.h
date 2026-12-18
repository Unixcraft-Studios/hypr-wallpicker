#ifndef WALLPICKER_X11_H
#define WALLPICKER_X11_H

#include <stdbool.h>

/* Selection order is the order returned by XRandR. 
 * Names, 
 * not array positions, are the persistent identity of individual monitors. */

typedef struct {
  char *name;
  int x, y, width, height;
  bool primary;
  char *path;
} X11MonitorSelection;

typedef struct {
  X11MonitorSelection *items;
  int count;
} X11Selection;

bool GetX11Selection(X11Selection *selection);
void FreeX11Selection(X11Selection *selection);
bool SetX11SelectionPath(X11MonitorSelection *monitor, const char *path);

bool ApplyX11Selection(const X11Selection *selection);
bool ApplyAndSaveX11Selection(const X11Selection *selection);
int RestoreX11Selection(void);

bool ApplyX11Wallpaper(const char *path);
int RunX11Background(int argc, char **argv);
int ListX11Monitors(void);

#endif
