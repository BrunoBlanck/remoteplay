#pragma once
#include "encode/encoder.h"

#include <stdint.h>

// Thread de video: DXGI -> Video Processor (NV12 + escala) -> NVENC.
// Cada frame codificado sai pelo callback, chamado NA THREAD DE VIDEO
// (nao bloqueie nele: copie para a fila de envio e retorne).

typedef struct {
  int output_index;   // monitor (0 = primeiro)
  int width, height;  // resolucao do stream
  int fps;
  int bitrate_kbps;
  int preset;         // NVENC P1..P7
  int synthetic;      // 1 = padrao de teste gerado na GPU (nao captura a tela)
} video_config;

typedef struct {
  const encoder_packet *pkt;
  uint32_t seq;
  int64_t capture_us;  // instante em que o frame apareceu na tela (clock_us)
  int64_t ready_us;    // instante em que o bitstream ficou pronto
} video_frame;

typedef void (*video_frame_fn)(void *user, const video_frame *f);

typedef struct video_pipeline video_pipeline;

// Notebook hibrido: a tela so pode ser capturada com o processo na GPU integrada
// (ver gpu/hybrid.h). Retornado por video_start.
#define VIDEO_ERR_NEEDS_IGPU (-2)

// Bloqueia ate a inicializacao terminar. Retorna 0 se o pipeline esta rodando.
int video_start(video_pipeline **out, const video_config *cfg, video_frame_fn fn, void *user);
void video_stop(video_pipeline *v);

void video_request_idr(video_pipeline *v);
void video_set_bitrate(video_pipeline *v, int kbps);
void video_set_fps(video_pipeline *v, int fps);  // teto de FPS mudou no painel

// Teste rapido (sem encoder): a tela pode ser capturada por este processo?
// Retorna 0, VIDEO_ERR_NEEDS_IGPU (notebook hibrido) ou -1.
int video_probe(int output_index);
// 1 enquanto a thread estiver viva (0 depois de um erro fatal).
int video_running(video_pipeline *v);
