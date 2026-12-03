#pragma once
// Putting the screen on real hardware: a framebuffer sink and a touch-input reader.
//
//  * FramebufferDisplay writes a Canvas to a Linux framebuffer (/dev/fb0: the usual path for a small embedded
//    display with no window system) or, for tests and bring-up, to a plain file with an explicit geometry.
//    Converts RGBA to 32-bit XRGB/XBGR or 16-bit RGB565, centres the frame if the sizes differ, and skips
//    writes when nothing changed.
//  * TouchParser turns Linux evdev events (single-touch ABS_X/ABS_Y or multitouch slot 0) into taps, with
//    range scaling, axis swap and flips for calibration. It has no OS dependency, so it is unit-tested everywhere.
//  * TouchDevice reads a /dev/input/eventN (Linux only) and feeds the parser.
//
// Nothing here has run on real display or touch hardware yet: it is tested against files and pipes.

#include <cstdint>
#include <string>
#include <vector>

#include "ui/canvas.hpp"
#include "ui/gesture.hpp"

namespace pedal {

enum class PixelFormat { XRGB8888, XBGR8888, RGB565 };

struct DisplayGeometry {
  int width = 0, height = 0;
  int bitsPerPixel = 32;
  int strideBytes = 0;  // 0 = width * bytes per pixel
  PixelFormat format = PixelFormat::XRGB8888;
};

// "1024x600x32" or "800x480x16" (bits per pixel 16 -> RGB565, 32 -> XRGB8888). False on anything else.
bool parseGeometry(const std::string& s, DisplayGeometry& g, std::string* err = nullptr);

// Converts the canvas into `out` (size strideBytes * height), centred, black bars where the canvas is smaller,
// cropped where larger.
void convertFrame(const Canvas& c, const DisplayGeometry& g, std::vector<uint8_t>& out);

class FramebufferDisplay {
 public:
  ~FramebufferDisplay() { close(); }
  // On Linux, a character device is queried with FBIOGET_*SCREENINFO; anything else is a plain file written
  // with `fallback` geometry (which is also used when the query fails).
  bool open(const std::string& path, const DisplayGeometry& fallback, std::string* err);
  void close();
  bool isOpen() const { return fd_ >= 0; }
  const DisplayGeometry& geometry() const { return g_; }
  // Returns true if the frame was written; false if unchanged (skipped) or on error (see err).
  bool present(const Canvas& c, std::string* err = nullptr);
  uint64_t framesWritten() const { return written_; }

 private:
  int fd_ = -1;
  DisplayGeometry g_;
  std::vector<uint8_t> buf_, last_;
  uint64_t written_ = 0;
};

struct TouchCalibration {
  int minX = 0, maxX = 4095, minY = 0, maxY = 4095;  // raw ranges (EVIOCGABS fills these on Linux)
  bool swapXY = false, flipX = false, flipY = false;
};

struct TouchTap {
  float x = 0, y = 0;  // pixels on the screen
};

class TouchParser {
 public:
  TouchParser(int screenW, int screenH, const TouchCalibration& cal) : w_(screenW), h_(screenH), cal_(cal) {}
  // Feed one evdev event (type, code, value). Returns true when a finger lifted and `tap` holds where.
  bool feed(int type, int code, int value, TouchTap& tap);
  bool touching() const { return down_; }
  // Same events as pointer down / move / up (for gestures). A Down is reported at the first SYN_REPORT after the
  // finger lands, so its position is known; Moves only when the position changed. Independent of feed().
  void feedPointer(int type, int code, int value, std::vector<PointerEvent>& out);

 private:
  void toScreen(float& x, float& y) const;
  float scale(int raw, int lo, int hi, int extent, bool flip) const;
  int w_, h_;
  TouchCalibration cal_;
  int rawX_ = 0, rawY_ = 0, slot_ = 0;
  bool down_ = false, haveX_ = false, haveY_ = false;
  // pointer-stream state
  int pSlot_ = 0, pX_ = 0, pY_ = 0;
  bool pDown_ = false, pReported_ = false, pDirty_ = false, pHaveX_ = false, pHaveY_ = false;
};

// "minx,maxx,miny,maxy" -> calibration ranges.
bool parseTouchRange(const std::string& s, TouchCalibration& cal);

class TouchDevice {
 public:
  ~TouchDevice() { close(); }
  // Linux only (returns false with an error elsewhere). Opens non-blocking; if `cal` has no explicit range
  // (useDeviceRange) the device's own absolute ranges are used.
  bool open(const std::string& path, int screenW, int screenH, TouchCalibration cal, bool useDeviceRange, std::string* err);
  void close();
  bool isOpen() const { return fd_ >= 0; }
  // Reads whatever is waiting and appends taps. Never blocks.
  // `pointer`, if given, also receives down/move/up events for gesture recognition.
  void poll(std::vector<TouchTap>& taps, std::vector<PointerEvent>* pointer = nullptr);

 private:
  int fd_ = -1;
  std::vector<uint8_t> pending_;
  std::vector<TouchParser> parser_;  // 0 or 1 element (parser has no default constructor)
};

}  // namespace pedal
