#pragma once
// Base class for everything that can sit in a signal chain: built-in DSP,
// neural models, host taps. A node has one output buffer and up to maxInputs()
// input buffers. Bypass, parameter smoothing and latency-aligned dry paths are
// handled here so individual nodes stay simple.

#include <string>
#include <vector>

#include "core/param.hpp"
#include "core/types.hpp"
#include "dsp/dsp_util.hpp"

namespace pedal {

class Node {
 public:
  Node(std::string id, std::string type) : id_(std::move(id)), type_(std::move(type)) {}
  virtual ~Node() = default;
  Node(const Node&) = delete;
  Node& operator=(const Node&) = delete;

  const std::string& id() const { return id_; }
  const std::string& type() const { return type_; }
  ParamSet& params() { return params_; }
  const ParamSet& params() const { return params_; }

  void prepare(const AudioConfig& cfg);

  virtual int latency() const { return 0; }             // samples of delay this node adds
  // Cost model, in multiply-accumulate equivalents per sample (a transcendental like tanh counts as
  // kTranscendentalCostMacs). Used for budgeting, not for scheduling.
  virtual double macsPerSample() const { return 4.0; }
  virtual size_t stateBytes() const { return 0; }  // node-specific memory (delay lines, weights, history)
  size_t memoryBytes() const;                      // total memory this node holds once prepared
  // A cross-lane node needs both channels: each lane receives (left, right) as its two inputs and
  // produces its own side. Such nodes must be stereo and take exactly one source.
  virtual bool crossLane() const { return false; }
  void setLane(int lane) { lane_ = lane; }
  int lane() const { return lane_; }
  virtual int maxInputs() const { return 1; }           // 0 = source, 1 = summed, >1 = separate inputs

  void setBypass(bool b) { bypassTarget_ = b; }
  bool bypassed() const { return bypassTarget_; }
  float lastPeak() const { return peak_; }

  // Audio thread. `ins` holds nIns pointers of n samples each.
  void run(const float* const* ins, int nIns, float* out, int n);

 protected:
  virtual void onPrepare() {}
  virtual void process(const float* const* ins, int nIns, float* out, int n) = 0;

  AudioConfig cfg_;
  ParamSet params_;

 private:
  std::string id_, type_;
  int lane_ = 0;
  bool bypassTarget_ = false;
  float bypassMix_ = 0.0f;  // 0 = processed, 1 = dry
  float fadeStep_ = 0.01f;
  float peak_ = 0.0f;
  DelayLine dryLine_;
  std::vector<float> dryBuf_;
};

}  // namespace pedal
