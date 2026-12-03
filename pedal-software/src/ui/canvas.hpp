#pragma once
// A small software canvas: RGBA pixels, anti-aliased shapes, text from the embedded font, PNG output.
// No dependencies, so the same renderer runs on the pedal, in tests, and on a Mac.

#include <cstdint>
#include <string>
#include <vector>

namespace pedal {

struct Color {
  uint8_t r = 0, g = 0, b = 0, a = 255;
  Color() = default;
  Color(int r_, int g_, int b_, int a_ = 255) : r(static_cast<uint8_t>(r_)), g(static_cast<uint8_t>(g_)), b(static_cast<uint8_t>(b_)), a(static_cast<uint8_t>(a_)) {}
  Color withAlpha(int alpha) const { return Color(r, g, b, alpha); }
  Color mix(const Color& o, float t) const;  // t = 0 -> this, 1 -> o
  // "#rrggbb", "#rrggbbaa" or a name (red, amber, green, blue, teal, purple, pink, orange, white, ...). Unknown -> fallback.
  static Color parse(const std::string& s, const Color& fallback);
};

enum class Align { Left, Center, Right };

class Canvas {
 public:
  Canvas(int w, int h, const Color& bg = Color(0, 0, 0));
  int width() const { return w_; }
  int height() const { return h_; }
  const std::vector<uint8_t>& rgba() const { return px_; }
  Color at(int x, int y) const;

  void clear(const Color& c);
  void fillRect(float x, float y, float w, float h, const Color& c);
  void fillRoundRect(float x, float y, float w, float h, float r, const Color& c);
  void strokeRoundRect(float x, float y, float w, float h, float r, float thickness, const Color& c);
  void fillCircle(float cx, float cy, float r, const Color& c);
  // Arc ring between two angles (radians, 0 = 3 o'clock, increasing clockwise on screen).
  void arc(float cx, float cy, float r, float thickness, float a0, float a1, const Color& c);
  void line(float x0, float y0, float x1, float y1, float thickness, const Color& c);
  void fillTriangle(float x0, float y0, float x1, float y1, float x2, float y2, const Color& c);

  // Text. `size` is the face index 0..3 (12, 16, 24, 40 px). (x, y) is the top-left of the line box; with
  // `maxWidth` > 0 the text is clipped with an ellipsis. Returns the drawn width.
  float text(float x, float y, const std::string& s, int size, const Color& c, Align align = Align::Left, float maxWidth = 0.0f);
  static float measure(const std::string& s, int size);
  static int lineHeight(int size);
  static int ascent(int size);

  bool writePng(const std::string& path, std::string* err = nullptr) const;
  std::vector<uint8_t> toPng() const;

 private:
  void blend(int x, int y, const Color& c, float cover);
  int w_, h_;
  std::vector<uint8_t> px_;
};

}  // namespace pedal
