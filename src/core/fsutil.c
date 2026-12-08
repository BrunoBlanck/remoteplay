#include "core/fsutil.h"

#include <windows.h>
#include <stdlib.h>
#include <string.h>

static void to_wide(const char *s, wchar_t *out, int cap) {
  if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cap)) out[0] = 0;
}

const char *fs_app_dir(void) {
  static char dir[MAX_PATH * 3];
  if (dir[0]) return dir;

  wchar_t base[MAX_PATH];
  DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) wcscpy(base, L".");

  wchar_t full[MAX_PATH + 32];
  _snwprintf(full, MAX_PATH + 32, L"%ls\\remoteplay", base);
  full[MAX_PATH + 31] = 0;
  CreateDirectoryW(full, NULL);
  WideCharToMultiByte(CP_UTF8, 0, full, -1, dir, sizeof(dir), NULL, NULL);
  return dir;
}

FILE *fs_fopen(const char *path_utf8, const char *mode) {
  wchar_t wpath[MAX_PATH * 2], wmode[16];
  to_wide(path_utf8, wpath, MAX_PATH * 2);
  to_wide(mode, wmode, 16);
  return _wfopen(wpath, wmode);
}

char *fs_read_all(const char *path_utf8, size_t *len_out) {
  FILE *f = fs_fopen(path_utf8, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (n < 0) {
    fclose(f);
    return NULL;
  }
  char *buf = (char *) malloc((size_t) n + 1);
  if (buf && fread(buf, 1, (size_t) n, f) != (size_t) n) {
    free(buf);
    buf = NULL;
  }
  fclose(f);
  if (!buf) return NULL;
  buf[n] = 0;
  if (len_out) *len_out = (size_t) n;
  return buf;
}

int fs_write_all(const char *path_utf8, const void *data, size_t len) {
  FILE *f = fs_fopen(path_utf8, "wb");
  if (!f) return -1;
  size_t w = fwrite(data, 1, len, f);
  fclose(f);
  return w == len ? 0 : -1;
}

void fs_join(char *out, size_t cap, const char *dir, const char *name) {
  snprintf(out, cap, "%s\\%s", dir, name);
}
