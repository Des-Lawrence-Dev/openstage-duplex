// pedal_edit: edit presets in a browser. Serves the editor on 127.0.0.1 and shows the signal chain as a
// graph, edits parameters with live validation and the resource budget of the chosen cartridge profile,
// and saves back to the preset folder (keeping a .bak of the previous version).
//
//   pedal_edit [--dir presets] [--screens screens] [--setlists setlists] [--port 8090] [--profiles profiles/cartridges.json]
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "ui/editor_api.hpp"

using namespace pedal;

static volatile std::sig_atomic_t g_quit = 0;
static void onSignal(int) { g_quit = 1; }

int main(int argc, char** argv) {
  std::string dir = "presets", profiles = "profiles/cartridges.json", screens, setlists, assets;
  int port = 8090;
  for (int i = 1; i < argc; ++i) {
    auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
    if (!std::strcmp(argv[i], "--dir")) dir = next();
    else if (!std::strcmp(argv[i], "--port")) port = std::atoi(next());
    else if (!std::strcmp(argv[i], "--profiles")) profiles = next();
    else if (!std::strcmp(argv[i], "--screens")) screens = next();
    else if (!std::strcmp(argv[i], "--setlists")) setlists = next();
    else if (!std::strcmp(argv[i], "--assets")) assets = next();
    else {
      std::printf("usage: pedal_edit [--dir presets] [--port 8090] [--screens screens] [--setlists setlists] [--assets SOFTWARE_ROOT] [--profiles profiles/cartridges.json]\n");
      return std::strcmp(argv[i], "--help") ? 2 : 0;
    }
  }
  EditorService svc(dir, profiles, screens, setlists);
  if (!assets.empty()) svc.setAssetsDir(assets);
  HttpServer server;
  std::string err;
  if (!server.start(port, [&](const HttpRequest& rq, HttpResponse& rs) { svc.handle(rq, rs); }, &err)) {
    std::fprintf(stderr, "%s\n", err.c_str());
    return 1;
  }
  std::signal(SIGINT, onSignal);
  std::signal(SIGTERM, onSignal);
  std::printf("Preset editor: http://127.0.0.1:%d   (presets in '%s'; Ctrl-C to stop)\n", server.port(), dir.c_str());
  if (!assets.empty()) std::printf("Companion editor: http://127.0.0.1:%d/companion/index.html\n", server.port());
  while (!g_quit) std::this_thread::sleep_for(std::chrono::milliseconds(100));
  server.stop();
  return 0;
}
