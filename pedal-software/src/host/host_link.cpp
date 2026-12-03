#include "host/host_link.hpp"

#include <algorithm>

namespace pedal {

void HostLink::configure(int roundTripSamples, int blockSize) {
  // The host cannot return audio sooner than one block after it was sent.
  roundTrip_ = std::max(roundTripSamples, blockSize);
  for (auto& t : taps_) {
    std::vector<float> scratch(t.fromHost.available());
    t.fromHost.read(scratch.data(), scratch.size());
    t.toHost.read(scratch.data(), t.toHost.available() > scratch.size() ? scratch.size() : t.toHost.available());
    t.fromHost.write(nullptr, static_cast<size_t>(roundTrip_));  // prefill one round trip of silence
  }
}

void HostLink::claim(int tap, bool sends, bool returns) {
  if (tap < 0 || tap >= kMaxTaps) return;
  taps_[tap].sends = taps_[tap].sends || sends;
  taps_[tap].returns = taps_[tap].returns || returns;
}

void HostLink::send(int tap, const float* x, int n) {
  if (tap < 0 || tap >= kMaxTaps) return;
  if (taps_[tap].toHost.write(x, static_cast<size_t>(n)) < static_cast<size_t>(n))
    overruns_.fetch_add(1, std::memory_order_relaxed);
}

bool HostLink::receive(int tap, float* y, int n) {
  if (tap < 0 || tap >= kMaxTaps) {
    std::fill(y, y + n, 0.0f);
    return false;
  }
  Tap& t = taps_[tap];
  if (resync_.exchange(false, std::memory_order_acq_rel)) t.fromHost.discardOldest(static_cast<size_t>(roundTrip_));
  if (t.fromHost.available() < static_cast<size_t>(n)) {
    std::fill(y, y + n, 0.0f);
    underruns_.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  t.fromHost.read(y, static_cast<size_t>(n));
  return true;
}

size_t HostLink::hostRead(int tap, float* x, size_t n) {
  return (tap < 0 || tap >= kMaxTaps) ? 0 : taps_[tap].toHost.read(x, n);
}

size_t HostLink::hostWrite(int tap, const float* y, size_t n) {
  return (tap < 0 || tap >= kMaxTaps) ? 0 : taps_[tap].fromHost.write(y, n);
}

void HostLink::pumpSimulated(int n, const SimProcessor& proc) {
  std::vector<float> sent(static_cast<size_t>(n)), ret(static_cast<size_t>(n));
  for (int tap = 0; tap < kMaxTaps; ++tap) {
    Tap& t = taps_[tap];
    if (!t.sends && !t.returns) continue;
    std::fill(sent.begin(), sent.end(), 0.0f);
    if (t.sends) t.toHost.read(sent.data(), static_cast<size_t>(n));
    std::fill(ret.begin(), ret.end(), 0.0f);
    proc(tap, sent.data(), ret.data(), n);
    if (t.returns) t.fromHost.write(ret.data(), static_cast<size_t>(n));
  }
}

}  // namespace pedal
