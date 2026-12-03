// pedal_agent: connects to a running pedal (pedal_live --host-port N) and plays the "host" side of the control plane.
//   pedal_agent --port 7700 --adapter sim                       a fake DAW (transport, tracks, markers)
//   pedal_agent --port 7700 --adapter midi --midi-in /dev/snd/midiC2D0 --midi-out /dev/snd/midiC2D0
// Reconnects with back-off if the pedal restarts. See contracts/host-protocol.md.
#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>

#include "host/agent.hpp"
#include "hw/midi_out.hpp"

namespace {
volatile std::sig_atomic_t g_quit = 0;
void onSig(int) { g_quit = 1; }
}  // namespace

int main(int argc, char** argv) {
  using namespace pedal;
  AgentOptions ao;
  std::string adapter = "sim", midiIn, midiOut;
  MidiAdapterOptions mo;
  double seconds = 0;
  for (int i = 1; i < argc; ++i) {
    auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
    if (!std::strcmp(argv[i], "--port")) ao.port = std::atoi(next());
    else if (!std::strcmp(argv[i], "--host")) ao.host = next();
    else if (!std::strcmp(argv[i], "--token")) ao.token = next();
    else if (!std::strcmp(argv[i], "--adapter")) adapter = next();
    else if (!std::strcmp(argv[i], "--midi-in")) midiIn = next();
    else if (!std::strcmp(argv[i], "--midi-out")) midiOut = next();
    else if (!std::strcmp(argv[i], "--channel")) mo.channel = std::atoi(next());
    else if (!std::strcmp(argv[i], "--beats-per-bar")) mo.beatsPerBar = std::atoi(next());
    else if (!std::strcmp(argv[i], "--seconds")) seconds = std::atof(next());
    else {
      std::printf("usage: pedal_agent --port N [--host 127.0.0.1] [--token T] [--adapter sim|midi]\n"
                  "                   [--midi-in DEV] [--midi-out DEV] [--channel 1..16] [--beats-per-bar 4] [--seconds N]\n");
      return std::strcmp(argv[i], "--help") ? 2 : 0;
    }
  }
  if (ao.port <= 0) { std::fprintf(stderr, "--port is required\n"); return 2; }

  std::shared_ptr<AgentAdapter> ad;
  int inFd = -1;
  MidiWriter writer;
  MidiAdapter* midi = nullptr;
  if (adapter == "sim") {
    ad = std::make_shared<SimAdapter>();
  } else if (adapter == "midi") {
    std::string err;
    if (!midiOut.empty() && !writer.open(midiOut, &err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    if (!midiIn.empty()) {
      inFd = ::open(midiIn.c_str(), O_RDONLY | O_NONBLOCK);
      if (inFd < 0) { std::fprintf(stderr, "cannot open MIDI input '%s'\n", midiIn.c_str()); return 1; }
    }
    auto m = std::make_shared<MidiAdapter>(mo, [&writer](const std::vector<uint8_t>& b) { writer.send(b); });
    midi = m.get();
    ad = m;
  } else {
    std::fprintf(stderr, "unknown adapter '%s' (sim|midi)\n", adapter.c_str());
    return 2;
  }
  std::signal(SIGINT, onSig);
  std::signal(SIGTERM, onSig);
  HostAgent agent(ao, ad);
  std::printf("pedal_agent: adapter %s -> %s:%d\n", ad->name().c_str(), ao.host.c_str(), ao.port);
  const auto t0 = std::chrono::steady_clock::now();
  bool wasUp = false;
  while (!g_quit) {
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (seconds > 0 && ms > seconds * 1000.0) break;
    if (midi && inFd >= 0) {
      uint8_t buf[512];
      ssize_t n;
      while ((n = ::read(inFd, buf, sizeof buf)) > 0) midi->feed(buf, static_cast<size_t>(n), ms);
    }
    agent.step(ms);
    if (agent.connected() != wasUp) {
      wasUp = agent.connected();
      std::printf("pedal link %s\n", wasUp ? "up" : "down");
      std::fflush(stdout);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  agent.disconnect();
  return 0;
}
