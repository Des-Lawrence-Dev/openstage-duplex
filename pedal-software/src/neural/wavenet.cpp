#include "neural/wavenet.hpp"

#include <cmath>
#include <fstream>
#include <sstream>

#include "dsp/dsp_util.hpp"
#include "neural/nam.hpp"

namespace pedal {

int WaveNetModel::receptiveField() const {
  int rf = 1;
  for (const auto& l : layers) rf += l.dilation;
  return rf;
}

double WaveNetModel::macsPerSample() const {
  const double C = channels, L = static_cast<double>(layers.size());
  const double macs = C /*input*/ + L * (4.0 * C * C /*conv*/ + 2.0 * C * C /*mix+skip*/) + C /*head*/;
  // Per layer: C tanh + C sigmoid(exp); head: C tanh.
  const double transcendentals = L * 2.0 * C + C;
  return macs + transcendentals * kTranscendentalCostMacs;
}

size_t WaveNetModel::weightBytes() const {
  size_t n = inW.size() + inB.size() + headW.size() + 1;
  for (const auto& l : layers)
    n += l.convW.size() + l.convB.size() + l.mixW.size() + l.mixB.size() + l.skipW.size() + l.skipB.size();
  return n * sizeof(float);
}

size_t WaveNetModel::historyBytes() const {
  size_t n = 0;
  for (const auto& l : layers) n += static_cast<size_t>(l.dilation) * static_cast<size_t>(channels);
  return n * sizeof(float);
}

bool WaveNetModel::valid(std::string* err) const {
  auto bad = [&](const std::string& m) {
    if (err) *err = "invalid model: " + m;
    return false;
  };
  const size_t C = static_cast<size_t>(channels);
  if (channels < 1 || channels > kMaxModelChannels) return bad("channels out of range");
  if (inW.size() != C || inB.size() != C || headW.size() != C) return bad("input/head size mismatch");
  if (layers.empty()) return bad("no layers");
  for (const auto& l : layers) {
    if (l.dilation < 1 || l.dilation > 65536) return bad("bad dilation");
    if (l.convW.size() != 2 * C * C * 2 || l.convB.size() != 2 * C) return bad("conv size mismatch");
    if (l.mixW.size() != C * C || l.mixB.size() != C) return bad("mix size mismatch");
    if (l.skipW.size() != C * C || l.skipB.size() != C) return bad("skip size mismatch");
  }
  return true;
}

static Json vec(const std::vector<float>& v) {
  Json a = Json::array();
  for (float f : v) a.push(Json(static_cast<double>(f)));
  return a;
}

static bool readVec(const Json& j, std::vector<float>& out) {
  if (!j.isArray()) return false;
  out.clear();
  out.reserve(j.size());
  for (const auto& x : j.items()) out.push_back(static_cast<float>(x.asNumber()));
  return true;
}

Json WaveNetModel::toJson() const {
  Json j = Json::object();
  j.set("format", "pedal-wavenet-lite");
  j.set("version", 1);
  j.set("name", name);
  j.set("channels", channels);
  j.set("sample_rate", sampleRate);
  j.set("in_w", vec(inW));
  j.set("in_b", vec(inB));
  Json ls = Json::array();
  for (const auto& l : layers) {
    Json o = Json::object();
    o.set("dilation", l.dilation);
    o.set("conv_w", vec(l.convW));
    o.set("conv_b", vec(l.convB));
    o.set("mix_w", vec(l.mixW));
    o.set("mix_b", vec(l.mixB));
    o.set("skip_w", vec(l.skipW));
    o.set("skip_b", vec(l.skipB));
    ls.push(o);
  }
  j.set("layers", ls);
  j.set("head_w", vec(headW));
  j.set("head_b", static_cast<double>(headB));
  return j;
}

bool WaveNetModel::fromJson(const Json& j, WaveNetModel& m, std::string* err) {
  if (!j.isObject() || j["format"].asString() != "pedal-wavenet-lite") {
    if (err) *err = "not a pedal-wavenet-lite model";
    return false;
  }
  m = WaveNetModel();
  m.name = j["name"].asString("model");
  m.channels = j["channels"].asInt();
  m.sampleRate = j["sample_rate"].asNumber(48000.0);
  bool ok = readVec(j["in_w"], m.inW) && readVec(j["in_b"], m.inB) && readVec(j["head_w"], m.headW);
  m.headB = static_cast<float>(j["head_b"].asNumber());
  if (!ok || !j["layers"].isArray()) {
    if (err) *err = "model is missing weight arrays";
    return false;
  }
  for (const auto& lj : j["layers"].items()) {
    WaveNetLayer l;
    l.dilation = lj["dilation"].asInt(1);
    if (!(readVec(lj["conv_w"], l.convW) && readVec(lj["conv_b"], l.convB) && readVec(lj["mix_w"], l.mixW) &&
          readVec(lj["mix_b"], l.mixB) && readVec(lj["skip_w"], l.skipW) && readVec(lj["skip_b"], l.skipB))) {
      if (err) *err = "layer is missing weight arrays";
      return false;
    }
    m.layers.push_back(std::move(l));
  }
  return m.valid(err);
}

WaveNetModel WaveNetModel::makeDemo(const std::string& flavor, int channels, const std::vector<int>& dilations,
                                    uint32_t seed) {
  WaveNetModel m;
  m.name = "demo_" + flavor;
  m.channels = channels;
  const size_t C = static_cast<size_t>(channels);
  Lcg rng(seed);
  const float drive = flavor == "clean" ? 0.6f : (flavor == "crunch" ? 2.0f : 4.0f);
  auto fill = [&](std::vector<float>& v, size_t n, float scale) {
    v.resize(n);
    for (auto& x : v) x = rng.uniform() * scale;
  };
  fill(m.inW, C, drive);
  fill(m.inB, C, 0.05f);
  const float fanConv = 1.0f / std::sqrt(2.0f * static_cast<float>(C));
  const float fan = 1.0f / std::sqrt(static_cast<float>(C));
  for (int d : dilations) {
    WaveNetLayer l;
    l.dilation = d;
    fill(l.convW, 2 * C * C * 2, 1.2f * fanConv);
    fill(l.convB, 2 * C, 0.05f);
    fill(l.mixW, C * C, 0.5f * fan);
    fill(l.mixB, C, 0.0f);
    fill(l.skipW, C * C, fan);
    fill(l.skipB, C, 0.0f);
    m.layers.push_back(std::move(l));
  }
  fill(m.headW, C, 1.5f * fan);
  m.headB = 0.0f;
  return m;
}

void WaveNetRunner::init(std::shared_ptr<const WaveNetModel> m) {
  m_ = std::move(m);
  hist_.clear();
  pos_.clear();
  for (const auto& l : m_->layers) {
    hist_.emplace_back(static_cast<size_t>(l.dilation) * static_cast<size_t>(m_->channels), 0.0f);
    pos_.push_back(0);
  }
}

void WaveNetRunner::reset() {
  for (auto& h : hist_) std::fill(h.begin(), h.end(), 0.0f);
  for (auto& p : pos_) p = 0;
}

float WaveNetRunner::tick(float s) {
  const WaveNetModel& m = *m_;
  const int C = m.channels;
  float x[kMaxModelChannels], skip[kMaxModelChannels], a[kMaxModelChannels];
  float z[2 * kMaxModelChannels];

  for (int c = 0; c < C; ++c) {
    x[c] = m.inW[static_cast<size_t>(c)] * s + m.inB[static_cast<size_t>(c)];
    skip[c] = 0.0f;
  }

  for (size_t li = 0; li < m.layers.size(); ++li) {
    const WaveNetLayer& l = m.layers[li];
    float* ring = hist_[li].data() + static_cast<size_t>(pos_[li]) * static_cast<size_t>(C);  // x from d samples ago

    for (int oc = 0; oc < 2 * C; ++oc) {
      const float* w = &l.convW[static_cast<size_t>(oc) * static_cast<size_t>(C) * 2];
      float acc = l.convB[static_cast<size_t>(oc)];
      for (int ic = 0; ic < C; ++ic) acc += w[ic * 2] * x[ic] + w[ic * 2 + 1] * ring[ic];
      z[oc] = acc;
    }
    for (int c = 0; c < C; ++c) ring[c] = x[c];  // store the layer input for t+d
    if (++pos_[li] >= l.dilation) pos_[li] = 0;

    for (int c = 0; c < C; ++c) a[c] = std::tanh(z[c]) / (1.0f + std::exp(-z[C + c]));

    for (int oc = 0; oc < C; ++oc) {
      const float* sw = &l.skipW[static_cast<size_t>(oc) * static_cast<size_t>(C)];
      const float* mw = &l.mixW[static_cast<size_t>(oc) * static_cast<size_t>(C)];
      float sa = l.skipB[static_cast<size_t>(oc)], ma = l.mixB[static_cast<size_t>(oc)];
      for (int ic = 0; ic < C; ++ic) {
        sa += sw[ic] * a[ic];
        ma += mw[ic] * a[ic];
      }
      skip[oc] += sa;
      x[oc] += ma;
    }
  }

  float y = m.headB;
  for (int c = 0; c < C; ++c) y += m.headW[static_cast<size_t>(c)] * std::tanh(skip[c]);
  return y;
}

std::shared_ptr<const WaveNetModel> loadModel(const std::string& spec, const std::string& baseDir, std::string* err) {
  if (spec.rfind("builtin:", 0) == 0) {
    const std::string n = spec.substr(8);
    const std::vector<int> dil{1, 2, 4, 8, 16, 32, 64, 128};
    if (n == "demo_clean") return std::make_shared<WaveNetModel>(WaveNetModel::makeDemo("clean", 8, dil, 1001));
    if (n == "demo_crunch") return std::make_shared<WaveNetModel>(WaveNetModel::makeDemo("crunch", 8, dil, 2002));
    if (n == "demo_lead") return std::make_shared<WaveNetModel>(WaveNetModel::makeDemo("lead", 12, dil, 3003));
    if (err) *err = "unknown built-in model '" + spec + "'";
    return nullptr;
  }
  std::string path = spec;
  if (!spec.empty() && spec[0] != '/' && !baseDir.empty()) path = baseDir + "/" + spec;
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    if (err) *err = "cannot open model file '" + path + "'";
    return nullptr;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  try {
    auto m = std::make_shared<WaveNetModel>();
    if (!WaveNetModel::fromJson(Json::parse(ss.str()), *m, err)) return nullptr;
    return m;
  } catch (const std::exception& e) {
    if (err) *err = std::string("model parse error: ") + e.what();
    return nullptr;
  }
}

}  // namespace pedal

namespace pedal {

std::unique_ptr<NeuralRunner> WaveNetModel::makeRunner(const std::shared_ptr<const NeuralModel>& self) const {
  auto r = std::make_unique<WaveNetRunner>();
  r->init(std::static_pointer_cast<const WaveNetModel>(self));
  return r;
}

}  // namespace pedal

namespace pedal {

std::shared_ptr<const NeuralModel> loadNeuralModel(const std::string& spec, const std::string& baseDir, std::string* err) {
  if (spec.rfind("builtin:", 0) != 0) {
    std::string path = spec;
    if (!spec.empty() && spec[0] != '/' && !baseDir.empty()) path = baseDir + "/" + spec;
    std::ifstream f(path, std::ios::binary);
    if (f) {
      std::stringstream ss;
      ss << f.rdbuf();
      try {
        const Json doc = Json::parse(ss.str());
        if (isNamFile(doc)) {
          const size_t slash = path.find_last_of('/');
          return loadNamModel(doc, slash == std::string::npos ? path : path.substr(slash + 1), err);
        }
      } catch (const std::exception&) {
        // fall through: loadModel reports the parse error in its own words
      }
    }
  }
  return loadModel(spec, baseDir, err);
}

}  // namespace pedal
