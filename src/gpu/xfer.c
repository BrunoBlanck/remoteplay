#include "gpu/xfer.h"

#include "core/log.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct gpu_xfer {
  gpu_device *src, *dst;
  int w, h;
  ID3D11Texture2D *rd;  // staging de leitura na GPU de origem
  ID3D11Texture2D *wr;  // staging de escrita na GPU de destino
};

static ID3D11Texture2D *make_staging(ID3D11Device *dev, int w, int h, UINT cpu) {
  D3D11_TEXTURE2D_DESC td = {0};
  td.Width = w;
  td.Height = h;
  td.MipLevels = 1;
  td.ArraySize = 1;
  td.Format = DXGI_FORMAT_NV12;
  td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_STAGING;
  td.CPUAccessFlags = cpu;
  ID3D11Texture2D *t = NULL;
  HRESULT hr = ID3D11Device_CreateTexture2D(dev, &td, NULL, &t);
  if (FAILED(hr)) LOGE("CreateTexture2D staging NV12 falhou (0x%08lx)", hr);
  return t;
}

void xfer_close(gpu_xfer *x) {
  if (!x) return;
  SAFE_RELEASE(x->rd);
  SAFE_RELEASE(x->wr);
  free(x);
}

int xfer_open(gpu_xfer **out, gpu_device *src, gpu_device *dst, int w, int h) {
  gpu_xfer *x = calloc(1, sizeof(*x));
  x->src = src;
  x->dst = dst;
  x->w = w;
  x->h = h;
  x->rd = make_staging(src->dev, w, h, D3D11_CPU_ACCESS_READ);
  x->wr = make_staging(dst->dev, w, h, D3D11_CPU_ACCESS_WRITE);
  if (!x->rd || !x->wr) {
    xfer_close(x);
    return -1;
  }
  LOGW("Modo hibrido: frame NV12 %dx%d copiado '%s' -> '%s' pela RAM (+1 a 3 ms).", w, h,
       src->adapter_name, dst->adapter_name);
  *out = x;
  return 0;
}

int xfer_run(gpu_xfer *x, ID3D11Texture2D *src_tex, ID3D11Texture2D *dst_tex) {
  ID3D11DeviceContext_CopyResource(x->src->ctx, (ID3D11Resource *) x->rd, (ID3D11Resource *) src_tex);
  D3D11_MAPPED_SUBRESOURCE ms, md;
  // Map espera a GPU de origem terminar a conversao + copia.
  HRESULT hr = ID3D11DeviceContext_Map(x->src->ctx, (ID3D11Resource *) x->rd, 0, D3D11_MAP_READ, 0, &ms);
  if (FAILED(hr)) {
    LOGE("Map (leitura) falhou (0x%08lx)", hr);
    return -1;
  }
  hr = ID3D11DeviceContext_Map(x->dst->ctx, (ID3D11Resource *) x->wr, 0, D3D11_MAP_WRITE, 0, &md);
  if (FAILED(hr)) {
    ID3D11DeviceContext_Unmap(x->src->ctx, (ID3D11Resource *) x->rd, 0);
    LOGE("Map (escrita) falhou (0x%08lx)", hr);
    return -1;
  }
  // NV12 mapeado: plano Y (h linhas) seguido do plano UV (h/2 linhas), mesmo pitch.
  const uint8_t *s = ms.pData;
  uint8_t *d = md.pData;
  int rows = x->h + x->h / 2;
  if (ms.RowPitch == md.RowPitch) {
    memcpy(d, s, (size_t) ms.RowPitch * rows);
  } else {
    for (int y = 0; y < rows; y++)
      memcpy(d + (size_t) y * md.RowPitch, s + (size_t) y * ms.RowPitch, x->w);
  }
  ID3D11DeviceContext_Unmap(x->dst->ctx, (ID3D11Resource *) x->wr, 0);
  ID3D11DeviceContext_Unmap(x->src->ctx, (ID3D11Resource *) x->rd, 0);
  ID3D11DeviceContext_CopyResource(x->dst->ctx, (ID3D11Resource *) dst_tex, (ID3D11Resource *) x->wr);
  return 0;
}
