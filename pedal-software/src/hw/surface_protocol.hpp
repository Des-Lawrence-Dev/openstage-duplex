#pragma once
// Frame encoding/decoding for the control-surface link (see contracts/surface-protocol.md).
#include <cstdint>
#include <string>
#include <vector>

namespace pedal {

uint16_t crc16(const uint8_t* data, size_t n);  // CRC-16/CCITT-FALSE

namespace msg {
constexpr uint8_t kHello = 0x01, kPing = 0x02, kPong = 0x03, kSwitch = 0x10, kEncoder = 0x11, kAnalog = 0x12, kLed = 0x20, kStrip = 0x21, kBrightness = 0x22;
}

struct Frame {
  uint8_t type = 0;
  std::vector<uint8_t> body;
};

std::vector<uint8_t> encodeFrame(uint8_t type, const std::vector<uint8_t>& body = {});

// Feed raw bytes as they arrive; complete valid frames are appended to `out`.
class FrameDecoder {
 public:
  void feed(const uint8_t* data, size_t n, std::vector<Frame>& out);
  uint64_t badFrames() const { return bad_; }  // CRC failures, oversize and truncated frames
  uint64_t goodFrames() const { return good_; }

 private:
  void finish(std::vector<Frame>& out);
  std::vector<uint8_t> buf_;
  bool inFrame_ = false, escape_ = false;
  uint64_t bad_ = 0, good_ = 0;
};

// Builders for host -> MCU frames.
std::vector<uint8_t> makeHello();
std::vector<uint8_t> makePing(uint8_t seq);
std::vector<uint8_t> makeLed(int id, int r, int g, int b);
std::vector<uint8_t> makeStrip(int id, int r, int g, int b, const std::string& text);
std::vector<uint8_t> makeBrightness(int level);

}  // namespace pedal
