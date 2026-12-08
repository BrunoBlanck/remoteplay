#include "gpu/hybrid.h"

#include "core/log.h"

#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define RELAUNCH_ENV L"RP_HYBRID_RELAUNCHED"

int hybrid_relaunch_power_saving(void) {
  wchar_t flag[4];
  if (GetEnvironmentVariableW(RELAUNCH_ENV, flag, 4) > 0) {
    LOGE("Mesmo com a GPU integrada a captura nao funcionou.");
    return -1;
  }
  wchar_t exe[MAX_PATH];
  if (!GetModuleFileNameW(NULL, exe, MAX_PATH)) return -1;

  static const wchar_t pref[] = L"GpuPreference=1;";
  LSTATUS st = RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\DirectX\\UserGpuPreferences",
                               exe, REG_SZ, pref, sizeof(pref));
  if (st != ERROR_SUCCESS) {
    LOGE("Nao consegui gravar a preferencia de GPU (erro %ld).", st);
    return -1;
  }
  LOGW("Notebook hibrido: configurei este exe para 'economia de energia' (captura na GPU "
       "integrada; o encode continua no NVENC). Reiniciando...");

  SetEnvironmentVariableW(RELAUNCH_ENV, L"1");
  STARTUPINFOW si;
  memset(&si, 0, sizeof(si));
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi;
  wchar_t *cmd = _wcsdup(GetCommandLineW());
  BOOL ok = CreateProcessW(exe, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
  free(cmd);
  if (!ok) {
    LOGE("Falha ao reiniciar (erro %lu).", GetLastError());
    return -1;
  }
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return (int) code;
}
