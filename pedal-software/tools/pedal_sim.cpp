// pedal_sim: a virtual pedal for the command line.
//
// Loads a preset, feeds it synthetic guitar, plays a footswitch script, runs a
// simulated host (insert plugin + backing track + transport), and reports what
// happened: levels, latency, CPU, scene changes, state-bus values. Optionally
// writes the main output to a stereo float WAV so you can listen.
//
//   pedal_sim --preset presets/lead_tone.json --seconds 6 --wav out.wav
//   pedal_sim --script "0.5:fs5:press,0.6:fs5:release" --no-host

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

#include "engine/benchmark.hpp"
#include "neural/wavenet.hpp"
#include "engine/budget.hpp"
#include "control/pedal.hpp"
#include "dsp/dsp_util.hpp"

using namespace pedal;

namespace {

struct ScriptEvent {
  double t;
  ControlEvent ev;
};

bool parseScript(const std::string& s, std::vector<ScriptEvent>& out, std::string* err) {
  std::stringstream ss(s);
  std::string item;
  while (std::getline(ss, item, ',')) {
    if (item.empty()) continue;
    std::vector<std::string> f;
    std::stringstream is(item);
    std::string p;
    while (std::getline(is, p, ':')) f.push_back(p);
    if (f.size() < 3) {
      if (err) *err = "bad script item '" + item + "' (want time:source:kind[:value])";
      return false;
    }
    ScriptEvent e;
    e.t = std::atof(f[0].c_str());
    e.ev.source = f[1];
    if (f[2] == "press") e.ev.kind = ControlEvent::Press;
    else if (f[2] == "release") e.ev.kind = ControlEvent::Release;
    else if (f[2] == "delta") e.ev.kind = ControlEvent::Delta;
    else if (f[2] == "value") e.ev.kind = ControlEvent::Value;
    else {
      if (err) *err = "unknown event kind '" + f[2] + "'";
      return false;
    }
    e.ev.value = f.size() > 3 ? static_cast<float>(std::atof(f[3].c_str())) : 0.0f;
    out.push_back(e);
  }
  return true;
}

// Plucked-string-ish test tone: harmonic stack with exponential decay.
struct Pluck {
  double freq = 110.0;
  double phase[6] = {};
  double age = 0.0;
  float tick(double sr) {
    float y = 0.0f;
    const double env = std::exp(-age * 3.0);
    for (int h = 0; h < 6; ++h) {
      phase[h] += 2.0 * kPi * freq * (h + 1) / sr;
      y += static_cast<float>(std::sin(phase[h]) / (h + 1));
    }
    age += 1.0 / sr;
    return y * static_cast<float>(env) * 0.35f;
  }
};

struct Player {
  double sr;
  Pluck p;
  double next = 0.0, t = 0.0;
  int idx = 0;
  std::vector<double> notes;
  Player(double rate, std::vector<double> n) : sr(rate), notes(std::move(n)) {}
  float tick() {
    if (t >= next) {
      p = Pluck();
      p.freq = notes[static_cast<size_t>(idx++) % notes.size()];
      next += 0.5;
    }
    t += 1.0 / sr;
    return p.tick(sr);
  }
};

// Simulated host: a "plugin" on tap 1 (soft level + lowpass), a backing track on tap 2.
struct SimHost {
  double sr;
  OnePoleLP lp;
  double t = 0.0;
  bool playing = false;
  double beats = 0.0, bpm = 110.0;
  explicit SimHost(double rate) : sr(rate) { lp.setFreq(3500.0f, rate); }

  void process(int tap, const float* sent, float* ret, int n) {
    if (tap == 1) {
      for (int i = 0; i < n; ++i) ret[i] = lp.tick(sent[i]) * 0.9f;
    } else if (tap == 2) {
      for (int i = 0; i < n; ++i) {
        float y = 0.0f;
        if (playing) {
          const double bt = std::fmod(t, 60.0 / bpm) / (60.0 / bpm);
          y += static_cast<float>(std::sin(2 * kPi * 55.0 * bt * 0.3) * std::exp(-bt * 14.0) * 0.5);  // kick-ish
          y += 0.08f * static_cast<float>(std::sin(2 * kPi * 220.0 * t) + 0.5 * std::sin(2 * kPi * 329.6 * t));  // pad
        }
        ret[i] = y;
        t += 1.0 / sr;
      }
    }
  }
};

bool writeWav(const std::string& path, const std::vector<float>& l, const std::vector<float>& r, int sr) {
  std::ofstream f(path, std::ios::binary);
  if (!f) return false;
  const uint32_t dataBytes = static_cast<uint32_t>(l.size() * 2 * sizeof(float));
  auto w32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
  auto w16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
  f.write("RIFF", 4);
  w32(36 + dataBytes);
  f.write("WAVEfmt ", 8);
  w32(16);
  w16(3);  // IEEE float
  w16(2);
  w32(static_cast<uint32_t>(sr));
  w32(static_cast<uint32_t>(sr) * 8);
  w16(8);
  w16(32);
  f.write("data", 4);
  w32(dataBytes);
  for (size_t i = 0; i < l.size(); ++i) {
    f.write(reinterpret_cast<const char*>(&l[i]), 4);
    f.write(reinterpret_cast<const char*>(&r[i]), 4);
  }
  return true;
}

const char* kDefaultScript =
    "0.05:fs3:press,0.15:fs3:release,"      // Clean
    "1.00:fs4:press,1.10:fs4:release,"      // Crunch
    "2.00:fs5:press,2.10:fs5:release,"      // Lead
    "2.60:fs1:press,2.70:fs1:release,"      // toggle drive off
    "3.00:fs6:press,3.10:fs6:release,"      // host FX on
    "3.40:fs7:press,3.50:fs7:release,"      // host transport play
    "4.00:knob4:delta:5";                   // nudge reverb mix

}  // namespace

int main(int argc, char** argv) {
  std::string presetPath = "presets/lead_tone.json", wavPath, scriptText = kDefaultScript;
  double seconds = 5.0;
  int block = 64, rate = 48000;
  bool useHost = true, showReport = false, calibrateRun = false, strict = false;
  std::string profileName = "dev-sim", profilesPath = "profiles/cartridges.json";
  double measuredGmacs = 0.0, tempFrom = -1.0, tempTo = -1.0;
  bool listProfiles = false;
  std::string modelInfo;
  for (int i = 1; i < argc; ++i) {
    auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
    if (!std::strcmp(argv[i], "--preset")) presetPath = next();
    else if (!std::strcmp(argv[i], "--seconds")) seconds = std::atof(next());
    else if (!std::strcmp(argv[i], "--block")) block = std::atoi(next());
    else if (!std::strcmp(argv[i], "--rate")) rate = std::atoi(next());
    else if (!std::strcmp(argv[i], "--wav")) wavPath = next();
    else if (!std::strcmp(argv[i], "--script")) scriptText = next();
    else if (!std::strcmp(argv[i], "--no-host")) useHost = false;
    else if (!std::strcmp(argv[i], "--profile")) profileName = next();
    else if (!std::strcmp(argv[i], "--profiles")) profilesPath = next();
    else if (!std::strcmp(argv[i], "--list-profiles")) listProfiles = true;
    else if (!std::strcmp(argv[i], "--model-info")) modelInfo = next();
    else if (!std::strcmp(argv[i], "--strict")) strict = true;
    else if (!std::strcmp(argv[i], "--budget")) showReport = true;
    else if (!std::strcmp(argv[i], "--calibrate")) calibrateRun = true;
    else if (!std::strcmp(argv[i], "--measured")) measuredGmacs = std::atof(next());
    else if (!std::strcmp(argv[i], "--temp")) {  // "70:90" ramps the simulated temperature over the run; "85" holds it
      const char* v = next();
      tempFrom = std::atof(v);
      const char* colon = std::strchr(v, ':');
      tempTo = colon ? std::atof(colon + 1) : tempFrom;
    }
    else {
      std::printf("usage: pedal_sim [--preset file] [--seconds N] [--block N] [--rate N] [--wav out.wav]\n"
                  "                 [--script t:src:kind[:v],...] [--no-host]\n"
                  "                 [--profile name] [--profiles file] [--list-profiles] [--strict] [--budget]\n"
                  "                 [--calibrate] [--measured GMACS] [--temp C|from:to]\n");
      return std::strcmp(argv[i], "--help") ? 2 : 0;
    }
  }
  if (block < 1 || block > kMaxBlock || rate < 8000) {
    std::fprintf(stderr, "bad --block or --rate\n");
    return 2;
  }

  AudioConfig cfg;
  cfg.sampleRate = rate;
  cfg.blockSize = block;
  std::vector<ResourceProfile> profiles;
  std::string perr;
  if (!loadProfiles(profilesPath, profiles, &perr)) {
    if (profileName != "dev-sim" || listProfiles) {
      std::fprintf(stderr, "profile error: %s\n", perr.c_str());
      return 2;
    }
    profiles.push_back(ResourceProfile::devSim());
  }
  if (listProfiles) {
    for (const auto& p : profiles)
      std::printf("%-12s %5.1f GMAC/s peak x %.0f%% usable, %6.0f MB RAM (%.0f MB reserved)%s\n", p.name.c_str(), p.peakMacsPerSec / 1e9,
                  100.0 * p.usableFraction, static_cast<double>(p.ramBytes) / 1048576.0, static_cast<double>(p.reservedBytes) / 1048576.0,
                  p.illustrative ? "  [illustrative]" : "");
    return 0;
  }
  PedalOptions popt;
  bool found = false;
  for (const auto& p : profiles)
    if (p.name == profileName) {
      popt.profile = p;
      found = true;
    }
  if (!found) {
    std::fprintf(stderr, "unknown profile '%s' (try --list-profiles)\n", profileName.c_str());
    return 2;
  }
  if (!modelInfo.empty()) {  // cost, memory and measured speed of one neural model (built-in or .nam)
    std::string merr;
    auto m = loadNeuralModel(modelInfo, ".", &merr);
    if (!m) {
      std::fprintf(stderr, "model error: %s\n", merr.c_str());
      return 2;
    }
    auto measure = [&](bool fast) {
      auto runner = m->makeRunner(m);
      runner->setFastMath(fast);
      std::vector<float> in(256, 0.1f), out(256);
      double samples = 0.0, el = 0.0;
      const auto t0 = std::chrono::steady_clock::now();
      do {
        for (int r = 0; r < 8; ++r) runner->processBlock(in.data(), out.data(), 256);
        samples += 8.0 * 256.0;
        el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      } while (el < 0.5);
      return samples / el;
    };
    const double rateExact = measure(false), rateFast = measure(true);
    std::printf("Model     : %s (trained at %.0f Hz)\n", m->label().c_str(), m->modelSampleRate());
    std::printf("Cost      : %.1f MMAC/s at %.0f Hz  (%.2f%% of the '%s' profile)\n", m->macsPerSample() * cfg.sampleRate / 1e6, cfg.sampleRate,
                100.0 * m->macsPerSample() * cfg.sampleRate / popt.profile.effectiveMacsPerSec(), popt.profile.name.c_str());
    std::printf("Memory    : %.1f KB weights + %.1f KB state, receptive field %d samples (%.1f ms)\n", m->weightBytes() / 1024.0, m->historyBytes() / 1024.0,
                m->receptiveField(), 1000.0 * m->receptiveField() / cfg.sampleRate);
    std::printf("Measured  : %.1fx real time exact math, %.1fx with fast_math (the node default); single thread, indicative only\n",
                rateExact / cfg.sampleRate, rateFast / cfg.sampleRate);
    return 0;
  }
  if (calibrateRun) {
    const BenchResult b = benchmarkNeural(cfg, 16, 10, 1.0);
    std::printf("Benchmark: %.2f GMAC-equivalents/s on this machine (neural, %dch x %d layers, %.1f s)\n", b.costUnitsPerSec / 1e9, b.channels,
                b.layers, b.seconds);
    popt.profile = calibrate(popt.profile, b);
  }
  if (measuredGmacs > 0.0) {
    popt.profile.peakMacsPerSec = measuredGmacs * 1e9;
    popt.profile.illustrative = false;
  }
  if (strict) popt.budgetPolicy = BudgetPolicy::Strict;
  Pedal pedal(cfg, popt);

  std::string err;
  if (!pedal.loadPresetFile(presetPath, &err)) {
    std::fprintf(stderr, "preset error: %s\n", err.c_str());
    return 1;
  }
  std::vector<ScriptEvent> script;
  if (!parseScript(scriptText, script, &err)) {
    std::fprintf(stderr, "script error: %s\n", err.c_str());
    return 2;
  }

  SimHost host(rate);
  if (useHost) {
    pedal.setSimulatedHost([&](int tap, const float* s, float* r, int n) { host.process(tap, s, r, n); });
    pedal.host().setSender([&](const Json& m) {
      if (m["t"].asString() == "transport") {
        const std::string op = m["op"].asString();
        if (op == "toggle_play") host.playing = !host.playing;
        else if (op == "stop") host.playing = false;
        std::printf("  [host] received %s -> transport %s\n", m.dump().c_str(), host.playing ? "PLAYING" : "stopped");
      }
    });
    Json hello = Json::object();
    hello.set("t", "hello");
    hello.set("app", "SimHost");
    hello.set("version", "1.0");
    pedal.host().onMessage(hello);
    Json tracks = Json::parse(
        R"({"t":"tracks","items":[{"i":0,"name":"Drums","state":"play","level":0.8,"color":"amber"},)"
        R"({"i":1,"name":"Pad","state":"play","level":0.5,"color":"purple"},)"
        R"({"i":2,"name":"Click","state":"mute","level":0.7,"color":"teal"}]})");
    pedal.host().onMessage(tracks);
  }

  std::printf("Preset   : %s  (%s)\n", pedal.preset().name.c_str(), presetPath.c_str());
  for (const auto& w : pedal.warnings()) std::printf("Warning  : %s\n", w.c_str());
  std::printf("Audio    : %d Hz, block %d (%.2f ms)\n", rate, block, 1000.0 * block / rate);
  std::printf("Latency  : %d samples (%.2f ms) through the longest path\n", pedal.latencySamples(),
              1000.0 * pedal.latencySamples() / rate);
  std::printf("Compute  : %.2f GMAC/s all nodes, %.1f%% of the '%s' budget at scene peak, %.1f%% memory\n", pedal.costMacsPerSec() / 1e9,
              pedal.budget().computePct(pedal.budget().scenePeakMacs), popt.profile.name.c_str(), pedal.budget().ramPct());
  if (showReport) std::printf("\n%s\n", formatReport(pedal.budget()).c_str());
  std::printf("Scenes   : %d   Controls: %zu bindings\n\n", pedal.sceneCount(), pedal.preset().bindings.size());

  Player guitar(rate, {82.41, 110.0, 146.83, 196.0, 246.94, 196.0, 146.83, 110.0});
  Player second(rate, {220.0, 277.18, 329.63, 277.18});

  const size_t total = static_cast<size_t>(seconds * rate);
  std::vector<float> in1(static_cast<size_t>(block)), in2(static_cast<size_t>(block));
  std::vector<std::vector<float>> outs(kNumOutputBuses, std::vector<float>(static_cast<size_t>(block)));
  std::vector<float> wavL, wavR;
  if (!wavPath.empty()) {
    wavL.reserve(total);
    wavR.reserve(total);
  }

  size_t nextEvent = 0;
  double secPeak = 0, secSq = 0;
  size_t secCount = 0;
  int secIndex = 0, lastScene = -2;
  std::string lastThermal;
  size_t lastShed = 0;
  double tickAccum = 0.0, maxBlockMs = 0.0;
  double peakAll = 0;
  const auto wall0 = std::chrono::steady_clock::now();

  for (size_t pos = 0; pos < total; pos += static_cast<size_t>(block)) {
    const int n = static_cast<int>(std::min<size_t>(static_cast<size_t>(block), total - pos));
    const double now = static_cast<double>(pos) / rate;

    while (nextEvent < script.size() && script[nextEvent].t <= now) {
      const auto& se = script[nextEvent++];
      pedal.control(se.ev);
      std::printf("[%5.2fs] %-6s %-8s\n", now, se.ev.source.c_str(),
                  se.ev.kind == ControlEvent::Press ? "press" : se.ev.kind == ControlEvent::Release ? "release"
                  : se.ev.kind == ControlEvent::Delta ? "delta" : "value");
    }

    for (int i = 0; i < n; ++i) {
      in1[static_cast<size_t>(i)] = guitar.tick();
      in2[static_cast<size_t>(i)] = second.tick();
    }
    const float* ins[2] = {in1.data(), in2.data()};
    float* outp[kNumOutputBuses];
    for (int b = 0; b < kNumOutputBuses; ++b) outp[b] = outs[static_cast<size_t>(b)].data();

    const auto b0 = std::chrono::steady_clock::now();
    pedal.processBlock(ins, 2, outp, kNumOutputBuses, n);
    maxBlockMs = std::max(maxBlockMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - b0).count());

    for (int i = 0; i < n; ++i) {
      const float l = outs[0][static_cast<size_t>(i)];
      secPeak = std::max<double>(secPeak, std::fabs(l));
      peakAll = std::max<double>(peakAll, std::fabs(l));
      secSq += static_cast<double>(l) * l;
      ++secCount;
      if (!wavPath.empty()) {
        wavL.push_back(l);
        wavR.push_back(outs[1][static_cast<size_t>(i)]);
      }
    }

    tickAccum += 1000.0 * n / rate;
    if (tickAccum >= 5.0) {
      pedal.tick(tickAccum);
      if (useHost) {
        host.beats += tickAccum / 1000.0 * host.bpm / 60.0 * (host.playing ? 1 : 0);
        Json tr = Json::object();
        tr.set("t", "transport");
        tr.set("playing", host.playing);
        tr.set("bpm", host.bpm);
        tr.set("bar", 1 + static_cast<int>(host.beats / 4));
        tr.set("beat", 1 + static_cast<int>(host.beats) % 4);
        tr.set("pos_beats", host.beats);
        pedal.host().onMessage(tr);
      }
      tickAccum = 0.0;
      if (tempFrom >= 0.0) {
        static double sinceTemp = 1000.0;
        sinceTemp += 5.0;
        if (sinceTemp >= 250.0) {  // a temperature reading four times a second
          const double f = total ? static_cast<double>(pos) / static_cast<double>(total) : 0.0;
          pedal.reportTemperature(tempFrom + (tempTo - tempFrom) * f, sinceTemp);
          sinceTemp = 0.0;
        }
        const std::string ts = thermalStateName(pedal.thermal().state());
        if (ts != lastThermal || pedal.shedNodes().size() != lastShed) {
          lastThermal = ts;
          lastShed = pedal.shedNodes().size();
          std::printf("[%5.2fs] thermal %.1f C -> %s, budget x%.2f, shed:", now, pedal.thermal().tempC(), ts.c_str(), pedal.thermal().derate());
          for (const auto& id : pedal.shedNodes()) std::printf(" %s", id.c_str());
          std::printf("%s\n", pedal.shedNodes().empty() ? " none" : "");
        }
      }
      if (pedal.sceneIndex() != lastScene) {
        lastScene = pedal.sceneIndex();
        if (lastScene >= 0)
          std::printf("[%5.2fs] scene -> %s\n", now, pedal.preset().scenes[static_cast<size_t>(lastScene)].name.c_str());
      }
    }

    if (static_cast<int>(now) > secIndex || pos + static_cast<size_t>(n) >= total) {
      if (secCount) {
        std::printf("  second %d: main_l peak %6.1f dBFS   rms %6.1f dBFS\n", secIndex, linToDb(static_cast<float>(secPeak)),
                    linToDb(static_cast<float>(std::sqrt(secSq / static_cast<double>(secCount)))));
      }
      secPeak = secSq = 0;
      secCount = 0;
      secIndex = static_cast<int>(now);
    }
  }
  pedal.tick(5.0);
  const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - wall0).count();

  std::printf("\nRendered %.1f s of audio in %.2f s (%.0fx realtime), worst block %.3f ms of %.3f ms budget\n", seconds,
              wall, seconds / wall, maxBlockMs, 1000.0 * block / rate);
  std::printf("Peak out : %.1f dBFS    Host underruns: %u\n", linToDb(static_cast<float>(peakAll)), pedal.hostLink().underruns());

  std::printf("\nState bus (selected):\n");
  for (const char* prefix : {"scene.", "fs.", "host.transport.", "host.track.", "meter.out.main"}) {
    for (const auto& kv : pedal.state().snapshot(prefix)) std::printf("  %-28s %s\n", kv.first.c_str(), kv.second.dump().c_str());
  }

  if (!wavPath.empty()) {
    if (writeWav(wavPath, wavL, wavR, rate)) std::printf("\nWrote %s\n", wavPath.c_str());
    else std::fprintf(stderr, "could not write %s\n", wavPath.c_str());
  }
  return 0;
}
