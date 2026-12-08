#include "capture/synthetic.h"

#include "core/log.h"

#include <d3d11_1.h>
#include <stdlib.h>

struct synth_source {
  gpu_device *g;
  int w, h;
  ID3D11Texture2D *tex;
  ID3D11RenderTargetView *rtv;
  ID3D11DeviceContext1 *ctx1;
};

void synth_close(synth_source *s) {
  if (!s) return;
  SAFE_RELEASE(s->ctx1);
  SAFE_RELEASE(s->rtv);
  SAFE_RELEASE(s->tex);
  free(s);
}

int synth_open(synth_source **out, gpu_device *g, int w, int h) {
  synth_source *s = calloc(1, sizeof(*s));
  s->g = g;
  s->w = w;
  s->h = h;
  D3D11_TEXTURE2D_DESC td = {0};
  td.Width = w;
  td.Height = h;
  td.MipLevels = 1;
  td.ArraySize = 1;
  td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_DEFAULT;
  td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  if (FAILED(ID3D11Device_CreateTexture2D(g->dev, &td, NULL, &s->tex)) ||
      FAILED(ID3D11Device_CreateRenderTargetView(g->dev, (ID3D11Resource *) s->tex, NULL, &s->rtv)) ||
      FAILED(ID3D11DeviceContext_QueryInterface(g->ctx, &IID_ID3D11DeviceContext1, (void **) &s->ctx1))) {
    LOGE("Fonte sintetica: falha ao criar recursos D3D11");
    synth_close(s);
    return -1;
  }
  LOGI("Fonte sintetica %dx%d (padrao de teste, sem capturar a tela)", w, h);
  *out = s;
  return 0;
}

ID3D11Texture2D *synth_draw(synth_source *s, unsigned frame) {
  static const float bg[4] = {0.15f, 0.15f, 0.2f, 1}, white[4] = {1, 1, 1, 1},
                     black[4] = {0, 0, 0, 1}, red[4] = {0.9f, 0.1f, 0.1f, 1};
  ID3D11View *v = (ID3D11View *) s->rtv;
  const int BLK = s->w / 20;
  ID3D11DeviceContext1_ClearView(s->ctx1, v, bg, NULL, 0);
  D3D11_RECT on[16], off[16];
  int n1 = 0, n0 = 0;
  for (int b = 0; b < 16; b++) {
    D3D11_RECT rc = {BLK * (2 + b), BLK, BLK * (3 + b), BLK * 2};
    if (frame >> b & 1) on[n1++] = rc;
    else off[n0++] = rc;
  }
  if (n1) ID3D11DeviceContext1_ClearView(s->ctx1, v, white, on, n1);
  if (n0) ID3D11DeviceContext1_ClearView(s->ctx1, v, black, off, n0);
  int x = (int) ((frame * 16) % (unsigned) s->w);
  D3D11_RECT bar = {x, BLK * 3, x + BLK / 2, s->h};
  ID3D11DeviceContext1_ClearView(s->ctx1, v, red, &bar, 1);
  // Ruido de movimento: faixas que mudam de cor a cada frame (encoder trabalha de verdade).
  for (int i = 0; i < 8; i++) {
    float c[4] = {(float) ((frame * 7 + i * 31) % 255) / 255.0f, (float) ((frame * 13 + i * 17) % 255) / 255.0f,
                  (float) ((frame * 3 + i * 59) % 255) / 255.0f, 1};
    int y = BLK * 3 + ((frame * 5 + i * 97) % (unsigned) (s->h - BLK * 4));
    D3D11_RECT band = {0, y, s->w, y + BLK / 3};
    ID3D11DeviceContext1_ClearView(s->ctx1, v, c, &band, 1);
  }
  return s->tex;
}
