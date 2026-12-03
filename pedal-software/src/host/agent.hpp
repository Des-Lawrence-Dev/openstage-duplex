#pragma once
// Host agent: the program that sits next to a DAW (or stands in for one) and speaks the control-plane
// protocol (contracts/host-protocol.md) to the pedal over TCP. Adapters decide where the host side comes from:
//   SimAdapter   a fake DAW (transport, tracks, markers) for testing the whole link with no software
//   MidiAdapter  any DAW that can send/receive MIDI: MIDI clock/start/stop/SPP/program change in,
//                MMC / program change / CC out. Works with MainStage, Logic, Ableton, Reaper, ... with no plugin.
// A native plugin or script per DAW (richer track names and levels) is not written yet.
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/json.hpp"

namespace pedal {

class AgentAdapter {
 public:
  virtual ~AgentAdapter() = default;
  virtual std::string name() const = 0;
  // Called often (every few ms). Append messages for the pedal (transport, tracks, program, marker, ...).
  virtual void poll(double nowMs, std::vector<Json>& toPedal) = 0;
  // The pedal asked the host to do something: {t:transport|program|track|param, op, ...}.
  virtual void fromPedal(const Json& msg) = 0;
};

// ---- MIDI standards mapping ------------------------------------------------------------------------------

// Follows MIDI clock (24 per quarter note), Start/Continue/Stop, Song Position Pointer and program change.
class MidiClockTracker {
 public:
  explicit MidiClockTracker(int beatsPerBar = 4) : beatsPerBar_(beatsPerBar < 1 ? 4 : beatsPerBar) {}
  void feed(const uint8_t* data, size_t n, double nowMs);
  bool playing() const { return playing_; }
  double bpm() const { return bpm_; }
  double posBeats() const { return clocks_ / 24.0; }
  int bar() const { return static_cast<int>(posBeats() / beatsPerBar_) + 1; }
  int beat() const { return static_cast<int>(posBeats()) % beatsPerBar_ + 1; }
  // Program changes seen since the last call (0-based).
  std::vector<int> takePrograms() { std::vector<int> v; v.swap(programs_); return v; }
  // Clocks silent for this long while "playing" => treat as stopped.
  void tick(double nowMs, double clockTimeoutMs = 1000.0);

 private:
  int beatsPerBar_;
  bool playing_ = false;
  double bpm_ = 0.0, clocks_ = 0.0, lastClockMs_ = -1.0;
  int status_ = 0, have_ = 0, need_ = 0;
  uint8_t d_[2] = {0, 0};
  bool sysex_ = false;
  std::vector<int> programs_;
};

struct MidiAdapterOptions {
  int channel = 1;        // channel used for program change out (1..16)
  int beatsPerBar = 4;
  int mmcDevice = 127;    // MMC device id (127 = all)
};

class MidiAdapter : public AgentAdapter {
 public:
  using Sink = std::function<void(const std::vector<uint8_t>&)>;
  MidiAdapter(MidiAdapterOptions o, Sink out) : opt_(o), tracker_(o.beatsPerBar), out_(std::move(out)) {}
  std::string name() const override { return "midi"; }
  void feed(const uint8_t* d, size_t n, double nowMs) { tracker_.feed(d, n, nowMs); }
  void poll(double nowMs, std::vector<Json>& toPedal) override;
  void fromPedal(const Json& msg) override;
  const MidiClockTracker& tracker() const { return tracker_; }

 private:
  void emit(const Json& m);
  MidiAdapterOptions opt_;
  MidiClockTracker tracker_;
  Sink out_;
  bool sentFirst_ = false, lastPlaying_ = false;
  int lastBar_ = -1, lastBeat_ = -1;
  double lastBpm_ = -1.0;
  int program_ = 0;
};

// Track-control mapping used by MidiAdapter (documented in host-protocol.md): MIDI channel = track number (1..16),
// CC 80 = mute, 81 = solo, 82 = arm (value 127). `param` targets "cc.<n>" or "ch<c>.cc.<n>", value 0..1 -> 0..127.

// ---- fake DAW ---------------------------------------------------------------------------------------------

class SimAdapter : public AgentAdapter {
 public:
  SimAdapter();
  std::string name() const override { return "sim"; }
  void poll(double nowMs, std::vector<Json>& toPedal) override;
  void fromPedal(const Json& msg) override;
  bool playing() const { return playing_; }
  int program() const { return program_; }
  const std::vector<std::string>& log() const { return log_; }  // received pedal->host ops, "type:op"

 private:
  bool playing_ = false, dirty_ = true, tracksDirty_ = true;
  double bpm_ = 120.0, pos_ = 0.0, lastMs_ = -1.0, lastSent_ = -1000.0;
  int program_ = 0, lastMarkerBar_ = 0;
  std::vector<std::string> trackState_;
  std::vector<std::string> log_;
  std::deque<Json> extra_;
};

// ---- the agent --------------------------------------------------------------------------------------------

struct AgentOptions {
  std::string host = "127.0.0.1";
  int port = 0;
  std::string token;
  double heartbeatMs = 500.0;
  double retryMinMs = 250.0, retryMaxMs = 5000.0;
};

class HostAgent {
 public:
  HostAgent(AgentOptions o, std::shared_ptr<AgentAdapter> a) : opt_(std::move(o)), adapter_(std::move(a)) {}
  ~HostAgent() { disconnect(); }
  // One non-blocking iteration; call every ~5 ms with a monotonic clock.
  void step(double nowMs);
  bool connected() const { return fd_ >= 0; }
  uint64_t connects() const { return connects_; }
  void disconnect();

 private:
  bool tryConnect(double nowMs);
  void sendJson(const Json& j);
  AgentOptions opt_;
  std::shared_ptr<AgentAdapter> adapter_;
  int fd_ = -1;
  std::string rx_;
  double nextTry_ = 0.0, retry_ = 0.0, lastBeat_ = 0.0;
  uint64_t connects_ = 0;
};

}  // namespace pedal
