// Probe offset table logic, no Arduino dependencies (NVS part: probe_offsets_nvs.cpp).

#include "probe_offsets.h"

#include <string.h>

namespace probe_offsets {

static int find(const Table &t, uint64_t rom) {
  for (uint8_t i = 0; i < t.n; i++) {
    if (t.e[i].rom == rom) return i;
  }
  return -1;
}

float lookup(const Table &t, uint64_t rom) {
  const int i = rom ? find(t, rom) : -1;
  return i < 0 ? 0.0f : t.e[i].offsetC;
}

bool contains(const Table &t, uint64_t rom) { return rom && find(t, rom) >= 0; }

bool set(Table &t, uint64_t rom, float offsetC) {
  if (!rom) return false;
  const int i = find(t, rom);
  if (i >= 0 && t.e[i].offsetC == offsetC && i == 0) return false;
  if (i >= 0) {  // remove the old position
    memmove(&t.e[i], &t.e[i + 1], sizeof(Entry) * (t.n - i - 1));
    t.n--;
  }
  if (offsetC == 0.0f) return i >= 0;
  if (t.n == CAPACITY) t.n--;  // forget the least recently set probe
  memmove(&t.e[1], &t.e[0], sizeof(Entry) * t.n);
  t.e[0] = Entry{rom, offsetC};
  t.n++;
  return true;
}

}  // namespace probe_offsets
