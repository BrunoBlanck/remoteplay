#pragma once
#include "net/netinfo.h"

#include <wchar.h>

// Janela principal do remoteplay no PC: endereco para digitar na TV,
// teto de FPS e o passo a passo de conexao. Desenhada com Direct2D.
typedef struct {
  const net_info *ni;
  int https_port;
  int http_port;            // 0 = sem redirecionamento HTTP
  const char *fingerprint;  // SHA-256 do certificado
  volatile long *stop;      // a janela fecha se virar 1 (ex.: Ctrl+C no console)
} panel_info;

// Cria a janela e roda o loop de mensagens ate ela ser fechada.
int panel_run(const panel_info *info);

// Desenha o painel num PNG, sem abrir janela (documentacao / conferencia visual).
int panel_snapshot(const panel_info *info, const wchar_t *png_path, float scale);

// Traz para a frente a janela de outra instancia ja aberta (instancia unica).
int panel_focus_existing(void);
