#pragma once
// A software sound card. It runs the callback on its own thread, paced by the wall clock like real
// hardware (realtime = true) or as fast as possible (realtime = false, for tests). Input channel 1
// carries a synthetic riff or a sine; every output block is captured for inspection.

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

#include "audio/device.hpp"

namespace pedal {

struct SimOptions {
  int inChannels = 4, outChannels = 4;  // like a UMC404HD
  bool realtime = true;
  bool riff = true;               // input 1 plays the plucked-string riff; false = 440 Hz sine
  double seconds = 0.0;           // stop by itself after this long (0 = until stop())
  double inputLevel = 1.0;
  // Fault injection: block number `stallAtBlock` sleeps `stallMs` inside the clock, as if the driver was late.
  int64_t stallAtBlock = -1;
  double stallMs = 0.0;
  size_t captureFrames = 0;       // frames of every output channel to keep (0 = none)
};

class SimDevice : public AudioDevice {
 public:
  explicit SimDevice(const SimOptions& o = SimOptions()) : opt_(o) {}
  ~SimDevice() override { stop(); }
  bool open(const DeviceOpen& o, std::string* err) override;
  bool start(AudioCallback cb, std::string* err) override;
  void stop() override;
  const DeviceStatus& status() const override { return st_; }
  uint64_t xruns() const override { return xruns_.load(); }

  bool finished() const { return done_.load(); }
  uint64_t blocksRun() const { return blocks_.load(); }
  const std::vector<std::vector<float>>& captured() const { return cap_; }  // read only after stop()/finished()

 private:
  void run();
  SimOptions opt_;
  DeviceStatus st_;
  AudioCallback cb_;
  std::thread th_;
  std::atomic<bool> stopFlag_{false}, done_{false};
  std::atomic<uint64_t> xruns_{0}, blocks_{0};
  std::vector<std::vector<float>> cap_;
  std::vector<float> source_;
};

}  // namespace pedal
