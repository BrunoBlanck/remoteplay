#pragma once
#include <stdint.h>

// Relogio monotonico de alta resolucao (QueryPerformanceCounter).
int64_t clock_us(void);
// Converte um valor de QPC (ex.: LastPresentTime da DXGI) para microssegundos.
int64_t clock_qpc_to_us(int64_t qpc);
