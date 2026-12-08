#include "core/log.h"
#include "core/fsutil.h"

#include <windows.h>
#include <stdarg.h>
#include <stdio.h>

static CRITICAL_SECTION s_lock;
static int s_lock_ready;
static FILE *s_file;
static int s_min_level = LOG_INFO;

void log_set_level(int min_level) { s_min_level = min_level; }

void log_init(const char *path_utf8) {
  if (!s_lock_ready) {
    InitializeCriticalSection(&s_lock);
    s_lock_ready = 1;
  }
  SetConsoleOutputCP(CP_UTF8);
  if (path_utf8) s_file = fs_fopen(path_utf8, "ab");
}

void log_close(void) {
  if (s_file) fclose(s_file);
  s_file = NULL;
}

void log_msg(int level, const char *fmt, ...) {
  static const char *names[] = {"DBG", "INF", "WRN", "ERR"};
  if (level < s_min_level) return;
  char msg[2048];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);

  SYSTEMTIME t;
  GetLocalTime(&t);
  char line[2200];
  snprintf(line, sizeof(line), "%04d-%02d-%02d %02d:%02d:%02d.%03d [%s] %s\n",
           t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
           t.wMilliseconds, names[level & 3], msg);

  if (s_lock_ready) EnterCriticalSection(&s_lock);
  fputs(line, level >= LOG_WARN ? stderr : stdout);
  if (s_file) {
    fputs(line, s_file);
    fflush(s_file);
  }
  if (s_lock_ready) LeaveCriticalSection(&s_lock);
}
