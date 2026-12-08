#pragma once
#define COBJMACROS
#include <d3d11.h>
#include <dxgi1_2.h>

// Device D3D11 criado na GPU que esta ligada ao monitor capturado
// (a Desktop Duplication so funciona no adaptador dono da saida).
typedef struct {
  IDXGIAdapter1 *adapter;
  IDXGIOutput1 *output;
  ID3D11Device *dev;
  ID3D11DeviceContext *ctx;
  UINT vendor_id;          // 0x10DE = NVIDIA, 0x1002 = AMD, 0x8086 = Intel
  char adapter_name[128];  // UTF-8
  char output_name[32];    // ex.: \.\DISPLAY1
  int desktop_w, desktop_h;
} gpu_device;

#define GPU_VENDOR_NVIDIA 0x10DE

// output_index: indice global das saidas ligadas a area de trabalho (0 = primeira).
int gpu_open(gpu_device *g, int output_index);
// Device na primeira GPU do fabricante (sem monitor). Usado para o encoder
// quando a tela esta ligada em outra GPU (notebook hibrido).
int gpu_open_vendor(gpu_device *g, UINT vendor_id);
void gpu_close(gpu_device *g);

#define SAFE_RELEASE(p)                       \
  do {                                        \
    if (p) {                                  \
      (p)->lpVtbl->Release(p);                \
      (p) = NULL;                             \
    }                                         \
  } while (0)
