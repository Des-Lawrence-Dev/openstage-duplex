#pragma once
// Per-user settings kept between sessions (settings.json): expression-pedal calibration, panel brightness,
// MIDI channel, serial speed, and where the player left off (set-list and position).
//
// Loading never fails hard: a missing file gives defaults; a damaged file falls back to settings.json.bak, then to
// defaults, and says so in `notes`. Bad or out-of-range values are replaced by defaults one at a time.
#include <map>
#include <string>
#include <vector>

#include "core/json.hpp"
#include "hw/expression.hpp"

namespace pedal {

struct Settings {
  int midiChannel = -1;     // 0..15, or -1 for all
  int surfaceBaud = 115200;
  int brightness = 255;     // 0..255 for the panel LEDs and strips
  // Tuner
  double tunerRef = 440.0;                // 436..445 Hz
  std::string tunerMode = "chromatic";  // chromatic, guitar, bass, open_d, open_e, open_g, open_a, dadgad
  bool tunerMute = true;                  // mute the outputs while the tuner is on
  int tunerInput = 0;                     // input bus tapped: 0 = in1 .. 3 = usb_in_2
  std::map<int, ExpressionCal> expression;  // by input number (1-based)
  std::string lastPreset;   // file name in the library, when no set-list is in use
  std::string lastSetlist;  // file name in the set-list folder
  int lastIndex = 0;        // 0-based position in the set-list

  Json toJson() const;
  static Settings fromJson(const Json& j, std::vector<std::string>* notes = nullptr);

  enum class Source { File, Backup, Defaults };
  // `path` may not exist. Returns where the values came from; `notes` collects anything worth telling the user.
  static Settings load(const std::string& path, Source* source = nullptr, std::vector<std::string>* notes = nullptr);
  bool save(const std::string& path, std::string* err = nullptr) const;
};

}  // namespace pedal
