#include "control/tuner.hpp"

#include <algorithm>
#include <cmath>

namespace pedal {

const std::vector<TunerMode>& Tuner::modes() {
  static const std::vector<TunerMode> m = {
      {"chromatic", "Chromatic", {}},
      {"guitar", "Guitar", {40, 45, 50, 55, 59, 64}},
      {"bass", "Bass", {28, 33, 38, 43}},
      {"open_d", "Open D", {38, 45, 50, 54, 57, 62}},
      {"open_e", "Open E", {40, 47, 52, 56, 59, 64}},
      {"open_g", "Open G", {38, 43, 50, 55, 59, 62}},
      {"open_a", "Open A", {40, 45, 52, 57, 61, 64}},
      {"dadgad", "DADGAD", {38, 45, 50, 55, 57, 62}},
  };
  return m;
}

int Tuner::modeIndex(const std::string& id) {
  const auto& m = modes();
  for (size_t i = 0; i < m.size(); ++i)
    if (id == m[i].id) return static_cast<int>(i);
  return -1;
}

const char* Tuner::noteName(int midi) {
  static const char* n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  return n[((midi % 12) + 12) % 12];
}

void Tuner::setReference(double hz) { ref_ = std::clamp(hz, 436.0, 445.0); }

void Tuner::setMode(int index) {
  if (index < 0 || index >= static_cast<int>(modes().size())) return;
  mode_ = index;
  reset();
}

void Tuner::reset() {
  d_ = Display();
  sinceValid_ = 1e9;
  histN_ = 0;
  lastMidi_ = -1000;
}

void Tuner::update(bool valid, double freq, double dtMs) {
  if (!valid || freq <= 0.0) {
    sinceValid_ += dtMs;
    d_.live = false;
    if (sinceValid_ > kHoldMs) {
      d_.active = false;
      d_.inTune = false;
      histN_ = 0;
    }
    return;
  }
  sinceValid_ = 0.0;
  // Median of three kills the occasional octave glitch without adding much lag.
  hist_[histN_ % 3] = freq;
  ++histN_;
  double f = freq;
  if (histN_ >= 3) {
    double a = hist_[0], b = hist_[1], c = hist_[2];
    f = std::max(std::min(a, b), std::min(std::max(a, b), c));
  }
  const double midiF = 69.0 + 12.0 * std::log2(f / ref_);
  const auto& md = modes()[static_cast<size_t>(mode_)];
  int target = static_cast<int>(std::lround(midiF));
  int strNo = 0;
  double centsRaw;
  if (!md.strings.empty()) {
    // Nearest string in pitch, so a flat string still reads as that string.
    double best = 1e9;
    size_t bi = 0;
    for (size_t i = 0; i < md.strings.size(); ++i) {
      const double dd = std::fabs(midiF - md.strings[i]);
      if (dd < best) { best = dd; bi = i; }
    }
    target = md.strings[bi];
    strNo = static_cast<int>(md.strings.size() - bi);
  }
  centsRaw = (midiF - target) * 100.0;
  centsRaw = std::clamp(centsRaw, -50.0, 50.0);
  if (target != lastMidi_ || !d_.active) {
    smCents_ = centsRaw;  // new note: jump straight to it
    lastMidi_ = target;
  } else {
    smCents_ += 0.5 * (centsRaw - smCents_);
  }
  d_.active = d_.live = true;
  d_.midi = target;
  d_.note = noteName(target);
  d_.octave = target / 12 - 1;
  d_.cents = smCents_;
  d_.freq = f;
  d_.string = strNo;
  d_.inTune = std::fabs(smCents_) <= kInTuneCents;
}

}  // namespace pedal
