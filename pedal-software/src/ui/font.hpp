#pragma once
// Embedded UI font: Inter SemiBold baked into 4-bit alpha bitmaps at four pixel sizes (see tools/gen_font.py).
namespace pedal {

struct FontGlyph {
  short off, w, h;  // byte offset into the face's bitmap data (4 bits per pixel, rows packed, two pixels per byte), ink size
  short bx, by;     // ink origin relative to the pen position on the baseline (by is negative above the baseline)
  short adv16;      // advance in 1/16 pixel
};

struct FontFace {
  int px, ascent, descent;
  const FontGlyph* glyphs;  // ASCII 32..126
  const unsigned char* bits;
};

extern const FontFace kFaces[];
extern const int kFaceCount;

}  // namespace pedal
