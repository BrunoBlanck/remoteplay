#pragma once
#include "gpu/d3d11.h"

#include <stddef.h>
#include <stdint.h>

// Interface generica de encoder por hardware. Hoje so existe NVENC (nvenc.c);
// AMF/QSV entram na Fase 7 com a mesma interface.

typedef struct {
  int width, height;   // resolucao do stream (par)
  int fps;
  int bitrate_kbps;    // CBR
  int preset;          // 1..7 (P1 = mais rapido)
} encoder_params;

typedef struct {
  const uint8_t *data;  // H.264 Annex B; valido ate a proxima chamada de encode
  size_t size;
  int keyframe;
  double encode_ms;     // EncodePicture -> bitstream pronto
} encoder_packet;

typedef struct encoder encoder;

int encoder_open_nvenc(encoder **out, gpu_device *g, const encoder_params *p);
void encoder_close(encoder *e);

// Textura NV12 (BIND_RENDER_TARGET) do pool para a conversao escrever o proximo frame.
ID3D11Texture2D *encoder_next_input(encoder *e);

// Codifica a textura devolvida pelo ultimo encoder_next_input (modo sincrono).
int encoder_encode(encoder *e, int64_t timestamp_us, int force_idr, encoder_packet *pkt);

// Muda o bitrate e/ou o fps sem reiniciar a sessao (0 = manter).
int encoder_set_rate(encoder *e, int kbps, int fps);
