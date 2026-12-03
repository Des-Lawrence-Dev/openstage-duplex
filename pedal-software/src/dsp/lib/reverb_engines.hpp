// Reverb engine family: feedback-delay-network (rooms, halls, plates, gated, grainy, shimmer) and
// dispersive spring-tank model.  MIT licence, original implementation.
//
// FDN: N delay lines (Householder feedback matrix), per-line one-pole absorption filters set from a low-frequency
//      T60 and a high/low T60 ratio (Jot's design), input allpass diffusion, tapped early reflections, slow
//      delay modulation against metallic ringing, pre-delay, optional gate (non-linear gated programs),
//      optional octave-up pitch shifter in the loop (shimmer), optional converter limiting (grainy budget units),
//      optional feedback delay tap (reverb+delay programs).
// Spring: two parallel spring paths, each a delay loop containing a cascade of first-order allpass sections
//      (frequency-dependent group delay -> the characteristic chirp / "drip") plus low-pass loss; input drive
//      ("dwell") overdrives a soft clipper so hard notes "boing".
#pragma once
#include "pedal_dsp.hpp"
#include <cstdint>
#include <vector>

namespace plib::reverb {
using namespace plib::dsp;

enum { kDecay = 0, kTone = 1, kMix = 2, kPreDelay = 3, kAux2 = 4, kAux3 = 5, kNumParams = 6 };
enum VoiceType { kFDN = 0, kSpring = 1 };

struct ReverbVoice {
  int type = kFDN;
  // ---- FDN ----
  int lines = 8; float baseMs = 45.f;                   // mean line length (scaled by the Size control)
  float t60Min = 0.4f, t60Max = 6.f, hfRatio = 0.4f;   // low-frequency T60 range, T60(Nyquist)/T60(DC)
  float diffusion = 0.65f; float erGain = 0.f, erSpreadMs = 70.f; int erTaps = 0;
  float modDepth = 1.5f, modRate = 0.35f;              // line modulation (samples, Hz)
  float hpHz = 120.f, lpMinHz = 2500.f, lpMaxHz = 14000.f;
  float preMaxMs = 120.f;
  float shimmer = 0.f;                                  // octave-up feedback amount (0 = off)
  float gateHoldMinMs = 0.f, gateHoldMaxMs = 0.f;       // >0 enables the gate
  float bits = 0.f, holdHz = 0.f;                       // grainy converter limits
  float echoMs = 0.f, echoFb = 0.f;                     // feedback delay tap inside the reverb input (verb-delay)
  float flerb = 0.f;                                    // flanger-in-reverb depth (ms), 0 = off
  // ---- spring ----
  float spring1Ms = 33.f, spring2Ms = 41.f; int dispN = 70; float dispA = -0.62f;
  float loopFbMin = 0.55f, loopFbMax = 0.9f, springLpHz = 4200.f, dwell = 1.5f;
  float wetGain = 1.f;
};

struct ReverbCfg {
  int numVoices = 1; int aux2Role = 0;  // 0 none, 1 voice select, 2 size
  int aux3Role = 0;                      // 0 none, 1 shimmer amount, 2 modulation depth, 3 gate hold, 4 spring dwell
  float outTrim = 1.f;
  ReverbVoice v[4];
};

struct Flt1 : OnePole {
  double last = -1;
  float lpF(float x, double fc, double fs) { if (std::fabs(fc - last) > 1e-3 * last) { setCutoff(fc, fs); last = fc; } return lp(x); }
  float hpF(float x, double fc, double fs) { return x - lpF(x, fc, fs); }
  void resetAll() { reset(); last = -1; }
};

struct DelayBuf {
  std::vector<float> b; size_t m = 0, w = 0;
  void init(size_t n) { size_t s = 1; while (s < n + 4) s <<= 1; b.assign(s, 0.f); m = s - 1; w = 0; }
  void clear() { std::fill(b.begin(), b.end(), 0.f); w = 0; }
  inline void push(float x) { w = (w + 1) & m; b[w] = x; }
  inline float tap(double d) const {  // linear interpolation, d >= 1 samples behind newest
    const double p = static_cast<double>(w) - d; const double fl = std::floor(p); const float f = static_cast<float>(p - fl);
    const size_t i = static_cast<size_t>(static_cast<int64_t>(fl)) & m; return b[i] + f * (b[(i + 1) & m] - b[i]);
  }
};

struct Allpass1 { float x1 = 0, y1 = 0; inline float tick(float x, float a) { float y = a * x + x1 - a * y1; x1 = x; y1 = y; return y; } void reset() { x1 = y1 = 0; } };

// granular octave-up shifter (two crossfaded taps on a sawtooth-swept delay)
struct PitchUp {
  DelayBuf d; double ph = 0; double win = 2048;
  void init(double fs) { win = 0.06 * fs; d.init(static_cast<size_t>(win * 2 + 16)); ph = 0; }
  void reset() { d.clear(); ph = 0; }
  inline float tick(float x) {
    d.push(x); ph += 1.0 / win; if (ph >= 1.0) ph -= 1.0;
    double p2 = ph + 0.5; if (p2 >= 1.0) p2 -= 1.0;
    const float w1 = std::sin(static_cast<float>(kPi * ph)), w2 = std::sin(static_cast<float>(kPi * p2));
    return w1 * w1 * d.tap(win * (1.0 - ph) + 1.0) + w2 * w2 * d.tap(win * (1.0 - p2) + 1.0);  // delay shrinks 1 sample/sample => x2 pitch
  }
};

class ReverbEngine {
 public:
  void prepare(const ReverbCfg& c, double fs) {
    c_ = c; fs_ = fs;
    for (int l = 0; l < 8; ++l) line_[l].init(static_cast<size_t>(0.6 * fs));
    pre_.init(static_cast<size_t>(0.5 * fs)); er_.init(static_cast<size_t>(0.4 * fs)); echo_.init(static_cast<size_t>(1.2 * fs));
    for (int i = 0; i < 4; ++i) apBuf_[i].init(static_cast<size_t>(0.05 * fs));
    for (int s = 0; s < 2; ++s) spBuf_[s].init(static_cast<size_t>(0.12 * fs));
    pitch_.init(fs); for (auto& s : sm_) s.init(0.5f, 20.f, static_cast<float>(fs));
    reset();
  }
  void reset() {
    for (auto& l : line_) { l.clear(); } 
    pre_.clear(); er_.clear(); echo_.clear(); 
    for (auto& a : apBuf_) { a.clear(); } 
    for (auto& s : spBuf_) { s.clear(); }
    for (auto& f : lineLp_) { f = 0.f; } 
    for (auto& f : tone_) { f.resetAll(); }
    hp_.resetAll(); pitch_.reset(); 
    for (auto& a : disp_[0]) { a.reset(); } 
    for (auto& a : disp_[1]) { a.reset(); }
    for (auto& a : apState_) { a = 0.f; } 
    for (auto& f : spLp_) { f.resetAll(); }
    lfo_ = 0; gate_ = 0; holdLeft_ = 0; env_ = 0; hold_ = 0; holdCnt_ = 0; fbPrev_ = 0; shimOut_ = 0;
    for (auto& f : inLp_) { f.resetAll(); }
    flerbPh_ = 0; flerbBuf_.clear();
  }
  void setParam(int i, float v) { if (i >= 0 && i < kNumParams) sm_[i].target = clamp01(v); }
  void snapParams() { for (auto& s : sm_) s.cur = s.target; cur_ = voiceIndex(); }
  float latencySamples() const { return 0.f; }
  void process(const float* in, float* out, int n) { for (int i = 0; i < n; ++i) out[i] = tick(in[i]); }

 private:
  ReverbCfg c_; double fs_ = 48000; Smoothed sm_[kNumParams]; int cur_ = 0;
  DelayBuf line_[8], pre_, er_, echo_, apBuf_[4], spBuf_[2], flerbBuf_;
  float lineLp_[8] = {}; Flt1 tone_[2], hp_, spLp_[2], inLp_[2]; PitchUp pitch_; Allpass1 disp_[2][160];
  float apState_[4] = {}; double lfo_ = 0, flerbPh_ = 0; float gate_ = 0, env_ = 0, hold_ = 0, fbPrev_ = 0, shimOut_ = 0; float holdLeft_ = 0; int holdCnt_ = 0;

  // line lengths in ms (mutually prime-ish ratios), scaled to baseMs mean
  static constexpr double kRatio[8] = {0.62, 0.74, 0.85, 0.96, 1.07, 1.19, 1.31, 1.46};
  static constexpr double kApMs[4] = {4.7, 6.9, 9.7, 13.1};
  static constexpr double kEr[12][2] = {{0.07, 0.8}, {0.11, -0.7}, {0.16, 0.65}, {0.22, -0.6}, {0.29, 0.55}, {0.37, -0.5}, {0.46, 0.45}, {0.57, -0.4}, {0.69, 0.35}, {0.82, -0.3}, {0.93, 0.25}, {1.0, -0.2}};

  int voiceIndex() const { if (c_.aux2Role != 1 || c_.numVoices <= 1) return 0; return std::min(c_.numVoices - 1, static_cast<int>(sm_[kAux2].target * c_.numVoices)); }
  float rnd() { rng_ = rng_ * 1664525u + 1013904223u; return (static_cast<int32_t>(rng_) >> 8) * (1.f / 8388608.f); }
  uint32_t rng_ = 99u;

  float tick(float x) {
    for (auto& s : sm_) s.next();
    cur_ = voiceIndex(); const ReverbVoice& v = c_.v[cur_];
    const float decay = sm_[kDecay].cur, tone = sm_[kTone].cur, mix = sm_[kMix].cur;
    float wet = (v.type == kSpring) ? tickSpring(v, x, decay, tone) : tickFdn(v, x, decay, tone);
    return (x + mix * 1.2f * wet * v.wetGain) * c_.outTrim;
  }

  float tickSpring(const ReverbVoice& v, float x, float decay, float tone) {
    const float dwell = (c_.aux3Role == 4) ? 0.5f + 3.f * sm_[kAux3].cur : v.dwell;
    const float u = std::tanh(dwell * x * 2.f) / std::max(0.7f, std::tanh(dwell * 2.f * 0.2f) * 3.5f) * 1.6f;
    const float fb = lerp(v.loopFbMin, v.loopFbMax, decay);
    const float lpc = lerpLog(1800.f, v.springLpHz * 1.6f, tone);
    const double nScale = fs_ / 48000.0; const int N = std::min(150, std::max(4, static_cast<int>(v.dispN * nScale)));
    float out = 0.f; const double ms[2] = {v.spring1Ms, v.spring2Ms};
    for (int s = 0; s < 2; ++s) {
      float r = spBuf_[s].tap(ms[s] * 1e-3 * fs_);
      for (int k = 0; k < N; ++k) r = disp_[s][k].tick(r, v.dispA);
      r = spLp_[s].lpF(r, lpc, fs_);
      spBuf_[s].push(flushDenormal(u * (s ? 0.8f : 1.f) + fb * r));
      out += (s ? 0.8f : 1.f) * r;
    }
    return hp_.hpF(out * 0.5f, 90.0, fs_);
  }

  float tickFdn(const ReverbVoice& v, float x, float decay, float tone) {
    const int N = v.lines;
    const float size = (c_.aux2Role == 2) ? lerp(0.5f, 1.6f, sm_[kAux2].cur) : 1.f;
    const float t60 = lerpLog(v.t60Min, v.t60Max, decay);
    const float shim = (c_.aux3Role == 1) ? sm_[kAux3].cur * 0.5f : std::min(0.5f, v.shimmer);
    const float modScale = (c_.aux3Role == 2) ? sm_[kAux3].cur * 2.f : 1.f;
    // input conditioning: grainy converter limit, pre-delay, optional echo tap, diffusion
    float in = x;
    if (v.bits > 0) { if (++holdCnt_ >= std::max(1, static_cast<int>(fs_ / v.holdHz))) { holdCnt_ = 0; const float q = std::pow(2.f, v.bits - 1.f); hold_ = std::round(inLp_[0].lpF(x, 0.42 * v.holdHz, fs_) * q) / q; } in = hold_; }
    pre_.push(in); in = pre_.tap(std::max(1.0, sm_[kPreDelay].cur * v.preMaxMs * 1e-3 * fs_));
    if (v.echoMs > 0) { const float e = echo_.tap(v.echoMs * 1e-3 * fs_); echo_.push(in + e * v.echoFb); in += e * 0.7f; }
    // early reflections from the dry input
    float erOut = 0.f;
    if (v.erTaps > 0) { er_.push(in); const double spread = v.erSpreadMs * 1e-3 * fs_ * size; for (int t = 0; t < v.erTaps; ++t) erOut += static_cast<float>(kEr[t][1]) * er_.tap(std::max(1.0, kEr[t][0] * spread)); erOut *= v.erGain / std::sqrt(static_cast<float>(v.erTaps)); }
    // gated programs: wet is only available while the gate envelope is open
    float gateGain = 1.f;
    if (v.gateHoldMaxMs > 0) {
      const float a = std::fabs(x); env_ += ((a > env_) ? 0.05f : 0.001f) * (a - env_);
      const float holdMs = lerp(v.gateHoldMinMs, v.gateHoldMaxMs, (c_.aux3Role == 3) ? sm_[kAux3].cur : 0.5f);
      if (env_ > 0.02f) holdLeft_ = holdMs * 1e-3f * static_cast<float>(fs_);
      const float target = (holdLeft_ > 0) ? 1.f : 0.f; if (holdLeft_ > 0) holdLeft_ -= 1.f;
      gate_ += (target > gate_ ? 0.01f : 0.0015f) * (target - gate_); gateGain = gate_;
    }
    // shimmer: octave-up of the previous wet output re-enters the network
    float feed = in + (shim > 0 ? shimOut_ * shim : 0.f);
    // diffusion allpasses
    const float ac = 0.35f + 0.4f * v.diffusion;
    for (int a = 0; a < 4; ++a) { const double d = kApMs[a] * 1e-3 * fs_; const float bo = apBuf_[a].tap(d); const float y = bo - ac * feed; apBuf_[a].push(feed + ac * y); feed = y; }
    // network
    lfo_ += v.modRate / fs_; if (lfo_ > 1) lfo_ -= 1;
    float s[8], sum = 0.f;
    for (int l = 0; l < N; ++l) {
      const double len = v.baseMs * size * kRatio[l * 8 / N] * 1e-3 * fs_;
      const double mod = v.modDepth * modScale * std::sin(2 * kPi * (lfo_ + l * 0.173));
      s[l] = line_[l].tap(std::max(2.0, len + mod));
      const float gdc = std::pow(10.f, -3.f * static_cast<float>(len / fs_) / t60);
      const float gpi = std::pow(10.f, -3.f * static_cast<float>(len / fs_) / (t60 * v.hfRatio));
      const float r = gpi / gdc, p = (1.f - r) / (1.f + r);
      lineLp_[l] = (1.f - p) * s[l] + p * lineLp_[l];   // absorption filter state (output of H without the gain)
      s[l] = lineLp_[l] * gdc; sum += s[l];
    }
    const float h = 2.f * sum / static_cast<float>(N), inj = feed;
    float out = erOut;
    for (int l = 0; l < N; ++l) { line_[l].push(flushDenormal(s[l] - h + (l & 1 ? 0.5f : 1.f) * inj * 0.5f)); out += ((l & 1) ? -1.f : 1.f) * s[l]; }
    out *= 0.6f / std::sqrt(static_cast<float>(N) * 0.25f);
    if (shim > 0) shimOut_ = std::tanh(pitch_.tick(out));
    if (v.flerb > 0) { flerbBuf_.b.size() ? (void)0 : flerbBuf_.init(static_cast<size_t>(0.02 * fs_)); flerbBuf_.push(out); flerbPh_ += 0.3 / fs_; if (flerbPh_ > 1) flerbPh_ -= 1; out += 0.7f * flerbBuf_.tap(std::max(2.0, (0.004 + v.flerb * 1e-3 * (0.5 + 0.5 * std::sin(2 * kPi * flerbPh_))) * fs_)); }
    float y = out * gateGain;
    y = hp_.hpF(y, v.hpHz, fs_);
    const float lpc = lerpLog(v.lpMinHz, v.lpMaxHz, tone);
    return tone_[1].lpF(tone_[0].lpF(y, lpc, fs_), lpc, fs_);
  }
};

}  // namespace plib::reverb
