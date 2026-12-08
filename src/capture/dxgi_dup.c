#include "capture/dxgi_dup.h"

#include "core/clock.h"
#include "core/log.h"

#include <dxgi1_5.h>
#include <stdlib.h>

struct dxgi_dup {
  gpu_device *g;
  IDXGIOutputDuplication *dup;
  ID3D11Texture2D *copy;  // nossa copia BGRA do ultimo frame
  int w, h;
  DXGI_FORMAT fmt;
};

static void release_dup(dxgi_dup *d) {
  SAFE_RELEASE(d->dup);
  SAFE_RELEASE(d->copy);
}

static int create_dup(dxgi_dup *d) {
  HRESULT hr;
  IDXGIOutput5 *o5 = NULL;
  // DuplicateOutput1 entrega direto no formato pedido e funciona com DPI por monitor.
  if (SUCCEEDED(IDXGIOutput1_QueryInterface(d->g->output, &IID_IDXGIOutput5, (void **) &o5))) {
    static const DXGI_FORMAT fmts[] = {DXGI_FORMAT_B8G8R8A8_UNORM};
    hr = IDXGIOutput5_DuplicateOutput1(o5, (IUnknown *) d->g->dev, 0, 1, fmts, &d->dup);
    IDXGIOutput5_Release(o5);
  } else {
    hr = IDXGIOutput1_DuplicateOutput(d->g->output, (IUnknown *) d->g->dev, &d->dup);
  }
  if (FAILED(hr)) {
    if (hr == E_ACCESSDENIED)
      LOGW("DuplicateOutput: acesso negado (tela de bloqueio/UAC?). Tentando de novo...");
    else if (hr == DXGI_ERROR_UNSUPPORTED) {
      LOGW("DuplicateOutput nao suportado em '%s' (notebook hibrido: a tela esta ligada em "
           "outra GPU).", d->g->adapter_name);
      return DUP_UNSUPPORTED;
    } else if (hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE)
      LOGE("Limite de apps capturando a tela atingido (OBS, etc.).");
    else
      LOGE("DuplicateOutput falhou (0x%08lx)", hr);
    return hr == E_ACCESSDENIED ? DUP_LOST : DUP_ERROR;
  }

  DXGI_OUTDUPL_DESC dd;
  IDXGIOutputDuplication_GetDesc(d->dup, &dd);
  d->w = (int) dd.ModeDesc.Width;
  d->h = (int) dd.ModeDesc.Height;
  d->fmt = dd.ModeDesc.Format;
  if (dd.Rotation != DXGI_MODE_ROTATION_IDENTITY && dd.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED)
    LOGW("Monitor rotacionado (%d): a imagem sai girada.", dd.Rotation);

  D3D11_TEXTURE2D_DESC td = {0};
  td.Width = d->w;
  td.Height = d->h;
  td.MipLevels = 1;
  td.ArraySize = 1;
  td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_DEFAULT;
  td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  hr = ID3D11Device_CreateTexture2D(d->g->dev, &td, NULL, &d->copy);
  if (FAILED(hr)) {
    LOGE("CreateTexture2D (copia da tela) falhou (0x%08lx)", hr);
    release_dup(d);
    return DUP_ERROR;
  }
  LOGI("Captura: %dx%d formato %d, imagem do desktop %s", d->w, d->h, d->fmt,
       dd.DesktopImageInSystemMemory ? "na RAM (lento!)" : "na GPU");
  return 0;
}

int dup_open(dxgi_dup **out, gpu_device *g) {
  dxgi_dup *d = calloc(1, sizeof(*d));
  d->g = g;
  int rc = create_dup(d);
  if (rc != 0) {
    free(d);
    return rc;
  }
  *out = d;
  return 0;
}

void dup_close(dxgi_dup *d) {
  if (!d) return;
  release_dup(d);
  free(d);
}

int dup_reset(dxgi_dup *d) {
  release_dup(d);
  return create_dup(d);
}

void dup_size(const dxgi_dup *d, int *w, int *h) {
  *w = d->w;
  *h = d->h;
}

int dup_next(dxgi_dup *d, unsigned timeout_ms, ID3D11Texture2D **out, int64_t *present_us) {
  if (!d->dup) return DUP_LOST;
  DXGI_OUTDUPL_FRAME_INFO fi;
  IDXGIResource *res = NULL;
  HRESULT hr = IDXGIOutputDuplication_AcquireNextFrame(d->dup, timeout_ms, &fi, &res);
  if (hr == DXGI_ERROR_WAIT_TIMEOUT) return DUP_TIMEOUT;
  if (hr == DXGI_ERROR_ACCESS_LOST || hr == E_ACCESSDENIED || hr == DXGI_ERROR_INVALID_CALL) {
    LOGW("Captura: acesso perdido (0x%08lx), recriando.", hr);
    return DUP_LOST;
  }
  if (FAILED(hr)) {
    LOGE("AcquireNextFrame falhou (0x%08lx)", hr);
    return DUP_ERROR;
  }

  int rc = DUP_TIMEOUT;
  // LastPresentTime == 0: so o mouse mexeu, a imagem nao mudou.
  if (fi.LastPresentTime.QuadPart != 0) {
    ID3D11Texture2D *tex = NULL;
    if (SUCCEEDED(IDXGIResource_QueryInterface(res, &IID_ID3D11Texture2D, (void **) &tex))) {
      ID3D11DeviceContext_CopyResource(d->g->ctx, (ID3D11Resource *) d->copy, (ID3D11Resource *) tex);
      ID3D11Texture2D_Release(tex);
      *out = d->copy;
      *present_us = clock_qpc_to_us(fi.LastPresentTime.QuadPart);
      rc = DUP_FRAME;
    }
  }
  IDXGIResource_Release(res);
  IDXGIOutputDuplication_ReleaseFrame(d->dup);
  return rc;
}
