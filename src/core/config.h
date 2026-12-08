#pragma once

// Configuracao persistente em %LOCALAPPDATA%\remoteplay\config.ini.
// Leitura/escrita seguras entre threads (o painel grava, o video le).

#define CONFIG_FPS_DEFAULT 60

void config_load(void);
// Teto de quadros por segundo do stream: o video nunca passa deste valor.
int config_fps_cap(void);
void config_set_fps_cap(int fps);  // grava no arquivo na hora
