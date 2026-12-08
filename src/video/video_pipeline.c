#include "video/video_pipeline.h"

#include "capture/dxgi_dup.h"
#include "capture/synthetic.h"
#include "core/clock.h"
#include "core/log.h"
#include "core/stats.h"
#include "gpu/convert.h"
#include "gpu/xfer.h"

#include <avrt.h>
#include <process.h>
#include <stdlib.h>

#define STATS_INTERVAL_US 5000000
#define KEEPALIVE_US 1000000  // tela parada: repete 1 frame por segundo

struct video_pipeline {
  video_config cfg;
  video_frame_fn fn;
  void *user;
  HANDLE thread;
  HANDLE ready;
  int init_rc;
  volatile LONG stop;
  volatile LONG running;
  volatile LONG want_idr;
  volatile LONG want_kbps;
  volatile LONG want_fps;

  gpu_device g;       // GPU da tela (captura + conversao)
  gpu_device g_enc;   // GPU do encoder, so no modo hibrido
  int hybrid;
  ID3D11Texture2D *mid_nv12;  // NV12 na GPU da tela (modo hibrido)
  gpu_xfer *xfer;
  dxgi_dup *dup;
  synth_source *synth;  // --synthetic: padrao gerado na GPU em vez da tela
  gpu_convert *conv;
  encoder *enc;
  int cap_w, cap_h;
  uint32_t seq;

  stat_series st_convert, st_xfer, st_encode, st_latency, st_size;
  int64_t frames, bytes, idrs, dropped, stats_t0;
};

static int open_convert(video_pipeline *v) {
  convert_close(v->conv);
  v->conv = NULL;
  if (v->dup) dup_size(v->dup, &v->cap_w, &v->cap_h);
  return convert_open(&v->conv, &v->g, v->cap_w, v->cap_h, v->cfg.width, v->cfg.height, v->cfg.fps);
}

static int init(video_pipeline *v) {
  if (gpu_open(&v->g, v->cfg.output_index) != 0) return -1;
  if (v->cfg.synthetic) {
    v->cap_w = v->g.desktop_w;
    v->cap_h = v->g.desktop_h;
    if (synth_open(&v->synth, &v->g, v->cap_w, v->cap_h) != 0) return -1;
  } else {
    int rc;
    for (int tries = 0; (rc = dup_open(&v->dup, &v->g)) == DUP_LOST && tries < 50; tries++) Sleep(100);
    if (rc == DUP_UNSUPPORTED) return VIDEO_ERR_NEEDS_IGPU;
    if (rc != 0) return -1;
  }
  if (open_convert(v) != 0) return -1;

  gpu_device *enc_dev = &v->g;
  if (v->g.vendor_id != GPU_VENDOR_NVIDIA) {
    // Tela na GPU integrada: o NVENC roda na NVIDIA e o frame atravessa entre as GPUs.
    if (gpu_open_vendor(&v->g_enc, GPU_VENDOR_NVIDIA) != 0) {
      LOGE("A tela esta em '%s' e nao achei GPU NVIDIA para o NVENC.", v->g.adapter_name);
      return -1;
    }
    v->hybrid = 1;
    enc_dev = &v->g_enc;
    D3D11_TEXTURE2D_DESC td = {0};
    td.Width = v->cfg.width;
    td.Height = v->cfg.height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_NV12;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(ID3D11Device_CreateTexture2D(v->g.dev, &td, NULL, &v->mid_nv12))) return -1;
    if (xfer_open(&v->xfer, &v->g, &v->g_enc, v->cfg.width, v->cfg.height) != 0) return -1;
  }
  encoder_params ep = {v->cfg.width, v->cfg.height, v->cfg.fps, v->cfg.bitrate_kbps, v->cfg.preset};
  if (encoder_open_nvenc(&v->enc, enc_dev, &ep) != 0) return -1;
  return 0;
}

static void shutdown_all(video_pipeline *v) {
  encoder_close(v->enc);
  xfer_close(v->xfer);
  SAFE_RELEASE(v->mid_nv12);
  convert_close(v->conv);
  dup_close(v->dup);
  synth_close(v->synth);
  v->synth = NULL;
  gpu_close(&v->g_enc);
  gpu_close(&v->g);
  v->xfer = NULL;
  v->enc = NULL;
  v->conv = NULL;
  v->dup = NULL;
}

static void report_stats(video_pipeline *v, int64_t now) {
  double secs = (now - v->stats_t0) / 1e6;
  if (secs <= 0) return;
  char a[160], b[160], c[160], d[160], x[160] = "";
  if (v->hybrid) {
    x[0] = ' ';
    x[1] = '|';
    x[2] = ' ';
    stats_format_reset(&v->st_xfer, x + 3, sizeof(x) - 3);
  }
  stats_format_reset(&v->st_convert, a, sizeof(a));
  stats_format_reset(&v->st_encode, b, sizeof(b));
  stats_format_reset(&v->st_latency, c, sizeof(c));
  stats_format_reset(&v->st_size, d, sizeof(d));
  LOGI("video: %.1f fps, %.1f Mbps, %lld IDR, %lld descartados | ms: %s%s | %s | %s | KB: %s",
       v->frames / secs, v->bytes * 8 / secs / 1e6, v->idrs, v->dropped, a, x, b, c, d);
  v->frames = v->bytes = v->idrs = v->dropped = 0;
  v->stats_t0 = now;
}

// Converte o ultimo frame capturado e codifica.
static int encode_frame(video_pipeline *v, ID3D11Texture2D *bgra, int64_t capture_us) {
  int64_t t0 = clock_us();
  ID3D11Texture2D *nv12 = encoder_next_input(v->enc);
  if (v->hybrid) {
    if (convert_run(v->conv, bgra, v->mid_nv12) != 0) return -1;
    int64_t tx = clock_us();
    if (xfer_run(v->xfer, v->mid_nv12, nv12) != 0) return -1;
    stats_add(&v->st_xfer, (clock_us() - tx) / 1000.0);
  } else if (convert_run(v->conv, bgra, nv12) != 0) {
    return -1;
  }
  int64_t t1 = clock_us();

  int idr = InterlockedExchange(&v->want_idr, 0) != 0;
  encoder_packet pkt;
  if (encoder_encode(v->enc, capture_us, idr, &pkt) != 0) return -1;
  int64_t t2 = clock_us();

  video_frame f = {&pkt, v->seq++, capture_us, t2};
  v->fn(v->user, &f);

  stats_add(&v->st_convert, (t1 - t0) / 1000.0);
  stats_add(&v->st_encode, pkt.encode_ms);
  stats_add(&v->st_latency, (t2 - capture_us) / 1000.0);
  stats_add(&v->st_size, pkt.size / 1024.0);
  v->frames++;
  v->bytes += (int64_t) pkt.size;
  if (pkt.keyframe) v->idrs++;
  return 0;
}

// Fonte sintetica: um frame novo a cada periodo exato (timer de alta resolucao).
static void synthetic_loop(video_pipeline *v) {
  int64_t period = 1000000 / v->cfg.fps;
  HANDLE timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  int64_t next = clock_us();
  unsigned n = 0;
  while (!v->stop) {
    LONG kbps = InterlockedExchange(&v->want_kbps, 0);
    LONG fps = InterlockedExchange(&v->want_fps, 0);
    if (kbps > 0 || fps > 0) {
      if (fps > 0) v->cfg.fps = fps;
      encoder_set_rate(v->enc, kbps, fps);
    }
    period = 1000000 / v->cfg.fps;
    int64_t now = clock_us();
    if (next - now > 1500 && timer) {
      LARGE_INTEGER due;
      due.QuadPart = -(next - now - 1000) * 10;  // acorda ~1 ms antes, o resto e espera ativa
      SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
      WaitForSingleObject(timer, INFINITE);
    }
    while ((now = clock_us()) < next) YieldProcessor();
    if (now - next > period) {  // atrasou mais de 1 frame: conta como descartado
      v->dropped += (now - next) / period;
      next = now;
    }
    next += period;
    ID3D11Texture2D *tex = synth_draw(v->synth, n++);
    if (encode_frame(v, tex, clock_us()) != 0) break;
    if (now - v->stats_t0 >= STATS_INTERVAL_US) report_stats(v, now);
  }
  if (timer) CloseHandle(timer);
}

static unsigned __stdcall video_thread(void *arg) {
  video_pipeline *v = arg;
  DWORD task_idx = 0;
  HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Capture", &task_idx);
  if (mmcss) AvSetMmThreadPriority(mmcss, AVRT_PRIORITY_HIGH);
  else SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

  v->st_convert.name = "conversao";
  v->st_xfer.name = "copia-entre-GPUs";
  v->st_encode.name = "encode";
  v->st_latency.name = "captura->bitstream";
  v->st_size.name = "frame";

  v->init_rc = init(v);
  if (v->init_rc != 0) {
    shutdown_all(v);
    SetEvent(v->ready);
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    return 0;
  }
  InterlockedExchange(&v->running, 1);
  SetEvent(v->ready);

  int64_t period = 1000000 / v->cfg.fps;
#define MIN_GAP (period - 1000)  // folga de 1 ms para o jitter do vsync
  int64_t last_encode = 0, capture_us = 0;
  int dirty = 0, have_frame = 0;
  ID3D11Texture2D *bgra = NULL;
  v->stats_t0 = clock_us();
  InterlockedExchange(&v->want_idr, 1);

  if (v->synth) {
    synthetic_loop(v);
    if (!v->stop) LOGE("Pipeline de video parou por erro.");
    InterlockedExchange(&v->running, 0);
    shutdown_all(v);
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    return 0;
  }

  while (!v->stop) {
    LONG kbps = InterlockedExchange(&v->want_kbps, 0);
    LONG fps = InterlockedExchange(&v->want_fps, 0);
    if (kbps > 0 || fps > 0) {
      if (fps > 0) v->cfg.fps = fps;
      encoder_set_rate(v->enc, kbps, fps);
    }
    period = 1000000 / v->cfg.fps;

    int64_t now = clock_us();
    int64_t due = last_encode + MIN_GAP;
    unsigned timeout_ms;
    if (dirty) timeout_ms = due > now ? (unsigned) ((due - now + 999) / 1000) : 0;
    else timeout_ms = (unsigned) (period / 1000);

    ID3D11Texture2D *tex = NULL;
    int64_t present = 0;
    int r = dup_next(v->dup, timeout_ms, &tex, &present);
    now = clock_us();

    if (r == DUP_FRAME) {
      if (dirty) v->dropped++;  // monitor > fps alvo: o anterior nunca foi codificado
      bgra = tex;
      capture_us = present ? present : now;
      dirty = have_frame = 1;
    } else if (r == DUP_LOST) {
      dirty = 0;
      int rr;
      while ((rr = dup_reset(v->dup)) == DUP_LOST && !v->stop) Sleep(100);
      if (rr != 0 && rr != DUP_LOST) break;
      int w, h;
      dup_size(v->dup, &w, &h);
      if ((w != v->cap_w || h != v->cap_h) && open_convert(v) != 0) break;
      have_frame = 0;
      InterlockedExchange(&v->want_idr, 1);
      continue;
    } else if (r == DUP_ERROR) {
      break;
    }

    // O ritmo conta do INICIO de cada encode (o encode em si nao pode atrasar o proximo).
    if (dirty && now >= last_encode + MIN_GAP) {
      last_encode = now;
      if (encode_frame(v, bgra, capture_us) != 0) break;
      dirty = 0;
    } else if (!dirty && have_frame && now - last_encode >= KEEPALIVE_US) {
      last_encode = now;
      if (encode_frame(v, bgra, now) != 0) break;
    }

    if (now - v->stats_t0 >= STATS_INTERVAL_US) report_stats(v, now);
  }

  if (!v->stop) LOGE("Pipeline de video parou por erro.");
  InterlockedExchange(&v->running, 0);
  shutdown_all(v);
  if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
  return 0;
}

int video_start(video_pipeline **out, const video_config *cfg, video_frame_fn fn, void *user) {
  video_pipeline *v = calloc(1, sizeof(*v));
  v->cfg = *cfg;
  v->cfg.width &= ~1;
  v->cfg.height &= ~1;
  v->fn = fn;
  v->user = user;
  v->ready = CreateEventW(NULL, TRUE, FALSE, NULL);
  v->thread = (HANDLE) _beginthreadex(NULL, 0, video_thread, v, 0, NULL);
  WaitForSingleObject(v->ready, INFINITE);
  if (v->init_rc != 0) {
    int rc = v->init_rc;
    WaitForSingleObject(v->thread, INFINITE);
    CloseHandle(v->thread);
    CloseHandle(v->ready);
    free(v);
    return rc;
  }
  *out = v;
  return 0;
}

void video_stop(video_pipeline *v) {
  if (!v) return;
  InterlockedExchange(&v->stop, 1);
  WaitForSingleObject(v->thread, INFINITE);
  CloseHandle(v->thread);
  CloseHandle(v->ready);
  free(v);
}

void video_request_idr(video_pipeline *v) { InterlockedExchange(&v->want_idr, 1); }
void video_set_bitrate(video_pipeline *v, int kbps) { InterlockedExchange(&v->want_kbps, kbps); }
void video_set_fps(video_pipeline *v, int fps) { InterlockedExchange(&v->want_fps, fps); }

int video_probe(int output_index) {
  gpu_device g;
  if (gpu_open(&g, output_index) != 0) return -1;
  dxgi_dup *d = NULL;
  int rc = dup_open(&d, &g);
  dup_close(d);
  gpu_close(&g);
  if (rc == DUP_UNSUPPORTED) return VIDEO_ERR_NEEDS_IGPU;
  return rc == 0 || rc == DUP_LOST ? 0 : -1;
}
int video_running(video_pipeline *v) { return v->running != 0; }
