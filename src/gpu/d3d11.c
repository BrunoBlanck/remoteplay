#include "gpu/d3d11.h"

#include "core/log.h"

#include <stdio.h>
#include <string.h>

static int gpu_create_device(gpu_device *g);

int gpu_open(gpu_device *g, int output_index) {
  memset(g, 0, sizeof(*g));
  IDXGIFactory1 *factory = NULL;
  HRESULT hr = CreateDXGIFactory1(&IID_IDXGIFactory1, (void **) &factory);
  if (FAILED(hr)) {
    LOGE("CreateDXGIFactory1 falhou (0x%08lx)", hr);
    return -1;
  }

  // Procura a N-esima saida ligada a area de trabalho, em todos os adaptadores.
  int seen = 0;
  IDXGIAdapter1 *adapter = NULL;
  for (UINT ai = 0; !g->output && IDXGIFactory1_EnumAdapters1(factory, ai, &adapter) == S_OK; ai++) {
    IDXGIOutput *out = NULL;
    for (UINT oi = 0; IDXGIAdapter1_EnumOutputs(adapter, oi, &out) == S_OK; oi++) {
      DXGI_OUTPUT_DESC od;
      IDXGIOutput_GetDesc(out, &od);
      if (od.AttachedToDesktop && seen++ == output_index) {
        IDXGIOutput_QueryInterface(out, &IID_IDXGIOutput1, (void **) &g->output);
        g->adapter = adapter;
        IDXGIAdapter1_AddRef(adapter);
        WideCharToMultiByte(CP_UTF8, 0, od.DeviceName, -1, g->output_name,
                            sizeof(g->output_name), NULL, NULL);
        g->desktop_w = od.DesktopCoordinates.right - od.DesktopCoordinates.left;
        g->desktop_h = od.DesktopCoordinates.bottom - od.DesktopCoordinates.top;
      }
      IDXGIOutput_Release(out);
      if (g->output) break;
    }
    IDXGIAdapter1_Release(adapter);
  }
  IDXGIFactory1_Release(factory);

  if (!g->output) {
    LOGE("Monitor %d nao encontrado (ou nao suporta IDXGIOutput1).", output_index);
    return -1;
  }

  DXGI_ADAPTER_DESC1 ad;
  IDXGIAdapter1_GetDesc1(g->adapter, &ad);
  g->vendor_id = ad.VendorId;
  WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, g->adapter_name,
                      sizeof(g->adapter_name), NULL, NULL);

  return gpu_create_device(g);
}

int gpu_open_vendor(gpu_device *g, UINT vendor_id) {
  memset(g, 0, sizeof(*g));
  IDXGIFactory1 *factory = NULL;
  if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **) &factory))) return -1;
  IDXGIAdapter1 *adapter = NULL;
  for (UINT ai = 0; IDXGIFactory1_EnumAdapters1(factory, ai, &adapter) == S_OK; ai++) {
    DXGI_ADAPTER_DESC1 ad;
    IDXGIAdapter1_GetDesc1(adapter, &ad);
    if (ad.VendorId == vendor_id) {
      g->adapter = adapter;
      break;
    }
    IDXGIAdapter1_Release(adapter);
  }
  IDXGIFactory1_Release(factory);
  if (!g->adapter) return -1;
  DXGI_ADAPTER_DESC1 ad;
  IDXGIAdapter1_GetDesc1(g->adapter, &ad);
  g->vendor_id = ad.VendorId;
  WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, g->adapter_name,
                      sizeof(g->adapter_name), NULL, NULL);
  return gpu_create_device(g);
}

static int gpu_create_device(gpu_device *g) {
  HRESULT hr;
  static const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
  UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
  hr = D3D11CreateDevice((IDXGIAdapter *) g->adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, flags,
                         levels, 2, D3D11_SDK_VERSION, &g->dev, NULL, &g->ctx);
  if (FAILED(hr)) {
    LOGE("D3D11CreateDevice falhou em '%s' (0x%08lx)", g->adapter_name, hr);
    gpu_close(g);
    return -1;
  }

  // O NVENC usa o mesmo device em outra parte do driver: liga a protecao de threads.
  ID3D10Multithread *mt = NULL;
  if (SUCCEEDED(ID3D11Device_QueryInterface(g->dev, &IID_ID3D10Multithread, (void **) &mt))) {
    ID3D10Multithread_SetMultithreadProtected(mt, TRUE);
    ID3D10Multithread_Release(mt);
  }

  // Prioridade maxima de agendamento na GPU (o jogo disputa a mesma GPU).
  IDXGIDevice *dxgi_dev = NULL;
  if (SUCCEEDED(ID3D11Device_QueryInterface(g->dev, &IID_IDXGIDevice, (void **) &dxgi_dev))) {
    IDXGIDevice_SetGPUThreadPriority(dxgi_dev, 7);
    IDXGIDevice_Release(dxgi_dev);
  }

  if (g->output)
    LOGI("GPU: %s (vendor %04X), monitor %s %dx%d", g->adapter_name, g->vendor_id,
         g->output_name, g->desktop_w, g->desktop_h);
  else
    LOGI("GPU: %s (vendor %04X)", g->adapter_name, g->vendor_id);
  return 0;
}

void gpu_close(gpu_device *g) {
  if (g->ctx) ID3D11DeviceContext_ClearState(g->ctx);
  SAFE_RELEASE(g->ctx);
  SAFE_RELEASE(g->dev);
  SAFE_RELEASE(g->output);
  SAFE_RELEASE(g->adapter);
}
