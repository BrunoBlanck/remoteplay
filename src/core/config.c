#include "core/config.h"

#include "core/fsutil.h"
#include "core/log.h"

#include <windows.h>
#include <stdio.h>

static volatile LONG s_fps_cap = CONFIG_FPS_DEFAULT;
static wchar_t s_path[MAX_PATH];

static const wchar_t *ini_path(void) {
  if (!s_path[0]) {
    char p[1024];
    fs_join(p, sizeof(p), fs_app_dir(), "config.ini");
    MultiByteToWideChar(CP_UTF8, 0, p, -1, s_path, MAX_PATH);
  }
  return s_path;
}

static int clamp_fps(int fps) {
  if (fps < 15) return 15;
  if (fps > 240) return 240;
  return fps;
}

void config_load(void) {
  int fps = (int) GetPrivateProfileIntW(L"stream", L"fps_cap", CONFIG_FPS_DEFAULT, ini_path());
  InterlockedExchange(&s_fps_cap, clamp_fps(fps));
  LOGI("Config: teto de FPS = %ld", s_fps_cap);
}

int config_fps_cap(void) { return (int) s_fps_cap; }

void config_set_fps_cap(int fps) {
  fps = clamp_fps(fps);
  InterlockedExchange(&s_fps_cap, fps);
  wchar_t v[16];
  swprintf(v, 16, L"%d", fps);
  if (!WritePrivateProfileStringW(L"stream", L"fps_cap", v, ini_path()))
    LOGW("Nao consegui gravar config.ini (erro %lu)", GetLastError());
  LOGI("Teto de FPS alterado para %d", fps);
}
