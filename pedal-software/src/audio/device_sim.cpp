#include "audio/device_sim.hpp"

#include <chrono>
#include <cmath>

#include "audio/offline.hpp"

namespace pedal {

bool SimDevice::open(const DeviceOpen& o, std::string* err) {
  if (o.sampleRate < 8000 || o.bufferFrames < 8 || o.bufferFrames > 8192) {
    if (err) *err = "sim device: bad sample rate or buffer size";
    return false;
  }
  st_.name = "Simulated sound card";
  st_.inChannels = opt_.inChannels;
  st_.outChannels = opt_.outChannels;
  st_.sampleRate = o.sampleRate;
  st_.bufferFrames = o.bufferFrames;
  st_.inLatencyFrames = st_.outLatencyFrames = o.bufferFrames;
  const double secs = opt_.seconds > 0 ? opt_.seconds : 10.0;  // the source loops
  if (opt_.riff) {
    source_ = synthPluckRiff(o.sampleRate, secs);
  } else {
    source_.resize(static_cast<size_t>(secs * o.sampleRate));
    for (size_t i = 0; i < source_.size(); ++i) source_[i] = 0.5f * std::sin(6.283185307f * 440.0f * static_cast<float>(i) / static_cast<float>(o.sampleRate));
  }
  for (auto& v : source_) v *= static_cast<float>(opt_.inputLevel);
  cap_.assign(static_cast<size_t>(opt_.outChannels), {});
  for (auto& c : cap_) c.reserve(opt_.captureFrames);
  return true;
}

bool SimDevice::start(AudioCallback cb, std::string* err) {
  if (st_.bufferFrames == 0) {
    if (err) *err = "sim device: open() first";
    return false;
  }
  if (th_.joinable()) {
    if (err) *err = "sim device: already running";
    return false;
  }
  cb_ = std::move(cb);
  stopFlag_ = false;
  done_ = false;
  th_ = std::thread([this] { run(); });
  return true;
}

void SimDevice::stop() {
  stopFlag_ = true;
  if (th_.joinable()) th_.join();
}

void SimDevice::run() {
  using clock = std::chrono::steady_clock;
  const int n = st_.bufferFrames;
  const int nIn = st_.inChannels, nOut = st_.outChannels;
  std::vector<std::vector<float>> in(static_cast<size_t>(nIn), std::vector<float>(static_cast<size_t>(n), 0.0f));
  std::vector<std::vector<float>> out(static_cast<size_t>(nOut), std::vector<float>(static_cast<size_t>(n), 0.0f));
  std::vector<const float*> ip(static_cast<size_t>(nIn));
  std::vector<float*> op(static_cast<size_t>(nOut));
  for (int c = 0; c < nIn; ++c) ip[static_cast<size_t>(c)] = in[static_cast<size_t>(c)].data();
  for (int c = 0; c < nOut; ++c) op[static_cast<size_t>(c)] = out[static_cast<size_t>(c)].data();

  const auto period = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(static_cast<double>(n) / st_.sampleRate));
  auto next = clock::now();
  const size_t total = opt_.seconds > 0 ? static_cast<size_t>(opt_.seconds * st_.sampleRate) : 0;
  size_t pos = 0;
  uint64_t block = 0;
  while (!stopFlag_) {
    if (total && pos >= total) break;
    for (int i = 0; i < n; ++i) in[0][static_cast<size_t>(i)] = source_[(pos + static_cast<size_t>(i)) % source_.size()];
    for (int c = 0; c < nOut; ++c) std::fill(out[static_cast<size_t>(c)].begin(), out[static_cast<size_t>(c)].end(), 0.0f);
    if (static_cast<int64_t>(block) == opt_.stallAtBlock && opt_.stallMs > 0)
      std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(opt_.stallMs));
    cb_(ip.data(), nIn, op.data(), nOut, n);
    for (int c = 0; c < nOut; ++c) {
      auto& cap = cap_[static_cast<size_t>(c)];
      if (cap.size() < opt_.captureFrames) cap.insert(cap.end(), out[static_cast<size_t>(c)].begin(), out[static_cast<size_t>(c)].end());
    }
    pos += static_cast<size_t>(n);
    ++block;
    blocks_ = block;
    if (opt_.realtime) {
      next += period;
      const auto now = clock::now();
      if (now > next + period) {  // we fell more than a block behind: that is a dropout
        ++xruns_;
        next = now;
      } else {
        std::this_thread::sleep_until(next);
      }
    }
  }
  done_ = true;
}

}  // namespace pedal
