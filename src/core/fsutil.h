#pragma once
#include <stddef.h>
#include <stdio.h>

// Todos os caminhos sao UTF-8 (convertidos para UTF-16 nas chamadas do Windows).

// Pasta de dados do app: %LOCALAPPDATA%\remoteplay (criada se nao existir).
const char *fs_app_dir(void);

FILE *fs_fopen(const char *path_utf8, const char *mode);

// Le o arquivo inteiro (com um '\0' extra no fim). Libere com free().
char *fs_read_all(const char *path_utf8, size_t *len_out);

int fs_write_all(const char *path_utf8, const void *data, size_t len);

// Junta dir + "\\" + name em out.
void fs_join(char *out, size_t cap, const char *dir, const char *name);
