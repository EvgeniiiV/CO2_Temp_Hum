#include "log.h"

#include <stdarg.h>

void logPrintf(char level, const char *tag, const char *fmt, ...) {
  char msg[256];
  va_list args;
  va_start(args, fmt);
  vsnprintf(msg, sizeof(msg), fmt, args);
  va_end(args);

  const uint32_t ms = millis();
  Serial.printf("[%6lu.%03lu] %c %s: %s\n", (unsigned long)(ms / 1000), (unsigned long)(ms % 1000), level, tag,
                msg);
}
