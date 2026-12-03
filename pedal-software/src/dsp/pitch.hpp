#pragma once
// Monophonic pitch detection for the tuner: McLeod (NSDF) peak picking on a decimated copy of the signal
// for robustness, then a refinement at the full sample rate for fine accuracy. Handles 20 Hz .. ~2 kHz.
// Not real-time safe (allocates on construction only; analyze() is ~1.5 M multiply-adds): run it on the
// control thread or a worker, never in the audio callback.
#include <cstddef>
#include <vector>

namespace pedal {

struct PitchResult {
  bool valid = false;
  double freq = 0.0;     // Hz
  double clarity = 0.0;  // 0..1, height of the correlation peak (1 = perfectly periodic)
  double levelDb = -120.0;  // RMS level of the analysed block, dBFS
};

class PitchTracker {
 public:
  explicit PitchTracker(double sampleRate);
  void reset();
  void push(const float* x, size_t n);  // any amount, any time
  size_t sinceAnalysis() const { return sinceAnalysis_; }
  bool ready() const { return decFilled_ >= kWindow; }
  // Analyse the most recent audio. Always returns a result; `valid` is false for silence, noise or unclear pitch.
  PitchResult analyze();
  void setGateDb(double db) { gateDb_ = db; }
  void setMinClarity(double c) { minClarity_ = c; }

  static constexpr int kWindow = 2048;     // decimated samples analysed per block
  static constexpr int kMaxLag = 700;      // decimated lags searched (lowest pitch ~ 17 Hz at 12 kHz)
  static constexpr int kFullHistory = 32768;

 private:
  struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    double step(double x) {
      const double y = b0 * x + z1;
      z1 = b1 * x - a1 * y + z2;
      z2 = b2 * x - a2 * y;
      return y;
    }
  };
  double rate_, rateD_ = 12000.0;
  int factor_ = 1, phase_ = 0;
  Biquad lp_[2];
  std::vector<float> full_, dec_;
  size_t fullPos_ = 0, fullFilled_ = 0, decPos_ = 0, decFilled_ = 0, sinceAnalysis_ = 0;
  double gateDb_ = -60.0, minClarity_ = 0.80;
  std::vector<double> nsdf_, tmp_;
};

}  // namespace pedal
