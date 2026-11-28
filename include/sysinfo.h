#pragma once

#include <esp_system.h>

inline const char *resetReasonName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "other watchdog";
    case ESP_RST_BROWNOUT: return "brown-out";
    case ESP_RST_EXT: return "external pin";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    default: return "other";
  }
}
