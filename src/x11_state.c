#define _XOPEN_SOURCE 700

#include "x11.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* Text state, no script. Spaces and tabs in image paths are
 * preserved(only the first tab is a delimiter). Reject line breaks. */
bool SetX11SelectionPath(X11MonitorSelection *monitor, const char *path) {
  if (!monitor || !path) return false;
  char *absolute = realpath(path, NULL);
  if (!absolute) {
    perror(path);
    return false;
  }
  if (strchr(absolute, '\n') || strchr(absolute, '\r')) {
    fprintf(stderr, "X11: wallpaper path contains an unsupported line break\n");
    free(absolute);
    return false;
  }
  free(monitor->path);
  monitor->path = absolute;
  return true;
}

static bool StatePaths(char *directory, size_t dir_size,
                       char *path, size_t path_size) {
  const char *state_home = getenv("XDG_STATE_HOME");
  const char *home = getenv("HOME");
  int n;
  if (state_home && state_home[0] == '/') {
    n = snprintf(directory, dir_size, "%s/wallpicker", state_home);
  } else if (home && home[0] == '/') {
    n = snprintf(directory, dir_size, "%s/.local/state/wallpicker", home);
  } else {
    fprintf(stderr, "X11: cannot locate user state directory\n");
    return false;
  }
  if (n < 0 || (size_t)n >= dir_size) return false;
  n = snprintf(path, path_size, "%s/x11-wallpapers.tsv", directory);
  return n >= 0 && (size_t)n < path_size;
}

static bool EnsureDirectory(const char *path) {
  if (mkdir(path, 0700) == 0) return true;
  if (errno != EEXIST) return false;
  struct stat st;
  return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool EnsureDirectoryTree(char *path) {
  for (char *p = path + 1; *p; p++) {
    if (*p != '/') continue;
    *p = '\0';
    bool ok = EnsureDirectory(path);
    *p = '/';
    if (!ok) return false;
  }
  return EnsureDirectory(path);
}

/* Serialize GUI saves with i3 restores. 
 * lock held while reading, applying, and replacing state, not selection. */
static int LockState(const char *directory) {
  char path[PATH_MAX];
  int n = snprintf(path, sizeof(path), "%s/x11-wallpapers.lock", directory);
  if (n < 0 || (size_t)n >= sizeof(path)) {
    errno = ENAMETOOLONG;
    return -1;
  }
  int fd = open(path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd < 0) return -1;
  if (flock(fd, LOCK_EX) != 0) {
    int err = errno;
    close(fd);
    errno = err;
    return -1;
  }
  return fd;
}

static bool WriteState(FILE *file, const X11Selection *selection) {
  if (!selection->items || selection->count <= 0) return false;
  for (int i = 0; i < selection->count; i++) {
    const X11MonitorSelection *monitor = &selection->items[i];
    if (!monitor->name || !monitor->name[0] ||
        strpbrk(monitor->name, "\t\r\n") ||
        !monitor->path || monitor->path[0] != '/' ||
        strpbrk(monitor->path, "\r\n")) {
      fprintf(stderr, "X11: invalid monitor state\n");
      return false;
    }
    if (fprintf(file, "%s\t%s\n", monitor->name, monitor->path) < 0)
      return false;
  }
  return true;
}

static bool ReadState(FILE *file, X11Selection *selection) {
  char *line = NULL;
  size_t capacity = 0;
  ssize_t n;
  bool ok = true;

  while ((n = getline(&line, &capacity, file)) >= 0) {
    if (memchr(line, '\0', (size_t)n)) {
      ok = false;
      break;
    }
    if (n > 0 && line[n - 1] == '\n') line[--n] = '\0';
    char *tab = strchr(line, '\t');
    if (!tab || tab == line || tab[1] != '/' || strchr(line, '\r')) {
      ok = false;
      break;
    }
    *tab = '\0';
    const char *path = tab + 1;
    for (int i = 0; i < selection->count; i++) {
      X11MonitorSelection *monitor = &selection->items[i];
      if (strcmp(line, monitor->name)) continue;
      if (monitor->path || !SetX11SelectionPath(monitor, path)) {
        ok = false;
      }
      break;
    }
    if (!ok) break;
  }
  if (ferror(file)) ok = false;
  free(line);

  /*  Disconnected, saved monitor is harmless. 
   *  Never guess a wallpaper for new monitor lacking state. */
  for (int i = 0; ok && i < selection->count; i++) {
    if (!selection->items[i].path) {
      fprintf(stderr, "X11: no saved wallpaper for %s\n",
              selection->items[i].name);
      ok = false;
    }
  }
  if (!ok) fprintf(stderr, "X11: invalid or incomplete saved wallpaper state\n");
  return ok;
}

bool ApplyAndSaveX11Selection(const X11Selection *selection) {
  char directory[PATH_MAX], path[PATH_MAX], temporary[PATH_MAX];
  if (!StatePaths(directory, sizeof(directory), path, sizeof(path))) {
    fprintf(stderr, "X11: state path is unavailable or too long\n");
    return false;
  }
  if (!EnsureDirectoryTree(directory)) {
    perror(directory);
    return false;
  }
  int lock = LockState(directory);
  if (lock < 0) {
    perror("X11: lock wallpaper state");
    return false;
  }

  bool ok = false;
  int n = snprintf(temporary, sizeof(temporary), "%s.tmp.XXXXXX", path);
  if (n < 0 || (size_t)n >= sizeof(temporary)) goto done;
  int fd = mkstemp(temporary);
  if (fd < 0) {
    perror("X11: create temporary wallpaper state");
    goto done;
  }

  FILE *file = fdopen(fd, "w");
  if (!file) {
    close(fd);
    goto remove_temporary;
  }
  bool written = WriteState(file, selection);
  if (fflush(file) != 0 || fsync(fd) != 0) written = false;
  if (fclose(file) != 0) written = false;
  if (!written) {
    fprintf(stderr, "X11: could not write wallpaper state\n");
    goto remove_temporary;
  }

  if (!ApplyX11Selection(selection)) goto remove_temporary;

  // Rename atomic on same FS.
  if (rename(temporary, path) != 0) {
    perror("X11: wallpaper applied, but could not save state");
    goto remove_temporary;
  }
  printf("X11: saved wallpaper state: %s\n", path);
  ok = true;
  goto done;

remove_temporary:
  unlink(temporary);
done:
  close(lock);
  return ok;
}

int RestoreX11Selection(void) {
  char directory[PATH_MAX], path[PATH_MAX];
  if (!StatePaths(directory, sizeof(directory), path, sizeof(path)))
    return 1;

   
  int lock = LockState(directory);
  if (lock < 0) {
    if (errno == ENOENT) return 0;
    perror("X11: lock wallpaper state");
    return 1;
  }

  FILE *file = fopen(path, "r");
  if (!file) {
    int err = errno;
    close(lock);
    if (err == ENOENT) return 0;
    errno = err;
    perror(path);
    return 1;
  }

  X11Selection selection = {0};
  bool ok = GetX11Selection(&selection);
  if (ok) ok = ReadState(file, &selection);
  fclose(file);
  if (ok) ok = ApplyX11Selection(&selection);
  FreeX11Selection(&selection);
  close(lock);
  return ok ? 0 : 1;
}
