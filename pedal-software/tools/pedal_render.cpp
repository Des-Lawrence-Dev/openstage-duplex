// pedal_render: run audio through a preset with no sound hardware and write a WAV you can listen to.
//
//   pedal_render --preset presets/stereo_ambient.json --synth 8 --out ambient.wav
//   pedal_render --preset presets/lead_tone.json --in my_di.wav --out lead.wav --tail 3
//   pedal_render --preset presets/lead_tone.json --synth 10 --scenes 0:0,5:1 --out lead_scenes.wav
//
// Input is a mono or stereo WAV (mono feeds in1; stereo feeds in1 and in2), or --synth SECONDS for a
// built-in plucked-string riff. The output is the main L/R pair. The engine runs at the input file's
// sample rate (48000 for --synth).

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

#include "audio/offline.hpp"
#include "audio/wav.hpp"
#include "control/pedal.hpp"

using namespace pedal;

static void usage() {
  std::fprintf(stderr,
               "usage: pedal_render --preset FILE (--in FILE.wav | --synth SECONDS) --out FILE.wav\n"
               "                    [--tail SECONDS (2)] [--bits 16|24|32f (24)] [--scenes SEC:INDEX,...] [--normalize PEAK_DB]\n"
               "                    [--profile NAME --profiles FILE] [--block N (64)]\n");
}

int main(int argc, char** argv) {
  std::string presetPath, inPath, outPath, scenes, profileName = "dev-sim", profilesPath;
  double synthSec = 0.0, tail = 2.0, normalizeDb = 1.0;  // > 0 means off
  int block = 64;
  WavFormat fmt = WavFormat::Pcm24;
  for (int i = 1; i < argc; ++i) {
    auto next = [&]() -> const char* {
      if (i + 1 >= argc) {
        usage();
        std::exit(2);
      }
      return argv[++i];
    };
    if (!std::strcmp(argv[i], "--preset")) presetPath = next();
    else if (!std::strcmp(argv[i], "--in")) inPath = next();
    else if (!std::strcmp(argv[i], "--synth")) synthSec = std::atof(next());
    else if (!std::strcmp(argv[i], "--out")) outPath = next();
    else if (!std::strcmp(argv[i], "--tail")) tail = std::atof(next());
    else if (!std::strcmp(argv[i], "--scenes")) scenes = next();
    else if (!std::strcmp(argv[i], "--normalize")) normalizeDb = std::atof(next());  // e.g. -3: scale so the peak is -3 dBFS
    else if (!std::strcmp(argv[i], "--block")) block = std::atoi(next());
    else if (!std::strcmp(argv[i], "--profile")) profileName = next();
    else if (!std::strcmp(argv[i], "--profiles")) profilesPath = next();
    else if (!std::strcmp(argv[i], "--bits")) {
      const std::string b = next();
      if (b == "16") fmt = WavFormat::Pcm16;
      else if (b == "24") fmt = WavFormat::Pcm24;
      else if (b == "32f") fmt = WavFormat::Float32;
      else {
        usage();
        return 2;
      }
    } else {
      usage();
      return 2;
    }
  }
  if (presetPath.empty() || outPath.empty() || (inPath.empty() == (synthSec <= 0.0)) || block < 16 || block > kMaxBlock || tail < 0.0) {
    usage();
    return 2;
  }

  std::string err;
  AudioConfig cfg;
  cfg.blockSize = block;
  WavData in;
  if (!inPath.empty()) {
    if (!readWav(inPath, in, &err)) {
      std::fprintf(stderr, "%s\n", err.c_str());
      return 1;
    }
    cfg.sampleRate = in.sampleRate;
    if (in.ch.size() > 2) in.ch.resize(2);
  } else {
    in.sampleRate = 48000;
    in.ch.push_back(synthPluckRiff(48000.0, synthSec));
  }

  PedalOptions opt;
  if (!profilesPath.empty()) {
    std::vector<ResourceProfile> list;
    if (!loadProfiles(profilesPath, list, &err)) {
      std::fprintf(stderr, "%s\n", err.c_str());
      return 1;
    }
    bool found = false;
    for (const auto& p : list)
      if (p.name == profileName) {
        opt.profile = p;
        found = true;
      }
    if (!found) {
      std::fprintf(stderr, "unknown profile '%s'\n", profileName.c_str());
      return 1;
    }
  }
  Pedal pedal(cfg, opt);
  if (!pedal.loadPresetFile(presetPath, &err)) {
    std::fprintf(stderr, "preset error: %s\n", err.c_str());
    return 1;
  }
  for (const auto& w : pedal.warnings())
    if (w.find("illustrative") == std::string::npos) std::fprintf(stderr, "warning: %s\n", w.c_str());

  std::map<size_t, int> sceneAt;  // frame -> scene index
  for (size_t p = 0; p < scenes.size();) {
    const size_t comma = scenes.find(',', p), end = comma == std::string::npos ? scenes.size() : comma;
    const std::string item = scenes.substr(p, end - p);
    const size_t colon = item.find(':');
    if (colon == std::string::npos) {
      std::fprintf(stderr, "bad --scenes entry '%s' (want SEC:INDEX)\n", item.c_str());
      return 2;
    }
    sceneAt[static_cast<size_t>(std::atof(item.substr(0, colon).c_str()) * cfg.sampleRate)] = std::atoi(item.substr(colon + 1).c_str());
    p = end + 1;
  }
  size_t lastBlockStart = 0;
  auto perBlock = [&](size_t pos) {
    pedal.tick(1000.0 * static_cast<double>(pos - lastBlockStart) / cfg.sampleRate);
    lastBlockStart = pos;
    for (auto it = sceneAt.begin(); it != sceneAt.end() && it->first <= pos;) {
      if (!pedal.setScene(it->second)) std::fprintf(stderr, "warning: scene %d refused: %s\n", it->second, pedal.lastRefusal().c_str());
      it = sceneAt.erase(it);
    }
  };

  const RenderResult r = renderOffline(pedal, in.ch, tail, perBlock);
  WavData out;
  out.sampleRate = in.sampleRate;
  out.ch = r.out;
  double peak = r.peak;
  if (normalizeDb <= 0.0 && peak > 1e-9) {  // for listening: bring quiet renders up to a comfortable level
    const float g = static_cast<float>(std::pow(10.0, normalizeDb / 20.0) / peak);
    for (auto& c : out.ch)
      for (auto& v : c) v *= g;
    peak *= g;
  }
  if (!writeWav(outPath, out, fmt, &err)) {
    std::fprintf(stderr, "%s\n", err.c_str());
    return 1;
  }
  std::printf("Rendered %.2f s at %d Hz -> %s\n", static_cast<double>(r.out[0].size()) / cfg.sampleRate, in.sampleRate, outPath.c_str());
  std::printf("Peak %.1f dBFS%s%s\n", 20.0 * std::log10(std::max(peak, 1e-9)), r.clippedSamples && normalizeDb > 0.0 ? ", CLIPPING: lower the level or output trim" : "",
              r.finite ? "" : ", NON-FINITE samples found");
  return r.finite ? 0 : 1;
}
