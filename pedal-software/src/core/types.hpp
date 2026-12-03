#pragma once
// Basic types, constants and the logical audio bus names shared by every module.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace pedal {

using Sample = float;

constexpr int kMaxBlock = 2048;  // largest block any node is asked to process
constexpr double kPi = 3.14159265358979323846;

struct AudioConfig {
  double sampleRate = 48000.0;
  int blockSize = 64;
};

inline float dbToLin(float db) { return std::pow(10.0f, db * 0.05f); }
inline float linToDb(float x) { return 20.0f * std::log10(std::max(x, 1e-9f)); }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Logical buses. A routing matrix on the carrier board maps these to physical
// connectors (XLR, 1/4", USB channels, headphones), so a preset never talks to
// hardware directly. See contracts/preset-format.md.
constexpr int kNumInputBuses = 6;   // in1 in2 usb_in_1..4
constexpr int kNumOutputBuses = 8;  // main_l main_r usb_out_1..4 phones_l phones_r

const std::vector<std::string>& inputBusNames();
const std::vector<std::string>& outputBusNames();
int inputBusIndex(const std::string& name);   // -1 when unknown
int outputBusIndex(const std::string& name);  // -1 when unknown

}  // namespace pedal
