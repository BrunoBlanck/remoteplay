#pragma once
#include "net/netinfo.h"

typedef struct {
  char *cert_pem;   // certificado (PEM), alocado
  char *key_pem;    // chave privada (PEM), alocada
  char fingerprint[100];  // SHA-256 do certificado, "AA:BB:..."
  int regenerated;  // 1 = foi gerado agora
} tls_identity;

// Carrega o certificado de %LOCALAPPDATA%\remoteplay ou gera um novo
// (ECDSA P-256, autoassinado) se nao existir, se force=1, ou se algum IP
// atual do PC nao estiver no SAN.
int cert_ensure(const net_info *ni, int force, tls_identity *out);
void cert_free(tls_identity *id);
