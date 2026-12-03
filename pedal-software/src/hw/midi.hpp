#pragma once
// MIDI input: a byte-stream parser (running status, real-time bytes, SysEx skipped) and a mapping to pedal control
// events. Sources a preset can bind: "pc.<n>" (program change n, 0-based), "cc.<n>" (controller n, value 0..1),
// "note.<n>" (note on = press, note off = release). Input only; MIDI out is not built.
#include <cstdint>
#include <vector>

#include "control/pedal.hpp"

namespace pedal {

struct MidiMessage {
  enum Type { NoteOff, NoteOn, ControlChange, ProgramChange } type = NoteOn;
  int channel = 0;  // 0..15
  int data1 = 0, data2 = 0;
};

class MidiParser {
 public:
  void feed(const uint8_t* data, size_t n, std::vector<MidiMessage>& out);

 private:
  int status_ = 0, need_ = 0, have_ = 0;
  uint8_t d_[2] = {0, 0};
  bool sysex_ = false;
};

// `channel`: 0..15 to accept one channel, -1 for all. Appends the control events to `out`.
void midiToControl(const MidiMessage& m, int channel, std::vector<ControlEvent>& out);

}  // namespace pedal
