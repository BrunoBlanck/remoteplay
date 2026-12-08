#pragma once
#include "gpu/d3d11.h"

// BGRA (tamanho do monitor) -> NV12 (tamanho do stream) na GPU, com o
// D3D11 Video Processor. Mantem a proporcao (barras pretas se precisar).
// Saida BT.709, faixa limitada (16-235).
typedef struct gpu_convert gpu_convert;

int convert_open(gpu_convert **out, gpu_device *g, int in_w, int in_h, int out_w, int out_h, int fps);
void convert_close(gpu_convert *c);

// in: textura BGRA de in_w x in_h. dst: textura NV12 de out_w x out_h com BIND_RENDER_TARGET.
int convert_run(gpu_convert *c, ID3D11Texture2D *in, ID3D11Texture2D *dst);
