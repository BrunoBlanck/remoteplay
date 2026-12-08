#pragma once
#include "gpu/d3d11.h"

// Copia um frame NV12 de uma GPU para outra (notebook hibrido: a tela esta na
// GPU integrada e o NVENC na NVIDIA). Hoje passa pela RAM: le do staging da
// GPU de origem e escreve no staging da GPU de destino (~3 MB por frame em 1080p).
// So entra quando a tela NAO esta na GPU do encoder; no desktop o caminho e 100% GPU.
typedef struct gpu_xfer gpu_xfer;

int xfer_open(gpu_xfer **out, gpu_device *src, gpu_device *dst, int w, int h);
void xfer_close(gpu_xfer *x);
// src_tex: NV12 no device de origem. dst_tex: NV12 (DEFAULT) no device de destino.
int xfer_run(gpu_xfer *x, ID3D11Texture2D *src_tex, ID3D11Texture2D *dst_tex);
