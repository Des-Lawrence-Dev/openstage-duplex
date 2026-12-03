// Delay / echo engine family: digital, BBD (bucket-brigade) analogue, tape, multi-head tape/drum, reverse.
// Per-model configuration (DelayCfg) drives one shared engine.  MIT licence, original implementation.
//
// Modelled behaviours (all derived from published descriptions of how these devices work):
//  * BBD: delay = N / (2 fclk) so the clock-limited audio bandwidth falls as delay time rises
//         (fc ~= bw * N / (4 * delay)); two-pole anti-image/reconstruction filtering; companding-style
//         soft saturation and clock-noise-like jitter via modulation.
//  * Tape: capstan wow/flutter (sum of slow and fast LFOs plus filtered noise), head bump, gap loss
//         (HF roll-off), tape saturation in the record path, feedback that darkens each repeat, and
//         pitch bending when the time control is moved (speed change of the loop).
//  * Multi-head: up to three playback heads at fixed spacing ratios, selectable combinations.
//  * Digital: clean, optional bit-depth / sample-rate limiting for early converters.
//  * Reverse: two overlapped read heads sweeping backwards over the last N ms with raised-cosine windows.
#pragma once
#include "pedal_dsp.hpp"
#include <cstdint>
#include <vector>

namespace plib::delay {
using namespace plib::dsp;

enum { kTime = 0, kFeedback = 1, kMix = 2, kRepeatTone = 3, kAux2 = 4, kAux3 = 5, kNumParams = 6 };
enum VoiceType { kDigital = 0, kBBD = 1, kTape = 2, kReverse = 3 };

struct DelayVoice {
  int type = kDigital;
  // repeat tone (feedback-path filtering), swept by the Repeat-tone control
  float lpMinHz = 3000.f, lpMaxHz = 12000.f, hpHz = 40.f;
  // BBD clock-limited bandwidth: fc = bbdBw * stages / (4 * delay)
  float bbdStages = 0.f, bbdBw = 0.75f;
  // saturation in the record/loop path (tanh drive; 0 = linear) and pre-gain in dB
  float satDrive = 0.f, preGainDb = 0.f, satBias = 0.f;
  // tape head bump / gap loss
  float bumpHz = 90.f, bumpDb = 0.f, gapLpHz = 0.f;
  // modulation: chorus/vibrato LFO, wow, flutter, random drift (all in ms of delay-time deviation)
  float modRateHz = 0.f, modDepthMs = 0.f;
  float wowHz = 0.f, wowMs = 0.f, flutterHz = 0.f, flutterMs = 0.f, driftMs = 0.f;
  // converter limits for early digital units (0 = off)
  float bits = 0.f, holdHz = 0.f;
  // heads (ratios of the main delay time) and per-head gain; head 0 is the main head
  int numHeads = 1; float headRatio[3] = {1.f, 2.f, 3.f}; float headGain[3] = {1.f, 0.f, 0.f};
  // feedback and wet gains
  float fbMax = 0.95f, wetGain = 1.f;
  // delay-time slew (ms) - larger values give the "pitch bend" when the time knob moves
  float slewMs = 30.f;
  // ducking: wet level reduced by input envelope (0..1)
  float duck = 0.f;
  float latch = 0.f;  // unused (reserved)
};

struct DelayCfg {
  float timeMinMs = 20.f, timeMaxMs = 600.f;
  int numVoices = 1;               // >1: Aux2 selects the voice
  int aux2Role = 0;                // 0 none, 1 voice select, 2 modulation depth scale
  int aux3Role = 0;                // 0 none, 1 head-combination select, 2 subdivision select, 3 modulation rate
  float inHpHz = 20.f, outTrim = 1.f, dryGain = 1.f;
  DelayVoice v[4];
};

// subdivisions of the main time (aux3Role 2): 1/4, dotted 1/8, 1/8, triplet 1/8, 1/16
inline constexpr float kSubdiv[5] = {1.f, 0.75f, 0.5f, 1.f / 3.f, 0.25f};
// head combinations for multi-head voices: masks over 3 heads
inline constexpr int kHeadCombos[6] = {0b001, 0b011, 0b101, 0b111, 0b110, 0b010};

struct Flt : OnePole {
  double fcLast = -1;
  float lpF(float x, double fc, double fs) { if (std::fabs(fc - fcLast) > 1e-3 * fcLast) { setCutoff(fc, fs); fcLast = fc; } return lp(x); }
  float hpF(float x, double fc, double fs) { return x - lpF(x, fc, fs); }
  void resetAll() { reset(); fcLast = -1; }
};

class DelayEngine {
 public:
  void prepare(const DelayCfg& cfg, double fs) {
    c_ = cfg; fs_ = fs;
    const double maxMs = cfg.timeMaxMs * 3.2 + 80.0;   // head ratios up to 3, subdivision, modulation headroom
    size_t n = 1; while (n < static_cast<size_t>(maxMs * 1e-3 * fs) + 8) n <<= 1;
    buf_.assign(n, 0.f); mask_ = n - 1;
    for (int i = 0; i < kNumParams; ++i) sm_[i].init(0.5f, 15.f, static_cast<float>(fs));
    reset();
  }
  void reset() {
    std::fill(buf_.begin(), buf_.end(), 0.f); w_ = 0; for (auto& o : lp_) o.resetAll(); for (auto& o : hp_) o.resetAll();
    bumpEq_.reset(); duckEnv_ = 0; timeSm_ = -1; lfoPh_ = wowPh_ = flutPh_ = 0; drift_ = 0; rng_ = 22222u;
    hold_ = 0; holdCnt_ = 0; revPh_ = 0; fbState_ = 0; bbdLp_[0].resetAll(); bbdLp_[1].resetAll(); for (auto& o : gap_) o.resetAll();
    pre_.resetAll(); inHp_.resetAll(); setBump(); voiceXf_ = 1.f;
  }
  void setParam(int i, float v) { if (i >= 0 && i < kNumParams) sm_[i].target = clamp01(v); }
  void snapParams() { for (auto& s : sm_) s.cur = s.target; timeSm_ = -1; voiceCur_ = voiceIndex(); voiceXf_ = 1.f; setBump(); }
  float latencySamples() const { return 0.f; }

  void process(const float* in, float* out, int n) {
    for (int i = 0; i < n; ++i) out[i] = tick(in[i]);
  }

 private:
  DelayCfg c_; double fs_ = 48000;
  std::vector<float> buf_; size_t mask_ = 0, w_ = 0;
  Smoothed sm_[kNumParams];
  Flt lp_[2], hp_[2], gap_[2], bbdLp_[2], inHp_, pre_;
  Biquad bumpEq_;
  AdaaTanh sat_;
  float duckEnv_ = 0, timeSm_ = -1; double lfoPh_ = 0, wowPh_ = 0, flutPh_ = 0; float drift_ = 0, fbState_ = 0;
  uint32_t rng_ = 22222u; float hold_ = 0; int holdCnt_ = 0; double revPh_ = 0;
  int voiceCur_ = 0; float voiceXf_ = 1.f;

  void setBump() { const DelayVoice& v = c_.v[voiceCur_]; if (v.bumpDb != 0) bumpEq_.peaking(v.bumpHz, fs_, v.bumpDb, 0.7); else bumpEq_.set(1,0,0,1,0,0); }
  int voiceIndex() const {
    if (c_.aux2Role != 1 || c_.numVoices <= 1) return 0;
    int v = static_cast<int>(sm_[kAux2].target * c_.numVoices); return std::min(v, c_.numVoices - 1);
  }
  float noise() { rng_ = rng_ * 1664525u + 1013904223u; return (static_cast<int32_t>(rng_) >> 8) * (1.f / 8388608.f); }
  float read(double d) const {  // Hermite interpolated read, d samples behind the write head
    d = std::max(d, 2.0);
    const double pos = static_cast<double>(w_) - d; const double fl = std::floor(pos); const float f = static_cast<float>(pos - fl);
    const size_t i0 = static_cast<size_t>(static_cast<int64_t>(fl)) & mask_;
    const float xm1 = buf_[(i0 - 1) & mask_], x0 = buf_[i0], x1 = buf_[(i0 + 1) & mask_], x2 = buf_[(i0 + 2) & mask_];
    const float c0 = x0, c1 = 0.5f * (x1 - xm1), c2 = xm1 - 2.5f * x0 + 2.f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * f + c2) * f + c1) * f + c0;
  }

  float tick(float xIn) {
    // voice selection with a short crossfade-free switch (state is shared; the buffer content carries over)
    const int vi = voiceIndex();
    if (vi != voiceCur_) { voiceCur_ = vi; setBump(); }
    const DelayVoice& v = c_.v[voiceCur_];
    for (auto& s : sm_) s.next();
    const float tctl = sm_[kTime].cur, fctl = sm_[kFeedback].cur, mix = sm_[kMix].cur, tone = sm_[kRepeatTone].cur;
    float x = inHp_.hpF(xIn, c_.inHpHz, fs_);
    // time (log mapping) and subdivision
    float tms = c_.timeMinMs * std::pow(c_.timeMaxMs / c_.timeMinMs, tctl);
    if (c_.aux3Role == 2) tms *= kSubdiv[std::min(4, static_cast<int>(sm_[kAux3].target * 5))];
    if (timeSm_ < 0) timeSm_ = tms;
    const float slewCoef = 1.f - std::exp(-1.f / (0.001f * std::max(v.slewMs, 0.5f) * static_cast<float>(fs_)));
    timeSm_ += slewCoef * (tms - timeSm_);
    // modulation sources
    const float depthScale = (c_.aux2Role == 2) ? sm_[kAux2].cur * 2.f : 1.f;
    double dev = 0;
    const double modRate = (c_.aux3Role == 3) ? lerpLog(0.2f, 8.f, sm_[kAux3].cur) : v.modRateHz;
    if (v.modDepthMs > 0) { lfoPh_ += modRate / fs_; if (lfoPh_ > 1) lfoPh_ -= 1; dev += v.modDepthMs * depthScale * std::sin(2 * kPi * lfoPh_); }
    if (v.wowMs > 0) { wowPh_ += v.wowHz / fs_; if (wowPh_ > 1) wowPh_ -= 1; dev += v.wowMs * std::sin(2 * kPi * wowPh_); }
    if (v.flutterMs > 0) { flutPh_ += v.flutterHz / fs_; if (flutPh_ > 1) flutPh_ -= 1; dev += v.flutterMs * (0.7 * std::sin(2 * kPi * flutPh_) + 0.3 * std::sin(2 * kPi * flutPh_ * 2.31 + 1.0)); }
    if (v.driftMs > 0) { drift_ += 0.0004f * (noise() * 6.f - drift_); dev += v.driftMs * drift_; }
    const double dMs = timeSm_ + dev;
    const double dSamp = dMs * 1e-3 * fs_;

    // wet read (main delay time)
    float wet = 0.f;
    if (v.type == kReverse) {
      const double L = timeSm_ * 1e-3 * fs_;
      revPh_ += 1.0 / std::max(L, 64.0); if (revPh_ >= 1.0) revPh_ -= 1.0;
      double p2 = revPh_ + 0.5; if (p2 >= 1.0) p2 -= 1.0;
      const float w1 = 0.5f - 0.5f * std::cos(static_cast<float>(2 * kPi * revPh_)), w2 = 0.5f - 0.5f * std::cos(static_cast<float>(2 * kPi * p2));
      wet = w1 * read(2.0 * L * revPh_ + 2.0) + w2 * read(2.0 * L * p2 + 2.0);
    } else if (v.numHeads > 1) {
      int m = (c_.aux3Role == 1) ? kHeadCombos[std::min(5, static_cast<int>(sm_[kAux3].target * 6))] : 0b111;
      float norm = 0;
      for (int h = 0; h < v.numHeads; ++h) if (m & (1 << h)) { wet += v.headGain[h] * read(dSamp * v.headRatio[h]); norm += v.headGain[h]; }
      (void)norm;
    } else {
      wet = read(dSamp);
    }

    // repeat-path filtering
    float f = wet;
    if (v.type == kBBD && v.bbdStages > 0) {
      const float fcb = std::min(0.45f * static_cast<float>(fs_), v.bbdBw * v.bbdStages / (4.f * 1e-3f * std::max(timeSm_, 1.f)));
      f = bbdLp_[1].lpF(bbdLp_[0].lpF(f, fcb, fs_), fcb, fs_);
    }
    if (v.type == kTape) {
      if (v.gapLpHz > 0) f = gap_[1].lpF(gap_[0].lpF(f, v.gapLpHz, fs_), v.gapLpHz, fs_);
      if (v.bumpDb != 0) f = bumpEq_.process(f);
    }
    const float lpc = lerpLog(v.lpMinHz, v.lpMaxHz, tone);
    f = lp_[1].lpF(lp_[0].lpF(f, lpc, fs_), lpc, fs_);
    f = hp_[0].hpF(f, v.hpHz, fs_);
    if (v.bits > 0) { const float q = std::pow(2.f, v.bits - 1.f); f = std::round(f * q) / q; }

    // feedback with saturation (loop gain can exceed 1 at max; the saturator limits self-oscillation)
    float fbIn = f * fctl * v.fbMax;
    if (v.satDrive > 0) { const float k = v.satDrive; fbIn = sat_.tick(k * fbIn + v.satBias) / k - std::tanh(v.satBias) / k; }
    else fbIn = std::fmax(-4.f, std::fmin(4.f, fbIn));
    float rec = x * dbToLin(v.preGainDb) + fbIn;
    if (v.holdHz > 0) { if (++holdCnt_ >= std::max(1, static_cast<int>(fs_ / v.holdHz))) { holdCnt_ = 0; hold_ = rec; } rec = hold_; }
    buf_[w_ & mask_] = flushDenormal(rec);
    w_ = (w_ + 1) & mask_;

    // ducking and mix
    float outWet = f * v.wetGain;
    if (v.duck > 0) { const float a = std::fabs(xIn); duckEnv_ += ((a > duckEnv_) ? 0.02f : 0.0005f) * (a - duckEnv_); outWet *= 1.f - v.duck * clamp01(duckEnv_ * 6.f); }
    return (c_.dryGain * xIn + mix * 1.4f * outWet) * c_.outTrim;
  }
};

}  // namespace plib::delay
