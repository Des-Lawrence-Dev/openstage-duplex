#include "dsp/node.hpp"

#include <algorithm>

namespace pedal {

void Node::prepare(const AudioConfig& cfg) {
  cfg_ = cfg;
  params_.snap();
  onPrepare();
  dryLine_.init(std::max(latency(), 1));
  dryBuf_.assign(static_cast<size_t>(kMaxBlock), 0.0f);
  bypassMix_ = bypassTarget_ ? 1.0f : 0.0f;
  fadeStep_ = 1.0f / (0.005f * static_cast<float>(cfg.sampleRate));  // 5 ms bypass crossfade
  peak_ = 0.0f;
}

size_t Node::memoryBytes() const {
  return dryBuf_.size() * sizeof(float) + dryLine_.bytes() + stateBytes();
}

void Node::run(const float* const* ins, int nIns, float* out, int n) {
  params_.tick(n, cfg_.sampleRate);

  // Dry path (input 0), delayed to match this node's latency so bypass stays in time.
  const float* dry = nullptr;
  const int dryIn = crossLane() ? std::min(lane_, nIns - 1) : 0;
  if (nIns > 0 && ins[dryIn]) {
    dry = ins[dryIn];
    const int lat = latency();
    if (lat > 0) {
      for (int i = 0; i < n; ++i) {
        dryBuf_[static_cast<size_t>(i)] = dryLine_.read(lat);
        dryLine_.write(dry[i]);
      }
      dry = dryBuf_.data();
    }
  }

  const float target = bypassTarget_ ? 1.0f : 0.0f;
  if (bypassMix_ == 0.0f && target == 0.0f) {
    process(ins, nIns, out, n);
  } else if (bypassMix_ == 1.0f && target == 1.0f) {
    // Fully bypassed: skip the (possibly expensive) process() entirely.
    if (dry) std::copy(dry, dry + n, out);
    else std::fill(out, out + n, 0.0f);
  } else {
    process(ins, nIns, out, n);
    for (int i = 0; i < n; ++i) {
      if (bypassMix_ < target) bypassMix_ = std::min(target, bypassMix_ + fadeStep_);
      else if (bypassMix_ > target) bypassMix_ = std::max(target, bypassMix_ - fadeStep_);
      const float d = dry ? dry[i] : 0.0f;
      out[i] = out[i] * (1.0f - bypassMix_) + d * bypassMix_;
    }
  }

  float pk = 0.0f;
  for (int i = 0; i < n; ++i) pk = std::max(pk, std::fabs(out[i]));
  peak_ = pk;
}

}  // namespace pedal
