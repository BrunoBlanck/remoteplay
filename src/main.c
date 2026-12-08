// remoteplay - Fase 0
// Sobe o servidor HTTPS (certificado autoassinado gerado na hora) com a pagina
// de diagnostico para testar o navegador da TV.
#include "core/fsutil.h"
#include "core/log.h"
#include "net/cert.h"
#include "net/netinfo.h"
#include "net/server.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static volatile long s_stop;

static BOOL WINAPI on_console_ctrl(DWORD type) {
  (void) type;
  InterlockedExchange(&s_stop, 1);
  return TRUE;
}

static void usage(void) {
  printf(
      "remoteplay %s\n\n"
      "Uso: remoteplay.exe [opcoes]\n"
      "  --port N        porta HTTPS (padrao 8443)\n"
      "  --http-port N   porta HTTP que redireciona p/ HTTPS (padrao 8080, 0 = desliga)\n"
      "  --regen-cert    gera um novo certificado\n"
      "  --web-dir DIR   serve a pagina a partir de DIR (desenvolvimento)\n"
      "  --verbose       log detalhado\n",
      RP_VERSION);
}

int wmain(int argc, wchar_t **wargv) {
  int https_port = 8443, http_port = 8080, regen = 0;
  static char web_dir[1024];
  const char *web_dir_arg = NULL;

  for (int i = 1; i < argc; i++) {
    if (!wcscmp(wargv[i], L"--port") && i + 1 < argc) {
      https_port = _wtoi(wargv[++i]);
    } else if (!wcscmp(wargv[i], L"--http-port") && i + 1 < argc) {
      http_port = _wtoi(wargv[++i]);
    } else if (!wcscmp(wargv[i], L"--regen-cert")) {
      regen = 1;
    } else if (!wcscmp(wargv[i], L"--web-dir") && i + 1 < argc) {
      WideCharToMultiByte(CP_UTF8, 0, wargv[++i], -1, web_dir, sizeof(web_dir), NULL, NULL);
      web_dir_arg = web_dir;
    } else if (!wcscmp(wargv[i], L"--verbose")) {
      log_set_level(LOG_DEBUG);
    } else {
      usage();
      return 1;
    }
  }

  setvbuf(stdout, NULL, _IONBF, 0);
  char log_path[1024];
  fs_join(log_path, sizeof(log_path), fs_app_dir(), "remoteplay.log");
  log_init(log_path);
  SetConsoleCtrlHandler(on_console_ctrl, TRUE);
  SetConsoleTitleW(L"remoteplay");

  LOGI("remoteplay %s - Fase 0 (diagnostico da TV)", RP_VERSION);
  LOGI("Pasta de dados: %s", fs_app_dir());

  net_info ni;
  if (netinfo_query(&ni) != 0 || ni.count == 0) {
    LOGE("Nenhuma placa de rede ativa com IPv4 encontrada.");
    return 1;
  }

  tls_identity tls;
  if (cert_ensure(&ni, regen, &tls) != 0) {
    LOGE("Falha ao preparar o certificado TLS.");
    return 1;
  }

  const char *primary = netinfo_primary_ip(&ni);
  printf("\n");
  printf("  ================================================================\n");
  printf("   remoteplay rodando. Na TV, abra o navegador e acesse:\n\n");
  printf("       https://%s:%d\n\n", primary, https_port);
  if (http_port > 0)
    printf("   (ou http://%s:%d que redireciona automaticamente)\n\n", primary, http_port);
  printf("   Na 1a vez a TV mostra um aviso de seguranca: escolha\n");
  printf("   \"Avancado\" -> \"Continuar para o site\". E normal: o certificado\n");
  printf("   foi gerado por este PC.\n\n");
  if (ni.count > 1) {
    printf("   Outros IPs deste PC:\n");
    for (int i = 0; i < ni.count; i++)
      if (strcmp(ni.addrs[i].ip, primary) != 0)
        printf("     - %-15s  (%s)\n", ni.addrs[i].ip, ni.addrs[i].adapter);
    printf("\n");
  }
  printf("   Impressao digital do certificado (SHA-256):\n   %s\n", tls.fingerprint);
  printf("\n   Ctrl+C para sair.\n");
  printf("  ================================================================\n\n");

  server_config cfg = {
      .https_port = https_port,
      .http_port = http_port,
      .web_dir = web_dir_arg,
      .tls = &tls,
      .ni = &ni,
  };
  int rc = server_run(&cfg, &s_stop);

  LOGI("Encerrando.");
  cert_free(&tls);
  log_close();
  return rc == 0 ? 0 : 1;
}
