#include "hw/midi.hpp"

namespace pedal {

void MidiParser::feed(const uint8_t* data, size_t n, std::vector<MidiMessage>& out) {
  for (size_t i = 0; i < n; ++i) {
    const uint8_t b = data[i];
    if (b >= 0xF8) continue;  // real-time bytes may appear anywhere and change nothing
    if (b & 0x80) {
      if (b == 0xF0) { sysex_ = true; status_ = 0; continue; }
      if (b == 0xF7) { sysex_ = false; continue; }
      sysex_ = false;
      if (b >= 0xF0) { status_ = 0; continue; }  // other system common messages are ignored
      status_ = b;
      const int hi = b & 0xF0;
      need_ = (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
      have_ = 0;
      continue;
    }
    if (sysex_ || status_ == 0) continue;
    d_[have_++] = b;
    if (have_ < need_) continue;
    have_ = 0;  // running status: the next data bytes reuse `status_`
    const int hi = status_ & 0xF0;
    MidiMessage m;
    m.channel = status_ & 0x0F;
    m.data1 = d_[0];
    m.data2 = need_ == 2 ? d_[1] : 0;
    if (hi == 0x80) m.type = MidiMessage::NoteOff;
    else if (hi == 0x90) m.type = m.data2 == 0 ? MidiMessage::NoteOff : MidiMessage::NoteOn;  // velocity 0 = off
    else if (hi == 0xB0) m.type = MidiMessage::ControlChange;
    else if (hi == 0xC0) m.type = MidiMessage::ProgramChange;
    else continue;  // aftertouch, pitch bend: not mapped
    out.push_back(m);
  }
}

void midiToControl(const MidiMessage& m, int channel, std::vector<ControlEvent>& out) {
  if (channel >= 0 && m.channel != channel) return;
  ControlEvent e;
  switch (m.type) {
    case MidiMessage::ControlChange:
      e.source = "cc." + std::to_string(m.data1);
      e.kind = ControlEvent::Value;
      e.value = static_cast<float>(m.data2) / 127.0f;
      out.push_back(e);
      break;
    case MidiMessage::ProgramChange:
      e.source = "pc." + std::to_string(m.data1);
      e.kind = ControlEvent::Press;
      out.push_back(e);
      e.kind = ControlEvent::Release;
      out.push_back(e);
      break;
    case MidiMessage::NoteOn:
      e.source = "note." + std::to_string(m.data1);
      e.kind = ControlEvent::Press;
      out.push_back(e);
      break;
    case MidiMessage::NoteOff:
      e.source = "note." + std::to_string(m.data1);
      e.kind = ControlEvent::Release;
      out.push_back(e);
      break;
  }
}

}  // namespace pedal
