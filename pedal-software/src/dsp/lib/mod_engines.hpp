// Modulation engine family: chorus (single/dual line), flanger, phaser, uni-vibe style phase-shifter, pitch vibrato,
// tremolo (optical / bias / simple), rotary speaker.  MIT licence, original implementation.
//  * Chorus/flanger/vibrato: Hermite-interpolated modulated delay; BBD-style band-limiting of the wet path; signed feedback.
//  * Phaser: cascade of first-order allpass sections (TPT-stable coefficients refreshed at control rate), exponential sweep,
//            optional per-stage frequency staggering (uni-vibe), feedback with soft limiting.
//  * Tremolo: optical (lamp inertia + photocell curve), bias (asymmetric gain + soft saturation), or simple LFO shapes.
//  * Rotary: 800 Hz crossover; horn and drum each a modulated-delay Doppler + directional amplitude modulation with
//            independent rotor inertia (speed ramps) - mono mic approximation.
#pragma once
#include "pedal_dsp.hpp"
#include <cstdint>
#include <vector>

namespace plib::mod {
using namespace plib::dsp;

enum { kRate = 0, kDepth = 1, kMix = 2, kTone = 3, kAux2 = 4, kAux3 = 5, kNumParams = 6 };
enum VoiceType { kChorus = 0, kFlanger = 1, kPhaser = 2, kVibe = 3, kVibrato = 4, kTremolo = 5, kRotary = 6 };
enum TremKind { kTremOptical = 0, kTremBias = 1, kTremSimple = 2 };

struct ModVoice {
  int type = kChorus; int lfoShape = 0;               // 0 sine, 1 triangle
  float lfoMinHz = 0.2f, lfoMaxHz = 6.f;
  // delay-based (chorus / flanger / vibrato)
  float centerMs = 7.f, depthMs = 3.f, centerMaxMs = 0.f;   // centerMaxMs>0: aux3 sweeps the centre delay (manual control)
  int dual = 0; float dualRatio = 1.37f;                      // second line with phase-opposed LFO at a different rate
  float fbMax = 0.f; int fbSigned = 0;                        // feedback; signed => aux2 centre is zero
  float bwHz = 9000.f;                                        // wet-path band limit (BBD-like)
  float satDrive = 0.f;
  // phaser / vibe
  int stages = 4; float fMinHz = 100.f, fMaxHz = 3500.f; float spread[8] = {1, 1, 1, 1, 1, 1, 1, 1};
  float lampMs = 0.f;                                         // lamp inertia (vibe, optical trem)
  // tremolo
  int tremKind = kTremSimple; float tremBias = 0.f;
  // rotary
  float hornSlowHz = 0.8f, hornFastHz = 6.7f, drumSlowHz = 0.67f, drumFastHz = 5.7f, hornRampS = 1.0f, drumRampS = 4.5f;
  float hornDopMs = 0.55f, drumDopMs = 0.3f, hornAm = 0.5f, drumAm = 0.35f, xoverHz = 800.f;
  // output
  int fixedWet = 0;                                           // 1: output is wet only (vibrato / tremolo / rotary), mix ignored
  float toneMinHz = 3000.f, toneMaxHz = 16000.f; float wetGain = 1.f; float drySub = 1.f;
};

struct ModCfg {
  int numVoices = 1; int aux2Role = 0;   // 0 none, 1 voice select, 2 feedback / resonance, 3 speed (rotary)
  int aux3Role = 0;                      // 0 none, 1 manual (centre delay), 2 wave shape, 3 stage-count select
  float outTrim = 1.f;
  ModVoice v[4];
};

struct Flt2 : OnePole {
  double last = -1;
  float lpF(float x, double fc, double fs) { if (std::fabs(fc - last) > 1e-3 * last) { setCutoff(fc, fs); last = fc; } return lp(x); }
  void resetAll() { reset(); last = -1; }
};
struct Buf {
  std::vector<float> b; size_t m = 0, w = 0;
  void init(size_t n) { size_t s = 1; while (s < n + 8) s <<= 1; b.assign(s, 0.f); m = s - 1; w = 0; }
  void clear() { std::fill(b.begin(), b.end(), 0.f); w = 0; }
  void push(float x) { w = (w + 1) & m; b[w] = x; }
  float tap(double d) const {  // Hermite, d >= 2 samples behind newest
    d = std::max(d, 2.0); const double p = static_cast<double>(w) - d, fl = std::floor(p); const float f = static_cast<float>(p - fl);
    const size_t i = static_cast<size_t>(static_cast<int64_t>(fl)) & m;
    const float xm1 = b[(i - 1) & m], x0 = b[i], x1 = b[(i + 1) & m], x2 = b[(i + 2) & m];
    return ((((0.5f * (x2 - xm1) + 1.5f * (x0 - x1)) * f + (xm1 - 2.5f * x0 + 2.f * x1 - 0.5f * x2)) * f + 0.5f * (x1 - xm1)) * f + x0);
  }
};
struct AP1 { float z = 0; inline float tick(float x, float a) { float y = a * x + z; z = x - a * y; return y; } void reset() { z = 0; } };

class ModEngine {
 public:
  void prepare(const ModCfg& c, double fs) {
    c_ = c; fs_ = fs; for (auto& b : line_) b.init(static_cast<size_t>(0.06 * fs));
    for (auto& s : sm_) s.init(0.5f, 15.f, static_cast<float>(fs));
    horn_.init(static_cast<size_t>(0.01 * fs)); drum_.init(static_cast<size_t>(0.01 * fs)); reset();
  }
  void reset() {
    for (auto& b : line_) { b.clear(); }
    horn_.clear(); drum_.clear();
    for (auto& f : bw_) { f.resetAll(); }
    toneF_[0].resetAll(); toneF_[1].resetAll();
    for (auto& a : ap_) { a.reset(); }
    fbState_ = 0; lamp_ = 0; ph_[0] = ph_[1] = 0; hornPh_ = drumPh_ = 0; hornHz_ = drumHz_ = -1;
    xo_[0].resetAll(); xo_[1].resetAll(); xoHi_[0].resetAll(); xoHi_[1].resetAll(); ctl_ = 0;
  }
  void setParam(int i, float v) { if (i >= 0 && i < kNumParams) sm_[i].target = clamp01(v); }
  void snapParams() { for (auto& s : sm_) s.cur = s.target; cur_ = voiceIndex(); hornHz_ = drumHz_ = -1; refresh(); }
  float latencySamples() const { return 0.f; }
  void process(const float* in, float* out, int n) { for (int i = 0; i < n; ++i) out[i] = tick(in[i]); }

 private:
  ModCfg c_; double fs_ = 48000; Smoothed sm_[kNumParams]; int cur_ = 0;
  Buf line_[2], horn_, drum_; Flt2 bw_[2], toneF_[2], xo_[2], xoHi_[2]; AP1 ap_[8]; float apA_[8] = {};
  float fbState_ = 0, lamp_ = 0; double ph_[2] = {0, 0}, hornPh_ = 0, drumPh_ = 0; double hornHz_ = -1, drumHz_ = -1; int ctl_ = 0;

  int voiceIndex() const { if (c_.aux2Role != 1 || c_.numVoices <= 1) return 0; return std::min(c_.numVoices - 1, static_cast<int>(sm_[kAux2].target * c_.numVoices)); }
  static float tri(double ph) { return static_cast<float>(4.0 * std::fabs(ph - 0.5) - 1.0); }   // -1..1, starts at +1? (ph=0 -> +1)
  float lfo(double ph, int s) const { return s ? -tri(ph) : std::sin(static_cast<float>(2 * kPi * ph)); }

  void refresh() { ctl_ = 0; }

  float tick(float x) {
    for (auto& s : sm_) s.next();
    cur_ = voiceIndex(); const ModVoice& v = c_.v[cur_];
    const float rateC = sm_[kRate].cur, depth = sm_[kDepth].cur, mix = sm_[kMix].cur, tone = sm_[kTone].cur;
    const float a2 = sm_[kAux2].cur, a3 = sm_[kAux3].cur;
    const double rate = lerpLog(v.lfoMinHz, std::max(v.lfoMaxHz, v.lfoMinHz * 1.0001f), rateC);
    float wet = 0.f, y = 0.f;
    switch (v.type) {
      case kChorus: case kFlanger: case kVibrato: {
        ph_[0] += rate / fs_; if (ph_[0] >= 1) ph_[0] -= 1;
        double centre = v.centerMs;
        if (c_.aux3Role == 1 && v.centerMaxMs > 0) centre = lerpLog(v.centerMs, v.centerMaxMs, a3);
        float fb = 0.f;
        if (v.fbMax > 0) { const float k = (c_.aux2Role == 2) ? ((v.fbSigned ? (a2 * 2.f - 1.f) : a2) * v.fbMax) : v.fbMax; fb = fbState_ * k; }
        line_[0].push(x + fb);
        const double d1 = (centre + v.depthMs * depth * lfo(ph_[0], v.lfoShape)) * 1e-3 * fs_;
        wet = line_[0].tap(d1);
        if (v.dual) {
          ph_[1] += rate * v.dualRatio / fs_; if (ph_[1] >= 1) ph_[1] -= 1;
          line_[1].push(x);
          const double d2 = (centre + v.depthMs * depth * -lfo(ph_[1], v.lfoShape)) * 1e-3 * fs_;
          wet = 0.5f * (wet + line_[1].tap(d2));
        }
        wet = bw_[1].lpF(bw_[0].lpF(wet, v.bwHz, fs_), v.bwHz, fs_);
        if (v.satDrive > 0) wet = std::tanh(v.satDrive * wet) / v.satDrive;
        fbState_ = flushDenormal(std::fmax(-3.f, std::fmin(3.f, wet)));
        break;
      }
      case kPhaser: case kVibe: {
        ph_[0] += rate / fs_; if (ph_[0] >= 1) ph_[0] -= 1;
        int N = v.stages; if (c_.aux3Role == 3) N = std::max(2, std::min(8, 2 * (1 + static_cast<int>(a3 * 3.99f))));
        float s;
        if (v.type == kVibe) {  // lamp inertia: asymmetric one-pole on a rectified-sine drive, then photocell curve
          const float drv = 0.5f + 0.5f * std::sin(static_cast<float>(2 * kPi * ph_[0]));
          const float k = 1.f - std::exp(-1.f / (0.001f * std::max(v.lampMs, 0.5f) * static_cast<float>(fs_)));
          lamp_ += (drv > lamp_ ? k * 2.f : k * 0.7f) * (drv - lamp_); s = std::pow(clamp01(lamp_), 0.75f);
        } else s = 0.5f + 0.5f * lfo(ph_[0], v.lfoShape);
        const float sweep = clamp01(0.5f + (s - 0.5f) * (0.2f + 0.8f * depth * 1.25f));
        if ((ctl_++ & 7) == 0)
          for (int i = 0; i < N; ++i) { const double f = std::min(0.45 * fs_, static_cast<double>(lerpLog(v.fMinHz, v.fMaxHz, sweep) * v.spread[i])); const double t = std::tan(kPi * f / fs_); apA_[i] = static_cast<float>((t - 1.0) / (t + 1.0)); }
        const float fbk = v.fbMax * ((c_.aux2Role == 2) ? (v.fbSigned ? (a2 * 2.f - 1.f) : a2) : 1.f);
        float z = x + fbState_ * fbk;
        for (int i = 0; i < N; ++i) z = ap_[i].tick(z, apA_[i]);
        fbState_ = flushDenormal(std::fmax(-3.f, std::fmin(3.f, std::tanh(z))));
        wet = z; break;
      }
      case kTremolo: {
        ph_[0] += rate / fs_; if (ph_[0] >= 1) ph_[0] -= 1;
        float l = lfo(ph_[0], v.lfoShape);
        if (c_.aux3Role == 2) { const float sq = std::tanh(4.f * l); l = lerp(l, sq, a3); }
        float g;
        if (v.tremKind == kTremOptical) {
          const float drv = 0.5f + 0.5f * l; const float k = 1.f - std::exp(-1.f / (0.001f * std::max(v.lampMs, 0.5f) * static_cast<float>(fs_)));
          lamp_ += (drv > lamp_ ? k * 1.5f : k * 0.5f) * (drv - lamp_);
          g = 1.f - depth * (1.f - 1.f / (1.f + 8.f * clamp01(lamp_) * clamp01(lamp_))) * 1.15f;
        } else if (v.tremKind == kTremBias) {
          const float m = 0.5f + 0.5f * l; g = 1.f - depth * m * m * (1.5f - 0.5f * m);  // pulsing, asymmetric
          g = std::max(g, 0.0f);
        } else { g = 1.f - depth * (0.5f - 0.5f * l); }
        y = x * g;
        if (v.tremKind == kTremBias) y = std::tanh(1.4f * y + v.tremBias * (1.f - g)) / 1.4f;
        wet = y; break;
      }
      case kRotary: {
        const float sp = (c_.aux2Role == 3) ? a2 : 1.f;       // 0 slow .. 1 fast (ramped by rotor inertia)
        const double hT = lerp(v.hornSlowHz, v.hornFastHz, sp), dT = lerp(v.drumSlowHz, v.drumFastHz, sp);
        if (hornHz_ < 0) { hornHz_ = hT; drumHz_ = dT; }
        hornHz_ += (hT - hornHz_) / (v.hornRampS * fs_); drumHz_ += (dT - drumHz_) / (v.drumRampS * fs_);
        hornPh_ += hornHz_ / fs_; if (hornPh_ >= 1) hornPh_ -= 1; drumPh_ += drumHz_ / fs_; if (drumPh_ >= 1) drumPh_ -= 1;
        const float lo = xo_[1].lpF(xo_[0].lpF(x, v.xoverHz, fs_), v.xoverHz, fs_);
        const float hi = x - lo;
        horn_.push(hi); drum_.push(lo);
        const float hs = std::sin(static_cast<float>(2 * kPi * hornPh_)), ds = std::sin(static_cast<float>(2 * kPi * drumPh_ + 1.1));
        const double dh = (0.0015 + depth * v.hornDopMs * 1e-3 * hs) * fs_, dd = (0.0015 + depth * v.drumDopMs * 1e-3 * ds) * fs_;
        const float hg = 1.f - depth * v.hornAm * (0.5f - 0.5f * std::cos(static_cast<float>(2 * kPi * hornPh_ + 0.6f)));
        const float dg = 1.f - depth * v.drumAm * (0.5f - 0.5f * std::cos(static_cast<float>(2 * kPi * drumPh_ + 2.0f)));
        const float bal = tone;  // horn/drum balance
        wet = 2.f * ((1.f - bal) * dg * drum_.tap(dd) + bal * hg * horn_.tap(dh)) ; break;
      }
    }
    const float lpc = lerpLog(v.toneMinHz, v.toneMaxHz, (v.type == kRotary) ? 1.f : tone);
    if (v.type != kTremolo && v.type != kRotary) wet = toneF_[1].lpF(toneF_[0].lpF(wet, lpc, fs_), lpc, fs_);
    wet *= v.wetGain;
    float out;
    if (v.fixedWet) out = wet * (v.type == kTremolo ? 1.f : 1.f);
    else out = v.drySub * x + mix * wet;
    return out * c_.outTrim;
  }
};

}  // namespace plib::mod
