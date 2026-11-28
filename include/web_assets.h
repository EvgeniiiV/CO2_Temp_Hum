#pragma once

// Web UI files embedded in the firmware (gzip). The table is generated at build time
// by scripts/embed_web.py from the web/ directory into src/web_assets.cpp.

#include <stddef.h>
#include <stdint.h>

struct WebAsset {
  const char *path;  // "/index.html"
  const char *mime;
  const uint8_t *gz;
  size_t gzLen;
  const char *etag;  // quoted strong ETag, hash of the uncompressed content
};

extern const WebAsset WEB_ASSETS[];
extern const size_t WEB_ASSETS_COUNT;
