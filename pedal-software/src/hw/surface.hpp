#pragma once
// The SoC end of the control-surface link (contracts/surface-protocol.md): reads switch / encoder / analog
// frames from the front-panel MCU and turns them into pedal control events; sends LED and scribble-strip
// updates when the state bus says they changed; pings and supervises the link.
//
// Tested against a fake MCU over a socketpair. Never run against real panel hardware.
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "control/pedal.hpp"
#include "hw/encoder.hpp"
#include "hw/expression.hpp"
#include "hw/surface_protocol.hpp"

namespace pedal {

struct SurfaceStats {
  uint64_t bytesIn = 0, framesIn = 0, badFrames = 0, framesOut = 0, controlEvents = 0;
};

class Surface {
 public:
  ~Surface() { close(); }
  // Opens a serial port (8N1 raw; baud 9600..921600) or any readable/writable file or device node, and asks the MCU for HELLO.
  bool open(const std::string& path, int baud, std::string* err);
  // Use an existing descriptor (tests: one end of a socketpair). Non-blocking is set; `owns` closes it on close().
  void attach(int fd, bool owns = true);
  void close();
  bool isOpen() const { return fd_ >= 0; }

  // Control thread, each loop. `nowMs` is any monotonic millisecond clock.
  void poll(Pedal& pedal, int64_t nowMs);  // read, decode, dispatch to the pedal
  void sync(Pedal& pedal, int64_t nowMs);  // LEDs/strips from the state bus, ping, link supervision

  // LED and strip brightness 0..255, sent whenever the panel connects or reboots. -1 (default): leave it to the MCU.
  void setBrightness(int level) { brightness_ = level < 0 ? -1 : (level > 255 ? 255 : level); }
  bool connected() const { return connected_; }
  const SurfaceStats& stats() const { return stats_; }
  ExpressionChannel& expression(int id) { return exp_[id]; }  // calibrate before or during use
  const std::map<int, ExpressionChannel>& expressions() const { return exp_; }

 private:
  void dispatch(const Frame& f, Pedal& pedal, int64_t nowMs);
  void send(const std::vector<uint8_t>& bytes);
  void flush();
  int fd_ = -1;
  bool owns_ = true, connected_ = false, helloAnswered_ = false;
  FrameDecoder dec_;
  std::vector<uint8_t> out_;
  SurfaceStats stats_;
  int64_t lastRx_ = 0, lastPing_ = -100000;
  bool haveRx_ = false;
  uint8_t pingSeq_ = 0;
  std::map<int, ExpressionChannel> exp_;
  std::map<int, EncoderAccel> enc_;
  struct Shown {
    std::string label, color;
    bool led = false, valid = false;
  };
  Shown shown_[11];
  int lastBrightness_ = -1, brightness_ = -1;
};

}  // namespace pedal
