#pragma once
#include "net/cert.h"
#include "net/netinfo.h"

typedef struct {
  int https_port;             // padrao 8443
  int http_port;              // padrao 8080 (so redireciona p/ HTTPS); 0 = desliga
  const char *web_dir;        // se != NULL, serve web/ do disco (desenvolvimento)
  const tls_identity *tls;
  const net_info *ni;
} server_config;

// Roda o loop do servidor ate *stop virar 1. Retorna 0 em saida normal.
int server_run(const server_config *cfg, volatile long *stop);

// Estado para o painel (leitura de qualquer thread).
enum { SERVER_STARTING = 0, SERVER_LISTENING = 1, SERVER_PORT_BUSY = -1 };
typedef struct {
  volatile long state;       // SERVER_*
  volatile long tv_clients;  // WebSockets abertos (TVs com a pagina aberta)
  char tv_addr[64];          // IP da ultima TV que conectou
} server_status;

const server_status *server_get_status(void);
