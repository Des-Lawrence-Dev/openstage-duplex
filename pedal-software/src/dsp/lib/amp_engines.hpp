// Guitar amplifier engine (heads and combos).  MIT licence, original implementation.
// Signal path (all at 4x oversampling):
//   guitar -> [input network] -> gain stages (triode waveshapers with asymmetry, grid conduction, coupling HP,
//   Miller LP, cathode-bypass shelf, optional bright cap / diode clippers) -> passive TMB TONE STACK (solved
//   transfer function with the published component values, Yeh/Smith form) -> recovery stage(s) -> master
//   -> power amp (soft push-pull / single-ended characteristic, supply sag, crossover) -> output transformer
//   (low-cut, resonant high roll-off) -> presence / resonance shelves.
// Parameter slots: 0 gain 1 bass 2 mid 3 treble 4 presence 5 master 6 voice/channel 7 extra 8 level.
#pragma once
#include "guitar_input.hpp"
#include "pedal_dsp.hpp"
#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>

namespace plib::amp {
using namespace plib::dsp;

constexpr int kNumParams = 9;
enum { kGain = 0, kBass, kMid, kTreble, kPresence, kMaster, kVoice, kExtra, kLevel };
enum StackKind { kStackNone = 0, kStackTMB, kStackBaxandall, kStackJames };
enum PowerKind { kPA_PushPull = 0, kPA_SingleEnded, kPA_SolidState };

struct StackParts { float R1, R2, R3, R4, C1, C2, C3; };  // ohms / farads, naming as in the published analysis
// gain stage: y = vmax*tanh-ish(x*g / vmax), asymmetric by bias; hp/lp in Hz (0 = off)
struct Stage { float gMin = 20, gMax = 20, vmax = 40, bias = 0.15f, hp = 40, lp = 14000, shelfHz = 0, shelfDb = 0, gridK = 2.0f; };
struct AmpVoice {
  int nPre = 2; Stage pre[4];          // before the tone stack; stage with index gainStage is controlled by the gain knob
  int gainStage = 1;
  float brightHz = 0, brightDb = 0;    // bright-cap shelf, strongest with gain low
  int diodeAfter = -1; float diodeV = 0.f;   // soft diode clipper after pre stage k (volts, 0 = none)
  int stackKind = kStackTMB; StackParts ts{250e3f, 1e6f, 25e3f, 56e3f, 250e-12f, 20e-9f, 20e-9f};
  float stackMidFixed = -1.f;          // >=0 = fixed mid knob (stacks without a mid control)
  int nPost = 1; Stage post[2];
  int masterLaw = 0;                   // 0 none, 1 pre-phase-inverter master, 2 post (attenuator)
  float masterDbMin = -40.f;
  float boostDb = 0.f;                 // fixed extra pre-gain (boost / bright switch)
  float contourDb = 0.f;               // mid-scoop depth available on the 'extra' knob (Mesa-style contour), 0 = none
  float gainRangeDb = 36.f;           // taper range of the gain pot (audio taper)
  float cutHz = 0.f;                   // Vox-style "cut" low-pass range top (extra knob), 0 = none
  float wetFxLevel = 0.f;
};
struct AmpCfg {
  int numVoices = 1; int voiceSel = 1;  // voiceSel: slot 6 selects voice
  int paKind = kPA_PushPull; float paGain = 3.0f, paVmax = 30.f, paP = 2.2f, paBias = 0.f, paCross = 0.02f, paSag = 0.2f, paSagRelMs = 120.f;
  float otHpHz = 55.f, otLpHz = 9000.f, otResDb = 2.0f, otResHz = 6500.f;  // transformer
  float presHz = 3800.f, presRangeDb = 9.f, resHz = 90.f, resRangeDb = 0.f, nfbPresBase = -3.f;
  float inputZ = 1e6f; float ssClipV = 0.f;
  float watts = 50.f; float targetRms = 0.16f;
  AmpVoice v[6];
};

struct Tone3 {  // 3rd-order IIR, TDF2, double
  double b[4] = {0, 0, 0, 0}, a[4] = {1, 0, 0, 0}, z[3] = {0, 0, 0};
  inline float process(float x) {
    const double y = b[0] * x + z[0]; z[0] = b[1] * x - a[1] * y + z[1]; z[1] = b[2] * x - a[2] * y + z[2]; z[2] = b[3] * x - a[3] * y; return static_cast<float>(y);
  }
  void reset() { z[0] = z[1] = z[2] = 0; }
};
// analog coefficients of the passive tone stack:  H(s) = (b1 s + b2 s^2 + b3 s^3) / (1 + a1 s + a2 s^2 + a3 s^3)
struct StackAnalog { double b1, b2, b3, a1, a2, a3; };
inline StackAnalog stackAnalog(const StackParts& p, double t, double m, double l) {
  const double R1 = p.R1, R2 = p.R2, R3 = p.R3, R4 = p.R4, C1 = p.C1, C2 = p.C2, C3 = p.C3, C123 = C1 * C2 * C3;
  StackAnalog s;
  s.b1 = t * C1 * R1 + m * C3 * R3 + l * (C1 * R2 + C2 * R2) + (C1 * R3 + C2 * R3);
  s.b2 = t * (C1 * C2 * R1 * R4 + C1 * C3 * R1 * R4) - m * m * (C1 * C3 * R3 * R3 + C2 * C3 * R3 * R3) + m * (C1 * C3 * R1 * R3 + C1 * C3 * R3 * R3 + C2 * C3 * R3 * R3) +
         l * (C1 * C2 * R1 * R2 + C1 * C2 * R2 * R4 + C1 * C3 * R2 * R4) + l * m * (C1 * C3 * R2 * R3 + C2 * C3 * R2 * R3) + (C1 * C2 * R1 * R3 + C1 * C2 * R3 * R4 + C1 * C3 * R3 * R4);
  s.b3 = l * m * (C123 * R1 * R2 * R3 + C123 * R2 * R3 * R4) - m * m * (C123 * R1 * R3 * R3 + C123 * R3 * R3 * R4) + m * (C123 * R1 * R3 * R3 + C123 * R3 * R3 * R4) +
         t * C123 * R1 * R3 * R4 - t * m * C123 * R1 * R3 * R4 + t * l * C123 * R1 * R2 * R4;
  s.a1 = (C1 * R1 + C1 * R3 + C2 * R3 + C2 * R4 + C3 * R4) + m * C3 * R3 + l * (C1 * R2 + C2 * R2);
  s.a2 = m * (C1 * C3 * R1 * R3 - C2 * C3 * R3 * R4 + C1 * C3 * R3 * R3 + C2 * C3 * R3 * R3) + l * m * (C1 * C3 * R2 * R3 + C2 * C3 * R2 * R3) - m * m * (C1 * C3 * R3 * R3 + C2 * C3 * R3 * R3) +
         l * (C1 * C2 * R1 * R2 + C1 * C2 * R2 * R4 + C1 * C3 * R2 * R4 + C2 * C3 * R2 * R4) +
         (C1 * C2 * R1 * R4 + C1 * C3 * R1 * R4 + C1 * C2 * R3 * R4 + C1 * C2 * R1 * R3 + C1 * C3 * R3 * R4 + C2 * C3 * R3 * R4);
  s.a3 = l * m * (C123 * R1 * R2 * R3 + C123 * R2 * R3 * R4) - m * m * (C123 * R1 * R3 * R3 + C123 * R3 * R3 * R4) + m * (C123 * R3 * R3 * R4 - C123 * R1 * R3 * R4 + C123 * R1 * R3 * R3) +
         l * C123 * R1 * R2 * R4 + C123 * R1 * R3 * R4;
  return s;
}
inline double stackMagnitude(const StackParts& p, double t, double m, double l, double f) {
  const StackAnalog s = stackAnalog(p, t, m, l); const double w = 2 * kPi * f;
  const std::complex<double> j(0, w), n = s.b1 * j + s.b2 * j * j + s.b3 * j * j * j, d = 1.0 + s.a1 * j + s.a2 * j * j + s.a3 * j * j * j; return std::abs(n / d);
}
inline void stackDigital(const StackParts& p, double t, double m, double l, double fs, Tone3& f) {
  const StackAnalog s = stackAnalog(p, t, m, l); const double c = 2.0 * fs; const double bs[4] = {0, s.b1, s.b2, s.b3}, as[4] = {1, s.a1, s.a2, s.a3};
  double N[4] = {0, 0, 0, 0}, D[4] = {0, 0, 0, 0};
  // s^k -> c^k (1-z)^k (1+z)^(3-k) in powers of z^-1
  for (int k = 0; k < 4; ++k) {
    double poly[4] = {1, 0, 0, 0}; auto mul = [&](double a0, double a1) { double r[4] = {0, 0, 0, 0}; for (int i = 0; i < 3; ++i) { r[i] += poly[i] * a0; r[i + 1] += poly[i] * a1; } for (int i = 0; i < 4; ++i) poly[i] = r[i]; };
    for (int i = 0; i < k; ++i) mul(1.0, -1.0);
    for (int i = 0; i < 3 - k; ++i) mul(1.0, 1.0);
    const double ck = std::pow(c, k); for (int i = 0; i < 4; ++i) { N[i] += bs[k] * ck * poly[i]; D[i] += as[k] * ck * poly[i]; }
  }
  for (int i = 0; i < 4; ++i) { f.b[i] = N[i] / D[0]; f.a[i] = D[i] / D[0]; }
}

struct Lp : OnePole { double fc = -1; float run(float x, double f, double fs) { if (f != fc) { setCutoff(f, fs); fc = f; } return lp(x); } void clear() { reset(); fc = -1; } };

class AmpEngine {
 public:
  void prepare(const AmpCfg& c, double fs) {
    c_ = c; fs_ = fs; fs4_ = 4.0 * fs; for (auto& s : sm_) s.init(0.5f, 15.f, static_cast<float>(fs));
    gi_.prepare(fs); os_.reset(); reset(); outTrim_ = 1.f; calibrated_ = false;
  }
  void reset() {
    os_.reset(); gi_.reset(); for (auto& l : lp_) l.clear(); for (auto& h : hp_) h.clear(); ts_.reset(); tsKey_ = -1e9; env_ = 0; sag_ = 1; for (auto& b : bq_) b.reset(); bqKey_ = -1e9; dcS_ = 0; cnt_ = 0; vsel_ = -1;
  }
  void setParam(int i, float v) { if (i >= 0 && i < kNumParams) sm_[i].target = clamp01(v); }
  void setDefaults(const float* d) { for (int i = 0; i < kNumParams; ++i) sm_[i].target = sm_[i].cur = d[i]; }
  void snapParams() { for (auto& s : sm_) s.cur = s.target; }
  void setGuitarInput(bool on, int pickup, float vol, float cableM) { gi_.configure(on, pickup, vol, cableM, c_.inputZ); }
  static constexpr float latencySamples() { return Oversampler4x::latencySamples(); }
  // render a 1 kHz tone at the current (default) settings and set output level so the model sits at a common nominal level
  void calibrate() {
    const float saveT[kNumParams] = {sm_[0].target, sm_[1].target, sm_[2].target, sm_[3].target, sm_[4].target, sm_[5].target, sm_[6].target, sm_[7].target, sm_[8].target};
    snapParams(); outTrim_ = 1.f; double acc = 0; const int N = static_cast<int>(0.35 * fs_);
    std::vector<float> in(N), out(N); for (int n = 0; n < N; ++n) in[n] = 0.1f * std::sin(2 * kPi * 1000.0 * n / fs_);
    process(in.data(), out.data(), N); int cntS = 0; for (int n = N / 2; n < N; ++n) { acc += out[n] * out[n]; ++cntS; }
    const double rms = std::sqrt(acc / cntS); outTrim_ = rms > 1e-9 ? static_cast<float>(c_.targetRms / rms) : 1.f; calibrated_ = true;
    for (int i = 0; i < kNumParams; ++i) sm_[i].target = saveT[i];
    reset();
    snapParams();
  }
  void process(const float* in, float* out, int n) {
    float x4[4], y4[4];
    for (int i = 0; i < n; ++i) {
      if (++cnt_ >= 32) { cnt_ = 0; for (auto& s : sm_) s.next(); control(); }
      const float xin = gi_.process(in[i]);
      os_.up(xin, x4);
      for (int k = 0; k < 4; ++k) y4[k] = tick4(x4[k]);
      out[i] = os_.down(y4) * outTrim_;
    }
  }

 private:
  AmpCfg c_; double fs_ = 48000, fs4_ = 192000; Smoothed sm_[kNumParams]; GuitarInput gi_; Oversampler4x os_;
  Lp lp_[32], hp_[2]; Tone3 ts_; double tsKey_ = -1e9; float env_ = 0, sag_ = 1; Biquad bq_[4]; double bqKey_ = -1e9; float dcS_ = 0; int cnt_ = 0, vsel_ = -1; float outTrim_ = 1.f; bool calibrated_ = false;
  // control-rate derived values
  float shelfG_[4] = {1, 1, 1, 1}, cutFc_ = 9000.f, presK_ = 0.f, resK_ = 0.f; float sharp_ = 0.5f, tb_ = 0.f, sagA_ = 0.f, sagR_ = 0.f; float adP_[6] = {0, 0, 0, 0, 0, 0};
  float gainLin_[4] = {1, 1, 1, 1}; float brightK_ = 0, masterG_ = 1, outLevel_ = 1, boostG_ = 1, paDrive_ = 1;

  const AmpVoice& voice() const { int v = 0; if (c_.numVoices > 1) v = std::min(c_.numVoices - 1, static_cast<int>(sm_[kVoice].target * c_.numVoices)); return c_.v[v]; }
  void control() {
    const AmpVoice& v = voice(); const float g = sm_[kGain].cur;
    for (int s = 0; s < v.nPre; ++s) { const Stage& st = v.pre[s];
      gainLin_[s] = (s == v.gainStage) ? std::max(st.gMax * dbToLin(-v.gainRangeDb * (1.f - g) * (1.f - 0.25f * g)), st.gMin * 0.1f) : st.gMin; }
    brightK_ = v.brightDb > 0 ? (dbToLin(v.brightDb * (1.f - g)) - 1.f) : 0.f;
    boostG_ = dbToLin(v.boostDb);
    masterG_ = (v.masterLaw == 0) ? 1.f : dbToLin(lerp(v.masterDbMin, 0.f, std::pow(sm_[kMaster].cur, 1.5f)));
    outLevel_ = dbToLin((sm_[kLevel].cur - 0.5f) * 24.f);
    // tone stack (knob tapers: bass audio, treble/mid linear)
    if (v.stackKind == kStackTMB) {
      const double t = sm_[kTreble].cur, l = std::pow(10.0, (sm_[kBass].cur - 1.0) * 3.0) * (sm_[kBass].cur > 0.999f ? 1.0 : 1.0);
      double m = (v.stackMidFixed >= 0) ? v.stackMidFixed : sm_[kMid].cur; if (v.contourDb > 0) m = m * (1.0 - 0.7 * sm_[kExtra].cur);
      const double key = t * 1e6 + l * 1e3 + m * 7 + vsel_ * 13; if (std::fabs(key - tsKey_) > 1e-9) { tsKey_ = key; stackDigital(v.ts, std::min(std::max(t, 1e-3), 1.0), std::min(std::max(m, 1e-3), 1.0), l, fs4_, ts_); }
    } else {
      const double key = sm_[kBass].cur * 1e6 + sm_[kTreble].cur * 1e3 + sm_[kMid].cur + (v.stackKind == kStackJames ? 5 : 0); if (std::fabs(key - bqKey_) > 1e-9) { bqKey_ = key;
        const double bd = (sm_[kBass].cur - 0.5) * 2 * 14.0, td = (sm_[kTreble].cur - 0.5) * 2 * 15.0, md = v.stackKind == kStackJames ? (sm_[kMid].cur - 0.5) * 2 * 9.0 : 0.0;
        bq_[0].lowShelf(100, fs4_, bd, 0.7); bq_[1].highShelf(3000, fs4_, td, 0.7); bq_[2].peaking(600, fs4_, md, 0.8); }
    }
    // power-section shelves
    const double key2 = sm_[kPresence].cur * 100 + sm_[kExtra].cur; static_cast<void>(key2);
    for (int k = 0; k < v.nPre; ++k) shelfG_[k] = dbToLin(v.pre[k].shelfDb);
    cutFc_ = lerpLog(v.cutHz > 0 ? v.cutHz : 9000.f, 1800.f, sm_[kExtra].cur);
    presK_ = dbToLin(c_.presRangeDb * (sm_[kPresence].cur * 2.f - 1.f) * 0.5f + c_.nfbPresBase) - 1.f;
    resK_ = dbToLin(c_.resRangeDb * (sm_[kExtra].cur - 0.5f)) - 1.f;
    paDrive_ = c_.paGain; sharp_ = clamp01((c_.paP - 1.6f) / 1.2f); tb_ = std::tanh(0.25f);
    sagA_ = 1.f - std::exp(-1.f / (0.004f * static_cast<float>(fs4_))); sagR_ = 1.f - std::exp(-1.f / (0.001f * c_.paSagRelMs * static_cast<float>(fs4_)));
  }
  // triode stage: algebraic sigmoid f(u)=u/sqrt(1+u^2) (cheap, no libm) with first-order antiderivative anti-aliasing
  // (antiderivative F(u)=sqrt(1+u^2)); grid conduction is a one-sided soft limit; `st` selects per-stage ADAA state
  inline float tube(float x, float vmax, float bias, float gridK, int st) {
    float z = x / vmax; if (z > 0.f) z = z / std::sqrt(1.f + (z / gridK) * (z / gridK));
    const float u = z + bias, up = adP_[st], d = u - up; float y;
    if (std::fabs(d) < 1e-3f) { const float m = 0.5f * (u + up); y = m / std::sqrt(1.f + m * m); } else y = (std::sqrt(1.f + u * u) - std::sqrt(1.f + up * up)) / d;
    adP_[st] = u; return vmax * (y - biasOff_(bias));
  }
  static inline float biasOff_(float b) { return b / std::sqrt(1.f + b * b); }
  static inline float tanhF(float x) { if (x > 4.97f) return 1.f; if (x < -4.97f) return -1.f; const float x2 = x * x; return x * (135135.f + x2 * (17325.f + x2 * (378.f + x2))) / (135135.f + x2 * (62370.f + x2 * (3150.f + x2 * 28.f))); }
  float tick4(float x) {
    const AmpVoice& v = voice(); const double fs4 = fs4_; int li = 0;
    float s = x * boostG_;
    for (int k = 0; k < v.nPre; ++k) {
      const Stage& st = v.pre[k];
      s = tube(s * gainLin_[k], st.vmax, st.bias, st.gridK, k);
      if (st.hp > 0) { s = s - lp_[li].run(s, st.hp, fs4); }  // coupling cap high-pass
      if (st.lp > 0) { s = lp_[li + 1].run(s, st.lp, fs4); }  // Miller / shunt low-pass
      if (st.shelfDb != 0.f) { const float lo = lp_[li + 2].run(s, st.shelfHz, fs4); s = lo + (s - lo) * shelfG_[k]; }
      li += 3;
      if (k == 0 && brightK_ > 0.f) { const float hpb = s - lp_[12].run(s, v.brightHz, fs4); s += brightK_ * hpb; }
      if (v.diodeAfter == k && v.diodeV > 0.f) { const float d = v.diodeV; s = d * tanhF(s / d); }
    }
    // tone stack
    if (v.stackKind == kStackTMB) s = ts_.process(s);
    else if (v.stackKind != kStackNone) { s = bq_[0].process(s); s = bq_[1].process(s); s = bq_[2].process(s); s *= 0.35f; }
    if (v.cutHz > 0.f) s = lp_[13].run(s, cutFc_, fs4);
    for (int k = 0; k < v.nPost; ++k) {
      const Stage& st = v.post[k]; s = tube(s * st.gMin, st.vmax, st.bias, st.gridK, 4 + k);
      if (st.hp > 0) { s = s - lp_[14 + 2 * k].run(s, st.hp, fs4); }
      if (st.lp > 0) { s = lp_[15 + 2 * k].run(s, st.lp, fs4); }
    }
    if (v.masterLaw == 1) s *= masterG_;
    // power amp
    float p = s * paDrive_ * sag_ / c_.paVmax;
    float y;
    if (c_.paKind == kPA_SolidState) { const float vc = c_.ssClipV > 0 ? c_.ssClipV : 1.f; y = vc * tanhF(p / vc); }
    else if (c_.paKind == kPA_SingleEnded) { const float b = 0.25f; y = (p + b) / std::sqrt(1.f + (p + b) * (p + b)) - b / std::sqrt(1.f + b * b); }
    else { y = lerp(p / std::sqrt(1.f + p * p), tanhF(p), sharp_); if (c_.paCross > 0.f) y -= c_.paCross * 6.f * p / (1.f + 36.f * p * p * 1.5f); }
    // supply sag: envelope of output power pulls the rail down (affects next samples)
    const float e = y * y; const float a = (e > env_) ? sagA_ : sagR_;
    env_ += a * (e - env_); sag_ = 1.f - c_.paSag * std::min(1.f, env_ * 2.f);
    // output transformer + feedback-dependent shelves
    y = y - lp_[20].run(y, c_.otHpHz, fs4);   // low cut (one pole)
    y = lp_[21].run(y, c_.otLpHz, fs4);
    const float hi = y - lp_[22].run(y, c_.presHz, fs4); y += hi * presK_;
    if (c_.resRangeDb > 0.f) { const float lo = lp_[23].run(y, c_.resHz, fs4); y += lo * resK_; }
    if (v.masterLaw == 2) y *= masterG_;
    return y * outLevel_ * 0.5f;
  }
};

}  // namespace plib::amp
