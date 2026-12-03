// Speaker / cabinet / microphone engine.  MIT licence, original implementation.
// Chain:  speaker (cone resonance high-pass, break-up peaks, roll-off, low-frequency excursion limit)
//      -> cabinet (open back: baffle-step loss + rear-wave notch | closed: sealed-box high-pass + box boom; multi-speaker array tilt)
//      -> microphone (low cut, proximity effect, presence peaks, roll-off, position darkening, air shelf, room taps).
// Each stage can be enabled separately so speaker, cabinet and mic items can be chained or used alone.
// An optional impulse-response slot (up to 2048 taps, direct FIR) bypasses the speaker and cabinet stages for user-supplied IRs.
#pragma once
#include "pedal_dsp.hpp"
#include <complex>
#include <cstdint>
#include <vector>

namespace plib::cab {
using namespace plib::dsp;

constexpr int kNumParams = 6;
enum { kDist = 0, kPos, kLowCut, kHighCut, kLevel, kRoom };
struct Peak { float f = 0, g = 0, q = 1; };
struct SpkCfg { float fres = 75, q = 0.9f, lpHz = 5500, lpQ = 0.8f; Peak pk[3]; float sensDb = 0, xmax = 0.8f; };
struct CabCfg { int open = 1, nSpk = 1; float fBox = 90, qBox = 0.85f, boomHz = 110, boomDb = 0, baffleDb = -4, notchHz = 200, notchDb = -4, spkFresMul = 1.f, spkLpMul = 1.f, panelHz = 230, panelDb = 0.8f; };
struct MicCfg { float hpHz = 80, proxDb = 6, lpHz = 14000, airDb = 0, darkDb = 0, darkHz = 6000, warmDb = 0; Peak pk[2]; int figure8 = 0; };

inline void biHP(Biquad& b, double f, double fs, double Q) { f = std::min(f, 0.45 * fs); const double w = 2 * kPi * f / fs, c = std::cos(w), a = std::sin(w) / (2 * Q); b.set((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + a, -2 * c, 1 - a); }
inline void biLP(Biquad& b, double f, double fs, double Q) { f = std::min(f, 0.45 * fs); const double w = 2 * kPi * f / fs, c = std::cos(w), a = std::sin(w) / (2 * Q); b.set((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + a, -2 * c, 1 - a); }
inline double biMag(const Biquad& b, double f, double fs) { const std::complex<double> z = std::polar(1.0, -2 * kPi * f / fs), z2 = z * z; return std::abs((b.b0 + b.b1 * z + b.b2 * z2) / (1.0 + b.a1 * z + b.a2 * z2)); }

class CabEngine {
 public:
  bool useSpeaker = true, useCab = true, useMic = true;
  void prepare(const SpkCfg& s, const CabCfg& c, const MicCfg& m, double fs) {
    s_ = s; c_ = c; m_ = m; fs_ = fs; for (auto& p : sm_) p.init(0.5f, 20.f, static_cast<float>(fs)); sm_[kLevel].cur = sm_[kLevel].target = 0.5f; sm_[kLowCut].cur = sm_[kLowCut].target = 0.f; sm_[kHighCut].cur = sm_[kHighCut].target = 1.f;
    sm_[kDist].cur = sm_[kDist].target = 0.2f; sm_[kPos].cur = sm_[kPos].target = 0.3f; sm_[kRoom].cur = sm_[kRoom].target = 0.f;
    room_.assign(static_cast<size_t>(0.06 * fs) + 8, 0.f); rw_ = 0; clearIR(); rebuild(); reset();
  }
  void reset() { for (auto& b : bq_) b.reset(); std::fill(room_.begin(), room_.end(), 0.f); lowS_.reset(); std::fill(hist_.begin(), hist_.end(), 0.f); hpos_ = 0; }
  void setParam(int i, float v) { if (i >= 0 && i < kNumParams) sm_[i].target = clamp01(v); }
  void snapParams() { for (auto& p : sm_) p.cur = p.target; rebuild(); }
  // user impulse response (mono, normalised by caller); bypasses speaker+cabinet stages (mic stage still applies if useMic)
  bool loadIR(const float* ir, int n) { if (n < 1 || n > 2048) return false; ir_.assign(ir, ir + n); hist_.assign(2 * static_cast<size_t>(n), 0.f); hpos_ = 0; return true; }
  void clearIR() { ir_.clear(); hist_.clear(); }
  bool hasIR() const { return !ir_.empty(); }
  void process(const float* in, float* out, int n) {
    for (int i = 0; i < n; ++i) {
      if (++cnt_ >= 32) { cnt_ = 0; bool ch = false; for (auto& p : sm_) { const float o = p.cur; p.next(); ch |= (std::fabs(p.cur - o) > 1e-6f); } if (ch) rebuild(); }
      out[i] = tick(in[i]);
    }
  }
  // analytic magnitude (linear) of the linear part of the chain, for tests and UI plots
  double magnitudeAt(double f) const { double m = 1.0; const int total = nSpkStages_ + nCabStages_ + nMicStages_;
    for (int i = 0; i < total; ++i) { if (!stageOn(i)) continue; m *= biMag(bq_[i], f, fs_); } return m * gain_; }
  static constexpr int kMaxStages = 24;

 private:
  SpkCfg s_; CabCfg c_; MicCfg m_; double fs_ = 48000; Smoothed sm_[kNumParams]; Biquad bq_[kMaxStages]; int nSpkStages_ = 0, nCabStages_ = 0, nMicStages_ = 0; float gain_ = 1.f; int cnt_ = 0;
  OnePole lowS_; std::vector<float> room_, ir_, hist_; size_t rw_ = 0, hpos_ = 0; float roomL_ = 0; size_t roomTap_[3] = {0, 0, 0}; bool lowSet_ = false;
  bool stageOn(int i) const { if (i < nSpkStages_) return useSpeaker && !hasIR(); if (i < nSpkStages_ + nCabStages_) return useCab && !hasIR(); return useMic; }
  void rebuild() {
    const double fs = fs_; int k = 0;
    // ---- speaker
    { const double fr = s_.fres * c_.spkFresMul, lp = s_.lpHz * c_.spkLpMul;
      biHP(bq_[k++], fr, fs, s_.q); biHP(bq_[k], fr * 0.7, fs, 0.6); ++k;
      for (const Peak& p : s_.pk) { if (p.f > 0) bq_[k++].peaking(p.f, fs, p.g, p.q); else { bq_[k].set(1, 0, 0, 1, 0, 0); ++k; } }
      biLP(bq_[k++], lp, fs, s_.lpQ); biLP(bq_[k++], lp * 1.3, fs, 0.6); nSpkStages_ = k; }
    // ---- cabinet
    { const int k0 = k; const double lg = std::log2(std::max(1, c_.nSpk));
      if (c_.open) { bq_[k++].lowShelf(250, fs, c_.baffleDb, 0.7); bq_[k++].peaking(c_.notchHz, fs, c_.notchDb, 2.0); }
      else { biHP(bq_[k++], c_.fBox, fs, c_.qBox); bq_[k++].peaking(c_.boomHz, fs, c_.boomDb, 1.2); }
      bq_[k++].lowShelf(150, fs, 2.0 * lg, 0.7); bq_[k++].highShelf(3000, fs, -0.8 * lg, 0.7); bq_[k++].peaking(c_.panelHz, fs, c_.panelDb, 3.0); nCabStages_ = k - k0; }
    // ---- microphone
    { const int k0 = k; const double distCm = lerpLog(1.5f, 40.f, sm_[kDist].cur), pos = sm_[kPos].cur;
      const double prox = m_.proxDb * std::min(1.8, std::pow(5.0 / distCm, 0.8)) * (m_.figure8 ? 1.3 : 1.0);
      biHP(bq_[k++], m_.hpHz, fs, 0.7); bq_[k++].lowShelf(220, fs, prox, 0.7);
      for (const Peak& p : m_.pk) { if (p.f > 0) bq_[k++].peaking(p.f, fs, p.g * (1.0 - 0.45 * pos), p.q); else { bq_[k].set(1, 0, 0, 1, 0, 0); ++k; } }
      biLP(bq_[k++], m_.lpHz * std::pow(0.55, pos), fs, 0.7); bq_[k++].highShelf(4000, fs, -4.0 * pos, 0.7);
      bq_[k++].highShelf(9000, fs, m_.airDb, 0.7); bq_[k++].highShelf(m_.darkHz, fs, m_.darkDb, 0.7); bq_[k++].lowShelf(180, fs, m_.warmDb, 0.7);
      biHP(bq_[k++], lerpLog(20.f, 250.f, sm_[kLowCut].cur), fs, 0.7); biLP(bq_[k++], lerpLog(2500.f, 20000.f, sm_[kHighCut].cur), fs, 0.7); nMicStages_ = k - k0; }
    gain_ = dbToLin((sm_[kLevel].cur - 0.5f) * 24.f - s_.sensDb * (useSpeaker ? 1.f : 0.f));
    const float dist = static_cast<float>(distCm_()); roomL_ = sm_[kRoom].cur * std::min(1.f, 0.35f + dist * 0.02f) * 0.35f;
    roomTap_[0] = static_cast<size_t>(0.0031 * fs); roomTap_[1] = static_cast<size_t>(0.0057 * fs); roomTap_[2] = static_cast<size_t>(0.0113 * fs);
    if (!lowSet_) { lowS_.setCutoff(180.0, fs); lowSet_ = true; }
  }
  double distCm_() const { return lerpLog(1.5f, 40.f, sm_[kDist].cur); }
  inline float tick(float x) {
    float y = x;
    if (hasIR() && useSpeaker) {  // direct-form FIR over a doubled ring buffer
      const size_t n = ir_.size(); hpos_ = (hpos_ == 0) ? n - 1 : hpos_ - 1; hist_[hpos_] = hist_[hpos_ + n] = x; const float* h = &hist_[hpos_]; const float* w = ir_.data(); float a0 = 0, a1 = 0, a2 = 0, a3 = 0; size_t j = 0; for (; j + 4 <= n; j += 4) { a0 += w[j] * h[j]; a1 += w[j + 1] * h[j + 1]; a2 += w[j + 2] * h[j + 2]; a3 += w[j + 3] * h[j + 3]; } for (; j < n; ++j) a0 += w[j] * h[j]; y = (a0 + a1) + (a2 + a3);
    } else if (useSpeaker) {
      // low-frequency excursion limit: soften only the band below ~180 Hz
      const float lo = lowS_.lp(y), over = std::fabs(lo) / s_.xmax; y += (over > 0.f ? (lo / (1.f + 0.6f * over * over) - lo) : 0.f);
    }
    for (int i = 0; i < nSpkStages_ + nCabStages_ + nMicStages_; ++i) if (stageOn(i)) y = bq_[i].process(y);
    if (useMic && roomL_ > 0.f) { room_[rw_] = y; const size_t N = room_.size(); float r = 0; for (int t = 0; t < 3; ++t) r += room_[(rw_ + N - roomTap_[t]) % N] * (t == 1 ? -0.8f : 1.f); rw_ = (rw_ + 1) % N; y += r * roomL_ * 0.5f; }
    return y * gain_;
  }
};

}  // namespace plib::cab
