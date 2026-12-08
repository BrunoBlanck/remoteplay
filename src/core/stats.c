#include "core/stats.h"

#include <stdio.h>
#include <stdlib.h>

void stats_add(stat_series *s, double v) {
  if (s->count < STATS_MAX_SAMPLES) s->samples[s->count] = (float) v;
  s->count++;
  s->sum += v;
}

static int cmp_float(const void *a, const void *b) {
  float x = *(const float *) a, y = *(const float *) b;
  return (x > y) - (x < y);
}

void stats_format_reset(stat_series *s, char *out, int cap) {
  int n = s->count < STATS_MAX_SAMPLES ? s->count : STATS_MAX_SAMPLES;
  if (n == 0) {
    snprintf(out, cap, "%s -", s->name);
  } else {
    qsort(s->samples, n, sizeof(float), cmp_float);
    float p50 = s->samples[n / 2];
    float p99 = s->samples[(n * 99) / 100 < n ? (n * 99) / 100 : n - 1];
    snprintf(out, cap, "%s avg=%.2f p50=%.2f p99=%.2f max=%.2f", s->name,
             s->sum / s->count, p50, p99, s->samples[n - 1]);
  }
  s->count = 0;
  s->sum = 0;
}
