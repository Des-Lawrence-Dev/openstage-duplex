#include "audio/offline.hpp"

#include <algorithm>
#include <cmath>

#include "dsp/dsp_util.hpp"

namespace pedal {

RenderResult renderOffline(Pedal& pedal, const std::vector<std::vector<float>>& in, double tailSeconds,
                           const std::function<void(size_t)>& perBlock) {
  RenderResult r;
  const size_t inFrames = in.empty() ? 0 : in[0].size();
  const size_t total = inFrames + static_cast<size_t>(std::max(0.0, tailSeconds) * pedal.config().sampleRate);
  const int block = pedal.config().blockSize;
  r.out.assign(2, std::vector<float>(total, 0.0f));

  std::vector<float> a(static_cast<size_t>(block)), b(static_cast<size_t>(block));
  std::vector<std::vector<float>> outs(static_cast<size_t>(kNumOutputBuses), std::vector<float>(static_cast<size_t>(block)));
  std::vector<float*> outp(static_cast<size_t>(kNumOutputBuses));
  for (size_t i = 0; i < outp.size(); ++i) outp[i] = outs[i].data();

  for (size_t pos = 0; pos < total; pos += static_cast<size_t>(block)) {
    const int n = static_cast<int>(std::min<size_t>(static_cast<size_t>(block), total - pos));
    if (perBlock) perBlock(pos);
    for (int i = 0; i < n; ++i) {
      const size_t k = pos + static_cast<size_t>(i);
      a[static_cast<size_t>(i)] = (!in.empty() && k < inFrames) ? in[0][k] : 0.0f;
      b[static_cast<size_t>(i)] = (in.size() > 1 && k < inFrames) ? in[1][k] : 0.0f;
    }
    const float* ins[2] = {a.data(), b.data()};
    pedal.processBlock(ins, 2, outp.data(), kNumOutputBuses, n);
    for (int i = 0; i < n; ++i) {
      for (int c = 0; c < 2; ++c) {
        const float v = outs[static_cast<size_t>(c)][static_cast<size_t>(i)];
        if (!std::isfinite(v)) r.finite = false;
        r.out[static_cast<size_t>(c)][pos + static_cast<size_t>(i)] = v;
        r.peak = std::max<double>(r.peak, std::fabs(v));
        if (std::fabs(v) >= 0.9999f) ++r.clippedSamples;
      }
    }
  }
  return r;
}

std::vector<float> synthPluckRiff(double sr, double seconds) {
  const size_t total = static_cast<size_t>(seconds * sr);
  std::vector<float> out(total, 0.0f);
  // E minor riff, low to high: E2 G2 A2 B2 D3 E3 D3 B2 (semitones above E2: 0 3 5 7 10 12 10 7)
  const int steps[] = {0, 3, 5, 7, 10, 12, 10, 7};
  const double spacing = 0.32;  // seconds between plucks
  Lcg rng(7);
  for (size_t n = 0;; ++n) {
    const size_t start = static_cast<size_t>(static_cast<double>(n) * spacing * sr);
    if (start >= total) break;
    const double f = 82.41 * std::pow(2.0, steps[n % 8] / 12.0);
    const size_t len = std::max<size_t>(8, static_cast<size_t>(sr / f));
    std::vector<float> line(len);
    for (auto& x : line) x = rng.uniform();  // noise burst, in [-1, 1)
    float prev = 0.0f;
    for (size_t i = start; i < total && i < start + static_cast<size_t>(1.6 * sr); ++i) {
      const size_t j = (i - start) % len;
      const float cur = line[j];
      line[j] = 0.4985f * (cur + prev);  // averaging filter with a touch of loss
      prev = cur;
      out[i] += cur * 0.35f;
    }
  }
  return out;
}

}  // namespace pedal
