#pragma once
#include "gpu/d3d11.h"

// Fonte de teste sem usar a tela: gera na GPU o mesmo padrao do rp-pattern
// (numero do frame em 16 blocos binarios + barra vermelha andando).
// Serve para medir conversao + encode a 60 fps sem depender do DWM.
typedef struct synth_source synth_source;

int synth_open(synth_source **out, gpu_device *g, int w, int h);
void synth_close(synth_source *s);
// Desenha o frame numero `frame` e devolve a textura BGRA (valida ate a proxima chamada).
ID3D11Texture2D *synth_draw(synth_source *s, unsigned frame);
