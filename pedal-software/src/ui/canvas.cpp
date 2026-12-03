#include "ui/canvas.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "ui/font.hpp"

namespace pedal {

Color Color::mix(const Color& o, float t) const {
  t = std::max(0.0f, std::min(1.0f, t));
  auto m = [&](int a, int b) { return static_cast<int>(std::lround(a + (b - a) * t)); };
  return Color(m(r, o.r), m(g, o.g), m(b, o.b), m(a, o.a));
}

Color Color::parse(const std::string& s, const Color& fb) {
  if (!s.empty() && s[0] == '#' && (s.size() == 7 || s.size() == 9)) {
    unsigned v[4] = {0, 0, 0, 255};
    for (size_t i = 0; i < (s.size() - 1) / 2; ++i) {
      char h[3] = {s[1 + 2 * i], s[2 + 2 * i], 0};
      char* end = nullptr;
      v[i] = static_cast<unsigned>(std::strtoul(h, &end, 16));
      if (end != h + 2) return fb;
    }
    return Color(static_cast<int>(v[0]), static_cast<int>(v[1]), static_cast<int>(v[2]), static_cast<int>(v[3]));
  }
  struct N { const char* n; Color c; };
  static const N names[] = {
      {"red", Color(239, 83, 80)},    {"orange", Color(255, 152, 67)}, {"amber", Color(255, 193, 7)},   {"yellow", Color(250, 224, 80)},
      {"green", Color(76, 217, 100)}, {"teal", Color(38, 198, 190)},   {"cyan", Color(64, 200, 240)},   {"blue", Color(66, 133, 244)},
      {"purple", Color(171, 110, 240)}, {"pink", Color(240, 98, 170)}, {"white", Color(240, 242, 245)}, {"grey", Color(140, 146, 155)},
      {"gray", Color(140, 146, 155)}, {"off", Color(70, 76, 86)},
  };
  for (const auto& n : names)
    if (s == n.n) return n.c;
  return fb;
}

Canvas::Canvas(int w, int h, const Color& bg) : w_(std::max(1, w)), h_(std::max(1, h)), px_(static_cast<size_t>(w_) * static_cast<size_t>(h_) * 4) { clear(bg); }

void Canvas::clear(const Color& c) {
  for (size_t i = 0; i < px_.size(); i += 4) {
    px_[i] = c.r;
    px_[i + 1] = c.g;
    px_[i + 2] = c.b;
    px_[i + 3] = 255;
  }
}

Color Canvas::at(int x, int y) const {
  if (x < 0 || y < 0 || x >= w_ || y >= h_) return Color(0, 0, 0);
  const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x)) * 4;
  return Color(px_[i], px_[i + 1], px_[i + 2], px_[i + 3]);
}

void Canvas::blend(int x, int y, const Color& c, float cover) {
  if (x < 0 || y < 0 || x >= w_ || y >= h_) return;
  const float a = cover * (static_cast<float>(c.a) / 255.0f);
  if (a <= 0.0f) return;
  const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x)) * 4;
  px_[i] = static_cast<uint8_t>(std::lround(px_[i] + (c.r - px_[i]) * a));
  px_[i + 1] = static_cast<uint8_t>(std::lround(px_[i + 1] + (c.g - px_[i + 1]) * a));
  px_[i + 2] = static_cast<uint8_t>(std::lround(px_[i + 2] + (c.b - px_[i + 2]) * a));
}

namespace {
float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
// signed distance to a rounded box centred at the origin with half-size (hx, hy) and corner radius r
float sdRoundBox(float px, float py, float hx, float hy, float r) {
  const float qx = std::fabs(px) - (hx - r), qy = std::fabs(py) - (hy - r);
  const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
  return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}
}  // namespace

void Canvas::fillRect(float x, float y, float w, float h, const Color& c) { fillRoundRect(x, y, w, h, 0.0f, c); }

void Canvas::fillRoundRect(float x, float y, float w, float h, float r, const Color& c) {
  if (w <= 0 || h <= 0) return;
  r = std::min(r, std::min(w, h) * 0.5f);
  const int x0 = std::max(0, static_cast<int>(std::floor(x)) - 1), x1 = std::min(w_ - 1, static_cast<int>(std::ceil(x + w)) + 1);
  const int y0 = std::max(0, static_cast<int>(std::floor(y)) - 1), y1 = std::min(h_ - 1, static_cast<int>(std::ceil(y + h)) + 1);
  const float cx = x + w * 0.5f, cy = y + h * 0.5f;
  for (int j = y0; j <= y1; ++j)
    for (int i = x0; i <= x1; ++i) {
      const float d = sdRoundBox(static_cast<float>(i) + 0.5f - cx, static_cast<float>(j) + 0.5f - cy, w * 0.5f, h * 0.5f, r);
      blend(i, j, c, clamp01(0.5f - d));
    }
}

void Canvas::strokeRoundRect(float x, float y, float w, float h, float r, float t, const Color& c) {
  if (w <= 0 || h <= 0) return;
  r = std::min(r, std::min(w, h) * 0.5f);
  const int x0 = std::max(0, static_cast<int>(std::floor(x)) - 1), x1 = std::min(w_ - 1, static_cast<int>(std::ceil(x + w)) + 1);
  const int y0 = std::max(0, static_cast<int>(std::floor(y)) - 1), y1 = std::min(h_ - 1, static_cast<int>(std::ceil(y + h)) + 1);
  const float cx = x + w * 0.5f, cy = y + h * 0.5f;
  for (int j = y0; j <= y1; ++j)
    for (int i = x0; i <= x1; ++i) {
      const float d = sdRoundBox(static_cast<float>(i) + 0.5f - cx, static_cast<float>(j) + 0.5f - cy, w * 0.5f, h * 0.5f, r);
      blend(i, j, c, clamp01(0.5f - (std::fabs(d + t * 0.5f) - t * 0.5f)));
    }
}

void Canvas::fillCircle(float cx, float cy, float r, const Color& c) { fillRoundRect(cx - r, cy - r, 2 * r, 2 * r, r, c); }

void Canvas::arc(float cx, float cy, float r, float t, float a0, float a1, const Color& c) {
  if (a1 < a0) std::swap(a0, a1);
  const float outer = r + t * 0.5f;
  const int x0 = std::max(0, static_cast<int>(cx - outer) - 1), x1 = std::min(w_ - 1, static_cast<int>(cx + outer) + 1);
  const int y0 = std::max(0, static_cast<int>(cy - outer) - 1), y1 = std::min(h_ - 1, static_cast<int>(cy + outer) + 1);
  const float cap = t * 0.5f;
  const float ex0 = cx + r * std::cos(a0), ey0 = cy + r * std::sin(a0), ex1 = cx + r * std::cos(a1), ey1 = cy + r * std::sin(a1);
  for (int j = y0; j <= y1; ++j)
    for (int i = x0; i <= x1; ++i) {
      const float px = static_cast<float>(i) + 0.5f - cx, py = static_cast<float>(j) + 0.5f - cy;
      const float dist = std::sqrt(px * px + py * py);
      float ang = std::atan2(py, px);
      while (ang < a0) ang += 6.2831853f;
      float cover = 0.0f;
      if (ang <= a1) cover = clamp01(0.5f - (std::fabs(dist - r) - t * 0.5f));
      // round end caps
      const float d0 = std::sqrt((px + cx - ex0) * (px + cx - ex0) + (py + cy - ey0) * (py + cy - ey0));
      const float d1 = std::sqrt((px + cx - ex1) * (px + cx - ex1) + (py + cy - ey1) * (py + cy - ey1));
      cover = std::max(cover, std::max(clamp01(0.5f - (d0 - cap)), clamp01(0.5f - (d1 - cap))));
      blend(i, j, c, cover);
    }
}

void Canvas::line(float x0, float y0, float x1, float y1, float t, const Color& c) {
  const float minx = std::min(x0, x1) - t - 1, maxx = std::max(x0, x1) + t + 1, miny = std::min(y0, y1) - t - 1, maxy = std::max(y0, y1) + t + 1;
  const float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
  for (int j = std::max(0, static_cast<int>(miny)); j <= std::min(h_ - 1, static_cast<int>(maxy)); ++j)
    for (int i = std::max(0, static_cast<int>(minx)); i <= std::min(w_ - 1, static_cast<int>(maxx)); ++i) {
      const float px = static_cast<float>(i) + 0.5f - x0, py = static_cast<float>(j) + 0.5f - y0;
      const float u = len2 > 0 ? clamp01((px * dx + py * dy) / len2) : 0.0f;
      const float ex = px - u * dx, ey = py - u * dy;
      blend(i, j, c, clamp01(0.5f - (std::sqrt(ex * ex + ey * ey) - t * 0.5f)));
    }
}

void Canvas::fillTriangle(float x0, float y0, float x1, float y1, float x2, float y2, const Color& c) {
  const float minx = std::min({x0, x1, x2}) - 1, maxx = std::max({x0, x1, x2}) + 1, miny = std::min({y0, y1, y2}) - 1, maxy = std::max({y0, y1, y2}) + 1;
  auto edge = [](float ax, float ay, float bx, float by, float px, float py) {
    const float ex = bx - ax, ey = by - ay, l = std::sqrt(ex * ex + ey * ey);
    return l > 0 ? (ex * (py - ay) - ey * (px - ax)) / l : 0.0f;
  };
  const float area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
  const float s = area >= 0 ? 1.0f : -1.0f;
  for (int j = std::max(0, static_cast<int>(miny)); j <= std::min(h_ - 1, static_cast<int>(maxy)); ++j)
    for (int i = std::max(0, static_cast<int>(minx)); i <= std::min(w_ - 1, static_cast<int>(maxx)); ++i) {
      const float px = static_cast<float>(i) + 0.5f, py = static_cast<float>(j) + 0.5f;
      const float d = std::min({s * edge(x0, y0, x1, y1, px, py), s * edge(x1, y1, x2, y2, px, py), s * edge(x2, y2, x0, y0, px, py)});
      blend(i, j, c, clamp01(d + 0.5f));
    }
}

// ------------------------------------------------------------------ text

static const FontFace& face(int size) { return kFaces[std::max(0, std::min(kFaceCount - 1, size))]; }
int Canvas::lineHeight(int size) { return face(size).ascent + face(size).descent; }
int Canvas::ascent(int size) { return face(size).ascent; }

float Canvas::measure(const std::string& s, int size) {
  const FontFace& f = face(size);
  float w = 0;
  for (unsigned char ch : s) w += (ch >= 32 && ch <= 126) ? f.glyphs[ch - 32].adv16 / 16.0f : f.glyphs[0].adv16 / 16.0f;
  return w;
}

float Canvas::text(float x, float y, const std::string& str, int size, const Color& c, Align align, float maxWidth) {
  const FontFace& f = face(size);
  std::string s = str;
  if (maxWidth > 0 && measure(s, size) > maxWidth) {
    const float dots = measure("...", size);
    while (!s.empty() && measure(s, size) + dots > maxWidth) s.pop_back();
    s += "...";
  }
  const float total = measure(s, size);
  float pen = align == Align::Left ? x : (align == Align::Center ? x - total * 0.5f : x - total);
  const int base = static_cast<int>(std::lround(y)) + f.ascent;
  for (unsigned char ch : s) {
    const int gi = (ch >= 32 && ch <= 126) ? ch - 32 : 0;
    const FontGlyph& g = f.glyphs[gi];
    if (g.w > 0) {
      const int gx = static_cast<int>(std::lround(pen)) + g.bx, gy = base + g.by;
      const unsigned char* bits = f.bits + g.off;
      for (int j = 0; j < g.h; ++j)
        for (int i = 0; i < g.w; ++i) {
          const int k = j * g.w + i;
          const unsigned char b = bits[k >> 1];
          const int v = (k & 1) ? (b & 15) : (b >> 4);
          if (v) blend(gx + i, gy + j, c, static_cast<float>(v) / 15.0f);
        }
    }
    pen += g.adv16 / 16.0f;
  }
  return total;
}

// ------------------------------------------------------------------ PNG (own deflate, no zlib needed)

namespace {
uint32_t crcTable[256];
bool crcInit = false;
uint32_t crc32(const uint8_t* d, size_t n, uint32_t crc = 0) {
  if (!crcInit) {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      crcTable[i] = c;
    }
    crcInit = true;
  }
  crc = ~crc;
  for (size_t i = 0; i < n; ++i) crc = crcTable[(crc ^ d[i]) & 255] ^ (crc >> 8);
  return ~crc;
}
void be32(std::vector<uint8_t>& o, uint32_t v) {
  o.push_back(static_cast<uint8_t>(v >> 24));
  o.push_back(static_cast<uint8_t>(v >> 16));
  o.push_back(static_cast<uint8_t>(v >> 8));
  o.push_back(static_cast<uint8_t>(v));
}
void chunk(std::vector<uint8_t>& o, const char* type, const std::vector<uint8_t>& data) {
  be32(o, static_cast<uint32_t>(data.size()));
  std::vector<uint8_t> td(type, type + 4);
  td.insert(td.end(), data.begin(), data.end());
  o.insert(o.end(), td.begin(), td.end());
  be32(o, crc32(td.data(), td.size()));
}
}  // namespace

namespace {
// Minimal DEFLATE: fixed Huffman codes with run-length matches (distance 1). Flat UI areas turn into long
// runs of zero bytes after PNG row filtering, so this shrinks a frame about 20-50x with no zlib dependency.
class BitWriter {
 public:
  void bits(uint32_t v, int n) {  // LSB first
    for (int i = 0; i < n; ++i) {
      cur_ |= ((v >> i) & 1u) << nb_;
      if (++nb_ == 8) flush();
    }
  }
  void code(uint32_t c, int n) {  // Huffman codes go MSB first
    for (int i = n - 1; i >= 0; --i) {
      cur_ |= ((c >> i) & 1u) << nb_;
      if (++nb_ == 8) flush();
    }
  }
  void literal(int v) {
    if (v < 144) code(0x30 + static_cast<uint32_t>(v), 8);
    else code(0x190 + static_cast<uint32_t>(v - 144), 9);
  }
  void symbol(int sym) {  // 256..287
    if (sym < 280) code(static_cast<uint32_t>(sym - 256), 7);
    else code(0xC0 + static_cast<uint32_t>(sym - 280), 8);
  }
  void match(int len, int dist1) {  // distance fixed at 1
    static const int base[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int extra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    int k = 28;
    while (base[k] > len) --k;
    symbol(257 + k);
    bits(static_cast<uint32_t>(len - base[k]), extra[k]);
    code(0, 5);  // distance code 0 = distance 1
    (void)dist1;
  }
  std::vector<uint8_t> finish() {
    if (nb_) flush();
    return out_;
  }

 private:
  void flush() {
    out_.push_back(static_cast<uint8_t>(cur_));
    cur_ = 0;
    nb_ = 0;
  }
  std::vector<uint8_t> out_;
  uint32_t cur_ = 0;
  int nb_ = 0;
};

std::vector<uint8_t> deflateRuns(const std::vector<uint8_t>& raw) {
  BitWriter w;
  w.bits(1, 1);  // final block
  w.bits(1, 2);  // fixed Huffman
  size_t i = 0;
  while (i < raw.size()) {
    size_t run = 1;
    if (i > 0) {
      while (i + run < raw.size() && run < 258 && raw[i + run] == raw[i - 1]) ++run;
    }
    if (i > 0 && raw[i] == raw[i - 1] && run >= 3) {
      w.match(static_cast<int>(run), 1);
      i += run;
    } else {
      w.literal(raw[i]);
      ++i;
    }
  }
  w.symbol(256);  // end of block
  return w.finish();
}
}  // namespace

std::vector<uint8_t> Canvas::toPng() const {
  // Row filtering: Sub (left neighbour) on the first row, Up (row above) after that. Flat regions become zeros.
  const size_t stride = static_cast<size_t>(w_) * 3;
  std::vector<uint8_t> rgb(stride * static_cast<size_t>(h_));
  for (int y = 0; y < h_; ++y)
    for (int x = 0; x < w_; ++x) {
      const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x)) * 4;
      const size_t o = static_cast<size_t>(y) * stride + static_cast<size_t>(x) * 3;
      rgb[o] = px_[i];
      rgb[o + 1] = px_[i + 1];
      rgb[o + 2] = px_[i + 2];
    }
  std::vector<uint8_t> raw;
  raw.reserve((stride + 1) * static_cast<size_t>(h_));
  for (int y = 0; y < h_; ++y) {
    const size_t o = static_cast<size_t>(y) * stride;
    raw.push_back(y == 0 ? 1 : 2);
    for (size_t k = 0; k < stride; ++k) {
      const uint8_t prev = y == 0 ? (k >= 3 ? rgb[o + k - 3] : 0) : rgb[o - stride + k];
      raw.push_back(static_cast<uint8_t>(rgb[o + k] - prev));
    }
  }
  std::vector<uint8_t> z = {0x78, 0x01};
  const std::vector<uint8_t> d = deflateRuns(raw);
  z.insert(z.end(), d.begin(), d.end());
  uint32_t a = 1, b = 0;
  for (uint8_t v : raw) {
    a = (a + v) % 65521;
    b = (b + a) % 65521;
  }
  be32(z, (b << 16) | a);

  std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  std::vector<uint8_t> ihdr;
  be32(ihdr, static_cast<uint32_t>(w_));
  be32(ihdr, static_cast<uint32_t>(h_));
  ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});  // 8-bit RGB
  chunk(out, "IHDR", ihdr);
  chunk(out, "IDAT", z);
  chunk(out, "IEND", {});
  return out;
}

bool Canvas::writePng(const std::string& path, std::string* err) const {
  const std::vector<uint8_t> png = toPng();
  const std::string tmp = path + ".tmp";  // write then rename so a viewer never sees a half-written file
  FILE* f = std::fopen(tmp.c_str(), "wb");
  if (!f) {
    if (err) *err = "cannot write '" + tmp + "'";
    return false;
  }
  const bool ok = std::fwrite(png.data(), 1, png.size(), f) == png.size();
  std::fclose(f);
  if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) {
    if (err) *err = "cannot write '" + path + "'";
    return false;
  }
  return true;
}

}  // namespace pedal
