// remoteplay
// Modo padrao: painel (janela) + servidor HTTPS (certificado autoassinado) com
// a pagina da TV. --no-ui: so o servidor, no console.
// --encode-test (Fase 1): captura a tela + NVENC e grava um arquivo .h264.
#include "core/clock.h"
#include "core/config.h"
#include "core/fsutil.h"
#include "core/log.h"
#include "net/cert.h"
#include "net/netinfo.h"
#include "net/server.h"
#include "gpu/hybrid.h"
#include "ui/panel.h"
#include "video/video_pipeline.h"

#include <windows.h>
#include <timeapi.h>
#include <process.h>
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

// O exe e do subsistema "janela": nao abre console sozinho. Se foi chamado de um
// terminal, escreve nele; se precisa de texto (--no-ui / testes) e nao ha terminal,
// cria um console.
static void setup_console(int need) {
  HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  if (out && out != INVALID_HANDLE_VALUE && GetFileType(out) != FILE_TYPE_UNKNOWN)
    return;  // saida ja redirecionada (pipe/arquivo)
  if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
    if (!need) return;
    AllocConsole();
    SetConsoleTitleW(L"remoteplay");
  }
  freopen("CONOUT$", "w", stdout);
  freopen("CONOUT$", "w", stderr);
}

static unsigned __stdcall server_thread(void *arg) {
  server_run((const server_config *) arg, &s_stop);
  return 0;
}

static void usage(void) {
  setup_console(1);
  printf(
      "remoteplay %s\n\n"
      "Uso: remoteplay.exe [opcoes]\n"
      "  --no-ui         sem janela: so o servidor, com log no console\n"
      "  --port N        porta HTTPS (padrao 8443)\n"
      "  --http-port N   porta HTTP que redireciona p/ HTTPS (padrao 8080, 0 = desliga)\n"
      "  --regen-cert    gera um novo certificado\n"
      "  --web-dir DIR   serve a pagina a partir de DIR (desenvolvimento)\n"
      "  --verbose       log detalhado\n"
      "\n"
      "Teste de captura + encode (Fase 1):\n"
      "  --encode-test S grava S segundos da tela em H.264 e sai\n"
      "  --out ARQ       arquivo de saida (padrao teste.h264)\n"
      "  --res LxA       resolucao do stream (padrao 1920x1080)\n"
      "  --fps N         quadros por segundo (padrao: teto de FPS do painel)\n"
      "  --bitrate K     kbps (padrao 30000)\n"
      "  --preset N      NVENC P1..P7 (padrao 1)\n"
      "  --monitor N     monitor a capturar (padrao 0)\n"
      "  --synthetic     usa um padrao de teste gerado na GPU em vez da tela\n",
      RP_VERSION);
}

// Ajustes de processo para latencia baixa (secao 6.1 do plano).
static void tune_process(void) {
  // Sem isso a captura sai no tamanho errado com escala de DPI != 100%.
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
  PROCESS_POWER_THROTTLING_STATE pt = {0};
  pt.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  pt.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
  pt.StateMask = 0;  // nunca reduzir o clock deste processo
  SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof(pt));
  timeBeginPeriod(1);
}

typedef struct {
  FILE *f;
  int64_t frames, bytes;
} encode_test_ctx;

static void on_test_frame(void *user, const video_frame *vf) {
  encode_test_ctx *ctx = user;
  fwrite(vf->pkt->data, 1, vf->pkt->size, ctx->f);
  ctx->frames++;
  ctx->bytes += (int64_t) vf->pkt->size;
}

static int run_encode_test(const video_config *vc, int seconds, const char *out_path) {
  encode_test_ctx ctx = {0};
  ctx.f = fs_fopen(out_path, "wb");
  if (!ctx.f) {
    LOGE("Nao consegui criar %s", out_path);
    return 1;
  }
  LOGI("Teste de encode: %dx%d@%d, %d kbps, P%d, %s %d, %d s -> %s", vc->width, vc->height,
       vc->fps, vc->bitrate_kbps, vc->preset, vc->synthetic ? "SINTETICO, tamanho do monitor" : "monitor",
       vc->output_index, seconds, out_path);
  video_pipeline *vp = NULL;
  int rc = video_start(&vp, vc, on_test_frame, &ctx);
  if (rc != 0) {
    fclose(ctx.f);
    if (rc == VIDEO_ERR_NEEDS_IGPU) {
      int code = hybrid_relaunch_power_saving();
      if (code >= 0) return code;
    }
    LOGE("Falha ao iniciar captura/encode.");
    return 1;
  }
  int64_t t0 = clock_us(), end = t0 + (int64_t) seconds * 1000000;
  while (!s_stop && video_running(vp) && clock_us() < end) Sleep(50);
  double secs = (clock_us() - t0) / 1e6;
  video_stop(vp);
  fclose(ctx.f);
  LOGI("Fim: %lld frames em %.1f s (%.1f fps media), %.1f MB, %.1f Mbps -> %s", ctx.frames, secs,
       ctx.frames / secs, ctx.bytes / 1048576.0, ctx.bytes * 8 / secs / 1e6, out_path);
  LOGI("Para conferir: ffplay -f h264 %s  (ou abra no VLC)", out_path);
  return ctx.frames > 0 ? 0 : 1;
}

int wmain(int argc, wchar_t **wargv) {
  int https_port = 8443, http_port = 8080, regen = 0;
  static char web_dir[1024];
  const char *web_dir_arg = NULL;
  int encode_test = 0;
  static char out_path[1024] = "teste.h264";
  int no_ui = 0;
  static wchar_t snapshot[MAX_PATH];  // --panel-snapshot: PNG do painel, sem janela
  video_config vc = {.output_index = 0, .width = 1920, .height = 1080, .fps = 0 /* teto do painel */,
                     .bitrate_kbps = 30000, .preset = 1};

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
    } else if (!wcscmp(wargv[i], L"--encode-test") && i + 1 < argc) {
      encode_test = _wtoi(wargv[++i]);
      if (encode_test <= 0) encode_test = 10;
    } else if (!wcscmp(wargv[i], L"--out") && i + 1 < argc) {
      WideCharToMultiByte(CP_UTF8, 0, wargv[++i], -1, out_path, sizeof(out_path), NULL, NULL);
    } else if (!wcscmp(wargv[i], L"--res") && i + 1 < argc) {
      if (swscanf(wargv[++i], L"%dx%d", &vc.width, &vc.height) != 2) {
        usage();
        return 1;
      }
    } else if (!wcscmp(wargv[i], L"--fps") && i + 1 < argc) {
      vc.fps = _wtoi(wargv[++i]);
    } else if (!wcscmp(wargv[i], L"--bitrate") && i + 1 < argc) {
      vc.bitrate_kbps = _wtoi(wargv[++i]);
    } else if (!wcscmp(wargv[i], L"--preset") && i + 1 < argc) {
      vc.preset = _wtoi(wargv[++i]);
    } else if (!wcscmp(wargv[i], L"--synthetic")) {
      vc.synthetic = 1;
    } else if (!wcscmp(wargv[i], L"--monitor") && i + 1 < argc) {
      vc.output_index = _wtoi(wargv[++i]);
    } else if (!wcscmp(wargv[i], L"--no-ui")) {
      no_ui = 1;
    } else if (!wcscmp(wargv[i], L"--panel-snapshot") && i + 1 < argc) {
      wcsncpy(snapshot, wargv[++i], MAX_PATH - 1);
    } else if (!wcscmp(wargv[i], L"--verbose")) {
      log_set_level(LOG_DEBUG);
    } else {
      usage();
      return 1;
    }
  }

  // O exe e de janela (sem console). No terminal, ou nos modos de texto, usa o console.
  setup_console(no_ui || encode_test);
  setvbuf(stdout, NULL, _IONBF, 0);
  char log_path[1024];
  fs_join(log_path, sizeof(log_path), fs_app_dir(), "remoteplay.log");
  log_init(log_path);
  SetConsoleCtrlHandler(on_console_ctrl, TRUE);
  tune_process();
  config_load();
  if (vc.fps <= 0) vc.fps = config_fps_cap();

  if (encode_test) {
    if (vc.fps < 1 || vc.fps > 240 || vc.width < 64 || vc.height < 64 || vc.bitrate_kbps < 500) {
      usage();
      return 1;
    }
    int rc = run_encode_test(&vc, encode_test, out_path);
    log_close();
    return rc;
  }

  // Notebook hibrido: descobre antes de abrir a janela se a captura da tela
  // precisa que o processo rode na GPU integrada (o encode continua no NVENC).
  if (video_probe(0) == VIDEO_ERR_NEEDS_IGPU) {
    int code = hybrid_relaunch_power_saving();
    if (code >= 0) {
      log_close();
      return code;
    }
  }

  // Instancia unica: abrir de novo so traz a janela que ja existe para a frente.
  HANDLE instance = CreateMutexW(NULL, TRUE, L"Local\\remoteplay_instance");
  if (instance && GetLastError() == ERROR_ALREADY_EXISTS) {
    if (!no_ui) panel_focus_existing();
    LOGW("O remoteplay ja esta aberto.");
    return 0;
  }

  LOGI("remoteplay %s", RP_VERSION);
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

  server_config cfg = {
      .https_port = https_port,
      .http_port = http_port,
      .web_dir = web_dir_arg,
      .tls = &tls,
      .ni = &ni,
  };

  if (!no_ui) {
    // Servidor numa thread; a janela fica na thread principal.
    HANDLE srv = (HANDLE) _beginthreadex(NULL, 0, server_thread, &cfg, 0, NULL);
    panel_info pi = {&ni, https_port, http_port, tls.fingerprint, &s_stop};
    if (snapshot[0]) {
      Sleep(800);  // deixa o servidor abrir a porta (status "Pronto")
      if (panel_snapshot(&pi, snapshot, 1.5f) == 0) LOGI("Imagem do painel salva.");
    } else {
      panel_run(&pi);
    }
    InterlockedExchange(&s_stop, 1);
    WaitForSingleObject(srv, 5000);
    CloseHandle(srv);
    LOGI("Encerrando.");
    cert_free(&tls);
    log_close();
    return 0;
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

  int rc = server_run(&cfg, &s_stop);

  LOGI("Encerrando.");
  cert_free(&tls);
  log_close();
  return rc == 0 ? 0 : 1;
}
