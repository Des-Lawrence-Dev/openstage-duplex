#include "hw/surface_protocol.hpp"

#include <algorithm>

namespace pedal {

uint16_t crc16(const uint8_t* d, size_t n) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < n; ++i) {
    crc = static_cast<uint16_t>(crc ^ (static_cast<uint16_t>(d[i]) << 8));
    for (int b = 0; b < 8; ++b) crc = static_cast<uint16_t>((crc & 0x8000) ? (crc << 1) ^ 0x1021 : (crc << 1));
  }
  return crc;
}

std::vector<uint8_t> encodeFrame(uint8_t type, const std::vector<uint8_t>& body) {
  std::vector<uint8_t> raw;
  raw.push_back(type);
  raw.insert(raw.end(), body.begin(), body.end());
  const uint16_t c = crc16(raw.data(), raw.size());
  raw.push_back(static_cast<uint8_t>(c & 0xff));
  raw.push_back(static_cast<uint8_t>(c >> 8));
  std::vector<uint8_t> out;
  out.push_back(0x7E);
  for (uint8_t b : raw) {
    if (b == 0x7E || b == 0x7D) {
      out.push_back(0x7D);
      out.push_back(static_cast<uint8_t>(b ^ 0x20));
    } else {
      out.push_back(b);
    }
  }
  out.push_back(0x7E);
  return out;
}

void FrameDecoder::finish(std::vector<Frame>& out) {
  // content = type + body + crc(2)
  if (buf_.size() < 3 || buf_.size() > 1 + 255 + 2) {
    if (!buf_.empty()) ++bad_;
    return;
  }
  const size_t n = buf_.size() - 2;
  const uint16_t got = static_cast<uint16_t>(buf_[n] | (buf_[n + 1] << 8));
  if (crc16(buf_.data(), n) != got) {
    ++bad_;
    return;
  }
  Frame f;
  f.type = buf_[0];
  f.body.assign(buf_.begin() + 1, buf_.begin() + static_cast<std::ptrdiff_t>(n));
  out.push_back(std::move(f));
  ++good_;
}

void FrameDecoder::feed(const uint8_t* data, size_t n, std::vector<Frame>& out) {
  for (size_t i = 0; i < n; ++i) {
    const uint8_t b = data[i];
    if (b == 0x7E) {
      if (inFrame_ && !buf_.empty()) {
        if (escape_) ++bad_;  // frame ended in the middle of an escape
        else finish(out);
      }
      buf_.clear();
      escape_ = false;
      inFrame_ = true;  // a delimiter both ends one frame and may start the next
      continue;
    }
    if (!inFrame_) continue;
    if (buf_.size() > 600) {  // runaway frame: drop until the next delimiter
      buf_.clear();
      inFrame_ = false;
      ++bad_;
      continue;
    }
    if (escape_) {
      buf_.push_back(static_cast<uint8_t>(b ^ 0x20));
      escape_ = false;
    } else if (b == 0x7D) {
      escape_ = true;
    } else {
      buf_.push_back(b);
    }
  }
}

static uint8_t u8(int v) { return static_cast<uint8_t>(std::max(0, std::min(255, v))); }

std::vector<uint8_t> makeHello() { return encodeFrame(msg::kHello); }
std::vector<uint8_t> makePing(uint8_t seq) { return encodeFrame(msg::kPing, {seq}); }
std::vector<uint8_t> makeLed(int id, int r, int g, int b) { return encodeFrame(msg::kLed, {u8(id), u8(r), u8(g), u8(b)}); }
std::vector<uint8_t> makeStrip(int id, int r, int g, int b, const std::string& text) {
  std::string t;
  for (char c : text) {
    if (t.size() >= 12) break;
    t.push_back(c >= 32 && c < 127 ? c : '?');
  }
  std::vector<uint8_t> body{u8(id), u8(r), u8(g), u8(b), static_cast<uint8_t>(t.size())};
  body.insert(body.end(), t.begin(), t.end());
  return encodeFrame(msg::kStrip, body);
}
std::vector<uint8_t> makeBrightness(int level) { return encodeFrame(msg::kBrightness, {u8(level)}); }

}  // namespace pedal
