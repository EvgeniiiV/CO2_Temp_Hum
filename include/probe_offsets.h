#pragma once

// Probe offsets keyed by the probe's ROM code, so a probe keeps its offset in any socket
// (probes are plugged in through connectors and are easily swapped).
// The table logic is pure (unit-testable natively); load/save use NVS.

#include <stddef.h>
#include <stdint.h>

namespace probe_offsets {

constexpr size_t CAPACITY = 8;  // probes remembered; the least recently set is forgotten first

struct Entry {
  uint64_t rom;
  float offsetC;
};

struct Table {
  Entry e[CAPACITY];  // most recently set first
  uint8_t n = 0;
};

// Offset of the probe, 0 if unknown.
float lookup(const Table &t, uint64_t rom);
bool contains(const Table &t, uint64_t rom);
// Remember the offset (moves the probe to the front); offset 0 forgets the probe.
// rom 0 (no probe) is ignored. Returns true if the table changed.
bool set(Table &t, uint64_t rom, float offsetC);

Table load();
bool save(const Table &t);

}  // namespace probe_offsets
