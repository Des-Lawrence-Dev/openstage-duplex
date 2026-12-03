// Runs device_alsa.cpp against the fake libasound: input channel 0 must come out of the callback scaled by 0.5.
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>
#include "audio/device.hpp"
extern std::vector<int32_t> g_played;
int main() {
  using namespace pedal;
  auto d = createPlatformDevice();
  std::string err;
  DeviceOpen o; o.match = "fake"; o.bufferFrames = 64;
  if (!d->open(o, &err)) { std::printf("open failed: %s\n", err.c_str()); return 1; }
  std::printf("backend %s, %d in / %d out, %d frames\n", platformBackendName(), d->status().inChannels, d->status().outChannels, d->status().bufferFrames);
  if (!d->start([](const float* const* in, int, float* const* out, int nOut, int n) {
        for (int i = 0; i < n; ++i) for (int c = 0; c < nOut; ++c) out[c][i] = in[0][i] * 0.5f;
      }, &err)) return 2;
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  d->stop();
  int bad = 0, nz = 0;
  for (size_t i = 64; i + 1 < g_played.size(); ++i) {   // first 64 = silence pre-fill
    const long expect = static_cast<long>(((i - 64) % 1000) * 1000000L * 0.5);
    if (g_played[i] != 0) ++nz;
    if (std::labs(g_played[i] - expect) > 400) ++bad;
  }
  std::printf("played %zu frames, nonzero %d, mismatches %d\n", g_played.size(), nz, bad);
  return (nz > 1000 && bad == 0 && listPlatformDevices().size() == 1) ? 0 : 3;
}
