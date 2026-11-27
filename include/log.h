#pragma once

// Minimal levelled logging to Serial: "[  12.345] I main: message".

#include <Arduino.h>

#include "config.h"

#define LOG_LVL_ERROR 0
#define LOG_LVL_WARN 1
#define LOG_LVL_INFO 2
#define LOG_LVL_DEBUG 3

void logPrintf(char level, const char *tag, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

#define LOGE(tag, ...) \
  do { if (LOG_LEVEL >= LOG_LVL_ERROR) logPrintf('E', tag, __VA_ARGS__); } while (0)
#define LOGW(tag, ...) \
  do { if (LOG_LEVEL >= LOG_LVL_WARN) logPrintf('W', tag, __VA_ARGS__); } while (0)
#define LOGI(tag, ...) \
  do { if (LOG_LEVEL >= LOG_LVL_INFO) logPrintf('I', tag, __VA_ARGS__); } while (0)
#define LOGD(tag, ...) \
  do { if (LOG_LEVEL >= LOG_LVL_DEBUG) logPrintf('D', tag, __VA_ARGS__); } while (0)
