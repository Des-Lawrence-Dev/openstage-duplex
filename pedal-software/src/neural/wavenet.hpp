#pragma once
// "WaveNet-lite": the dilated causal convolution architecture used by Neural
// Amp Modeler style capture models, in a compact, dependency-free runner.
//
//   x0      = inW * s + inB                         (1 -> C channels)
//   per layer l with dilation d (kernel size 2):
//     z     = W0 * x[t] + W1 * x[t-d] + b           (C -> 2C)
//     a     = tanh(z[0..C)) * sigmoid(z[C..2C))     (gated activation)
//     skip += skipW * a + skipB
//     x    += mixW  * a + mixB                      (residual)
//   y       = headW . tanh(skip) + headB
//
// Real captured models (.nam, AIDA-X) plug in behind the same NeuralModel /
// runner interface; see docs/roadmap.md. The built-in "demo" models here use
// deterministic random weights: they exercise cost, latency and state handling
// but are NOT meant to sound like an amplifier.

#include <memory>
#include <string>
#include <vector>

#include "core/json.hpp"

namespace pedal {

// What the engine needs from any neural model, whatever file format it came from.
class NeuralRunner {
 public:
  virtual ~NeuralRunner() = default;
  virtual void reset() = 0;
  virtual void processBlock(const float* in, float* out, int n) = 0;  // audio thread, no allocation
  // Trade a tiny accuracy loss (about -100 dB) for speed in activation functions, where a runner supports it.
  virtual void setFastMath(bool) {}
};

class NeuralModel {
 public:
  virtual ~NeuralModel() = default;
  virtual std::string label() const = 0;
  virtual double modelSampleRate() const = 0;  // rate the model was trained at
  virtual double macsPerSample() const = 0;
  virtual size_t weightBytes() const = 0;
  virtual size_t historyBytes() const = 0;  // per-instance state
  virtual int receptiveField() const = 0;
  // `self` is the shared pointer that owns this model; the runner keeps it alive.
  virtual std::unique_ptr<NeuralRunner> makeRunner(const std::shared_ptr<const NeuralModel>& self) const = 0;
};

struct WaveNetLayer {
  int dilation = 1;
  std::vector<float> convW;  // [2C][C][2]  (oc, ic, tap: 0 = now, 1 = past)
  std::vector<float> convB;  // [2C]
  std::vector<float> mixW;   // [C][C]
  std::vector<float> mixB;   // [C]
  std::vector<float> skipW;  // [C][C]
  std::vector<float> skipB;  // [C]
};

constexpr int kMaxModelChannels = 64;

// Cost of one tanh/exp relative to a multiply-accumulate. A rough default; calibrate with the benchmark.
constexpr double kTranscendentalCostMacs = 20.0;

struct WaveNetModel : NeuralModel {
  std::string name;
  int channels = 0;
  double sampleRate = 48000.0;
  std::vector<float> inW, inB;  // [C]
  std::vector<WaveNetLayer> layers;
  std::vector<float> headW;     // [C]
  float headB = 0.0f;

  int receptiveField() const override;
  double macsPerSample() const override;   // MAC-equivalents per sample, transcendentals included
  size_t weightBytes() const override;
  size_t historyBytes() const override;    // per-instance state (history rings)
  std::string label() const override { return name; }
  double modelSampleRate() const override { return sampleRate; }
  std::unique_ptr<NeuralRunner> makeRunner(const std::shared_ptr<const NeuralModel>& self) const override;
  bool valid(std::string* err) const;

  Json toJson() const;
  static bool fromJson(const Json& j, WaveNetModel& out, std::string* err);

  // Deterministic demo model. flavor scales input drive: "clean", "crunch", "lead".
  static WaveNetModel makeDemo(const std::string& flavor, int channels, const std::vector<int>& dilations,
                               uint32_t seed);
};

// Per-instance state for one model (history rings). Allocation-free after init().
class WaveNetRunner : public NeuralRunner {
 public:
  void init(std::shared_ptr<const WaveNetModel> m);
  void reset() override;
  float tick(float s);
  void processBlock(const float* in, float* out, int n) override {
    for (int i = 0; i < n; ++i) out[i] = tick(in[i]);
  }

 private:
  std::shared_ptr<const WaveNetModel> m_;
  std::vector<std::vector<float>> hist_;  // per layer: dilation * C
  std::vector<int> pos_;
};

// spec: "builtin:demo_clean" | "builtin:demo_crunch" | "builtin:demo_lead" | path to a model JSON file
// (relative paths resolve against baseDir).
std::shared_ptr<const WaveNetModel> loadModel(const std::string& spec, const std::string& baseDir, std::string* err);

// Same, but also accepts Neural Amp Modeler ".nam" files (see neural/nam.hpp). This is what the neural node uses.
std::shared_ptr<const NeuralModel> loadNeuralModel(const std::string& spec, const std::string& baseDir, std::string* err);

}  // namespace pedal
