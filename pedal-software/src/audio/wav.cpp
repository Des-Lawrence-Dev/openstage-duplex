#include "audio/wav.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>

namespace pedal {

namespace {

uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
void wr32(std::string& s, uint32_t v) {
  for (int i = 0; i < 4; ++i) s.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
}
void wr16(std::string& s, uint16_t v) {
  s.push_back(static_cast<char>(v & 0xff));
  s.push_back(static_cast<char>(v >> 8));
}

}  // namespace

bool readWav(const std::string& path, WavData& out, std::string* err) {
  auto fail = [&](const std::string& m) {
    if (err) *err = "wav '" + path + "': " + m;
    return false;
  };
  std::ifstream f(path, std::ios::binary);
  if (!f) return fail("cannot open");
  std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (d.size() < 12 || std::memcmp(d.data(), "RIFF", 4) != 0 || std::memcmp(d.data() + 8, "WAVE", 4) != 0) return fail("not a RIFF/WAVE file");

  int tag = 0, channels = 0, bits = 0;
  uint32_t rate = 0;
  const uint8_t* data = nullptr;
  size_t dataLen = 0;
  size_t pos = 12;
  while (pos + 8 <= d.size()) {
    const uint32_t len = rd32(&d[pos + 4]);
    const uint8_t* body = &d[pos + 8];
    const size_t avail = d.size() - (pos + 8);
    if (std::memcmp(&d[pos], "fmt ", 4) == 0) {
      if (len < 16 || avail < 16) return fail("fmt chunk is truncated");
      tag = rd16(body);
      channels = rd16(body + 2);
      rate = rd32(body + 4);
      bits = rd16(body + 14);
      if (tag == 0xFFFE) {  // extensible: the real format is the first two bytes of the sub-format GUID
        if (len < 26 || avail < 26) return fail("extensible fmt chunk is truncated");
        tag = rd16(body + 24);
      }
    } else if (std::memcmp(&d[pos], "data", 4) == 0) {
      data = body;
      dataLen = std::min<size_t>(len, avail);  // tolerate a wrong length from streaming writers
      break;
    }
    pos += 8 + static_cast<size_t>(len) + (len & 1u);
  }
  if (channels < 1 || channels > 32) return fail("missing fmt chunk or unsupported channel count");
  if (!data) return fail("no data chunk");
  if (rate < 8000 || rate > 768000) return fail("implausible sample rate " + std::to_string(rate));
  const bool isFloat = tag == 3 && bits == 32;
  const bool isPcm = tag == 1 && (bits == 16 || bits == 24 || bits == 32);
  if (!isFloat && !isPcm) return fail("unsupported format (need 16/24/32-bit PCM or 32-bit float), tag " + std::to_string(tag) + ", " + std::to_string(bits) + " bits");

  const size_t bytes = static_cast<size_t>(bits / 8), frames = dataLen / (bytes * static_cast<size_t>(channels));
  WavData w;
  w.sampleRate = static_cast<int>(rate);
  w.ch.assign(static_cast<size_t>(channels), std::vector<float>(frames));
  for (size_t i = 0; i < frames; ++i)
    for (int c = 0; c < channels; ++c) {
      const uint8_t* p = data + (i * static_cast<size_t>(channels) + static_cast<size_t>(c)) * bytes;
      float v;
      if (isFloat) {
        const uint32_t u = rd32(p);
        std::memcpy(&v, &u, 4);
        if (!std::isfinite(v)) v = 0.0f;
      } else if (bits == 16) {
        v = static_cast<int16_t>(rd16(p)) / 32768.0f;
      } else if (bits == 24) {
        int32_t s = p[0] | (p[1] << 8) | (p[2] << 16);
        if (s & 0x800000) s |= ~0xFFFFFF;
        v = static_cast<float>(s) / 8388608.0f;
      } else {
        v = static_cast<float>(static_cast<int32_t>(rd32(p)) / 2147483648.0);
      }
      w.ch[static_cast<size_t>(c)][i] = v;
    }
  out = std::move(w);
  return true;
}

bool writeWav(const std::string& path, const WavData& in, WavFormat fmt, std::string* err) {
  auto fail = [&](const std::string& m) {
    if (err) *err = "wav '" + path + "': " + m;
    return false;
  };
  if (in.ch.empty()) return fail("nothing to write");
  const size_t frames = in.frames();
  for (const auto& c : in.ch)
    if (c.size() != frames) return fail("channels differ in length");
  const int channels = static_cast<int>(in.ch.size());
  const int bits = fmt == WavFormat::Pcm16 ? 16 : (fmt == WavFormat::Pcm24 ? 24 : 32);
  const size_t bytes = static_cast<size_t>(bits / 8), dataLen = frames * static_cast<size_t>(channels) * bytes;
  if (dataLen > 0xFFFFFFF0u - 64) return fail("too long for a WAV file");

  std::string s;
  s.reserve(dataLen + 64);
  s += "RIFF";
  wr32(s, static_cast<uint32_t>(36 + dataLen));
  s += "WAVEfmt ";
  wr32(s, 16);
  wr16(s, fmt == WavFormat::Float32 ? 3 : 1);
  wr16(s, static_cast<uint16_t>(channels));
  wr32(s, static_cast<uint32_t>(in.sampleRate));
  wr32(s, static_cast<uint32_t>(in.sampleRate) * static_cast<uint32_t>(channels) * static_cast<uint32_t>(bytes));
  wr16(s, static_cast<uint16_t>(channels * static_cast<int>(bytes)));
  wr16(s, static_cast<uint16_t>(bits));
  s += "data";
  wr32(s, static_cast<uint32_t>(dataLen));
  for (size_t i = 0; i < frames; ++i)
    for (int c = 0; c < channels; ++c) {
      const float v = in.ch[static_cast<size_t>(c)][i];
      if (fmt == WavFormat::Float32) {
        uint32_t u;
        std::memcpy(&u, &v, 4);
        wr32(s, u);
      } else if (fmt == WavFormat::Pcm16) {
        wr16(s, static_cast<uint16_t>(static_cast<int16_t>(std::lrintf(std::min(1.0f, std::max(-1.0f, v)) * 32767.0f))));
      } else {
        const int32_t q = static_cast<int32_t>(std::lrintf(std::min(1.0f, std::max(-1.0f, v)) * 8388607.0f));
        s.push_back(static_cast<char>(q & 0xff));
        s.push_back(static_cast<char>((q >> 8) & 0xff));
        s.push_back(static_cast<char>((q >> 16) & 0xff));
      }
    }
  std::ofstream f(path, std::ios::binary);
  if (!f) return fail("cannot create");
  f.write(s.data(), static_cast<std::streamsize>(s.size()));
  return f.good() ? true : fail("write failed");
}

}  // namespace pedal
