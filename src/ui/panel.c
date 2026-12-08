// Painel do remoteplay (Direct2D + DirectWrite, tudo desenhado aqui).
//
//  +--------------------------------------------------------------------+
//  | [>] remoteplay                                     (o) Aguardando   |
//  |     Jogue os jogos do PC na sua TV                                  |
//  | +-------------------------------+  +------------------------------+ |
//  | | ENDERECO PARA ABRIR NA TV     |  | Como conectar na TV          | |
//  | | https://192.168.0.10:8443     |  | (1) ...                      | |
//  | | [Copiar endereco]             |  | (2) ...                      | |
//  | +-------------------------------+  | ...                          | |
//  | | Teto de FPS                   |  |                              | |
//  | | [30][45][60][90][120]         |  |                              | |
//  | +-------------------------------+  +------------------------------+ |
//  | PC: ... Certificado: ...              Fechar encerra o remoteplay   |
//  +--------------------------------------------------------------------+
#define COBJMACROS
#include "ui/panel.h"

#include "core/config.h"
#include "core/log.h"
#include "net/server.h"

#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <math.h>
#include <wincodec.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

// O MinGW nao exporta este IID em nenhuma lib.
static const GUID rp_IID_IDWriteFactory = {0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};

// ------------------------------------------------------------- aparencia ---
#define C_BG 0x0E1117
#define C_CARD 0x161B23
#define C_CARD_HI 0x1B212B
#define C_BORDER 0x262D39
#define C_TEXT 0xE9EDF3
#define C_MUTED 0x8A95A6
#define C_DIM 0x5E6878
#define C_ACCENT 0x5B8CFF
#define C_ACCENT_HI 0x7BA3FF
#define C_GREEN 0x3DD68C
#define C_AMBER 0xF2B84B
#define C_RED 0xFF6B6B
#define C_SEG_BG 0x0F131A

// Layout em DIPs (1/96 pol.), escalado pelo DPI do monitor.
#define WIN_W 960.0f
#define WIN_H 620.0f
#define MARGIN 28.0f
#define LEFT_W 500.0f
#define GAP 20.0f
#define CARD_TOP 104.0f
#define ADDR_H 196.0f
#define FPS_TOP (CARD_TOP + ADDR_H + GAP)
#define FPS_H 220.0f
#define CARDS_BOTTOM (FPS_TOP + FPS_H)

static const int FPS_OPTS[] = {30, 45, 60, 90, 120};
#define N_FPS ((int) (sizeof(FPS_OPTS) / sizeof(FPS_OPTS[0])))

enum { HIT_NONE = 0, HIT_COPY = 1, HIT_FPS = 10 };

#define TIMER_STATUS 1
#define TIMER_COPIED 2
#define WND_CLASS L"remoteplay_panel"

typedef struct {
  float l, t, r, b;
} rectf;

static struct {
  const panel_info *info;
  HWND hwnd;
  float dpi;
  ID2D1Factory *d2d;
  IDWriteFactory *dw;
  ID2D1RenderTarget *rt;        // alvo atual do desenho
  ID2D1HwndRenderTarget *hrt;   // alvo da janela
  ID2D1SolidColorBrush *br;
  IDWriteTextFormat *f_title, *f_sub, *f_label, *f_url, *f_body, *f_h, *f_step_t, *f_step_d,
      *f_btn, *f_seg, *f_num, *f_pill, *f_small, *f_small_r, *f_logo;
  int hover, pressed;
  int copied;  // mostra "Copiado!" no botao
  long last_state, last_clients;
  wchar_t url[96], url_http[96];
  rectf r_copy, r_fps[N_FPS];
} P;

// ------------------------------------------------------------- helpers D2D ---
static D2D1_COLOR_F rgb(UINT32 c, float a) {
  D2D1_COLOR_F f = {((c >> 16) & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f, a};
  return f;
}

static void set_color(UINT32 c, float a) {
  D2D1_COLOR_F f = rgb(c, a);
  ID2D1SolidColorBrush_SetColor(P.br, &f);
}

static void fill_rr(float x, float y, float w, float h, float r, UINT32 c, float a) {
  D2D1_ROUNDED_RECT rr = {{x, y, x + w, y + h}, r, r};
  set_color(c, a);
  ID2D1RenderTarget_FillRoundedRectangle(P.rt, &rr, (ID2D1Brush *) P.br);
}

static void stroke_rr(float x, float y, float w, float h, float r, UINT32 c, float a, float width) {
  D2D1_ROUNDED_RECT rr = {{x + 0.5f, y + 0.5f, x + w - 0.5f, y + h - 0.5f}, r, r};
  set_color(c, a);
  ID2D1RenderTarget_DrawRoundedRectangle(P.rt, &rr, (ID2D1Brush *) P.br, width, NULL);
}

static void fill_circle(float cx, float cy, float r, UINT32 c, float a) {
  D2D1_ELLIPSE e = {{cx, cy}, r, r};
  set_color(c, a);
  ID2D1RenderTarget_FillEllipse(P.rt, &e, (ID2D1Brush *) P.br);
}

static void text(const wchar_t *s, IDWriteTextFormat *f, float x, float y, float w, float h, UINT32 c,
                 float a) {
  D2D1_RECT_F r = {x, y, x + w, y + h};
  set_color(c, a);
  ID2D1RenderTarget_DrawText(P.rt, s, (UINT32) wcslen(s), f, &r, (ID2D1Brush *) P.br,
                                 D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
}

static IDWriteTextFormat *mkfmt(const wchar_t *family, DWRITE_FONT_WEIGHT weight, float size,
                                int hcenter, int vcenter, int wrap) {
  IDWriteTextFormat *f = NULL;
  IDWriteFactory_CreateTextFormat(P.dw, family, NULL, weight, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, size, L"pt-BR", &f);
  if (!f) return NULL;
  IDWriteTextFormat_SetTextAlignment(f, hcenter == 1   ? DWRITE_TEXT_ALIGNMENT_CENTER
                                        : hcenter == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                       : DWRITE_TEXT_ALIGNMENT_LEADING);
  IDWriteTextFormat_SetParagraphAlignment(f, vcenter ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER
                                                     : DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
  IDWriteTextFormat_SetWordWrapping(f, wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
  return f;
}

static void create_fonts(void) {
  const wchar_t *disp = L"Segoe UI Variable Display", *txt = L"Segoe UI Variable Text";
  P.f_title = mkfmt(disp, DWRITE_FONT_WEIGHT_SEMI_BOLD, 24, 0, 0, 0);
  P.f_sub = mkfmt(txt, DWRITE_FONT_WEIGHT_NORMAL, 13.5f, 0, 0, 0);
  P.f_label = mkfmt(txt, DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f, 0, 0, 0);
  P.f_url = mkfmt(disp, DWRITE_FONT_WEIGHT_SEMI_BOLD, 30, 0, 1, 0);
  P.f_body = mkfmt(txt, DWRITE_FONT_WEIGHT_NORMAL, 13.5f, 0, 0, 1);
  P.f_h = mkfmt(disp, DWRITE_FONT_WEIGHT_SEMI_BOLD, 17, 0, 0, 0);
  P.f_step_t = mkfmt(txt, DWRITE_FONT_WEIGHT_SEMI_BOLD, 14, 0, 0, 0);
  P.f_step_d = mkfmt(txt, DWRITE_FONT_WEIGHT_NORMAL, 12.5f, 0, 0, 1);
  P.f_btn = mkfmt(txt, DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.5f, 1, 1, 0);
  P.f_seg = mkfmt(disp, DWRITE_FONT_WEIGHT_SEMI_BOLD, 18, 1, 1, 0);
  P.f_num = mkfmt(txt, DWRITE_FONT_WEIGHT_BOLD, 12.5f, 1, 1, 0);
  P.f_pill = mkfmt(txt, DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.5f, 0, 1, 0);
  P.f_small = mkfmt(txt, DWRITE_FONT_WEIGHT_NORMAL, 11.5f, 0, 1, 0);
  P.f_small_r = mkfmt(txt, DWRITE_FONT_WEIGHT_NORMAL, 11.5f, 2, 1, 0);
  P.f_logo = mkfmt(L"Segoe UI Symbol", DWRITE_FONT_WEIGHT_NORMAL, 17, 1, 1, 0);
}

static void release_target(void) {
  if (P.br) ID2D1SolidColorBrush_Release(P.br);
  if (P.rt) ID2D1RenderTarget_Release(P.rt);
  P.br = NULL;
  P.rt = NULL;
  P.hrt = NULL;
}

static int ensure_target(void) {
  if (P.rt) return 0;
  RECT rc;
  GetClientRect(P.hwnd, &rc);
  D2D1_RENDER_TARGET_PROPERTIES rp = {0};
  rp.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
  rp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
  rp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
  rp.dpiX = rp.dpiY = P.dpi;
  D2D1_HWND_RENDER_TARGET_PROPERTIES hp = {0};
  hp.hwnd = P.hwnd;
  hp.pixelSize.width = (UINT32) (rc.right - rc.left);
  hp.pixelSize.height = (UINT32) (rc.bottom - rc.top);
  hp.presentOptions = D2D1_PRESENT_OPTIONS_NONE;
  if (FAILED(ID2D1Factory_CreateHwndRenderTarget(P.d2d, &rp, &hp, &P.hrt))) return -1;
  P.rt = (ID2D1RenderTarget *) P.hrt;
  D2D1_COLOR_F white = rgb(0xFFFFFF, 1);
  ID2D1RenderTarget_CreateSolidColorBrush(P.rt, &white, NULL, &P.br);
  return P.br ? 0 : -1;
}

// ---------------------------------------------------------------- desenho ---
static void draw_header(void) {
  // Logo: quadrado arredondado com o simbolo de "play".
  fill_rr(MARGIN, 26, 44, 44, 12, C_ACCENT, 1);
  fill_rr(MARGIN, 26, 44, 22, 12, 0xFFFFFF, 0.08f);
  text(L"\x25B6", P.f_logo, MARGIN + 2, 26, 44, 44, 0xFFFFFF, 1);
  text(L"remoteplay", P.f_title, MARGIN + 58, 22, 300, 34, C_TEXT, 1);
  text(L"Jogue os jogos do PC na sua TV, pelo navegador", P.f_sub, MARGIN + 59, 54, 420, 22, C_MUTED, 1);

  // Pilula de status (direita).
  const server_status *st = server_get_status();
  wchar_t s[128];
  UINT32 c;
  if (st->state == SERVER_PORT_BUSY) {
    swprintf(s, 128, L"Porta %d ocupada", P.info->https_port);
    c = C_RED;
  } else if (st->state != SERVER_LISTENING) {
    wcscpy(s, L"Iniciando\x2026");
    c = C_AMBER;
  } else if (st->tv_clients > 0) {
    swprintf(s, 128, L"TV conectada \x00B7 %hs", st->tv_addr);
    c = C_GREEN;
  } else {
    wcscpy(s, L"Pronto \x00B7 aguardando a TV");
    c = C_ACCENT_HI;
  }
  float pw = 250, px = WIN_W - MARGIN - pw, py = 34;
  fill_rr(px, py, pw, 30, 15, c, 0.12f);
  stroke_rr(px, py, pw, 30, 15, c, 0.35f, 1);
  fill_circle(px + 18, py + 15, 4.5f, c, 1);
  fill_circle(px + 18, py + 15, 8, c, 0.18f);
  text(s, P.f_pill, px + 32, py, pw - 40, 30, C_TEXT, 1);
}

static void card(float x, float y, float w, float h) {
  fill_rr(x, y, w, h, 16, C_CARD, 1);
  stroke_rr(x, y, w, h, 16, C_BORDER, 1, 1);
}

static void draw_address(void) {
  float x = MARGIN, y = CARD_TOP, w = LEFT_W;
  card(x, y, w, ADDR_H);
  text(L"ENDERE\x00C7O PARA ABRIR NA TV", P.f_label, x + 24, y + 22, w - 48, 18, C_ACCENT_HI, 1);
  text(P.url, P.f_url, x + 22, y + 44, w - 44, 48, C_TEXT, 1);

  wchar_t alt[200];
  if (P.info->http_port > 0)
    swprintf(alt, 200, L"Se a TV reclamar, digite %ls \x2014 ela redireciona sozinha.", P.url_http);
  else
    wcscpy(alt, L"Digite exatamente assim, com https:// no come\x00E7o.");
  text(alt, P.f_body, x + 24, y + 96, w - 48, 40, C_MUTED, 1);

  // Botao copiar.
  rectf b = {x + 24, y + 140, x + 24 + 176, y + 140 + 38};
  P.r_copy = b;
  int hov = P.hover == HIT_COPY;
  fill_rr(b.l, b.t, b.r - b.l, b.b - b.t, 10, P.copied ? C_GREEN : (hov ? C_ACCENT_HI : C_ACCENT), 1);
  text(P.copied ? L"\x2713  Copiado!" : L"Copiar endere\x00E7o", P.f_btn, b.l, b.t, b.r - b.l, b.b - b.t,
       P.copied ? 0x0B1A12 : 0xFFFFFF, 1);
  text(L"Para colar no celular ou mandar por mensagem.", P.f_small, b.r + 14, b.t, w - (b.r - x) - 30,
       b.b - b.t, C_DIM, 1);
}

static void draw_fps(void) {
  float x = MARGIN, y = FPS_TOP, w = LEFT_W;
  card(x, y, w, FPS_H);
  text(L"Teto de FPS", P.f_h, x + 24, y + 20, 300, 26, C_TEXT, 1);
  text(L"Salvo automaticamente", P.f_small_r, x + w - 224, y + 22, 200, 20, C_DIM, 1);
  text(L"O stream nunca passa deste limite. Menos FPS = menos trabalho para a placa de v\x00ED" L"deo "
       L"e para a rede, sobrando mais para o jogo.",
       P.f_body, x + 24, y + 50, w - 48, 44, C_MUTED, 1);

  int cap = config_fps_cap();
  float sx = x + 24, sy = y + 104, sw = w - 48, sh = 50;
  fill_rr(sx, sy, sw, sh, 12, C_SEG_BG, 1);
  stroke_rr(sx, sy, sw, sh, 12, C_BORDER, 1, 1);
  float segw = (sw - 8) / N_FPS;
  int sel_idx = -1;
  for (int i = 0; i < N_FPS; i++) {
    rectf r = {sx + 4 + i * segw, sy + 4, sx + 4 + (i + 1) * segw, sy + sh - 4};
    P.r_fps[i] = r;
    int sel = FPS_OPTS[i] == cap;
    if (sel) sel_idx = i;
    if (sel) fill_rr(r.l, r.t, r.r - r.l, r.b - r.t, 9, C_ACCENT, 1);
    else if (P.hover == HIT_FPS + i) fill_rr(r.l, r.t, r.r - r.l, r.b - r.t, 9, C_CARD_HI, 1);
    wchar_t n[8];
    swprintf(n, 8, L"%d", FPS_OPTS[i]);
    text(n, P.f_seg, r.l, r.t, r.r - r.l, r.b - r.t, sel ? 0xFFFFFF : C_TEXT, sel ? 1.0f : 0.85f);
  }

  static const wchar_t *hints[] = {
      L"Economia m\x00E1xima: bom para jogos calmos ou Wi-Fi fraco.",
      L"Equil\x00ED" L"brio entre suavidade e economia.",
      L"Recomendado: a taxa da maioria das TVs (60 Hz).",
      L"Para TVs de 120 Hz, com placa de v\x00ED" L"deo sobrando.",
      L"M\x00E1ximo: s\x00F3 vale a pena em TVs de 120 Hz.",
  };
  wchar_t hint[160];
  if (sel_idx >= 0) swprintf(hint, 160, L"%d FPS \x2014 %ls", cap, hints[sel_idx]);
  else swprintf(hint, 160, L"%d FPS (valor do config.ini)", cap);
  fill_circle(x + 28, y + 178, 3, sel_idx == 2 ? C_GREEN : C_ACCENT_HI, 1);
  text(hint, P.f_body, x + 40, y + 168, w - 64, 22, C_TEXT, 0.9f);
}

static void draw_steps(void) {
  float x = MARGIN + LEFT_W + GAP, y = CARD_TOP, w = WIN_W - MARGIN - x, h = CARDS_BOTTOM - CARD_TOP;
  card(x, y, w, h);
  text(L"Como conectar na TV", P.f_h, x + 24, y + 20, w - 48, 26, C_TEXT, 1);
  text(L"Samsung Smart TV", P.f_small_r, x + w - 184, y + 22, 160, 20, C_DIM, 1);

  wchar_t s3[200];
  swprintf(s3, 200, L"Na barra de endere\x00E7o, digite %ls com o controle remoto.", P.url);
  const wchar_t *titles[] = {
      L"Conecte o controle na TV",
      L"Abra o navegador da TV",
      L"Digite o endere\x00E7o",
      L"Aceite o aviso (s\x00F3 na 1\x00AA vez)",
      L"Aperte Iniciar e jogue",
  };
  const wchar_t *descs[] = {
      L"Configura\x00E7\x00F5" L"es \x203A Conex\x00E3o \x203A Gerenciador de dispositivos externos \x203A "
      L"Bluetooth.",
      L"No menu da TV, abra o app \x201CInternet\x201D.",
      s3,
      L"Toque em Avan\x00E7" L"ado \x203A Continuar. \x00C9 normal: o certificado foi criado por este PC.",
      L"Aperte OK no controle remoto: a tela do PC aparece na TV, em tela cheia.",
  };
  float sy = y + 64, step_h = 74;
  for (int i = 0; i < 5; i++) {
    float cy = sy + i * step_h;
    if (i < 4) {  // linha ligando os numeros
      D2D1_POINT_2F a = {x + 38, cy + 30}, b = {x + 38, cy + step_h + 2};
      set_color(C_BORDER, 1);
      ID2D1RenderTarget_DrawLine(P.rt, a, b, (ID2D1Brush *) P.br, 2, NULL);
    }
    int last = i == 4;
    fill_circle(x + 38, cy + 14, 14, last ? C_GREEN : C_ACCENT, last ? 0.2f : 0.18f);
    wchar_t n[4];
    swprintf(n, 4, L"%d", i + 1);
    text(last ? L"\x2713" : n, P.f_num, x + 24, cy, 28, 28, last ? C_GREEN : C_ACCENT_HI, 1);
    text(titles[i], P.f_step_t, x + 64, cy + 4, w - 84, 22, C_TEXT, 1);
    text(descs[i], P.f_step_d, x + 64, cy + 26, w - 84, 44, C_MUTED, 1);
  }
}

static void draw_footer(void) {
  const net_info *ni = P.info->ni;
  wchar_t s[400];
  int n = swprintf(s, 400, L"PC: %hs", ni->hostname);
  const char *primary = netinfo_primary_ip(ni);
  int others = 0;
  for (int i = 0; i < ni->count && n < 300; i++) {
    if (primary && strcmp(ni->addrs[i].ip, primary) == 0) continue;
    n += swprintf(s + n, 400 - n, others++ ? L", %hs" : L"   \x00B7   Outros IPs: %hs", ni->addrs[i].ip);
  }
  if (P.info->fingerprint && n < 340)
    swprintf(s + n, 400 - n, L"   \x00B7   Certificado %.17hs\x2026", P.info->fingerprint);
  float y = CARDS_BOTTOM + 16;
  text(s, P.f_small, MARGIN + 4, y, 640, 28, C_DIM, 1);
  text(L"Fechar esta janela encerra o remoteplay", P.f_small_r, WIN_W - MARGIN - 300, y, 296, 28, C_DIM, 1);
}

static void render(void) {
  if (ensure_target() != 0) return;
  ID2D1RenderTarget_BeginDraw(P.rt);
  D2D1_COLOR_F bg = rgb(C_BG, 1);
  ID2D1RenderTarget_Clear(P.rt, &bg);
  draw_header();
  draw_address();
  draw_fps();
  draw_steps();
  draw_footer();
  HRESULT hr = ID2D1RenderTarget_EndDraw(P.rt, NULL, NULL);
  if (hr == (HRESULT) D2DERR_RECREATE_TARGET) release_target();
}

// --------------------------------------------------------------- interacao ---
static int in_rect(const rectf *r, float x, float y) { return x >= r->l && x < r->r && y >= r->t && y < r->b; }

static int hit_test(LPARAM lp) {
  float x = GET_X_LPARAM(lp) * 96.0f / P.dpi, y = GET_Y_LPARAM(lp) * 96.0f / P.dpi;
  if (in_rect(&P.r_copy, x, y)) return HIT_COPY;
  for (int i = 0; i < N_FPS; i++)
    if (in_rect(&P.r_fps[i], x, y)) return HIT_FPS + i;
  return HIT_NONE;
}

static void copy_url(void) {
  if (!OpenClipboard(P.hwnd)) return;
  EmptyClipboard();
  size_t bytes = (wcslen(P.url) + 1) * sizeof(wchar_t);
  HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (h) {
    memcpy(GlobalLock(h), P.url, bytes);
    GlobalUnlock(h);
    if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
  }
  CloseClipboard();
  P.copied = 1;
  SetTimer(P.hwnd, TIMER_COPIED, 1800, NULL);
}

static void on_click(int hit) {
  if (hit == HIT_COPY) {
    copy_url();
  } else if (hit >= HIT_FPS && hit < HIT_FPS + N_FPS) {
    config_set_fps_cap(FPS_OPTS[hit - HIT_FPS]);
  }
  InvalidateRect(P.hwnd, NULL, FALSE);
}

static void client_size_for_dpi(float dpi, int *w, int *h) {
  RECT r = {0, 0, (LONG) (WIN_W * dpi / 96.0f + 0.5f), (LONG) (WIN_H * dpi / 96.0f + 0.5f)};
  AdjustWindowRectExForDpi(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0,
                           (UINT) dpi);
  *w = r.right - r.left;
  *h = r.bottom - r.top;
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_PAINT: {
      PAINTSTRUCT ps;
      BeginPaint(hwnd, &ps);
      render();
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_SIZE:
      if (P.hrt) {
        D2D1_SIZE_U sz = {LOWORD(lp), HIWORD(lp)};
        ID2D1HwndRenderTarget_Resize(P.hrt, &sz);
      }
      return 0;
    case WM_DPICHANGED: {
      P.dpi = (float) HIWORD(wp);
      if (P.hrt) ID2D1HwndRenderTarget_SetDpi(P.hrt, P.dpi, P.dpi);
      RECT *r = (RECT *) lp;
      SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
      return 0;
    }
    case WM_MOUSEMOVE: {
      int h = hit_test(lp);
      if (h != P.hover) {
        P.hover = h;
        InvalidateRect(hwnd, NULL, FALSE);
      }
      TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
      TrackMouseEvent(&tme);
      return 0;
    }
    case WM_MOUSELEAVE:
      if (P.hover) {
        P.hover = HIT_NONE;
        InvalidateRect(hwnd, NULL, FALSE);
      }
      return 0;
    case WM_SETCURSOR:
      if (LOWORD(lp) == HTCLIENT) {
        SetCursor(LoadCursorW(NULL, P.hover ? IDC_HAND : IDC_ARROW));
        return TRUE;
      }
      break;
    case WM_LBUTTONDOWN:
      P.pressed = hit_test(lp);
      SetCapture(hwnd);
      return 0;
    case WM_LBUTTONUP: {
      ReleaseCapture();
      int h = hit_test(lp);
      if (h != HIT_NONE && h == P.pressed) on_click(h);
      P.pressed = HIT_NONE;
      return 0;
    }
    case WM_TIMER:
      if (wp == TIMER_COPIED) {
        KillTimer(hwnd, TIMER_COPIED);
        P.copied = 0;
        InvalidateRect(hwnd, NULL, FALSE);
      } else if (wp == TIMER_STATUS) {
        if (P.info->stop && *P.info->stop) {
          DestroyWindow(hwnd);
          return 0;
        }
        const server_status *st = server_get_status();
        if (st->state != P.last_state || st->tv_clients != P.last_clients) {
          P.last_state = st->state;
          P.last_clients = st->tv_clients;
          InvalidateRect(hwnd, NULL, FALSE);
        }
      }
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

// Icone desenhado em tempo de execucao: quadrado azul arredondado com "play" branco.
static HICON make_icon(int size) {
  BITMAPV5HEADER bh = {0};
  bh.bV5Size = sizeof(bh);
  bh.bV5Width = size;
  bh.bV5Height = -size;
  bh.bV5Planes = 1;
  bh.bV5BitCount = 32;
  bh.bV5Compression = BI_BITFIELDS;
  bh.bV5RedMask = 0x00FF0000;
  bh.bV5GreenMask = 0x0000FF00;
  bh.bV5BlueMask = 0x000000FF;
  bh.bV5AlphaMask = 0xFF000000;
  void *bits = NULL;
  HDC dc = GetDC(NULL);
  HBITMAP color = CreateDIBSection(dc, (BITMAPINFO *) &bh, DIB_RGB_COLORS, &bits, NULL, 0);
  ReleaseDC(NULL, dc);
  if (!color) return NULL;
  UINT32 *px = bits;
  const float rad = size * 0.24f, S = (float) size;
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++) {
      int in_box = 0, in_tri = 0;
      for (int sy = 0; sy < 4; sy++)
        for (int sx = 0; sx < 4; sx++) {
          float fx = x + (sx + 0.5f) / 4, fy = y + (sy + 0.5f) / 4;
          float cx = fx < rad ? rad : (fx > S - rad ? S - rad : fx);
          float cy = fy < rad ? rad : (fy > S - rad ? S - rad : fy);
          if ((fx - cx) * (fx - cx) + (fy - cy) * (fy - cy) <= rad * rad) in_box++;
          // triangulo "play": x de 0.38 a 0.72, centrado
          float u = fx / S, v = fy / S;
          if (u >= 0.38f && u <= 0.72f && fabsf(v - 0.5f) <= (0.72f - u) * 0.62f) in_tri++;
        }
      float a = in_box / 16.0f, t = in_tri / 16.0f;
      float r = 0x5B / 255.0f * (1 - t) + t, g = 0x8C / 255.0f * (1 - t) + t, b = 1.0f;
      // premultiplicado
      px[y * size + x] = ((UINT32) (a * 255) << 24) | ((UINT32) (r * a * 255) << 16) |
                         ((UINT32) (g * a * 255) << 8) | (UINT32) (b * a * 255);
    }
  HBITMAP mask = CreateBitmap(size, size, 1, 1, NULL);
  ICONINFO ii = {TRUE, 0, 0, mask, color};
  HICON icon = CreateIconIndirect(&ii);
  DeleteObject(mask);
  DeleteObject(color);
  return icon;
}

int panel_focus_existing(void) {
  HWND h = FindWindowW(WND_CLASS, NULL);
  if (!h) return 0;
  if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
  SetForegroundWindow(h);
  return 1;
}

static int panel_init(const panel_info *info) {
  memset(&P, 0, sizeof(P));
  P.info = info;
  const char *ip = netinfo_primary_ip(info->ni);
  swprintf(P.url, 96, L"https://%hs:%d", ip ? ip : "?", info->https_port);
  swprintf(P.url_http, 96, L"http://%hs:%d", ip ? ip : "?", info->http_port);

  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **) &P.d2d)) ||
      FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &rp_IID_IDWriteFactory, (IUnknown **) &P.dw))) {
    LOGE("Direct2D/DirectWrite indisponivel.");
    return -1;
  }
  create_fonts();
  return 0;
}

static void panel_free(void) {
  release_target();
  IDWriteTextFormat **fmts[] = {&P.f_title, &P.f_sub, &P.f_label, &P.f_url, &P.f_body,
                                &P.f_h, &P.f_step_t, &P.f_step_d, &P.f_btn, &P.f_seg,
                                &P.f_num, &P.f_pill, &P.f_small, &P.f_small_r, &P.f_logo};
  for (size_t i = 0; i < sizeof(fmts) / sizeof(fmts[0]); i++)
    if (*fmts[i]) IDWriteTextFormat_Release(*fmts[i]);
  if (P.dw) IDWriteFactory_Release(P.dw);
  if (P.d2d) ID2D1Factory_Release(P.d2d);
  P.dw = NULL;
  P.d2d = NULL;
}

int panel_snapshot(const panel_info *info, const wchar_t *png_path, float scale) {
  if (panel_init(info) != 0) return -1;
  CoInitializeEx(NULL, COINIT_MULTITHREADED);
  int rc = -1;
  IWICImagingFactory *wic = NULL;
  IWICBitmap *bmp = NULL;
  IWICBitmapEncoder *enc = NULL;
  IWICBitmapFrameEncode *frame = NULL;
  IWICStream *stream = NULL;
  UINT w = (UINT) (WIN_W * scale), h = (UINT) (WIN_H * scale);
  P.dpi = 96.0f * scale;
  if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
                              (void **) &wic)))
    goto out;
  if (FAILED(IWICImagingFactory_CreateBitmap(wic, w, h, &GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp)))
    goto out;
  D2D1_RENDER_TARGET_PROPERTIES rp = {0};
  rp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
  rp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
  rp.dpiX = rp.dpiY = P.dpi;
  if (FAILED(ID2D1Factory_CreateWicBitmapRenderTarget(P.d2d, bmp, &rp, &P.rt))) goto out;
  D2D1_COLOR_F white = rgb(0xFFFFFF, 1);
  ID2D1RenderTarget_CreateSolidColorBrush(P.rt, &white, NULL, &P.br);
  render();

  if (FAILED(IWICImagingFactory_CreateStream(wic, &stream)) ||
      FAILED(IWICStream_InitializeFromFilename(stream, png_path, GENERIC_WRITE)) ||
      FAILED(IWICImagingFactory_CreateEncoder(wic, &GUID_ContainerFormatPng, NULL, &enc)) ||
      FAILED(IWICBitmapEncoder_Initialize(enc, (IStream *) stream, WICBitmapEncoderNoCache)) ||
      FAILED(IWICBitmapEncoder_CreateNewFrame(enc, &frame, NULL)) ||
      FAILED(IWICBitmapFrameEncode_Initialize(frame, NULL)) ||
      FAILED(IWICBitmapFrameEncode_SetSize(frame, w, h)) ||
      FAILED(IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource *) bmp, NULL)) ||
      FAILED(IWICBitmapFrameEncode_Commit(frame)) || FAILED(IWICBitmapEncoder_Commit(enc)))
    goto out;
  rc = 0;
out:
  if (frame) IWICBitmapFrameEncode_Release(frame);
  if (enc) IWICBitmapEncoder_Release(enc);
  if (stream) IWICStream_Release(stream);
  panel_free();
  if (bmp) IWICBitmap_Release(bmp);
  if (wic) IWICImagingFactory_Release(wic);
  if (rc != 0) LOGE("Falha ao gerar a imagem do painel.");
  return rc;
}

int panel_run(const panel_info *info) {
  if (panel_init(info) != 0) return -1;

  HINSTANCE inst = GetModuleHandleW(NULL);
  WNDCLASSEXW wc = {0};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = wndproc;
  wc.hInstance = inst;
  wc.lpszClassName = WND_CLASS;
  wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
  wc.hIcon = make_icon(GetSystemMetrics(SM_CXICON) * 2);
  wc.hIconSm = make_icon(GetSystemMetrics(SM_CXSMICON) * 2);
  RegisterClassExW(&wc);

  // Abre no monitor do cursor, centralizado, ja no tamanho certo para o DPI.
  POINT pt;
  GetCursorPos(&pt);
  HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
  MONITORINFO mi = {0};
  mi.cbSize = sizeof(mi);
  GetMonitorInfoW(mon, &mi);
  UINT mdx = 96, mdy = 96;
  HMODULE shcore = LoadLibraryW(L"shcore.dll");
  if (shcore) {
    typedef HRESULT(WINAPI * gdfm_t)(HMONITOR, int, UINT *, UINT *);
    gdfm_t gdfm = (gdfm_t) (void *) GetProcAddress(shcore, "GetDpiForMonitor");
    if (gdfm) gdfm(mon, 0, &mdx, &mdy);
  }
  P.dpi = (float) mdx;
  int ww, wh;
  client_size_for_dpi(P.dpi, &ww, &wh);
  int wx = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - ww) / 2;
  int wy = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - wh) / 2;

  P.hwnd = CreateWindowExW(0, WND_CLASS, L"remoteplay", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                           wx, wy, ww, wh, NULL, NULL, inst, NULL);
  if (!P.hwnd) {
    LOGE("Nao consegui criar a janela (erro %lu)", GetLastError());
    return -1;
  }
  P.dpi = (float) GetDpiForWindow(P.hwnd);

  // Barra de titulo escura, da mesma cor do fundo (Windows 11).
  BOOL dark = TRUE;
  DwmSetWindowAttribute(P.hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
  COLORREF cap = RGB((C_BG >> 16) & 255, (C_BG >> 8) & 255, C_BG & 255);
  DwmSetWindowAttribute(P.hwnd, 35 /* DWMWA_CAPTION_COLOR */, &cap, sizeof(cap));
  COLORREF border = RGB((C_BORDER >> 16) & 255, (C_BORDER >> 8) & 255, C_BORDER & 255);
  DwmSetWindowAttribute(P.hwnd, 34 /* DWMWA_BORDER_COLOR */, &border, sizeof(border));

  ShowWindow(P.hwnd, SW_SHOW);
  UpdateWindow(P.hwnd);
  SetTimer(P.hwnd, TIMER_STATUS, 400, NULL);

  MSG m;
  while (GetMessageW(&m, NULL, 0, 0) > 0) {
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }

  panel_free();
  if (wc.hIcon) DestroyIcon(wc.hIcon);
  if (wc.hIconSm) DestroyIcon(wc.hIconSm);
  return 0;
}
