// pedal_dsp.hpp - shared DSP primitives for the modular pedal library.
// Original implementation (MIT). Techniques are from public literature:
//  - TPT/zero-delay-feedback one-pole filters (V. Zavalishin, "The Art of VA Filter Design")
//  - RBJ biquad cookbook coefficients
//  - Shockley diode equation solved per sample by damped Newton iteration
//    (cf. D. Yeh & J. Smith, "Simulating guitar distortion circuits using wave digital
//     and nonlinear state-space formulations", DAFx 2008)
//  - Kaiser-windowed FIR half-band resampling
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace plib::dsp {

constexpr double kPi = 3.14159265358979323846;

inline float dbToLin(float db) { return std::pow(10.0f, db * 0.05f); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float lerpLog(float a, float b, float t) { return a * std::pow(b / a, t); }
inline float clamp01(float x) { return std::min(1.0f, std::max(0.0f, x)); }
inline float flushDenormal(float x) { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

// ---------------------------------------------------------------------------
// One-pole TPT filter: lowpass and highpass outputs from one state.
struct OnePole {
  double g = 0.0, G = 0.0, s = 0.0;
  void setCutoff(double fc, double fs) {
    fc = std::min(fc, 0.45 * fs);
    g = std::tan(kPi * fc / fs);
    G = g / (1.0 + g);
  }
  void reset() { s = 0.0; }
  // returns lowpass; highpass = x - lp
  inline float lp(float x) {
    double v = (x - s) * G;
    double y = v + s;
    s = y + v;
    return static_cast<float>(y);
  }
  inline float hp(float x) { return x - lp(x); }
};

// ---------------------------------------------------------------------------
// RBJ biquad, transposed direct form II.
struct Biquad {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
  void reset() { z1 = z2 = 0; }
  inline float process(float x) {
    double y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return static_cast<float>(y);
  }
  void set(double nb0, double nb1, double nb2, double a0, double na1, double na2) {
    b0 = nb0 / a0; b1 = nb1 / a0; b2 = nb2 / a0; a1 = na1 / a0; a2 = na2 / a0;
  }
  void lowShelf(double f, double fs, double gainDb, double S = 0.8) {
    f = std::min(f, 0.45 * fs);
    double A = std::pow(10.0, gainDb / 40.0), w = 2 * kPi * f / fs, c = std::cos(w), sn = std::sin(w);
    double alpha = sn / 2 * std::sqrt((A + 1 / A) * (1 / S - 1) + 2), t = 2 * std::sqrt(A) * alpha;
    set(A * ((A + 1) - (A - 1) * c + t), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - t),
        (A + 1) + (A - 1) * c + t, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - t);
  }
  void highShelf(double f, double fs, double gainDb, double S = 0.8) {
    f = std::min(f, 0.45 * fs);
    double A = std::pow(10.0, gainDb / 40.0), w = 2 * kPi * f / fs, c = std::cos(w), sn = std::sin(w);
    double alpha = sn / 2 * std::sqrt((A + 1 / A) * (1 / S - 1) + 2), t = 2 * std::sqrt(A) * alpha;
    set(A * ((A + 1) + (A - 1) * c + t), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - t),
        (A + 1) - (A - 1) * c + t, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - t);
  }
  void peaking(double f, double fs, double gainDb, double Q) {
    f = std::min(f, 0.45 * fs);
    double A = std::pow(10.0, gainDb / 40.0), w = 2 * kPi * f / fs, c = std::cos(w), sn = std::sin(w);
    double alpha = sn / (2 * Q);
    set(1 + alpha * A, -2 * c, 1 - alpha * A, 1 + alpha / A, -2 * c, 1 - alpha / A);
  }
};

// ---------------------------------------------------------------------------
// Parameter smoother (one-pole), updated once per block or control tick.
struct Smoothed {
  float cur = 0, target = 0, coef = 0.0f;
  void init(float v, float timeMs, float rateHz) {
    cur = target = v;
    coef = 1.0f - std::exp(-1.0f / (0.001f * timeMs * rateHz));
  }
  inline float next() { cur += (target - cur) * coef; return cur; }
};

// ---------------------------------------------------------------------------
// Diode (pair) solver: finds v with  v + R * I(v) = x  where
//   I(v) = Is*(exp(v/(nPos*Vt))-1)  for v>=0   (nPos diodes in series, forward)
//   I(v) = -Is*(exp(-v/(nNeg*Vt))-1) for v<0
// This is the exact steady-state behaviour of an op-amp feedback diode clipper
// (R = Rf, x = voltage the feedback resistor would develop alone) and of a
// series-resistor-to-diode-pair clipper (R = Rs, x = source voltage).
struct DiodeSolver {
  double Is = 2.52e-9;     // saturation current (1N914 class)
  double vtP = 0.02585 * 1.752;  // ideality * thermal voltage, per diode
  double vtN = 0.02585 * 1.752;
  double nP = 1, nN = 1;   // diodes in series each direction
  double v = 0;            // warm start
  void set(double isat, double ideality, double nPos, double nNeg) {
    Is = isat; vtP = vtN = 0.02585 * ideality; nP = nPos; nN = nNeg;
  }
  inline float solve(double x, double R) {
    const double bp = vtP * nP, bn = vtN * nN;
    double a = v;
    // initial guess from the asinh closed form keeps Newton inside its basin
    double g = (x >= 0) ? bp * std::asinh(x / (R * Is * 2.0 + 1e-30)) : -bn * std::asinh(-x / (R * Is * 2.0 + 1e-30));
    if (std::fabs(g) < std::fabs(x)) a = g; else a = x;
    for (int i = 0; i < 30; ++i) {
      double ex, f, df;
      if (a >= 0) { ex = std::exp(std::min(a / bp, 60.0)); f = a + R * Is * (ex - 1) - x; df = 1 + R * Is / bp * ex; }
      else        { ex = std::exp(std::min(-a / bn, 60.0)); f = a - R * Is * (ex - 1) - x; df = 1 + R * Is / bn * ex; }
      double step = f / df;
      step = std::max(-0.25, std::min(0.25, step));
      a -= step;
      if (std::fabs(step) < 1e-13) break;
    }
    v = a;
    return static_cast<float>(a);
  }

  // Antiderivative of the clipper transfer function y = f(x), expressed through the solved v:
  //   F(x) = v^2/2 + R*( v*I(v) - J(v) ),  J(v) = integral of I from 0 to v  (closed form)
  inline double antiderivative(double vv, double R) const {
    const double bp = vtP * nP, bn = vtN * nN;
    double I, J;
    if (vv >= 0) { double ex = std::exp(std::min(vv / bp, 60.0)); I = Is * (ex - 1); J = Is * bp * (ex - 1) - Is * vv; }
    else         { double ex = std::exp(std::min(-vv / bn, 60.0)); I = -Is * (ex - 1); J = Is * bn * (ex - 1) + Is * vv; }
    return 0.5 * vv * vv + R * (vv * I - J);
  }
  // First-order antiderivative anti-aliased version of solve(): removes most of the aliasing a
  // sharp clipper generates, at the cost of half a sample of delay.
  inline float solveADAA(double x, double R) {
#ifdef PEDAL_NO_ADAA
    return solve(x, R);
#endif
    const double xp = xPrev;
    const double f1 = solve(x, R);
    const double F1 = antiderivative(f1, R);
    double y;
    if (std::fabs(x - xp) < 1e-3) {
      y = solve(0.5 * (x + xp), R);
      v = f1;
    } else {
      y = (F1 - FPrev) / (x - xp);
    }
    xPrev = x; FPrev = F1;
    return static_cast<float>(y);
  }
  void resetState() { v = 0; xPrev = 0; FPrev = 0; }
  double xPrev = 0, FPrev = 0;
};

// ---------------------------------------------------------------------------
// tanh with first-order antiderivative anti-aliasing: F(x) = log(cosh(x)).
struct AdaaTanh {
  double xp = 0, Fp = 0;
  void reset() { xp = Fp = 0; }
  static inline double logcosh(double x) {
    const double a = std::fabs(x);
    return a + std::log1p(std::exp(-2.0 * a)) - 0.6931471805599453;
  }
  inline float tick(float xin) {
    const double x = xin;
    double y;
    if (std::fabs(x - xp) < 1e-3) y = std::tanh(0.5 * (x + xp));
    else y = (logcosh(x) - Fp) / (x - xp);
    xp = x; Fp = logcosh(x);
    return static_cast<float>(y);
  }
};

// ---------------------------------------------------------------------------
// Kaiser-windowed 2x resampler stage (linear phase). N taps (odd), fc normalised to the HIGH rate.
template <int N>
struct Resampler2x {
  static constexpr int kTaps = N;
  std::array<float, N> h{}, upBuf{}, dnBuf{};
  int upPos = 0, dnPos = 0;

  static double bessel0(double x) {
    double s = 1, t = 1;
    for (int k = 1; k < 40; ++k) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; }
    return s;
  }
  Resampler2x(double fc, double beta) {
    const int M = N - 1;
    double sum = 0;
    std::array<double, N> d{};
    for (int n = 0; n < N; ++n) {
      double m = n - M / 2.0;
      double sinc = (m == 0) ? 2 * fc : std::sin(2 * kPi * fc * m) / (kPi * m);
      double r = 2.0 * n / M - 1.0;
      double w = bessel0(beta * std::sqrt(std::max(0.0, 1 - r * r))) / bessel0(beta);
      d[n] = sinc * w; sum += d[n];
    }
    for (int n = 0; n < N; ++n) h[n] = static_cast<float>(d[n] / sum);
  }
  void reset() { upBuf.fill(0); dnBuf.fill(0); upPos = dnPos = 0; }

  // one low-rate sample in -> two high-rate samples out
  inline void up(float x, float* out) {
    for (int phase = 0; phase < 2; ++phase) {
      upBuf[upPos] = (phase == 0) ? x : 0.0f;
      float acc = 0;
      int idx = upPos;
      for (int k = 0; k < N; ++k) { acc += h[k] * upBuf[idx]; idx = (idx == 0) ? N - 1 : idx - 1; }
      out[phase] = acc * 2.0f;
      upPos = (upPos + 1) % N;
    }
  }
  // two high-rate samples in -> one low-rate sample out
  inline float down(const float* in) {
    float acc = 0;
    for (int phase = 0; phase < 2; ++phase) {
      dnBuf[dnPos] = in[phase];
      if (phase == 1) {
        int idx = dnPos;
        for (int k = 0; k < N; ++k) { acc += h[k] * dnBuf[idx]; idx = (idx == 0) ? N - 1 : idx - 1; }
      }
      dnPos = (dnPos + 1) % N;
    }
    return acc;
  }
};

// 4x oversampler from two cascaded 2x stages.
//  stage A (fs -> 2fs): sharp 63-tap filter, passband ~19.5 kHz, stopband from ~27 kHz at fs=48k
//  stage B (2fs -> 4fs): short 15-tap filter; only has to reject images far above the audio band
struct Oversampler4x {
  Resampler2x<63> a{0.244, 7.6};
  Resampler2x<15> b{0.25, 5.0};
  void reset() { a.reset(); b.reset(); }
  static constexpr int kFactor = 4;
  // latency in base-rate samples: A = 2*31/2, B = 2*7/4
  static constexpr float latencySamples() { return 31.0f + 3.5f; }
  inline void up(float x, float* out4) {
    float mid[2];
    a.up(x, mid);
    b.up(mid[0], out4);
    b.up(mid[1], out4 + 2);
  }
  inline float down(const float* in4) {
    float mid[2];
    mid[0] = b.down(in4);
    mid[1] = b.down(in4 + 2);
    return a.down(mid);
  }
};

}  // namespace plib::dsp
