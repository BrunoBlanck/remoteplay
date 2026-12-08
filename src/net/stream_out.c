#include "net/stream_out.h"

#include <windows.h>
#include <stdlib.h>
#include <string.h>

#define QMAX 8  // ~130 ms a 60 fps: se passar disso a rede/servidor travou

static SRWLOCK s_lock = SRWLOCK_INIT;
static stream_msg *s_q[QMAX];
static int s_head, s_count;
static volatile LONG s_overflow;

static void clear_locked(void) {
  while (s_count) {
    free(s_q[s_head]);
    s_q[s_head] = NULL;
    s_head = (s_head + 1) % QMAX;
    s_count--;
  }
}

void stream_out_push(const video_frame *f) {
  stream_msg *m = malloc(sizeof(stream_msg) + STREAM_HDR + f->pkt->size);
  if (!m) return;
  m->len = STREAM_HDR + f->pkt->size;
  m->keyframe = f->pkt->keyframe;
  uint8_t *h = m->data;
  h[0] = STREAM_TYPE_VIDEO;
  h[1] = (uint8_t) (f->pkt->keyframe ? 1 : 0);
  h[2] = h[3] = 0;
  uint32_t seq = f->seq;
  uint64_t ts = (uint64_t) f->capture_us;
  memcpy(h + 4, &seq, 4);
  memcpy(h + 8, &ts, 8);
  memcpy(h + STREAM_HDR, f->pkt->data, f->pkt->size);

  AcquireSRWLockExclusive(&s_lock);
  if (s_count == QMAX) {
    // Servidor nao deu conta: descarta tudo (frames P sem referencia nao servem).
    clear_locked();
    InterlockedExchange(&s_overflow, 1);
  }
  s_q[(s_head + s_count) % QMAX] = m;
  s_count++;
  ReleaseSRWLockExclusive(&s_lock);
}

stream_msg *stream_out_pop(void) {
  stream_msg *m = NULL;
  AcquireSRWLockExclusive(&s_lock);
  if (s_count) {
    m = s_q[s_head];
    s_q[s_head] = NULL;
    s_head = (s_head + 1) % QMAX;
    s_count--;
  }
  ReleaseSRWLockExclusive(&s_lock);
  return m;
}

void stream_out_clear(void) {
  AcquireSRWLockExclusive(&s_lock);
  clear_locked();
  ReleaseSRWLockExclusive(&s_lock);
}

int stream_out_take_overflow(void) { return InterlockedExchange(&s_overflow, 0) != 0; }
