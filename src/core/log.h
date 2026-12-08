#pragma once

enum { LOG_DEBUG = 0, LOG_INFO = 1, LOG_WARN = 2, LOG_ERROR = 3 };

// Abre o arquivo de log (UTF-8). path pode ser NULL (so console).
void log_init(const char *path_utf8);
void log_close(void);
void log_set_level(int min_level);  // padrao LOG_INFO
void log_msg(int level, const char *fmt, ...);

#define LOGD(...) log_msg(LOG_DEBUG, __VA_ARGS__)
#define LOGI(...) log_msg(LOG_INFO, __VA_ARGS__)
#define LOGW(...) log_msg(LOG_WARN, __VA_ARGS__)
#define LOGE(...) log_msg(LOG_ERROR, __VA_ARGS__)
