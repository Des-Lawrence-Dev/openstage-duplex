#include "dsp/nodes.hpp"
#include "plugin/clap_node.hpp"
#include "dsp/lib/library_node.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

#include "neural/wavenet.hpp"

namespace pedal {

// ---------------------------------------------------------------- endpoints

InputNode::InputNode(const std::string& id, int bus) : Node(id, "input"), bus_(bus) {
  params_.add("trim_db", -24.0f, 24.0f, 0.0f);
}

void InputNode::process(const float* const*, int, float* out, int n) {
  const float g = dbToLin(params_.value(0));
  if (!src_) {
    std::fill(out, out + n, 0.0f);
    return;
  }
  for (int i = 0; i < n; ++i) out[i] = src_[i] * g;
}

OutputNode::OutputNode(const std::string& id, int bus) : Node(id, "output"), bus_(bus) {
  params_.add("level_db", -80.0f, 12.0f, 0.0f);
}

void OutputNode::process(const float* const* ins, int nIns, float* out, int n) {
  const float g = params_.value(0) <= -79.9f ? 0.0f : dbToLin(params_.value(0));
  const float* in = nIns > 0 ? ins[0] : nullptr;
  for (int i = 0; i < n; ++i) {
    const float t = static_cast<float>(i + 1) / static_cast<float>(n);
    out[i] = in ? in[i] * (lastGain_ + (g - lastGain_) * t) : 0.0f;
  }
  lastGain_ = g;
}

namespace {

// ---------------------------------------------------------------- gain / split

class GainNode : public Node {
 public:
  GainNode(const std::string& id, const std::string& type) : Node(id, type) { params_.add("gain_db", -80.0f, 24.0f, 0.0f); }

 protected:
  void onPrepare() override { last_ = dbToLin(params_.value(0)); }
  void process(const float* const* ins, int, float* out, int n) override {
    const float g = params_.value(0) <= -79.9f ? 0.0f : dbToLin(params_.value(0));
    for (int i = 0; i < n; ++i) {
      const float t = static_cast<float>(i + 1) / static_cast<float>(n);
      out[i] = ins[0][i] * (last_ + (g - last_) * t);
    }
    last_ = g;
  }

 private:
  float last_ = 1.0f;
};

// ---------------------------------------------------------------- noise gate

class GateNode : public Node {
 public:
  explicit GateNode(const std::string& id) : Node(id, "gate") {
    params_.add("threshold_db", -90.0f, 0.0f, -60.0f);
    params_.add("release_ms", 5.0f, 500.0f, 80.0f);
  }

 protected:
  void process(const float* const* ins, int, float* out, int n) override {
    const float openThr = dbToLin(params_.value(0));
    const float closeThr = openThr * 0.7f;  // ~3 dB hysteresis
    const float rel = std::exp(-1.0f / (params_.value(1) * 0.001f * static_cast<float>(cfg_.sampleRate)));
    const float atk = std::exp(-1.0f / (0.001f * static_cast<float>(cfg_.sampleRate)));
    for (int i = 0; i < n; ++i) {
      const float a = std::fabs(ins[0][i]);
      env_ = a > env_ ? a : env_ * rel;
      if (!open_ && env_ > openThr) open_ = true;
      else if (open_ && env_ < closeThr) open_ = false;
      const float target = open_ ? 1.0f : 0.0f;
      gain_ = target > gain_ ? target + (gain_ - target) * atk : target + (gain_ - target) * rel;
      out[i] = ins[0][i] * gain_;
    }
  }

 private:
  float env_ = 0.0f, gain_ = 0.0f;
  bool open_ = false;
};

// ---------------------------------------------------------------- overdrive

class DriveNode : public Node {
 public:
  explicit DriveNode(const std::string& id) : Node(id, "drive") {
    params_.add("drive", 0.0f, 1.0f, 0.5f);
    params_.add("tone", 0.0f, 1.0f, 0.5f);
    params_.add("level_db", -24.0f, 12.0f, 0.0f);
  }
  double macsPerSample() const override { return 10.0 + 2.0 * kTranscendentalCostMacs; }  // two tanh per sample

 protected:
  void process(const float* const* ins, int, float* out, int n) override {
    const float pre = 1.0f + params_.value(0) * 40.0f;
    const float post = dbToLin(params_.value(2)) / std::sqrt(pre);
    lp_.setFreq(800.0f + params_.value(1) * 9000.0f, cfg_.sampleRate);
    for (int i = 0; i < n; ++i) {
      const float x = ins[0][i] * pre;
      const float y = std::tanh(x + 0.15f) - std::tanh(0.15f);  // asymmetric clip
      out[i] = lp_.tick(y) * post;
    }
  }

 private:
  OnePoleLP lp_;
};

// ---------------------------------------------------------------- 3-band EQ

class EqNode : public Node {
 public:
  explicit EqNode(const std::string& id) : Node(id, "eq") {
    params_.add("low_db", -15.0f, 15.0f, 0.0f);
    params_.add("low_hz", 40.0f, 400.0f, 100.0f);
    params_.add("mid_db", -15.0f, 15.0f, 0.0f);
    params_.add("mid_hz", 200.0f, 5000.0f, 800.0f);
    params_.add("mid_q", 0.3f, 5.0f, 1.0f);
    params_.add("high_db", -15.0f, 15.0f, 0.0f);
    params_.add("high_hz", 2000.0f, 12000.0f, 4000.0f);
  }
  double macsPerSample() const override { return 15.0; }

 protected:
  void onPrepare() override { for (auto& v : cache_) v = -1e9f; }
  void process(const float* const* ins, int, float* out, int n) override {
    bool changed = false;
    for (int i = 0; i < 7; ++i)
      if (params_.value(i) != cache_[static_cast<size_t>(i)]) {
        changed = true;
        cache_[static_cast<size_t>(i)] = params_.value(i);
      }
    if (changed) {
      const double sr = cfg_.sampleRate;
      lo_.setLowShelf(sr, params_.value(1), params_.value(0));
      mid_.setPeak(sr, params_.value(3), params_.value(2), params_.value(4));
      hi_.setHighShelf(sr, params_.value(6), params_.value(5));
    }
    for (int i = 0; i < n; ++i) out[i] = hi_.tick(mid_.tick(lo_.tick(ins[0][i])));
  }

 private:
  Biquad lo_, mid_, hi_;
  float cache_[7]{};
};

// ---------------------------------------------------------------- delay

class DelayNode : public Node {
 public:
  explicit DelayNode(const std::string& id) : Node(id, "delay") {
    params_.add("time_ms", 1.0f, 2000.0f, 380.0f);
    params_.add("feedback", 0.0f, 0.95f, 0.35f);
    params_.add("mix", 0.0f, 1.0f, 0.3f);
    params_.add("tone", 0.0f, 1.0f, 0.6f);
  }
  double macsPerSample() const override { return 10.0; }
  size_t stateBytes() const override { return line_.bytes(); }

 protected:
  void onPrepare() override {
    line_.init(static_cast<int>(2.0 * cfg_.sampleRate) + 4);
    lp_.reset();
  }
  void process(const float* const* ins, int, float* out, int n) override {
    const float d = params_.value(0) * 0.001f * static_cast<float>(cfg_.sampleRate);
    const float fb = params_.value(1), mix = params_.value(2);
    lp_.setFreq(1500.0f + params_.value(3) * 9000.0f, cfg_.sampleRate);
    for (int i = 0; i < n; ++i) {
      const float x = ins[0][i];
      const float y = line_.readFrac(d);
      line_.write(x + lp_.tick(y) * fb);
      out[i] = x * (1.0f - mix) + y * mix;
    }
  }

 private:
  DelayLine line_;
  OnePoleLP lp_;
};


// ---------------------------------------------------------------- cross-channel (stereo only)

class CrossNode : public Node {
 public:
  using Node::Node;
  bool crossLane() const override { return true; }
  int maxInputs() const override { return 2; }
};

// pan: constant-power, unity at centre (hard right = +3 dB right, silent left).
class PanNode : public CrossNode {
 public:
  explicit PanNode(const std::string& id) : CrossNode(id, "pan") { params_.add("pan", -1.0f, 1.0f, 0.0f); }
  double macsPerSample() const override { return 6.0; }

 protected:
  void process(const float* const* ins, int nIns, float* out, int n) override {
    const float a = (params_.value(0) + 1.0f) * static_cast<float>(kPi) * 0.25f;
    const float g = lane() == 0 ? std::cos(a) : std::sin(a);
    const float k = g * 1.41421356f;
    const float* L = ins[0];
    const float* R = nIns > 1 ? ins[1] : ins[0];
    const float* x = lane() == 0 ? L : R;
    (void)R;
    for (int i = 0; i < n; ++i) out[i] = x[i] * k;
  }
};

// width: mid/side. 0 = mono, 1 = unchanged, 2 = exaggerated.
class WidthNode : public CrossNode {
 public:
  explicit WidthNode(const std::string& id) : CrossNode(id, "width") { params_.add("width", 0.0f, 2.0f, 1.0f); }
  double macsPerSample() const override { return 8.0; }

 protected:
  void process(const float* const* ins, int nIns, float* out, int n) override {
    const float w = params_.value(0), sgn = lane() == 0 ? 1.0f : -1.0f;
    const float* L = ins[0];
    const float* R = nIns > 1 ? ins[1] : ins[0];
    for (int i = 0; i < n; ++i) {
      const float mid = 0.5f * (L[i] + R[i]), side = 0.5f * (L[i] - R[i]) * w;
      out[i] = mid + sgn * side;
    }
  }
};

// Ping-pong delay: the mono sum enters the left line, each repeat crosses to the other side.
// Each lane simulates both lines (cheap) so the pair stays in step without sharing state.
class PingPongNode : public CrossNode {
 public:
  explicit PingPongNode(const std::string& id) : CrossNode(id, "pingpong") {
    params_.add("time_ms", 1.0f, 1000.0f, 300.0f);
    params_.add("feedback", 0.0f, 0.95f, 0.4f);
    params_.add("mix", 0.0f, 1.0f, 0.3f);
    params_.add("tone", 0.0f, 1.0f, 0.6f);
  }
  double macsPerSample() const override { return 24.0; }
  size_t stateBytes() const override { return a_.bytes() + b_.bytes(); }

 protected:
  void onPrepare() override {
    a_.init(static_cast<int>(1.0 * cfg_.sampleRate) + 4);
    b_.init(static_cast<int>(1.0 * cfg_.sampleRate) + 4);
    lpA_.reset();
    lpB_.reset();
  }
  void process(const float* const* ins, int nIns, float* out, int n) override {
    const float d = params_.value(0) * 0.001f * static_cast<float>(cfg_.sampleRate);
    const float fb = params_.value(1), mix = params_.value(2);
    const float f = 1500.0f + params_.value(3) * 9000.0f;
    lpA_.setFreq(f, cfg_.sampleRate);
    lpB_.setFreq(f, cfg_.sampleRate);
    const float* L = ins[0];
    const float* R = nIns > 1 ? ins[1] : ins[0];
    for (int i = 0; i < n; ++i) {
      const float in = 0.5f * (L[i] + R[i]);
      const float ya = a_.readFrac(d), yb = b_.readFrac(d);
      a_.write(in + lpB_.tick(yb) * fb);  // right repeat returns to the left line
      b_.write(lpA_.tick(ya));            // left repeat moves to the right line
      const float dry = lane() == 0 ? L[i] : R[i];
      out[i] = dry * (1.0f - mix) + (lane() == 0 ? ya : yb) * mix;
    }
  }

 private:
  DelayLine a_, b_;
  OnePoleLP lpA_, lpB_;
};


// Compressor with a stereo link: link 1 reacts to the louder side so the image stays put,
// link 0 treats each side on its own. Each lane tracks its own gain from the same linked detector.
class CompressorNode : public CrossNode {
 public:
  explicit CompressorNode(const std::string& id) : CrossNode(id, "compressor") {
    params_.add("threshold_db", -60.0f, 0.0f, -18.0f);
    params_.add("ratio", 1.0f, 20.0f, 4.0f);
    params_.add("attack_ms", 0.1f, 200.0f, 10.0f);
    params_.add("release_ms", 5.0f, 2000.0f, 120.0f);
    params_.add("makeup_db", 0.0f, 24.0f, 0.0f);
    params_.add("link", 0.0f, 1.0f, 1.0f);
  }
  double macsPerSample() const override { return 2.0 * kTranscendentalCostMacs + 20.0; }

 protected:
  void onPrepare() override { grDb_ = 0.0f; }
  void process(const float* const* ins, int nIns, float* out, int n) override {
    const float thr = params_.value(0), ratio = params_.value(1), makeup = dbToLin(params_.value(4)), link = params_.value(5);
    const float sr = static_cast<float>(cfg_.sampleRate);
    const float ca = std::exp(-1.0f / (0.001f * params_.value(2) * sr)), cr = std::exp(-1.0f / (0.001f * params_.value(3) * sr));
    const float slope = 1.0f - 1.0f / ratio;
    const float* L = ins[0];
    const float* R = nIns > 1 ? ins[1] : ins[0];
    const float* own = lane() == 0 ? L : R;
    for (int i = 0; i < n; ++i) {
      const float a = std::fabs(own[i]), b = std::max(std::fabs(L[i]), std::fabs(R[i]));
      const float det = a * (1.0f - link) + b * link;
      const float over = std::max(0.0f, linToDb(det) - thr);
      const float target = over * slope;  // wanted gain reduction, dB
      const float c = target > grDb_ ? ca : cr;
      grDb_ = target + (grDb_ - target) * c;
      out[i] = own[i] * dbToLin(-grDb_) * makeup;
    }
  }

 private:
  float grDb_ = 0.0f;
};

// ---------------------------------------------------------------- reverb (Freeverb-style, mono)

class ReverbNode : public Node {
 public:
  ReverbNode(const std::string& id, int lane) : Node(id, "reverb"), spread_(lane * 23) {
    params_.add("decay", 0.0f, 1.0f, 0.5f);
    params_.add("damp", 0.0f, 1.0f, 0.5f);
    params_.add("mix", 0.0f, 1.0f, 0.25f);
  }
  double macsPerSample() const override { return 30.0; }
  size_t stateBytes() const override {
    size_t b = 0;
    for (const auto& c : comb_) b += c.line.bytes();
    for (const auto& a : ap_) b += a.bytes();
    return b;
  }

 protected:
  void onPrepare() override {
    static const int kComb[4] = {1116, 1188, 1277, 1356};
    static const int kAllpass[2] = {556, 441};
    const double s = cfg_.sampleRate / 44100.0;
    for (int i = 0; i < 4; ++i) {
      comb_[i].len = static_cast<int>(kComb[i] * s) + spread_;  // right lane is offset so the two tails differ
      comb_[i].line.init(comb_[i].len + 2);
      comb_[i].store = 0.0f;
    }
    for (int i = 0; i < 2; ++i) {
      ap_[i].init(static_cast<int>(kAllpass[i] * s) + 2);
      apLen_[i] = static_cast<int>(kAllpass[i] * s);
    }
  }
  void process(const float* const* ins, int, float* out, int n) override {
    const float fb = 0.70f + 0.28f * params_.value(0);
    const float damp = params_.value(1) * 0.8f, mix = params_.value(2);
    for (int i = 0; i < n; ++i) {
      const float x = ins[0][i];
      const float in = x * 0.03f;
      float wet = 0.0f;
      for (auto& c : comb_) {
        const float y = c.line.read(c.len);
        c.store = y * (1.0f - damp) + c.store * damp;
        c.line.write(in + c.store * fb);
        wet += y;
      }
      for (int k = 0; k < 2; ++k) {  // Schroeder allpass, g = 0.5
        const float buffered = ap_[k].read(apLen_[k]);
        const float y = -wet + buffered;
        ap_[k].write(wet + buffered * 0.5f);
        wet = y;
      }
      out[i] = x * (1.0f - mix) + wet * 3.0f * mix;
    }
  }

 private:
  struct Comb {
    DelayLine line;
    int len = 1;
    float store = 0.0f;
  };
  int spread_ = 0;
  Comb comb_[4];
  DelayLine ap_[2];
  int apLen_[2] = {1, 1};
};

// ---------------------------------------------------------------- cabinet / IR (direct FIR)

std::vector<float> synthCabIr(int taps, double sr) {
  // Deterministic, plausible-shaped placeholder: decaying noise, low-passed, with a
  // gentle presence bump. Replaced by real IR files at load time.
  std::vector<float> h(static_cast<size_t>(taps));
  Lcg rng(4242);
  const float tau = static_cast<float>(sr) * 0.0025f;
  float lp = 0.0f;
  for (int k = 0; k < taps; ++k) {
    const float env = std::exp(-static_cast<float>(k) / tau);
    lp = 0.55f * lp + 0.45f * rng.uniform();
    h[static_cast<size_t>(k)] = lp * env;
  }
  h[0] += 0.8f;
  double e = 0.0;
  for (float v : h) e += static_cast<double>(v) * v;
  const float norm = e > 0 ? static_cast<float>(1.0 / std::sqrt(e)) : 1.0f;
  for (auto& v : h) v *= norm;
  return h;
}

class CabNode : public Node {
 public:
  CabNode(const std::string& id, std::vector<float> ir) : Node(id, "cab"), ir_(std::move(ir)) {
    params_.add("level_db", -24.0f, 12.0f, 0.0f);
    hist_.assign(ir_.size() * 2, 0.0f);
  }
  double macsPerSample() const override { return static_cast<double>(ir_.size()); }
  size_t taps() const { return ir_.size(); }
  size_t stateBytes() const override { return (ir_.size() + hist_.size()) * sizeof(float); }

 protected:
  void process(const float* const* ins, int, float* out, int n) override {
    const size_t N = ir_.size();
    const float g = dbToLin(params_.value(0));
    for (int i = 0; i < n; ++i) {
      // Mirror writes so the newest N samples are always contiguous (no modulo in the MAC loop).
      pos_ = pos_ == 0 ? N - 1 : pos_ - 1;
      hist_[pos_] = hist_[pos_ + N] = ins[0][i];
      const float* x = &hist_[pos_];
      float acc = 0.0f;
      for (size_t k = 0; k < N; ++k) acc += ir_[k] * x[k];
      out[i] = acc * g;
    }
  }

 private:
  std::vector<float> ir_, hist_;
  size_t pos_ = 0;
};

// ---------------------------------------------------------------- mixer / join

class MixerNode : public Node {
 public:
  MixerNode(const std::string& id, const std::string& type) : Node(id, type) {
    for (int i = 0; i < 8; ++i) params_.add("g" + std::to_string(i), -80.0f, 12.0f, 0.0f);
  }
  int maxInputs() const override { return 8; }

 protected:
  void process(const float* const* ins, int nIns, float* out, int n) override {
    std::fill(out, out + n, 0.0f);
    for (int k = 0; k < nIns && k < 8; ++k) {
      const float db = params_.value(k);
      if (db <= -79.9f) continue;
      const float g = dbToLin(db);
      for (int i = 0; i < n; ++i) out[i] += ins[k][i] * g;
    }
  }
};

// ---------------------------------------------------------------- neural

class NeuralNode : public Node {
 public:
  NeuralNode(const std::string& id, std::shared_ptr<const NeuralModel> m, bool fast, bool dcBlock) : Node(id, "neural"), model_(std::move(m)) {
    params_.add("in_db", -24.0f, 24.0f, 0.0f);
    params_.add("out_db", -24.0f, 24.0f, -6.0f);
    runner_ = model_->makeRunner(model_);
    runner_->setFastMath(fast);
    dcBlock_ = dcBlock;
  }
  double macsPerSample() const override { return model_->macsPerSample() + 4.0 + (dcBlock_ ? 3.0 : 0.0); }
  const NeuralModel& model() const { return *model_; }
  size_t stateBytes() const override { return model_->weightBytes() + model_->historyBytes() + scratch_.size() * sizeof(float); }

 protected:
  void onPrepare() override {
    runner_->reset();
    dcX_ = dcY_ = 0.0f;
    dcR_ = 1.0f - 6.2831853f * 5.0f / static_cast<float>(cfg_.sampleRate);  // high-pass at about 5 Hz
    scratch_.assign(static_cast<size_t>(kMaxBlock), 0.0f);
  }
  void process(const float* const* ins, int, float* out, int n) override {
    const float gi = dbToLin(params_.value(0)), go = dbToLin(params_.value(1));
    for (int i = 0; i < n; ++i) scratch_[static_cast<size_t>(i)] = ins[0][i] * gi;
    runner_->processBlock(scratch_.data(), out, n);
    if (dcBlock_) {  // captures can carry a DC offset; remove it so it can't drive speakers or later effects
      for (int i = 0; i < n; ++i) {
        const float x = out[i] * go;
        dcY_ = x - dcX_ + dcR_ * dcY_;
        dcX_ = x;
        out[i] = dcY_;
      }
    } else {
      for (int i = 0; i < n; ++i) out[i] *= go;
    }
  }

 private:
  std::shared_ptr<const NeuralModel> model_;
  std::unique_ptr<NeuralRunner> runner_;
  std::vector<float> scratch_;
  bool dcBlock_ = true;
  float dcX_ = 0.0f, dcY_ = 0.0f, dcR_ = 0.999f;
};

// ---------------------------------------------------------------- host nodes

class HostSendNode : public Node {
 public:
  HostSendNode(const std::string& id, HostLink* link, int tap) : Node(id, "host_send"), link_(link), tap_(tap) {
    params_.add("level_db", -80.0f, 12.0f, 0.0f);
    link_->claim(tap_, true, false);
  }
  int tap() const { return tap_; }
  size_t stateBytes() const override { return tmp_.size() * sizeof(float); }

 protected:
  void process(const float* const* ins, int, float* out, int n) override {
    std::copy(ins[0], ins[0] + n, out);  // always pass through so the chain can continue
    if (!link_->active()) return;
    const float g = params_.value(0) <= -79.9f ? 0.0f : dbToLin(params_.value(0));
    for (int i = 0; i < n; ++i) tmp_[static_cast<size_t>(i)] = ins[0][i] * g;
    link_->send(tap_, tmp_.data(), n);
  }
  void onPrepare() override { tmp_.assign(static_cast<size_t>(kMaxBlock), 0.0f); }

 private:
  HostLink* link_;
  int tap_;
  std::vector<float> tmp_;
};

class HostReturnNode : public Node {
 public:
  HostReturnNode(const std::string& id, HostLink* link, int tap) : Node(id, "host_return"), link_(link), tap_(tap) {
    params_.add("level_db", -80.0f, 12.0f, 0.0f);
    link_->claim(tap_, false, true);
  }
  int maxInputs() const override { return 0; }

 protected:
  void process(const float* const*, int, float* out, int n) override {
    if (!link_->active()) {
      std::fill(out, out + n, 0.0f);
      return;
    }
    link_->receive(tap_, out, n);
    const float g = params_.value(0) <= -79.9f ? 0.0f : dbToLin(params_.value(0));
    for (int i = 0; i < n; ++i) out[i] *= g;
  }

 private:
  HostLink* link_;
  int tap_;
};

class HostInsertNode : public Node {
 public:
  HostInsertNode(const std::string& id, HostLink* link, int tap) : Node(id, "host_insert"), link_(link), tap_(tap) {
    params_.add("send_db", -24.0f, 12.0f, 0.0f);
    params_.add("return_db", -24.0f, 12.0f, 0.0f);
    link_->claim(tap_, true, true);
  }
  int latency() const override { return link_->roundTrip(); }
  int tap() const { return tap_; }
  size_t stateBytes() const override { return fallback_.bytes() + (tmp_.size() + ret_.size()) * sizeof(float); }

 protected:
  void onPrepare() override {
    fallback_.init(std::max(link_->roundTrip(), 1));
    tmp_.assign(static_cast<size_t>(kMaxBlock), 0.0f);
    ret_.assign(static_cast<size_t>(kMaxBlock), 0.0f);
    wasActive_ = false;
  }
  void process(const float* const* ins, int, float* out, int n) override {
    const int rt = link_->roundTrip();
    // Latency-matched dry signal, always maintained so a host dropout is seamless.
    for (int i = 0; i < n; ++i) {
      tmp_[static_cast<size_t>(i)] = fallback_.read(rt);
      fallback_.write(ins[0][i]);
    }
    const bool active = link_->active();
    if (active && !wasActive_) link_->requestResync();
    wasActive_ = active;
    if (!active) {
      std::copy(tmp_.begin(), tmp_.begin() + n, out);
      return;
    }
    const float sg = dbToLin(params_.value(0)), rg = dbToLin(params_.value(1));
    for (int i = 0; i < n; ++i) ret_[static_cast<size_t>(i)] = ins[0][i] * sg;
    link_->send(tap_, ret_.data(), n);
    if (link_->receive(tap_, ret_.data(), n)) {
      for (int i = 0; i < n; ++i) out[i] = ret_[static_cast<size_t>(i)] * rg;
    } else {
      std::copy(tmp_.begin(), tmp_.begin() + n, out);  // underrun: dry fallback for this block
    }
  }

 private:
  HostLink* link_;
  int tap_;
  DelayLine fallback_;
  std::vector<float> tmp_, ret_;
  bool wasActive_ = false;
};

// ---------------------------------------------------------------- IR loading

bool loadIr(const std::string& spec, const std::string& baseDir, double sr, std::vector<float>& out, std::string* err) {
  if (spec.empty() || spec == "builtin:cab_4x12") {
    out = synthCabIr(512, sr);
    return true;
  }
  if (spec.rfind("builtin:", 0) == 0) {
    if (err) *err = "unknown built-in IR '" + spec + "'";
    return false;
  }
  std::string path = spec;
  if (spec[0] != '/' && !baseDir.empty()) path = baseDir + "/" + spec;
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    if (err) *err = "cannot open IR file '" + path + "'";
    return false;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  try {
    const Json j = Json::parse(ss.str());
    if (!j["ir"].isArray() || j["ir"].size() == 0) {
      if (err) *err = "IR file needs a non-empty \"ir\" array";
      return false;
    }
    out.clear();
    for (const auto& v : j["ir"].items()) out.push_back(static_cast<float>(v.asNumber()));
    if (out.size() > 2048) out.resize(2048);
    return true;
  } catch (const std::exception& e) {
    if (err) *err = std::string("IR parse error: ") + e.what();
    return false;
  }
}

}  // namespace

// ---------------------------------------------------------------- factory

const std::vector<std::string>& nodeTypes() {
  static const std::vector<std::string> t{"input", "output", "gain",  "split",     "gate",        "drive",
                                          "eq",    "delay",  "reverb", "cab",       "mixer",       "join",
                                          "neural", "host_send", "host_return", "host_insert", "pan", "width", "pingpong", "compressor", "clap", "lib"};
  return t;
}

std::unique_ptr<Node> createNode(const std::string& type, const std::string& id, const Json& config, NodeContext& ctx,
                                 std::string* err) {
  auto fail = [&](const std::string& m) -> std::unique_ptr<Node> {
    if (err) *err = "node '" + id + "': " + m;
    return nullptr;
  };
  auto needLink = [&]() { return ctx.link != nullptr; };
  auto tapOf = [&]() { return config["tap"].asInt(0); };
  auto tapOk = [&](int t) { return t >= 0 && t < HostLink::kMaxTaps; };

  if (type == "input" || type == "output") {
    const std::string bus = config["bus"].asString();
    const int idx = type == "input" ? inputBusIndex(bus) : outputBusIndex(bus);
    if (idx < 0) return fail("unknown " + type + " bus '" + bus + "'");
    if (type == "input") return std::make_unique<InputNode>(id, idx);
    return std::make_unique<OutputNode>(id, idx);
  }
  if (type == "gain" || type == "split") return std::make_unique<GainNode>(id, type);
  if (type == "lib") return createLibraryNode(id, config, err);
  if (type == "gate") return std::make_unique<GateNode>(id);
  if (type == "drive") return std::make_unique<DriveNode>(id);
  if (type == "eq") return std::make_unique<EqNode>(id);
  if (type == "delay") return std::make_unique<DelayNode>(id);
  if (type == "reverb") return std::make_unique<ReverbNode>(id, ctx.lane);
  if (type == "compressor") return std::make_unique<CompressorNode>(id);
  if (type == "pan") return std::make_unique<PanNode>(id);
  if (type == "width") return std::make_unique<WidthNode>(id);
  if (type == "pingpong") return std::make_unique<PingPongNode>(id);
  if (type == "mixer" || type == "join") return std::make_unique<MixerNode>(id, type);
  if (type == "cab") {
    std::vector<float> ir;
    std::string e;
    if (!loadIr(config["ir"].asString("builtin:cab_4x12"), ctx.baseDir, 48000.0, ir, &e)) return fail(e);
    return std::make_unique<CabNode>(id, std::move(ir));
  }
  if (type == "neural") {
    std::string e;
    auto m = loadNeuralModel(config["model"].asString(), ctx.baseDir, &e);
    if (!m) return fail(e);
    if (ctx.warnings && ctx.engineRate > 0.0 && std::fabs(m->modelSampleRate() - ctx.engineRate) > 1.0)
      ctx.warnings->push_back("neural node '" + id + "': model '" + m->label() + "' was trained at " + std::to_string(static_cast<int>(m->modelSampleRate())) +
                              " Hz but the engine runs at " + std::to_string(static_cast<int>(ctx.engineRate)) +
                              " Hz, so its tone and pitch response will be off (no sample-rate conversion yet)");
    return std::make_unique<NeuralNode>(id, std::move(m), config["fast_math"].asBool(true), config["dc_block"].asBool(true));
  }
  if (type == "clap") return createClapNode(id, config, ctx.baseDir, err);
  if (type == "host_send" || type == "host_return" || type == "host_insert") {
    if (!needLink()) return fail("no host link available");
    const int tap = tapOf();
    if (!tapOk(tap)) return fail("tap must be 0.." + std::to_string(HostLink::kMaxTaps - 1));
    if (type == "host_send") return std::make_unique<HostSendNode>(id, ctx.link, tap);
    if (type == "host_return") return std::make_unique<HostReturnNode>(id, ctx.link, tap);
    return std::make_unique<HostInsertNode>(id, ctx.link, tap);
  }
  return fail("unknown node type '" + type + "'");
}

}  // namespace pedal
