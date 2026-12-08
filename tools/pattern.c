// rp-pattern: padrao de teste para medir fps/latencia da captura.
// Janela em tela cheia que, a cada vsync, desenha:
//  - o numero do frame em 16 blocos binarios (linha de cima, 1 = branco);
//  - uma barra vertical que anda (movimento para o encoder);
// Uso: rp-pattern.exe [segundos]   (Esc fecha)
#define COBJMACROS
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <stdio.h>
#include <stdlib.h>

static volatile int s_quit;

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_KEYDOWN && w == VK_ESCAPE) s_quit = 1;
  if (m == WM_DESTROY) s_quit = 1;
  if (m == WM_SETCURSOR) { SetCursor(NULL); return TRUE; }
  return DefWindowProcW(h, m, w, l);
}

int wmain(int argc, wchar_t **argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  int seconds = argc > 1 ? _wtoi(argv[1]) : 20;
  int W = GetSystemMetrics(SM_CXSCREEN), H = GetSystemMetrics(SM_CYSCREEN);

  WNDCLASSW wc = {0};
  wc.lpfnWndProc = wndproc;
  wc.hInstance = GetModuleHandleW(NULL);
  wc.lpszClassName = L"rp_pattern";
  RegisterClassW(&wc);
  HWND hwnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"rp-pattern", WS_POPUP | WS_VISIBLE,
                              0, 0, W, H, NULL, NULL, wc.hInstance, NULL);

  DXGI_SWAP_CHAIN_DESC sd = {0};
  sd.BufferDesc.Width = W;
  sd.BufferDesc.Height = H;
  sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  sd.SampleDesc.Count = 1;
  sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  sd.BufferCount = 2;
  sd.OutputWindow = hwnd;
  sd.Windowed = TRUE;
  sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  ID3D11Device *dev;
  ID3D11DeviceContext *ctx;
  IDXGISwapChain *sc;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
  HRESULT hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &fl, 1,
                                             D3D11_SDK_VERSION, &sd, &sc, &dev, NULL, &ctx);
  if (FAILED(hr)) { fprintf(stderr, "D3D11 falhou 0x%08lx\n", hr); return 1; }
  ID3D11DeviceContext1 *ctx1;
  ID3D11DeviceContext_QueryInterface(ctx, &IID_ID3D11DeviceContext1, (void **) &ctx1);
  ID3D11Texture2D *bb;
  IDXGISwapChain_GetBuffer(sc, 0, &IID_ID3D11Texture2D, (void **) &bb);
  ID3D11RenderTargetView *rtv;
  ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *) bb, NULL, &rtv);

  const int BLK = W / 20;  // 16 blocos de bits + margem
  LARGE_INTEGER f, t0, t;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&t0);
  unsigned frame = 0;
  printf("rp-pattern %dx%d por %d s (Esc sai)\n", W, H, seconds);
  while (!s_quit) {
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    QueryPerformanceCounter(&t);
    if ((t.QuadPart - t0.QuadPart) / f.QuadPart >= seconds) break;

    float bg[4] = {0.15f, 0.15f, 0.2f, 1};
    float white[4] = {1, 1, 1, 1}, black[4] = {0, 0, 0, 1}, red[4] = {0.9f, 0.1f, 0.1f, 1};
    ID3D11DeviceContext1_ClearView(ctx1, (ID3D11View *) rtv, bg, NULL, 0);
    D3D11_RECT r[16];
    int n1 = 0, n0 = 0;
    D3D11_RECT r0[16];
    for (int b = 0; b < 16; b++) {
      D3D11_RECT rc = {BLK * (2 + b), BLK, BLK * (3 + b), BLK * 2};
      if (frame >> b & 1) r[n1++] = rc; else r0[n0++] = rc;
    }
    if (n1) ID3D11DeviceContext1_ClearView(ctx1, (ID3D11View *) rtv, white, r, n1);
    if (n0) ID3D11DeviceContext1_ClearView(ctx1, (ID3D11View *) rtv, black, r0, n0);
    int x = (int) ((frame * 16) % (unsigned) W);
    D3D11_RECT bar = {x, BLK * 3, x + BLK / 2, H};
    ID3D11DeviceContext1_ClearView(ctx1, (ID3D11View *) rtv, red, &bar, 1);
    IDXGISwapChain_Present(sc, 1, 0);  // vsync
    frame++;
  }
  QueryPerformanceCounter(&t);
  double secs = (double) (t.QuadPart - t0.QuadPart) / f.QuadPart;
  printf("rp-pattern: %u frames em %.1f s = %.1f fps\n", frame, secs, frame / secs);
  return 0;
}
