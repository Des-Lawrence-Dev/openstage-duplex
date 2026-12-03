#include "neural/nam.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

#include "neural/wavenet.hpp"

namespace pedal {

namespace {

enum class Act { Tanh, ReLU, Sigmoid };

inline float sigmoidf(float x) { return 1.0f / (1.0f + std::exp(-x)); }

// Rational (Pade 7/6) tanh, accurate to about 1e-5 over the whole range and free of calls, so the
// compiler can vectorise loops that use it. Inputs are clamped where tanh is within 1e-4 of +-1.
inline float fastTanh(float x) {
  x = x < -4.97f ? -4.97f : (x > 4.97f ? 4.97f : x);
  const float x2 = x * x;
  const float num = x * (135135.0f + x2 * (17325.0f + x2 * (378.0f + x2)));
  const float den = 135135.0f + x2 * (62370.0f + x2 * (3150.0f + x2 * 28.0f));
  return num / den;
}
inline float fastSigmoid(float x) { return 0.5f + 0.5f * fastTanh(0.5f * x); }

// y += a * x, contiguous: the loop shape compilers turn into SIMD.
inline void axpy(float* __restrict y, const float* __restrict x, float a, int n) {
  for (int i = 0; i < n; ++i) y[i] += a * x[i];
}
[[maybe_unused]] inline float activate(Act a, float x) {
  switch (a) {
    case Act::Tanh: return std::tanh(x);
    case Act::ReLU: return x > 0.0f ? x : 0.0f;
    case Act::Sigmoid: return sigmoidf(x);
  }
  return x;
}

// Weights are stored transposed (output channel contiguous) so every inner loop is a SIMD-friendly axpy:
//   conv[(tap * ch + in) * g*ch + out], one[in * ch + out], rechannel[in * ch + out], head[in * headSize + out].
// The file order is [out][in][tap]; the loader transposes once.
struct Layer {
  int dilation = 1;
  std::vector<float> conv, convB, mix, one, oneB;
};

struct Array {
  int inSize = 1, cond = 1, headSize = 1, ch = 1, kernel = 1;
  bool gated = false, headBias = false;
  Act act = Act::Tanh;
  std::vector<float> rechannel;  // transposed, see Layer
  std::vector<Layer> layers;
  std::vector<float> head, headB;  // transposed head weights, bias[headSize]
  int g() const { return gated ? 2 : 1; }
};

class NamModel : public NeuralModel {
 public:
  std::string name;
  double rate = 48000.0;
  std::vector<Array> arrays;
  float headScale = 1.0f;

  std::string label() const override { return name; }
  double modelSampleRate() const override { return rate; }

  int receptiveField() const override {
    int rf = 1;
    for (const auto& a : arrays)
      for (const auto& l : a.layers) rf += (a.kernel - 1) * l.dilation;
    return rf;
  }

  double macsPerSample() const override {
    double m = 1.0;
    for (const auto& a : arrays) {
      const double ch = a.ch;
      m += ch * a.inSize + ch * a.headSize;
      for (size_t i = 0; i < a.layers.size(); ++i) {
        m += a.g() * ch * ch * a.kernel + a.g() * ch * a.cond + ch * ch;
        m += (a.gated ? 2.0 : 1.0) * ch * (a.act == Act::ReLU ? 1.0 : kTranscendentalCostMacs);
      }
    }
    return m;
  }

  size_t weightBytes() const override {
    size_t n = 1;  // head_scale
    for (const auto& a : arrays) {
      n += a.rechannel.size() + a.head.size() + a.headB.size();
      for (const auto& l : a.layers) n += l.conv.size() + l.convB.size() + l.mix.size() + l.one.size() + l.oneB.size();
    }
    return n * sizeof(float);
  }

  size_t historyBytes() const override {
    size_t n = 0;
    for (const auto& a : arrays)
      for (const auto& l : a.layers) n += static_cast<size_t>((a.kernel - 1) * l.dilation + 1) * static_cast<size_t>(a.ch);
    return n * sizeof(float);
  }

  std::unique_ptr<NeuralRunner> makeRunner(const std::shared_ptr<const NeuralModel>& self) const override;
};

class NamRunner : public NeuralRunner {
 public:
  explicit NamRunner(std::shared_ptr<const NamModel> m) : m_(std::move(m)) {
    int maxCh = 1, maxZ = 1, maxHead = 1;
    for (const auto& a : m_->arrays) {
      maxCh = std::max(maxCh, std::max(a.ch, a.inSize));
      maxZ = std::max(maxZ, a.g() * a.ch);
      maxHead = std::max(maxHead, std::max(a.headSize, a.ch));
      for (const auto& l : a.layers) {
        ring_.emplace_back(static_cast<size_t>((a.kernel - 1) * l.dilation + 1) * static_cast<size_t>(a.ch), 0.0f);
        pos_.push_back(0);
      }
    }
    cur_.assign(static_cast<size_t>(maxCh), 0.0f);
    prev_.assign(static_cast<size_t>(maxCh), 0.0f);
    z_.assign(static_cast<size_t>(maxZ), 0.0f);
    post_.assign(static_cast<size_t>(maxCh), 0.0f);
    head_.assign(static_cast<size_t>(maxHead), 0.0f);
    headOut_.assign(static_cast<size_t>(maxHead), 0.0f);
  }

  void reset() override {
    for (auto& r : ring_) std::fill(r.begin(), r.end(), 0.0f);
    std::fill(pos_.begin(), pos_.end(), 0);
  }

  void setFastMath(bool on) override { fast_ = on; }

  void processBlock(const float* in, float* out, int n) override {
    for (int i = 0; i < n; ++i) out[i] = tick(in[i]);
  }

 private:
  void activate(const Array& a, int ch) {
    float* z = z_.data();
    float* post = post_.data();
    if (a.act == Act::ReLU) {
      for (int c = 0; c < ch; ++c) post[c] = z[c] > 0.0f ? z[c] : 0.0f;
    } else if (a.act == Act::Tanh) {
      if (fast_) for (int c = 0; c < ch; ++c) post[c] = fastTanh(z[c]);
      else for (int c = 0; c < ch; ++c) post[c] = std::tanh(z[c]);
    } else {
      if (fast_) for (int c = 0; c < ch; ++c) post[c] = fastSigmoid(z[c]);
      else for (int c = 0; c < ch; ++c) post[c] = sigmoidf(z[c]);
    }
    if (a.gated) {
      if (fast_) for (int c = 0; c < ch; ++c) post[c] *= fastSigmoid(z[c + ch]);
      else for (int c = 0; c < ch; ++c) post[c] *= sigmoidf(z[c + ch]);
    }
  }

  float tick(float x) {
    size_t ringIdx = 0;
    float* prev = prev_.data();
    float* cur = cur_.data();
    float* headIn = headOut_.data();  // head output of the previous array (zeros for the first)
    prev[0] = x;
    std::fill(headIn, headIn + m_->arrays[0].ch, 0.0f);
    for (const auto& a : m_->arrays) {
      const int ch = a.ch, gch = a.g() * a.ch;
      std::fill(cur, cur + ch, 0.0f);
      for (int j = 0; j < a.inSize; ++j) axpy(cur, &a.rechannel[static_cast<size_t>(j) * static_cast<size_t>(ch)], prev[j], ch);
      std::copy(headIn, headIn + ch, head_.begin());
      for (const auto& l : a.layers) {
        auto& ring = ring_[ringIdx];
        const int len = (a.kernel - 1) * l.dilation + 1;
        int& pos = pos_[ringIdx];
        ++ringIdx;
        std::copy(cur, cur + ch, ring.begin() + static_cast<long>(pos) * ch);  // newest column
        float* z = z_.data();
        for (int o = 0; o < gch; ++o) z[o] = l.convB[static_cast<size_t>(o)] + l.mix[static_cast<size_t>(o)] * x;  // condition size 1
        for (int k = 0; k < a.kernel; ++k) {
          const int back = (a.kernel - 1 - k) * l.dilation;
          const float* col = &ring[static_cast<size_t>((pos + len - back) % len) * static_cast<size_t>(ch)];
          const float* w = &l.conv[static_cast<size_t>(k) * static_cast<size_t>(ch) * static_cast<size_t>(gch)];
          for (int j = 0; j < ch; ++j) axpy(z, w + static_cast<size_t>(j) * static_cast<size_t>(gch), col[j], gch);
        }
        activate(a, ch);
        float* post = post_.data();
        float* head = head_.data();
        for (int c = 0; c < ch; ++c) head[c] += post[c];
        for (int o = 0; o < ch; ++o) cur[o] += l.oneB[static_cast<size_t>(o)];
        for (int j = 0; j < ch; ++j) axpy(cur, &l.one[static_cast<size_t>(j) * static_cast<size_t>(ch)], post[j], ch);  // residual
        pos = (pos + 1) % len;
      }
      float* ho = headOut_.data();
      for (int o = 0; o < a.headSize; ++o) ho[o] = a.headBias ? a.headB[static_cast<size_t>(o)] : 0.0f;
      for (int j = 0; j < ch; ++j) axpy(ho, &a.head[static_cast<size_t>(j) * static_cast<size_t>(a.headSize)], head_[static_cast<size_t>(j)], a.headSize);
      std::copy(cur, cur + ch, prev);  // this array's output feeds the next
    }
    return headOut_[0] * m_->headScale;
  }

  bool fast_ = false;
  std::shared_ptr<const NamModel> m_;
  std::vector<std::vector<float>> ring_;
  std::vector<int> pos_;
  std::vector<float> cur_, prev_, z_, post_, head_, headOut_;
};

std::unique_ptr<NeuralRunner> NamModel::makeRunner(const std::shared_ptr<const NeuralModel>& self) const {
  return std::make_unique<NamRunner>(std::static_pointer_cast<const NamModel>(self));
}

// [out][in] -> [in][out]
std::vector<float> transpose2(const std::vector<float>& w, int out, int in) {
  std::vector<float> t(w.size());
  for (int o = 0; o < out; ++o)
    for (int j = 0; j < in; ++j) t[static_cast<size_t>(j) * static_cast<size_t>(out) + static_cast<size_t>(o)] = w[static_cast<size_t>(o) * static_cast<size_t>(in) + static_cast<size_t>(j)];
  return t;
}

struct Cursor {
  const std::vector<float>& w;
  size_t i = 0;
  bool take(size_t n, std::vector<float>& dst) {
    if (i + n > w.size()) return false;
    dst.assign(w.begin() + static_cast<long>(i), w.begin() + static_cast<long>(i + n));
    i += n;
    return true;
  }
};

}  // namespace

bool isNamFile(const Json& doc) { return doc.isObject() && doc.has("architecture") && doc.has("weights"); }

std::shared_ptr<const NeuralModel> loadNamModel(const Json& doc, const std::string& fallbackName, std::string* err) {
  auto fail = [&](const std::string& m) -> std::shared_ptr<const NeuralModel> {
    if (err) *err = "nam model: " + m;
    return nullptr;
  };
  const std::string arch = doc["architecture"].asString();
  if (arch != "WaveNet") return fail("architecture '" + arch + "' is not supported yet (only WaveNet captures are)");
  const Json& cfg = doc["config"];
  if (!cfg["layers"].isArray() || cfg["layers"].items().empty()) return fail("config.layers is missing or empty");
  if (!doc["weights"].isArray()) return fail("weights must be an array of numbers");
  if (!cfg["condition_dsp"].isNull() && cfg["condition_dsp"].isObject()) return fail("models with a condition DSP are not supported");
  if (cfg["head"].isObject()) return fail("models with a post-stack head are not supported");

  auto m = std::make_shared<NamModel>();
  m->name = doc["metadata"]["name"].asString(fallbackName);
  m->rate = doc["sample_rate"].asNumber(48000.0);
  if (m->rate < 8000.0 || m->rate > 384000.0) return fail("implausible sample_rate");

  std::vector<float> weights;
  weights.reserve(doc["weights"].items().size());
  for (const auto& v : doc["weights"].items()) {
    const double d = v.asNumber(std::nan(""));
    if (!std::isfinite(d)) return fail("weights contain a value that is not a finite number");
    weights.push_back(static_cast<float>(d));
  }

  Cursor cur{weights};
  int prevCh = 0, prevHead = 0;
  size_t ai = 0;
  for (const auto& lj : cfg["layers"].items()) {
    const std::string at = "layer array " + std::to_string(ai);
    Array a;
    a.inSize = static_cast<int>(lj["input_size"].asNumber(1));
    a.cond = static_cast<int>(lj["condition_size"].asNumber(1));
    a.headSize = static_cast<int>(lj["head_size"].asNumber(1));
    a.ch = static_cast<int>(lj["channels"].asNumber(0));
    a.kernel = static_cast<int>(lj["kernel_size"].asNumber(0));
    a.gated = lj["gated"].asBool(false);
    a.headBias = lj["head_bias"].asBool(false);
    if (lj.has("groups_input") && lj["groups_input"].asNumber(1) != 1) return fail(at + ": grouped convolutions are not supported");
    if (lj.has("groups_1x1") && lj["groups_1x1"].asNumber(1) != 1) return fail(at + ": grouped convolutions are not supported");
    const std::string act = lj["activation"].asString("Tanh");
    if (act == "Tanh") a.act = Act::Tanh;
    else if (act == "ReLU") a.act = Act::ReLU;
    else if (act == "Sigmoid") a.act = Act::Sigmoid;
    else return fail(at + ": activation '" + act + "' is not supported (Tanh, ReLU, Sigmoid are)");
    if (a.ch < 1 || a.ch > 128 || a.kernel < 1 || a.kernel > 64 || a.headSize < 1 || a.headSize > 128)
      return fail(at + ": channels, kernel_size or head_size out of range");
    if (a.cond != 1) return fail(at + ": condition_size must be 1");
    if (ai == 0 && a.inSize != 1) return fail(at + ": the first array must take a single input channel");
    if (ai > 0 && a.inSize != prevCh) return fail(at + ": input_size " + std::to_string(a.inSize) + " does not match the previous array's channels " + std::to_string(prevCh));
    if (ai > 0 && a.ch != prevHead) return fail(at + ": channels " + std::to_string(a.ch) + " must equal the previous array's head_size " + std::to_string(prevHead));
    if (!lj["dilations"].isArray() || lj["dilations"].items().empty()) return fail(at + ": dilations missing");

    const size_t ch = static_cast<size_t>(a.ch), g = static_cast<size_t>(a.g()), k = static_cast<size_t>(a.kernel);
    std::vector<float> tmp;
    if (!cur.take(ch * static_cast<size_t>(a.inSize), tmp)) return fail("weights ran out in " + at + " (rechannel)");
    a.rechannel = transpose2(tmp, a.ch, a.inSize);
    for (const auto& dj : lj["dilations"].items()) {
      Layer l;
      l.dilation = static_cast<int>(dj.asNumber(0));
      if (l.dilation < 1 || l.dilation > 65536) return fail(at + ": dilation out of range");
      std::vector<float> convRaw, oneRaw;
      if (!cur.take(g * ch * ch * k, convRaw) || !cur.take(g * ch, l.convB) || !cur.take(g * ch * static_cast<size_t>(a.cond), l.mix) ||
          !cur.take(ch * ch, oneRaw) || !cur.take(ch, l.oneB))
        return fail("weights ran out in " + at + " (layer with dilation " + std::to_string(l.dilation) + ")");
      // file order [out][in][tap]  ->  [tap][in][out]
      l.conv.resize(convRaw.size());
      const size_t go = g * ch;
      for (size_t o = 0; o < go; ++o)
        for (size_t j = 0; j < ch; ++j)
          for (size_t t = 0; t < k; ++t) l.conv[(t * ch + j) * go + o] = convRaw[(o * ch + j) * k + t];
      l.one = transpose2(oneRaw, a.ch, a.ch);
      a.layers.push_back(std::move(l));
    }
    std::vector<float> headRaw;
    if (!cur.take(static_cast<size_t>(a.headSize) * ch, headRaw) || (a.headBias && !cur.take(static_cast<size_t>(a.headSize), a.headB)))
      return fail("weights ran out in " + at + " (head)");
    a.head = transpose2(headRaw, a.headSize, a.ch);
    prevCh = a.ch;
    prevHead = a.headSize;
    m->arrays.push_back(std::move(a));
    ++ai;
  }
  if (m->arrays.back().headSize != 1) return fail("the last array must have head_size 1 (mono output)");
  if (cur.i + 1 != weights.size()) {
    return fail("weight count mismatch: the layout needs " + std::to_string(cur.i + 1) + " values (including head_scale) but the file has " +
                std::to_string(weights.size()));
  }
  m->headScale = weights.back();
  return m;
}

}  // namespace pedal
