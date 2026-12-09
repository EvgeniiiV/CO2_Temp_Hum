#include "calib_core.h"

#include <math.h>

namespace calib {

Stats stats(const uint16_t *v, size_t n) {
  Stats s;
  if (!v || n == 0) return s;
  // Two passes in double: n <= ~130, precision matters more than speed here.
  double sum = 0;
  for (size_t i = 0; i < n; i++) sum += v[i];
  const double mean = sum / n;
  double sq = 0;
  for (size_t i = 0; i < n; i++) sq += (v[i] - mean) * (v[i] - mean);
  s.n = (uint16_t)n;
  s.mean = (float)mean;
  s.std = (float)sqrt(sq / n);
  return s;
}

const char *blockName(Block b) {
  switch (b) {
    case Block::None: return "none";
    case Block::Busy: return "busy";
    case Block::Sensor: return "sensor";
    case Block::Run: return "run";
    case Block::FewSamples: return "samples";
    case Block::Unstable: return "unstable";
  }
  return "none";
}

Block readiness(bool sensorOk, bool busy, uint32_t runS, const Stats &s, uint32_t windowS, float maxStd) {
  if (busy) return Block::Busy;
  if (!sensorOk) return Block::Sensor;
  if (runS < MIN_RUN_S) return Block::Run;
  if (s.n < minSamples(windowS) || s.n < 2) return Block::FewSamples;
  if (!(s.std <= maxStd)) return Block::Unstable;
  return Block::None;
}

}  // namespace calib
