#pragma once
#include <stddef.h>

// Arquivos de web/ embutidos no exe (gerado em build/generated/web_assets.c).
typedef struct {
  const char *path;           // ex.: "/index.html"
  const char *mime;           // Content-Type
  const unsigned char *data;  // bytes (com um 0 extra no fim)
  size_t size;                // tamanho real, sem o 0 extra
} web_asset;

extern const web_asset WEB_ASSETS[];  // termina com path == NULL
