#pragma once

// Serie de amostras (em ms) para calcular p50/p99/max de uma etapa.
#define STATS_MAX_SAMPLES 2048

typedef struct {
  const char *name;
  int count;
  double sum;
  float samples[STATS_MAX_SAMPLES];
} stat_series;

void stats_add(stat_series *s, double value_ms);
// Escreve "nome p50=.. p99=.. max=.." em out e zera a serie.
void stats_format_reset(stat_series *s, char *out, int cap);
