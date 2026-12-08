// Servidor HTTPS + WSS (mongoose + mbedTLS).
//
// Entrega a pagina da TV (player em /, diagnostico em /probe.html) e no WebSocket:
//   - video ao vivo: {"t":"video","on":1} liga a captura; frames binarios (stream_out.h)
//   - {"t":"idr"}: pede um keyframe (decoder da TV resetou)
//   - ping/pong (RTT e sincronia de relogio)
//   - teste de banda (rajada de N MB)
//   - teste de stream 60 fps (pacotes de tamanho fixo a cada 16,67 ms)
//   - recepcao do estado do controle (log no PC)
#include "net/server.h"
#include "net/stream_out.h"
#include "net/web_assets.h"
#include "video/video_pipeline.h"
#include "core/config.h"
#include "core/fsutil.h"
#include "core/log.h"

#include "mongoose.h"

#include <windows.h>
#include <timeapi.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// "192.168.0.10:53122" (o %M do mongoose so funciona em mg_snprintf)
static const char *addr_str(struct mg_connection *c) {
  static char buf[64];
  mg_snprintf(buf, sizeof(buf), "%M", mg_print_ip_port, &c->rem);
  return buf;
}

static server_status s_status;
const server_status *server_get_status(void) { return &s_status; }

// --------------------------------------------------------------- relogio ---
static uint64_t now_us(void) {
  static LARGE_INTEGER freq;
  LARGE_INTEGER t;
  if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
  QueryPerformanceCounter(&t);
  return (uint64_t) ((double) t.QuadPart * 1e6 / (double) freq.QuadPart);
}

// ------------------------------------------------- estado por conexao WS ---
// Guardado em c->data (MG_DATA_SIZE = 32 bytes).
typedef struct {
  uint32_t bw_left;       // bytes restantes do teste de banda
  uint32_t stream_size;   // >0 = teste de stream 60 fps ativo (bytes/pacote)
  uint16_t stream_seq;
  uint8_t video;          // 1 = recebe o video ao vivo
  uint8_t need_key;       // 1 = so manda a partir do proximo keyframe
  uint32_t pad_buttons[4];  // ultimo estado de botoes por controle (log)
} ws_state;

typedef char ws_state_fits[(sizeof(ws_state) <= MG_DATA_SIZE) ? 1 : -1];

#define WS(c) ((ws_state *) (c)->data)
#define SEND_HIGH_WATER (512 * 1024)
#define CHUNK (64 * 1024)

static const server_config *s_cfg;
static unsigned char s_chunk[CHUNK];
static unsigned char s_stream_buf[512 * 1024];

// ------------------------------------------------------------ video ao vivo ---
#define VIDEO_SEND_MAX (1536 * 1024)  // fila de envio por TV acima disso = TV atrasada
#define VIDEO_KBPS 20000

static video_pipeline *s_video;
static int s_viewers;
static int s_video_fps;
static uint64_t s_video_retry_at;

static void on_video_frame(void *user, const video_frame *f) {
  (void) user;
  stream_out_push(f);  // thread de video: so enfileira
}

static void broadcast_text(struct mg_mgr *mgr, const char *json) {
  for (struct mg_connection *c = mgr->conns; c; c = c->next)
    if (c->is_websocket && !c->is_closing && WS(c)->video) mg_ws_send(c, json, strlen(json), WEBSOCKET_OP_TEXT);
}

static void video_stop_now(void) {
  if (!s_video) return;
  video_stop(s_video);
  s_video = NULL;
  stream_out_clear();
  LOGI("Video parado (nenhuma TV assistindo).");
}

// Liga/desliga a captura conforme ha TVs assistindo; aplica o teto de FPS.
static void video_manage(struct mg_mgr *mgr) {
  uint64_t t = now_us();
  if (s_video && !video_running(s_video)) {
    video_stop_now();
    s_video_retry_at = t + 3000000;
    broadcast_text(mgr, "{\"t\":\"err\",\"m\":\"A captura parou. Tentando de novo...\"}");
  }
  if (s_viewers <= 0) {
    video_stop_now();
    return;
  }
  if (!s_video && t >= s_video_retry_at) {
    video_config vc = {.output_index = 0, .width = 1920, .height = 1080, .fps = config_fps_cap(),
                       .bitrate_kbps = VIDEO_KBPS, .preset = 1};
    LOGI("Ligando o video: %dx%d ate %d fps, %d kbps", vc.width, vc.height, vc.fps, vc.bitrate_kbps);
    stream_out_clear();
    if (video_start(&s_video, &vc, on_video_frame, NULL) != 0) {
      s_video = NULL;
      s_video_retry_at = t + 5000000;
      broadcast_text(mgr, "{\"t\":\"err\",\"m\":\"Nao consegui capturar a tela do PC (veja o remoteplay.log).\"}");
      return;
    }
    s_video_fps = vc.fps;
  }
  if (s_video && config_fps_cap() != s_video_fps) {
    s_video_fps = config_fps_cap();
    video_set_fps(s_video, s_video_fps);
  }
}

// Envia os frames prontos para as TVs assistindo.
static void video_drain(struct mg_mgr *mgr) {
  if (stream_out_take_overflow()) {
    for (struct mg_connection *c = mgr->conns; c; c = c->next)
      if (c->is_websocket) WS(c)->need_key = 1;
    if (s_video) video_request_idr(s_video);
  }
  stream_msg *m;
  while ((m = stream_out_pop()) != NULL) {
    for (struct mg_connection *c = mgr->conns; c; c = c->next) {
      if (!c->is_websocket || c->is_closing || !WS(c)->video) continue;
      ws_state *st = WS(c);
      if (st->need_key && !m->keyframe) continue;
      if (c->send.len > VIDEO_SEND_MAX) {
        // TV/rede atrasada: pula frames e recomeca num keyframe (sem acumular atraso).
        if (!st->need_key) LOGD("TV %s atrasada (%lu bytes na fila): pulando ate o proximo keyframe",
                                addr_str(c), (unsigned long) c->send.len);
        st->need_key = 1;
        if (s_video) video_request_idr(s_video);
        continue;
      }
      st->need_key = 0;
      mg_ws_send(c, m->data, m->len, WEBSOCKET_OP_BINARY);
    }
    free(m);
  }
}

// -------------------------------------------------------------- helpers ---
// mongoose 7.24: o servidor HTTP so processa o proximo pedido da mesma conexao
// (keep-alive) quando c->pfn_data volta a NULL. mg_http_reply() faz isso
// sozinho; respostas montadas com mg_printf/mg_send precisam chamar isto.
static void response_done(struct mg_connection *c) { c->pfn_data = NULL; }

static const web_asset *find_asset(struct mg_str uri) {
  if (uri.len == 1 && uri.buf[0] == '/') uri = mg_str("/index.html");
  for (const web_asset *a = WEB_ASSETS; a->path; a++)
    if (strlen(a->path) == uri.len && memcmp(a->path, uri.buf, uri.len) == 0)
      return a;
  return NULL;
}

static void serve_static(struct mg_connection *c, struct mg_http_message *hm) {
  if (s_cfg->web_dir) {
    struct mg_http_serve_opts o = {.root_dir = s_cfg->web_dir,
                                   .extra_headers = "Cache-Control: no-store\r\n"};
    mg_http_serve_dir(c, hm, &o);
    return;
  }
  const web_asset *a = find_asset(hm->uri);
  if (!a) {
    mg_http_reply(c, 404, "Content-Type: text/plain\r\n", "404 - nao encontrado\n");
    return;
  }
  mg_printf(c,
            "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %lu\r\n"
            "Cache-Control: no-store\r\n\r\n",
            a->mime, (unsigned long) a->size);
  mg_send(c, a->data, a->size);
  response_done(c);
}

static void reply_info(struct mg_connection *c) {
  char ips[1024];
  size_t n = 0;
  ips[0] = 0;
  for (int i = 0; i < s_cfg->ni->count && n < sizeof(ips) - 40; i++)
    n += (size_t) snprintf(ips + n, sizeof(ips) - n, "%s\"%s\"", i ? "," : "",
                           s_cfg->ni->addrs[i].ip);
  mg_http_reply(c, 200, "Content-Type: application/json\r\nCache-Control: no-store\r\n",
                "{\"app\":\"remoteplay\",\"version\":\"%s\",\"phase\":0,"
                "\"host\":\"%s\",\"ips\":[%s],\"fps_cap\":%d,\"server_us\":%llu}\n",
                RP_VERSION, s_cfg->ni->hostname, ips, config_fps_cap(),
                (unsigned long long) now_us());
}

static void save_report(struct mg_connection *c, struct mg_http_message *hm) {
  SYSTEMTIME t;
  GetLocalTime(&t);
  char name[64], path[1024];
  snprintf(name, sizeof(name), "probe-%04d%02d%02d-%02d%02d%02d.json", t.wYear,
           t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
  fs_join(path, sizeof(path), fs_app_dir(), name);
  fs_write_all(path, hm->body.buf, hm->body.len);

  char *summary = mg_json_get_str(hm->body, "$.summary");
  LOGI("===== Relatorio da TV recebido (%s) =====", path);
  if (summary) {
    // imprime linha a linha para ficar legivel no console
    char *p = summary;
    while (p && *p) {
      char *e = strchr(p, '\n');
      if (e) *e = 0;
      if (*p) LOGI("  %s", p);
      p = e ? e + 1 : NULL;
    }
    free(summary);
  }
  LOGI("==========================================");
  mg_http_reply(c, 200, "Content-Type: application/json\r\n", "{\"ok\":true,\"file\":\"%s\"}\n", name);
}

// ------------------------------------------------------------ websocket ---
static void ws_pump_bandwidth(struct mg_connection *c) {
  ws_state *st = WS(c);
  while (st->bw_left > 0 && c->send.len < SEND_HIGH_WATER) {
    uint32_t n = st->bw_left < CHUNK ? st->bw_left : CHUNK;
    mg_ws_send(c, s_chunk, n, WEBSOCKET_OP_BINARY);
    st->bw_left -= n;
    if (st->bw_left == 0)
      mg_ws_printf(c, WEBSOCKET_OP_TEXT, "{\"t\":\"bw_done\",\"s\":%llu}",
                   (unsigned long long) now_us());
  }
}

static void ws_on_pad(struct mg_connection *c, struct mg_str msg) {
  static const char *names[17] = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT",
                                  "Back", "Start", "L3", "R3", "Cima", "Baixo",
                                  "Esq", "Dir", "Guide"};
  long idx = mg_json_get_long(msg, "$.i", 0);
  long b = mg_json_get_long(msg, "$.b", 0);
  if (idx < 0 || idx > 3) return;
  uint32_t prev = WS(c)->pad_buttons[idx];
  uint32_t now = (uint32_t) b & 0x1ffffu;
  uint32_t pressed = now & ~prev;
  WS(c)->pad_buttons[idx] = now;
  for (int i = 0; i < 17; i++)
    if (pressed & (1u << i)) LOGI("Controle %ld: botao %s", idx, names[i]);
}

static void ws_on_text(struct mg_connection *c, struct mg_str msg) {
  char *type = mg_json_get_str(msg, "$.t");
  if (!type) return;

  if (strcmp(type, "ping") == 0) {
    double cts = 0;
    mg_json_get_num(msg, "$.c", &cts);
    mg_ws_printf(c, WEBSOCKET_OP_TEXT, "{\"t\":\"pong\",\"c\":%.3f,\"s\":%llu}", cts,
                 (unsigned long long) now_us());
  } else if (strcmp(type, "bw") == 0) {
    long mb = mg_json_get_long(msg, "$.mb", 10);
    if (mb < 1) mb = 1;
    if (mb > 200) mb = 200;
    WS(c)->bw_left = (uint32_t) mb * 1024u * 1024u;
    LOGI("Teste de banda: enviando %ld MB para %s", mb, addr_str(c));
    ws_pump_bandwidth(c);
  } else if (strcmp(type, "stream") == 0) {
    long size = mg_json_get_long(msg, "$.size", 0);
    if (size < 0) size = 0;
    if (size > (long) sizeof(s_stream_buf)) size = sizeof(s_stream_buf);
    if (size > 0 && size < 16) size = 16;
    WS(c)->stream_size = (uint32_t) size;
    WS(c)->stream_seq = 0;
    if (size)
      LOGI("Teste de stream %d fps: %ld bytes/frame (~%.1f Mbps)", config_fps_cap(), size,
           size * 8.0 * config_fps_cap() / 1e6);
    else
      LOGI("Teste de stream parado");
  } else if (strcmp(type, "video") == 0) {
    int on = (int) mg_json_get_long(msg, "$.on", 1) != 0;
    if (on && !WS(c)->video) {
      WS(c)->video = 1;
      WS(c)->need_key = 1;
      s_viewers++;
      LOGI("TV %s comecou a assistir", addr_str(c));
      if (s_video) video_request_idr(s_video);
    } else if (!on && WS(c)->video) {
      WS(c)->video = 0;
      s_viewers--;
    }
  } else if (strcmp(type, "idr") == 0) {
    WS(c)->need_key = 1;
    if (s_video) video_request_idr(s_video);
  } else if (strcmp(type, "pad") == 0) {
    ws_on_pad(c, msg);
  } else if (strcmp(type, "log") == 0) {
    char *m = mg_json_get_str(msg, "$.m");
    if (m) LOGI("[TV] %s", m);
    free(m);
  }
  free(type);
}

// Envia um "frame" do teste de stream para todas as conexoes inscritas.
static void stream_tick(struct mg_mgr *mgr) {
  uint64_t t = now_us();
  for (struct mg_connection *c = mgr->conns; c; c = c->next) {
    if (!c->is_websocket || c->is_closing) continue;
    ws_state *st = WS(c);
    if (!st->stream_size) continue;
    uint32_t seq = st->stream_seq++;  // incrementa mesmo se pular: a TV ve o buraco
    if (c->send.len > 2 * st->stream_size + 4096) continue;  // TV atrasada: pula
    memcpy(s_stream_buf, &seq, 4);
    memcpy(s_stream_buf + 4, &t, 8);
    mg_ws_send(c, s_stream_buf, st->stream_size, WEBSOCKET_OP_BINARY);
  }
}

// ------------------------------------------------------------- handlers ---
static void https_fn(struct mg_connection *c, int ev, void *ev_data) {
  if (ev == MG_EV_ACCEPT) {
    int one = 1;
    setsockopt((SOCKET) (size_t) c->fd, IPPROTO_TCP, TCP_NODELAY, (const char *) &one, sizeof(one));
    struct mg_tls_opts opts = {.cert = mg_str(s_cfg->tls->cert_pem),
                               .key = mg_str(s_cfg->tls->key_pem)};
    mg_tls_init(c, &opts);
  } else if (ev == MG_EV_HTTP_MSG) {
    struct mg_http_message *hm = (struct mg_http_message *) ev_data;
    if (mg_match(hm->uri, mg_str("/ws"), NULL)) {
      memset(c->data, 0, sizeof(c->data));
      mg_ws_upgrade(c, hm, NULL);
    } else if (mg_match(hm->uri, mg_str("/api/info"), NULL)) {
      reply_info(c);
    } else if (mg_match(hm->uri, mg_str("/api/report"), NULL) &&
               mg_strcmp(hm->method, mg_str("POST")) == 0) {
      save_report(c, hm);
    } else {
      serve_static(c, hm);
    }
  } else if (ev == MG_EV_WS_OPEN) {
    LOGI("TV conectada (WebSocket) de %s", addr_str(c));
    mg_snprintf(s_status.tv_addr, sizeof(s_status.tv_addr), "%M", mg_print_ip, &c->rem);
    InterlockedIncrement(&s_status.tv_clients);
  } else if (ev == MG_EV_WS_MSG) {
    struct mg_ws_message *wm = (struct mg_ws_message *) ev_data;
    if ((wm->flags & 0x0f) == WEBSOCKET_OP_TEXT) ws_on_text(c, wm->data);
  } else if (ev == MG_EV_WRITE || ev == MG_EV_POLL) {
    if (c->is_websocket && WS(c)->bw_left) ws_pump_bandwidth(c);
  } else if (ev == MG_EV_CLOSE) {
    if (c->is_websocket) {
      LOGI("TV desconectada (%s)", addr_str(c));
      InterlockedDecrement(&s_status.tv_clients);
      if (WS(c)->video) s_viewers--;
    }
  } else if (ev == MG_EV_ERROR) {
    // Erro de handshake TLS e normal antes de a TV aceitar o certificado.
    LOGD("Conexao %s: %s", addr_str(c), (char *) ev_data);
  }
}

// HTTP simples (porta 8080): so redireciona para o HTTPS no mesmo host.
static void http_redirect_fn(struct mg_connection *c, int ev, void *ev_data) {
  if (ev != MG_EV_HTTP_MSG) return;
  struct mg_http_message *hm = (struct mg_http_message *) ev_data;
  char host[128] = "";
  struct mg_str *h = mg_http_get_header(hm, "Host");
  if (h && h->len < sizeof(host)) {
    memcpy(host, h->buf, h->len);
    host[h->len] = 0;
    char *colon = strchr(host, ':');
    if (colon) *colon = 0;
  }
  if (!host[0]) {
    const char *ip = netinfo_primary_ip(s_cfg->ni);
    snprintf(host, sizeof(host), "%s", ip ? ip : "localhost");
  }
  mg_printf(c,
            "HTTP/1.1 302 Found\r\nLocation: https://%s:%d%.*s\r\n"
            "Content-Length: 0\r\nCache-Control: no-store\r\n\r\n",
            host, s_cfg->https_port, (int) hm->uri.len, hm->uri.buf);
  response_done(c);
}

// ------------------------------------------------------------------ run ---
static void mg_log_to_ours(char ch, void *param) {
  static char line[512];
  static size_t n;
  (void) param;
  if (ch == '\n' || n == sizeof(line) - 1) {
    line[n] = 0;
    if (n) LOGD("[mongoose] %s", line);
    n = 0;
  } else if (ch != '\r') {
    line[n++] = ch;
  }
}

int server_run(const server_config *cfg, volatile long *stop) {
  s_cfg = cfg;
  for (int i = 0; i < CHUNK; i++) s_chunk[i] = (unsigned char) (i * 31);
  for (size_t i = 0; i < sizeof(s_stream_buf); i++) s_stream_buf[i] = (unsigned char) (i * 7);

  mg_log_set(MG_LL_ERROR);
  mg_log_set_fn(mg_log_to_ours, NULL);

  struct mg_mgr mgr;
  mg_mgr_init(&mgr);

  char url[64];
  snprintf(url, sizeof(url), "https://0.0.0.0:%d", cfg->https_port);
  if (!mg_http_listen(&mgr, url, https_fn, NULL)) {
    LOGE("Nao consegui abrir a porta %d (ja esta em uso?)", cfg->https_port);
    InterlockedExchange(&s_status.state, SERVER_PORT_BUSY);
    mg_mgr_free(&mgr);
    return -1;
  }
  if (cfg->http_port > 0) {
    snprintf(url, sizeof(url), "http://0.0.0.0:%d", cfg->http_port);
    if (!mg_http_listen(&mgr, url, http_redirect_fn, NULL))
      LOGW("Porta HTTP %d indisponivel (so o HTTPS vai funcionar)", cfg->http_port);
  }

  InterlockedExchange(&s_status.state, SERVER_LISTENING);
  timeBeginPeriod(1);
  uint64_t frame_us = 1000000 / (uint64_t) config_fps_cap();
  uint64_t next_frame = now_us() + frame_us;
  while (!*stop) {
    mg_mgr_poll(&mgr, 1);
    video_manage(&mgr);
    video_drain(&mgr);
    uint64_t t = now_us();
    if (t >= next_frame) {
      frame_us = 1000000 / (uint64_t) config_fps_cap();  // respeita o teto do painel
      stream_tick(&mgr);
      next_frame += frame_us;
      if (t > next_frame + 5 * frame_us) next_frame = t + frame_us;  // ressincroniza
    }
  }
  timeEndPeriod(1);

  video_stop_now();
  mg_mgr_free(&mgr);
  return 0;
}
