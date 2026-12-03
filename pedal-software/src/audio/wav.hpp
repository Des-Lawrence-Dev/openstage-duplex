#pragma once
// Minimal WAV reader/writer: PCM 16/24/32-bit integer and 32-bit float, any channel count,
// including WAVE_FORMAT_EXTENSIBLE headers. Samples are held as planar floats in [-1, 1].

#include <string>
#include <vector>

namespace pedal {

struct WavData {
  int sampleRate = 48000;
  std::vector<std::vector<float>> ch;  // ch[channel][frame]
  size_t frames() const { return ch.empty() ? 0 : ch[0].size(); }
};

enum class WavFormat { Pcm16, Pcm24, Float32 };

bool readWav(const std::string& path, WavData& out, std::string* err);
bool writeWav(const std::string& path, const WavData& in, WavFormat fmt, std::string* err);

}  // namespace pedal
