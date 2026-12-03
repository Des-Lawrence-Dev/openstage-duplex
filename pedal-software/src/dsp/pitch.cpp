#include "dsp/pitch.hpp"

#include <algorithm>
#include <cmath>

namespace pedal {

PitchTracker::PitchTracker(double sampleRate) : rate_(sampleRate) {
  factor_ = std::max(1, static_cast<int>(std::lround(rate_ / 12000.0)));
  rateD_ = rate_ / factor_;
  // 4th-order Butterworth low-pass at 0.4 x the decimated rate, as two cascaded biquads.
  const double fc = 0.4 * rateD_;
  const double k = std::tan(M_PI * fc / rate_);
  const double q[2] = {0.5411961, 1.3065630};
  for (int s = 0; s < 2; ++s) {
    const double norm = 1.0 / (1.0 + k / q[s] + k * k);
    lp_[s].b0 = k * k * norm;
    lp_[s].b1 = 2.0 * lp_[s].b0;
    lp_[s].b2 = lp_[s].b0;
    lp_[s].a1 = 2.0 * (k * k - 1.0) * norm;
    lp_[s].a2 = (1.0 - k / q[s] + k * k) * norm;
  }
  full_.assign(kFullHistory, 0.0f);
  dec_.assign(kWindow, 0.0f);
  nsdf_.assign(kMaxLag + 2, 0.0);
  reset();
}

void PitchTracker::reset() {
  std::fill(full_.begin(), full_.end(), 0.0f);
  std::fill(dec_.begin(), dec_.end(), 0.0f);
  fullPos_ = fullFilled_ = decPos_ = decFilled_ = sinceAnalysis_ = 0;
  phase_ = 0;
  for (auto& b : lp_) b.z1 = b.z2 = 0.0;
}

void PitchTracker::push(const float* x, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    full_[fullPos_] = x[i];
    fullPos_ = (fullPos_ + 1) % full_.size();
    if (fullFilled_ < full_.size()) ++fullFilled_;
    const double y = lp_[1].step(lp_[0].step(x[i]));
    if (++phase_ >= factor_) {
      phase_ = 0;
      dec_[decPos_] = static_cast<float>(y);
      decPos_ = (decPos_ + 1) % dec_.size();
      if (decFilled_ < dec_.size()) ++decFilled_;
    }
  }
  sinceAnalysis_ += n;
}

namespace {
// Parabolic interpolation around index i of y: returns the fractional peak position.
double parabolic(const double* y, int i) {
  const double a = y[i - 1], b = y[i], c = y[i + 1];
  const double den = a - 2.0 * b + c;
  if (std::fabs(den) < 1e-12) return i;
  return i + 0.5 * (a - c) / den;
}
}  // namespace

PitchResult PitchTracker::analyze() {
  PitchResult r;
  sinceAnalysis_ = 0;
  if (decFilled_ < static_cast<size_t>(kWindow)) return r;
  const int W = kWindow;
  // The last W decimated samples, oldest first, with the DC offset removed.
  tmp_.resize(static_cast<size_t>(W));
  double mean = 0.0;
  for (int i = 0; i < W; ++i) {
    tmp_[static_cast<size_t>(i)] = dec_[(decPos_ + static_cast<size_t>(i)) % dec_.size()];
    mean += tmp_[static_cast<size_t>(i)];
  }
  mean /= W;
  double energy = 0.0;
  for (auto& v : tmp_) {
    v -= mean;
    energy += v * v;
  }
  r.levelDb = energy > 0 ? 10.0 * std::log10(energy / W) : -120.0;
  if (r.levelDb < gateDb_) return r;
  const double* d = tmp_.data();
  // prefix sums of squares for the NSDF denominator
  std::vector<double> sq(static_cast<size_t>(W) + 1, 0.0);
  for (int i = 0; i < W; ++i) sq[static_cast<size_t>(i) + 1] = sq[static_cast<size_t>(i)] + d[i] * d[i];
  const int maxLag = std::min(kMaxLag, W / 2);
  for (int tau = 0; tau <= maxLag; ++tau) {
    double acc = 0.0;
    const int len = W - tau;
    for (int j = 0; j < len; ++j) acc += d[j] * d[j + tau];
    const double m = sq[static_cast<size_t>(len)] + (sq[static_cast<size_t>(W)] - sq[static_cast<size_t>(tau)]);
    nsdf_[static_cast<size_t>(tau)] = m > 1e-12 ? 2.0 * acc / m : 0.0;
  }
  // McLeod peak picking: skip the first positive lobe (around lag 0), then take the highest point of each
  // later positive lobe; choose the first lobe within 90% of the best.
  int pos = 0;
  while (pos < maxLag && nsdf_[static_cast<size_t>(pos)] > 0.0) ++pos;
  struct Peak {
    int idx;
    double val;
  };
  std::vector<Peak> peaks;
  while (pos < maxLag) {
    while (pos < maxLag && nsdf_[static_cast<size_t>(pos)] <= 0.0) ++pos;
    int best = -1;
    double bv = 0.0;
    while (pos < maxLag && nsdf_[static_cast<size_t>(pos)] > 0.0) {
      if (nsdf_[static_cast<size_t>(pos)] > bv) {
        bv = nsdf_[static_cast<size_t>(pos)];
        best = pos;
      }
      ++pos;
    }
    if (best > 1 && best < maxLag) {
      // Sampling at integer lags under-reads high pitches; use the interpolated peak height.
      const double a = nsdf_[static_cast<size_t>(best) - 1], c = nsdf_[static_cast<size_t>(best) + 1];
      const double den = a - 2.0 * bv + c;
      if (std::fabs(den) > 1e-12) bv = std::min(1.0, bv - 0.125 * (a - c) * (a - c) / den);
      peaks.push_back({best, bv});
    }
  }
  if (peaks.empty()) return r;
  double key = 0.0;
  for (const auto& p : peaks) key = std::max(key, p.val);
  const Peak* pick = nullptr;
  for (const auto& p : peaks)
    if (p.val >= 0.88 * key) {
      pick = &p;
      break;
    }
  if (!pick || pick->idx < 2 || pick->idx >= maxLag) return r;
  r.clarity = pick->val;
  if (r.clarity < minClarity_) return r;
  const double tauD = parabolic(nsdf_.data(), pick->idx);
  double period = tauD * factor_;  // in full-rate samples

  // Refine at the full sample rate around the coarse period, over a long window.
  const size_t hist = fullFilled_;
  const size_t want = static_cast<size_t>(std::max(4096.0, 4.0 * period));
  const size_t L = std::min<size_t>({hist, want, 16384u});
  const int lo = static_cast<int>(std::floor(period)) - factor_ - 1, hi = static_cast<int>(std::ceil(period)) + factor_ + 1;
  if (L > static_cast<size_t>(hi) * 2 && lo > 2) {
    std::vector<double> x(L);
    for (size_t i = 0; i < L; ++i) x[i] = full_[(fullPos_ + full_.size() - L + i) % full_.size()];
    double mu = 0.0;
    for (double v : x) mu += v;
    mu /= static_cast<double>(L);
    for (auto& v : x) v -= mu;
    std::vector<double> pre(L + 1, 0.0);
    for (size_t i = 0; i < L; ++i) pre[i + 1] = pre[i] + x[i] * x[i];
    std::vector<double> cand(static_cast<size_t>(hi - lo + 3), 0.0);
    int bestI = -1;
    double bestV = -2.0;
    for (int tau = lo - 1; tau <= hi + 1; ++tau) {
      const size_t len = L - static_cast<size_t>(tau);
      double acc = 0.0;
      for (size_t j = 0; j < len; ++j) acc += x[j] * x[j + static_cast<size_t>(tau)];
      const double m = pre[len] + (pre[L] - pre[static_cast<size_t>(tau)]);
      const double v = m > 1e-12 ? 2.0 * acc / m : 0.0;
      cand[static_cast<size_t>(tau - (lo - 1))] = v;
      if (tau >= lo && tau <= hi && v > bestV) {
        bestV = v;
        bestI = tau;
      }
    }
    if (bestI >= 0 && bestV > 0.5 * r.clarity) {
      const double ref = parabolic(cand.data(), bestI - (lo - 1)) + (lo - 1);
      if (std::fabs(ref - period) < factor_ + 1.5) period = ref;
    }
  }
  r.freq = rate_ / period;
  r.valid = r.freq > 15.0 && r.freq < 4500.0;
  return r;
}

}  // namespace pedal
