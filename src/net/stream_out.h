#pragma once
#include "video/video_pipeline.h"

#include <stddef.h>
#include <stdint.h>

// Fila de frames de video prontos para enviar: a thread de video empurra
// (stream_out_push) e a thread do servidor retira (stream_out_pop).
//
// Mensagem binaria enviada a TV (little-endian), secao 5 do plano:
//   u8 type (1 = video) | u8 flags (bit0 = keyframe) | u16 reservado
//   u32 seq | u64 ts_capture_us | payload H.264 Annex B
#define STREAM_HDR 16
#define STREAM_TYPE_VIDEO 1

typedef struct {
  size_t len;  // cabecalho + payload
  int keyframe;
  uint8_t data[];
} stream_msg;

void stream_out_push(const video_frame *f);
stream_msg *stream_out_pop(void);  // NULL se vazia; libere com free()
void stream_out_clear(void);
// 1 se a fila encheu e frames foram descartados desde a ultima chamada
// (a referencia quebrou: os clientes precisam esperar um keyframe).
int stream_out_take_overflow(void);
