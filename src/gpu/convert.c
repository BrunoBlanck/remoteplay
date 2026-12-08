#include "gpu/convert.h"

#include "core/log.h"

#include <d3d11_1.h>
#include <stdlib.h>

#define MAX_VIEWS 8

typedef struct {
  ID3D11Texture2D *tex;
  void *view;  // ID3D11VideoProcessorInputView* ou OutputView*
} view_slot;

struct gpu_convert {
  gpu_device *g;
  ID3D11VideoDevice *vdev;
  ID3D11VideoContext *vctx;
  ID3D11VideoProcessorEnumerator *venum;
  ID3D11VideoProcessor *vp;
  view_slot in_views[MAX_VIEWS];
  view_slot out_views[MAX_VIEWS];
};

static void release_views(view_slot *v) {
  for (int i = 0; i < MAX_VIEWS; i++) {
    if (v[i].view) ((IUnknown *) v[i].view)->lpVtbl->Release((IUnknown *) v[i].view);
    v[i].view = NULL;
    v[i].tex = NULL;
  }
}

void convert_close(gpu_convert *c) {
  if (!c) return;
  release_views(c->in_views);
  release_views(c->out_views);
  SAFE_RELEASE(c->vp);
  SAFE_RELEASE(c->venum);
  SAFE_RELEASE(c->vctx);
  SAFE_RELEASE(c->vdev);
  free(c);
}

int convert_open(gpu_convert **out, gpu_device *g, int in_w, int in_h, int out_w, int out_h, int fps) {
  gpu_convert *c = calloc(1, sizeof(*c));
  c->g = g;
  HRESULT hr = ID3D11Device_QueryInterface(g->dev, &IID_ID3D11VideoDevice, (void **) &c->vdev);
  if (SUCCEEDED(hr))
    hr = ID3D11DeviceContext_QueryInterface(g->ctx, &IID_ID3D11VideoContext, (void **) &c->vctx);
  if (FAILED(hr)) {
    LOGE("GPU sem D3D11 Video (0x%08lx)", hr);
    convert_close(c);
    return -1;
  }

  D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd = {0};
  cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
  cd.InputFrameRate.Numerator = fps;
  cd.InputFrameRate.Denominator = 1;
  cd.InputWidth = in_w;
  cd.InputHeight = in_h;
  cd.OutputFrameRate.Numerator = fps;
  cd.OutputFrameRate.Denominator = 1;
  cd.OutputWidth = out_w;
  cd.OutputHeight = out_h;
  cd.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;
  hr = ID3D11VideoDevice_CreateVideoProcessorEnumerator(c->vdev, &cd, &c->venum);
  if (SUCCEEDED(hr)) {
    UINT flags = 0;
    ID3D11VideoProcessorEnumerator_CheckVideoProcessorFormat(c->venum, DXGI_FORMAT_NV12, &flags);
    if (!(flags & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT)) {
      LOGE("Video Processor nao gera NV12 nesta GPU.");
      convert_close(c);
      return -1;
    }
    hr = ID3D11VideoDevice_CreateVideoProcessor(c->vdev, c->venum, 0, &c->vp);
  }
  if (FAILED(hr)) {
    LOGE("Criacao do Video Processor falhou (0x%08lx)", hr);
    convert_close(c);
    return -1;
  }

  ID3D11VideoContext *vc = c->vctx;
  // Espaco de cor: entrada RGB sRGB faixa completa -> saida YCbCr BT.709 faixa limitada.
  ID3D11VideoContext1 *vc1 = NULL;
  if (SUCCEEDED(ID3D11VideoContext_QueryInterface(vc, &IID_ID3D11VideoContext1, (void **) &vc1))) {
    ID3D11VideoContext1_VideoProcessorSetStreamColorSpace1(vc1, c->vp, 0,
                                                           DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
    ID3D11VideoContext1_VideoProcessorSetOutputColorSpace1(vc1, c->vp,
                                                           DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709);
    ID3D11VideoContext1_Release(vc1);
  } else {
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE in_cs = {0}, out_cs = {0};
    in_cs.RGB_Range = 0;  // 0-255
    out_cs.YCbCr_Matrix = 1;  // BT.709
    out_cs.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
    ID3D11VideoContext_VideoProcessorSetStreamColorSpace(vc, c->vp, 0, &in_cs);
    ID3D11VideoContext_VideoProcessorSetOutputColorSpace(vc, c->vp, &out_cs);
  }

  ID3D11VideoContext_VideoProcessorSetStreamFrameFormat(vc, c->vp, 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
  ID3D11VideoContext_VideoProcessorSetStreamAutoProcessingMode(vc, c->vp, 0, FALSE);
  ID3D11VideoContext_VideoProcessorSetStreamOutputRate(vc, c->vp, 0, D3D11_VIDEO_PROCESSOR_OUTPUT_RATE_NORMAL,
                                                       FALSE, NULL);

  // Mantem a proporcao: calcula o retangulo de destino centralizado.
  RECT src = {0, 0, in_w, in_h};
  RECT dst = {0, 0, out_w, out_h};
  if ((long long) in_w * out_h > (long long) out_w * in_h) {  // entrada mais larga
    int h = (int) ((long long) out_w * in_h / in_w) & ~1;
    dst.top = ((out_h - h) / 2) & ~1;
    dst.bottom = dst.top + h;
  } else if ((long long) in_w * out_h < (long long) out_w * in_h) {  // entrada mais alta
    int w = (int) ((long long) out_h * in_w / in_h) & ~1;
    dst.left = ((out_w - w) / 2) & ~1;
    dst.right = dst.left + w;
  }
  ID3D11VideoContext_VideoProcessorSetStreamSourceRect(vc, c->vp, 0, TRUE, &src);
  ID3D11VideoContext_VideoProcessorSetStreamDestRect(vc, c->vp, 0, TRUE, &dst);
  RECT full = {0, 0, out_w, out_h};
  ID3D11VideoContext_VideoProcessorSetOutputTargetRect(vc, c->vp, TRUE, &full);
  D3D11_VIDEO_COLOR black = {0};
  black.YCbCr.Y = 16.0f / 255.0f;
  black.YCbCr.Cb = 0.5f;
  black.YCbCr.Cr = 0.5f;
  black.YCbCr.A = 1.0f;
  ID3D11VideoContext_VideoProcessorSetOutputBackgroundColor(vc, c->vp, TRUE, &black);

  LOGI("Conversao: %dx%d BGRA -> %dx%d NV12 (BT.709 limitada), destino [%ld,%ld-%ld,%ld]",
       in_w, in_h, out_w, out_h, dst.left, dst.top, dst.right, dst.bottom);
  *out = c;
  return 0;
}

static ID3D11VideoProcessorInputView *get_in_view(gpu_convert *c, ID3D11Texture2D *tex) {
  for (int i = 0; i < MAX_VIEWS; i++)
    if (c->in_views[i].tex == tex) return c->in_views[i].view;
  D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC d = {0};
  d.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
  ID3D11VideoProcessorInputView *v = NULL;
  HRESULT hr = ID3D11VideoDevice_CreateVideoProcessorInputView(c->vdev, (ID3D11Resource *) tex, c->venum, &d, &v);
  if (FAILED(hr)) {
    LOGE("CreateVideoProcessorInputView falhou (0x%08lx)", hr);
    return NULL;
  }
  for (int i = 0; i < MAX_VIEWS; i++)
    if (!c->in_views[i].tex) {
      c->in_views[i].tex = tex;
      c->in_views[i].view = v;
      return v;
    }
  LOGW("Cache de input views cheio");
  release_views(c->in_views);
  c->in_views[0].tex = tex;
  c->in_views[0].view = v;
  return v;
}

static ID3D11VideoProcessorOutputView *get_out_view(gpu_convert *c, ID3D11Texture2D *tex) {
  for (int i = 0; i < MAX_VIEWS; i++)
    if (c->out_views[i].tex == tex) return c->out_views[i].view;
  D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC d = {0};
  d.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
  ID3D11VideoProcessorOutputView *v = NULL;
  HRESULT hr = ID3D11VideoDevice_CreateVideoProcessorOutputView(c->vdev, (ID3D11Resource *) tex, c->venum, &d, &v);
  if (FAILED(hr)) {
    LOGE("CreateVideoProcessorOutputView falhou (0x%08lx)", hr);
    return NULL;
  }
  for (int i = 0; i < MAX_VIEWS; i++)
    if (!c->out_views[i].tex) {
      c->out_views[i].tex = tex;
      c->out_views[i].view = v;
      return v;
    }
  LOGW("Cache de output views cheio");
  release_views(c->out_views);
  c->out_views[0].tex = tex;
  c->out_views[0].view = v;
  return v;
}

int convert_run(gpu_convert *c, ID3D11Texture2D *in, ID3D11Texture2D *dst) {
  ID3D11VideoProcessorInputView *iv = get_in_view(c, in);
  ID3D11VideoProcessorOutputView *ov = get_out_view(c, dst);
  if (!iv || !ov) return -1;
  D3D11_VIDEO_PROCESSOR_STREAM stream = {0};
  stream.Enable = TRUE;
  stream.pInputSurface = iv;
  HRESULT hr = ID3D11VideoContext_VideoProcessorBlt(c->vctx, c->vp, ov, 0, 1, &stream);
  if (FAILED(hr)) {
    LOGE("VideoProcessorBlt falhou (0x%08lx)", hr);
    return -1;
  }
  return 0;
}
