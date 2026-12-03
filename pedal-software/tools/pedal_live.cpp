// pedal_live: run a preset on a real sound card in real time.
//
//   pedal_live --list-devices
//   pedal_live --device UMC --preset presets/lead_tone.json
//   pedal_live --device UMC --preset presets/stereo_ambient.json --in 1,2 --out 1,2 --phones 3,4
//   pedal_live --sim --seconds 5 --preset presets/lead_tone.json        (no hardware: simulated card)
//   pedal_live --device UMC --preset presets/lead_tone.json --ui 8080    (screen + footswitches in a browser)
//
// While running, type commands and press Return:
//   press fs3 | scene 2 | scene Lead | toggle <node> | param node.param 0.5 | status | quit
// Ctrl-C quits cleanly.
#include <sys/select.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <cmath>
#include <chrono>
#include <deque>
#include <csignal>
#include <cstdio>
#include <fcntl.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>

#include "audio/device.hpp"
#include "audio/device_sim.hpp"
#include "audio/live_io.hpp"
#include "control/pedal.hpp"
#include "control/tuner.hpp"
#include "engine/budget.hpp"
#include "hw/midi.hpp"
#include "hw/midi_out.hpp"
#include "host/host_server.hpp"
#include "hw/surface.hpp"
#include "persist/atomic_file.hpp"
#include "persist/library.hpp"
#include "persist/settings.hpp"
#include "ui/display.hpp"
#include "ui/http_ui.hpp"
#include "ui/screen.hpp"

using namespace pedal;

static std::atomic<bool> g_quit{false};
static void onSignal(int) { g_quit = true; }

static std::vector<int> parseList(const char* s) {
  std::vector<int> v;
  std::stringstream ss(s);
  std::string t;
  while (std::getline(ss, t, ',')) v.push_back(std::atoi(t.c_str()));
  return v;
}

static void printDevices() {
  std::printf("backend: %s\n", platformBackendName());
  const auto list = listPlatformDevices();
  if (list.empty()) std::printf("  (no devices found, or no live backend on this platform; try --sim)\n");
  for (const auto& d : list)
    std::printf("  %-34s in %2d  out %2d  %6.0f Hz%s%s\n", d.name.c_str(), d.inputs, d.outputs, d.rate, d.isDefaultIn ? "  [default in]" : "",
                d.isDefaultOut ? "  [default out]" : "");
}

static float db(float v) { return v <= 1e-6f ? -120.0f : 20.0f * std::log10(v); }

static void printStatus(Pedal& p, LiveIo& io, const AudioDevice& dev) {
  const LiveStats s = io.stats();
  std::printf("  scene %d/%d  cpu avg %.1f%% max %.1f%%  late callbacks %llu  driver xruns %llu  in %.1f dBFS  out %.1f dBFS%s\n", p.sceneIndex() + 1,
              p.sceneCount(), 100.0 * s.avgLoad, 100.0 * s.maxLoad, static_cast<unsigned long long>(s.overDeadline),
              static_cast<unsigned long long>(s.deviceXruns), db(s.peakIn), db(s.peakOut), s.nonFinite ? "  NaN-GUARD TRIPPED" : "");
  (void)dev;
}

static std::string dirOfPath(const std::string& p) {
  const size_t k = p.find_last_of('/');
  return k == std::string::npos ? "." : (k == 0 ? "/" : p.substr(0, k));
}
static std::string baseOfPath(const std::string& p) {
  const size_t k = p.find_last_of('/');
  return k == std::string::npos ? p : p.substr(k + 1);
}

static bool runCommand(Pedal& p, const std::string& line, LiveIo& io, const AudioDevice& dev, ScreenSession* ui, Surface* surf, SetListPlayer* pl) {
  std::stringstream ss(line);
  std::string cmd, a, b;
  ss >> cmd >> a >> b;
  if (cmd.empty()) return true;
  if (cmd == "quit" || cmd == "q") return false;
  if (cmd == "status") {
    printStatus(p, io, dev);
  } else if (cmd == "press" && !a.empty()) {
    ControlEvent e;
    e.source = a;
    e.kind = ControlEvent::Press;
    p.control(e);
    e.kind = ControlEvent::Release;
    p.control(e);
  } else if ((cmd == "next" || cmd == "prev" || cmd == "song" || cmd == "songs") && pl) {
    if (cmd == "songs") {
      for (int i = 0; i < pl->count(); ++i)
        std::printf("  %s %d. %s%s%s\n", i == pl->index() ? ">" : " ", i + 1, pl->list().items[static_cast<size_t>(i)].preset.c_str(),
                    pl->list().items[static_cast<size_t>(i)].label.empty() ? "" : "  - ", pl->list().items[static_cast<size_t>(i)].label.c_str());
    } else {
      const bool ok = cmd == "song" ? pl->goTo(std::atoi(a.c_str()) - 1) : pl->step(cmd == "next" ? 1 : -1);
      if (!ok || !pl->lastError().empty()) std::printf("  %s\n", pl->lastError().c_str());
      if (ok) std::printf("  song %d/%d: %s\n", pl->index() + 1, pl->count(), pl->list().items[static_cast<size_t>(pl->index())].preset.c_str());
    }
  } else if ((cmd == "exp-learn" || cmd == "exp-done") && !a.empty() && surf) {
    ExpressionChannel& ch = surf->expression(std::atoi(a.c_str()));
    if (cmd == "exp-learn") {
      ch.startLearn();
      std::printf("  learning expression %s: rock the pedal heel to toe, then 'exp-done %s'\n", a.c_str(), a.c_str());
    } else {
      const bool ok = ch.stopLearn();
      std::printf(ok ? "  range learned: raw %d..%d\n" : "  range too small, kept the old one (raw %d..%d)\n", ch.cal().rawMin, ch.cal().rawMax);
    }
  } else if (cmd == "page" && !a.empty() && ui) {
    if (!ui->setPage(a)) std::printf("  no such page\n");
  } else if (cmd == "tap" && !a.empty() && !b.empty() && ui) {
    const Json act = ui->tap(static_cast<float>(std::atof(a.c_str())), static_cast<float>(std::atof(b.c_str())));
    if (act.isObject()) p.runAction(act);
  } else if (cmd == "scene" && !a.empty()) {
    const bool numeric = std::isdigit(static_cast<unsigned char>(a[0]));
    if (!(numeric ? p.setScene(std::atoi(a.c_str()) - 1) : p.setSceneByName(a))) std::printf("  no such scene\n");
  } else if (cmd == "toggle" && !a.empty()) {
    if (!p.toggleBypass(a)) std::printf("  refused: %s\n", p.lastRefusal().c_str());
  } else if (cmd == "param" && !a.empty() && !b.empty()) {
    if (!p.setParam(a, static_cast<float>(std::atof(b.c_str())))) std::printf("  unknown parameter\n");
  } else {
    std::printf("  commands: press fsN | scene N|name | toggle node | param node.p value | status | quit\n");
  }
  return true;
}

// What the browser faceplate draws: footswitch labels and LEDs, knob labels and positions.
static std::string jsonStr(const std::string& s) {
  std::string o = "\"";
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') { o += '\\'; o += static_cast<char>(c); }
    else if (c < 0x20) o += ' ';
    else o += static_cast<char>(c);
  }
  return o + "\"";
}

static std::string faceplateJson(const StateBus& st) {
  std::string j = "{\"preset\":" + jsonStr(st.get("preset.name").asString()) + ",\"scene\":" + jsonStr(st.get("scene.name").asString()) + ",\"fs\":{";
  for (int n = 1; n <= 10; ++n) {
    const std::string p = "fs." + std::to_string(n) + ".";
    if (n > 1) j += ",";
    j += "\"" + std::to_string(n) + "\":{\"label\":" + jsonStr(st.get(p + "label").asString()) + ",\"color\":" + jsonStr(st.get(p + "color").asString()) +
         ",\"led\":" + (st.get(p + "led").asBool() ? "true" : "false") + "}";
  }
  j += "},\"knobs\":{";
  for (int k = 1; k <= 4; ++k) {
    const std::string p = "knob." + std::to_string(k) + ".";
    const std::string target = st.get(p + "target").asString();
    double norm = 0.0;
    std::string text;
    const size_t dot = target.find('.');
    if (dot != std::string::npos) {
      const std::string key = target;
      const Json& v = st.get("param." + key);
      const Json& r = st.get("range." + key);
      if (v.isNumber() && r.isArray() && r.size() == 2) {
        const double lo = r.at(0).asNumber(), hi = r.at(1).asNumber();
        if (hi > lo) norm = (v.asNumber() - lo) / (hi - lo);
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.2f", v.asNumber());
        text = buf;
      }
    }
    if (k > 1) j += ",";
    j += "\"" + std::to_string(k) + "\":{\"label\":" + jsonStr(st.get(p + "label").asString()) + ",\"norm\":" + std::to_string(std::max(0.0, std::min(1.0, norm))) +
         ",\"text\":" + jsonStr(text) + "}";
  }
  return j + "}}";
}

int main(int argc, char** argv) {
  std::string presetPath = "presets/lead_tone.json", deviceMatch, profileName = "dev-sim", profilesPath = "profiles/cartridges.json";
  int rate = 48000, buffer = 64;
  double seconds = 0.0;
  std::string layoutPath;
  int uiPort = 0;
  std::string fbPath, fbGeom = "1024x600x32", touchPath, touchRange;
  std::string hostBind = "127.0.0.1", hostToken;
  int hostPort = 0;
  std::string surfacePath, midiPath, midiOutPath, settingsPath, setlistPath, presetsDir;
  bool presetGiven = false, baudGiven = false, midiChGiven = false;
  int surfaceBaud = 115200, midiChannel = -1;
  bool touchSwap = false, touchFlipX = false, touchFlipY = false;
  bool sim = false, listOnly = false, simRealtime = true;
  LiveMap map;
  SimOptions so;
  for (int i = 1; i < argc; ++i) {
    auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
    if (!std::strcmp(argv[i], "--preset")) { presetPath = next(); presetGiven = true; }
    else if (!std::strcmp(argv[i], "--settings")) settingsPath = next();
    else if (!std::strcmp(argv[i], "--setlist")) setlistPath = next();
    else if (!std::strcmp(argv[i], "--presets")) presetsDir = next();
    else if (!std::strcmp(argv[i], "--device")) deviceMatch = next();
    else if (!std::strcmp(argv[i], "--list-devices")) listOnly = true;
    else if (!std::strcmp(argv[i], "--rate")) rate = std::atoi(next());
    else if (!std::strcmp(argv[i], "--buffer")) buffer = std::atoi(next());
    else if (!std::strcmp(argv[i], "--seconds")) seconds = std::atof(next());
    else if (!std::strcmp(argv[i], "--profile")) profileName = next();
    else if (!std::strcmp(argv[i], "--profiles")) profilesPath = next();
    else if (!std::strcmp(argv[i], "--ui")) uiPort = std::atoi(next());
    else if (!std::strcmp(argv[i], "--layout")) layoutPath = next();
    else if (!std::strcmp(argv[i], "--surface")) surfacePath = next();
    else if (!std::strcmp(argv[i], "--baud")) { surfaceBaud = std::atoi(next()); baudGiven = true; }
    else if (!std::strcmp(argv[i], "--midi-in")) midiPath = next();
    else if (!std::strcmp(argv[i], "--midi-out")) midiOutPath = next();
    else if (!std::strcmp(argv[i], "--host-port")) hostPort = std::atoi(next());
    else if (!std::strcmp(argv[i], "--host-bind")) hostBind = next();
    else if (!std::strcmp(argv[i], "--host-token")) hostToken = next();
    else if (!std::strcmp(argv[i], "--midi-channel")) { midiChannel = std::atoi(next()) - 1; midiChGiven = true; }
    else if (!std::strcmp(argv[i], "--fb")) fbPath = next();
    else if (!std::strcmp(argv[i], "--fb-size")) fbGeom = next();
    else if (!std::strcmp(argv[i], "--touch")) touchPath = next();
    else if (!std::strcmp(argv[i], "--touch-range")) touchRange = next();
    else if (!std::strcmp(argv[i], "--touch-swap")) touchSwap = true;
    else if (!std::strcmp(argv[i], "--touch-flip-x")) touchFlipX = true;
    else if (!std::strcmp(argv[i], "--touch-flip-y")) touchFlipY = true;
    else if (!std::strcmp(argv[i], "--sim")) sim = true;
    else if (!std::strcmp(argv[i], "--sim-fast")) { sim = true; simRealtime = false; }
    else if (!std::strcmp(argv[i], "--in")) {  // device inputs feeding in1, in2
      auto v = parseList(next());
      for (size_t k = 0; k < v.size() && k < 2; ++k) map.inMap[k] = v[k];
    } else if (!std::strcmp(argv[i], "--out")) {  // device outputs for main L, R
      auto v = parseList(next());
      for (size_t k = 0; k < v.size() && k < 2; ++k) map.outMap[k] = v[k];
    } else if (!std::strcmp(argv[i], "--phones")) {  // device outputs for headphone L, R
      auto v = parseList(next());
      for (size_t k = 0; k < v.size() && k < 2; ++k) map.outMap[6 + k] = v[k];
    } else if (!std::strcmp(argv[i], "--help") || !std::strcmp(argv[i], "-h")) {
      std::printf("usage: pedal_live [--list-devices] [--device NAME] [--preset file] [--in a,b] [--out l,r] [--phones l,r]\n"
                  "                  [--rate 48000] [--buffer 64] [--seconds N] [--profile name] [--profiles file] [--sim | --sim-fast]\n                  [--ui PORT] [--layout screen.json]\n                  [--fb /dev/fb0 [--fb-size 1024x600x32]] [--touch /dev/input/eventN [--touch-range minx,maxx,miny,maxy]\n                   [--touch-swap] [--touch-flip-x] [--touch-flip-y]]\n                  [--presets DIR] [--setlist file.json] [--settings settings.json]\n                  [--surface /dev/ttyACM0 [--baud 115200]] [--midi-in /dev/snd/midiC1D0 [--midi-channel 1..16]] [--midi-out DEVICE]\n                  [--host-port N [--host-bind ADDR --host-token T]]\n");
      return 0;
    } else {
      std::fprintf(stderr, "unknown option '%s' (try --help)\n", argv[i]);
      return 2;
    }
  }
  if (listOnly) {
    printDevices();
    return 0;
  }

  AudioConfig cfg;
  cfg.sampleRate = rate;
  cfg.blockSize = buffer;
  PedalOptions opt;
  {
    std::vector<ResourceProfile> profs;
    std::string perr;
    if (loadProfiles(profilesPath, profs, &perr)) {
      bool found = false;
      for (const auto& p : profs)
        if (p.name == profileName) {
          opt.profile = p;
          found = true;
        }
      if (!found && profileName != "dev-sim") {
        std::fprintf(stderr, "unknown profile '%s'\n", profileName.c_str());
        return 2;
      }
    }
  }
  opt.overloadThreshold = 0.9;  // watchdog: drop to safe pass-through if the audio thread runs out of time

  Pedal pedal(cfg, opt);
  std::string err;
  HostServer hostServer;
  if (hostPort > 0) {
    if (!hostServer.start(hostPort, hostBind, hostToken, &err)) {
      std::fprintf(stderr, "host control: %s\n", err.c_str());
      return 1;
    }
    pedal.host().setSender([&hostServer](const Json& m) { hostServer.send(m); });
    std::printf("host control plane: %s:%d%s\n", hostBind.c_str(), hostServer.port(), hostToken.empty() ? "" : " (token required)");
  }
  MidiWriter midiOut;
  if (!midiOutPath.empty()) {
    if (!midiOut.open(midiOutPath, &err)) {
      std::fprintf(stderr, "MIDI output: %s\n", err.c_str());
      return 1;
    }
    pedal.setMidiSender([&midiOut](const std::vector<uint8_t>& b) { midiOut.send(b); });
    std::printf("MIDI out: %s\n", midiOutPath.c_str());
  }
  Settings settings;
  if (!settingsPath.empty()) {
    Settings::Source src;
    std::vector<std::string> notes;
    settings = Settings::load(settingsPath, &src, &notes);
    for (const auto& n : notes) std::fprintf(stderr, "settings: %s\n", n.c_str());
    if (src == Settings::Source::Defaults) std::printf("settings: starting from defaults, will save to %s\n", settingsPath.c_str());
  }
  if (!baudGiven) surfaceBaud = settings.surfaceBaud;
  if (!midiChGiven) midiChannel = settings.midiChannel;
  pedal.setTunerReference(settings.tunerRef);
  pedal.setTunerMode(std::max(0, Tuner::modeIndex(settings.tunerMode)));
  pedal.setTunerMute(settings.tunerMute);
  pedal.setTunerInput(settings.tunerInput);
  if (!presetGiven && !settingsPath.empty() && setlistPath.empty() && !settings.lastPreset.empty()) {
    const std::string cand = (presetsDir.empty() ? dirOfPath(presetPath) : presetsDir) + "/" + settings.lastPreset;
    std::ifstream probe(cand);
    if (probe) presetPath = cand;
  }
  const PresetLibrary library(presetsDir.empty() ? dirOfPath(presetPath) : presetsDir);
  SetList setlist;
  int startIndex = 0;
  bool usePlayer = false;
  if (!setlistPath.empty()) {
    if (!SetList::load(setlistPath, setlist, &err)) {
      std::fprintf(stderr, "set-list: %s\n", err.c_str());
      return 1;
    }
    for (const auto& p : setlist.problems(library)) std::fprintf(stderr, "set-list warning: %s\n", p.c_str());
    if (settings.lastSetlist == baseOfPath(setlistPath)) startIndex = settings.lastIndex;
    usePlayer = true;
  } else {
    setlist = SetList::fromLibrary(library);
    for (size_t i = 0; i < setlist.items.size(); ++i)
      if (setlist.items[i].preset == baseOfPath(presetPath)) {
        startIndex = static_cast<int>(i);
        usePlayer = true;
      }
  }
  std::unique_ptr<SetListPlayer> player;
  if (usePlayer) {
    player.reset(new SetListPlayer(pedal, library));
    if (!player->load(setlist, startIndex, &err)) {
      std::fprintf(stderr, "preset: %s\n", err.c_str());
      return 1;
    }
    presetPath = library.path(setlist.items[static_cast<size_t>(player->index())].preset);
    if (!player->lastError().empty()) std::fprintf(stderr, "set-list: %s\n", player->lastError().c_str());
    std::printf("Set-list '%s': song %d of %d (%s). Controls: next_preset / prev_preset / goto_preset; stdin: next, prev, song N, songs\n", setlist.name.c_str(),
                player->index() + 1, player->count(), setlist.items[static_cast<size_t>(player->index())].preset.c_str());
  } else if (!pedal.loadPresetFile(presetPath, &err)) {
    std::fprintf(stderr, "preset: %s\n", err.c_str());
    return 1;
  }
  for (const auto& w : pedal.warnings()) std::fprintf(stderr, "preset warning: %s\n", w.c_str());
  std::printf("%s", formatReport(pedal.budget()).c_str());
  if (!pedal.budget().ok) {
    std::fprintf(stderr, "preset exceeds the budget of this profile; refusing to go live\n");
    return 1;
  }

  std::unique_ptr<AudioDevice> dev;
  if (sim) {
    so.realtime = simRealtime;
    so.seconds = seconds;
    dev.reset(new SimDevice(so));
  } else {
    dev = createPlatformDevice();
    if (!dev) {
      std::fprintf(stderr, "no live audio backend on this platform yet (use --sim, or run on macOS)\n");
      return 1;
    }
  }
  DeviceOpen dopen;
  dopen.match = deviceMatch;
  dopen.sampleRate = rate;
  dopen.bufferFrames = buffer;
  if (!dev->open(dopen, &err)) {
    std::fprintf(stderr, "audio device: %s\n", err.c_str());
    return 1;
  }
  const DeviceStatus st = dev->status();
  const double ms = 1000.0 * (st.bufferFrames + st.inLatencyFrames + st.outLatencyFrames + pedal.latencySamples()) / st.sampleRate;
  std::printf("device: %s  %d in / %d out  %.0f Hz  buffer %d frames\n", st.name.c_str(), st.inChannels, st.outChannels, st.sampleRate, st.bufferFrames);
  std::printf("estimated round-trip latency: %.1f ms  (device in %d + out %d frames, buffer %d, preset %d)\n", ms, st.inLatencyFrames,
              st.outLatencyFrames, st.bufferFrames, pedal.latencySamples());
  if (st.bufferFrames != buffer) std::printf("note: the driver chose a %d-frame buffer, not the %d asked for\n", st.bufferFrames, buffer);

  LiveIo io(pedal, *dev, map);
  if (!io.start(&err)) {
    std::fprintf(stderr, "cannot go live: %s\n", err.c_str());
    return 1;
  }
  std::signal(SIGINT, onSignal);
  std::signal(SIGTERM, onSignal);
  std::printf("LIVE. Mind your speakers: input mic or pickups near them can feed back.\n"
              "Type 'status', 'press fs3', 'scene 2', 'page system', 'tap x y', 'quit'; Ctrl-C also stops.\n");

  Layout layout;
  std::unique_ptr<ScreenSession> session;
  UiServer server;
  FramebufferDisplay fb;
  TouchDevice touch;
  if (uiPort > 0 || !fbPath.empty()) {
    if (!resolveLayout(layoutPath, presetPath, pedal.preset().screen, layout, &err)) {
      std::fprintf(stderr, "%s\n", err.c_str());
      return 1;
    }
    session.reset(new ScreenSession(layout, pedal.state()));
    if (uiPort > 0) {
      if (!server.start(uiPort, layout.width, layout.height, 10, &err)) {
        std::fprintf(stderr, "screen server: %s\n", err.c_str());
        return 1;
      }
      std::printf("Screen: open http://127.0.0.1:%d in a browser (click the screen to tap; FS buttons press footswitches)\n", server.port());
    }
    if (!fbPath.empty()) {
      DisplayGeometry geom;
      if (!parseGeometry(fbGeom, geom, &err) || !fb.open(fbPath, geom, &err)) {
        std::fprintf(stderr, "display: %s\n", err.c_str());
        return 1;
      }
      std::printf("Display: %s %dx%d %d-bit (screen %dx%d%s)\n", fbPath.c_str(), fb.geometry().width, fb.geometry().height, fb.geometry().bitsPerPixel, layout.width, layout.height,
                  (fb.geometry().width != layout.width || fb.geometry().height != layout.height) ? ", centred, not scaled" : "");
    }
    if (!touchPath.empty()) {
      TouchCalibration cal;
      const bool explicitRange = !touchRange.empty();
      if (explicitRange && !parseTouchRange(touchRange, cal)) {
        std::fprintf(stderr, "--touch-range must look like 0,4095,0,4095\n");
        return 1;
      }
      cal.swapXY = touchSwap;
      cal.flipX = touchFlipX;
      cal.flipY = touchFlipY;
      if (!touch.open(touchPath, fb.isOpen() ? fb.geometry().width : layout.width, fb.isOpen() ? fb.geometry().height : layout.height, cal, !explicitRange, &err)) {
        std::fprintf(stderr, "touch: %s\n", err.c_str());
        return 1;
      }
      std::printf("Touch: %s\n", touchPath.c_str());
    }
  }
  Surface surface;
  if (!surfacePath.empty()) {
    if (!surface.open(surfacePath, surfaceBaud, &err)) {
      std::fprintf(stderr, "control surface: %s\n", err.c_str());
      return 1;
    }
    if (!settingsPath.empty()) {
      for (const auto& kv : settings.expression) surface.expression(kv.first).setCal(kv.second);
      surface.setBrightness(settings.brightness);
    }
    std::printf("Control surface: %s at %d baud\n", surfacePath.c_str(), surfaceBaud);
  }
  int midiFd = -1;
  MidiParser midiParser;
  if (!midiPath.empty()) {
    midiFd = ::open(midiPath.c_str(), O_RDONLY | O_NONBLOCK);
    if (midiFd < 0) {
      std::fprintf(stderr, "MIDI input: cannot open %s: %s\n", midiPath.c_str(), std::strerror(errno));
      return 1;
    }
    std::printf("MIDI in: %s (%s)\n", midiPath.c_str(), midiChannel >= 0 ? ("channel " + std::to_string(midiChannel + 1)).c_str() : "all channels");
  }
  // ---- device pages: settings the touchscreen can change, and live I/O / system facts it shows
  const auto startedAt = std::chrono::steady_clock::now();
  auto publishSettings = [&]() {
    StateBus& sb = pedal.state();
    sb.set("settings.brightness", Json(static_cast<int>(std::lround(settings.brightness * 100.0 / 255.0))));
    sb.set("settings.midi_channel", Json(midiChannel < 0 ? 0 : midiChannel + 1));  // 0 = all channels
    sb.set("settings.midi_label", Json(midiChannel < 0 ? std::string("All") : std::to_string(midiChannel + 1)));
    sb.set("settings.saved", Json(!settingsPath.empty()));
    for (int n = 1; n <= 2; ++n) {
      const std::string p = "settings.exp" + std::to_string(n) + ".";
      if (!surfacePath.empty()) {
        const ExpressionChannel& ch = surface.expression(n);
        sb.set(p + "learning", Json(ch.learning()));
        sb.set(p + "raw", Json(ch.lastRaw()));
        sb.set(p + "range", Json(ch.learning() ? std::to_string(ch.learnMin()) + " - " + std::to_string(ch.learnMax()) : std::to_string(ch.cal().rawMin) + " - " + std::to_string(ch.cal().rawMax)));
      } else {
        sb.set(p + "learning", Json(false));
        sb.set(p + "range", Json(std::string("no panel")));
      }
    }
  };
  pedal.setSettingsHandler([&](const std::string& key, const Json& v, bool relative) {
    if (key == "brightness") {
      double pct = relative ? settings.brightness * 100.0 / 255.0 + v.asNumber() : v.asNumber();
      pct = std::max(5.0, std::min(100.0, pct));
      settings.brightness = static_cast<int>(std::lround(pct * 255.0 / 100.0));
      if (!surfacePath.empty()) surface.setBrightness(settings.brightness);
    } else if (key == "midi_channel") {
      int ch = relative ? (midiChannel < 0 ? 0 : midiChannel + 1) + v.asInt() : v.asInt();  // 0 = all, 1..16
      ch = (ch % 17 + 17) % 17;
      midiChannel = ch == 0 ? -1 : ch - 1;
      settings.midiChannel = midiChannel;
    } else if (key == "tuner_ref") {
      settings.tunerRef = std::max(436.0, std::min(445.0, std::round(relative ? pedal.tuner().reference() + v.asNumber() : v.asNumber())));
      pedal.setTunerReference(settings.tunerRef);
    } else if (key == "tuner_mode") {
      const int n = static_cast<int>(Tuner::modes().size());
      const int idx = relative ? ((pedal.tuner().mode() + v.asInt()) % n + n) % n : std::max(0, Tuner::modeIndex(v.asString()));
      pedal.setTunerMode(idx);
      settings.tunerMode = Tuner::modes()[static_cast<size_t>(idx)].id;
    } else if (key == "tuner_mute") {
      settings.tunerMute = relative || !v.isBool() ? !pedal.tunerMute() : v.asBool();
      pedal.setTunerMute(settings.tunerMute);
    } else if (key == "tuner_input") {
      settings.tunerInput = std::max(0, std::min(kNumInputBuses - 1, relative ? pedal.tunerInput() + v.asInt() : v.asInt()));
      pedal.setTunerInput(settings.tunerInput);
    } else if (key == "monitor") {
      pedal.setMonitor(relative || !v.isBool() ? !pedal.state().get("monitor").asBool() : v.asBool());
    } else if (key == "safe_mode") {
      pedal.setSafeMode(relative || !v.isBool() ? !pedal.state().get("safe_mode").asBool() : v.asBool());
    } else if ((key == "exp1_learn" || key == "exp1_done" || key == "exp2_learn" || key == "exp2_done") && !surfacePath.empty()) {
      ExpressionChannel& ch = surface.expression(key[3] - '0');
      if (key.find("learn") != std::string::npos) ch.startLearn();
      else {
        ch.stopLearn();
        settings.expression[key[3] - '0'] = ch.cal();
      }
    } else {
      return false;
    }
    publishSettings();
    return true;
  });
  auto publishIo = [&]() {
    StateBus& sb = pedal.state();
    const LiveStats s = io.stats();
    const DeviceStatus d = dev->status();
    sb.set("io.backend", Json(std::string(sim ? "Simulated" : platformBackendName())));
    sb.set("io.device", Json(d.name));
    sb.set("io.rate", Json(d.sampleRate));
    sb.set("io.buffer", Json(d.bufferFrames));
    sb.set("io.channels", Json(std::to_string(d.inChannels) + " in / " + std::to_string(d.outChannels) + " out"));
    sb.set("io.latency_ms", Json(std::round(10.0 * 1000.0 * (d.bufferFrames + d.inLatencyFrames + d.outLatencyFrames + pedal.latencySamples()) / std::max(1.0, d.sampleRate)) / 10.0));
    sb.set("io.xruns", Json(static_cast<double>(s.deviceXruns)));
    sb.set("io.late", Json(static_cast<double>(s.overDeadline)));
    sb.set("cpu.max_pct", Json(std::round(1000.0 * s.maxLoad) / 10.0));
    const auto up = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - startedAt).count();
    char ub[32];
    std::snprintf(ub, sizeof ub, "%lldh %02lldm", static_cast<long long>(up / 3600), static_cast<long long>((up / 60) % 60));
    sb.set("system.uptime", Json(std::string(ub)));
    sb.set("system.version", Json(std::string("0.9 (pre-hardware)")));
    sb.set("system.surface", Json(std::string(surfacePath.empty() ? "no panel" : surface.connected() ? "panel connected" : "panel not responding")));
    sb.set("system.settings_file", Json(settingsPath.empty() ? std::string("not saved (no --settings)") : baseOfPath(settingsPath)));
    publishSettings();
  };
  Canvas frame(layout.width, layout.height);
  auto lastFrame = std::chrono::steady_clock::time_point();
  const auto t0 = std::chrono::steady_clock::now();

  auto settingsText = [&]() {
    Settings cur = settings;
    if (player) {
      cur.lastIndex = player->index();
      if (!setlistPath.empty()) {
        cur.lastSetlist = baseOfPath(setlistPath);
      } else {
        cur.lastSetlist.clear();
        cur.lastPreset = player->list().items[static_cast<size_t>(player->index())].preset;
      }
    }
    for (const auto& kv : surface.expressions()) cur.expression[kv.first] = kv.second.cal();
    return cur.toJson().dump(2) + "\n";
  };
  std::string lastWritten = settingsPath.empty() ? "" : settingsText();
  std::string pendingText = lastWritten;
  auto pendingAt = std::chrono::steady_clock::now();
  auto lastCheck = pendingAt;
  auto saveNow = [&](const std::string& text) {
    std::string serr;
    if (writeFileAtomic(settingsPath, text, &serr)) lastWritten = text;
    else std::fprintf(stderr, "settings: %s\n", serr.c_str());
  };
  std::string pending;
  auto lastStatus = std::chrono::steady_clock::now();
  auto lastIo = std::chrono::steady_clock::time_point();
  publishIo();
  auto last = lastStatus;
  bool stdinOpen = true;
  while (!g_quit) {
    const auto now = std::chrono::steady_clock::now();
    pedal.tick(std::chrono::duration<double, std::milli>(now - last).count());
    last = now;
    if (sim && static_cast<SimDevice*>(dev.get())->finished()) break;
    if (hostPort > 0) {
      std::deque<Json> hm;
      hostServer.poll(hm);
      for (const Json& m : hm) pedal.host().onMessage(m);
    }

    if (stdinOpen) {
      fd_set fds;
      FD_ZERO(&fds);
      FD_SET(0, &fds);
      timeval tv{0, 10000};
      if (select(1, &fds, nullptr, nullptr, &tv) > 0) {
        char buf[256];
        const ssize_t n = read(0, buf, sizeof buf);
        if (n <= 0) {
          stdinOpen = false;
        } else {
          pending.append(buf, static_cast<size_t>(n));
          size_t nl;
          while ((nl = pending.find('\n')) != std::string::npos) {
            const std::string line = pending.substr(0, nl);
            pending.erase(0, nl + 1);
            if (!runCommand(pedal, line, io, *dev, session.get(), &surface, player.get())) g_quit = true;
          }
        }
      }
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    {
      const int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - t0).count();
      if (surface.isOpen()) {
        surface.poll(pedal, ms);
        surface.sync(pedal, ms);
      }
      if (midiFd >= 0) {
        uint8_t mb[256];
        std::vector<MidiMessage> mm;
        ssize_t n;
        while ((n = ::read(midiFd, mb, sizeof mb)) > 0) midiParser.feed(mb, static_cast<size_t>(n), mm);
        for (const MidiMessage& m : mm) {
          std::vector<ControlEvent> ces;
          midiToControl(m, midiChannel, ces);
          for (const ControlEvent& ce : ces) pedal.control(ce);
        }
      }
    }
    if (session) {
      const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - t0).count();
      auto run = [&](const std::vector<Json>& acts) {
        for (const Json& act : acts)
          if (act.isObject()) pedal.runAction(act);
      };
      UiEvent ev;
      while (server.popEvent(ev)) {
        if (ev.kind == UiEvent::Tap) {
          const Json act = session->tap(ev.x, ev.y);
          if (act.isObject()) pedal.runAction(act);
        } else if (ev.kind == UiEvent::Pointer) {
          PointerEvent pe;
          pe.kind = static_cast<PointerEvent::Kind>(ev.pointerKind);
          pe.x = ev.x;
          pe.y = ev.y;
          run(session->pointer(pe, nowMs));
        } else if (ev.kind == UiEvent::Turn) {
          ControlEvent ce;
          ce.source = ev.source;
          ce.kind = ControlEvent::Delta;
          ce.value = static_cast<float>(ev.detents);
          pedal.control(ce);
        } else {
          ControlEvent ce;
          ce.source = ev.source;
          ce.kind = ControlEvent::Press;
          pedal.control(ce);
          ce.kind = ControlEvent::Release;
          pedal.control(ce);
        }
      }
      std::vector<TouchTap> taps;
      std::vector<PointerEvent> ptrs;
      touch.poll(taps, &ptrs);
      for (PointerEvent pe : ptrs) {
        // The touch is in display pixels; the layout may be smaller and centred on the display.
        if (fb.isOpen()) {
          pe.x -= static_cast<float>(fb.geometry().width - layout.width) / 2.0f;
          pe.y -= static_cast<float>(fb.geometry().height - layout.height) / 2.0f;
        }
        run(session->pointer(pe, nowMs));
      }
      run(session->tick(nowMs));
      if (now - lastFrame > std::chrono::milliseconds(fb.isOpen() ? 33 : 100)) {
        lastFrame = now;
        session->render(frame);
        if (uiPort > 0) {
          server.setFrame(frame.toPng());
          server.setStateJson(faceplateJson(pedal.state()));
        }
        if (fb.isOpen()) {
          std::string ferr;
          fb.present(frame, &ferr);
          if (!ferr.empty()) std::fprintf(stderr, "display: %s\n", ferr.c_str());
        }
      }
    }
    if (!settingsPath.empty() && now - lastCheck > std::chrono::milliseconds(500)) {
      lastCheck = now;
      const std::string cur = settingsText();
      if (cur == lastWritten) {
        pendingText = cur;
      } else if (cur != pendingText) {
        pendingText = cur;  // still changing: wait until it has been steady for 2 s
        pendingAt = now;
      } else if (now - pendingAt > std::chrono::seconds(2)) {
        saveNow(cur);
      }
    }
    if (now - lastIo > std::chrono::milliseconds(250)) {
      lastIo = now;
      publishIo();
    }
    if (now - lastStatus > std::chrono::seconds(5)) {
      lastStatus = now;
      printStatus(pedal, io, *dev);
    }
  }
  if (!settingsPath.empty()) {
    const std::string cur = settingsText();
    if (cur != lastWritten) saveNow(cur);
  }
  server.stop();
  if (midiFd >= 0) ::close(midiFd);
  io.stop();
  const LiveStats s = io.stats();
  std::printf("stopped after %llu callbacks (%.1f s of audio).\n", static_cast<unsigned long long>(s.callbacks), static_cast<double>(s.frames) / st.sampleRate);
  printStatus(pedal, io, *dev);
  return 0;
}
