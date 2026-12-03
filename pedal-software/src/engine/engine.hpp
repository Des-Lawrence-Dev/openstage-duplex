#pragma once
#include <atomic>
// The real-time audio engine. process() is the only thing the audio callback
// calls. It never allocates, locks, or touches files: the control thread talks
// to it through two lock-free queues (commands in, events out).
//
// Modes
//   Standalone  run the preset graph; the host link is disabled
//   Interface   plain USB audio interface (graph bypassed, fixed routing)
//   Hybrid      run the preset graph with host taps live
//
// Safety: a safe mode passes input 1 straight to the main/headphone/USB outs;
// the CPU watchdog can enter it, and so can the control thread.

#include <vector>

#include "core/spsc_queue.hpp"
#include "dsp/graph.hpp"

namespace pedal {

enum class Mode { Standalone = 0, Interface = 1, Hybrid = 2 };

const char* modeName(Mode m);
bool parseMode(const std::string& s, Mode& out);

struct Command {
  enum Type { BeginBatch, EndBatch, SetParam, SetBypass, SwapGraph, SetMode, SetMonitor, SetSafeMode, SetMasterDb, SetTuner };
  Type type = BeginBatch;
  int a = 0;  // node index / mode value; SetTuner: input bus to tap (0..kNumInputBuses-1)
  int b = 0;  // param index / bool
  float f = 0.0f;
  void* p = nullptr;  // SwapGraph: ownership of a Graph* passes to the engine
};

struct Event {
  enum Type { GraphRetired, MeterIn, MeterOut, CpuLoad, SafeMode };
  Type type = MeterIn;
  int a = 0;
  float f = 0.0f;
  void* p = nullptr;  // GraphRetired: ownership of the Graph* passes back to the control thread
};

class Engine {
 public:
  // overloadThreshold: block-time / block-duration ratio that counts as overload (0 disables the watchdog).
  explicit Engine(const AudioConfig& cfg, double overloadThreshold = 0.0);
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // Control thread.
  bool pushCommand(const Command& c) { return cmds_.push(c); }
  bool popEvent(Event& e) { return events_.pop(e); }
  size_t commandsQueued() const { return cmds_.sizeApprox(); }
  static constexpr size_t kCommandCapacity = 1023;  // usable slots in the command queue

  // Audio thread. in/out hold nIn/nOut bus pointers of n samples (null input = silence).
  void process(const float* const* in, int nIn, float* const* out, int nOut, int n);

  const AudioConfig& config() const { return cfg_; }

  // Tuner tap (control thread reads, audio thread writes; lock-free). SetTuner command: b bit0 = tap on, bit1 = mute outputs.
  // tapRead copies up to n of the most recent tapped input samples (oldest first) and returns how many; `total` (if given)
  // receives the running count of samples written, so the caller can tell how much is new.
  static constexpr size_t kTapSize = 32768;
  size_t tapRead(float* dst, size_t n, unsigned long long* total = nullptr) const;

 private:
  void processChunk(const float* const* in, int nIn, float* const* out, int nOut, int n);
  void drain();
  void apply(const Command& c);
  void runGraph(Graph* g, const float* const* ins, float* const* outs, int n);
  void retire(Graph* g);
  void emit(const Event& e) { events_.push(e); }

  AudioConfig cfg_;
  double overloadThreshold_;
  SpscQueue<Command, 1024> cmds_;
  SpscQueue<Event, 512> events_;

  Graph* active_ = nullptr;
  Graph* fading_ = nullptr;
  int fadeLeft_ = 0, fadeTotal_ = 1;
  Graph* stuck_[8] = {};

  Mode mode_ = Mode::Hybrid;
  bool monitor_ = true;
  bool safe_ = false;
  float masterLin_ = 1.0f;
  float modeFade_ = 1.0f;
  bool tapOn_ = false, tunerMute_ = false;
  int tapBus_ = 0;
  float tunerGain_ = 1.0f;
  std::atomic<unsigned long long> tapWritten_{0};
  std::vector<std::atomic<float>> tapBuf_;

  Command pending_[512];
  int npending_ = 0;
  bool batching_ = false;

  std::vector<float> silence_;
  std::vector<std::vector<float>> busA_, busB_;

  float inPeak_[kNumInputBuses] = {};
  float outPeak_[kNumOutputBuses] = {};
  int meterSamples_ = 0, meterInterval_ = 1600;
  double load_ = 0.0;
  int overloadCount_ = 0;
};

}  // namespace pedal
