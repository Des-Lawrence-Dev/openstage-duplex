#pragma once
// Audio link between the pedal engine and a host computer (USB audio).
//
// Each "tap" is one logical channel pair crossing the link: the pedal SENDS a
// signal to the host and the host RETURNS a processed (or independent) signal.
// The engine side is lock-free; the host side is driven by the USB audio
// driver on hardware, or by a simulator in tools and tests.
//
// Round-trip latency is fixed and known so the graph can delay-compensate any
// parallel path (see Graph::compile). If the host disappears, host_insert
// nodes fall back to a latency-matched dry signal: the pedal never goes silent.

#include <atomic>
#include <functional>
#include <vector>

#include "core/spsc_queue.hpp"
#include "core/types.hpp"

namespace pedal {

class HostLink {
 public:
  static constexpr int kMaxTaps = 8;

  // Sets tap count and round-trip latency. Not real-time safe; call before audio runs.
  void configure(int roundTripSamples, int blockSize);
  int roundTrip() const { return roundTrip_; }

  // Nodes declare which taps they use (control thread, at graph build).
  void claim(int tap, bool sends, bool returns);

  // Host presence. active() is what nodes check each block.
  void setAlive(bool a) { alive_.store(a, std::memory_order_release); }
  void setEnabled(bool e) { enabled_.store(e, std::memory_order_release); }
  bool alive() const { return alive_.load(std::memory_order_acquire); }
  bool active() const { return alive() && enabled_.load(std::memory_order_acquire); }

  // Ask the audio thread to re-trim the return FIFO to exactly one round trip.
  void requestResync() { resync_.store(true, std::memory_order_release); }

  // --- audio thread ---
  void send(int tap, const float* x, int n);
  // Returns true when n samples were delivered; false = underrun (y is zeroed).
  bool receive(int tap, float* y, int n);

  // --- host side (USB driver, or simulator) ---
  size_t hostRead(int tap, float* x, size_t n);
  size_t hostWrite(int tap, const float* y, size_t n);

  // Simulator: for every claimed tap, consume n sent samples, call the
  // processor, and queue n returned samples.
  using SimProcessor = std::function<void(int tap, const float* sent, float* ret, int n)>;
  void pumpSimulated(int n, const SimProcessor& proc);

  // Fixed memory held by the audio FIFOs (all taps, both directions).
  static constexpr size_t memoryBytes() { return kMaxTaps * 2 * 32768 * sizeof(float); }

  uint32_t underruns() const { return underruns_.load(std::memory_order_relaxed); }
  uint32_t overruns() const { return overruns_.load(std::memory_order_relaxed); }

 private:
  struct Tap {
    FloatFifo toHost{32768};
    FloatFifo fromHost{32768};
    bool sends = false, returns = false;
  };
  Tap taps_[kMaxTaps];
  int roundTrip_ = 192;
  std::atomic<bool> alive_{false};
  std::atomic<bool> enabled_{true};
  std::atomic<bool> resync_{false};
  std::atomic<uint32_t> underruns_{0};
  std::atomic<uint32_t> overruns_{0};
};

}  // namespace pedal
