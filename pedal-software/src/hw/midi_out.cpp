#include "hw/midi_out.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <sstream>

#include <fcntl.h>
#include <unistd.h>

namespace pedal {

namespace {
bool num7(const Json& j, const char* key, int def, bool required, int lo, int hi, int& out, std::string* err) {
  if (!j.has(key)) {
    if (required) {
      if (err) *err = std::string("midi message needs \"") + key + "\"";
      return false;
    }
    out = def;
    return true;
  }
  if (!j[key].isNumber()) {
    if (err) *err = std::string("midi \"") + key + "\" must be a number";
    return false;
  }
  const double v = j[key].asNumber();
  if (v != std::floor(v) || v < lo || v > hi) {
    if (err) *err = std::string("midi \"") + key + "\" must be a whole number from " + std::to_string(lo) + " to " + std::to_string(hi);
    return false;
  }
  out = static_cast<int>(v);
  return true;
}
}  // namespace

bool buildMidiMessage(const Json& m, std::vector<uint8_t>& out, std::string* err, bool allowInput, float input) {
  auto fail = [&](const std::string& s) {
    if (err) *err = s;
    return false;
  };
  if (!m.isObject()) return fail("a midi message must be an object with a \"type\"");
  const std::string t = m["type"].asString();
  int ch = 1;
  if (!num7(m, "channel", 1, false, 1, 16, ch, err)) return false;
  const uint8_t c = static_cast<uint8_t>(ch - 1);
  std::vector<uint8_t> b;
  int v1 = 0, v2 = 0;
  if (t == "pc") {
    if (!num7(m, "program", 0, true, 0, 127, v1, err)) return false;
    if (m.has("bank")) {
      const Json& bk = m["bank"];
      int msb = 0, lsb = 0;
      if (!bk.isObject() || !num7(bk, "msb", 0, false, 0, 127, msb, err) || !num7(bk, "lsb", 0, false, 0, 127, lsb, err)) return err && err->empty() ? fail("midi \"bank\" must be {msb, lsb}") : false;
      b = {static_cast<uint8_t>(0xB0 | c), 0, static_cast<uint8_t>(msb), static_cast<uint8_t>(0xB0 | c), 32, static_cast<uint8_t>(lsb)};
    }
    b.push_back(static_cast<uint8_t>(0xC0 | c));
    b.push_back(static_cast<uint8_t>(v1));
  } else if (t == "cc") {
    if (!num7(m, "controller", 0, true, 0, 127, v1, err)) return false;
    if (m["value"].isString()) {
      if (m["value"].asString() != "input") return fail("midi cc \"value\" must be 0..127 or \"input\"");
      if (!allowInput) return fail("\"value\": \"input\" only makes sense on a control binding");
      v2 = static_cast<int>(std::lround(std::max(0.0f, std::min(1.0f, input)) * 127.0f));
    } else if (!num7(m, "value", 0, true, 0, 127, v2, err)) {
      return false;
    }
    b = {static_cast<uint8_t>(0xB0 | c), static_cast<uint8_t>(v1), static_cast<uint8_t>(v2)};
  } else if (t == "note_on" || t == "note_off") {
    if (!num7(m, "note", 0, true, 0, 127, v1, err) || !num7(m, "velocity", t == "note_on" ? 100 : 0, false, 0, 127, v2, err)) return false;
    b = {static_cast<uint8_t>((t == "note_on" ? 0x90 : 0x80) | c), static_cast<uint8_t>(v1), static_cast<uint8_t>(v2)};
  } else if (t == "sysex") {
    std::vector<int> data;
    const Json& d = m["data"];
    if (d.isArray()) {
      for (size_t i = 0; i < d.size(); ++i) {
        if (!d.at(i).isNumber()) return fail("midi sysex data must be numbers");
        data.push_back(static_cast<int>(d.at(i).asNumber()));
      }
    } else if (d.isString()) {
      std::stringstream ss(d.asString());
      std::string tok;
      while (ss >> tok) {
        char* end = nullptr;
        const long x = std::strtol(tok.c_str(), &end, 16);
        if (*end != 0 || tok.size() > 2) return fail("midi sysex data: '" + tok + "' is not a hex byte");
        data.push_back(static_cast<int>(x));
      }
    } else {
      return fail("midi sysex needs \"data\" (a list of numbers or a hex string)");
    }
    if (data.empty() || data.size() > 256) return fail("midi sysex data must be 1 to 256 bytes");
    b.push_back(0xF0);
    for (int x : data) {
      if (x < 0 || x > 0x7F) return fail("midi sysex bytes must be 0..127 (F0 and F7 are added for you)");
      b.push_back(static_cast<uint8_t>(x));
    }
    b.push_back(0xF7);
  } else if (t == "mmc") {
    static const struct { const char* name; uint8_t code; } kCmd[] = {{"stop", 0x01}, {"play", 0x02}, {"fast_forward", 0x04}, {"rewind", 0x05}, {"record", 0x06}, {"pause", 0x09}};
    int dev = 0x7F;
    if (!num7(m, "device", 0x7F, false, 0, 127, dev, err)) return false;
    uint8_t code = 0;
    for (const auto& k : kCmd)
      if (m["command"].asString() == k.name) code = k.code;
    if (!code) return fail("midi mmc \"command\" must be play, stop, pause, record, rewind or fast_forward");
    b = {0xF0, 0x7F, static_cast<uint8_t>(dev), 0x06, code, 0xF7};
  } else if (t == "start") {
    b = {0xFA};
  } else if (t == "stop") {
    b = {0xFC};
  } else if (t == "continue") {
    b = {0xFB};
  } else {
    return fail("midi \"type\" must be pc, cc, note_on, note_off, sysex, mmc, start, stop or continue");
  }
  out = std::move(b);
  return true;
}

bool MidiWriter::open(const std::string& path, std::string* err) {
  close();
  fd_ = ::open(path.c_str(), O_WRONLY | O_NONBLOCK | O_NOCTTY);
  if (fd_ < 0) {
    if (err) *err = "cannot open " + path + ": " + std::strerror(errno);
    return false;
  }
  return true;
}

void MidiWriter::close() {
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
}

bool MidiWriter::send(const std::vector<uint8_t>& bytes) {
  if (fd_ < 0 || bytes.empty()) return false;
  const ssize_t n = ::write(fd_, bytes.data(), bytes.size());
  if (n == static_cast<ssize_t>(bytes.size())) {
    ++sent_;
    return true;
  }
  ++dropped_;  // not ready, or a short write: never retry half a message
  return false;
}

}  // namespace pedal
