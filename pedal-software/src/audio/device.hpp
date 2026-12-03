#pragma once
// Live audio I/O. An AudioDevice is one duplex sound card (or a simulated one) that calls back on
// its own real-time thread with a block of input and expects a block of output.
//
// Backends
//   CoreAudio   macOS (device_coreaudio.cpp, built only on Apple platforms)
//   Sim         a software "sound card" with a real-time or fast clock (device_sim.cpp); used by the
//               tests and by `pedal_live --sim` to exercise the whole live path with no hardware
//   ALSA        Linux (device_alsa.cpp, built when libasound is present; tested only against a fake libasound)
//
// The callback runs on the device's audio thread. It must not allocate, lock, or block.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pedal {

struct DeviceInfo {
  std::string id;    // backend-specific identifier
  std::string name;  // human-readable
  int inputs = 0;
  int outputs = 0;
  double rate = 0.0;  // current nominal sample rate
  bool isDefaultIn = false, isDefaultOut = false;
};

struct DeviceOpen {
  std::string match;         // case-insensitive substring of the device name; empty = system default
  double sampleRate = 48000.0;
  int bufferFrames = 64;     // requested; the driver may choose another, see status()
};

struct DeviceStatus {
  std::string name;
  int inChannels = 0, outChannels = 0;
  double sampleRate = 0.0;
  int bufferFrames = 0;
  int inLatencyFrames = 0;   // device + safety offset + one buffer (input side)
  int outLatencyFrames = 0;  // same, output side
};

// Block in/out are non-interleaved: nIn / nOut channel pointers of `frames` samples each.
using AudioCallback = std::function<void(const float* const* in, int nIn, float* const* out, int nOut, int frames)>;

class AudioDevice {
 public:
  virtual ~AudioDevice() = default;
  virtual bool open(const DeviceOpen& o, std::string* err) = 0;
  virtual bool start(AudioCallback cb, std::string* err) = 0;
  virtual void stop() = 0;  // safe to call twice; waits until the callback is no longer running
  virtual const DeviceStatus& status() const = 0;
  virtual uint64_t xruns() const { return 0; }  // driver-reported overloads / dropouts
};

// Platform backend: CoreAudio on macOS, nullptr elsewhere.
std::unique_ptr<AudioDevice> createPlatformDevice();
std::vector<DeviceInfo> listPlatformDevices();
const char* platformBackendName();  // "CoreAudio" or "none"

}  // namespace pedal
