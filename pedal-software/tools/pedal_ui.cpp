// pedal_ui: render the pedal's screens to PNG files, with no window or hardware.
//
//   pedal_ui --preset presets/lead_tone.json --out perform.png
//   pedal_ui --preset presets/lead_tone.json --page system --host-demo --out system.png
//   pedal_ui --preset presets/lead_tone.json --press fs4 --strips strips.png --out after.png
//   pedal_ui --layout screens/gig.json --tap 300,400 --out tapped.png
//
// It loads the preset, plays a short synthetic riff through it (so meters and CPU have real values),
// applies any --press / --scene / --tap steps, then draws the page.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

#include "audio/offline.hpp"
#include "control/pedal.hpp"
#include "control/tuner.hpp"
#include "ui/screen.hpp"

using namespace pedal;

static void hostDemo(Pedal& p) {
  const char* msgs[] = {
      R"({"t":"hello","app":"MainStage","version":"4.0","protocol":1})",
      R"({"t":"transport","playing":true,"recording":false,"bpm":96,"bar":17,"beat":3,"pos_beats":67})",
      R"({"t":"tracks","items":[{"i":0,"name":"Drums","state":"play","level":0.8,"color":"orange"},{"i":1,"name":"Bass","state":"play","level":0.65,"color":"blue"},{"i":2,"name":"Keys","state":"mute","level":0.5,"color":"purple"},{"i":3,"name":"Click","state":"solo","level":0.4,"color":"amber"}]})"};
  for (const char* m : msgs) {
    std::string err;
    p.host().onMessage(Json::parse(m), &err);
  }
}

int main(int argc, char** argv) {
  std::string presetPath = "presets/lead_tone.json", layoutPath, pageId, out = "screen.png", stripsOut;
  double seconds = 1.5;
  bool demo = false;
  double tunerHz = 0.0, tunerCents = 0.0;
  std::string tunerMode;
  std::vector<std::string> steps;  // "press:fs4", "scene:2", "tap:x,y"
  int sceneArg = -1;
  for (int i = 1; i < argc; ++i) {
    auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
    if (!std::strcmp(argv[i], "--preset")) presetPath = next();
    else if (!std::strcmp(argv[i], "--layout")) layoutPath = next();
    else if (!std::strcmp(argv[i], "--page")) pageId = next();
    else if (!std::strcmp(argv[i], "--out")) out = next();
    else if (!std::strcmp(argv[i], "--strips")) stripsOut = next();
    else if (!std::strcmp(argv[i], "--seconds")) seconds = std::atof(next());
    else if (!std::strcmp(argv[i], "--host-demo")) demo = true;
    else if (!std::strcmp(argv[i], "--tuner")) tunerHz = std::atof(next());
    else if (!std::strcmp(argv[i], "--tuner-cents")) tunerCents = std::atof(next());
    else if (!std::strcmp(argv[i], "--tuner-mode")) tunerMode = next();
    else if (!std::strcmp(argv[i], "--scene")) sceneArg = std::atoi(next());
    else if (!std::strcmp(argv[i], "--press")) steps.push_back(std::string("press:") + next());
    else if (!std::strcmp(argv[i], "--tap")) steps.push_back(std::string("tap:") + next());
    else {
      std::printf("usage: pedal_ui [--preset f] [--layout f] [--page id] [--scene N] [--press fsN]... [--tap x,y]...\n"
                  "                [--tuner HZ [--tuner-cents C] [--tuner-mode id]]  (tuner on, a tone at HZ shifted by C cents on in1)\n"
                  "                [--host-demo] [--seconds S] [--strips out.png] --out screen.png\n");
      return std::strcmp(argv[i], "--help") ? 2 : 0;
    }
  }

  AudioConfig cfg;
  Pedal pedal(cfg);
  std::string err;
  if (!pedal.loadPresetFile(presetPath, &err)) {
    std::fprintf(stderr, "preset: %s\n", err.c_str());
    return 1;
  }
  if (demo) hostDemo(pedal);

  Layout layout;
  if (!resolveLayout(layoutPath, presetPath, pedal.preset().screen, layout, &err)) {
    std::fprintf(stderr, "%s\n", err.c_str());
    return 1;
  }

  ScreenSession session(layout, pedal.state());
  if (!pageId.empty() && !session.setPage(pageId)) {
    std::fprintf(stderr, "no page '%s' in layout '%s'\n", pageId.c_str(), layout.name.c_str());
    return 1;
  }

  // Play a riff so the meters, CPU and latency keys carry real numbers.
  const double blockMs = 1000.0 * cfg.blockSize / cfg.sampleRate;
  auto riff = synthPluckRiff(cfg.sampleRate, seconds);
  if (sceneArg > 0) pedal.setScene(sceneArg - 1);
  renderOffline(pedal, {riff}, 0.0, [&](size_t) { pedal.tick(blockMs); });

  for (const auto& st : steps) {
    if (st.compare(0, 6, "press:") == 0) {
      ControlEvent e;
      e.source = st.substr(6);
      e.kind = ControlEvent::Press;
      pedal.control(e);
      e.kind = ControlEvent::Release;
      pedal.control(e);
    } else if (st.compare(0, 4, "tap:") == 0) {
      float x = 0, y = 0;
      if (std::sscanf(st.c_str() + 4, "%f,%f", &x, &y) != 2) {
        std::fprintf(stderr, "bad --tap, want x,y\n");
        return 2;
      }
      const Json act = session.tap(x, y);
      if (act.isObject()) pedal.runAction(act);
    }
  }
  if (tunerHz > 0.0) {
    if (!tunerMode.empty()) pedal.setTunerMode(std::max(0, Tuner::modeIndex(tunerMode)));
    pedal.setTunerOn(true);
    const double f = tunerHz * std::pow(2.0, tunerCents / 1200.0);
    std::vector<float> tone(static_cast<size_t>(cfg.sampleRate * 1.0));
    for (size_t i = 0; i < tone.size(); ++i) tone[i] = static_cast<float>(0.4 * std::sin(2.0 * 3.14159265358979 * f * static_cast<double>(i) / cfg.sampleRate));
    renderOffline(pedal, {tone}, 0.0, [&](size_t) { pedal.tick(blockMs); });
  }
  // let the engine apply the changes and the state bus catch up
  if (tunerHz > 0.0) {
    std::vector<float> tone2(static_cast<size_t>(cfg.sampleRate * 0.3));
    const double f2 = tunerHz * std::pow(2.0, tunerCents / 1200.0);
    for (size_t i = 0; i < tone2.size(); ++i) tone2[i] = static_cast<float>(0.4 * std::sin(2.0 * 3.14159265358979 * f2 * static_cast<double>(i) / cfg.sampleRate));
    renderOffline(pedal, {tone2}, 0.0, [&](size_t) { pedal.tick(blockMs); });
  } else {
    renderOffline(pedal, {synthPluckRiff(cfg.sampleRate, 0.3)}, 0.0, [&](size_t) { pedal.tick(blockMs); });
  }

  Canvas canvas(layout.width, layout.height);
  session.render(canvas);
  if (!canvas.writePng(out, &err)) {
    std::fprintf(stderr, "%s\n", err.c_str());
    return 1;
  }
  std::printf("wrote %s (%dx%d, page '%s')\n", out.c_str(), canvas.width(), canvas.height(), layout.pages[static_cast<size_t>(session.page())].id.c_str());
  if (!stripsOut.empty()) {
    Canvas s(960, 260);
    s.clear(Color(5, 7, 9));
    renderStripMontage(s, pedal.state(), 10);
    if (!s.writePng(stripsOut, &err)) {
      std::fprintf(stderr, "%s\n", err.c_str());
      return 1;
    }
    std::printf("wrote %s\n", stripsOut.c_str());
  }
  return 0;
}
