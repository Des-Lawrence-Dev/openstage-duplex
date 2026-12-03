// drive_engines.hpp - circuit-derived engines for boost / overdrive / distortion / fuzz.
// Every library model is a DriveCfg fed to DriveEngine; no per-model code paths.
// Original implementation (MIT). See pedal_dsp.hpp for the literature the primitives follow.
#pragma once
#include "pedal_dsp.hpp"
#include "guitar_input.hpp"
#include <cstdint>

namespace plib::drive {
using namespace plib::dsp;

enum Arch : int { kBoost = 0, kOpAmp = 1, kMetal = 2, kFuzzPair = 3, kFuzzCascade = 4, kFuzzOctave = 5 };
enum ClipLoc : int { kFeedback = 0, kShunt = 1 };
enum ToneType : int { kToneLP = 0, kToneTilt = 1, kToneThreeBand = 2, kToneAmp = 3, kToneScoop = 4, kToneNone = 5,
                      kToneTrebleFocus = 6 };
enum Param : int { kDrive = 0, kTone = 1, kLevel = 2, kAux1 = 3, kAux2 = 4, kAux3 = 5, kNumParams = 6 };

struct DriveCfg {
  int arch = kOpAmp;
  // input
  float inHpHz = 20.f;
  float inputVolts = 1.0f;      // volts represented by a float of 1.0
  float inZ = 1.0e6f;           // pedal input impedance in ohms (used by the guitar input block)
  // op-amp gain network: two parallel RC "legs" to ground set the HF gain, 1 + Rf/Rg
  float rg1 = 4700.f, cg1 = 47e-9f, rg2 = 0.f, cg2 = 0.f;
  float rfMin = 51e3f, rfMax = 550e3f, cf = 51e-12f, taper = 2.0f;
  float gbwHz = 3e6f, rail = 4.5f;
  // clipper
  int clipLoc = kFeedback;
  float rs = 1000.f;
  float isat = 2.52e-9f, ideality = 1.752f, nPos = 1.f, nNeg = 1.f;
  // second stage (Metal): gain network re-uses the above with these overrides
  float stage2RfMax = 0.f, stage2Hp = 0.f;
  // schematic-fitted fixed second stage (kMetal): s2Rf > 0 = fixed gain 1+s2Rf/s2Rg, corner 1/(2 pi s2Rg s2Cg), LP from s2Cf; s1Clip = 0: first stage is rail-limited only
  float s2Rg = 0.f, s2Cg = 0.f, s2Rf = 0.f, s2Cf = 0.f; int s1Clip = 1;
  // tone
  int toneType = kToneLP;
  float toneLoHz = 700.f, toneHiHz = 7000.f, tiltDb = 12.f;
  float eqBassHz = 100.f, eqTrebleHz = 6400.f, eqMidLoHz = 200.f, eqMidHiHz = 5000.f, eqRangeDb = 15.f;
  // boost / saturating stage
  float gainMinDb = 0.f, gainMaxDb = 20.f, satK = 0.f, satBias = 0.f, lpHz = 20000.f;
  // fuzz pair / bender
  int stages = 2;
  float g1Min = 5.f, g1Max = 40.f, g2 = 8.f, g3 = 4.f, bias1 = 0.f, bias2 = 0.f;
  float fbMax = 0.f, fbHz = 3000.f, hp1Hz = 60.f, hp2Hz = 20.f, gate = 0.f, interAtt = 1.f;
  int gateCtl = 0, stabCtl = 0;  // 1: gate threshold / feedback follow Aux1 / Aux3
  // cascaded clipping-stage fuzz
  float cascadeCoupleHz = 70.f, cascadeLpHz = 9000.f, cascadeSecondGain = 12.f, cascadeRecover = 4.f;
  float cascadeToneLoHz = 1100.f, cascadeToneHiHz = 1500.f, cascadeScoopDb = 0.f;
  // transistor pre-stage ahead of an op-amp stage (booster), 0 = none
  float preGainDb = 0.f, preRail = 3.f, preHpHz = 33.f;
  // schematic-fitted cascade fuzz stage gains (0 = legacy mapping)
  float cascadeInDb = 0.f, cascadeG1Min = 0.f, cascadeG1Max = 0.f, cascadeG2 = 0.f;
  // fuzz pair: 1 = the fuzz control sets the second-stage gain (g2Min..g2Max), stage 1 fixed at g1Min
  int fuzzOnStage2 = 0; float g2Max = 0.f;
  // octave fuzz
  float octMax = 0.6f;
  // output
  float outTrim = 1.f, levelRangeDb = 24.f, outHpHz = 15.f;
};

// ---------------------------------------------------------------------------
struct OpAmpStage {
  OnePole leg1, leg2, lp;
  DiodeSolver sol;
  AdaaTanh railAd;
  float rf = 1e5f, invRg1 = 0, invRg2 = 0, rail = 4.5f, rs = 1000;
  int loc = kFeedback;
  bool leg2On = false, clipOn = true;
  void reset() { leg1.reset(); leg2.reset(); lp.reset(); sol.resetState(); railAd.reset(); }
  void configure(const DriveCfg& c, double fsOs, float drive, float rfMaxOverride = 0.f) {
    const float rfMax = rfMaxOverride > 0 ? rfMaxOverride : c.rfMax;
    rf = c.rfMin + (rfMax - c.rfMin) * std::pow(clamp01(drive), c.taper);
    invRg1 = 1.f / c.rg1;
    leg1.setCutoff(1.0 / (2 * kPi * c.rg1 * c.cg1), fsOs);
    leg2On = c.rg2 > 0.f;
    invRg2 = leg2On ? 1.f / c.rg2 : 0.f;
    if (leg2On) leg2.setCutoff(1.0 / (2 * kPi * c.rg2 * c.cg2), fsOs);
    const double gainHF = 1.0 + rf * (invRg1 + invRg2);
    const double fcRf = 1.0 / (2 * kPi * rf * c.cf);
    const double fcGbw = c.gbwHz / gainHF;  // op-amp gain-bandwidth product limit
    lp.setCutoff(1.0 / (1.0 / fcRf + 1.0 / fcGbw), fsOs);
    rail = c.rail; rs = c.rs; loc = c.clipLoc;
    sol.set(c.isat, c.ideality, c.nPos, c.nNeg);
  }
  void configureFixed(const DriveCfg& c, double fsOs) {
    rf = c.s2Rf; invRg1 = 1.f / c.s2Rg; invRg2 = 0.f; leg2On = false;
    leg1.setCutoff(1.0 / (2 * kPi * c.s2Rg * c.s2Cg), fsOs);
    const double gainHF = 1.0 + rf * invRg1, fcRf = c.s2Cf > 0 ? 1.0 / (2 * kPi * rf * c.s2Cf) : 1e9, fcGbw = c.gbwHz / gainHF;
    lp.setCutoff(1.0 / (1.0 / fcRf + 1.0 / fcGbw), fsOs);
  }
  inline float tick(float xin) {
    float v = leg1.hp(xin) * (rf * invRg1);
    if (leg2On) v += leg2.hp(xin) * (rf * invRg2);
    v = lp.lp(v);
    if (!clipOn) return rail * railAd.tick((xin + v) / rail);
    if (loc == kFeedback) {
      float vfb = sol.solveADAA(v, rf);          // diodes across Rf limit the feedback drop
      float out = xin + vfb;
      return rail * railAd.tick(out / rail); // rail-limited output
    }
    float vamp = rail * railAd.tick((xin + v) / rail);
    return sol.solveADAA(vamp, rs);              // diodes to ground through series Rs
  }
};

// ---------------------------------------------------------------------------
class DriveEngine {
 public:
  void prepare(const DriveCfg& cfg, double sampleRate) {
    c_ = cfg; fs_ = sampleRate; fsOs_ = sampleRate * Oversampler4x::kFactor;
    for (int i = 0; i < kNumParams; ++i) sm_[i].init(0.5f, 20.f, static_cast<float>(sampleRate) / kControlInterval);
    gi_.prepare(sampleRate); gi_.configure(gi_.enabled, gi_.preset, gi_.volume, gi_.cableMeters, c_.inZ);
    reset();
    controlCounter_ = 0;
    updateControl(true);
  }
  void reset() {
    os_.reset(); gi_.reset(); preHp_.reset();
    st1_.reset(); st2_.reset(); inHp_.reset(); outHp_.reset(); toneLp_.reset(); toneHp_.reset();
    for (auto& b : eq_) b.reset();
    for (auto& o : f_) o.reset();
    y1p_ = y2p_ = y3p_ = fbState_ = 0; gateEnv_ = 0; cascadeA_.resetState(); cascadeB_.resetState(); cascadeHp1_.reset(); cascadeHp2_.reset(); cascadeLp1_.reset(); cascadeLp2_.reset(); cascadeTLp_.reset(); cascadeTHp_.reset();
    solA_.resetState(); solB_.resetState(); ad1_.reset(); ad2_.reset(); ad3_.reset(); ad4_.reset();
  }
  void setParam(int idx, float v) { if (idx >= 0 && idx < kNumParams) sm_[idx].target = clamp01(v); }
  // jump all smoothed parameters to their targets (call after prepare + setParam, before audio)
  void snapParams() { for (auto& m : sm_) m.cur = m.target; updateControl(true); }
  // Guitar input block (off by default = line-level input, unchanged behaviour).
  // preset: index into plib::dsp::kPickups; volume: guitar volume knob 0..1; cable in metres.
  void setGuitarInput(bool on, int pickupPreset, float guitarVolume, float cableMeters) {
    gi_.configure(on, pickupPreset, guitarVolume, cableMeters, c_.inZ);
  }
  const GuitarInput& guitarInput() const { return gi_; }
  float latencySamples() const { return Oversampler4x::latencySamples(); }

  void process(const float* in, float* out, int n) {
    for (int i = 0; i < n; ++i) {
      if (++controlCounter_ >= kControlInterval) { controlCounter_ = 0; for (auto& s : sm_) s.next(); updateControl(false); }
      float x4[4], y4[4];
      os_.up(gi_.process(in[i]) * c_.inputVolts, x4);
      for (int k = 0; k < 4; ++k) y4[k] = core(x4[k]);
      out[i] = flushDenormal(os_.down(y4));
    }
  }

 private:
  static constexpr int kControlInterval = 16;
  DriveCfg c_;
  double fs_ = 48000, fsOs_ = 192000;
  Smoothed sm_[kNumParams];
  Oversampler4x os_;
  GuitarInput gi_;
  OnePole preHp_;
  OpAmpStage st1_, st2_;
  OnePole inHp_, outHp_, toneLp_, toneHp_;
  OnePole f_[6];                // misc one-poles (interstage, feedback, lp)
  Biquad eq_[4];
  DiodeSolver solA_, solB_, cascadeA_, cascadeB_;
  AdaaTanh ad1_, ad2_, ad3_, ad4_;
  OnePole cascadeHp1_, cascadeHp2_, cascadeLp1_, cascadeLp2_, cascadeTLp_, cascadeTHp_;
  int controlCounter_ = 0;
  float y1p_ = 0, y2p_ = 0, y3p_ = 0, fbState_ = 0, gateEnv_ = 0;
  // derived controls
  float boostGain_ = 1, fuzzG1_ = 1, fuzzG2_ = 1, preG_ = 1, fbAmt_ = 0, outGain_ = 1, toneMix_ = 0.5f, octMix_ = 0, sustain_ = 1;

  float p(int i) const { return sm_[i].cur; }

  void updateControl(bool force) {
    (void)force;
    const float drive = p(kDrive), tone = p(kTone), level = p(kLevel);
    outGain_ = c_.outTrim * dbToLin((level - 0.5f) * c_.levelRangeDb);
    inHp_.setCutoff(c_.inHpHz, fsOs_);
    outHp_.setCutoff(c_.outHpHz, fsOs_);
    preHp_.setCutoff(c_.preHpHz, fsOs_); preG_ = dbToLin(c_.preGainDb);
    switch (c_.arch) {
      case kBoost: {
        boostGain_ = dbToLin(lerp(c_.gainMinDb, c_.gainMaxDb, drive));
        if (c_.toneType == kToneTrebleFocus) inHp_.setCutoff(lerpLog(c_.toneLoHz, c_.toneHiHz, tone), fsOs_);
        else if (c_.toneType == kToneTilt) tilt(tone);
        toneLp_.setCutoff(c_.lpHz, fsOs_);
        break;
      }
      case kOpAmp: {
        st1_.configure(c_, fsOs_, drive);
        toneControls(tone);
        break;
      }
      case kMetal: {
        st1_.configure(c_, fsOs_, drive, c_.rfMax);
        st2_.configure(c_, fsOs_, drive, c_.stage2RfMax > 0 ? c_.stage2RfMax : c_.rfMax);
        if (c_.s2Rf > 0.f) st2_.configureFixed(c_, fsOs_);
        st1_.clipOn = c_.s1Clip != 0;
        f_[0].setCutoff(c_.stage2Hp > 0 ? c_.stage2Hp : 100.0, fsOs_);  // interstage coupling
        f_[1].setCutoff(9000.0, fsOs_);                                  // interstage band-limit (op-amp / RC)
        toneControls(tone);
        break;
      }
      case kFuzzPair: {
        fuzzG1_ = c_.fuzzOnStage2 ? c_.g1Min : lerp(c_.g1Min, c_.g1Max, std::pow(drive, 1.5f));
        fuzzG2_ = c_.fuzzOnStage2 ? lerp(c_.g2, c_.g2Max, std::pow(drive, 1.5f)) : c_.g2;
        fbAmt_ = c_.fbMax * (1.0f - 0.85f * drive) * (c_.stabCtl ? (0.4f + 1.2f * p(kAux3)) : 1.0f);
        // The feedback path has a one-sample delay at the oversampled rate, so DC loop gain is capped
        // (<= 5) to keep the loop unconditionally stable with the fbHz one-pole in the path.
        fbAmt_ = std::min(fbAmt_, 5.0f / std::max(1.0f, fuzzG1_ * fuzzG2_));
        f_[0].setCutoff(c_.hp1Hz, fsOs_); f_[1].setCutoff(c_.hp2Hz, fsOs_);
        f_[2].setCutoff(c_.fbHz, fsOs_);  f_[3].setCutoff(c_.lpHz, fsOs_);
        toneControls(tone);
        break;
      }
      case kFuzzCascade: {
        sustain_ = c_.cascadeG1Max > 0 ? lerp(c_.cascadeG1Min, c_.cascadeG1Max, std::pow(drive, 1.5f))
                                        : lerp(0.25f, 8.0f, std::pow(drive, 1.5f));
        cascadeHp1_.setCutoff(c_.cascadeCoupleHz, fsOs_); cascadeHp2_.setCutoff(c_.cascadeCoupleHz, fsOs_);
        cascadeLp1_.setCutoff(c_.cascadeLpHz, fsOs_); cascadeLp2_.setCutoff(c_.cascadeLpHz, fsOs_);
        cascadeTLp_.setCutoff(c_.cascadeToneLoHz, fsOs_); cascadeTHp_.setCutoff(c_.cascadeToneHiHz, fsOs_);
        toneMix_ = tone;
        cascadeA_.set(c_.isat, c_.ideality, c_.nPos, c_.nNeg); cascadeB_.set(c_.isat, c_.ideality, c_.nPos, c_.nNeg);
        if (c_.cascadeScoopDb != 0) eq_[0].peaking(c_.cascadeToneLoHz * 0.9, fsOs_, c_.cascadeScoopDb, 0.7);
        break;
      }
      case kFuzzOctave: {
        fuzzG1_ = lerp(c_.g1Min, c_.g1Max, std::pow(drive, 1.5f));
        octMix_ = p(kAux1) * c_.octMax;
        f_[0].setCutoff(c_.hp1Hz, fsOs_); f_[3].setCutoff(c_.lpHz, fsOs_);
        toneControls(tone);
        break;
      }
    }
  }

  void tilt(float tone) {
    const float g = (tone - 0.5f) * 2.f * c_.tiltDb;
    eq_[0].lowShelf(c_.toneHiHz, fsOs_, -g);
    eq_[1].highShelf(c_.toneHiHz, fsOs_, g);
  }
  void toneControls(float tone) {
    switch (c_.toneType) {
      case kToneLP: toneLp_.setCutoff(lerpLog(c_.toneLoHz, c_.toneHiHz, tone), fsOs_); break;
      case kToneTilt: tilt(tone); break;
      case kToneThreeBand: {  // bass = aux1, mid gain = aux2, mid freq = aux3, treble = tone
        const float R = c_.eqRangeDb;
        eq_[0].lowShelf(c_.eqBassHz, fsOs_, (p(kAux1) - 0.5f) * 2.f * R);
        eq_[1].highShelf(c_.eqTrebleHz, fsOs_, (tone - 0.5f) * 2.f * R);
        eq_[2].peaking(lerpLog(c_.eqMidLoHz, c_.eqMidHiHz, p(kAux3)), fsOs_, (p(kAux2) - 0.5f) * 2.f * R, 0.9);
        break;
      }
      case kToneAmp: {  // bass = aux1, mid = aux2, treble = tone
        const float R = c_.eqRangeDb;
        eq_[0].lowShelf(c_.eqBassHz, fsOs_, (p(kAux1) - 0.5f) * 2.f * R);
        eq_[1].highShelf(c_.eqTrebleHz, fsOs_, (tone - 0.5f) * 2.f * R);
        eq_[2].peaking(c_.eqMidLoHz, fsOs_, (p(kAux2) - 0.5f) * 2.f * R, 0.8);
        break;
      }
      case kToneScoop: {  // fixed mid scoop with low/high sweeps (aux1 = low, tone = high)
        const float R = c_.eqRangeDb;
        eq_[0].lowShelf(c_.eqBassHz, fsOs_, (p(kAux1) - 0.5f) * 2.f * R);
        eq_[1].highShelf(c_.eqTrebleHz, fsOs_, (tone - 0.5f) * 2.f * R);
        eq_[2].peaking(c_.eqMidLoHz, fsOs_, -R * 0.8f, 0.7);
        break;
      }
      default: break;
    }
  }
  inline float applyTone(float x) {
    switch (c_.toneType) {
      case kToneLP: return toneLp_.lp(x);
      case kToneTilt: return eq_[1].process(eq_[0].process(x));
      case kToneThreeBand: case kToneAmp: case kToneScoop: return eq_[2].process(eq_[1].process(eq_[0].process(x)));
      default: return x;
    }
  }

  inline float core(float xIn) {
    float x = inHp_.hp(xIn);
    float y = 0;
    switch (c_.arch) {
      case kBoost: {
        float u = x * boostGain_;
        if (c_.satK > 0) {
          const float b = c_.satBias, k = c_.satK;
          const float norm = k * (1.f - std::tanh(b) * std::tanh(b));
          u = (ad1_.tick(k * u + b) - std::tanh(b)) / norm;
        }
        u = toneLp_.lp(u);
        if (c_.toneType == kToneTilt) u = eq_[1].process(eq_[0].process(u));
        y = u;
        break;
      }
      case kOpAmp: {
        if (c_.preGainDb > 0) x = c_.preRail * ad4_.tick(preHp_.hp(x) * preG_ / c_.preRail);
        y = applyTone(st1_.tick(x));
        break;
      }
      case kMetal: {
        float a = st1_.tick(x);
        a = f_[1].lp(f_[0].hp(a));
        y = applyTone(st2_.tick(a));
        break;
      }
      case kFuzzPair: {
        // two direct-coupled gain stages with global feedback (classic transistor-fuzz topology)
        const float fb = f_[2].lp(y2p_) * fbAmt_;
        float u1 = fuzzG1_ * (x - fb);
        float s1 = ad1_.tick(u1 + c_.bias1) - std::tanh(c_.bias1);
        s1 = f_[0].hp(s1) * c_.interAtt;
        float s2 = ad2_.tick(fuzzG2_ * s1 + c_.bias2) - std::tanh(c_.bias2);
        float s3 = s2;
        if (c_.stages >= 3) { s3 = ad3_.tick(c_.g3 * s2); }
        y2p_ = s2;
        if (c_.gate > 0 && (!c_.gateCtl || p(kAux1) > 0.01f)) {  // starved-bias gating: dead zone that opens with signal level
          const float th = (c_.gateCtl ? c_.gate * p(kAux1) : c_.gate) * 0.35f;
          const float a = std::fabs(s3);
          gateEnv_ += ((a > gateEnv_) ? 0.02f : 0.0004f) * (a - gateEnv_);
          const float open = clamp01(gateEnv_ / (th + 1e-4f));
          s3 *= open * open * (3.f - 2.f * open);
        }
        y = f_[3].lp(f_[1].hp(s3));
        y = applyTone(y);
        break;
      }
      case kFuzzCascade: {
        // input boost -> two diode-clipped gain stages (diodes in feedback) -> passive
        // LP/HP crossfade tone control -> recovery stage
        const float inG = c_.cascadeInDb > 0 ? dbToLin(c_.cascadeInDb) : 6.f;
        const float g2 = c_.cascadeG2 > 0 ? c_.cascadeG2 : c_.cascadeSecondGain;
        const float g1 = c_.cascadeG1Max > 0 ? 1.f : c_.cascadeSecondGain;
        float a1 = 3.f * ad1_.tick(x * inG / 3.f);
        float b = cascadeHp1_.hp(a1) * sustain_ * g1;
        float vA = cascadeA_.solveADAA(cascadeLp1_.lp(b), c_.rs);
        float c2 = cascadeHp2_.hp(vA) * g2;
        float vB = cascadeB_.solveADAA(cascadeLp2_.lp(c2), c_.rs);
        float lo = cascadeTLp_.lp(vB), hi = vB - cascadeTHp_.lp(vB);
        float t = lerp(lo, hi, toneMix_);
        if (c_.cascadeScoopDb != 0) t = eq_[0].process(t);
        y = ad2_.tick(t * c_.cascadeRecover) / c_.cascadeRecover;
        break;
      }
      case kFuzzOctave: {
        float a = f_[0].hp(x) * fuzzG1_;
        a = ad1_.tick(a + c_.bias1) - std::tanh(c_.bias1);
        float oct = std::fabs(a) * 1.6f;               // full-wave rectified copy sounds an octave up
        y = f_[3].lp((1.f - 0.5f * octMix_) * a + octMix_ * oct);
        y = applyTone(y);
        break;
      }
    }
    return outHp_.hp(y) * outGain_;
  }
};

}  // namespace plib::drive
