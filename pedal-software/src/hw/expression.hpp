#pragma once
// Expression-pedal and analog input conditioning: calibration (heel/toe), learn mode, dead zones, response
// curve, smoothing and a change threshold, so a noisy pot becomes clean 0..1 control values.
#include <cstdint>

namespace pedal {

struct ExpressionCal {
  int rawMin = 0, rawMax = 4095;  // heel and toe readings
  float deadzone = 0.02f;         // fraction at each end that snaps to 0 / 1
  float curve = 1.0f;             // output = x^curve (1 = linear, >1 slow start, <1 fast start)
  float smoothing = 0.35f;        // 0 = none, towards 1 = heavy (one-pole low-pass per sample)
  float minStep = 0.004f;         // output changes smaller than this are not reported
  bool invert = false;
};

class ExpressionChannel {
 public:
  explicit ExpressionChannel(const ExpressionCal& cal = ExpressionCal()) : cal_(cal) {}
  const ExpressionCal& cal() const { return cal_; }
  void setCal(const ExpressionCal& c) { cal_ = c; }

  // Learn: move the pedal heel to toe; stop() keeps the range seen (ignored if it is too small to be real).
  void startLearn();
  bool stopLearn();  // true if the new range was accepted
  bool learning() const { return learning_; }
  int lastRaw() const { return lastRaw_; }  // latest reading, for the calibration screen
  int learnMin() const { return learnMin_; }
  int learnMax() const { return learnMax_; }

  // Feed a raw reading. Returns true and sets `out` (0..1) when the value moved enough to report.
  // The first reading always reports.
  bool update(int raw, float& out);
  float value() const { return value_; }

 private:
  ExpressionCal cal_;
  bool learning_ = false, have_ = false, reported_ = false;
  int learnMin_ = 4095, learnMax_ = 0, lastRaw_ = 0;
  float smooth_ = 0, value_ = 0, lastReported_ = -1;
};

}  // namespace pedal
