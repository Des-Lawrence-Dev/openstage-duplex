#include "hw/surface.hpp"

#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include "ui/canvas.hpp"

namespace pedal {

static speed_t baudConst(int baud) {
  switch (baud) {
    case 9600: return B9600;
    case 19200: return B19200;
    case 38400: return B38400;
    case 57600: return B57600;
    case 115200: return B115200;
    case 230400: return B230400;
#ifdef B460800
    case 460800: return B460800;
#endif
#ifdef B921600
    case 921600: return B921600;
#endif
    default: return 0;
  }
}

bool Surface::open(const std::string& path, int baud, std::string* err) {
  close();
  const int fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
  if (fd < 0) {
    if (err) *err = "cannot open " + path + ": " + std::strerror(errno);
    return false;
  }
  if (isatty(fd)) {
    const speed_t sp = baudConst(baud);
    if (sp == 0) {
      if (err) *err = "unsupported baud rate " + std::to_string(baud) + " (9600 to 921600 in standard steps)";
      ::close(fd);
      return false;
    }
    termios t;
    if (tcgetattr(fd, &t) != 0) {
      if (err) *err = "cannot configure " + path + ": " + std::strerror(errno);
      ::close(fd);
      return false;
    }
    cfmakeraw(&t);
    cfsetispeed(&t, sp);
    cfsetospeed(&t, sp);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    t.c_cflag |= CLOCAL | CREAD;
    tcsetattr(fd, TCSANOW, &t);
    tcflush(fd, TCIOFLUSH);
  }
  attach(fd, true);
  return true;
}

void Surface::attach(int fd, bool owns) {
  close();
  fd_ = fd;
  owns_ = owns;
  const int fl = fcntl(fd_, F_GETFL, 0);
  if (fl >= 0) fcntl(fd_, F_SETFL, fl | O_NONBLOCK);
  dec_ = FrameDecoder();
  out_.clear();
  connected_ = haveRx_ = helloAnswered_ = false;
  lastPing_ = -100000;
  for (auto& s : shown_) s = Shown();
  lastBrightness_ = -1;
  send(makeHello());
}

void Surface::close() {
  if (fd_ >= 0 && owns_) ::close(fd_);
  fd_ = -1;
}

void Surface::send(const std::vector<uint8_t>& bytes) {
  if (fd_ < 0) return;
  if (out_.size() + bytes.size() > 65536) return;  // MCU is not listening: drop rather than grow without bound
  out_.insert(out_.end(), bytes.begin(), bytes.end());
  ++stats_.framesOut;
  flush();
}

void Surface::flush() {
  while (fd_ >= 0 && !out_.empty()) {
    const ssize_t n = ::write(fd_, out_.data(), out_.size());
    if (n <= 0) break;  // EAGAIN: try again next loop
    out_.erase(out_.begin(), out_.begin() + n);
  }
}

void Surface::poll(Pedal& pedal, int64_t nowMs) {
  if (fd_ < 0) return;
  flush();
  uint8_t buf[1024];
  std::vector<Frame> frames;
  for (;;) {
    const ssize_t n = ::read(fd_, buf, sizeof buf);
    if (n <= 0) break;
    stats_.bytesIn += static_cast<uint64_t>(n);
    dec_.feed(buf, static_cast<size_t>(n), frames);
  }
  stats_.badFrames = dec_.badFrames();
  for (const Frame& f : frames) {
    ++stats_.framesIn;
    lastRx_ = nowMs;
    haveRx_ = true;
    dispatch(f, pedal, nowMs);
  }
}

static int u16(const std::vector<uint8_t>& b, size_t i) { return b[i] | (b[i + 1] << 8); }

void Surface::dispatch(const Frame& f, Pedal& pedal, int64_t nowMs) {
  ControlEvent ev;
  switch (f.type) {
    case msg::kHello:
      if (f.body.size() < 7) return;
      pedal.state().set("surface.fw", Json(u16(f.body, 1)));
      pedal.state().set("surface.switches", Json(static_cast<int>(f.body[3])));
      pedal.state().set("surface.encoders", Json(static_cast<int>(f.body[4])));
      pedal.state().set("surface.expression", Json(static_cast<int>(f.body[5])));
      pedal.state().set("surface.strips", Json(static_cast<int>(f.body[6])));
      for (auto& s : shown_) s = Shown();  // the MCU (re)booted: it has forgotten every LED and label
      lastBrightness_ = -1;
      helloAnswered_ = true;
      break;
    case msg::kSwitch:
      if (f.body.size() < 2 || f.body[0] == 0) return;
      ev.source = (f.body[0] <= 10 ? "fs" : "sw") + std::to_string(f.body[0]);
      ev.kind = f.body[1] ? ControlEvent::Press : ControlEvent::Release;
      pedal.control(ev);
      ++stats_.controlEvents;
      break;
    case msg::kEncoder: {
      if (f.body.size() < 2 || f.body[0] == 0) return;
      const int delta = static_cast<int8_t>(f.body[1]);
      const float eff = enc_[f.body[0]].apply(delta, nowMs);
      if (eff == 0.0f) return;
      ev.source = "knob" + std::to_string(f.body[0]);
      ev.kind = ControlEvent::Delta;
      ev.value = eff;
      pedal.control(ev);
      ++stats_.controlEvents;
      break;
    }
    case msg::kAnalog: {
      if (f.body.size() < 3 || f.body[0] == 0) return;
      float v;
      if (!exp_[f.body[0]].update(u16(f.body, 1), v)) return;
      ev.source = "exp" + std::to_string(f.body[0]);
      ev.kind = ControlEvent::Value;
      ev.value = v;
      pedal.control(ev);
      ++stats_.controlEvents;
      break;
    }
    default: break;  // PONG and anything unknown only count as proof of life
  }
}

void Surface::sync(Pedal& pedal, int64_t nowMs) {
  if (fd_ < 0) return;
  flush();
  const bool alive = haveRx_ && nowMs - lastRx_ <= 3000;
  if (alive != connected_) {
    connected_ = alive;
    if (alive) {
      for (auto& s : shown_) s = Shown();  // (re)connected: resend everything
      lastBrightness_ = -1;
    }
  }
  pedal.state().set("surface.connected", Json(connected_));
  pedal.state().set("surface.errors", Json(static_cast<double>(stats_.badFrames)));
  if (nowMs - lastPing_ >= 1000) {
    lastPing_ = nowMs;
    send(makePing(pingSeq_++));
    if (!haveRx_) send(makeHello());  // keep asking until something answers
  }
  if (!connected_) return;
  if (brightness_ >= 0 && lastBrightness_ != brightness_) {
    send(makeBrightness(brightness_));
    lastBrightness_ = brightness_;
  }
  StateBus& bus = pedal.state();
  for (int n = 1; n <= 10; ++n) {
    const std::string p = "fs." + std::to_string(n) + ".";
    Shown now;
    now.label = bus.get(p + "label").asString();
    now.color = bus.get(p + "color").asString();
    now.led = bus.get(p + "led").asBool();
    now.valid = true;
    Shown& was = shown_[n];
    if (was.valid && was.label == now.label && was.color == now.color && was.led == now.led) continue;
    const Color c = Color::parse(now.color, Color(255, 255, 255));
    if (!was.valid || was.label != now.label || was.color != now.color) send(makeStrip(n, c.r, c.g, c.b, now.label));
    if (!was.valid || was.led != now.led || was.color != now.color) send(now.led ? makeLed(n, c.r, c.g, c.b) : makeLed(n, 0, 0, 0));
    was = now;
  }
  (void)helloAnswered_;
}

}  // namespace pedal
