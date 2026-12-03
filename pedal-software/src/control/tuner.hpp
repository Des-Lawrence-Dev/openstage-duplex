#pragma once
// Tuner: turns a stream of pitch readings into what a tuner pedal shows: note, octave, cents off, and (in a
// guitar/bass/open tuning mode) which string is being tuned. Pure logic: the Pedal feeds it readings; tests drive it
// directly. Modelled on the behaviour of a Korg Pitchblack-style pedal: chromatic mode plus fixed tunings, adjustable
// reference pitch (436-445 Hz), a held display after the note dies away, and optional output mute while it is on.
#include <string>
#include <vector>

namespace pedal {

struct TunerMode {
  const char* id;
  const char* label;
  std::vector<int> strings;  // MIDI notes, lowest string first; empty = chromatic
};

class Tuner {
 public:
  static const std::vector<TunerMode>& modes();
  static int modeIndex(const std::string& id);  // -1 if unknown

  void setReference(double hz);  // clamped to 436..445
  double reference() const { return ref_; }
  void setMode(int index);
  int mode() const { return mode_; }

  // Feed one reading (about every 40 ms). `dtMs` is the time since the previous reading.
  void update(bool valid, double freq, double dtMs);
  void reset();

  struct Display {
    bool active = false;   // a note is being shown (live or held)
    bool live = false;     // the reading is current (not held)
    std::string note = "-";  // "C", "C#", ...
    int octave = 0;
    int midi = 0;
    double cents = 0.0;    // smoothed, -50..+50 (to the nearest note, or the target string)
    double freq = 0.0;
    int string = 0;        // 1-based string number counted from the highest string; 0 = chromatic / none
    bool inTune = false;   // within +/-3 cents (Pitchblack-style green window is much tighter; this one is honest about our precision)
  };
  const Display& display() const { return d_; }
  static const char* noteName(int midi);

  static constexpr double kInTuneCents = 3.0;
  static constexpr double kHoldMs = 600.0;

 private:
  double ref_ = 440.0;
  int mode_ = 0;
  Display d_;
  double sinceValid_ = 1e9;
  double smCents_ = 0.0;
  int lastMidi_ = -1000;
  double hist_[3] = {};
  int histN_ = 0;
};

}  // namespace pedal
