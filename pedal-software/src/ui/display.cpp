#include "ui/display.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __linux__
#include <linux/fb.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#endif

namespace pedal {

namespace {
// evdev constants (same values as linux/input.h) so the parser compiles on any OS.
constexpr int kEvSyn = 0x00, kEvKey = 0x01, kEvAbs = 0x03;
constexpr int kBtnTouch = 0x14a, kAbsX = 0x00, kAbsY = 0x01, kAbsMtSlot = 0x2f, kAbsMtX = 0x35, kAbsMtY = 0x36, kAbsMtTrackingId = 0x39;
constexpr int kSynReport = 0;
}  // namespace

bool parseGeometry(const std::string& s, DisplayGeometry& g, std::string* err) {
  int w = 0, h = 0, b = 0;
  char tail = 0;
  if (std::sscanf(s.c_str(), "%dx%dx%d%c", &w, &h, &b, &tail) != 3 || w < 1 || h < 1 || w > 8192 || h > 8192 || (b != 16 && b != 32)) {
    if (err) *err = "display geometry must look like 1024x600x32 (bits per pixel 16 or 32)";
    return false;
  }
  g = DisplayGeometry();
  g.width = w;
  g.height = h;
  g.bitsPerPixel = b;
  g.format = b == 16 ? PixelFormat::RGB565 : PixelFormat::XRGB8888;
  return true;
}

void convertFrame(const Canvas& c, const DisplayGeometry& g, std::vector<uint8_t>& out) {
  const int bpp = g.bitsPerPixel / 8;
  const int stride = g.strideBytes > 0 ? g.strideBytes : g.width * bpp;
  out.assign(static_cast<size_t>(stride) * static_cast<size_t>(g.height), 0);
  const int offX = (g.width - c.width()) / 2, offY = (g.height - c.height()) / 2;
  const std::vector<uint8_t>& src = c.rgba();
  for (int y = 0; y < g.height; ++y) {
    const int sy = y - offY;
    if (sy < 0 || sy >= c.height()) continue;
    uint8_t* row = out.data() + static_cast<size_t>(y) * static_cast<size_t>(stride);
    for (int x = 0; x < g.width; ++x) {
      const int sx = x - offX;
      if (sx < 0 || sx >= c.width()) continue;
      const uint8_t* p = &src[(static_cast<size_t>(sy) * static_cast<size_t>(c.width()) + static_cast<size_t>(sx)) * 4];
      uint8_t* d = row + static_cast<size_t>(x) * static_cast<size_t>(bpp);
      switch (g.format) {
        case PixelFormat::XRGB8888:  // little-endian word 0x00RRGGBB: bytes B,G,R,X
          d[0] = p[2]; d[1] = p[1]; d[2] = p[0]; d[3] = 0;
          break;
        case PixelFormat::XBGR8888:
          d[0] = p[0]; d[1] = p[1]; d[2] = p[2]; d[3] = 0;
          break;
        case PixelFormat::RGB565: {
          const uint16_t v = static_cast<uint16_t>(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3));
          d[0] = static_cast<uint8_t>(v & 0xff);
          d[1] = static_cast<uint8_t>(v >> 8);
          break;
        }
      }
    }
  }
}

bool FramebufferDisplay::open(const std::string& path, const DisplayGeometry& fallback, std::string* err) {
  close();
  g_ = fallback;
  struct stat st;
  const bool isChar = ::stat(path.c_str(), &st) == 0 && S_ISCHR(st.st_mode);
  if (isChar) {
    fd_ = ::open(path.c_str(), O_RDWR);
  } else {
    fd_ = ::open(path.c_str(), O_WRONLY | O_CREAT, 0644);
  }
  if (fd_ < 0) {
    if (err) *err = "cannot open " + path + ": " + std::strerror(errno);
    return false;
  }
#ifdef __linux__
  if (isChar) {
    fb_var_screeninfo v;
    fb_fix_screeninfo f;
    if (ioctl(fd_, FBIOGET_VSCREENINFO, &v) == 0 && ioctl(fd_, FBIOGET_FSCREENINFO, &f) == 0) {
      g_.width = static_cast<int>(v.xres);
      g_.height = static_cast<int>(v.yres);
      g_.bitsPerPixel = static_cast<int>(v.bits_per_pixel);
      g_.strideBytes = static_cast<int>(f.line_length);
      if (g_.bitsPerPixel == 16) g_.format = PixelFormat::RGB565;
      else if (g_.bitsPerPixel == 32) g_.format = v.red.offset == 0 ? PixelFormat::XBGR8888 : PixelFormat::XRGB8888;
      else {
        if (err) *err = "unsupported framebuffer depth " + std::to_string(g_.bitsPerPixel) + " (16 and 32 are supported)";
        close();
        return false;
      }
    } else if (g_.width == 0) {
      if (err) *err = "cannot query the framebuffer and no geometry was given";
      close();
      return false;
    }
  }
#endif
  if (g_.width < 1 || g_.height < 1) {
    if (err) *err = "no display geometry (pass e.g. 1024x600x32)";
    close();
    return false;
  }
  last_.clear();
  return true;
}

void FramebufferDisplay::close() {
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
}

bool FramebufferDisplay::present(const Canvas& c, std::string* err) {
  if (fd_ < 0) return false;
  convertFrame(c, g_, buf_);
  if (buf_ == last_) return false;
  size_t off = 0;
  while (off < buf_.size()) {
    const ssize_t n = ::pwrite(fd_, buf_.data() + off, buf_.size() - off, static_cast<off_t>(off));
    if (n <= 0) {
      if (err) *err = std::string("framebuffer write failed: ") + std::strerror(errno);
      return false;
    }
    off += static_cast<size_t>(n);
  }
  last_ = buf_;
  ++written_;
  return true;
}

bool parseTouchRange(const std::string& s, TouchCalibration& cal) {
  int a, b, c, d;
  char tail = 0;
  if (std::sscanf(s.c_str(), "%d,%d,%d,%d%c", &a, &b, &c, &d, &tail) != 4 || b <= a || d <= c) return false;
  cal.minX = a; cal.maxX = b; cal.minY = c; cal.maxY = d;
  return true;
}

float TouchParser::scale(int raw, int lo, int hi, int extent, bool flip) const {
  float t = hi > lo ? static_cast<float>(raw - lo) / static_cast<float>(hi - lo) : 0.0f;
  t = std::min(1.0f, std::max(0.0f, t));
  if (flip) t = 1.0f - t;
  return t * static_cast<float>(extent - 1);
}

void TouchParser::toScreen(float& x, float& y) const {
  int rx = pX_, ry = pY_, lx = cal_.minX, hx = cal_.maxX, ly = cal_.minY, hy = cal_.maxY;
  if (cal_.swapXY) { std::swap(rx, ry); std::swap(lx, ly); std::swap(hx, hy); }
  x = scale(rx, lx, hx, w_, cal_.flipX);
  y = scale(ry, ly, hy, h_, cal_.flipY);
}

void TouchParser::feedPointer(int type, int code, int value, std::vector<PointerEvent>& out) {
  auto lift = [&]() {
    if (pDown_ && !pReported_ && pHaveX_ && pHaveY_) {  // down and up inside one frame: still report the touch
      PointerEvent d;
      d.kind = PointerEvent::Down;
      toScreen(d.x, d.y);
      out.push_back(d);
      pReported_ = true;
    }
    if (pDown_ && pReported_) {
      PointerEvent e;
      e.kind = PointerEvent::Up;
      toScreen(e.x, e.y);
      out.push_back(e);
    }
    pDown_ = pReported_ = pDirty_ = false;
  };
  if (type == kEvAbs) {
    if (code == kAbsMtSlot) { pSlot_ = value; return; }
    if (pSlot_ != 0) return;
    if (code == kAbsX || code == kAbsMtX) { pX_ = value; pHaveX_ = true; pDirty_ = true; }
    else if (code == kAbsY || code == kAbsMtY) { pY_ = value; pHaveY_ = true; pDirty_ = true; }
    else if (code == kAbsMtTrackingId) {
      if (value >= 0) { if (!pDown_) { pDown_ = true; pReported_ = false; } }
      else lift();
    }
  } else if (type == kEvKey && code == kBtnTouch) {
    if (value) { if (!pDown_) { pDown_ = true; pReported_ = false; } }
    else lift();
  } else if (type == kEvSyn && code == kSynReport) {
    if (!pDown_ || !pHaveX_ || !pHaveY_) return;
    PointerEvent e;
    toScreen(e.x, e.y);
    if (!pReported_) {
      e.kind = PointerEvent::Down;
      pReported_ = true;
      pDirty_ = false;
      out.push_back(e);
    } else if (pDirty_) {
      e.kind = PointerEvent::Move;
      pDirty_ = false;
      out.push_back(e);
    }
  }
}

bool TouchParser::feed(int type, int code, int value, TouchTap& tap) {
  if (type == kEvAbs) {
    if (code == kAbsMtSlot) {
      slot_ = value;
    } else if (slot_ == 0) {  // only the first finger matters for taps
      if (code == kAbsX || code == kAbsMtX) { rawX_ = value; haveX_ = true; }
      else if (code == kAbsY || code == kAbsMtY) { rawY_ = value; haveY_ = true; }
      else if (code == kAbsMtTrackingId) {
        if (value >= 0) down_ = true;
        else if (down_) {  // finger lifted
          down_ = false;
          if (haveX_ && haveY_) {
            int rx = rawX_, ry = rawY_, lx = cal_.minX, hx = cal_.maxX, ly = cal_.minY, hy = cal_.maxY;
            if (cal_.swapXY) { std::swap(rx, ry); std::swap(lx, ly); std::swap(hx, hy); }
            tap.x = scale(rx, lx, hx, w_, cal_.flipX);
            tap.y = scale(ry, ly, hy, h_, cal_.flipY);
            return true;
          }
        }
      }
    }
    return false;
  }
  if (type == kEvKey && code == kBtnTouch) {
    if (value) {
      down_ = true;
    } else if (down_) {
      down_ = false;
      if (haveX_ && haveY_) {
        int rx = rawX_, ry = rawY_, lx = cal_.minX, hx = cal_.maxX, ly = cal_.minY, hy = cal_.maxY;
        if (cal_.swapXY) { std::swap(rx, ry); std::swap(lx, ly); std::swap(hx, hy); }
        tap.x = scale(rx, lx, hx, w_, cal_.flipX);
        tap.y = scale(ry, ly, hy, h_, cal_.flipY);
        return true;
      }
    }
    return false;
  }
  (void)kEvSyn; (void)kSynReport;
  return false;
}

bool TouchDevice::open(const std::string& path, int screenW, int screenH, TouchCalibration cal, bool useDeviceRange, std::string* err) {
  close();
#ifdef __linux__
  fd_ = ::open(path.c_str(), O_RDONLY | O_NONBLOCK);
  if (fd_ < 0) {
    if (err) *err = "cannot open " + path + ": " + std::strerror(errno);
    return false;
  }
  if (useDeviceRange) {
    input_absinfo ax, ay;
    const bool mt = ioctl(fd_, EVIOCGABS(ABS_MT_POSITION_X), &ax) == 0 && ioctl(fd_, EVIOCGABS(ABS_MT_POSITION_Y), &ay) == 0;
    if (mt || (ioctl(fd_, EVIOCGABS(ABS_X), &ax) == 0 && ioctl(fd_, EVIOCGABS(ABS_Y), &ay) == 0)) {
      cal.minX = ax.minimum; cal.maxX = ax.maximum; cal.minY = ay.minimum; cal.maxY = ay.maximum;
    }
  }
  parser_.clear();
  parser_.emplace_back(screenW, screenH, cal);
  pending_.clear();
  return true;
#else
  (void)path; (void)screenW; (void)screenH; (void)cal; (void)useDeviceRange;
  if (err) *err = "touch input devices are only supported on Linux";
  return false;
#endif
}

void TouchDevice::close() {
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
}

void TouchDevice::poll(std::vector<TouchTap>& taps, std::vector<PointerEvent>* pointer) {
#ifdef __linux__
  if (fd_ < 0 || parser_.empty()) return;
  uint8_t buf[4096];
  for (;;) {
    const ssize_t n = ::read(fd_, buf, sizeof buf);
    if (n <= 0) break;
    pending_.insert(pending_.end(), buf, buf + n);
  }
  const size_t sz = sizeof(input_event);
  size_t off = 0;
  while (pending_.size() - off >= sz) {
    input_event e;
    std::memcpy(&e, pending_.data() + off, sz);
    off += sz;
    TouchTap t;
    if (parser_[0].feed(e.type, e.code, e.value, t)) taps.push_back(t);
    if (pointer) parser_[0].feedPointer(e.type, e.code, e.value, *pointer);
  }
  pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(off));
#else
  (void)taps; (void)pointer;
#endif
}

}  // namespace pedal
