#pragma once
// MIDI output: building messages from the JSON a preset describes, and a writer for a raw MIDI byte device
// (ALSA rawmidi nodes such as /dev/snd/midiC1D0, a USB-MIDI device, a serial port wired as MIDI, or a FIFO/file).
//
// Message objects (channel is 1..16, default 1; numbers 0..127):
//   { "type": "pc",  "program": 5, "bank": { "msb": 0, "lsb": 2 } }      bank is optional (sends CC 0 and CC 32 first)
//   { "type": "cc",  "controller": 11, "value": 64 }                      "value": "input" uses the control's 0..1 value
//   { "type": "note_on" | "note_off", "note": 60, "velocity": 100 }
//   { "type": "sysex", "data": [126, 127, 9, 1] }  or  "data": "7e 7f 09 01"   (F0 and F7 are added; bytes must be <= 0x7F)
//   { "type": "mmc", "command": "play" | "stop" | "pause" | "record" | "rewind" | "fast_forward", "device": 127 }
//   { "type": "start" | "stop" | "continue" }                              system real-time
#include <cstdint>
#include <string>
#include <vector>

#include "core/json.hpp"

namespace pedal {

// `input` (0..1) is used where a message says "value": "input"; with allowInput false such a message is an error
// (scene and on-load messages have no control value).
bool buildMidiMessage(const Json& m, std::vector<uint8_t>& out, std::string* err, bool allowInput = true, float input = 1.0f);

class MidiWriter {
 public:
  ~MidiWriter() { close(); }
  bool open(const std::string& path, std::string* err);
  void close();
  bool isOpen() const { return fd_ >= 0; }
  // Writes the whole message in one write (a message is never split). Returns false if the device was not ready:
  // MIDI is dropped rather than blocking the control thread.
  bool send(const std::vector<uint8_t>& bytes);
  uint64_t sent() const { return sent_; }
  uint64_t dropped() const { return dropped_; }

 private:
  int fd_ = -1;
  uint64_t sent_ = 0, dropped_ = 0;
};

}  // namespace pedal
