#include "core/clock.h"

#include <windows.h>

static int64_t qpc_freq(void) {
  static int64_t f;
  if (!f) {
    LARGE_INTEGER li;
    QueryPerformanceFrequency(&li);
    f = li.QuadPart;
  }
  return f;
}

int64_t clock_qpc_to_us(int64_t qpc) {
  int64_t f = qpc_freq();
  return (qpc / f) * 1000000 + (qpc % f) * 1000000 / f;
}

int64_t clock_us(void) {
  LARGE_INTEGER li;
  QueryPerformanceCounter(&li);
  return clock_qpc_to_us(li.QuadPart);
}
