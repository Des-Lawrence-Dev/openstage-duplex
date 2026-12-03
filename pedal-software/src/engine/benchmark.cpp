#include "engine/benchmark.hpp"

#include <chrono>
#include <memory>

#include "dsp/dsp_util.hpp"
#include "neural/wavenet.hpp"

namespace pedal {

BenchResult benchmarkNeural(const AudioConfig& cfg, int channels, int layers, double seconds) {
  std::vector<int> dil;
  for (int i = 0; i < layers; ++i) dil.push_back(1 << (i % 9));
  auto model = std::make_shared<WaveNetModel>(WaveNetModel::makeDemo("crunch", channels, dil, 1));
  WaveNetRunner runner;
  runner.init(model);

  Lcg rng(9);
  std::vector<float> in(static_cast<size_t>(cfg.blockSize));
  for (auto& x : in) x = rng.uniform() * 0.3f;

  volatile float sink = 0.0f;  // keeps the optimiser from discarding the work
  double samples = 0.0;
  const auto t0 = std::chrono::steady_clock::now();
  double elapsed = 0.0;
  do {
    for (int rep = 0; rep < 16; ++rep)
      for (float x : in) sink = sink + runner.tick(x);
    samples += 16.0 * static_cast<double>(in.size());
    elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  } while (elapsed < seconds);

  BenchResult r;
  r.seconds = elapsed;
  r.samples = samples;
  r.channels = channels;
  r.layers = layers;
  r.costUnitsPerSec = model->macsPerSample() * samples / elapsed;
  return r;
}

ResourceProfile calibrate(const ResourceProfile& base, const BenchResult& r) {
  ResourceProfile p = base;
  p.peakMacsPerSec = r.costUnitsPerSec;
  p.illustrative = false;
  p.description = base.description + " (peak calibrated by benchmark)";
  return p;
}

}  // namespace pedal
