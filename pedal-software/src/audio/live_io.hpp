#pragma once
// LiveIo connects a Pedal to an AudioDevice. It maps the device's physical channels onto the pedal's
// logical buses, runs Pedal::processBlock on the device's audio thread, and keeps timing statistics.
//
// Channel numbers are 1-based device channels; 0 means "not connected".
//   inMap[k]   device input channel feeding pedal input bus k   (in1 in2 usb_in_1..4)
//   outMap[k]  device output channel fed by pedal output bus k  (main_l main_r usb_out_1..4 phones_l phones_r)
// Several buses may feed the same device channel (their signals are summed).

#include <array>
#include <atomic>
#include <functional>
#include <string>

#include "audio/device.hpp"
#include "control/pedal.hpp"

namespace pedal {

struct LiveMap {
  std::array<int, kNumInputBuses> inMap{{1, 2, 0, 0, 0, 0}};
  std::array<int, kNumOutputBuses> outMap{{1, 2, 0, 0, 0, 0, 0, 0}};
  // Returns an error message, or "" if every mapped channel exists on the device.
  std::string validate(int deviceIns, int deviceOuts) const;
};

struct LiveStats {
  uint64_t callbacks = 0;
  uint64_t frames = 0;
  uint64_t overDeadline = 0;   // callbacks that took longer than the block they had to fill
  double maxLoad = 0.0;        // worst callback time / block time
  double avgLoad = 0.0;        // smoothed
  float peakIn = 0.0f, peakOut = 0.0f;  // since the last call to resetPeaks()
  uint64_t deviceXruns = 0;
  bool nonFinite = false;      // a NaN or inf reached the device output (it was replaced with silence)
};

class LiveIo {
 public:
  LiveIo(Pedal& pedal, AudioDevice& dev, const LiveMap& map = LiveMap());
  ~LiveIo() { stop(); }
  LiveIo(const LiveIo&) = delete;
  LiveIo& operator=(const LiveIo&) = delete;

  // The device must already be open() with the pedal's sample rate.
  bool start(std::string* err);
  void stop();
  bool running() const { return running_; }

  LiveStats stats() const;
  void resetPeaks();

  // Test hook: runs inside the timed part of every callback (used to simulate a slow callback). Set before start().
  void setTestHook(std::function<void()> h) { hook_ = std::move(h); }

  // The audio-thread entry point. Public so tests can call it without a device.
  void process(const float* const* in, int nIn, float* const* out, int nOut, int frames);

 private:
  static constexpr int kMaxChunk = 4096;
  Pedal& pedal_;
  AudioDevice& dev_;
  LiveMap map_;
  std::function<void()> hook_;
  bool running_ = false;
  double sampleRate_ = 48000.0;

  std::array<std::vector<float>, kNumInputBuses> inBus_;
  std::array<std::vector<float>, kNumOutputBuses> outBus_;
  std::array<const float*, kNumInputBuses> inPtr_{};
  std::array<float*, kNumOutputBuses> outPtr_{};

  std::atomic<uint64_t> callbacks_{0}, frames_{0}, over_{0};
  std::atomic<double> maxLoad_{0.0}, avgLoad_{0.0};
  std::atomic<float> peakIn_{0.0f}, peakOut_{0.0f};
  std::atomic<bool> nonFinite_{false};
};

}  // namespace pedal
