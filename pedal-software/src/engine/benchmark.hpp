#pragma once
// Throughput calibration. Runs a representative neural workload for a short
// time and reports how many cost-model units (MAC equivalents) per second this
// machine really delivers. Use it on the actual compute cartridge to turn an
// illustrative ResourceProfile into a calibrated one.

#include "core/types.hpp"
#include "engine/budget.hpp"

namespace pedal {

struct BenchResult {
  double costUnitsPerSec = 0.0;  // achieved throughput in cost-model units per second
  double seconds = 0.0;
  double samples = 0.0;
  int channels = 0, layers = 0;
};

// Single-thread, cache-warm throughput of the WaveNet-lite runner. `seconds` is the wall time to spend.
BenchResult benchmarkNeural(const AudioConfig& cfg, int channels = 16, int layers = 10, double seconds = 1.0);

// Same profile with peak throughput replaced by the measured figure (marked calibrated).
ResourceProfile calibrate(const ResourceProfile& base, const BenchResult& r);

}  // namespace pedal
