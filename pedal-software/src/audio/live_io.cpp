#include "audio/live_io.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace pedal {

std::string LiveMap::validate(int deviceIns, int deviceOuts) const {
  char b[200];
  for (int k = 0; k < kNumInputBuses; ++k)
    if (inMap[static_cast<size_t>(k)] < 0 || inMap[static_cast<size_t>(k)] > deviceIns) {
      std::snprintf(b, sizeof b, "input bus %d is mapped to device input %d but the device has %d inputs", k, inMap[static_cast<size_t>(k)], deviceIns);
      return b;
    }
  for (int k = 0; k < kNumOutputBuses; ++k)
    if (outMap[static_cast<size_t>(k)] < 0 || outMap[static_cast<size_t>(k)] > deviceOuts) {
      std::snprintf(b, sizeof b, "output bus %d is mapped to device output %d but the device has %d outputs", k, outMap[static_cast<size_t>(k)], deviceOuts);
      return b;
    }
  return "";
}

LiveIo::LiveIo(Pedal& pedal, AudioDevice& dev, const LiveMap& map) : pedal_(pedal), dev_(dev), map_(map) {
  sampleRate_ = pedal.config().sampleRate;
  for (auto& v : inBus_) v.assign(kMaxChunk, 0.0f);
  for (auto& v : outBus_) v.assign(kMaxChunk, 0.0f);
  for (size_t i = 0; i < inBus_.size(); ++i) inPtr_[i] = inBus_[i].data();
  for (size_t i = 0; i < outBus_.size(); ++i) outPtr_[i] = outBus_[i].data();
}

bool LiveIo::start(std::string* err) {
  if (running_) return true;
  const DeviceStatus& st = dev_.status();
  const std::string bad = map_.validate(st.inChannels, st.outChannels);
  if (!bad.empty()) {
    if (err) *err = bad;
    return false;
  }
  if (std::fabs(st.sampleRate - pedal_.config().sampleRate) > 0.5) {
    if (err) *err = "device runs at a different sample rate than the pedal";
    return false;
  }
  sampleRate_ = st.sampleRate;
  callbacks_ = frames_ = over_ = 0;
  maxLoad_ = avgLoad_ = 0.0;
  nonFinite_ = false;
  resetPeaks();
  if (!dev_.start([this](const float* const* in, int nIn, float* const* out, int nOut, int n) { process(in, nIn, out, nOut, n); }, err)) return false;
  running_ = true;
  return true;
}

void LiveIo::stop() {
  if (!running_) return;
  dev_.stop();
  running_ = false;
}

void LiveIo::resetPeaks() {
  peakIn_ = 0.0f;
  peakOut_ = 0.0f;
}

LiveStats LiveIo::stats() const {
  LiveStats s;
  s.callbacks = callbacks_;
  s.frames = frames_;
  s.overDeadline = over_;
  s.maxLoad = maxLoad_;
  s.avgLoad = avgLoad_;
  s.peakIn = peakIn_;
  s.peakOut = peakOut_;
  s.deviceXruns = dev_.xruns();
  s.nonFinite = nonFinite_;
  return s;
}

namespace {
inline void raiseMax(std::atomic<float>& a, float v) {
  float cur = a.load(std::memory_order_relaxed);
  while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}
}  // namespace

void LiveIo::process(const float* const* in, int nIn, float* const* out, int nOut, int frames) {
  using clock = std::chrono::steady_clock;
  const auto t0 = clock::now();
  if (hook_) hook_();

  for (int c = 0; c < nOut; ++c) std::fill(out[c], out[c] + frames, 0.0f);

  float pin = 0.0f, pout = 0.0f;
  bool bad = false;
  for (int pos = 0; pos < frames; pos += kMaxChunk) {
    const int n = std::min(kMaxChunk, frames - pos);
    for (int k = 0; k < kNumInputBuses; ++k) {
      const int ch = map_.inMap[static_cast<size_t>(k)];
      float* dst = inBus_[static_cast<size_t>(k)].data();
      if (ch >= 1 && ch <= nIn && in && in[ch - 1]) {
        const float* src = in[ch - 1] + pos;
        for (int i = 0; i < n; ++i) {
          dst[i] = src[i];
          pin = std::max(pin, std::fabs(src[i]));
        }
      } else {
        std::fill(dst, dst + n, 0.0f);
      }
    }
    pedal_.processBlock(inPtr_.data(), kNumInputBuses, outPtr_.data(), kNumOutputBuses, n);
    for (int k = 0; k < kNumOutputBuses; ++k) {
      const int ch = map_.outMap[static_cast<size_t>(k)];
      if (ch < 1 || ch > nOut) continue;
      float* dst = out[ch - 1] + pos;
      const float* src = outBus_[static_cast<size_t>(k)].data();
      for (int i = 0; i < n; ++i) {
        float v = src[i];
        if (!std::isfinite(v)) {  // never send NaN/inf to a speaker
          v = 0.0f;
          bad = true;
        }
        dst[i] += v;
      }
    }
  }
  for (int k = 0; k < nOut; ++k)
    for (int i = 0; i < frames; ++i) pout = std::max(pout, std::fabs(out[k][i]));

  raiseMax(peakIn_, pin);
  raiseMax(peakOut_, pout);
  if (bad) nonFinite_.store(true, std::memory_order_relaxed);

  const double dt = std::chrono::duration<double>(clock::now() - t0).count();
  const double load = dt / (static_cast<double>(frames) / sampleRate_);
  if (load > maxLoad_.load(std::memory_order_relaxed)) maxLoad_.store(load, std::memory_order_relaxed);
  avgLoad_.store(avgLoad_.load(std::memory_order_relaxed) * 0.98 + load * 0.02, std::memory_order_relaxed);
  if (load > 1.0) over_.fetch_add(1, std::memory_order_relaxed);
  callbacks_.fetch_add(1, std::memory_order_relaxed);
  frames_.fetch_add(static_cast<uint64_t>(frames), std::memory_order_relaxed);
}

}  // namespace pedal
