// Dynamics / filter / pitch / synth engine family.  MIT licence, original implementation.
//   kComp      feed-forward log-domain compressor (soft knee, attack/release, OTA-style output saturation)
//   kGate      gate with hysteresis, hold and release (noise suppressor)
//   kWah       pedal-swept resonant band-pass (TPT state-variable filter), exponential sweep
//   kEnvFilter envelope-controlled state-variable filter (LP/BP/HP, up/down sweep)
//   kGraphicEq 10-band peaking graphic EQ (octave spacing)  /  kGraphicEq7 seven-band
//   kOctDiv    monophonic octave divider (low-passed Schmitt trigger + flip-flops, envelope-scaled)
//   kOctRect   rectifier octave-up fuzz (ADAA full-wave rectifier blended with a fuzz stage)
//   kPitch     granular two-tap pitch shifter (expression pedal glide / fixed interval / harmony) with optional delay feedback
//   kFreeze    infinite sustain by looping the most recent captured audio with overlapped crossfaded grains
//   kSynth     monophonic guitar synth: zero-crossing pitch tracker driving oscillators, resonant filter and envelope
// Generic parameter slots p0..p11; every model maps its own labels onto them (see the per-type comments in spec_dyn.py).
#pragma once
#include "pedal_dsp.hpp"
#include <cstdint>
#include <vector>

namespace plib::dyn {
using namespace plib::dsp;

constexpr int kNumParams = 12;
enum VoiceType { kComp = 0, kGate, kWah, kEnvFilter, kGraphicEq, kGraphicEq7, kOctDiv, kOctRect, kPitch, kFreeze, kSynth, kStudioComp, kStudioGate, kStudioEq, kExciter, kMaximizer };
struct EqBand { int kind = 2; float fl[8] = {1000, 1000, 1000, 1000, 1000, 1000, 1000, 1000}; int nf = 1; int pFreq = -1, pGain = 0; float gRangeDb = 12.f; int bipolar = 1; float q = 1.f; int propQ = 0; };

struct DynVoice {
  int type = kComp;
  // compressor
  float ratio = 8.f, attackMs = 2.f, releaseMs = 120.f, kneeDb = 6.f, thrMinDb = -12.f, thrMaxDb = -45.f, makeupAuto = 0.6f, satK = 0.f, mixFixed = 1.f;
  // wah / env filter
  float fMinHz = 400.f, fMaxHz = 2200.f, qMin = 4.f, qMax = 8.f, wahGainDb = 6.f, envAttackMs = 5.f, envDecayMs = 120.f; int fmode = 1;  // 0 LP,1 BP,2 HP
  float satDrive = 0.f;
  // pitch
  float semiLo = 0.f, semiHi = 12.f; float glideMs = 25.f; float grainMs = 55.f; float delayMaxMs = 0.f;
  // synth
  int wave = 0; float detune = 0.1f; float subMix = 0.f; float synthAttackMs = 5.f;
  float wetGain = 1.f;
  // studio compressor / gate / EQ / enhancer extras
  float ratioMin = 2.f, ratioMax = 10.f, atkMinMs = 0.2f, atkMaxMs = 30.f, relMinMs = 50.f, relMaxMs = 1200.f, rmsMs = 0.f, makeMinDb = 0.f, makeMaxDb = 18.f, scHpHz = 0.f;
  int opto = 0, autoRel = 0; float satAsym = 0.f; float optoFastMs = 60.f;
  float gateAtkMinMs = 0.05f, gateAtkMaxMs = 10.f, gateHoldMinMs = 10.f, gateHoldMaxMs = 3000.f, gateRelMinMs = 20.f, gateRelMaxMs = 4000.f, gateHystDb = 3.f;
  int nBands = 0; EqBand band[6]; int nHp = 0; float hpFreq[6] = {20, 50, 80, 160, 300, 20}; int pHp = -1; int pIn = -1; float inMinDb = 0.f, inMaxDb = 0.f; float eqSat = 0.f; float outTrimDb = 0.f;
};
struct DynCfg {
  int numVoices = 1; int voiceCtl = -1;  // parameter slot whose value selects the voice (-1 = none)
  float outTrim = 1.f;
  DynVoice v[6];
};

struct Svf {  // TPT state-variable filter (Zavalishin)
  float s1 = 0, s2 = 0;
  inline void tick(float x, float g, float R2, float& lp, float& bp, float& hp) {  // R2 = 1/Q
    const float hpv = (x - (R2 + g) * s1 - s2) / (1.f + R2 * g + g * g);
    const float bpv = g * hpv + s1; s1 = g * hpv + bpv; const float lpv = g * bpv + s2; s2 = g * bpv + lpv; hp = hpv; bp = bpv; lp = lpv;
  }
  void reset() { s1 = s2 = 0; }
};
struct Env {
  float v = 0;
  inline float tick(float x, float a, float r) { const float ax = std::fabs(x); v += ((ax > v) ? a : r) * (ax - v); return v; }
};
struct Dbuf {
  std::vector<float> b; size_t m = 0, w = 0;
  void init(size_t n) { size_t s = 1; while (s < n + 8) s <<= 1; b.assign(s, 0.f); m = s - 1; w = 0; }
  void clear() { std::fill(b.begin(), b.end(), 0.f); w = 0; }
  inline void push(float x) { w = (w + 1) & m; b[w] = x; }
  inline float tap(double d) const {
    d = std::max(d, 1.0); const double p = static_cast<double>(w) - d, fl = std::floor(p); const float f = static_cast<float>(p - fl);
    const size_t i = static_cast<size_t>(static_cast<int64_t>(fl)) & m; return b[i] + f * (b[(i + 1) & m] - b[i]);
  }
};
struct Lp1 : OnePole {
  double last = -1;
  float run(float x, double fc, double fs) { if (std::fabs(fc - last) > 1e-3 * last) { setCutoff(fc, fs); last = fc; } return lp(x); }
  float hp(float x, double fc, double fs) { return x - run(x, fc, fs); }
  void resetAll() { reset(); last = -1; }
};

class DynEngine {
 public:
  void prepare(const DynCfg& c, double fs) {
    c_ = c; fs_ = fs; for (auto& s : sm_) s.init(0.5f, 12.f, static_cast<float>(fs));
    pbuf_.init(static_cast<size_t>(0.25 * fs)); dbuf_.init(static_cast<size_t>(2.2 * fs)); fz_.init(static_cast<size_t>(1.2 * fs)); rec_.init(static_cast<size_t>(1.2 * fs)); reset();
  }
  void reset() {
    pbuf_.clear(); dbuf_.clear(); fz_.clear(); rec_.clear(); svf_.reset(); env_.v = 0; env2_.v = 0; gr_ = 0; gate_ = 0; gateOpen_ = false; hold_ = 0;
    for (auto& f : lp_) f.resetAll();
    for (auto& f : lp2_) f.resetAll();
    for (auto& b : eq_) b.reset();
    eqKey_ = -1e9; pph_ = 0; per_ = 0; delta_ = 0; estCnt_ = 0; ff1_ = ff2_ = 1.f; lastPos_ = false; oscPh_ = oscPh2_ = 0;
    period_ = 0; sinceZc_ = 0; freq_ = 0; fHist_[0] = fHist_[1] = fHist_[2] = 0; zcState_ = false; frozen_ = false; fzPh_ = 0; fzLen_ = 0; absPrevX_ = 0; fbState_ = 0; ampEnv_ = 0; synthGate_ = 0;
    svf2_.reset(); rmsAcc_ = grFast_ = grSlow_ = grMem_ = 0; gGate_ = 1.f; gHold_ = 0; gOpen_ = false; hpq_.set(1, 0, 0, 1, 0, 0); eqKey2_ = -1e9; for (auto& f : xf_) f.resetAll(); envX_ = 0; glide_ = 0; prevSign_ = 0; hpS_ = 0; abs_ = 0.f; dc_.resetAll(); dc2_.resetAll();
  }
  void setParam(int i, float v) { if (i >= 0 && i < kNumParams) sm_[i].target = clamp01(v); }
  void snapParams() { for (auto& s : sm_) s.cur = s.target; }
  float latencySamples() const { return 0.f; }
  void process(const float* in, float* out, int n) { for (int i = 0; i < n; ++i) out[i] = tick(in[i]) * c_.outTrim; }

 private:
  DynCfg c_; double fs_ = 48000; Smoothed sm_[kNumParams];
  Dbuf pbuf_, dbuf_, fz_, rec_; Svf svf_, svf2_; Env env_, env2_; float gr_ = 0, gate_ = 0, hold_ = 0; bool gateOpen_ = false;
  Lp1 lp_[3], lp2_[3], dc_, dc2_; Biquad eq_[10]; double eqKey_ = -1e9; double pph_ = 0; float ff1_ = 1.f, ff2_ = 1.f; bool lastPos_ = false; double oscPh_ = 0, oscPh2_ = 0;
  double period_ = 0, sinceZc_ = 0, freq_ = 0, fHist_[3] = {0, 0, 0}; bool zcState_ = false, frozen_ = false; double fzPh_ = 0; int fzLen_ = 0; float absPrevX_ = 0, fbState_ = 0, ampEnv_ = 0, synthGate_ = 0, glide_ = 0, hpS_ = 0, abs_ = 0; int prevSign_ = 0;

  float P(int i) const { return sm_[i].cur; }
  int voiceIdx() const { if (c_.voiceCtl < 0 || c_.numVoices <= 1) return 0; return std::min(c_.numVoices - 1, static_cast<int>(sm_[c_.voiceCtl].target * c_.numVoices)); }
  float coef(float ms) const { return 1.f - std::exp(-1.f / (0.001f * std::max(ms, 0.05f) * static_cast<float>(fs_))); }

  float tick(float x) {
    for (auto& s : sm_) s.next();
    const DynVoice& v = c_.v[voiceIdx()];
    float y;
    switch (v.type) {
      case kComp: y = comp(v, x); break;
      case kGate: y = gate(v, x); break;
      case kWah: y = wah(v, x); break;
      case kEnvFilter: y = envFilter(v, x); break;
      case kGraphicEq: y = geq(x, 10); break;
      case kGraphicEq7: y = geq(x, 7); break;
      case kOctDiv: y = octDiv(v, x); break;
      case kOctRect: y = octRect(v, x); break;
      case kPitch: y = pitch(v, x); break;
      case kFreeze: y = freeze(v, x); break;
      case kStudioComp: y = studioComp(v, x); break;
      case kStudioGate: y = studioGate(v, x); break;
      case kStudioEq: y = studioEq(v, x); break;
      case kExciter: y = exciter(v, x); break;
      case kMaximizer: y = maximizer(v, x); break;
      default: y = synth(v, x); break;
    }
    return y;
  }

  // p0 sustain, p1 level, p2 attack (0..1 -> x0.25..x4 of attackMs), p3 tone (post tilt), p4 mix (parallel; 1 = fully compressed)
  float comp(const DynVoice& v, float x) {
    const float sus = P(0), lvl = P(1), atkK = P(2), tone = P(3), mix = (v.mixFixed >= 0 && v.mixFixed < 1.f) ? v.mixFixed : P(4);
    const float lvlDb = 20.f * std::log10(std::fabs(x) + 1e-6f);
    const float thr = lerp(v.thrMinDb, v.thrMaxDb, sus);
    const float a = coef(v.attackMs * std::pow(4.f, 2.f * atkK - 1.f)), r = coef(v.releaseMs);
    // level detector in dB domain with separate attack/release smoothing
    static_cast<void>(a);
    float& det = gr_; const float over = lvlDb - thr; (void)det;
    float gr;
    if (over <= -v.kneeDb * 0.5f) gr = 0.f;
    else if (over >= v.kneeDb * 0.5f) gr = over * (1.f - 1.f / v.ratio);
    else { const float t = over + v.kneeDb * 0.5f; gr = (1.f - 1.f / v.ratio) * t * t / (2.f * v.kneeDb); }
    // smooth gain reduction (attack when reduction grows, release when it falls)
    const float k = (gr > grS_) ? a : r; grS_ += k * (gr - grS_);
    const float makeup = -0.5f * thr * (1.f - 1.f / v.ratio) * v.makeupAuto * 0.5f;
    float g = dbToLin(-grS_ + makeup + (lvl - 0.5f) * 24.f);
    float y = x * g;
    if (v.satK > 0) y = std::tanh(v.satK * y) / v.satK;
    y = lerp(x, y, mix);
    const float tc = lerpLog(1500.f, 12000.f, tone);
    y = lerp(lp_[0].run(y, tc, fs_), y, 0.f);  // tone: gentle high-cut sweep
    return y * v.wetGain;
  }
  float grS_ = 0;

  static float tanhS(float x) { if (x > 4.97f) return 1.f; if (x < -4.97f) return -1.f; const float x2 = x * x; return x * (135135.f + x2 * (17325.f + x2 * (378.f + x2))) / (135135.f + x2 * (62370.f + x2 * (3150.f + x2 * 28.f))); }
  // p0 threshold, p1 ratio, p2 attack, p3 release, p4 make-up, p5 mix
  float studioComp(const DynVoice& v, float x) {
    const float thr = lerp(v.thrMinDb, v.thrMaxDb, P(0)), ratio = lerpLog(v.ratioMin, v.ratioMax, P(1));
    const float atk = lerpLog(v.atkMinMs, v.atkMaxMs, P(2)); float relMs = lerpLog(v.relMinMs, v.relMaxMs, P(3));
    float sc = x; if (v.scHpHz > 0) sc = x - xf_[0].run(x, v.scHpHz, fs_);
    float lvl;
    if (v.rmsMs > 0) { rmsAcc_ += coef(v.rmsMs) * (sc * sc - rmsAcc_); lvl = 10.f * std::log10(rmsAcc_ + 1e-12f); } else lvl = 20.f * std::log10(std::fabs(sc) + 1e-6f);
    const float over = lvl - thr; const float kn = std::max(v.kneeDb, 0.1f); float gr;
    if (over <= -kn * 0.5f) gr = 0.f; else if (over >= kn * 0.5f) gr = over * (1.f - 1.f / ratio); else { const float t = over + kn * 0.5f; gr = (1.f - 1.f / ratio) * t * t / (2.f * kn); }
    float cur;
    if (v.opto) { grMem_ += coef(1800.f) * (clamp01(grS_ / 12.f) - grMem_); relMs = lerp(v.optoFastMs, relMs, grMem_); cur = grS_ + ((gr > grS_) ? coef(atk) : coef(relMs)) * (gr - grS_); grS_ = cur; }
    else if (v.autoRel) { grFast_ += ((gr > grFast_) ? coef(atk) : coef(100.f)) * (gr - grFast_); grSlow_ += ((gr > grSlow_) ? coef(atk) : coef(1200.f)) * (gr - grSlow_); grS_ = 0.5f * (grFast_ + grSlow_) + 0.5f * std::max(grFast_, grSlow_) * 0.f; grS_ = std::max(grS_, std::min(grFast_, grSlow_)); cur = grS_; }
    else { cur = grS_ + ((gr > grS_) ? coef(atk) : coef(relMs)) * (gr - grS_); grS_ = cur; }
    float y = x * dbToLin(-cur + lerp(v.makeMinDb, v.makeMaxDb, P(4)));
    if (v.satK > 0.f) { const float a = v.satAsym; y = (tanhS(v.satK * (y + a)) - tanhS(v.satK * a)) / v.satK; }
    const float mix = (v.mixFixed >= 0.f) ? v.mixFixed : P(5); return lerp(x, y, mix) * v.wetGain;
  }
  // p0 threshold, p1 range, p2 attack, p3 hold, p4 release, p5 key high-pass
  float studioGate(const DynVoice& v, float x) {
    const float key = x - xf_[1].run(x, lerpLog(30.f, 2000.f, P(5)), fs_);
    const float e = env2_.tick(key, coef(0.8f), coef(15.f)); const float eDb = 20.f * std::log10(e + 1e-7f); const float thr = lerp(-70.f, -10.f, P(0));
    const float holdSamples = lerpLog(v.gateHoldMinMs, v.gateHoldMaxMs, P(3)) * 0.001f * static_cast<float>(fs_);
    if (eDb > thr) { gOpen_ = true; gHold_ = holdSamples; } else if (gOpen_ && eDb < thr - v.gateHystDb) { if (gHold_ > 0) gHold_ -= 1.f; else gOpen_ = false; }
    const float floorG = dbToLin(lerp(0.f, -80.f, P(1))); const float tgt = gOpen_ ? 1.f : floorG;
    gGate_ += ((tgt > gGate_) ? coef(lerpLog(v.gateAtkMinMs, v.gateAtkMaxMs, P(2))) : coef(lerpLog(v.gateRelMinMs, v.gateRelMaxMs, P(4)))) * (tgt - gGate_); return x * gGate_ * v.wetGain;
  }
  // generic studio EQ: bands with stepped or continuous frequency, optional stepped high-pass, input gain and transformer-style saturation
  float studioEq(const DynVoice& v, float x) {
    double key = 0; for (int b = 0; b < v.nBands; ++b) { const EqBand& e = v.band[b]; key += (b + 1) * (std::round(P(e.pGain) * 1000.0) + 3 * (e.pFreq >= 0 ? std::round(P(e.pFreq) * 1000.0) : 0)); }
    key += (v.pHp >= 0 ? std::round(P(v.pHp) * 100) * 7919 : 0);
    if (key != eqKey2_) { eqKey2_ = key;
      for (int b = 0; b < v.nBands; ++b) { const EqBand& e = v.band[b]; double f = e.fl[0];
        if (e.pFreq >= 0 && e.nf > 1) { const int i = std::min(e.nf - 1, static_cast<int>(P(e.pFreq) * e.nf)); f = e.fl[i]; }
        const double p = P(e.pGain); double g = e.bipolar ? (p * 2.0 - 1.0) * e.gRangeDb : p * e.gRangeDb; double q = e.q; if (e.propQ) q *= (1.0 + 1.6 * std::fabs(g) / std::fabs(e.gRangeDb));
        if (e.kind == 0) eq_[b].lowShelf(f, fs_, g, q); else if (e.kind == 1) eq_[b].highShelf(f, fs_, g, q); else eq_[b].peaking(f, fs_, g, q); }
      if (v.nHp > 0 && v.pHp >= 0) { const int i = std::min(v.nHp - 1, static_cast<int>(P(v.pHp) * v.nHp)); if (v.hpFreq[i] > 25) biHpSet(hpq_, v.hpFreq[i]); else hpq_.set(1, 0, 0, 1, 0, 0); }
      else hpq_.set(1, 0, 0, 1, 0, 0); }
    float y = x; if (v.pIn >= 0) y *= dbToLin(lerp(v.inMinDb, v.inMaxDb, P(v.pIn)));
    if (v.eqSat > 0.f) { const float k = v.eqSat; y = tanhS(k * y) / k; }
    y = hpq_.process(y); for (int b = 0; b < v.nBands; ++b) y = eq_[b].process(y);
    return y * dbToLin(v.outTrimDb) * v.wetGain;
  }
  void biHpSet(Biquad& b, double f) { const double w = 2 * kPi * f / fs_, c = std::cos(w), a = std::sin(w) / 1.4; b.set((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + a, -2 * c, 1 - a); }
  // p0 drive, p1 blend, p2 tune
  float exciter(const DynVoice& v, float x) {
    const double fc = lerpLog(1500.f, 7000.f, P(2)); const float hp = x - xf_[2].run(x, fc, fs_); const float h = hp * lerpLog(2.f, 40.f, P(0));
    float harm = tanhS(h + 0.35f) - tanhS(0.35f); harm -= xf_[3].run(harm, fc * 1.1, fs_);
    return (x + harm * P(1) * 0.7f / lerpLog(2.f, 40.f, P(0)) * 6.f) * v.wetGain;
  }
  // p0 process (high-band lift), p1 lo contour, p2 level
  float maximizer(const DynVoice& v, float x) {
    const float lo = xf_[4].run(x, 150.0, fs_), rest = x - lo; dbuf_.push(lo); const float lod = dbuf_.tap(0.0025 * fs_);
    const float hi = rest - xf_[5].run(rest, 3200.0, fs_); envX_ += coef(40.f) * (std::fabs(hi) * 8.f - envX_);
    const float lift = (dbToLin(P(0) * 12.f) - 1.f) / (1.f + 3.f * envX_);
    return (lod * dbToLin(P(1) * 7.f) + rest + hi * lift) * dbToLin((P(2) - 0.5f) * 12.f) * v.wetGain;
  }

  // p0 threshold, p1 decay (release), p2 reduction depth (0 = full gate), p3 unused
  float gate(const DynVoice& v, float x) {
    const float thrDb = lerp(-70.f, -25.f, P(0)); const float e = env_.tick(x, coef(1.f), coef(25.f)); const float eDb = 20.f * std::log10(e + 1e-7f);
    if (!gateOpen_ && eDb > thrDb) { gateOpen_ = true; hold_ = 0.012f * static_cast<float>(fs_); }
    else if (gateOpen_ && eDb < thrDb - 3.f) { if (hold_ > 0) hold_ -= 1.f; else gateOpen_ = false; }
    else if (gateOpen_) hold_ = std::max(hold_, 0.012f * static_cast<float>(fs_) * 0.5f);
    const float floorG = dbToLin(lerp(-80.f, -12.f, P(2)));
    const float tgt = gateOpen_ ? 1.f : floorG; const float rel = coef(lerpLog(8.f, 900.f, P(1)));
    gate_ += (tgt > gate_ ? coef(0.7f) : rel) * (tgt - gate_);
    return x * gate_ * v.wetGain;
  }

  // p0 pedal position, p1 volume, p2 resonance trim, p3 mix(dry blend, 0 = full wah)
  float wah(const DynVoice& v, float x) {
    const float pos = P(0); const float pc = std::pow(pos, 1.35f);   // pot taper
    const float f = lerpLog(v.fMinHz, v.fMaxHz, pc); const float q = lerp(v.qMin, v.qMax, P(2));
    const float g = std::tan(static_cast<float>(kPi) * std::min(f, 0.45f * static_cast<float>(fs_)) / static_cast<float>(fs_));
    float lp, bp, hp; svf_.tick(x, g, 1.f / q, lp, bp, hp);
    float y = bp * (1.f + 0.6f * q * 0.1f) * dbToLin(v.wahGainDb) * 0.5f + x * 0.35f * (1.f - P(3)) * 0.f;
    if (v.satDrive > 0) y = std::tanh(v.satDrive * y) / v.satDrive;
    return y * (0.2f + 1.6f * P(1)) * v.wetGain;
  }

  // p0 sensitivity, p1 peak (Q), p2 range (centre bias), p3 mix, p4 direction (>0.5 = up), p5 decay
  float envFilter(const DynVoice& v, float x) {
    const float sens = lerpLog(1.f, 24.f, P(0)); const float e = env2_.tick(x * sens, coef(v.envAttackMs), coef(lerpLog(30.f, 900.f, P(5))));
    float m = clamp01(e * 2.2f); if (P(4) < 0.5f) m = 1.f - m;
    const float span = std::log(v.fMaxHz / v.fMinHz); const float fLo = v.fMinHz * std::exp(span * 0.55f * P(2));
    const float f = fLo * std::exp(span * (1.f - 0.55f * P(2)) * m * 0.9f);
    const float q = lerp(v.qMin, v.qMax, P(1)); const float g = std::tan(static_cast<float>(kPi) * std::min(f, 0.45f * static_cast<float>(fs_)) / static_cast<float>(fs_));
    float lp, bp, hp; svf_.tick(x, g, 1.f / q, lp, bp, hp);
    float y = (v.fmode == 0) ? lp : (v.fmode == 1 ? bp : hp);
    if (v.fmode == 1) y *= 1.2f;
    if (v.satDrive > 0) y = std::tanh(v.satDrive * y) / v.satDrive;
    return lerp(x, y, P(3)) * v.wetGain;
  }

  float geq(float x, int bands) {
    static constexpr double c10[10] = {31.25, 62.5, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
    static constexpr double c7[7] = {100, 200, 400, 800, 1600, 3200, 6400};
    const double* c = (bands == 10) ? c10 : c7; const double range = (bands == 10) ? 12.0 : 15.0;
    double key = 0; for (int b = 0; b < bands; ++b) key += (b + 1) * std::round(P(b) * 1000.0); if (key != eqKey_) { eqKey_ = key; for (int b = 0; b < bands; ++b) { const double gdb = (P(b) * 2.0 - 1.0) * range; eq_[b].peaking(c[b], fs_, gdb, bands == 10 ? 1.41 : 1.0); } }
    float y = x; for (int b = 0; b < bands; ++b) y = eq_[b].process(y);
    return y * dbToLin((P(bands) - 0.5f) * 24.f);   // level slot follows the bands
  }

  // p0 oct-1 level, p1 oct-2 level, p2 dry level, p3 tracking-filter bias
  float octDiv(const DynVoice& v, float x) {
    const float fcTrack = lerpLog(500.f, 1500.f, P(3));
    const float t = lp_[1].run(lp_[0].run(x, fcTrack, fs_), fcTrack, fs_);
    const float e = env_.tick(x, coef(3.f), coef(70.f)); const float thr = 0.18f * std::max(e, 0.002f), hy = 0.5f * thr;
    const bool pos = lastPos_ ? (t > -hy * 0.f + 0.f && t > thr - hy) : (t > thr);
    if (pos && !lastPos_) { ff1_ = -ff1_; if (ff1_ > 0) ff2_ = -ff2_; }
    lastPos_ = pos;
    const float o1 = lp2_[0].run(ff1_ * e * 1.6f, 1800.0, fs_), o2 = lp2_[1].run(ff2_ * e * 1.6f, 1200.0, fs_);
    return (x * P(2) * 1.4f + o1 * P(0) * 1.6f + o2 * P(1) * 1.6f) * v.wetGain;
  }

  // p0 fuzz (drive), p1 level, p2 octave blend
  float octRect(const DynVoice& v, float x) {
    const float drive = lerpLog(4.f, 90.f, P(0)); const float s = std::tanh(drive * (x + 0.04f * x * x)) ;
    // ADAA full-wave rectifier: F(x) = x|x|/2
    const float d = s - absPrevX_; float rect;
    if (std::fabs(d) < 1e-4f) rect = std::fabs(0.5f * (s + absPrevX_)); else rect = (0.5f * s * std::fabs(s) - 0.5f * absPrevX_ * std::fabs(absPrevX_)) / d;
    absPrevX_ = s;
    float oct = dc_.hp(rect, 140.0, fs_);
    float y = lerp(s, oct * 1.6f, P(2));
    y = lp2_[2].run(y, lerpLog(3500.f, 9000.f, 0.5f), fs_);
    return y * (0.05f + 0.7f * P(1)) * v.wetGain;
  }

  // granular shifter helper.  The second tap is nudged so the two read positions differ by a whole number of
  // input periods (periodicity estimated by a coarse-to-fine AMDF), which keeps the overlap-add coherent.
  void estimatePeriod() {
    constexpr int N = 256, DEC = 4, LMIN = 10, LMAX = 240;
    float x[N + LMAX + 1]; for (int i = 0; i < N + LMAX + 1; ++i) x[i] = pbuf_.tap(1.0 + i * DEC);
    float a[LMAX + 1] = {}; float mn = 1e30f, sum = 0; int cnt = 0;
    for (int l = LMIN; l <= LMAX; ++l) { float s = 0; for (int i = 0; i < N; ++i) s += std::fabs(x[i] - x[i + l]); a[l] = s; mn = std::min(mn, s); sum += s; ++cnt; }
    const float mean = sum / cnt; int best = 0;
    if (mn < 0.55f * mean) for (int l = LMIN + 1; l < LMAX; ++l) if (a[l] <= a[l - 1] && a[l] <= a[l + 1] && a[l] < std::max(mn * 1.25f, 0.3f * mean)) { best = l; break; }
    if (!best) { per_ = 0; return; }
    const int l0 = best * DEC; double bs = 1e30; int br = l0; double vals[11];
    for (int r = -5; r <= 5; ++r) { double s = 0; for (int j = 0; j < 512; j += 2) s += std::fabs(pbuf_.tap(1.0 + j) - pbuf_.tap(1.0 + j + l0 + r)); vals[r + 5] = s; if (s < bs) { bs = s; br = r; } }
    double frac = 0; if (br > -5 && br < 5) { const double a0 = vals[br + 4], a1 = vals[br + 5], a2 = vals[br + 6], d = a0 - 2 * a1 + a2; if (d > 1e-12) frac = 0.5 * (a0 - a2) / d; }
    per_ = l0 + br + frac;
  }
  float shift(double ratio, double grain) {
    if ((++estCnt_ & 255) == 0) estimatePeriod();
    // quantise the grain to an even number of input periods so both taps (grain/2 apart, or a full grain apart at wrap) stay in phase
    double target = grain; if (per_ > 20.0) target = 2.0 * std::max(1.0, std::round(0.5 * grain / per_)) * per_;
    if (delta_ <= 0) delta_ = target;
    delta_ += 0.0015 * (target - delta_);
    const double g = delta_;
    pph_ += (1.0 - ratio) / g; pph_ -= std::floor(pph_);
    double p2 = pph_ + 0.5; p2 -= std::floor(p2);
    const float w1 = std::sin(static_cast<float>(kPi * pph_)), w2 = std::sin(static_cast<float>(kPi * p2));
    return w1 * w1 * pbuf_.tap(g * pph_ + 2.0) + w2 * w2 * pbuf_.tap(g * p2 + 2.0);
  }
 public:
  double per_ = 0, delta_ = 0; uint32_t estCnt_ = 0;
 private:
  // p0 pedal / shift, p1 mix (or detune), p2 feedback, p3 delay time
  float pitch(const DynVoice& v, float x) {
    const float pos = P(0);
    const double semis = lerp(v.semiLo, v.semiHi, pos); const float gl = coef(v.glideMs); glide_ += gl * (static_cast<float>(semis) - glide_);
    const double ratio = std::pow(2.0, glide_ / 12.0);
    float in = x; if (v.delayMaxMs > 0) in = x + fbState_ * P(2) * 0.9f;
    pbuf_.push(in); const double grain = v.grainMs * 1e-3 * fs_;
    float wet = shift(ratio, grain);
    if (v.delayMaxMs > 0) { dbuf_.push(wet); const float dd = dbuf_.tap(lerpLog(30.f, v.delayMaxMs, P(3)) * 1e-3 * fs_); fbState_ = std::tanh(dd); wet = dd; }
    return (x * (1.f - P(1)) + wet * P(1)) * v.wetGain;
  }

  // p0 freeze (>0.5 holds), p1 grain length, p2 wet level, p3 dry-through while frozen
  float freeze(const DynVoice& v, float x) {
    rec_.push(x);
    const bool on = P(0) > 0.5f;
    const int L = std::max(2048, static_cast<int>(lerpLog(80.f, 700.f, P(1)) * 1e-3 * fs_));
    if (on && !frozen_) { frozen_ = true; fzLen_ = L; for (int i = 0; i < fzLen_; ++i) fz_.b[(fz_.w + 1 + i) & fz_.m] = rec_.b[(rec_.w - (fzLen_ - 1 - i)) & rec_.m]; fz_.w = (fz_.w + fzLen_) & fz_.m; fzPh_ = 0; }
    if (!on) frozen_ = false;
    float wet = 0.f;
    if (frozen_) {
      fzPh_ += 1.0 / (0.5 * fzLen_); fzPh_ -= std::floor(fzPh_);
      double p2 = fzPh_ + 0.5; p2 -= std::floor(p2);
      const float w1 = std::sin(static_cast<float>(kPi * fzPh_)), w2 = std::sin(static_cast<float>(kPi * p2));
      auto at = [&](double ph) { const double idx = ph * fzLen_ * 0.5; return fz_.tap(fzLen_ - idx + 2.0); };
      wet = w1 * w1 * at(fzPh_) + w2 * w2 * at(p2) + 0.f;
    }
    const float dry = frozen_ ? x * P(3) : x;
    return (dry + wet * (0.2f + 1.6f * P(2))) * v.wetGain;
  }

  // synth: p0 level, p1 cutoff, p2 resonance, p3 tracking-glide, p4 detune/sub amount, p5 dry blend
  float synth(const DynVoice& v, float x) {
    const double ftrk = std::max(0.0, std::min(1.0, 1.0));
    (void)ftrk;
    // pitch tracking from a heavily low-passed copy (Schmitt zero crossing, period median of three)
    const float t = lp_[1].run(lp_[0].run(x, 900.0, fs_), 900.0, fs_);
    const float e = env_.tick(x, coef(2.f), coef(60.f)); const float thr = 0.15f * std::max(e, 0.003f);
    sinceZc_ += 1.0;
    if (!zcState_ && t > thr) { zcState_ = true; if (sinceZc_ > fs_ / 1400.0 && sinceZc_ < fs_ / 60.0) { fHist_[2] = fHist_[1]; fHist_[1] = fHist_[0]; fHist_[0] = fs_ / sinceZc_; const double a = fHist_[0], b = fHist_[1], c = fHist_[2];
        const double med = std::max(std::min(a, b), std::min(std::max(a, b), c)); if (fHist_[2] > 0) { freq_ = med; } else freq_ = a; } sinceZc_ = 0; }
    else if (zcState_ && t < -thr * 0.5f) zcState_ = false;
    if (sinceZc_ > fs_ / 50.0) { freq_ = 0; }
    const float gl = coef(lerpLog(5.f, 120.f, P(3))); static_cast<void>(gl);
    const double target = freq_ > 0 ? freq_ : lastF_; if (freq_ > 0) lastF_ = freq_;
    curF_ += (target - curF_) * (1.0 - std::exp(-1.0 / (lerpLog(4.f, 90.f, P(3)) * 1e-3 * fs_)));
    const float envS = ampEnv_ += (e > ampEnv_ ? coef(v.synthAttackMs) : coef(80.f)) * (e - ampEnv_);
    const float gateOn = (e > 0.004f) ? 1.f : 0.f; synthGate_ += (gateOn > synthGate_ ? coef(v.synthAttackMs) : coef(40.f)) * (gateOn - synthGate_);
    float o = 0.f;
    if (curF_ > 20.0) {
      oscPh_ += curF_ / fs_; oscPh_ -= std::floor(oscPh_); oscPh2_ += curF_ * (1.0 + 0.01 * v.detune * (P(4) * 2.0 + 0.2)) / fs_; oscPh2_ -= std::floor(oscPh2_);
      auto saw = [](double ph) { return static_cast<float>(2.0 * ph - 1.0); };
      auto sq = [](double ph) { return ph < 0.5 ? 1.f : -1.f; };
      float a, b;
      switch (v.wave) { case 0: a = saw(oscPh_); b = saw(oscPh2_); break; case 1: a = sq(oscPh_); b = sq(oscPh2_); break;
        case 2: a = std::sin(static_cast<float>(2 * kPi * oscPh_)); b = 0.5f * std::sin(static_cast<float>(4 * kPi * oscPh_)) + 0.3f * std::sin(static_cast<float>(6 * kPi * oscPh_)); break;
        default: a = 0.5f * (saw(oscPh_) + sq(oscPh_ * 0.5)); b = saw(oscPh2_); break; }
      o = 0.5f * (a + b) + v.subMix * sq(oscPh_ * 0.5 + 0.0) * 0.6f;
    }
    const float cut = lerpLog(150.f, 9000.f, clamp01(P(1) + 0.35f * envS * 6.f * P(4)));
    const float gg = std::tan(static_cast<float>(kPi) * std::min(cut, 0.45f * static_cast<float>(fs_)) / static_cast<float>(fs_));
    float lp, bp, hp; svf2_.tick(o, gg, 1.f / lerp(0.6f, 6.f, P(2)), lp, bp, hp);
    const float amp = std::min(1.f, 0.6f + envS * 3.f);
    return (lp * synthGate_ * amp * (0.1f + 1.4f * P(0)) + x * P(5) * 0.7f) * v.wetGain;
  }
  // studio-processor state
  float rmsAcc_ = 0, grFast_ = 0, grSlow_ = 0, grMem_ = 0, gGate_ = 1.f, gHold_ = 0; bool gOpen_ = false; Biquad hpq_, scq_; double eqKey2_ = -1e9; Lp1 xf_[8]; float envX_ = 0;
  double lastF_ = 0, curF_ = 0;
};

}  // namespace plib::dyn
