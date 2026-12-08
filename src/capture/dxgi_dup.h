#pragma once
#include "gpu/d3d11.h"

#include <stdint.h>

// Captura da tela via DXGI Desktop Duplication. O frame novo e copiado (na GPU)
// para uma textura propria e liberado na hora, para nao segurar o DWM.
typedef struct dxgi_dup dxgi_dup;

enum {
  DUP_FRAME = 1,        // frame novo copiado em *out
  DUP_TIMEOUT = 0,      // nada mudou na tela
  DUP_LOST = -1,        // acesso perdido (resolucao mudou, tela cheia exclusiva...): chame dup_reset
  DUP_ERROR = -2,       // erro fatal (device removido)
  DUP_UNSUPPORTED = -3, // este adaptador nao pode duplicar a saida (notebook hibrido)
};

int dup_open(dxgi_dup **out, gpu_device *g);
void dup_close(dxgi_dup *d);

// Recria a duplicacao. Retorna 0 se ok; o tamanho pode ter mudado.
int dup_reset(dxgi_dup *d);

// Espera ate timeout_ms por um frame. Em DUP_FRAME, *out aponta para a textura
// BGRA propria (valida ate a proxima chamada) e *present_us e o instante (clock_us)
// em que o frame foi apresentado na tela.
int dup_next(dxgi_dup *d, unsigned timeout_ms, ID3D11Texture2D **out, int64_t *present_us);

void dup_size(const dxgi_dup *d, int *w, int *h);
