// Guitar input block: pickup + volume pot + cable + pedal input impedance.
// Models the passive network between the strings and the first stage of a pedal, so that
// input loading (fuzz clean-up with the guitar volume, "tone sucking", cable brightness loss)
// behaves as it does on real hardware.  MIT licence, original implementation.
//
// Network (all values are typical published ranges, not captures of any product):
//   Vs --Rdc--L--+--[Rp pot top .. wiper .. bottom]-- gnd        Cp = pickup winding capacitance
//                |                    |                          Cc = cable capacitance
//               Cp                  Cc, RL (pedal input)         RL = pedal input impedance
// Solved as two cascaded sections (documented approximation, interaction between them ignored):
//   stage 1: source RLC resonance loaded by the pot / pedal:   V_A/Vs = 1/(1+(Rdc+sL)(1/Rload+sC1))
//   stage 2: divider + low-pass behind the wiper:              g/(1+s*Rth*Cc2)
// The cable capacitance migrates from stage 1 (volume full) to stage 2 (volume down) as x' falls,
// which reproduces the familiar "treble returns when you roll the volume off" behaviour.
#pragma once
#include "pedal_dsp.hpp"

namespace plib::dsp {

struct PickupPreset {
  const char* name;
  float rdc;     // winding resistance, ohms
  float henries; // inductance
  float cp;      // winding capacitance, farads
  float pot;     // volume pot value, ohms
};

inline constexpr PickupPreset kPickups[] = {
    {"single_coil",   6000.f,  2.5f, 120e-12f, 250e3f},
    {"humbucker",     8000.f,  4.5f, 150e-12f, 500e3f},
    {"hot_humbucker", 14000.f, 8.0f, 150e-12f, 500e3f},
    {"p90",           8000.f,  6.0f, 130e-12f, 500e3f},
    {"low_output_vintage", 5500.f, 2.2f, 100e-12f, 250e3f},
};
inline constexpr int kNumPickups = 5;

struct GuitarInput {
  bool enabled = false;
  int preset = 0;
  float volume = 1.f;        // 0..1 knob position (audio taper)
  float cableMeters = 3.f;   // ~100 pF per metre
  float loadOhms = 1e6f;     // pedal input impedance
  float cablePfPerM = 100.f;

  void prepare(double sampleRate) { fs_ = sampleRate; update(); reset(); }
  void reset() { s1_.reset(); s2_.reset(); }
  void configure(bool on, int presetIdx, float vol, float cableM, float loadZ) {
    enabled = on;
    preset = presetIdx < 0 ? 0 : (presetIdx >= kNumPickups ? kNumPickups - 1 : presetIdx);
    volume = vol < 0 ? 0 : (vol > 1 ? 1 : vol);
    cableMeters = cableM; loadOhms = loadZ; update();
  }
  inline float process(float x) { return enabled ? s2_.process(s1_.process(x)) * gain_ : x; }

  // analytic magnitude (linear) at frequency f, for tests and UI plots
  double magnitudeAt(double f) const {
    const double w = 2 * kPi * f;
    const double re1 = d0_ - d2_ * w * w, im1 = d1_ * w;
    const double m1 = 1.0 / std::sqrt(re1 * re1 + im1 * im1);
    const double m2 = 1.0 / std::sqrt(1.0 + (w * tau2_) * (w * tau2_));
    return m1 * m2 * gain_;
  }

 private:
  double fs_ = 48000;
  Biquad s1_, s2_;
  double d0_ = 1, d1_ = 0, d2_ = 0, tau2_ = 0;
  float gain_ = 1.f;

  void update() {
    const PickupPreset& p = kPickups[preset];
    const double Rdc = p.rdc, L = p.henries, Rp = p.pot, RL = loadOhms;
    const double xa = static_cast<double>(volume) * volume;  // audio taper
    const double Rtop = Rp * (1.0 - xa), Rbot = Rp * xa;
    const double RbotL = (Rbot * RL) / (Rbot + RL + 1e-9);
    const double Rwiper = Rtop + RbotL;                       // load seen at node A through the pot
    const double Rload = 1.0 / (1.0 / Rp + 1.0 / std::max(Rwiper, 1.0));
    const double Cc = static_cast<double>(cableMeters) * cablePfPerM * 1e-12;
    const double C1 = p.cp + Cc * xa;                         // cable at node A when the volume is up
    const double Cc2 = Cc * (1.0 - xa);                       // behind the wiper when it is rolled off
    gain_ = static_cast<float>(Rwiper > 0 ? RbotL / Rwiper : 1.0);
    const double Rth = (Rbot * (Rtop + Rdc)) / (Rbot + Rtop + Rdc + 1e-9);
    d0_ = 1.0 + Rdc / Rload; d1_ = L / Rload + Rdc * C1; d2_ = L * C1;
    tau2_ = Rth * Cc2;
    const double k = 2.0 * fs_;
    // stage 1: 1/(d0 + d1 s + d2 s^2), bilinear s = k (1-z)/(1+z)
    const double a0 = d0_ + d1_ * k + d2_ * k * k;
    const double a1 = 2.0 * d0_ - 2.0 * d2_ * k * k;
    const double a2 = d0_ - d1_ * k + d2_ * k * k;
    s1_.set(1.0, 2.0, 1.0, a0, a1, a2);
    // stage 2: 1/(1 + s tau)
    const double t = tau2_ * k;
    s2_.set(1.0, 1.0, 0.0, 1.0 + t, 1.0 - t, 0.0);
  }
};

}  // namespace plib::dsp
