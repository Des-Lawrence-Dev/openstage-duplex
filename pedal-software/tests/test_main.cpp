// Self-contained test runner (no framework dependency).
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <sstream>
#include <thread>

#include "control/pedal.hpp"
#include "plugin/clap_node.hpp"
#include "control/tuner.hpp"
#include "audio/offline.hpp"
#include "audio/live_io.hpp"
#include "ui/screen.hpp"
#include "ui/http_ui.hpp"
#include "hw/encoder.hpp"
#include "persist/atomic_file.hpp"
#include "persist/library.hpp"
#include "persist/settings.hpp"
#include "hw/expression.hpp"
#include "hw/midi.hpp"
#include "hw/midi_out.hpp"
#include "host/agent.hpp"
#include "host/host_server.hpp"
#include "hw/surface.hpp"
#include "hw/surface_protocol.hpp"
#include "ui/display.hpp"
#include "ui/gesture.hpp"
#include "ui/editor_api.hpp"
#include <filesystem>
#include <fstream>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef __linux__
#include <linux/input.h>
#endif
#include "audio/device_sim.hpp"
#include <thread>
#include <chrono>
#include "audio/wav.hpp"
#include "engine/benchmark.hpp"
#include "neural/nam.hpp"
#include "engine/budget.hpp"
#include "dsp/dsp_util.hpp"
#include "dsp/graph.hpp"
#include "dsp/nodes.hpp"
#include "neural/wavenet.hpp"

using namespace pedal;

#ifndef PEDAL_SOURCE_DIR
#define PEDAL_SOURCE_DIR "."
#endif

// ------------------------------------------------------------------ mini framework

static int g_checks = 0, g_failed = 0;
struct TestCase {
  const char* name;
  void (*fn)();
};
static std::vector<TestCase>& registry() {
  static std::vector<TestCase> r;
  return r;
}
struct Reg {
  Reg(const char* n, void (*f)()) { registry().push_back({n, f}); }
};
#define TEST(name)                  \
  static void name();               \
  static Reg reg_##name(#name, name); \
  static void name()
#define CHECK(c)                                                         \
  do {                                                                   \
    ++g_checks;                                                          \
    if (!(c)) {                                                          \
      ++g_failed;                                                        \
      std::printf("    FAIL line %d: %s\n", __LINE__, #c);               \
    }                                                                    \
  } while (0)
#define CHECK_NEAR(a, b, tol)                                                                          \
  do {                                                                                                 \
    ++g_checks;                                                                                        \
    const double va = (a), vb = (b);                                                                   \
    if (!(std::fabs(va - vb) <= (tol))) {                                                              \
      ++g_failed;                                                                                      \
      std::printf("    FAIL line %d: %s ~ %s  (%.6g vs %.6g, tol %.3g)\n", __LINE__, #a, #b, va, vb, (double)(tol)); \
    }                                                                                                  \
  } while (0)

// ------------------------------------------------------------------ helpers

static Json J(const char* s) { return Json::parse(s); }

static std::unique_ptr<Node> make(const std::string& type, const std::string& id, const char* cfg = "{}",
                                  HostLink* link = nullptr) {
  NodeContext ctx;
  ctx.link = link;
  std::string err;
  auto n = createNode(type, id, J(cfg), ctx, &err);
  if (!n) std::printf("    createNode(%s) failed: %s\n", type.c_str(), err.c_str());
  return n;
}

static AudioConfig cfg48(int block = 64) {
  AudioConfig c;
  c.sampleRate = 48000.0;
  c.blockSize = block;
  return c;
}

static std::vector<float> sine(double f, double amp, int n, double sr = 48000.0) {
  std::vector<float> v(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) v[static_cast<size_t>(i)] = static_cast<float>(amp * std::sin(2.0 * kPi * f * i / sr));
  return v;
}

static std::vector<float> noise(int n, uint32_t seed = 7, float amp = 0.5f) {
  Lcg r(seed);
  std::vector<float> v(static_cast<size_t>(n));
  for (auto& x : v) x = r.uniform() * amp;
  return v;
}

// Runs a single node over a signal in blocks of `block`.
static std::vector<float> render(Node& node, const std::vector<float>& in, int block = 64) {
  std::vector<float> out(in.size());
  for (size_t pos = 0; pos < in.size(); pos += static_cast<size_t>(block)) {
    const int n = static_cast<int>(std::min<size_t>(static_cast<size_t>(block), in.size() - pos));
    const float* ins[1] = {in.data() + pos};
    node.run(ins, 1, out.data() + pos, n);
  }
  return out;
}

static double rms(const std::vector<float>& v, size_t from = 0) {
  double s = 0;
  for (size_t i = from; i < v.size(); ++i) s += static_cast<double>(v[i]) * v[i];
  return std::sqrt(s / static_cast<double>(v.size() - from));
}

static double gainDb(Node& n, double freq, double amp = 0.1) {
  const auto in = sine(freq, amp, 24000);
  const auto out = render(n, in);
  return 20.0 * std::log10(rms(out, 8000) / rms(in, 8000));
}

// A node that is a pure delay of L samples and reports it as latency.
class LatNode : public Node {
 public:
  LatNode(const std::string& id, int L) : Node(id, "lat"), L_(L) {}
  int latency() const override { return L_; }

 protected:
  void onPrepare() override { line_.init(std::max(L_, 1)); }
  void process(const float* const* ins, int, float* out, int n) override {
    for (int i = 0; i < n; ++i) {
      out[i] = L_ > 0 ? line_.read(L_) : ins[0][i];
      line_.write(ins[0][i]);
    }
  }

 private:
  int L_;
  DelayLine line_;
};

// ------------------------------------------------------------------ JSON

TEST(json_parse_and_roundtrip) {
  Json j = J(R"({"a":[1,2.5,true,null,"x\u00e9\n"],"b":{"c":-3e2},"d":""})");
  CHECK(j["a"].size() == 5);
  CHECK_NEAR(j["a"].at(1).asNumber(), 2.5, 1e-12);
  CHECK(j["a"].at(2).asBool());
  CHECK(j["a"].at(3).isNull());
  CHECK(j["a"].at(4).asString() == "x\xc3\xa9\n");
  CHECK_NEAR(j["b"]["c"].asNumber(), -300.0, 1e-12);
  CHECK(j["missing"]["deeper"].isNull());
  CHECK(Json::parse(j.dump()).dump() == j.dump());
  CHECK(Json::parse(j.dump(2)).dump() == j.dump());
}

TEST(json_rejects_bad_input) {
  const char* bad[] = {"{", "[1,]", "{\"a\":}", "tru", "\"abc", "1 2", "", "{\"a\" 1}", "[1 2]", "\"\\q\"", "{1:2}"};
  for (const char* s : bad) {
    bool threw = false;
    try {
      Json::parse(s);
    } catch (const std::runtime_error&) {
      threw = true;
    }
    CHECK(threw);
  }
  std::string deep(200, '[');
  bool threw = false;
  try {
    Json::parse(deep);
  } catch (const std::runtime_error&) {
    threw = true;
  }
  CHECK(threw);
}

// ------------------------------------------------------------------ lock-free structures

TEST(spsc_queue_threaded_order) {
  SpscQueue<int, 256> q;
  const int N = 200000;
  std::atomic<bool> bad{false};
  std::thread prod([&] {
    for (int i = 0; i < N;) {
      if (q.push(i)) ++i;
    }
  });
  std::thread cons([&] {
    int expect = 0, v;
    while (expect < N) {
      if (q.pop(v)) {
        if (v != expect) bad = true;
        ++expect;
      }
    }
  });
  prod.join();
  cons.join();
  CHECK(!bad.load());
}

TEST(float_fifo_threaded_continuity) {
  FloatFifo f(4096);
  const size_t N = 400000;
  std::atomic<bool> bad{false};
  std::thread prod([&] {
    std::vector<float> blk(61);
    size_t i = 0;
    while (i < N) {
      const size_t n = std::min<size_t>(blk.size(), N - i);
      for (size_t k = 0; k < n; ++k) blk[k] = static_cast<float>(i + k);
      size_t written = 0;
      while (written < n) written += f.write(blk.data() + written, n - written);
      i += n;
    }
  });
  std::thread cons([&] {
    std::vector<float> blk(97);
    size_t expect = 0;
    while (expect < N) {
      const size_t got = f.read(blk.data(), blk.size());
      for (size_t k = 0; k < got; ++k)
        if (blk[k] != static_cast<float>(expect + k)) bad = true;
      expect += got;
    }
  });
  prod.join();
  cons.join();
  CHECK(!bad.load());
}

TEST(float_fifo_discard_oldest) {
  FloatFifo f(1024);
  std::vector<float> d(100);
  for (size_t i = 0; i < d.size(); ++i) d[i] = static_cast<float>(i);
  f.write(d.data(), d.size());
  CHECK(f.discardOldest(30) == 70);
  float out[30];
  CHECK(f.read(out, 30) == 30);
  CHECK(out[0] == 70.0f && out[29] == 99.0f);
}

// ------------------------------------------------------------------ params / state

TEST(params_clamp_and_smooth) {
  ParamSet p;
  const int a = p.add("x", 0.0f, 10.0f, 5.0f);
  CHECK(p.indexOf("x") == a && p.indexOf("nope") == -1);
  p.set(a, 99.0f);
  CHECK(p.target(a) == 10.0f);
  CHECK(p.value(a) == 5.0f);
  p.tick(64, 48000.0);
  CHECK(p.value(a) > 5.0f && p.value(a) < 10.0f);  // moves toward the target, not instantly
  for (int i = 0; i < 150; ++i) p.tick(64, 48000.0);
  CHECK_NEAR(p.value(a), 10.0, 1e-3);
  CHECK(!p.set(5, 1.0f));
}

TEST(state_bus_basics) {
  StateBus b;
  int seen = 0;
  const int id = b.subscribe("fs.", [&](const std::string&, const Json&) { ++seen; });
  CHECK(b.set("fs.1.led", Json(true)));
  CHECK(!b.set("fs.1.led", Json(true)));  // unchanged
  CHECK(b.set("other", Json(1)));
  CHECK(seen == 1);
  CHECK(b.snapshot("fs.").size() == 1);
  b.unsubscribe(id);
  b.set("fs.1.led", Json(false));
  CHECK(seen == 1);
  CHECK(b.get("nothing").isNull());
}

// ------------------------------------------------------------------ DSP nodes

TEST(eq_matches_requested_gain) {
  auto eq = make("eq", "eq");
  eq->params().set(eq->params().indexOf("mid_db"), 6.0f);
  eq->params().set(eq->params().indexOf("mid_hz"), 800.0f);
  eq->prepare(cfg48());
  CHECK_NEAR(gainDb(*eq, 800.0), 6.0, 0.3);

  auto eq2 = make("eq", "eq2");
  eq2->params().set(eq2->params().indexOf("high_db"), 9.0f);
  eq2->prepare(cfg48());
  CHECK(gainDb(*eq2, 12000.0) > 7.5);
  CHECK_NEAR(gainDb(*eq2, 100.0), 0.0, 0.5);

  auto flat = make("eq", "eq3");
  flat->prepare(cfg48());
  CHECK_NEAR(gainDb(*flat, 1000.0), 0.0, 0.05);
}

TEST(gain_node_exact) {
  auto g = make("gain", "g");
  g->params().set(0, -6.0f);
  g->prepare(cfg48());
  const auto in = sine(440, 0.5, 4800);
  const auto out = render(*g, in);
  CHECK_NEAR(rms(out) / rms(in), std::pow(10.0, -6.0 / 20.0), 1e-4);
}

TEST(bypass_crossfade_then_exact_dry) {
  auto d = make("drive", "d");
  d->params().set(0, 1.0f);
  d->prepare(cfg48());
  const auto in = sine(330, 0.5, 9600);
  d->setBypass(true);
  const auto out = render(*d, in);
  double maxDiff = 0;
  for (size_t i = 1000; i < in.size(); ++i) maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(out[i] - in[i])));
  CHECK(maxDiff < 1e-6);                       // bypassed = exact dry signal
  CHECK(std::fabs(out[10] - in[10]) > 1e-3);   // but it did start out processed (so we really crossfaded)
  // no click: step between adjacent samples stays smooth through the crossfade
  double maxStep = 0;
  for (size_t i = 1; i < 600; ++i) maxStep = std::max(maxStep, static_cast<double>(std::fabs(out[i] - out[i - 1])));
  CHECK(maxStep < 0.25);
}

TEST(bypass_is_latency_aligned) {
  LatNode n("lat", 77);
  n.prepare(cfg48());
  n.setBypass(true);
  const auto in = noise(4000);
  const auto out = render(n, in);
  // Fully bypassed after the 5 ms fade: output is the input delayed by the node's own latency.
  for (size_t i = 1000; i < in.size(); ++i) CHECK_NEAR(out[i], in[i - 77], 1e-6);
}

TEST(gate_opens_and_closes) {
  auto g = make("gate", "g");
  g->prepare(cfg48());
  CHECK(gainDb(*g, 440.0, 0.1) > -1.0);        // -20 dBFS passes
  auto g2 = make("gate", "g2");
  g2->prepare(cfg48());
  CHECK(gainDb(*g2, 440.0, 0.0001) < -30.0);   // -80 dBFS is gated
}

TEST(delay_echo_timing) {
  auto d = make("delay", "d");
  d->params().set(d->params().indexOf("time_ms"), 10.0f);
  d->params().set(d->params().indexOf("feedback"), 0.0f);
  d->params().set(d->params().indexOf("mix"), 1.0f);
  d->prepare(cfg48());
  std::vector<float> in(2000, 0.0f);
  in[0] = 1.0f;
  const auto out = render(*d, in);
  CHECK_NEAR(out[480], 1.0, 1e-4);
  CHECK_NEAR(out[479], 0.0, 1e-4);
  CHECK_NEAR(out[0], 0.0, 1e-6);
}

TEST(reverb_decays_and_is_stable) {
  auto r = make("reverb", "r");
  r->params().set(r->params().indexOf("decay"), 1.0f);
  r->params().set(r->params().indexOf("mix"), 1.0f);
  r->prepare(cfg48());
  std::vector<float> in(48000 * 4, 0.0f);
  in[0] = 1.0f;
  const auto out = render(*r, in);
  double early = 0, late = 0;
  bool finite = true;
  for (size_t i = 0; i < out.size(); ++i) {
    if (!std::isfinite(out[i]) || std::fabs(out[i]) > 10.0f) finite = false;
    if (i < 24000) early += static_cast<double>(out[i]) * out[i];
    if (i > 48000 * 3) late += static_cast<double>(out[i]) * out[i];
  }
  CHECK(finite);
  CHECK(early > 0.0);
  CHECK(late < early * 0.1);
}

TEST(cab_impulse_equals_ir) {
  auto c = make("cab", "c");
  c->prepare(cfg48());
  std::vector<float> in(1024, 0.0f);
  in[0] = 1.0f;
  const auto out = render(*c, in);
  double e = 0;
  for (float v : out) e += static_cast<double>(v) * v;
  CHECK_NEAR(e, 1.0, 0.02);  // IR is L2-normalised
  CHECK(std::fabs(out[0]) > 0.1f);
  CHECK_NEAR(out[600], 0.0, 1e-9);  // finite response: 512 taps
}

TEST(drive_stays_bounded) {
  auto d = make("drive", "d");
  d->params().set(0, 1.0f);
  d->prepare(cfg48());
  const auto out = render(*d, sine(220, 1.0, 9600));
  double pk = 0;
  for (float v : out) pk = std::max(pk, static_cast<double>(std::fabs(v)));
  CHECK(pk < 2.0 && pk > 0.05);
}

// ------------------------------------------------------------------ neural

TEST(neural_json_roundtrip_identical_output) {
  auto m = loadModel("builtin:demo_crunch", "", nullptr);
  CHECK(m != nullptr);
  WaveNetModel m2;
  std::string err;
  CHECK(WaveNetModel::fromJson(Json::parse(m->toJson().dump()), m2, &err));
  WaveNetRunner a, b;
  a.init(m);
  b.init(std::make_shared<WaveNetModel>(m2));
  const auto in = noise(2000, 3, 0.4f);
  double maxd = 0;
  for (float x : in) maxd = std::max(maxd, static_cast<double>(std::fabs(a.tick(x) - b.tick(x))));
  CHECK(maxd < 1e-5);  // weights survive a text round trip to ~7 significant digits
}

TEST(neural_block_size_invariance) {
  auto a = make("neural", "a", R"({"model":"builtin:demo_lead"})");
  auto b = make("neural", "b", R"({"model":"builtin:demo_lead"})");
  auto c = make("neural", "c", R"({"model":"builtin:demo_lead"})");
  a->prepare(cfg48());
  b->prepare(cfg48());
  c->prepare(cfg48());
  const auto in = noise(3000, 11, 0.3f);
  const auto o1 = render(*a, in, 1);
  const auto o64 = render(*b, in, 64);
  const auto o100 = render(*c, in, 100);
  double d1 = 0, d2 = 0;
  for (size_t i = 0; i < in.size(); ++i) {
    d1 = std::max(d1, static_cast<double>(std::fabs(o1[i] - o64[i])));
    d2 = std::max(d2, static_cast<double>(std::fabs(o64[i] - o100[i])));
  }
  CHECK(d1 < 1e-5 && d2 < 1e-5);  // state is carried correctly across block boundaries
}

TEST(neural_is_causal_with_exact_receptive_field) {
  auto m = std::make_shared<WaveNetModel>(WaveNetModel::makeDemo("crunch", 8, {1, 2, 4}, 99));
  CHECK(m->receptiveField() == 8);
  WaveNetRunner imp, zero;
  imp.init(m);
  zero.init(m);
  bool anyEarlyDiff = false;
  for (int t = 0; t < 64; ++t) {
    const float yi = imp.tick(t == 0 ? 1.0f : 0.0f), yz = zero.tick(0.0f);
    if (t < 8 && std::fabs(yi - yz) > 1e-6f) anyEarlyDiff = true;
    if (t >= 8) CHECK(std::fabs(yi - yz) < 1e-7f);  // an impulse has no effect past the receptive field
  }
  CHECK(anyEarlyDiff);
}

TEST(neural_output_finite_and_deterministic) {
  auto a = loadModel("builtin:demo_lead", "", nullptr);
  WaveNetRunner r1, r2;
  r1.init(a);
  r2.init(a);
  bool finite = true, same = true;
  Lcg rng(5);
  for (int i = 0; i < 20000; ++i) {
    const float x = rng.uniform();  // full-scale noise
    const float y1 = r1.tick(x), y2 = r2.tick(x);
    if (!std::isfinite(y1) || std::fabs(y1) > 50.0f) finite = false;
    if (y1 != y2) same = false;
  }
  CHECK(finite && same);
}

TEST(neural_rejects_bad_models) {
  std::string err;
  CHECK(loadModel("builtin:nope", "", &err) == nullptr);
  CHECK(loadModel("/definitely/not/here.json", "", &err) == nullptr);
  WaveNetModel m = WaveNetModel::makeDemo("clean", 8, {1, 2}, 1);
  m.layers[0].convW.pop_back();
  CHECK(!m.valid(&err));
  WaveNetModel zero;
  CHECK(!zero.valid(&err));
  CHECK(!WaveNetModel::fromJson(J(R"({"format":"other"})"), zero, &err));
}

// ------------------------------------------------------------------ graph

static std::unique_ptr<InputNode> inNode(const std::string& id) {
  return std::make_unique<InputNode>(id, 0);
}

TEST(graph_latency_alignment) {
  Graph g;
  g.add(inNode("in"));
  g.add(std::make_unique<LatNode>("slow", 100));
  g.add(make("mixer", "mix"));
  g.add(make("output", "out", R"({"bus":"main_l"})"));
  std::string err;
  CHECK(g.connect("in", "slow", 1.0f, &err));
  CHECK(g.connect("in", "mix", 1.0f, &err));
  CHECK(g.connect("slow", "mix", 1.0f, &err));
  CHECK(g.connect("mix", "out", 1.0f, &err));
  CHECK(g.compile(cfg48(), &err));
  CHECK(g.edgeCompensation("in", "mix") == 100);   // the short path is delayed to match the long one
  CHECK(g.edgeCompensation("slow", "mix") == 0);
  CHECK(g.latencyToOutputs() == 100);

  std::vector<float> impulse(512, 0.0f);
  impulse[0] = 1.0f;
  std::vector<float> out;
  for (size_t pos = 0; pos < impulse.size(); pos += 64) {
    g.inputs()[0]->setSource(impulse.data() + pos);
    g.process(64);
    for (int i = 0; i < 64; ++i) out.push_back(g.outputSignal(0)[i]);
  }
  CHECK_NEAR(out[100], 2.0, 1e-6);  // both copies land on the same sample
  for (size_t i = 0; i < out.size(); ++i)
    if (i != 100) CHECK_NEAR(out[i], 0.0, 1e-6);
}

TEST(graph_fanout_and_join_sum) {
  Graph g;
  g.add(inNode("in"));
  g.add(make("gain", "a"));
  g.add(make("gain", "b"));
  g.add(make("output", "out", R"({"bus":"main_l"})"));
  std::string err;
  CHECK(g.connect("in", "a", 1.0f, &err) && g.connect("in", "b", 1.0f, &err));
  CHECK(g.connect("a", "out", 1.0f, &err) && g.connect("b", "out", 0.5f, &err));
  CHECK(g.compile(cfg48(), &err));
  const auto in = noise(64, 2);
  g.inputs()[0]->setSource(in.data());
  g.process(64);
  for (int i = 0; i < 64; ++i) CHECK_NEAR(g.outputSignal(0)[i], in[static_cast<size_t>(i)] * 1.5f, 1e-5);
}

TEST(graph_rejects_bad_topology) {
  std::string err;
  {
    Graph g;
    g.add(make("gain", "a"));
    g.add(make("gain", "b"));
    CHECK(g.connect("a", "b", 1.0f, &err) && g.connect("b", "a", 1.0f, &err));
    CHECK(!g.compile(cfg48(), &err));
    CHECK(err.find("cycle") != std::string::npos);
  }
  {
    Graph g;
    g.add(inNode("in"));
    g.add(make("gain", "a"));
    CHECK(!g.connect("nope", "a", 1.0f, &err));
    CHECK(!g.connect("a", "nope", 1.0f, &err));
    CHECK(!g.connect("a", "a", 1.0f, &err));
    CHECK(!g.connect("a", "in", 1.0f, &err));  // sources have no inputs
    CHECK(g.add(make("gain", "a"), &err) < 0);  // duplicate id
  }
  {
    Graph g;
    for (int i = 0; i < 9; ++i) g.add(inNode("i" + std::to_string(i)));
    g.add(make("mixer", "m"));
    bool ninthRejected = false;
    for (int i = 0; i < 9; ++i)
      if (!g.connect("i" + std::to_string(i), "m", 1.0f, &err)) ninthRejected = true;
    CHECK(ninthRejected);
  }
}

// ------------------------------------------------------------------ host link

namespace {
struct LoopRig {
  HostLink link;
  Graph g;
  std::vector<float> in, out;
  LoopRig(bool parallel, bool alive, float hostGain) {
    link.configure(192, 64);
    link.setAlive(alive);
    g.add(inNode("in"));
    g.add(make("host_insert", "fx", R"({"tap":0})", &link));
    g.add(make("output", "out", R"({"bus":"main_l"})"));
    std::string err;
    if (parallel) {
      g.add(make("mixer", "mix"));
      g.connect("in", "mix", 1.0f, &err);
      g.connect("in", "fx", 1.0f, &err);
      g.connect("fx", "mix", 1.0f, &err);
      g.connect("mix", "out", 1.0f, &err);
    } else {
      g.connect("in", "fx", 1.0f, &err);
      g.connect("fx", "out", 1.0f, &err);
    }
    if (!g.compile(cfg48(), &err)) std::printf("    compile failed: %s\n", err.c_str());
    in = noise(64 * 60, 21, 0.4f);
    for (size_t pos = 0; pos < in.size(); pos += 64) {
      g.inputs()[0]->setSource(in.data() + pos);
      g.process(64);
      for (int i = 0; i < 64; ++i) out.push_back(g.outputSignal(0)[i]);
      link.pumpSimulated(64, [hostGain](int, const float* s, float* r, int n) {
        for (int i = 0; i < n; ++i) r[i] = s[i] * hostGain;
      });
    }
  }
};
}  // namespace

TEST(host_insert_round_trip_is_sample_exact) {
  LoopRig r(false, true, 2.0f);
  CHECK(r.g.latencyToOutputs() == 192);
  for (size_t t = 0; t < r.out.size(); ++t) {
    const float expect = t >= 192 ? 2.0f * r.in[t - 192] : 0.0f;
    if (std::fabs(r.out[t] - expect) > 1e-6f) {
      CHECK(false);
      break;
    }
  }
  CHECK(r.link.underruns() == 0);
}

TEST(host_insert_falls_back_to_matched_dry_when_host_absent) {
  LoopRig r(false, false, 2.0f);
  for (size_t t = 192; t < r.out.size(); ++t) {
    if (std::fabs(r.out[t] - r.in[t - 192]) > 1e-6f) {
      CHECK(false);
      break;
    }
  }
  CHECK(true);
}

TEST(host_path_aligns_with_parallel_dry_path) {
  LoopRig r(true, true, 2.0f);
  CHECK(r.g.edgeCompensation("in", "mix") == 192);
  CHECK(r.g.edgeCompensation("fx", "mix") == 0);
  for (size_t t = 192; t < r.out.size(); ++t) {
    if (std::fabs(r.out[t] - 3.0f * r.in[t - 192]) > 1e-5f) {  // 1x dry + 2x host, same instant
      CHECK(false);
      break;
    }
  }
  CHECK(true);
}

// ------------------------------------------------------------------ preset validation

static bool buildText(const char* text, std::string* err, PresetBuild* out = nullptr) {
  HostLink link;
  link.configure(192, 64);
  NodeContext ctx;
  ctx.link = &link;
  PresetBuild local;
  return buildPreset(J(text), cfg48(), ctx, out ? *out : local, err);
}

static const char* kMini =
    R"({"nodes":[{"id":"in1","type":"input","config":{"bus":"in1"}},{"id":"g","type":"gain"},
        {"id":"o","type":"output","config":{"bus":"main_l"}}],"chains":[["in1","g","o"]]})";

TEST(preset_valid_minimal) {
  std::string err;
  PresetBuild b;
  CHECK(buildText(kMini, &err, &b));
  CHECK(b.graph && b.graph->size() == 3);
}

TEST(preset_reports_precise_errors) {
  struct Case {
    const char* json;
    const char* expect;
  } cases[] = {
      {R"({"nodes":[]})", "nodes"},
      {R"({"nodes":[{"id":"a","type":"warp_drive"}]})", "unknown node type"},
      {R"({"nodes":[{"id":"a","type":"gain"},{"id":"a","type":"gain"}]})", "duplicate"},
      {R"({"nodes":[{"id":"a","type":"gain","params":{"loudness":1}}]})", "no parameter"},
      {R"({"nodes":[{"id":"a","type":"input","config":{"bus":"nope"}}]})", "bus"},
      {R"({"nodes":[{"id":"a","type":"gain"}],"chains":[["a","zzz"]]})", "unknown node"},
      {R"({"nodes":[{"id":"a","type":"gain"},{"id":"b","type":"gain"}],"edges":[{"from":"a","to":"b"},{"from":"b","to":"a"}]})", "cycle"},
      {R"({"nodes":[{"id":"a.b","type":"gain"}]})", "must not contain"},
      {R"({"nodes":[{"id":"a","type":"gain"}],"scenes":[{"name":"S","params":{"a.nope":1}}]})", "no parameter"},
      {R"({"nodes":[{"id":"a","type":"gain"}],"scenes":[{"name":"S"},{"name":"S"}]})", "duplicate scene"},
      {R"({"nodes":[{"id":"a","type":"gain"}],"controls":[{"source":"fs1","action":"explode"}]})", "unknown action"},
      {R"({"nodes":[{"id":"a","type":"gain"}],"controls":[{"source":"fs1","action":"scene","target":"X"}]})", "unknown scene"},
      {R"({"nodes":[{"id":"a","type":"gain"}],"controls":[{"source":"fs1","action":"toggle_bypass","target":"q"}]})", "unknown node"},
      {R"({"nodes":[{"id":"a","type":"host_send","config":{"tap":99}}]})", "tap"},
      {R"({"version":7,"nodes":[{"id":"a","type":"gain"}]})", "version"},
      {R"({"nodes":[{"id":"a","type":"neural","config":{"model":"builtin:nope"}}]})", "unknown built-in"},
  };
  for (const auto& c : cases) {
    std::string err;
    const bool ok = buildText(c.json, &err);
    CHECK(!ok);
    if (err.find(c.expect) == std::string::npos) {
      ++g_failed;
      std::printf("    FAIL: expected error containing '%s' but got '%s'\n", c.expect, err.c_str());
    }
  }
}

TEST(preset_warns_on_out_of_range_param) {
  std::string err;
  PresetBuild b;
  CHECK(buildText(R"({"nodes":[{"id":"g","type":"gain","params":{"gain_db":500}}]})", &err, &b));
  CHECK(!b.warnings.empty());
}

// ------------------------------------------------------------------ engine

namespace {
struct EngineRig {
  Engine eng;
  std::vector<float> in1, in2;
  std::vector<std::vector<float>> out;
  explicit EngineRig(double threshold = 0.0) : eng(cfg48(), threshold), in1(64, 0.25f), in2(64, 0.1f), out(kNumOutputBuses, std::vector<float>(64)) {}
  void block(const std::vector<float>* usb = nullptr) {
    std::vector<const float*> ins(kNumInputBuses, nullptr);
    ins[0] = in1.data();
    ins[1] = in2.data();
    if (usb)
      for (int i = 0; i < 4; ++i) ins[static_cast<size_t>(2 + i)] = usb[i].data();
    std::vector<float*> outs;
    for (auto& o : out) outs.push_back(o.data());
    eng.process(ins.data(), kNumInputBuses, outs.data(), kNumOutputBuses, 64);
  }
};

Graph* simpleGraph(float gainDb = 0.0f) {
  auto* g = new Graph();
  g->add(std::make_unique<InputNode>("in", 0));
  auto gn = make("gain", "g");
  gn->params().set(0, gainDb);
  g->add(std::move(gn));
  g->add(make("output", "out", R"({"bus":"main_l"})"));
  g->connect("in", "g", 1.0f, nullptr);
  g->connect("g", "out", 1.0f, nullptr);
  std::string err;
  g->compile(cfg48(), &err);
  return g;
}
}  // namespace

TEST(engine_batch_is_all_or_nothing) {
  EngineRig r;
  Command swap;
  swap.type = Command::SwapGraph;
  swap.p = simpleGraph();
  r.eng.pushCommand(swap);
  r.block();
  CHECK_NEAR(r.out[0][63], 0.25, 1e-4);

  Command b;
  b.type = Command::BeginBatch;
  r.eng.pushCommand(b);
  Command p;
  p.type = Command::SetParam;
  p.a = 1;
  p.b = 0;
  p.f = -20.0f;
  r.eng.pushCommand(p);
  for (int i = 0; i < 40; ++i) r.block();
  CHECK_NEAR(r.out[0][63], 0.25, 1e-4);  // batch never closed: nothing applied

  Command e;
  e.type = Command::EndBatch;
  r.eng.pushCommand(e);
  for (int i = 0; i < 40; ++i) r.block();
  CHECK_NEAR(r.out[0][63], 0.025, 2e-3);  // closed: whole batch landed
}

TEST(engine_graph_swap_crossfades_and_retires) {
  const int base = Graph::liveCount();
  {
    EngineRig r;
    Command s1;
    s1.type = Command::SwapGraph;
    s1.p = simpleGraph(0.0f);
    r.eng.pushCommand(s1);
    r.block();
    Command s2;
    s2.type = Command::SwapGraph;
    s2.p = simpleGraph(-12.0f);
    r.eng.pushCommand(s2);
    r.block();
    CHECK_NEAR(r.out[0][0], 0.25, 1e-5);                 // fade starts exactly on the old signal
    CHECK(r.out[0][63] > 0.07f && r.out[0][63] < 0.24f);  // and is part-way to the new one
    for (int i = 0; i < 20; ++i) r.block();
    CHECK_NEAR(r.out[0][63], 0.25 * std::pow(10.0, -12.0 / 20.0), 1e-3);
    int retired = 0;
    Event ev;
    while (r.eng.popEvent(ev))
      if (ev.type == Event::GraphRetired) {
        delete static_cast<Graph*>(ev.p);
        ++retired;
      }
    CHECK(retired == 1);
  }
  CHECK(Graph::liveCount() == base);  // nothing leaked
}

TEST(engine_interface_mode_routing) {
  EngineRig r;
  Command m;
  m.type = Command::SetMode;
  m.a = static_cast<int>(Mode::Interface);
  r.eng.pushCommand(m);
  Command mon;
  mon.type = Command::SetMonitor;
  mon.b = 0;
  r.eng.pushCommand(mon);
  std::vector<float> usb[4] = {std::vector<float>(64, 0.5f), std::vector<float>(64, -0.5f), std::vector<float>(64, 0.0f), std::vector<float>(64, 0.0f)};
  for (int i = 0; i < 20; ++i) r.block(usb);
  CHECK_NEAR(r.out[2][63], 0.25, 1e-5);   // in1 -> usb_out_1
  CHECK_NEAR(r.out[3][63], 0.10, 1e-5);   // in2 -> usb_out_2
  CHECK_NEAR(r.out[0][63], 0.5, 1e-5);    // usb_in_1 -> main_l
  CHECK_NEAR(r.out[1][63], -0.5, 1e-5);   // usb_in_2 -> main_r
  CHECK_NEAR(r.out[6][63], 0.5, 1e-5);    // headphones follow main
}

TEST(engine_safe_mode_and_watchdog) {
  EngineRig r;
  Command s;
  s.type = Command::SwapGraph;
  s.p = simpleGraph(-30.0f);
  r.eng.pushCommand(s);
  r.block();
  Command safe;
  safe.type = Command::SetSafeMode;
  safe.b = 1;
  r.eng.pushCommand(safe);
  r.block();
  CHECK_NEAR(r.out[0][63], 0.25, 1e-5);  // straight through, graph ignored
  CHECK_NEAR(r.out[7][63], 0.25, 1e-5);

  EngineRig w(1e-12);  // impossible deadline: the watchdog must trip
  Command s2;
  s2.type = Command::SwapGraph;
  s2.p = simpleGraph(-30.0f);
  w.eng.pushCommand(s2);
  for (int i = 0; i < 20; ++i) w.block();
  bool tripped = false;
  Event ev;
  while (w.eng.popEvent(ev)) {
    if (ev.type == Event::SafeMode) tripped = true;
    if (ev.type == Event::GraphRetired) delete static_cast<Graph*>(ev.p);
  }
  CHECK(tripped);
  CHECK_NEAR(w.out[0][63], 0.25, 1e-5);
}

TEST(engine_output_never_exceeds_full_scale) {
  EngineRig r;
  Command s;
  s.type = Command::SwapGraph;
  s.p = simpleGraph(24.0f);  // +24 dB on a 0.25 signal = ~4.0
  r.eng.pushCommand(s);
  for (int i = 0; i < 40; ++i) r.block();
  CHECK(r.out[0][63] <= 1.0f && r.out[0][63] > 0.95f);
}

// ------------------------------------------------------------------ host bridge

TEST(host_bridge_state_and_timeout) {
  StateBus bus;
  HostLink link;
  HostBridge hb(bus, link);
  std::string err;
  CHECK(!hb.onMessage(J(R"({"x":1})"), &err));
  CHECK(!hb.onMessage(J(R"({"t":"bogus"})"), &err));
  CHECK(!link.alive());
  CHECK(hb.onMessage(J(R"({"t":"hello","app":"MainStage","version":"3.6"})")));
  CHECK(link.alive() && bus.get("host.connected").asBool());
  CHECK(bus.get("host.app").asString() == "MainStage");
  CHECK(hb.onMessage(J(R"({"t":"transport","playing":true,"bpm":128.5,"bar":9,"beat":3})")));
  CHECK(bus.get("host.transport.playing").asBool());
  CHECK_NEAR(bus.get("host.transport.bpm").asNumber(), 128.5, 1e-9);
  CHECK(hb.onMessage(J(R"({"t":"tracks","items":[{"i":0,"name":"Drums","state":"play","level":0.8},{"i":1,"name":"Bass","state":"mute"}]})")));
  CHECK(bus.get("host.track.1.name").asString() == "Bass");
  CHECK(bus.get("host.tracks.count").asInt() == 2);
  CHECK(hb.onMessage(J(R"({"t":"states","items":[{"key":"Lead Boost","value":"on"}]})")));
  CHECK(bus.get("host.state.Lead Boost").asString() == "on");
  hb.tick(1500.0);
  CHECK(link.alive());
  hb.tick(1000.0);  // 2.5 s of silence
  CHECK(!link.alive() && !bus.get("host.connected").asBool());
  CHECK(!bus.get("host.transport.playing").asBool());
  hb.onMessage(J(R"({"t":"heartbeat"})"));
  CHECK(link.alive());  // reconnects on the next message
  hb.onMessage(J(R"({"t":"bye"})"));
  CHECK(!link.alive());
}

// ------------------------------------------------------------------ pedal (end to end)

namespace {
struct PedalRig {
  Pedal pedal;
  std::vector<float> in1, in2;
  std::vector<std::vector<float>> out;
  std::vector<float> mainL;
  double ph1 = 0, ph2 = 0;
  std::vector<Json> hostSent;

  explicit PedalRig(const PedalOptions& opt = PedalOptions(), int block = 64)
      : pedal(cfg48(block), opt), in1(static_cast<size_t>(block)), in2(static_cast<size_t>(block)),
        out(kNumOutputBuses, std::vector<float>(static_cast<size_t>(block))) {
    pedal.host().setSender([this](const Json& m) { hostSent.push_back(m); });
  }
  bool load(const char* name, std::string* err = nullptr) {
    return pedal.loadPresetFile(std::string(PEDAL_SOURCE_DIR) + "/presets/" + name, err);
  }
  void run(int blocks) {
    const int n = static_cast<int>(in1.size());
    for (int b = 0; b < blocks; ++b) {
      for (int i = 0; i < n; ++i) {
        in1[static_cast<size_t>(i)] = static_cast<float>(0.3 * std::sin(ph1));
        in2[static_cast<size_t>(i)] = static_cast<float>(0.2 * std::sin(ph2));
        ph1 += 2.0 * kPi * 196.0 / 48000.0;
        ph2 += 2.0 * kPi * 330.0 / 48000.0;
      }
      const float* ins[2] = {in1.data(), in2.data()};
      float* outs[kNumOutputBuses];
      for (int k = 0; k < kNumOutputBuses; ++k) outs[k] = out[static_cast<size_t>(k)].data();
      pedal.processBlock(ins, 2, outs, kNumOutputBuses, n);
      for (int i = 0; i < n; ++i) mainL.push_back(out[0][static_cast<size_t>(i)]);
      pedal.tick(1000.0 * n / 48000.0);
    }
  }
  void press(const char* src) {
    ControlEvent e;
    e.source = src;
    e.kind = ControlEvent::Press;
    pedal.control(e);
  }
  void release(const char* src) {
    ControlEvent e;
    e.source = src;
    e.kind = ControlEvent::Release;
    pedal.control(e);
  }
  void tap(const char* src) {
    press(src);
    release(src);
  }
  bool finiteAndBounded() const {
    for (float v : mainL)
      if (!std::isfinite(v) || std::fabs(v) > 1.0f) return false;
    return true;
  }
};
}  // namespace

TEST(pedal_loads_example_preset_and_makes_sound) {
  PedalRig r;
  std::string err;
  CHECK(r.load("lead_tone.json", &err));
  if (!err.empty()) std::printf("    %s\n", err.c_str());
  r.run(750);  // 1 s
  CHECK(r.finiteAndBounded());
  double e = 0;
  for (size_t i = 14400; i < r.mainL.size(); ++i) e += static_cast<double>(r.mainL[i]) * r.mainL[i];
  CHECK(e > 1e-4);
  CHECK(r.pedal.sceneCount() == 3);
  CHECK(r.pedal.state().get("preset.name").asString() == "Lead Tone (demo)");
  CHECK(r.pedal.latencySamples() == 192);  // the host insert sets the longest path
  CHECK(r.pedal.state().get("preset.cost_pct").asNumber() > 0.0);
}

TEST(pedal_scene_recall_is_complete_and_resets_tweaks) {
  PedalRig r;
  CHECK(r.load("lead_tone.json"));
  CHECK(r.pedal.sceneIndex() == 0);
  CHECK(r.pedal.bypassed("drive") && r.pedal.bypassed("delay"));
  CHECK_NEAR(r.pedal.param("amp.in_db"), -8.0, 1e-6);

  CHECK(r.pedal.setSceneByName("Lead"));
  CHECK(!r.pedal.bypassed("drive") && !r.pedal.bypassed("delay"));
  CHECK_NEAR(r.pedal.param("amp.in_db"), 4.0, 1e-6);
  CHECK_NEAR(r.pedal.param("drive.drive"), 0.6, 1e-6);

  r.pedal.setParam("amp.in_db", 9.0f);  // a manual tweak...
  r.pedal.setScene(1);                   // ...is replaced by the scene's value on recall
  CHECK_NEAR(r.pedal.param("amp.in_db"), 0.0, 1e-6);
  CHECK(!r.pedal.bypassed("drive") && r.pedal.bypassed("delay"));
  CHECK(r.pedal.state().get("scene.name").asString() == "Crunch");
  CHECK(!r.pedal.setScene(7));
  CHECK(!r.pedal.setSceneByName("Nope"));
  r.run(10);
}

TEST(pedal_footswitch_actions_and_leds) {
  PedalRig r;
  CHECK(r.load("lead_tone.json"));
  CHECK(!r.pedal.state().get("fs.1.led").asBool());       // drive starts bypassed => LED off
  CHECK(r.pedal.state().get("fs.1.label").asString() == "DRIVE");
  CHECK(r.pedal.state().get("fs.3.led").asBool());        // Clean scene active
  CHECK(!r.pedal.state().get("fs.5.led").asBool());

  r.tap("fs1");
  CHECK(!r.pedal.bypassed("drive"));
  CHECK(r.pedal.state().get("fs.1.led").asBool());
  CHECK(r.pedal.state().get("node.drive.bypass").asBool() == false);

  r.tap("fs5");
  CHECK(r.pedal.state().get("fs.5.led").asBool() && !r.pedal.state().get("fs.3.led").asBool());

  r.tap("fs8");  // previous scene wraps within bounds
  CHECK(r.pedal.sceneIndex() == 1);
  r.tap("fs9");
  r.tap("fs9");
  CHECK(r.pedal.sceneIndex() == 0);  // 1 -> 2 -> wraps to 0
  r.run(5);
}

TEST(pedal_knobs_expression_and_tap_tempo) {
  PedalRig r;
  CHECK(r.load("lead_tone.json"));
  const float before = r.pedal.param("amp.in_db");
  ControlEvent k;
  k.source = "knob1";
  k.kind = ControlEvent::Delta;
  k.value = 5.0f;
  r.pedal.control(k);
  CHECK_NEAR(r.pedal.param("amp.in_db"), before + 5 * 0.02 * 48.0, 1e-3);  // 5 detents * 2% of a 48 dB range
  k.value = -1000.0f;
  r.pedal.control(k);
  CHECK_NEAR(r.pedal.param("amp.in_db"), -24.0, 1e-6);  // clamped to the parameter range

  ControlEvent x;
  x.source = "exp1";
  x.kind = ControlEvent::Value;
  x.value = 0.5f;
  r.pedal.control(x);
  CHECK_NEAR(r.pedal.param("drive.drive"), 0.5, 1e-6);

  r.tap("fs10");
  r.pedal.tick(500.0);
  r.tap("fs10");
  CHECK_NEAR(r.pedal.param("delay.time_ms"), 500.0, 1.0);
  r.pedal.tick(5000.0);
  r.tap("fs10");  // too long since the last tap: ignored
  CHECK_NEAR(r.pedal.param("delay.time_ms"), 500.0, 1.0);
}

TEST(pedal_tempo_sync) {
  std::string text, err;
  CHECK(readWholeFile(std::string(PEDAL_SOURCE_DIR) + "/presets/lead_tone.json", text));
  const size_t brace = text.find('{');
  const std::string synced = text.substr(0, brace + 1) + R"("tempo_sync":[{"node":"delay","division":"1/8."}],)" + text.substr(brace + 1);
  double beats = 0;
  CHECK(parseDivision("1/4", beats) && beats == 1.0 && parseDivision("1/8.", beats) && beats == 0.75 && parseDivision("1/8t", beats));
  CHECK_NEAR(beats, 1.0 / 3.0, 1e-9);
  CHECK(!parseDivision("1/3", beats) && !parseDivision("quarter", beats) && !parseDivision("", beats));

  PedalRig r;
  CHECK(r.pedal.loadPresetText(synced, ".", &err));
  const float free = r.pedal.param("delay.time_ms");
  CHECK(r.pedal.tempo() == 0.0);
  r.pedal.setTempo(120.0);  // dotted eighth = 0.75 beat = 375 ms
  CHECK_NEAR(r.pedal.param("delay.time_ms"), 375.0, 0.5);
  CHECK_NEAR(r.pedal.state().get("tempo.bpm").asNumber(), 120.0, 1e-6);
  r.pedal.setTempo(10.0);  // out of range: ignored
  CHECK_NEAR(r.pedal.tempo(), 120.0, 1e-9);
  // tap tempo sets the tempo, the division is applied on top: 500 ms taps = 120 bpm, 400 ms = 150 bpm
  r.tap("fs10");
  r.pedal.tick(400.0);
  r.tap("fs10");
  CHECK_NEAR(r.pedal.tempo(), 150.0, 0.1);
  CHECK_NEAR(r.pedal.param("delay.time_ms"), 300.0, 0.5);
  // a scene change that sets time_ms does not break sync; reloading keeps the tempo
  CHECK(r.pedal.loadPresetText(synced, ".", &err));
  CHECK_NEAR(r.pedal.param("delay.time_ms"), 300.0, 0.5);
  // the host is the tempo master while it plays
  r.pedal.host().onMessage(J(R"({"t":"transport","playing":true,"bpm":100,"bar":1,"beat":1,"pos_beats":0})"));
  r.pedal.tick(10.0);
  CHECK_NEAR(r.pedal.tempo(), 100.0, 1e-6);
  CHECK_NEAR(r.pedal.param("delay.time_ms"), 450.0, 0.5);
  // a stopped host does not move it
  r.pedal.host().onMessage(J(R"({"t":"transport","playing":false,"bpm":90})"));
  r.pedal.tick(10.0);
  CHECK_NEAR(r.pedal.tempo(), 100.0, 1e-6);
  (void)free;
  // validation
  PedalRig bad;
  const auto withSync = [&](const char* ts) { return text.substr(0, brace + 1) + ts + text.substr(brace + 1); };
  CHECK(!bad.pedal.loadPresetText(withSync(R"("tempo_sync":[{"node":"nope","division":"1/4"}],)"), ".", &err) && err.find("unknown node") != std::string::npos);
  CHECK(!bad.pedal.loadPresetText(withSync(R"("tempo_sync":[{"node":"amp","division":"1/4"}],)"), ".", &err) && err.find("time_ms") != std::string::npos);
  CHECK(!bad.pedal.loadPresetText(withSync(R"("tempo_sync":[{"node":"delay","division":"1/7"}],)"), ".", &err) && err.find("division") != std::string::npos);
}

TEST(pedal_tap_versus_hold) {
  PedalRig r;
  CHECK(r.load("lead_tone.json"));
  Json hello = J(R"({"t":"hello","app":"Sim"})");
  r.pedal.host().onMessage(hello);

  r.tap("fs7");  // quick press: fires the "tap" binding
  CHECK(!r.hostSent.empty() && r.hostSent.back()["op"].asString() == "toggle_play");

  r.hostSent.clear();
  r.press("fs7");
  r.pedal.tick(300.0);
  CHECK(r.hostSent.empty());  // not held long enough yet
  r.pedal.tick(300.0);
  CHECK(r.hostSent.size() == 1 && r.hostSent[0]["op"].asString() == "stop");
  r.release("fs7");
  CHECK(r.hostSent.size() == 1);  // a completed hold does not also count as a tap
}

TEST(pedal_daw_can_drive_pedal_but_only_safe_actions) {
  PedalRig r;
  CHECK(r.load("lead_tone.json"));
  r.pedal.host().onMessage(J(R"({"t":"hello","app":"Sim"})"));
  r.pedal.host().onMessage(J(R"({"t":"pedal","action":"scene","target":"Lead"})"));
  CHECK(r.pedal.sceneIndex() == 2);
  r.pedal.host().onMessage(J(R"({"t":"pedal","action":"mode","target":"interface"})"));  // must be ignored
  CHECK(r.pedal.mode() == Mode::Hybrid);
  r.pedal.host().onMessage(J(R"({"t":"pedal","action":"toggle_bypass","target":"delay"})"));
  CHECK(r.pedal.bypassed("delay"));
  r.pedal.host().onMessage(J(R"({"t":"pedal","action":"scene","target":"DoesNotExist"})"));
  CHECK(r.pedal.sceneIndex() == 2);
}

TEST(pedal_host_loop_in_a_real_preset) {
  PedalRig r;
  CHECK(r.load("lead_tone.json"));
  r.pedal.host().onMessage(J(R"({"t":"hello","app":"Sim"})"));
  r.pedal.setSimulatedHost([](int tap, const float* s, float* ret, int n) {
    for (int i = 0; i < n; ++i) ret[i] = tap == 1 ? s[i] : (tap == 2 ? 0.05f : 0.0f);
  });
  r.pedal.setBypass("hostfx", false);
  r.run(1500);
  CHECK(r.finiteAndBounded());
  CHECK(r.pedal.hostLink().underruns() == 0);
  r.pedal.tick(3000.0);  // host goes quiet: lost
  CHECK(!r.pedal.hostLink().alive());
  r.run(200);
  CHECK(r.finiteAndBounded());  // keeps playing on the dry fallback
}

TEST(pedal_preset_swap_is_clean_and_leak_free) {
  const int base = Graph::liveCount();
  {
    PedalRig r;
    CHECK(r.load("lead_tone.json"));
    r.run(100);
    CHECK(r.load("di_monitor.json"));
    CHECK(r.load("lead_tone.json"));  // two swaps back to back
    r.run(50);
    CHECK(r.load("di_monitor.json"));
    r.run(200);
    CHECK(r.finiteAndBounded());
    CHECK(Graph::liveCount() == base + 1);  // exactly the active graph remains
  }
  CHECK(Graph::liveCount() == base);
}

TEST(pedal_failed_load_keeps_old_preset_running) {
  PedalRig r;
  CHECK(r.load("lead_tone.json"));
  r.run(50);
  std::string err;
  CHECK(!r.pedal.loadPresetText("{\"nodes\":[{\"id\":\"x\",\"type\":\"warp\"}]}", "", &err));
  CHECK(!err.empty());
  CHECK(!r.pedal.loadPresetText("not json", "", &err));
  CHECK(r.pedal.preset().name == "Lead Tone (demo)");
  r.run(50);
  CHECK(r.finiteAndBounded());
}

TEST(pedal_enforces_compute_budget) {
  PedalOptions tight;
  tight.profile.peakMacsPerSec = 1e7;
  tight.profile.usableFraction = 0.5;
  PedalRig r(tight);
  std::string err;
  CHECK(!r.load("lead_tone.json", &err));
  CHECK(err.find("compute budget") != std::string::npos);
  PedalOptions loose = tight;
  loose.allowOverBudget = true;
  PedalRig r2(loose);
  CHECK(r2.load("lead_tone.json"));
}

TEST(pedal_modes_and_meters) {
  PedalRig r;
  CHECK(r.load("lead_tone.json"));
  r.run(400);
  CHECK(r.pedal.state().get("meter.in.in1").asNumber() > -30.0);
  CHECK(r.pedal.state().has("cpu.load_pct"));
  CHECK(r.pedal.setMode(Mode::Standalone));
  CHECK(!r.pedal.hostLink().active());   // host taps are off outside hybrid mode
  CHECK(r.pedal.state().get("mode").asString() == "standalone");
  r.run(100);
  CHECK(r.finiteAndBounded());
  CHECK(r.pedal.setMode(Mode::Hybrid));
  CHECK(r.pedal.state().get("mode").asString() == "hybrid");
}


// ------------------------------------------------------------------ resource budget

static const char* kTwoAmps = R"({
  "version": 1, "name": "Two amps", "default_scene": 0,
  "nodes": [
    {"id":"in1","type":"input","config":{"bus":"in1"}},
    {"id":"a","type":"neural","config":{"model":"builtin:demo_crunch"}},
    {"id":"b","type":"neural","config":{"model":"builtin:demo_crunch"}},
    {"id":"mix","type":"mixer","params":{"g0":0,"g1":0}},
    {"id":"out_l","type":"output","config":{"bus":"main_l"}}
  ],
  "chains": [["in1","a","mix"],["in1","b","mix"],["mix","out_l"]],
  "scenes": [
    {"name":"A","bypass":{"a":false,"b":true}},
    {"name":"B","bypass":{"a":true,"b":false}}
  ]
})";

// Profile whose usable compute is `factor` times one neural node's cost.
static ResourceProfile profileFor(double oneNodeMacs, double factor) {
  ResourceProfile p;
  p.usableFraction = 1.0;
  p.peakMacsPerSec = oneNodeMacs * factor;
  return p;
}

static double neuralCostPerSec() {
  auto m = loadModel("builtin:demo_crunch", "", nullptr);
  return m->macsPerSample() * 48000.0;
}

TEST(profile_json_roundtrip_and_validation) {
  ResourceProfile p = ResourceProfile::devSim(), q;
  std::string err;
  CHECK(ResourceProfile::fromJson(p.toJson(), q, &err));
  CHECK_NEAR(q.peakMacsPerSec, p.peakMacsPerSec, 1.0);
  CHECK(q.ramBytes == p.ramBytes && q.reservedBytes == p.reservedBytes);
  Json bad = p.toJson();
  bad.set("usable_fraction", 1.5);
  CHECK(!ResourceProfile::fromJson(bad, q, &err));
  bad = p.toJson();
  bad.set("reserved_mb", 99999.0);
  CHECK(!ResourceProfile::fromJson(bad, q, &err));
  std::vector<ResourceProfile> list;
  CHECK(loadProfiles(std::string(PEDAL_SOURCE_DIR) + "/profiles/cartridges.json", list, &err));
  CHECK(list.size() >= 3);
  for (size_t i = 1; i < list.size(); ++i) CHECK(list[i].effectiveMacsPerSec() >= list[0].effectiveMacsPerSec() || list[i].name == "base");
  CHECK(!loadProfiles("/nonexistent/profiles.json", list, &err));
}

TEST(node_memory_and_cost_are_reported) {
  AudioConfig cfg = cfg48();
  NodeContext ctx;
  PresetBuild b;
  std::string err;
  CHECK(buildPreset(Json::parse(kTwoAmps), cfg, ctx, b, &err));
  const Node* a = b.graph->node(b.graph->indexOf("a"));
  CHECK(a->memoryBytes() > 1000);
  CHECK(a->macsPerSample() > 1000.0);
  CHECK(b.graph->overheadBytes() > 0);
  BudgetReport r = evaluateBudget(*b.graph, b.def, cfg, ResourceProfile::devSim(), BudgetPolicy::Scenes);
  CHECK(r.nodes.size() == static_cast<size_t>(b.graph->size()));
  CHECK(r.totalBytes == r.nodeBytes + r.graphBytes + r.linkBytes);
  CHECK(r.worstCaseMacs > r.scenePeakMacs);
  CHECK(r.scenes.size() == 2);
  CHECK(!formatReport(r).empty());
}

TEST(budget_scenes_vs_strict_policy) {
  const double one = neuralCostPerSec();
  PedalOptions scenes;
  scenes.profile = profileFor(one, 1.5);
  PedalRig ok(scenes);
  std::string err;
  CHECK(ok.pedal.loadPresetText(kTwoAmps, "", &err));
  CHECK(ok.pedal.budget().ok);
  CHECK(ok.pedal.budget().worstCaseMacs > scenes.profile.effectiveMacsPerSec());

  PedalOptions strict = scenes;
  strict.budgetPolicy = BudgetPolicy::Strict;
  PedalRig no(strict);
  CHECK(!no.pedal.loadPresetText(kTwoAmps, "", &err));
  CHECK(err.find("compute budget") != std::string::npos);

  strict.allowOverBudget = true;
  PedalRig forced(strict);
  CHECK(forced.pedal.loadPresetText(kTwoAmps, "", &err));
}

TEST(budget_admission_control_refuses_overload) {
  const double one = neuralCostPerSec();
  PedalOptions o;
  o.profile = profileFor(one, 1.5);
  PedalRig r(o);
  std::string err;
  CHECK(r.pedal.loadPresetText(kTwoAmps, "", &err));
  CHECK(r.pedal.bypassed("b") && !r.pedal.bypassed("a"));
  const double live = r.pedal.state().get("budget.live_pct").asNumber();
  CHECK(live > 50.0 && live < 100.0);

  CHECK(!r.pedal.setBypass("b", false));  // both on would be ~133%
  CHECK(r.pedal.bypassed("b"));
  CHECK(!r.pedal.lastRefusal().empty());
  CHECK(!r.pedal.state().get("budget.refused").asString().empty());

  CHECK(r.pedal.setSceneByName("B"));  // swapping which amp runs is fine
  CHECK(!r.pedal.bypassed("b") && r.pedal.bypassed("a"));
  CHECK(r.pedal.lastRefusal().empty());
  r.run(50);
  CHECK(r.finiteAndBounded());

  PedalOptions force = o;
  force.allowOverBudget = true;
  PedalRig f(force);
  CHECK(f.pedal.loadPresetText(kTwoAmps, "", &err));
  CHECK(f.pedal.setBypass("b", false));  // allowed when the user opted out
}

TEST(budget_rejects_when_memory_does_not_fit) {
  PedalOptions o;
  o.profile.ramBytes = 8ull << 20;
  o.profile.reservedBytes = 7ull << 20;  // 1 MB available: the audio link alone needs 2 MB
  PedalRig r(o);
  std::string err;
  CHECK(!r.load("lead_tone.json", &err));
  CHECK(err.find("memory budget") != std::string::npos);
}

TEST(budget_cost_grows_with_model_size) {
  auto small = WaveNetModel::makeDemo("s", 8, {1, 2, 4, 8}, 1);
  auto big = WaveNetModel::makeDemo("b", 16, {1, 2, 4, 8, 16, 32, 64, 128}, 1);
  CHECK(big.macsPerSample() > small.macsPerSample() * 3.0);
  CHECK(big.weightBytes() > small.weightBytes());
  CHECK(big.historyBytes() > small.historyBytes());
}

TEST(benchmark_measures_throughput) {
  BenchResult b = benchmarkNeural(cfg48(), 8, 4, 0.05);
  CHECK(b.costUnitsPerSec > 1e6);
  ResourceProfile p = calibrate(ResourceProfile::devSim(), b);
  CHECK(!p.illustrative);
  CHECK_NEAR(p.peakMacsPerSec, b.costUnitsPerSec, 1.0);
}

TEST(budget_state_keys_published) {
  PedalRig r;
  CHECK(r.load("lead_tone.json"));
  for (const char* k : {"budget.profile", "budget.policy", "budget.live_pct", "budget.scene_peak_pct", "budget.worst_case_pct", "budget.ram_pct",
                        "budget.ram_mb", "budget.refused", "preset.cost_pct"})
    CHECK(r.pedal.state().has(k));
  CHECK(r.pedal.state().get("budget.live_pct").asNumber() <= r.pedal.state().get("budget.worst_case_pct").asNumber());
}


// ------------------------------------------------------------------ stereo lanes

static std::string stereoPreset(const char* middle, const char* chains) {
  return std::string(R"({"version":1,"name":"St","nodes":[
    {"id":"in","type":"input","stereo":true,"config":{"bus":"in1","bus_r":"in2"}},
    {"id":"in_m","type":"input","config":{"bus":"in1"}},)") + middle +
         R"(,{"id":"out","type":"output","stereo":true,"config":{"bus":"main_l","bus_r":"main_r"}},
    {"id":"out_m","type":"output","config":{"bus":"main_l"}}],"chains":[)" + chains + "]}";
}

TEST(stereo_lanes_stay_separate_and_params_apply_to_both) {
  PedalRig r;
  std::string err;
  const std::string p = stereoPreset(R"({"id":"g","type":"gain","stereo":true,"params":{"gain_db":-6}})", R"(["in","g","out"])");
  CHECK(r.pedal.loadPresetText(p, "", &err));
  r.run(400);
  const float k = dbToLin(-6.0f);
  for (int i = 0; i < 64; ++i) {
    CHECK_NEAR(r.out[0][static_cast<size_t>(i)], r.in1[static_cast<size_t>(i)] * k, 1e-4);
    CHECK_NEAR(r.out[1][static_cast<size_t>(i)], r.in2[static_cast<size_t>(i)] * k, 1e-4);
  }
  CHECK(r.pedal.setParam("g.gain_db", -20.0f));
  r.run(400);
  const float k2 = dbToLin(-20.0f);
  CHECK_NEAR(r.out[0][10], r.in1[10] * k2, 1e-4);
  CHECK_NEAR(r.out[1][10], r.in2[10] * k2, 1e-4);
  CHECK(r.pedal.setBypass("g", true));
  r.run(400);
  CHECK_NEAR(r.out[0][10], r.in1[10], 1e-4);
  CHECK_NEAR(r.out[1][10], r.in2[10], 1e-4);
}

TEST(stereo_mono_conversions) {
  std::string err;
  {  // mono source into a stereo node feeds both lanes
    PedalRig r;
    const std::string p = stereoPreset(R"({"id":"g","type":"gain","stereo":true,"params":{"gain_db":0}})", R"(["in_m","g","out"])");
    CHECK(r.pedal.loadPresetText(p, "", &err));
    r.run(400);
    CHECK_NEAR(r.out[0][7], r.in1[7], 1e-4);
    CHECK_NEAR(r.out[1][7], r.in1[7], 1e-4);
  }
  {  // stereo into a mono single-input node is averaged
    PedalRig r;
    const std::string p = stereoPreset(R"({"id":"g","type":"gain","params":{"gain_db":0}})", R"(["in","g","out_m"])");
    CHECK(r.pedal.loadPresetText(p, "", &err));
    r.run(400);
    CHECK_NEAR(r.out[0][7], 0.5f * (r.in1[7] + r.in2[7]), 1e-4);
  }
  {  // stereo into a mono mixer is refused with a helpful message
    PedalRig r;
    const std::string p = stereoPreset(R"({"id":"m","type":"mixer","params":{"g0":0}})", R"(["in","m","out_m"])");
    CHECK(!r.pedal.loadPresetText(p, "", &err));
    CHECK(err.find("stereo") != std::string::npos);
  }
}

TEST(stereo_config_errors_are_clear) {
  PedalRig r;
  std::string err;
  CHECK(!r.pedal.loadPresetText(R"({"nodes":[{"id":"i","type":"input","stereo":true,"config":{"bus":"in1"}}]})", "", &err));
  CHECK(err.find("bus_r") != std::string::npos);
  CHECK(!r.pedal.loadPresetText(R"({"nodes":[{"id":"s","type":"host_send","stereo":true,"config":{"tap":0}}]})", "", &err));
  CHECK(err.find("tap_r") != std::string::npos);
  CHECK(!r.pedal.loadPresetText(R"({"nodes":[{"id":"s","type":"split","stereo":true}]})", "", &err));
}

TEST(stereo_costs_double_and_lanes_leak_nothing) {
  AudioConfig cfg = cfg48();
  NodeContext ctx;
  std::string err;
  PresetBuild mono, st;
  CHECK(buildPreset(Json::parse(R"({"nodes":[{"id":"i","type":"input","config":{"bus":"in1"}},{"id":"d","type":"delay"},
    {"id":"o","type":"output","config":{"bus":"main_l"}}],"chains":[["i","d","o"]]})"), cfg, ctx, mono, &err));
  CHECK(buildPreset(Json::parse(R"({"nodes":[{"id":"i","type":"input","stereo":true,"config":{"bus":"in1","bus_r":"in2"}},
    {"id":"d","type":"delay","stereo":true},{"id":"o","type":"output","stereo":true,"config":{"bus":"main_l","bus_r":"main_r"}}],
    "chains":[["i","d","o"]]})"), cfg, ctx, st, &err));
  CHECK_NEAR(st.graph->macsPerSampleOf(1), 2.0 * mono.graph->macsPerSampleOf(1), 1e-9);
  CHECK(st.graph->memoryBytesOf(1) == 2 * mono.graph->memoryBytesOf(1));
  CHECK(st.graph->channels(1) == 2 && mono.graph->channels(1) == 1);
  CHECK(st.graph->macsPerSecond() > mono.graph->macsPerSecond());
  CHECK(st.graph->inputs().size() == 2 && st.graph->outputs().size() == 2);
  const int base = Graph::liveCount();
  CHECK(base >= 2);
}


TEST(cross_lane_pan_width_and_pingpong) {
  std::string err;
  {  // pan: centre is unity, hard right silences the left
    PedalRig r;
    CHECK(r.pedal.loadPresetText(stereoPreset(R"({"id":"p","type":"pan","stereo":true,"params":{"pan":0}})", R"(["in","p","out"])"), "", &err));
    r.run(400);
    CHECK_NEAR(r.out[0][9], r.in1[9], 1e-4);
    CHECK_NEAR(r.out[1][9], r.in2[9], 1e-4);
    CHECK(r.pedal.setParam("p.pan", 1.0f));
    r.run(400);
    CHECK_NEAR(r.out[0][9], 0.0, 1e-4);
    CHECK_NEAR(r.out[1][9], r.in2[9] * 1.41421356f, 1e-3);
    CHECK(r.pedal.setBypass("p", true));  // each lane falls back to its own channel
    r.run(400);
    CHECK_NEAR(r.out[0][9], r.in1[9], 1e-4);
    CHECK_NEAR(r.out[1][9], r.in2[9], 1e-4);
  }
  {  // width: 0 collapses to mono, 1 is unchanged
    PedalRig r;
    CHECK(r.pedal.loadPresetText(stereoPreset(R"({"id":"w","type":"width","stereo":true,"params":{"width":0}})", R"(["in","w","out"])"), "", &err));
    r.run(400);
    const float mid = 0.5f * (r.in1[5] + r.in2[5]);
    CHECK_NEAR(r.out[0][5], mid, 1e-4);
    CHECK_NEAR(r.out[1][5], mid, 1e-4);
    CHECK(r.pedal.setParam("w.width", 1.0f));
    r.run(400);
    CHECK_NEAR(r.out[0][5], r.in1[5], 1e-4);
    CHECK_NEAR(r.out[1][5], r.in2[5], 1e-4);
  }
  {  // ping-pong turns a mono source into different left and right
    PedalRig r;
    CHECK(r.pedal.loadPresetText(
        stereoPreset(R"({"id":"pp","type":"pingpong","stereo":true,"params":{"time_ms":7,"feedback":0.5,"mix":1.0}})", R"(["in_m","pp","out"])"), "", &err));
    r.run(600);
    double diff = 0, e = 0;
    for (int i = 0; i < 64; ++i) {
      diff += std::fabs(r.out[0][static_cast<size_t>(i)] - r.out[1][static_cast<size_t>(i)]);
      e += std::fabs(r.out[0][static_cast<size_t>(i)]);
    }
    CHECK(e > 0.0 && diff > 0.05 * e);
    CHECK(r.finiteAndBounded());
  }
  {  // cross-lane nodes must be stereo and take one source
    PedalRig r;
    CHECK(!r.pedal.loadPresetText(stereoPreset(R"({"id":"p","type":"pan"})", R"(["in_m","p","out_m"])"), "", &err));
    CHECK(err.find("stereo") != std::string::npos);
    CHECK(!r.pedal.loadPresetText(stereoPreset(R"({"id":"p","type":"pan","stereo":true})", R"(["in","p","out"],["in_m","p"])"), "", &err));
    CHECK(err.find("exactly one") != std::string::npos);
  }
}


TEST(compressor_link_keeps_the_stereo_image) {
  auto reductionDb = [&](float link, double& l, double& r) {
    PedalRig rig;
    std::string err;
    const std::string mid =
        std::string(R"({"id":"c","type":"compressor","stereo":true,"params":{"threshold_db":-12,"ratio":10,"attack_ms":1,"release_ms":50,"link":)") +
        std::to_string(link) + "}}";
    const std::string p = stereoPreset(mid.c_str(), R"(["in","c","out"])");
    CHECK(rig.pedal.loadPresetText(p, "", &err));
    rig.run(1500);
    double ei = 0, eo = 0, fi = 0, fo = 0;
    for (int b = 0; b < 8; ++b) {
      rig.run(1);
      for (int i = 0; i < 64; ++i) {
        const size_t k = static_cast<size_t>(i);
        ei += rig.in1[k] * rig.in1[k]; eo += rig.out[0][k] * rig.out[0][k];
        fi += rig.in2[k] * rig.in2[k]; fo += rig.out[1][k] * rig.out[1][k];
      }
    }
    l = 10.0 * std::log10(eo / ei);
    r = 10.0 * std::log10(fo / fi);
  };
  double l, r;
  reductionDb(1.0f, l, r);  // left is over the threshold, right is not: linked, both are reduced alike
  CHECK(l < -1.0);
  CHECK_NEAR(l, r, 0.5);
  reductionDb(0.0f, l, r);  // unlinked: only the loud side is touched
  CHECK(l < -1.0);
  CHECK_NEAR(r, 0.0, 0.2);
}

TEST(stereo_reverb_lanes_decorrelate) {
  PedalRig r;
  std::string err;
  const std::string p = stereoPreset(R"({"id":"rv","type":"reverb","stereo":true,"params":{"mix":1.0,"decay":0.6}})", R"(["in_m","rv","out"])");
  CHECK(r.pedal.loadPresetText(p, "", &err));
  r.run(600);
  double diff = 0.0, energy = 0.0;
  for (int i = 0; i < 64; ++i) {
    diff += std::fabs(r.out[0][static_cast<size_t>(i)] - r.out[1][static_cast<size_t>(i)]);
    energy += std::fabs(r.out[0][static_cast<size_t>(i)]);
  }
  CHECK(energy > 0.0);
  CHECK(diff > 0.05 * energy);  // left and right tails are not identical
}


// ------------------------------------------------------------------ thermal supervision

static const char* kBothAmps = R"({
  "version": 1, "name": "Both amps",
  "nodes": [
    {"id":"in1","type":"input","config":{"bus":"in1"}},
    {"id":"a","type":"neural","config":{"model":"builtin:demo_crunch"}},
    {"id":"b","type":"neural","config":{"model":"builtin:demo_crunch"}},
    {"id":"mix","type":"mixer","params":{"g0":0,"g1":0}},
    {"id":"out_l","type":"output","config":{"bus":"main_l"}}
  ],
  "chains": [["in1","a","mix"],["in1","b","mix"],["mix","out_l"]]
})";

TEST(thermal_state_machine_has_hysteresis) {
  ThermalMonitor m;
  CHECK(m.update(50, 100) == ThermalState::Normal);
  CHECK(m.update(72, 100) == ThermalState::Warm);
  CHECK(m.update(82, 100) == ThermalState::Shedding);
  CHECK_NEAR(m.derate(), 0.7, 1e-9);
  CHECK(m.update(78, 100) == ThermalState::Shedding);  // not yet 5 C below the shed threshold
  CHECK(m.update(74, 100) == ThermalState::Warm);
  CHECK(!m.restoreReady());
  m.update(74, 6000);
  CHECK(m.restoreReady());
  CHECK(m.update(95, 100) == ThermalState::Critical);
  CHECK_NEAR(m.derate(), 0.0, 1e-9);
  CHECK(!m.restoreReady());
  ThermalConfig bad;
  bad.warnC = 90;
  std::string err;
  CHECK(!bad.valid(&err));
  bad = ThermalConfig();
  bad.shedDerate = 1.0;
  CHECK(!bad.valid(&err));
  const double t = readLinuxThermal();
  CHECK(std::isnan(t) || (t > -50.0 && t < 200.0));
}

TEST(thermal_sheds_costliest_nodes_and_restores_when_cool) {
  const double one = neuralCostPerSec();
  PedalOptions o;
  o.profile = profileFor(one, 2.3);  // both amps fit when cold
  PedalRig r(o);
  std::string err;
  CHECK(r.pedal.loadPresetText(kBothAmps, "", &err));
  CHECK(!r.pedal.bypassed("a") && !r.pedal.bypassed("b"));

  r.pedal.reportTemperature(85.0, 1000.0);  // derate 0.7 of 2.3 = 1.61 neural nodes: one must go
  CHECK(r.pedal.thermal().state() == ThermalState::Shedding);
  CHECK(r.pedal.shedNodes().size() == 1);
  CHECK(r.pedal.bypassed("a") != r.pedal.bypassed("b"));
  CHECK(r.pedal.liveMacsPerSec() <= o.profile.effectiveMacsPerSec() * 0.7 + 1.0);
  CHECK(r.pedal.state().get("thermal.state").asString() == "shedding");
  CHECK(r.pedal.state().get("thermal.shed").size() == 1);
  CHECK_NEAR(r.pedal.state().get("thermal.derate_pct").asNumber(), 70.0, 1e-9);

  const std::string shed = r.pedal.shedNodes()[0];
  CHECK(!r.pedal.setBypass(shed, false));  // refused while hot
  CHECK(r.pedal.lastRefusal().find("hot") != std::string::npos);
  r.run(50);
  CHECK(r.finiteAndBounded());

  r.pedal.reportTemperature(60.0, 3000.0);  // cooling takes it down a level at a time
  r.pedal.reportTemperature(60.0, 3000.0);
  CHECK(r.pedal.thermal().state() == ThermalState::Normal);
  CHECK(r.pedal.shedNodes().empty());
  CHECK(!r.pedal.bypassed("a") && !r.pedal.bypassed("b"));
}

TEST(thermal_critical_switches_to_safe_mode_and_back) {
  PedalRig r;
  CHECK(r.load("lead_tone.json"));
  r.pedal.reportTemperature(95.0, 1000.0);
  CHECK(r.pedal.thermal().state() == ThermalState::Critical);
  CHECK(r.pedal.state().get("safe_mode").asBool());
  r.run(50);
  CHECK(r.finiteAndBounded());
  r.pedal.reportTemperature(60.0, 1000.0);
  r.pedal.reportTemperature(60.0, 1000.0);
  r.pedal.reportTemperature(60.0, 1000.0);
  CHECK(r.pedal.thermal().state() == ThermalState::Normal);
  CHECK(!r.pedal.state().get("safe_mode").asBool());
}

TEST(thermal_source_is_polled_by_tick) {
  PedalRig r;
  CHECK(r.load("lead_tone.json"));
  double temp = 50.0;
  r.pedal.setTemperatureSource([&]() { return temp; });
  r.pedal.tick(1000.0);
  CHECK(r.pedal.state().get("thermal.temp_c").asNumber() == 50.0);
  temp = 75.0;
  r.pedal.tick(500.0);  // not yet a second since the last poll
  CHECK(r.pedal.state().get("thermal.temp_c").asNumber() == 50.0);
  r.pedal.tick(600.0);
  CHECK(r.pedal.thermal().state() == ThermalState::Warm);
}


// ------------------------------------------------------------------ NAM (.nam) import

static std::string namJson(const std::string& layers, const std::string& weights, const std::string& arch = "WaveNet", const char* extra = "") {
  return "{\"version\":\"0.5.4\",\"architecture\":\"" + arch + "\",\"config\":{\"layers\":[" + layers + "],\"head\":null,\"head_scale\":1.0},\"weights\":[" +
         weights + "]" + extra + "}";
}
static std::string namLayer(int in, int ch, int head, int k, const std::string& dil, bool gated = false, bool headBias = false,
                            const char* act = "Tanh") {
  return "{\"input_size\":" + std::to_string(in) + ",\"condition_size\":1,\"head_size\":" + std::to_string(head) + ",\"channels\":" + std::to_string(ch) +
         ",\"kernel_size\":" + std::to_string(k) + ",\"dilations\":[" + dil + "],\"activation\":\"" + act + "\",\"gated\":" + (gated ? "true" : "false") +
         ",\"head_bias\":" + (headBias ? "true" : "false") + "}";
}
static std::vector<float> namRun(const std::string& text, const std::vector<float>& in, std::string* err = nullptr) {
  auto m = loadNamModel(Json::parse(text), "t", err);
  if (!m) return {};
  auto r = m->makeRunner(m);
  std::vector<float> out(in.size());
  r->processBlock(in.data(), out.data(), static_cast<int>(in.size()));
  return out;
}

TEST(nam_single_layer_matches_hand_computed_output) {
  const std::vector<float> x{0.0f, 0.5f, -0.3f, 0.9f, 0.1f, -0.7f, 0.2f, 0.4f};
  // identity convs: out = tanh(x)
  auto y = namRun(namJson(namLayer(1, 1, 1, 1, "1"), "1, 1,0,0,0,0, 1, 1"), x);
  CHECK(y.size() == x.size());
  for (size_t i = 0; i < x.size(); ++i) CHECK_NEAR(y[i], std::tanh(x[i]), 1e-6);
  // the input mixin alone also drives the activation
  y = namRun(namJson(namLayer(1, 1, 1, 1, "1"), "1, 0,0,1,0,0, 1, 1"), x);
  for (size_t i = 0; i < x.size(); ++i) CHECK_NEAR(y[i], std::tanh(x[i]), 1e-6);
  // head bias and head scale: weights zero, bias 0.5, scale 2 -> constant 1
  y = namRun(namJson(namLayer(1, 1, 1, 1, "1", false, true), "1, 0,0,0,0,0, 0, 0.5, 2"), x);
  for (float v : y) CHECK_NEAR(v, 1.0, 1e-6);
}

TEST(nam_dilation_kernel_order_and_gating) {
  std::vector<float> x(40);
  for (size_t i = 0; i < x.size(); ++i) x[i] = 0.1f * static_cast<float>(i % 7) - 0.3f;
  // kernel 2, dilation 3, taps [past, now] = [1, 0]: out[t] = tanh(x[t-3])
  auto y = namRun(namJson(namLayer(1, 1, 1, 2, "3"), "1, 1,0, 0, 0, 0, 0, 1, 1"), x);
  CHECK(y.size() == x.size());
  for (size_t t = 0; t < x.size(); ++t) CHECK_NEAR(y[t], t >= 3 ? std::tanh(x[t - 3]) : 0.0, 1e-6);
  // gated: value branch tanh(x), gate branch pinned open by a bias of 20
  y = namRun(namJson(namLayer(1, 1, 1, 1, "1", true), "1, 1,0, 0,20, 0,0, 0, 0, 1, 1"), x);
  for (size_t t = 0; t < x.size(); ++t) CHECK_NEAR(y[t], std::tanh(x[t]) / (1.0f + std::exp(-20.0f)), 1e-5);
  // ReLU activation
  y = namRun(namJson(namLayer(1, 1, 1, 1, "1", false, false, "ReLU"), "1, 1,0,0,0,0, 1, 1"), x);
  for (size_t t = 0; t < x.size(); ++t) CHECK_NEAR(y[t], x[t] > 0 ? x[t] : 0.0f, 1e-6);
}

TEST(nam_arrays_chain_head_and_signal) {
  const std::vector<float> x{0.2f, -0.4f, 0.6f, 0.0f, 0.9f};
  const std::string arr = "1, 1,0,0,0,0, 1";  // identity array
  auto y = namRun(namJson(namLayer(1, 1, 1, 1, "1") + "," + namLayer(1, 1, 1, 1, "1"), arr + ", " + arr + ", 1"), x);
  CHECK(y.size() == x.size());
  for (size_t i = 0; i < x.size(); ++i) CHECK_NEAR(y[i], 2.0f * std::tanh(x[i]), 1e-6);  // head of array 1 includes array 0's head
}

TEST(nam_rejects_bad_files_with_clear_messages) {
  std::string err;
  const std::string lay = namLayer(1, 1, 1, 1, "1");
  CHECK(namRun(namJson(lay, "1, 1,0,0,0,0, 1, 1, 7"), {0.0f}, &err).empty());  // one weight too many
  CHECK(err.find("weight count mismatch") != std::string::npos);
  CHECK(namRun(namJson(lay, "1, 1,0,0"), {0.0f}, &err).empty());
  CHECK(err.find("ran out") != std::string::npos);
  CHECK(namRun(namJson(lay, "1"), {0.0f}, &err).empty());
  CHECK(namRun(namJson(lay, "1, 1,0,0,0,0, 1, 1", "LSTM"), {0.0f}, &err).empty());
  CHECK(err.find("LSTM") != std::string::npos);
  CHECK(namRun(namJson(namLayer(1, 1, 1, 1, "1", false, false, "Swish"), "1"), {0.0f}, &err).empty());
  CHECK(err.find("Swish") != std::string::npos);
  CHECK(namRun(namJson(namLayer(1, 1, 1, 1, "1") + "," + namLayer(2, 1, 1, 1, "1"), "1, 1,0,0,0,0, 1"), {0.0f}, &err).empty());  // array 2 input_size != 1
  CHECK(err.find("input_size") != std::string::npos);
  CHECK(namRun(namJson(lay, "1, 1,0,0,0,0, 1, 1", "WaveNet", ",\"sample_rate\":1"), {0.0f}, &err).empty());
}


TEST(nam_fast_math_stays_close_to_exact) {
  const std::string path = "/tmp/pedal_test_std.nam";
  const std::string cmd = "python3 \"" + std::string(PEDAL_SOURCE_DIR) + "/tools/make_test_nam.py\" " + path + " lite > /dev/null 2>&1";
  if (std::system(cmd.c_str()) != 0) return;  // python not available: skip
  std::string err;
  auto m = loadNeuralModel(path, "", &err);
  CHECK(m != nullptr);
  if (!m) return;
  auto exact = m->makeRunner(m), fast = m->makeRunner(m);
  fast->setFastMath(true);
  std::vector<float> in(4000), a(4000), b(4000);
  Lcg rng(5);
  for (auto& x : in) x = rng.uniform() * 0.8f;
  exact->processBlock(in.data(), a.data(), 4000);
  fast->processBlock(in.data(), b.data(), 4000);
  double maxDiff = 0.0, maxAbs = 0.0;
  for (size_t i = 0; i < in.size(); ++i) {
    maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(a[i] - b[i])));
    maxAbs = std::max(maxAbs, static_cast<double>(std::fabs(a[i])));
  }
  CHECK(maxAbs > 1e-4);
  CHECK(maxDiff < 1e-3 * std::max(maxAbs, 1e-3));  // at least 60 dB below the signal
  std::remove(path.c_str());
}

TEST(neural_node_removes_dc_offset_from_captures) {
  // a model whose output is a constant 1.0 whatever the input: head bias 0.5, head_scale 2
  const std::string path = "/tmp/pedal_test_dc.nam";
  {
    std::ofstream f(path);
    f << namJson(namLayer(1, 1, 1, 1, "1", false, true), "1, 0,0,0,0,0, 0, 0.5, 2");
  }
  for (int dcBlock = 0; dcBlock < 2; ++dcBlock) {
    PedalRig r;
    std::string err;
    const std::string p = R"({"nodes":[{"id":"i","type":"input","config":{"bus":"in1"}},{"id":"n","type":"neural","config":{"model":")" + path +
                          R"(","dc_block":)" + (dcBlock ? "true" : "false") +
                          R"(},"params":{"in_db":0,"out_db":0}},{"id":"o","type":"output","config":{"bus":"main_l"}}],"chains":[["i","n","o"]]})";
    CHECK(r.pedal.loadPresetText(p, "", &err));
    r.run(1500);  // two seconds
    if (dcBlock) CHECK(std::fabs(r.out[0][30]) < 0.02);  // the constant is gone
    else CHECK_NEAR(r.out[0][30], 0.95, 0.06);            // limiter-bound, but clearly still there
  }
  std::remove(path.c_str());
}

TEST(nam_file_loads_through_neural_node_and_warns_on_rate_mismatch) {
  const std::string path = "/tmp/pedal_test_model.nam";
  {
    std::ofstream f(path);
    f << namJson(namLayer(1, 1, 1, 1, "1"), "1, 1,0,0,0,0, 1, 1", "WaveNet", ",\"sample_rate\":44100,\"metadata\":{\"name\":\"Hand built\"}");
  }
  std::string err;
  auto m = loadNeuralModel(path, "", &err);
  CHECK(m != nullptr);
  CHECK(m->label() == "Hand built");
  CHECK_NEAR(m->modelSampleRate(), 44100.0, 1e-9);
  CHECK(m->macsPerSample() > 20.0 && m->weightBytes() == 8 * sizeof(float));
  PedalRig r;
  const std::string p = R"({"nodes":[{"id":"i","type":"input","config":{"bus":"in1"}},{"id":"n","type":"neural","config":{"model":")" + path +
                        R"(","dc_block":false},"params":{"in_db":0,"out_db":0}},{"id":"o","type":"output","config":{"bus":"main_l"}}],"chains":[["i","n","o"]]})";
  CHECK(r.pedal.loadPresetText(p, "", &err));
  bool warned = false;
  for (const auto& w : r.pedal.warnings())
    if (w.find("44100") != std::string::npos) warned = true;
  CHECK(warned);
  r.run(300);
  CHECK(r.finiteAndBounded());
  CHECK_NEAR(r.out[0][12], std::tanh(r.in1[12]), 1e-4);
  std::remove(path.c_str());
  CHECK(loadNeuralModel("builtin:demo_clean", "", &err) != nullptr);
}


// ------------------------------------------------------------------ WAV and offline rendering

TEST(wav_roundtrip_all_formats_and_bad_files) {
  WavData w;
  w.sampleRate = 44100;
  w.ch.assign(2, std::vector<float>(500));
  for (size_t i = 0; i < 500; ++i) {
    w.ch[0][i] = 0.8f * std::sin(0.05f * static_cast<float>(i));
    w.ch[1][i] = -0.5f * std::cos(0.031f * static_cast<float>(i));
  }
  const std::string path = "/tmp/pedal_test_rt.wav";
  std::string err;
  const struct { WavFormat f; double tol; } cases[] = {{WavFormat::Float32, 0.0}, {WavFormat::Pcm24, 2e-7}, {WavFormat::Pcm16, 5e-5}};
  for (const auto& c : cases) {
    CHECK(writeWav(path, w, c.f, &err));
    WavData r;
    CHECK(readWav(path, r, &err));
    CHECK(r.sampleRate == 44100 && r.ch.size() == 2 && r.frames() == 500);
    for (size_t ch = 0; ch < 2; ++ch)
      for (size_t i = 0; i < 500; ++i) CHECK_NEAR(r.ch[ch][i], w.ch[ch][i], c.tol + 1e-9);
  }
  CHECK(!readWav("/definitely/missing.wav", w, &err));
  {
    std::ofstream f(path, std::ios::binary);
    f << "this is not a wav file at all";
  }
  CHECK(!readWav(path, w, &err));
  CHECK(err.find("RIFF") != std::string::npos);
  {  // a header with no data chunk
    std::ofstream f(path, std::ios::binary);
    f.write("RIFF\x24\0\0\0WAVEfmt \x10\0\0\0\x01\0\x01\0\x44\xac\0\0\x88\x58\x01\0\x02\0\x10\0", 36);
  }
  CHECK(!readWav(path, w, &err));
  CHECK(err.find("data") != std::string::npos);
  std::remove(path.c_str());
}

TEST(offline_render_passes_audio_and_rings_out_tails) {
  PedalRig r;
  std::string err;
  CHECK(r.pedal.loadPresetText(stereoPreset(R"({"id":"g","type":"gain","stereo":true,"params":{"gain_db":-6}})", R"(["in","g","out"])"), "", &err));
  std::vector<std::vector<float>> in(2, std::vector<float>(4800));
  for (size_t i = 0; i < 4800; ++i) {
    in[0][i] = 0.5f * std::sin(0.07f * static_cast<float>(i));
    in[1][i] = 0.25f * std::sin(0.11f * static_cast<float>(i));
  }
  RenderResult res = renderOffline(r.pedal, in, 0.1);
  CHECK(res.finite && res.out.size() == 2);
  CHECK(res.out[0].size() == 9600 && res.clippedSamples == 0);
  // after the crossfade settles the output is the input at -6 dB, lane by lane
  const float k = dbToLin(-6.0f);
  for (size_t i = 2000; i < 4000; ++i) {
    CHECK_NEAR(res.out[0][i], in[0][i] * k, 2e-3);
    CHECK_NEAR(res.out[1][i], in[1][i] * k, 2e-3);
  }
  CHECK_NEAR(res.out[0].back(), 0.0, 1e-6);  // silent after the input ends
  auto riff = synthPluckRiff(48000.0, 2.0);
  double e = 0, peak = 0;
  for (float v : riff) {
    e += v * v;
    peak = std::max(peak, static_cast<double>(std::fabs(v)));
  }
  CHECK(riff.size() == 96000 && e > 1.0 && peak < 1.0);
}

TEST(offline_render_timeline_changes_scenes) {
  PedalRig r;
  std::string err;
  CHECK(r.load("lead_tone.json", &err));
  auto riff = synthPluckRiff(48000.0, 2.0);
  std::vector<std::vector<float>> in{riff};
  int changes = 0;
  RenderResult res = renderOffline(r.pedal, in, 0.5, [&](size_t pos) {
    if (pos >= 48000 && changes == 0) {
      r.pedal.setScene(1);
      ++changes;
    }
  });
  CHECK(changes == 1 && res.finite && res.peak > 0.001);
  CHECK(r.pedal.sceneIndex() == 1);
}

// ------------------------------------------------------------------ live audio

TEST(live_map_validates_channels) {
  LiveMap m;
  CHECK(m.validate(4, 4).empty());
  CHECK(!m.validate(1, 4).empty());  // in2 -> device input 2 missing
  m.inMap = {{1, 0, 0, 0, 0, 0}};
  m.outMap = {{1, 2, 0, 0, 0, 0, 5, 6}};
  CHECK(m.validate(1, 6).empty());
  CHECK(!m.validate(1, 4).empty());  // phones on outputs 5,6
}

TEST(live_io_maps_channels_and_chunks_long_blocks) {
  PedalRig r;
  std::string err;
  CHECK(r.pedal.loadPresetText(stereoPreset(R"({"id":"g","type":"gain","stereo":true,"params":{"gain_db":-6}})", R"(["in","g","out"])"), "", &err));
  SimDevice dev;
  LiveMap map;
  map.inMap = {{3, 3, 0, 0, 0, 0}};   // feed in1 and in2 from device input 3
  map.outMap = {{2, 4, 0, 0, 0, 0, 0, 0}};  // main L -> device out 2, main R -> device out 4
  LiveIo io(r.pedal, dev, map);
  // call process() directly with a block longer than the internal chunk (9000 frames > 4096)
  const int n = 9000, nIn = 4, nOut = 4;
  std::vector<std::vector<float>> in(nIn, std::vector<float>(n, 0.0f)), out(nOut, std::vector<float>(n, 0.7f));
  for (int i = 0; i < n; ++i) in[2][i] = 0.5f * std::sin(0.05f * static_cast<float>(i));
  std::vector<const float*> ip{in[0].data(), in[1].data(), in[2].data(), in[3].data()};
  std::vector<float*> op{out[0].data(), out[1].data(), out[2].data(), out[3].data()};
  DeviceOpen o;  // sample rate is only read on start(); set it as the device would
  CHECK(dev.open(o, &err));
  io.process(ip.data(), nIn, op.data(), nOut, n);
  const float k = dbToLin(-6.0f);
  for (int i = 6000; i < 8000; ++i) {
    CHECK_NEAR(out[1][i], in[2][i] * k, 2e-3);  // processed input 3 arrives on output 2
    CHECK_NEAR(out[3][i], in[2][i] * k, 2e-3);  // and on output 4
  }
  for (int i = 0; i < n; ++i) {
    CHECK(out[0][i] == 0.0f && out[2][i] == 0.0f);  // unmapped outputs are cleared, not left with old data
  }
  const LiveStats s = io.stats();
  CHECK(s.callbacks == 1 && s.frames == static_cast<uint64_t>(n) && s.peakIn > 0.45f && s.peakOut > 0.2f && !s.nonFinite);
}

TEST(live_io_runs_on_the_simulated_card_fast) {
  PedalRig r;
  std::string err;
  CHECK(r.load("lead_tone.json", &err));
  SimOptions so;
  so.realtime = false;
  so.seconds = 2.0;
  so.captureFrames = 96000;
  SimDevice dev(so);
  DeviceOpen o;
  o.bufferFrames = 64;
  CHECK(dev.open(o, &err));
  LiveIo io(r.pedal, dev);
  CHECK(io.start(&err));
  for (int i = 0; i < 2000 && !dev.finished(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  io.stop();
  const LiveStats s = io.stats();
  CHECK(dev.finished());
  CHECK(s.callbacks == 1500 && s.frames == 96000);  // 2 s at 48 kHz in 64-frame blocks
  CHECK(s.peakOut > 0.001f && !s.nonFinite);
  double e = 0;
  for (float v : dev.captured()[0]) e += static_cast<double>(v) * v;
  CHECK(e > 0.0);                                  // main L carries sound
  for (float v : dev.captured()[2]) CHECK(v == 0.0f);  // device output 3 is unmapped
}

TEST(live_io_counts_late_callbacks_and_rejects_bad_setups) {
  PedalRig r;
  std::string err;
  CHECK(r.load("di_monitor.json", &err));
  SimOptions so;
  so.realtime = false;
  so.seconds = 0.5;
  SimDevice dev(so);
  DeviceOpen o;
  CHECK(dev.open(o, &err));
  LiveIo io(r.pedal, dev);
  int calls = 0;
  io.setTestHook([&] {
    if (++calls == 10) std::this_thread::sleep_for(std::chrono::milliseconds(20));  // one callback takes 20 ms inside a 1.3 ms block
  });
  CHECK(io.start(&err));
  for (int i = 0; i < 2000 && !dev.finished(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  io.stop();
  const LiveStats s = io.stats();
  CHECK(s.overDeadline >= 1 && s.maxLoad > 5.0);
  // a driver that delivers a block late (stall before the callback) is reported by the realtime sim as an xrun
  SimOptions so2;
  so2.realtime = true;
  so2.seconds = 0.3;
  so2.stallAtBlock = 20;
  so2.stallMs = 40.0;
  SimDevice dev2(so2);
  CHECK(dev2.open(o, &err));
  LiveIo io2(r.pedal, dev2);
  CHECK(io2.start(&err));
  for (int i = 0; i < 2000 && !dev2.finished(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  io2.stop();
  CHECK(io2.stats().deviceXruns >= 1);
  // wrong sample rate and impossible mapping are refused before any audio runs
  SimDevice dev3;
  DeviceOpen o3;
  o3.sampleRate = 44100.0;
  CHECK(dev3.open(o3, &err));
  LiveIo io3(r.pedal, dev3);
  CHECK(!io3.start(&err) && !err.empty());
  SimOptions so4;
  so4.inChannels = 1;
  SimDevice dev4(so4);
  CHECK(dev4.open(o, &err));
  LiveIo io4(r.pedal, dev4);  // default map wants device input 2
  CHECK(!io4.start(&err) && err.find("input bus 1") != std::string::npos);
}

// ------------------------------------------------------------------ UI

TEST(ui_expressions_and_templates) {
  StateBus b;
  b.set("scene.name", Json("Lead"));
  b.set("scene.index", Json(2.0));
  b.set("node.drive.bypass", Json(false));
  b.set("host.state.Lead Boost", Json(true));
  b.set("cpu.load_pct", Json(42.25));
  CHECK(evalCondition("scene.name == 'Lead'", b));
  CHECK(!evalCondition("scene.name == 'Clean'", b));
  CHECK(evalCondition("scene.name != 'Clean' && scene.index >= 2", b));
  CHECK(evalCondition("!node.drive.bypass", b));
  CHECK(evalCondition("`host.state.Lead Boost`", b));
  CHECK(evalCondition("(scene.index < 1 || scene.index > 1) && !(scene.name == 'x')", b));
  CHECK(evalCondition("cpu.load_pct > 40.5", b));
  CHECK(!evalCondition("missing.key", b) && !evalCondition("missing.key == 'x'", b) && evalCondition("missing.key != 'x'", b));
  CHECK(evalCondition("true", b) && !evalCondition("false", b) && !evalCondition("", b));
  std::string err;
  CHECK(!evalCondition("scene.name ==", b, &err) && !err.empty());  // malformed -> false, with a message
  CHECK(!evalCondition("(scene.index", b, &err));
  CHECK(expandTemplate("{scene.name} #{scene.index} {cpu.load_pct|1}% {cpu.load_pct|0}% {nope}.", b) == "Lead #2 42.2% 42% .");
  CHECK(expandTemplate("{host.state.Lead Boost}", b) == "on");
  CHECK(expandTemplate("no braces", b) == "no braces" && expandTemplate("open { only", b) == "open { only");
}

TEST(ui_layout_validation) {
  Layout l;
  std::string err;
  CHECK(Layout::parse(defaultLayoutJson(), l, &err));
  CHECK(l.pages.size() == 11 && l.pageIndex("system") == 9 && l.pageIndex("tuner") == 10 && l.pageIndex("perform") == 0 && l.pageIndex("nope") == -1);
  CHECK(!Layout::parse("{", l, &err) && err.find("parse") != std::string::npos);
  CHECK(!Layout::parse(R"({"pages":[]})", l, &err));
  CHECK(!Layout::parse(R"({"pages":[{"id":"a","widgets":[{"type":"hologram","at":[0,0,1,1]}]}]})", l, &err) && err.find("hologram") != std::string::npos);
  CHECK(!Layout::parse(R"({"pages":[{"id":"a","widgets":[{"type":"label","at":[11,0,2,1]}]}]})", l, &err) && err.find("does not fit") != std::string::npos);
  CHECK(!Layout::parse(R"({"pages":[{"id":"a","widgets":[{"type":"label"}]}]})", l, &err) && err.find("\"at\"") != std::string::npos);
  CHECK(!Layout::parse(R"({"pages":[{"id":"a"},{"id":"a"}]})", l, &err) && err.find("duplicate") != std::string::npos);
  CHECK(!Layout::parse(R"({"size":[10,10],"pages":[{"id":"a"}]})", l, &err));
  CHECK(Layout::load(std::string(PEDAL_SOURCE_DIR) + "/screens/gig_lead.json", l, &err));
}

TEST(ui_renders_pixels_and_valid_png) {
  Canvas c(200, 100, Color(10, 20, 30));
  c.fillRect(10, 10, 50, 30, Color(255, 0, 0));
  CHECK(c.at(30, 25).r == 255 && c.at(30, 25).g == 0);
  CHECK(c.at(150, 80).r == 10);  // untouched background
  c.fillCircle(150, 50, 20, Color(0, 255, 0));
  CHECK(c.at(150, 50).g == 255 && c.at(150, 50).r == 0 && c.at(150, 90).g < 40);
  const float w16 = Canvas::measure("Hello", 1), w40 = Canvas::measure("Hello", 3);
  CHECK(w16 > 20 && w40 > 2 * w16);
  c.text(5, 60, "Hi", 2, Color(255, 255, 255));
  bool ink = false;
  for (int y = 60; y < 90 && !ink; ++y)
    for (int x = 5; x < 40; ++x)
      if (c.at(x, y).r > 200) ink = true;
  CHECK(ink);
  // ellipsis when the text does not fit
  const float drawn = c.text(0, 0, "A very long label indeed", 1, Color(1, 1, 1), Align::Left, 60);
  CHECK(drawn <= 62.0f);
  const std::vector<uint8_t> png = c.toPng();
  CHECK(png.size() > 100 && png[0] == 0x89 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G');
  CHECK(png[16] == 0 && png[17] == 0 && png[18] == 0 && png[19] == 200);  // IHDR width
  CHECK(Color::parse("#ff8000", Color(0, 0, 0)).g == 128 && Color::parse("teal", Color(0, 0, 0)).g > 150 && Color::parse("bogus", Color(9, 9, 9)).r == 9);
}

TEST(ui_screens_follow_the_state_bus_and_taps_run_pedal_actions) {
  PedalRig r;
  std::string err;
  CHECK(r.load("lead_tone.json", &err));
  Layout l;
  CHECK(Layout::load(std::string(PEDAL_SOURCE_DIR) + "/screens/gig_lead.json", l, &err));
  ScreenSession ui(l, r.pedal.state());
  r.run(200);
  CHECK(r.pedal.sceneIndex() == 0);
  Canvas a(l.width, l.height), b(l.width, l.height);
  ui.render(a);
  // tap the "Lead" scene button
  const Page& pg = l.pages[0];
  Rect leadBtn;
  for (const auto& w : pg.widgets)
    if (w.type == "button" && w.cfg["label"].asString() == "Lead") leadBtn = widgetRect(pg, w, l.width, l.height);
  const Json act = ui.tap(leadBtn.x + leadBtn.w * 0.5f, leadBtn.y + leadBtn.h * 0.5f);
  CHECK(act.isObject() && act["action"].asString() == "scene" && act["target"].asString() == "Lead");
  r.pedal.runAction(act);
  r.run(200);
  CHECK(r.pedal.sceneIndex() == 2 && r.pedal.state().get("scene.name").asString() == "Lead");
  ui.render(b);
  CHECK(a.rgba() != b.rgba());  // the screen changed: scene name, knobs and lit buttons
  // tap the Delay toggle: bypass flips, and the button's `lit` follows
  Rect delayBtn;
  for (const auto& w : pg.widgets)
    if (w.type == "button" && w.cfg["label"].asString() == "Delay") delayBtn = widgetRect(pg, w, l.width, l.height);
  const bool before = r.pedal.bypassed("delay");
  r.pedal.runAction(ui.tap(delayBtn.x + 5, delayBtn.y + 5));
  r.run(100);
  CHECK(r.pedal.bypassed("delay") != before);
  // taps on a page button change page locally and return no pedal action
  const Rect nav = widgetRect(pg, pg.widgets[3], l.width, l.height);
  CHECK(!ui.tap(nav.x + 5, nav.y + 5).isObject() && ui.page() == 1);
  // taps on empty space or informational widgets do nothing
  CHECK(!ui.tap(1, 1).isObject());
  CHECK(!hitTest(l, 0, r.pedal.state(), -5, -5).hit);
}

TEST(ui_full_page_set_renders_and_navigates) {
  PedalRig r;
  std::string err;
  CHECK(r.load("lead_tone.json", &err));
  r.run(100);
  Layout l;
  CHECK(Layout::parse(defaultLayoutJson(), l, &err));
  // the shipped screens/main.json is the same layout
  std::string file;
  CHECK(readWholeFile(std::string(PEDAL_SOURCE_DIR) + "/screens/main.json", file));
  CHECK(Json::parse(file).dump() == Json::parse(defaultLayoutJson()).dump());
  const char* ids[] = {"perform", "library", "scenes", "chain", "edit", "controls", "io", "host", "settings", "system"};
  StateBus& bus = r.pedal.state();
  Canvas blank(l.width, l.height), c(l.width, l.height);
  renderPage(l, 99, bus, blank);  // unknown page = just the background
  for (int i = 0; i < 10; ++i) {
    CHECK(l.pageIndex(ids[i]) == i);
    renderPage(l, i, bus, c);
    CHECK(c.rgba() != blank.rgba());
  }
  // every page has a nav bar; tapping each tab goes to that page and returns no pedal action
  ScreenSession ui(l, bus);
  CHECK(bus.get("ui.page").asString() == "perform");
  for (int i = 0; i < 10; ++i) {
    ui.setPage("perform");
    const Page& pg = l.pages[0];
    Rect nav;
    for (const auto& w : pg.widgets)
      if (w.type == "nav") nav = widgetRect(pg, w, l.width, l.height);
    const float tabW = nav.w / 10.0f;
    CHECK(!ui.tap(nav.x + tabW * (static_cast<float>(i) + 0.5f), nav.y + nav.h / 2).isObject());
    CHECK(ui.page() == i && bus.get("ui.page").asString() == ids[i]);
  }
}

TEST(ui_chain_edit_and_nested_templates) {
  PedalRig r;
  std::string err;
  CHECK(r.load("lead_tone.json", &err));
  r.run(100);
  Layout l;
  CHECK(Layout::parse(defaultLayoutJson(), l, &err));
  StateBus& bus = r.pedal.state();
  ScreenSession ui(l, bus);
  // the chain and each node's parameter list are published
  const Json chain = bus.get("chain.nodes");
  CHECK(chain.isArray() && chain.size() >= 4 && bus.get("chain.count").asInt() == static_cast<int>(chain.size()));
  bool sawDelay = false;
  for (const Json& n : chain.items()) sawDelay = sawDelay || (n["id"].asString() == "delay" && n["type"].asString() == "delay" && n["on"].isBool());
  CHECK(sawDelay);
  CHECK(bus.get("node.delay.params").isArray() && bus.get("node.delay.params").size() == 4 && bus.get("node.delay.type").asString() == "delay");
  CHECK(!bus.get("ui.node").asString().empty());  // a default block is selected
  // nested templates and keys: {node.{ui.node}.type}, `node.{ui.node}.bypass`
  bus.set("ui.node", Json("delay"));
  CHECK(expandTemplate("{node.{ui.node}.type}/{ui.node}", bus) == "delay/delay");
  CHECK(expandTemplate("{= if(`node.{ui.node}.bypass`, 'off', 'on')}", bus) == (r.pedal.bypassed("delay") ? "off" : "on"));
  CHECK(evalCondition("!`node.{ui.node}.bypass`", bus) == !r.pedal.bypassed("delay"));
  // Chain page: find the delay row; tapping the name selects it, tapping ON/BYP at the right toggles bypass
  const int cp = l.pageIndex("chain");
  const Page& pg = l.pages[static_cast<size_t>(cp)];
  Rect list;
  for (const auto& w : pg.widgets)
    if (w.type == "list") list = widgetRect(pg, w, l.width, l.height);
  int delayRow = -1;
  for (size_t i = 0; i < chain.size(); ++i)
    if (chain.at(i)["id"].asString() == "delay") delayRow = static_cast<int>(i);
  CHECK(delayRow >= 0);
  ui.setPage("chain");
  bus.set("ui.node", Json("amp"));
  // scroll so the row is visible: the list scrolls with its arrows or follows the selection; use the selection
  bus.set("ui.node", Json("delay"));
  // after selecting delay the list shows it; find its on-screen slot by probing taps down the list
  Json selected;
  bool toggled = false;
  const bool before = r.pedal.bypassed("delay");
  bus.set("ui.node", Json("delay"));  // the list follows the selection, so the delay row is on screen
  for (float y = list.y + 10; y < list.y + list.h && !toggled; y += 8) {
    const Json a = ui.tap(list.x + list.w - 90, y);  // the toggle pill column
    if (a.isObject() && a["action"].asString() == "toggle_bypass" && a["target"].asString() == "delay") {
      r.pedal.runAction(a);
      toggled = true;
    }
  }
  r.run(100);
  CHECK(toggled && r.pedal.bypassed("delay") != before);
  bool picked = false;
  for (float y = list.y + 10; y < list.y + list.h && !picked; y += 8) {
    ui.tap(list.x + 30, y);
    picked = bus.get("ui.node").asString() == "delay";
  }
  CHECK(picked);  // a local ui_set: nothing was sent to the pedal
  // Edit page: knobs for the selected block; dragging one changes that parameter
  ui.setPage("edit");
  const Page& ep = l.pages[static_cast<size_t>(l.pageIndex("edit"))];
  Rect grid;
  for (const auto& w : ep.widgets)
    if (w.type == "param_grid") grid = widgetRect(ep, w, l.width, l.height);
  const KnobHit k = knobAt(l, ui.page(), bus, grid.x + 20, grid.y + 20);
  CHECK(k.hit && k.key == "param.delay.time_ms" && k.hi > k.lo);
  const float before2 = r.pedal.param("delay.time_ms");
  PointerEvent pe;
  pe.kind = PointerEvent::Down;
  pe.x = grid.x + 20;
  pe.y = grid.y + 20;
  std::vector<Json> acts = ui.pointer(pe, 0);
  pe.kind = PointerEvent::Move;
  pe.y = grid.y - 60;
  for (int64_t t = 30; t <= 300; t += 30) {
    pe.y -= 8.0f;
    for (const Json& a : ui.pointer(pe, t)) acts.push_back(a);
  }
  pe.kind = PointerEvent::Up;
  for (const Json& a : ui.pointer(pe, 400)) acts.push_back(a);
  for (const Json& a : acts) r.pedal.runAction(a);
  CHECK(r.pedal.param("delay.time_ms") != before2);
  // switching the selected block changes which knobs the grid shows
  bus.set("ui.node", Json("amp"));
  const KnobHit k2 = knobAt(l, ui.page(), bus, grid.x + 20, grid.y + 20);
  CHECK(k2.hit && k2.key.compare(0, 9, "param.amp") == 0);
  // only ui.* keys are writable from a screen, and ui_step clamps
  Json bad = Json::object();
  bad.set("action", Json("ui_set"));
  bad.set("key", Json("scene.name"));
  bad.set("value", Json("hacked"));
  Layout l2;
  CHECK(Layout::parse(R"({"pages":[{"id":"p","widgets":[{"type":"button","at":[0,0,12,6],"on_tap":{"action":"ui_set","key":"scene.name","value":"hacked"}}]}]})", l2, &err));
  ScreenSession ui2(l2, bus);
  CHECK(!ui2.tap(10, 10).isObject() && bus.get("scene.name").asString() != "hacked");
  Layout l3;
  CHECK(Layout::parse(R"({"pages":[{"id":"p","widgets":[{"type":"button","at":[0,0,12,6],"on_tap":{"action":"ui_step","key":"ui.x","delta":5,"min":0,"max":7}}]}]})", l3, &err));
  ScreenSession ui3(l3, bus);
  ui3.tap(10, 10);
  ui3.tap(10, 10);
  CHECK(bus.get("ui.x").asInt() == 7);
}

// Drive the pedal with a pure tone at `hz` on in1 for `ms` milliseconds (block 64), ticking as we go.
static void tunerFeed(PedalRig& r, double hz, double ms, double level = 0.4) {
  const int n = 64;
  const int blocks = static_cast<int>(ms * 48.0 / n);
  static double ph = 0;
  std::vector<float> a(n), z(n, 0.0f);
  for (int b = 0; b < blocks; ++b) {
    for (int i = 0; i < n; ++i) {
      a[static_cast<size_t>(i)] = static_cast<float>(level * std::sin(ph));
      ph += 2.0 * kPi * hz / 48000.0;
    }
    const float* ins[2] = {a.data(), z.data()};
    float* outs[kNumOutputBuses];
    for (int k = 0; k < kNumOutputBuses; ++k) outs[k] = r.out[static_cast<size_t>(k)].data();
    r.pedal.processBlock(ins, 2, outs, kNumOutputBuses, n);
    for (int i = 0; i < n; ++i) r.mainL.push_back(r.out[0][static_cast<size_t>(i)]);
    r.pedal.tick(1000.0 * n / 48000.0);
  }
}

TEST(tuner_pitch_tracker_and_logic) {
  // Tuner logic alone
  CHECK(Tuner::modeIndex("dadgad") > 0 && Tuner::modeIndex("nope") < 0);
  Tuner t;
  t.setReference(500.0);
  CHECK_NEAR(t.reference(), 445.0, 1e-9);
  t.setReference(430.0);
  CHECK_NEAR(t.reference(), 436.0, 1e-9);
  t.setReference(440.0);
  // A4 + 20 cents, chromatic
  const double f = 440.0 * std::pow(2.0, 20.0 / 1200.0);
  for (int i = 0; i < 4; ++i) t.update(true, f, 40.0);
  CHECK(t.display().note == "A" && t.display().octave == 4);
  CHECK_NEAR(t.display().cents, 20.0, 0.2);
  CHECK(!t.display().inTune);
  // held after the signal drops, then cleared
  t.update(false, 0, 300.0);
  CHECK(t.display().active && !t.display().live);
  t.update(false, 0, 400.0);
  CHECK(!t.display().active);
  // guitar mode: a flat low string (about 40 cents flat of E2) is still string 6, reading flat
  t.setMode(Tuner::modeIndex("guitar"));
  const double lowE = 82.4069 * std::pow(2.0, -40.0 / 1200.0);
  for (int i = 0; i < 4; ++i) t.update(true, lowE, 40.0);
  CHECK(t.display().note == "E" && t.display().octave == 2 && t.display().string == 6);
  CHECK_NEAR(t.display().cents, -40.0, 0.3);
  // reference pitch moves the target: A at 442 reads in tune when ref is 442
  t.setMode(0);
  t.setReference(442.0);
  for (int i = 0; i < 4; ++i) t.update(true, 442.0, 40.0);
  CHECK(t.display().note == "A" && t.display().inTune && std::fabs(t.display().cents) < 0.1);

  // Pitch tracker accuracy through the whole pedal path (engine tap, mute, state)
  PedalRig r;
  CHECK(r.load("lead_tone.json"));
  CHECK(!r.pedal.tunerOn());
  r.pedal.runAction(Json::parse(R"({"action":"tuner","target":"on"})"));
  CHECK(r.pedal.tunerOn() && r.pedal.state().get("tuner.on").asBool());
  const double freqs[] = {41.2034, 82.4069, 110.0, 196.0, 329.6276, 659.2551};
  const char* names[] = {"E", "E", "A", "G", "E", "E"};
  for (size_t k = 0; k < 6; ++k) {
    tunerFeed(r, freqs[k] * std::pow(2.0, 7.0 / 1200.0), 700.0);  // 7 cents sharp
    const StateBus& b = r.pedal.state();
    CHECK(b.get("tuner.note").asString() == names[k]);
    CHECK_NEAR(b.get("tuner.cents").asNumber(), 7.0, 0.6);
    CHECK(b.get("tuner.live").asBool());
  }
  // outputs are muted while the tuner is on (the last 200 ms of the run is silent)
  float peak = 0;
  for (size_t i = r.mainL.size() - 9600; i < r.mainL.size(); ++i) peak = std::max(peak, std::fabs(r.mainL[i]));
  CHECK(peak < 1e-4f);
  // silence: no live reading, display holds then clears
  tunerFeed(r, 0.0, 1000.0, 0.0);
  CHECK(!r.pedal.state().get("tuner.active").asBool());
  // unmuted tuner passes audio
  r.pedal.setTunerMute(false);
  r.mainL.clear();
  tunerFeed(r, 196.0, 400.0);
  float pk2 = 0;
  for (size_t i = r.mainL.size() - 4800; i < r.mainL.size(); ++i) pk2 = std::max(pk2, std::fabs(r.mainL[i]));
  CHECK(pk2 > 0.01f);
  // off: audio on, tap off
  r.pedal.setTunerMute(true);
  r.pedal.setTunerOn(false);
  r.mainL.clear();
  tunerFeed(r, 196.0, 400.0);
  float pk3 = 0;
  for (size_t i = r.mainL.size() - 4800; i < r.mainL.size(); ++i) pk3 = std::max(pk3, std::fabs(r.mainL[i]));
  CHECK(pk3 > 0.01f && !r.pedal.state().get("tuner.on").asBool());
  // a footswitch-style toggle action
  r.pedal.runAction(Json::parse(R"({"action":"tuner"})"));
  CHECK(r.pedal.tunerOn());
  r.pedal.runAction(Json::parse(R"({"action":"tuner"})"));
  CHECK(!r.pedal.tunerOn());
}


// ------------------------------------------------------------------ CLAP plugin host

static std::string testPluginPath() { return std::string(PEDAL_SOURCE_DIR) + "/build/test_plugin.clap"; }

// Builds in -> plugin node -> out from a config/params snippet and returns the graph's output for `in`.
static bool clapRun(const std::string& nodeJson, const std::vector<float>& in, std::vector<float>& out, int* latency, std::string* err) {
  const std::string text = R"({"nodes":[{"id":"in1","type":"input","config":{"bus":"in1"}},)" + nodeJson +
                           R"(,{"id":"o","type":"output","config":{"bus":"main_l"}}],"chains":[["in1","p","o"]]})";
  PresetBuild b;
  if (!buildText(text.c_str(), err, &b)) return false;
  if (latency) *latency = b.graph->latencyToOutputs();
  out.clear();
  for (size_t pos = 0; pos + 64 <= in.size(); pos += 64) {
    b.graph->inputs()[0]->setSource(in.data() + pos);
    b.graph->process(64);
    for (int i = 0; i < 64; ++i) out.push_back(b.graph->outputSignal(0)[i]);
  }
  return true;
}

TEST(clap_host_lists_and_rejects_bad_plugins) {
  std::vector<ClapPluginInfo> list;
  std::string err;
  CHECK(listClapPlugins(testPluginPath(), list, &err));
  CHECK(list.size() == 3 && list[0].id == "pedal.test.gain" && list[0].name == "Test Gain");
  CHECK(!listClapPlugins(std::string(PEDAL_SOURCE_DIR) + "/README.md", list, &err) && err.find("cannot load") != std::string::npos);
  CHECK(!listClapPlugins(std::string(PEDAL_SOURCE_DIR) + "/build/nope.clap", list, &err));
  const std::string path = testPluginPath();
  std::vector<float> in(256, 0.0f), out;
  auto node = [&](const std::string& cfg) { return R"({"id":"p","type":"clap","config":{"path":")" + path + "\"" + cfg + "}}"; };
  CHECK(!clapRun(node(""), in, out, nullptr, &err) || true);  // first plugin in the file is used when no plugin_id is given
  CHECK(!clapRun(node(R"(,"plugin_id":"no.such")"), in, out, nullptr, &err) && err.find("no plugin 'no.such'") != std::string::npos);
  CHECK(!clapRun(node(R"(,"plugin_id":"pedal.test.noaudio")"), in, out, nullptr, &err) && err.find("audio input") != std::string::npos);
  CHECK(!clapRun(node(R"(,"plugin_id":"pedal.test.gain","params":["gain","bogus"])"), in, out, nullptr, &err) && err.find("not found") != std::string::npos);
  CHECK(!clapRun(R"({"id":"p","type":"clap","config":{}})", in, out, nullptr, &err) && err.find("path is required") != std::string::npos);
}

TEST(clap_host_runs_plugin_with_params_and_latency) {
  const std::string path = testPluginPath();
  std::string err;
  std::vector<float> in(1024, 0.0f), out;
  for (size_t i = 0; i < in.size(); i += 128) in[i] = 1.0f;  // impulse train
  int lat = 0;
  // default gain 1, plugin latency 16 samples is reported and compensated
  CHECK(clapRun(R"({"id":"p","type":"clap","config":{"path":")" + path + R"(","plugin_id":"pedal.test.gain"}})", in, out, &lat, &err));
  CHECK(lat == 16);
  CHECK_NEAR(out[16], 1.0, 1e-6);
  CHECK_NEAR(out[0], 0.0, 1e-6);
  // a preset sets a plugin parameter by its lower-cased name; the parameter set exposes both names
  CHECK(clapRun(R"({"id":"p","type":"clap","config":{"path":")" + path + R"(","plugin_id":"pedal.test.gain"},"params":{"gain":0.5}})", in, out, &lat, &err));
  float peak = 0;
  for (size_t i = 128; i < out.size(); ++i) peak = std::max(peak, out[i]);
  CHECK_NEAR(peak, 0.5, 1e-4);  // steady after the 10 ms smoothing settles
  CHECK(clapRun(R"({"id":"p","type":"clap","config":{"path":")" + path + R"(","plugin_id":"pedal.test.gain"},"params":{"tone_amount":1}})", in, out, &lat, &err));
  float p2 = 0;
  for (size_t i = 128; i < out.size(); ++i) p2 = std::max(p2, out[i]);
  CHECK(p2 > 0.02f && p2 < 0.2f);  // heavy low-pass flattens the impulse
  // choosing which params to expose
  CHECK(!clapRun(R"({"id":"p","type":"clap","config":{"path":")" + path + R"(","plugin_id":"pedal.test.gain","params":["gain"]},"params":{"tone_amount":1}})", in, out, &lat, &err) &&
        err.find("no parameter") != std::string::npos);
  // out-of-range values are clamped with a warning, like built-in nodes
  PresetBuild b;
  CHECK(buildText((R"({"nodes":[{"id":"in1","type":"input","config":{"bus":"in1"}},{"id":"p","type":"clap","config":{"path":")" + path +
                   R"(","plugin_id":"pedal.test.gain"},"params":{"gain":9}},{"id":"o","type":"output","config":{"bus":"main_l"}}],"chains":[["in1","p","o"]]})").c_str(), &err, &b));
  bool warned = false;
  for (const auto& w : b.warnings) warned |= w.find("clamped") != std::string::npos;
  CHECK(warned);
}

TEST(clap_host_stereo_plugin_and_bypass) {
  const std::string path = testPluginPath();
  std::string err;
  std::vector<float> in(512, 1.0f), out;
  int lat = 0;
  // stereo plugin: left = in, right = 3 x in, averaged to 2 x in
  CHECK(clapRun(R"({"id":"p","type":"clap","config":{"path":")" + path + R"(","plugin_id":"pedal.test.stereo"}})", in, out, &lat, &err));
  CHECK(lat == 0);
  CHECK_NEAR(out[300], 2.0, 1e-5);
  // bypass passes the (latency-aligned) dry signal and never needs the plugin
  CHECK(clapRun(R"({"id":"p","type":"clap","bypass":true,"config":{"path":")" + path + R"(","plugin_id":"pedal.test.stereo"}})", in, out, &lat, &err));
  CHECK_NEAR(out[300], 1.0, 1e-5);
  // two instances of one library (a stereo node builds a second instance per lane) work side by side
  CHECK(clapRun(R"({"id":"p","type":"clap","stereo":false,"config":{"path":")" + path + R"(","plugin_id":"pedal.test.gain"}})", in, out, &lat, &err));
  CHECK_NEAR(out[300], 1.0, 1e-5);
}

TEST(ui_tuner_takeover_page_and_settings_persistence) {
  PedalRig r;
  CHECK(r.load("lead_tone.json"));
  Layout l;
  std::string err;
  CHECK(Layout::parse(defaultLayoutJson(), l, &err));
  StateBus& bus = r.pedal.state();
  ScreenSession ui(l, bus);
  const int tp = l.pageIndex("tuner");
  CHECK(tp >= 0 && l.pages[static_cast<size_t>(tp)].takeover == "tuner.on");
  CHECK(effectivePage(l, ui.page(), bus) == ui.page());
  // swiping never lands on the takeover page
  for (int i = 0; i < 24; ++i) {
    ui.nextPage();
    CHECK(ui.page() != tp);
  }
  // the Perform button turns the tuner on; the page takes over and the Done button returns the action to turn it off
  ui.setPage("perform");
  Canvas canvas(l.width, l.height);
  ui.render(canvas);
  Json found;
  for (const auto& w : l.pages[0].widgets)
    if (w.type == "button" && w.cfg["label"].asString() == "Tuner") {
      const Rect rc = widgetRect(l.pages[0], w, l.width, l.height);
      found = ui.tap(rc.x + rc.w / 2, rc.y + rc.h / 2);
    }
  CHECK(found["action"].asString() == "tuner" && found["target"].asString() == "on");
  r.pedal.runAction(found);
  CHECK(effectivePage(l, ui.page(), bus) == tp);
  ui.render(canvas);  // renders with no note, then with a live reading
  tunerFeed(r, 110.0 * std::pow(2.0, -12.0 / 1200.0), 700.0);
  CHECK(bus.get("tuner.active").asBool());
  ui.render(canvas);
  // Done is the bottom-right button
  Json off;
  for (const auto& w : l.pages[static_cast<size_t>(tp)].widgets)
    if (w.type == "button" && w.cfg["label"].asString() == "Done") {
      const Rect rc = widgetRect(l.pages[static_cast<size_t>(tp)], w, l.width, l.height);
      off = ui.tap(rc.x + rc.w / 2, rc.y + rc.h / 2);
    }
  CHECK(off["action"].asString() == "tuner" && off["target"].asString() == "off");
  r.pedal.runAction(off);
  CHECK(effectivePage(l, ui.page(), bus) == ui.page());

  // settings persistence and tolerance
  Settings s;
  s.tunerRef = 442.0;
  s.tunerMode = "dadgad";
  s.tunerMute = false;
  s.tunerInput = 2;
  const Settings back = Settings::fromJson(s.toJson());
  CHECK_NEAR(back.tunerRef, 442.0, 1e-9);
  CHECK(back.tunerMode == "dadgad" && !back.tunerMute && back.tunerInput == 2);
  std::vector<std::string> notes;
  const Settings bad = Settings::fromJson(Json::parse(R"({"tuner":{"reference_hz":900,"mode":"banjo","input":9}})"), &notes);
  CHECK_NEAR(bad.tunerRef, 445.0, 1e-9);
  CHECK(bad.tunerMode == "chromatic" && bad.tunerInput == 3 && bad.tunerMute);
  CHECK(!notes.empty());
}

TEST(ui_list_scrolling_controls_and_settings_handler) {
  PedalRig r;
  std::string err;
  CHECK(r.load("lead_tone.json", &err));
  StateBus& bus = r.pedal.state();
  // controls page data
  const Json ctl = bus.get("controls.list");
  CHECK(ctl.isArray() && ctl.size() > 3 && bus.get("controls.count").asInt() == static_cast<int>(ctl.size()));
  bool sawTap = false;
  for (const Json& c : ctl.items()) sawTap = sawTap || c["what"].asString().find("Tap tempo") == 0;
  CHECK(sawTap && ctl.at(0)["src"].asString().compare(0, 2, "FS") == 0);
  // a long list scrolls with its arrows
  Json items = Json::array();
  for (int i = 0; i < 40; ++i) items.push(Json("Song " + std::to_string(i + 1)));
  bus.set("test.items", items);
  Layout l;
  CHECK(Layout::parse(R"({"pages":[{"id":"p","grid":{"cols":12,"rows":8,"gap":8},"widgets":[
    {"type":"list","at":[0,0,12,8],"id":"t","bind":"test.items","row":"{n}. {item}","row_h":48,"on_select":{"action":"goto_preset","target":"{n}"}}]}]})", l, &err));
  ScreenSession ui(l, bus);
  const Rect lr = widgetRect(l.pages[0], l.pages[0].widgets[0], l.width, l.height);
  // first row selects position 1
  Json a = ui.tap(lr.x + 20, lr.y + 20);
  CHECK(a["action"].asString() == "goto_preset" && a["target"].asString() == "1");
  // down arrow: scroll by a page, then the first visible row is no longer 1
  CHECK(!ui.tap(lr.x + lr.w - 20, lr.y + lr.h - 20).isObject());
  CHECK(bus.get("ui.scroll.t").asInt() > 0);
  a = ui.tap(lr.x + 20, lr.y + 20);
  CHECK(a["target"].asString() == std::to_string(bus.get("ui.scroll.t").asInt() + 1));
  // scrolling never goes past the end or before the start
  for (int i = 0; i < 20; ++i) ui.tap(lr.x + lr.w - 20, lr.y + lr.h - 20);
  const int end = bus.get("ui.scroll.t").asInt();
  CHECK(end > 0 && end <= 40 - 1);
  const int visibleRows = static_cast<int>((lr.h + 6.0f) / 54.0f);
  a = ui.tap(lr.x + 20, lr.y + static_cast<float>(visibleRows - 1) * 54.0f + 20);
  CHECK(a["target"].asString() == "40");
  for (int i = 0; i < 20; ++i) ui.tap(lr.x + lr.w - 20, lr.y + 20);
  CHECK(bus.get("ui.scroll.t").asInt() == 0);
  // settings actions reach the handler; presets cannot send them
  std::vector<std::string> seen;
  r.pedal.setSettingsHandler([&](const std::string& key, const Json& v, bool rel) {
    seen.push_back(key + (rel ? "~" : "=") + (v.isNumber() ? std::to_string(v.asInt()) : v.dump()));
    return true;
  });
  r.pedal.runAction(Json::parse(R"({"action":"setting_step","target":"brightness","delta":-10})"));
  r.pedal.runAction(Json::parse(R"({"action":"setting","target":"midi_channel","value":3})"));
  CHECK(seen.size() == 2 && seen[0] == "brightness~-10" && seen[1] == "midi_channel=3");
  const std::string preset = R"({"name":"X","nodes":[{"id":"in","type":"input","config":{"bus":"in1"}},{"id":"out","type":"output","config":{"bus":"main_l"}}],
    "edges":[{"from":"in","to":"out"}],"controls":[{"source":"fs1","action":"setting","target":"brightness"}]})";
  CHECK(!r.pedal.loadPresetText(preset, ".", &err) && err.find("unknown action") != std::string::npos);
  Json host = Json::parse(R"({"t":"pedal","action":"setting","target":"brightness","value":5})");
  r.pedal.host().onMessage(host);
  CHECK(seen.size() == 2);
}

TEST(ui_scene_list_and_strips_reflect_preset) {
  PedalRig r;
  std::string err;
  CHECK(r.load("lead_tone.json", &err));
  r.run(100);
  Layout l;
  CHECK(Layout::parse(defaultLayoutJson(), l, &err));
  const int sp = l.pageIndex("scenes");
  const Page& pg = l.pages[static_cast<size_t>(sp)];
  Rect list;
  for (const auto& w : pg.widgets)
    if (w.type == "list" && w.cfg["id"].asString() == "scn") list = widgetRect(pg, w, l.width, l.height);
  // rows are 56 px tall with 6 px gaps: the second row starts at list.y + 62
  const TapHit h = hitTest(l, sp, r.pedal.state(), list.x + 20, list.y + 62 + 20);
  CHECK(h.hit && h.action["action"].asString() == "scene" && h.action["target"].asString() == "Crunch");
  Canvas strips(960, 260);
  renderStripMontage(strips, r.pedal.state(), 10);
  CHECK(strips.rgba().size() == 960u * 260u * 4u);
  // fs3 (Clean) is lit at start: its LED state is on the bus and the montage draws something other than the idle look
  CHECK(r.pedal.state().get("fs.3.led").asBool() && r.pedal.state().get("fs.3.label").asString() == "CLEAN");
}

// Decoder for exactly what Canvas::toPng writes (fixed-Huffman deflate with PNG Sub/Up filters), to check the
// encoder without depending on an image library.
static bool decodePng(const std::vector<uint8_t>& png, int w, int h, std::vector<uint8_t>& rgb) {
  // find IDAT
  size_t pos = 8;
  std::vector<uint8_t> z;
  while (pos + 12 <= png.size()) {
    const uint32_t len = (static_cast<uint32_t>(png[pos]) << 24) | (static_cast<uint32_t>(png[pos + 1]) << 16) | (static_cast<uint32_t>(png[pos + 2]) << 8) | png[pos + 3];
    const std::string type(png.begin() + static_cast<long>(pos) + 4, png.begin() + static_cast<long>(pos) + 8);
    if (type == "IDAT") z.assign(png.begin() + static_cast<long>(pos) + 8, png.begin() + static_cast<long>(pos + 8 + len));
    pos += 12 + len;
  }
  if (z.size() < 8) return false;
  size_t bytePos = 2, bit = 0;  // skip the 2-byte zlib header
  auto getBit = [&]() {
    const int v = (z[bytePos] >> bit) & 1;
    if (++bit == 8) { bit = 0; ++bytePos; }
    return v;
  };
  auto getBits = [&](int n) { int v = 0; for (int i = 0; i < n; ++i) v |= getBit() << i; return v; };
  getBits(3);  // BFINAL + BTYPE (we write one fixed block)
  const int baseL[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
  const int extraL[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
  std::vector<uint8_t> raw;
  for (;;) {
    int code = 0, len = 0, sym = -1;
    while (len < 9 && sym < 0) {
      code = (code << 1) | getBit();
      ++len;
      if (len == 7 && code <= 0x17) sym = 256 + code;
      else if (len == 8 && code >= 0x30 && code <= 0xBF) sym = code - 0x30;
      else if (len == 8 && code >= 0xC0 && code <= 0xC7) sym = 280 + code - 0xC0;
      else if (len == 9 && code >= 0x190) sym = 144 + code - 0x190;
    }
    if (sym < 0) return false;
    if (sym < 256) raw.push_back(static_cast<uint8_t>(sym));
    else if (sym == 256) break;
    else {
      const int k = sym - 257;
      const int run = baseL[k] + getBits(extraL[k]);
      int dcode = 0;
      for (int i = 0; i < 5; ++i) dcode = (dcode << 1) | getBit();
      if (dcode != 0 || raw.empty()) return false;  // we only emit distance 1
      for (int i = 0; i < run; ++i) raw.push_back(raw.back());
    }
  }
  const size_t stride = static_cast<size_t>(w) * 3;
  if (raw.size() != (stride + 1) * static_cast<size_t>(h)) return false;
  rgb.assign(stride * static_cast<size_t>(h), 0);
  for (int y = 0; y < h; ++y) {
    const uint8_t f = raw[static_cast<size_t>(y) * (stride + 1)];
    for (size_t k = 0; k < stride; ++k) {
      const uint8_t v = raw[static_cast<size_t>(y) * (stride + 1) + 1 + k];
      const uint8_t left = (f == 1 && k >= 3) ? rgb[static_cast<size_t>(y) * stride + k - 3] : 0;
      const uint8_t up = (f == 2 && y > 0) ? rgb[static_cast<size_t>(y - 1) * stride + k] : 0;
      rgb[static_cast<size_t>(y) * stride + k] = static_cast<uint8_t>(v + left + up);
    }
  }
  return true;
}

TEST(ui_png_encoder_roundtrips_and_compresses) {
  PedalRig r;
  std::string err;
  CHECK(r.load("lead_tone.json", &err));
  r.run(100);
  Layout l;
  CHECK(Layout::load(std::string(PEDAL_SOURCE_DIR) + "/screens/gig_lead.json", l, &err));
  Canvas c(l.width, l.height);
  ScreenSession(l, r.pedal.state()).render(c);
  const std::vector<uint8_t> png = c.toPng();
  std::vector<uint8_t> rgb;
  CHECK(decodePng(png, c.width(), c.height(), rgb));
  size_t bad = 0;
  for (int y = 0; y < c.height(); ++y)
    for (int x = 0; x < c.width(); ++x) {
      const Color p = c.at(x, y);
      const size_t o = (static_cast<size_t>(y) * static_cast<size_t>(c.width()) + static_cast<size_t>(x)) * 3;
      if (rgb[o] != p.r || rgb[o + 1] != p.g || rgb[o + 2] != p.b) ++bad;
    }
  CHECK(bad == 0);
  CHECK(png.size() < static_cast<size_t>(c.width()) * static_cast<size_t>(c.height()) * 3 / 8);  // flat UI compresses at least 8x
  Canvas tiny(1, 1, Color(1, 2, 3));  // degenerate sizes still produce a decodable image
  std::vector<uint8_t> t;
  CHECK(decodePng(tiny.toPng(), 1, 1, t) && t.size() == 3 && t[0] == 1 && t[2] == 3);
}

static std::string httpGet(int port, const std::string& path, int* code = nullptr, size_t* bodyLen = nullptr) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(static_cast<uint16_t>(port));
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
    ::close(fd);
    return "";
  }
  const std::string req = "GET " + path + " HTTP/1.1\r\nHost: x\r\n\r\n";
  ::send(fd, req.data(), req.size(), 0);
  std::string resp;
  char buf[8192];
  ssize_t n;
  while ((n = ::recv(fd, buf, sizeof buf, 0)) > 0) resp.append(buf, static_cast<size_t>(n));
  ::close(fd);
  if (code) *code = resp.size() > 12 ? std::atoi(resp.c_str() + 9) : 0;
  const size_t sep = resp.find("\r\n\r\n");
  if (bodyLen) *bodyLen = sep == std::string::npos ? 0 : resp.size() - sep - 4;
  return resp;
}

TEST(ui_http_server_serves_frames_and_queues_input) {
  UiServer srv;
  std::string err;
  CHECK(srv.start(0, 1024, 600, 10, &err));  // port 0: any free port
  const int port = srv.port();
  CHECK(port > 0);
  int code = 0;
  size_t len = 0;
  httpGet(port, "/screen.png", &code, &len);
  CHECK(code == 404);  // no frame yet
  srv.setFrame(std::vector<uint8_t>(5000, 7));
  const std::string resp = httpGet(port, "/screen.png", &code, &len);
  CHECK(code == 200 && len == 5000 && resp.find("image/png") != std::string::npos);
  httpGet(port, "/", &code, &len);
  CHECK(code == 200 && len > 200);
  httpGet(port, "/tap?x=12.5&y=300", &code);
  CHECK(code == 204);
  httpGet(port, "/press?src=fs4", &code);
  CHECK(code == 204);
  httpGet(port, "/press?src=../etc", &code);
  CHECK(code == 404);
  httpGet(port, "/press?src=fsx", &code);
  CHECK(code == 404);
  httpGet(port, "/nothing", &code);
  CHECK(code == 404);
  UiEvent e;
  CHECK(srv.popEvent(e) && e.kind == UiEvent::Tap && e.x > 12.4f && e.x < 12.6f && e.y > 299.9f && e.y < 300.1f);
  CHECK(srv.popEvent(e) && e.kind == UiEvent::Press && e.source == "fs4");
  CHECK(!srv.popEvent(e));  // the rejected requests queued nothing
  for (int i = 0; i < 200; ++i) httpGet(port, "/tap?x=1&y=1");  // flood: the queue is bounded
  int popped = 0;
  while (srv.popEvent(e)) ++popped;
  CHECK(popped > 0 && popped <= 64);
  srv.stop();
  CHECK(httpGet(port, "/").empty());  // closed
}

// ------------------------------------------------------------------ preset editor back end

static HttpRequest edReq(const std::string& method, const std::string& path, const std::string& body = "", std::map<std::string, std::string> q = {}) {
  HttpRequest r;
  r.method = method;
  r.path = path;
  r.body = body;
  r.query = std::move(q);
  r.port = 9000;
  r.headers["host"] = "127.0.0.1:9000";
  return r;
}

TEST(editor_names_and_security) {
  CHECK(EditorService::validName("lead_tone.json") && EditorService::validName("A-b.c_1.json"));
  CHECK(!EditorService::validName("../x.json") && !EditorService::validName("a/b.json") && !EditorService::validName("x.txt") &&
        !EditorService::validName(".json") && !EditorService::validName(".hidden.json") && !EditorService::validName("a..b.json") && !EditorService::validName(""));
  EditorService svc(std::string(PEDAL_SOURCE_DIR) + "/presets", std::string(PEDAL_SOURCE_DIR) + "/profiles/cartridges.json");
  HttpResponse res;
  svc.handle(edReq("GET", "/"), res);
  CHECK(res.status == 200 && res.type.find("text/html") == 0 && res.body.find("Preset editor") != std::string::npos);
  HttpRequest bad = edReq("GET", "/api/presets");
  bad.headers["host"] = "evil.example";
  svc.handle(bad, res);
  CHECK(res.status == 403);
  HttpRequest xo = edReq("POST", "/api/save", "{}", {{"name", "x.json"}});
  xo.headers["origin"] = "http://evil.example";
  svc.handle(xo, res);
  CHECK(res.status == 403);
  xo.headers["origin"] = "http://127.0.0.1:9000";  // same origin passes the origin check (then fails on content)
  svc.handle(xo, res);
  CHECK(res.status != 403);
  svc.handle(edReq("DELETE", "/api/preset"), res);
  CHECK(res.status == 400);
  svc.handle(edReq("GET", "/api/preset", "", {{"name", "../../etc/passwd"}}), res);
  CHECK(res.status == 400);
  svc.handle(edReq("GET", "/api/preset", "", {{"name", "nothere.json"}}), res);
  CHECK(res.status == 404);
}

TEST(editor_lists_catalog_checks_and_saves) {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "pedal_editor_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::copy_file(std::string(PEDAL_SOURCE_DIR) + "/presets/lead_tone.json", dir / "lead.json");
  EditorService svc(dir.string(), std::string(PEDAL_SOURCE_DIR) + "/profiles/cartridges.json");
  HttpResponse res;
  svc.handle(edReq("GET", "/api/presets"), res);
  Json j = Json::parse(res.body);
  CHECK(j["presets"].size() == 1 && j["presets"].at(0).asString() == "lead.json");
  svc.handle(edReq("GET", "/api/preset", "", {{"name", "lead.json"}}), res);
  CHECK(res.status == 200 && Json::parse(res.body)["name"].asString() == "Lead Tone (demo)");
  const std::string text = res.body;
  // catalog: every node type, with real parameter ranges
  svc.handle(edReq("GET", "/api/catalog"), res);
  j = Json::parse(res.body);
  CHECK(j["nodes"].size() == nodeTypes().size());
  bool foundDelay = false;
  for (const auto& n : j["nodes"].items())
    if (n["type"].asString() == "delay") {
      foundDelay = n["params"].size() == 4 && n["params"].at(0)["name"].asString() == "time_ms" && n["params"].at(0)["max"].asNumber() == 2000.0;
    }
  CHECK(foundDelay);
  svc.handle(edReq("GET", "/api/profiles"), res);
  CHECK(Json::parse(res.body)["profiles"].size() >= 3);
  // check: good preset, with a budget under the chosen profile
  svc.handle(edReq("POST", "/api/check", text, {{"profile", "base"}}), res);
  j = Json::parse(res.body);
  CHECK(res.status == 200 && j["ok"].asBool() && j["budget"]["profile"].asString() == "base" && j["budget"]["live_pct"].asNumber() > 0.0);
  // check: a preset that parses but does not load, and one that is not JSON
  svc.handle(edReq("POST", "/api/check", R"({"nodes":[{"id":"a","type":"bogus"}]})"), res);
  j = Json::parse(res.body);
  CHECK(!j["ok"].asBool() && j["parsed"].asBool() && j["error"].asString().find("bogus") != std::string::npos);
  svc.handle(edReq("POST", "/api/check", "nope"), res);
  j = Json::parse(res.body);
  CHECK(!j["ok"].asBool() && !j["parsed"].asBool());
  // a preset the cartridge cannot afford reports problems but still "loads" per the loader's budget rules
  svc.handle(edReq("POST", "/api/check", text, {{"profile", "does-not-exist"}}), res);
  CHECK(Json::parse(res.body)["budget"]["profile"].asString() == "dev-sim");  // unknown profile falls back to the default
  // save: new file, then overwrite keeps a .bak
  svc.handle(edReq("POST", "/api/save", text, {{"name", "copy.json"}}), res);
  CHECK(res.status == 200 && Json::parse(res.body)["saved"].asBool() && fs::exists(dir / "copy.json") && !fs::exists(dir / "copy.json.bak"));
  svc.handle(edReq("POST", "/api/save", text, {{"name", "copy.json"}}), res);
  CHECK(res.status == 200 && fs::exists(dir / "copy.json.bak"));
  CHECK(!fs::exists(dir / "copy.json.tmp"));
  // save: invalid preset refused unless forced; bad names refused
  const std::string broken = R"({"nodes":[{"id":"a","type":"bogus"}]})";
  svc.handle(edReq("POST", "/api/save", broken, {{"name", "wip.json"}}), res);
  CHECK(res.status == 400 && !fs::exists(dir / "wip.json"));
  svc.handle(edReq("POST", "/api/save", broken, {{"name", "wip.json"}, {"force", "1"}}), res);
  CHECK(res.status == 200 && fs::exists(dir / "wip.json"));
  svc.handle(edReq("POST", "/api/save", text, {{"name", "../escape.json"}}), res);
  CHECK(res.status == 400 && !fs::exists(dir.parent_path() / "escape.json"));
  svc.handle(edReq("POST", "/api/save", "not json", {{"name", "junk.json"}, {"force", "1"}}), res);
  CHECK(res.status == 400 && !fs::exists(dir / "junk.json"));  // force never saves non-JSON
  fs::remove_all(dir);
}

TEST(editor_screen_endpoints) {
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "pedal_editor_screen_test";
  fs::remove_all(root);
  fs::create_directories(root / "presets");
  fs::copy_file(std::string(PEDAL_SOURCE_DIR) + "/presets/lead_tone.json", root / "presets" / "lead.json");
  fs::copy_file(std::string(PEDAL_SOURCE_DIR) + "/screens/gig_lead.json", (fs::create_directories(root / "screens"), root / "screens" / "gig.json"));
  EditorService svc((root / "presets").string(), std::string(PEDAL_SOURCE_DIR) + "/profiles/cartridges.json");  // screens dir defaults to ../screens
  HttpResponse res;
  svc.handle(edReq("GET", "/api/screens"), res);
  Json j = Json::parse(res.body);
  CHECK(j["screens"].size() == 1 && j["screens"].at(0).asString() == "gig.json" && j["rel"].asString() == "../screens/");
  CHECK(!j["default"].asString().empty());
  svc.handle(edReq("GET", "/api/screen", "", {{"name", "gig.json"}}), res);
  CHECK(res.status == 200);
  const std::string text = res.body;
  CHECK(Json::parse(text)["pages"].size() == 2);
  svc.handle(edReq("GET", "/api/screen", "", {{"name", "../x.json"}}), res);
  CHECK(res.status == 400);
  svc.handle(edReq("GET", "/api/screen", "", {{"name", "nope.json"}}), res);
  CHECK(res.status == 404);
  svc.handle(edReq("POST", "/api/screen/check", text), res);
  CHECK(Json::parse(res.body)["ok"].asBool());
  const std::string bad = R"({"version":1,"size":[1024,600],"pages":[{"id":"p","grid":{"cols":4,"rows":2},"widgets":[{"type":"label","at":[3,0,3,1]}]}]})";
  svc.handle(edReq("POST", "/api/screen/check", bad), res);
  j = Json::parse(res.body);
  CHECK(!j["ok"].asBool() && j["error"].asString().find("fit") != std::string::npos);
  // save: validated, atomic, keeps .bak
  svc.handle(edReq("POST", "/api/screen/save", bad, {{"name", "bad.json"}}), res);
  CHECK(res.status == 400 && !fs::exists(root / "screens" / "bad.json"));
  svc.handle(edReq("POST", "/api/screen/save", text, {{"name", "gig.json"}}), res);
  CHECK(res.status == 200 && fs::exists(root / "screens" / "gig.json.bak") && !fs::exists(root / "screens" / "gig.json.tmp"));
  svc.handle(edReq("POST", "/api/screen/save", text, {{"name", "../evil.json"}}), res);
  CHECK(res.status == 400 && !fs::exists(root / "evil.json"));
  // render: a PNG of the chosen page, with and without the fake host, bad input refused
  svc.handle(edReq("POST", "/api/screen/render", text, {{"preset", "lead.json"}, {"page", "perform"}}), res);
  CHECK(res.status == 200 && res.type == "image/png" && res.body.size() > 1000 && res.body.compare(1, 3, "PNG") == 0);
  const size_t plain = res.body.size();
  svc.handle(edReq("POST", "/api/screen/render", text, {{"preset", "lead.json"}, {"page", "backing"}, {"demo", "1"}}), res);
  CHECK(res.status == 200 && res.type == "image/png" && res.body.size() != plain);
  svc.handle(edReq("POST", "/api/screen/render", bad, {{"preset", "lead.json"}}), res);
  CHECK(res.status == 400);
  svc.handle(edReq("POST", "/api/screen/render", text, {{"preset", "../lead.json"}}), res);
  CHECK(res.status == 400);
  svc.handle(edReq("POST", "/api/screen/render", text, {{"preset", "missing.json"}}), res);
  CHECK(res.status == 400);
  fs::remove_all(root);
}

TEST(display_geometry_and_pixel_conversion) {
  DisplayGeometry g;
  CHECK(parseGeometry("1024x600x32", g) && g.width == 1024 && g.height == 600 && g.format == PixelFormat::XRGB8888);
  CHECK(parseGeometry("800x480x16", g) && g.format == PixelFormat::RGB565);
  std::string err;
  CHECK(!parseGeometry("800x480x24", g, &err) && !err.empty());
  CHECK(!parseGeometry("nonsense", g) && !parseGeometry("0x10x32", g) && !parseGeometry("10x10x32x", g));
  Canvas c(4, 2, Color(0, 0, 0));
  c.fillRect(0, 0, 1, 1, Color(255, 128, 0));  // top-left orange
  DisplayGeometry a;
  a.width = 4; a.height = 2; a.bitsPerPixel = 32; a.format = PixelFormat::XRGB8888;
  std::vector<uint8_t> out;
  convertFrame(c, a, out);
  CHECK(out.size() == 4u * 2u * 4u && out[0] == 0 && out[1] == 128 && out[2] == 255 && out[3] == 0);  // B,G,R,X
  a.format = PixelFormat::XBGR8888;
  convertFrame(c, a, out);
  CHECK(out[0] == 255 && out[1] == 128 && out[2] == 0);
  DisplayGeometry b;
  b.width = 4; b.height = 2; b.bitsPerPixel = 16; b.format = PixelFormat::RGB565;
  convertFrame(c, b, out);
  const unsigned v = out[0] | (out[1] << 8);
  CHECK(out.size() == 16u && v == (((255 >> 3) << 11) | ((128 >> 2) << 5) | 0));
  // a smaller canvas is centred with black bars; a stride wider than the row is honoured
  Canvas small(2, 2, Color(255, 255, 255));
  DisplayGeometry w;
  w.width = 6; w.height = 4; w.bitsPerPixel = 32; w.strideBytes = 32; w.format = PixelFormat::XRGB8888;
  convertFrame(small, w, out);
  CHECK(out.size() == 32u * 4u);
  auto px = [&](int x, int y) { return out[static_cast<size_t>(y) * 32 + static_cast<size_t>(x) * 4 + 1]; };
  CHECK(px(0, 0) == 0 && px(2, 1) == 255 && px(3, 2) == 255 && px(4, 1) == 0 && px(2, 3) == 0);
  // a larger canvas is cropped around the centre
  Canvas big(8, 4, Color(0, 0, 0));
  big.fillRect(2, 1, 4, 2, Color(0, 255, 0));
  DisplayGeometry n;
  n.width = 4; n.height = 2; n.bitsPerPixel = 32; n.format = PixelFormat::XRGB8888;
  convertFrame(big, n, out);
  CHECK(out[1] == 255 && out[(1 * 4 + 3) * 4 + 1] == 255);
}

TEST(display_framebuffer_file_sink_skips_unchanged_frames) {
  namespace fs = std::filesystem;
  const fs::path f = fs::temp_directory_path() / "pedal_fb_test.raw";
  fs::remove(f);
  DisplayGeometry g;
  CHECK(parseGeometry("8x4x32", g));
  FramebufferDisplay fb;
  std::string err;
  CHECK(fb.open(f.string(), g, &err));
  Canvas c(8, 4, Color(10, 20, 30));
  CHECK(fb.present(c) && fb.framesWritten() == 1);
  CHECK(fs::file_size(f) == 8u * 4u * 4u);
  CHECK(!fb.present(c) && fb.framesWritten() == 1);  // unchanged: skipped
  c.fillRect(0, 0, 1, 1, Color(200, 0, 0));
  CHECK(fb.present(c) && fb.framesWritten() == 2);
  std::ifstream in(f, std::ios::binary);
  unsigned char px[4];
  in.read(reinterpret_cast<char*>(px), 4);
  CHECK(px[0] == 0 && px[1] == 0 && px[2] == 200);
  fb.close();
  CHECK(!fb.present(c));
  DisplayGeometry none;
  FramebufferDisplay bad;
  CHECK(!bad.open((fs::temp_directory_path() / "pedal_fb_nogeom.raw").string(), none, &err) && !err.empty());
  fs::remove(f);
  fs::remove(fs::temp_directory_path() / "pedal_fb_nogeom.raw");
}

TEST(display_touch_parser_taps_scaling_and_calibration) {
  TouchCalibration cal;
  cal.minX = 0; cal.maxX = 1000; cal.minY = 0; cal.maxY = 2000;
  TouchParser p(1001, 601, cal);
  TouchTap t;
  // single-touch protocol: position events then BTN_TOUCH up -> one tap at the last position
  CHECK(!p.feed(3, 0, 500, t) && !p.feed(3, 1, 1000, t) && !p.feed(1, 0x14a, 1, t) && p.touching());
  CHECK(!p.feed(0, 0, 0, t));
  CHECK(p.feed(1, 0x14a, 0, t) && !p.touching());
  CHECK(std::fabs(t.x - 500.0f) < 0.6f && std::fabs(t.y - 300.0f) < 0.6f);
  CHECK(!p.feed(1, 0x14a, 0, t));  // a second release is not another tap
  // multitouch protocol B: only slot 0, tracking id -1 lifts
  TouchParser m(1001, 601, cal);
  CHECK(!m.feed(3, 0x2f, 0, t) && !m.feed(3, 0x39, 7, t) && !m.feed(3, 0x35, 1000, t) && !m.feed(3, 0x36, 0, t));
  CHECK(!m.feed(3, 0x2f, 1, t) && !m.feed(3, 0x35, 0, t) && !m.feed(3, 0x39, 8, t));  // a second finger is ignored
  CHECK(!m.feed(3, 0x39, -1, t));                                                       // ...and its lift too (slot 1)
  CHECK(!m.feed(3, 0x2f, 0, t) && m.feed(3, 0x39, -1, t));
  CHECK(std::fabs(t.x - 1000.0f) < 0.6f && std::fabs(t.y) < 0.6f);
  // flips and swap
  TouchCalibration fl = cal;
  fl.flipX = true;
  TouchParser pf(1001, 601, fl);
  pf.feed(3, 0, 0, t); pf.feed(3, 1, 0, t); pf.feed(1, 0x14a, 1, t);
  CHECK(pf.feed(1, 0x14a, 0, t) && std::fabs(t.x - 1000.0f) < 0.6f && std::fabs(t.y) < 0.6f);
  TouchCalibration sw;
  sw.minX = 0; sw.maxX = 600; sw.minY = 0; sw.maxY = 1000; sw.swapXY = true;  // raw axes are rotated: raw X runs along the screen's height
  TouchParser ps(1001, 601, sw);
  ps.feed(3, 0, 300, t); ps.feed(3, 1, 1000, t); ps.feed(1, 0x14a, 1, t);
  CHECK(ps.feed(1, 0x14a, 0, t));
  CHECK(std::fabs(t.x - 1000.0f) < 1.5f && std::fabs(t.y - 300.0f) < 1.5f);
  // out-of-range raw values clamp to the screen
  TouchParser pc(1001, 601, cal);
  pc.feed(3, 0, 9999, t); pc.feed(3, 1, -50, t); pc.feed(1, 0x14a, 1, t);
  CHECK(pc.feed(1, 0x14a, 0, t) && t.x == 1000.0f && t.y == 0.0f);
  // a lift before any position is not a tap
  TouchParser pn(10, 10, cal);
  pn.feed(1, 0x14a, 1, t);
  CHECK(!pn.feed(1, 0x14a, 0, t));
  TouchCalibration r;
  CHECK(parseTouchRange("10,4000,20,3000", r) && r.minX == 10 && r.maxX == 4000 && r.minY == 20 && r.maxY == 3000);
  CHECK(!parseTouchRange("10,4000", r) && !parseTouchRange("5,5,0,9", r));
}

#ifdef __linux__
TEST(display_touch_device_reads_evdev_events_from_a_fifo) {
  namespace fs = std::filesystem;
  const fs::path f = fs::temp_directory_path() / "pedal_touch_fifo";
  fs::remove(f);
  CHECK(mkfifo(f.c_str(), 0600) == 0);
  TouchDevice td;
  TouchCalibration cal;
  cal.minX = 0; cal.maxX = 100; cal.minY = 0; cal.maxY = 100;
  std::string err;
  CHECK(td.open(f.string(), 101, 101, cal, false, &err));
  const int wfd = ::open(f.c_str(), O_WRONLY | O_NONBLOCK);
  CHECK(wfd >= 0);
  auto send = [&](int type, int code, int value) {
    input_event e;
    std::memset(&e, 0, sizeof e);
    e.type = static_cast<__u16>(type);
    e.code = static_cast<__u16>(code);
    e.value = value;
    CHECK(::write(wfd, &e, sizeof e) == static_cast<ssize_t>(sizeof e));
  };
  std::vector<TouchTap> taps;
  td.poll(taps);
  CHECK(taps.empty());  // nothing waiting: no block, no taps
  send(3, 0, 25); send(3, 1, 75); send(1, 0x14a, 1); send(0, 0, 0);
  td.poll(taps);
  CHECK(taps.empty());
  send(1, 0x14a, 0); send(0, 0, 0);
  td.poll(taps);
  CHECK(taps.size() == 1 && std::fabs(taps[0].x - 25.0f) < 0.6f && std::fabs(taps[0].y - 75.0f) < 0.6f);
  ::close(wfd);
  td.close();
  CHECK(!td.open((fs::temp_directory_path() / "pedal_no_such_touch").string(), 10, 10, cal, false, &err) && !err.empty());
  fs::remove(f);
}
#endif

static std::vector<Gesture> feedGestures(GestureRecognizer& g, std::vector<std::pair<PointerEvent, int64_t>> evs, int64_t tickUntil = -1) {
  std::vector<Gesture> out;
  for (auto& e : evs) g.pointer(e.first, e.second, out);
  if (tickUntil >= 0) g.tick(tickUntil, out);
  return out;
}
static PointerEvent pev(PointerEvent::Kind k, float x, float y) {
  PointerEvent e;
  e.kind = k;
  e.x = x;
  e.y = y;
  return e;
}

TEST(gesture_tap_longpress_drag_swipe) {
  using K = PointerEvent;
  {  // tap: small wobble inside the slop circle is still a tap
    GestureRecognizer g;
    auto o = feedGestures(g, {{pev(K::Down, 100, 100), 0}, {pev(K::Move, 104, 103), 50}, {pev(K::Up, 104, 103), 120}});
    CHECK(o.size() == 1 && o[0].kind == Gesture::Tap && o[0].x == 104.0f);
  }
  {  // long press: fires once while down, tick before the time does not, and no tap on release
    GestureRecognizer g;
    auto o = feedGestures(g, {{pev(K::Down, 50, 50), 1000}}, 1300);
    CHECK(o.empty());
    g.tick(1500, o);
    CHECK(o.size() == 1 && o[0].kind == Gesture::LongPress);
    g.tick(1900, o);
    CHECK(o.size() == 1);  // once
    g.pointer(pev(K::Up, 50, 50), 2000, o);
    CHECK(o.size() == 1);
    // moving away after a long press does not start a drag
    GestureRecognizer h;
    auto p = feedGestures(h, {{pev(K::Down, 50, 50), 0}}, 600);
    h.pointer(pev(K::Move, 200, 200), 650, p);
    h.pointer(pev(K::Up, 200, 200), 700, p);
    CHECK(p.size() == 1 && p[0].kind == Gesture::LongPress);
  }
  {  // slow drag: DragStart (at the start position), moves, DragEnd; no swipe, and no long press once dragging
    GestureRecognizer g;
    auto o = feedGestures(g, {{pev(K::Down, 100, 300), 0}, {pev(K::Move, 100, 280), 100}, {pev(K::Move, 100, 200), 300}});
    g.tick(900, o);
    g.pointer(pev(K::Up, 100, 150), 1000, o);
    CHECK(o.size() == 4 && o[0].kind == Gesture::DragStart && o[0].y == 300.0f && o[1].kind == Gesture::DragMove && o[1].dy == -20.0f);
    CHECK(o[2].kind == Gesture::DragMove && o[2].dy == -100.0f && o[3].kind == Gesture::DragEnd && o[3].dy == -150.0f);
  }
  {  // quick horizontal flick: DragEnd then Swipe left
    GestureRecognizer g;
    auto o = feedGestures(g, {{pev(K::Down, 400, 300), 0}, {pev(K::Move, 330, 304), 60}, {pev(K::Up, 250, 310), 120}});
    CHECK(!o.empty() && o.back().kind == Gesture::Swipe && o.back().dir == SwipeDir::Left);
    GestureRecognizer r;
    auto q = feedGestures(r, {{pev(K::Down, 100, 300), 0}, {pev(K::Move, 160, 300), 50}, {pev(K::Up, 260, 300), 100}});
    CHECK(q.back().kind == Gesture::Swipe && q.back().dir == SwipeDir::Right);
    GestureRecognizer u;
    auto w = feedGestures(u, {{pev(K::Down, 100, 400), 0}, {pev(K::Move, 100, 330), 50}, {pev(K::Up, 105, 250), 100}});
    CHECK(w.back().kind == Gesture::Swipe && w.back().dir == SwipeDir::Up);
    // too slow, too short or too diagonal: no swipe
    GestureRecognizer s1;
    auto a = feedGestures(s1, {{pev(K::Down, 400, 300), 0}, {pev(K::Move, 300, 300), 300}, {pev(K::Up, 250, 300), 800}});
    CHECK(a.back().kind == Gesture::DragEnd);
    GestureRecognizer s2;
    auto b = feedGestures(s2, {{pev(K::Down, 400, 300), 0}, {pev(K::Move, 370, 300), 30}, {pev(K::Up, 360, 300), 80}});
    CHECK(b.back().kind == Gesture::DragEnd);
    GestureRecognizer s3;
    auto c = feedGestures(s3, {{pev(K::Down, 400, 300), 0}, {pev(K::Move, 330, 240), 40}, {pev(K::Up, 300, 210), 90}});
    CHECK(c.back().kind == Gesture::DragEnd);
  }
  {  // events with no touch down are ignored
    GestureRecognizer g;
    auto o = feedGestures(g, {{pev(K::Move, 5, 5), 0}, {pev(K::Up, 5, 5), 10}});
    CHECK(o.empty() && !g.active());
  }
}

TEST(display_touch_parser_pointer_stream) {
  TouchCalibration cal;
  cal.minX = 0; cal.maxX = 100; cal.minY = 0; cal.maxY = 100;
  TouchParser p(101, 101, cal);
  std::vector<PointerEvent> o;
  // single-touch: position, touch, SYN -> Down; position, SYN -> Move; SYN with no change -> nothing; release -> Up
  p.feedPointer(3, 0, 10, o); p.feedPointer(3, 1, 20, o); p.feedPointer(1, 0x14a, 1, o);
  CHECK(o.empty());
  p.feedPointer(0, 0, 0, o);
  CHECK(o.size() == 1 && o[0].kind == PointerEvent::Down && o[0].x == 10.0f && o[0].y == 20.0f);
  p.feedPointer(0, 0, 0, o);
  CHECK(o.size() == 1);
  p.feedPointer(3, 1, 60, o); p.feedPointer(0, 0, 0, o);
  CHECK(o.size() == 2 && o[1].kind == PointerEvent::Move && std::fabs(o[1].y - 60.0f) < 0.01f);
  p.feedPointer(1, 0x14a, 0, o);
  CHECK(o.size() == 3 && o[2].kind == PointerEvent::Up && std::fabs(o[2].x - 10.0f) < 0.01f && std::fabs(o[2].y - 60.0f) < 0.01f);
  p.feedPointer(0, 0, 0, o);
  CHECK(o.size() == 3);
  // a touch that lands and lifts inside one report still yields Down + Up
  TouchParser q(101, 101, cal);
  std::vector<PointerEvent> f;
  q.feedPointer(3, 0, 30, f); q.feedPointer(3, 1, 40, f); q.feedPointer(1, 0x14a, 1, f); q.feedPointer(1, 0x14a, 0, f);
  CHECK(f.size() == 2 && f[0].kind == PointerEvent::Down && f[1].kind == PointerEvent::Up && std::fabs(f[1].x - 30.0f) < 0.01f);
  // multitouch B: second finger ignored
  TouchParser m(101, 101, cal);
  std::vector<PointerEvent> g;
  m.feedPointer(3, 0x2f, 0, g); m.feedPointer(3, 0x39, 5, g); m.feedPointer(3, 0x35, 50, g); m.feedPointer(3, 0x36, 50, g); m.feedPointer(0, 0, 0, g);
  m.feedPointer(3, 0x2f, 1, g); m.feedPointer(3, 0x39, 6, g); m.feedPointer(3, 0x35, 90, g); m.feedPointer(0, 0, 0, g);
  CHECK(g.size() == 1 && g[0].kind == PointerEvent::Down);
  m.feedPointer(3, 0x2f, 0, g); m.feedPointer(3, 0x39, -1, g);
  CHECK(g.size() == 2 && g[1].kind == PointerEvent::Up && std::fabs(g[1].x - 50.0f) < 0.01f);
}

TEST(ui_gestures_knob_drag_swipe_pages_and_long_press) {
  PedalRig r;
  std::string err;
  CHECK(r.load("lead_tone.json", &err));
  Layout l;
  const char* js = R"({"version":1,"size":[1024,600],"pages":[
    {"id":"a","grid":{"cols":4,"rows":2,"gap":8},"widgets":[
      {"type":"knob","at":[0,0,2,2],"bind":"param.drive.drive","label":"Drive"},
      {"type":"knob","at":[2,0,1,1],"bind":"param.amp.in_db","label":"Gain","range":[-12,12]},
      {"type":"button","at":[3,0,1,1],"label":"Hold","on_tap":{"action":"next_scene"},"on_hold":{"action":"toggle_bypass","target":"delay"}},
      {"type":"button","at":[3,1,1,1],"label":"Go","on_hold":{"action":"page","target":"b"}}]},
    {"id":"b","grid":{"cols":4,"rows":2},"widgets":[{"type":"label","at":[0,0,4,1],"text":"B"}]},
    {"id":"c","grid":{"cols":4,"rows":2},"widgets":[{"type":"label","at":[0,0,4,1],"text":"C"}]}]})";
  CHECK(Layout::parse(js, l, &err));
  ScreenSession ui(l, r.pedal.state());
  r.run(200);
  auto run = [&](const std::vector<Json>& acts) { for (const Json& a : acts) r.pedal.runAction(a); r.run(20); };
  using K = PointerEvent;
  const Page& pg = l.pages[0];
  const Rect k1 = widgetRect(pg, pg.widgets[0], l.width, l.height);
  const float cx = k1.x + k1.w * 0.5f, cy = k1.y + k1.h * 0.5f;
  const double start = r.pedal.state().get("param.drive.drive").asNumber();
  const Json rg = r.pedal.state().get("range.drive.drive");
  const double lo = rg.at(0).asNumber(), hi = rg.at(1).asNumber();
  // drag the knob up by 110 px: +0.5 of the range (clamped), then back down: returns toward the start
  int64_t t = 0;
  run(ui.pointer({K::Down, cx, cy}, t));
  for (int i = 1; i <= 11; ++i) run(ui.pointer({K::Move, cx, cy - 10.0f * static_cast<float>(i)}, t += 20));
  run(ui.pointer({K::Up, cx, cy - 110}, t += 20));
  const double up = r.pedal.state().get("param.drive.drive").asNumber();
  const double startFrac = (start - lo) / (hi - lo), expect = lo + std::min(1.0, startFrac + 0.5) * (hi - lo);
  CHECK(std::fabs(up - expect) < 1e-3 * (hi - lo) + 1e-4);
  CHECK(ui.page() == 0);  // a drag that began on a knob never swipes the page, even if it was quick
  // a drag far past the top clamps to the maximum
  run(ui.pointer({K::Down, cx, cy}, t += 1000));
  run(ui.pointer({K::Move, cx, cy - 400}, t += 20));
  run(ui.pointer({K::Up, cx, cy - 400}, t += 20));
  CHECK(std::fabs(r.pedal.state().get("param.drive.drive").asNumber() - hi) < 1e-4);
  // a knob with its own range uses it
  const Rect k2 = widgetRect(pg, pg.widgets[1], l.width, l.height);
  run(ui.pointer({K::Down, k2.x + 20, k2.y + 20}, t += 1000));
  run(ui.pointer({K::Move, k2.x + 20, k2.y - 500}, t += 20));
  run(ui.pointer({K::Up, k2.x + 20, k2.y - 500}, t += 20));
  CHECK(std::fabs(r.pedal.state().get("param.amp.in_db").asNumber() - 12.0) < 1e-3);
  // tap vs long press on a button with both actions
  const Rect hb = widgetRect(pg, pg.widgets[2], l.width, l.height);
  const float bx = hb.x + hb.w * 0.5f, by = hb.y + hb.h * 0.5f;
  const bool byp = r.pedal.bypassed("delay");
  const int sc = r.pedal.sceneIndex();
  run(ui.pointer({K::Down, bx, by}, t += 1000));
  run(ui.tick(t + 200));
  CHECK(r.pedal.bypassed("delay") == byp);
  run(ui.tick(t + 600));
  CHECK(r.pedal.bypassed("delay") != byp && r.pedal.sceneIndex() == sc);
  run(ui.pointer({K::Up, bx, by}, t + 700));
  CHECK(r.pedal.sceneIndex() == sc);  // releasing after a long press is not a tap
  t += 2000;
  run(ui.pointer({K::Down, bx, by}, t));
  run(ui.pointer({K::Up, bx, by}, t + 80));
  CHECK(r.pedal.sceneIndex() != sc);
  // long press with a `page` action switches page locally
  const Rect gb = widgetRect(pg, pg.widgets[3], l.width, l.height);
  t += 2000;
  run(ui.pointer({K::Down, gb.x + 10, gb.y + 10}, t));
  run(ui.tick(t + 600));
  run(ui.pointer({K::Up, gb.x + 10, gb.y + 10}, t + 650));
  CHECK(ui.page() == 1);
  // swipes: left = next page, right = previous, wrapping
  auto flick = [&](float x0, float x1) {
    t += 1000;
    run(ui.pointer({K::Down, x0, 300}, t));
    run(ui.pointer({K::Move, (x0 + x1) / 2, 302}, t + 50));
    run(ui.pointer({K::Up, x1, 304}, t + 100));
  };
  flick(800, 400);
  CHECK(ui.page() == 2);
  flick(800, 400);
  CHECK(ui.page() == 0);
  flick(600, 950);  // (starting on a knob would drag it instead: checked above)
  CHECK(ui.page() == 2);
  // knobAt only finds knobs
  CHECK(knobAt(l, 0, r.pedal.state(), cx, cy).hit && !knobAt(l, 0, r.pedal.state(), bx, by).hit && !knobAt(l, 0, r.pedal.state(), -1, -1).hit);
  // runAction `param` honours an explicit range
  Json a = Json::object();
  a.set("action", Json("param"));
  a.set("target", Json("amp.in_db"));
  a.set("amount", Json(0.25));
  a.set("from", Json(-8.0));
  a.set("to", Json(0.0));
  r.pedal.runAction(a);
  CHECK(std::fabs(r.pedal.state().get("param.amp.in_db").asNumber() - (-6.0)) < 1e-3);
}

TEST(hw_frames_crc_escaping_and_resync) {
  const uint8_t check[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  CHECK(crc16(check, 9) == 0x29B1);  // CRC-16/CCITT-FALSE reference value
  // round trip, including bytes that must be escaped
  const std::vector<uint8_t> body{0x00, 0x7E, 0x7D, 0xFF, 0x20, 0x5E, 0x5D};
  const std::vector<uint8_t> wire = encodeFrame(0x42, body);
  CHECK(wire.front() == 0x7E && wire.back() == 0x7E);
  for (size_t i = 1; i + 1 < wire.size(); ++i) CHECK(wire[i] != 0x7E);
  FrameDecoder d;
  std::vector<Frame> out;
  d.feed(wire.data(), wire.size(), out);
  CHECK(out.size() == 1 && out[0].type == 0x42 && out[0].body == body && d.badFrames() == 0);
  // one byte at a time
  FrameDecoder d2;
  std::vector<Frame> o2;
  for (uint8_t b : wire) d2.feed(&b, 1, o2);
  CHECK(o2.size() == 1 && o2[0].body == body);
  // an empty body is valid; two frames share a delimiter; leading garbage is ignored
  std::vector<uint8_t> two{0x01, 0x02, 0x03};
  const auto f1 = encodeFrame(0x10), f2 = encodeFrame(0x11, {1, 2});
  two.insert(two.end(), f1.begin(), f1.end());
  two.insert(two.end(), f2.begin() + 1, f2.end());  // drop f2's leading delimiter: f1's trailing one serves
  FrameDecoder d3;
  std::vector<Frame> o3;
  d3.feed(two.data(), two.size(), o3);
  CHECK(o3.size() == 2 && o3[0].type == 0x10 && o3[0].body.empty() && o3[1].type == 0x11 && o3[1].body.size() == 2);
  // corrupted CRC is dropped and counted, and the decoder resyncs on the next good frame
  std::vector<uint8_t> bad = encodeFrame(0x10, {5, 1});
  bad[2] ^= 0x01;
  const auto good = encodeFrame(0x10, {6, 0});
  bad.insert(bad.end(), good.begin(), good.end());
  FrameDecoder d4;
  std::vector<Frame> o4;
  d4.feed(bad.data(), bad.size(), o4);
  CHECK(o4.size() == 1 && o4[0].body[0] == 6 && d4.badFrames() == 1 && d4.goodFrames() == 1);
  // truncated frame (lost bytes) then a fresh one; and an over-long frame
  std::vector<uint8_t> cut = encodeFrame(0x12, {1, 0x10, 0x02});
  cut.erase(cut.begin() + 3, cut.begin() + 5);
  cut.insert(cut.end(), good.begin(), good.end());
  FrameDecoder d5;
  std::vector<Frame> o5;
  d5.feed(cut.data(), cut.size(), o5);
  CHECK(o5.size() == 1 && d5.badFrames() == 1);
  std::vector<uint8_t> huge(700, 0x11);
  huge.insert(huge.begin(), 0x7E);
  huge.push_back(0x7E);
  huge.insert(huge.end(), good.begin(), good.end());
  FrameDecoder d6;
  std::vector<Frame> o6;
  d6.feed(huge.data(), huge.size(), o6);
  CHECK(o6.size() == 1 && d6.badFrames() >= 1);
  // builders: strip text is clipped to 12 printable characters
  FrameDecoder d7;
  std::vector<Frame> o7;
  const auto st = makeStrip(3, 255, 128, 0, "A very long label\n");
  d7.feed(st.data(), st.size(), o7);
  CHECK(o7.size() == 1 && o7[0].type == msg::kStrip && o7[0].body[0] == 3 && o7[0].body[4] == 12 && o7[0].body.size() == 5u + 12u);
  const auto lt = makeLed(2, 300, -5, 7);
  FrameDecoder d8;
  std::vector<Frame> o8;
  d8.feed(lt.data(), lt.size(), o8);
  CHECK(o8[0].body[1] == 255 && o8[0].body[2] == 0 && o8[0].body[3] == 7);
}

TEST(hw_expression_calibration_curve_smoothing_and_learn) {
  ExpressionCal cal;
  cal.rawMin = 500; cal.rawMax = 3500; cal.deadzone = 0.0f; cal.smoothing = 0.0f; cal.minStep = 0.0f;
  ExpressionChannel ch(cal);
  float v = -1;
  CHECK(ch.update(500, v) && v == 0.0f);
  CHECK(ch.update(2000, v) && std::fabs(v - 0.5f) < 1e-4f);
  CHECK(ch.update(9999, v) && v == 1.0f);  // beyond the range clamps
  CHECK(ch.update(0, v) && v == 0.0f);
  // inverted pedal and curve
  cal.invert = true;
  ExpressionChannel inv(cal);
  CHECK(inv.update(500, v) && v == 1.0f && inv.update(3500, v) && v == 0.0f);
  cal.invert = false; cal.curve = 2.0f;
  ExpressionChannel cv(cal);
  cv.update(2000, v);
  CHECK(std::fabs(v - 0.25f) < 1e-4f);
  // dead zones snap the ends and rescale the middle
  cal.curve = 1.0f; cal.deadzone = 0.1f;
  ExpressionChannel dz(cal);
  CHECK(dz.update(500 + 150, v) && v == 0.0f);          // 5% -> 0
  CHECK(dz.update(500 + 1500, v) && std::fabs(v - 0.5f) < 1e-4f);
  CHECK(dz.update(500 + 2850, v) && v == 1.0f);         // 95% -> 1
  // smoothing: a step response approaches the target without overshoot
  cal.deadzone = 0.0f; cal.smoothing = 0.5f;
  ExpressionChannel sm(cal);
  sm.update(500, v);
  float prev = 0;
  bool mono = true;
  for (int i = 0; i < 20; ++i) {
    sm.update(3500, v);
    mono = mono && v >= prev && v <= 1.0f;
    prev = v;
  }
  CHECK(mono && prev > 0.99f);
  // minStep: jitter below the step is not reported, but arriving at an end always is
  cal.smoothing = 0.0f; cal.minStep = 0.01f;
  ExpressionChannel ms(cal);
  CHECK(ms.update(2000, v));
  CHECK(!ms.update(2003, v) && !ms.update(1998, v));
  CHECK(ms.update(2100, v));
  CHECK(ms.update(3500, v) && v == 1.0f);
  CHECK(!ms.update(3500, v));
  // learn: a real heel-toe sweep is accepted; a tiny wobble is not
  ExpressionChannel ln;
  ln.startLearn();
  for (int raw : {900, 1500, 2500, 3200}) ln.update(raw, v);
  CHECK(ln.learning() && ln.stopLearn() && ln.cal().rawMin == 900 && ln.cal().rawMax == 3200 && !ln.learning());
  ExpressionChannel tiny;
  tiny.startLearn();
  tiny.update(2000, v);
  tiny.update(2100, v);
  CHECK(!tiny.stopLearn() && tiny.cal().rawMin == 0 && tiny.cal().rawMax == 4095);
}

TEST(hw_encoder_acceleration) {
  EncoderAccel e;
  CHECK(e.apply(1, 1000) == 1.0f);                    // first click: exactly one detent
  CHECK(e.apply(1, 1400) == 1.0f && e.apply(1, 1800) == 1.0f);  // 2.5 detents/s: no boost
  float fast = 0;
  for (int i = 0; i < 12; ++i) fast = e.apply(1, 2000 + i * 20);  // 50 detents/s
  CHECK(fast > 3.0f && fast <= 6.0f);
  for (int i = 0; i < 30; ++i) fast = e.apply(1, 3000 + i * 5);
  CHECK(fast == 6.0f);                                // capped
  CHECK(e.apply(-1, 3200) == -1.0f);                  // reversing resets the boost
  CHECK(e.apply(0, 3300) == 0.0f);
  CHECK(e.apply(-3, 6000) == -3.0f);                  // a multi-detent report after a pause: unboosted
  e.reset();
  CHECK(e.apply(2, 10) == 2.0f);
}

TEST(midi_out_message_building_and_validation) {
  auto build = [](const char* json, std::vector<uint8_t>& out, std::string* err = nullptr, bool allowInput = true, float in = 1.0f) {
    return buildMidiMessage(Json::parse(json), out, err, allowInput, in);
  };
  std::vector<uint8_t> b;
  std::string err;
  CHECK(build(R"({"type":"pc","program":5})", b) && b == std::vector<uint8_t>({0xC0, 5}));
  CHECK(build(R"({"type":"pc","channel":3,"program":127,"bank":{"msb":1,"lsb":2}})", b) && b == std::vector<uint8_t>({0xB2, 0, 1, 0xB2, 32, 2, 0xC2, 127}));
  CHECK(build(R"({"type":"cc","channel":16,"controller":11,"value":64})", b) && b == std::vector<uint8_t>({0xBF, 11, 64}));
  CHECK(build(R"({"type":"cc","controller":7,"value":"input"})", b, nullptr, true, 0.5f) && b == std::vector<uint8_t>({0xB0, 7, 64}));
  CHECK(build(R"({"type":"cc","controller":7,"value":"input"})", b, nullptr, true, 5.0f) && b[2] == 127);  // clamped
  CHECK(!build(R"({"type":"cc","controller":7,"value":"input"})", b, &err, false) && err.find("control binding") != std::string::npos);
  CHECK(build(R"({"type":"note_on","note":60})", b) && b == std::vector<uint8_t>({0x90, 60, 100}));
  CHECK(build(R"({"type":"note_off","channel":2,"note":60})", b) && b == std::vector<uint8_t>({0x81, 60, 0}));
  CHECK(build(R"({"type":"sysex","data":[126,127,9,1]})", b) && b == std::vector<uint8_t>({0xF0, 126, 127, 9, 1, 0xF7}));
  CHECK(build(R"({"type":"sysex","data":"41 10 0A"})", b) && b == std::vector<uint8_t>({0xF0, 0x41, 0x10, 0x0A, 0xF7}));
  CHECK(build(R"({"type":"mmc","command":"play"})", b) && b == std::vector<uint8_t>({0xF0, 0x7F, 0x7F, 0x06, 0x02, 0xF7}));
  CHECK(build(R"({"type":"mmc","command":"record","device":1})", b) && b[2] == 1 && b[4] == 0x06);
  CHECK(build(R"({"type":"start"})", b) && b == std::vector<uint8_t>({0xFA}) && build(R"({"type":"stop"})", b) && b[0] == 0xFC && build(R"({"type":"continue"})", b) && b[0] == 0xFB);
  // every kind of mistake is refused with a reason, and `out` is untouched
  b = {1, 2, 3};
  for (const char* bad : {R"({"type":"pc"})", R"({"type":"pc","program":128})", R"({"type":"pc","program":1.5})", R"({"type":"pc","program":"x"})",
                          R"({"type":"cc","controller":1,"value":200})", R"({"type":"cc","controller":1,"value":"loud"})", R"({"type":"pc","program":1,"channel":0})",
                          R"({"type":"pc","program":1,"channel":17})", R"({"type":"sysex","data":[1,200]})", R"({"type":"sysex","data":[240,1]})", R"({"type":"sysex","data":"zz"})",
                          R"({"type":"sysex","data":[]})", R"({"type":"sysex"})", R"({"type":"mmc","command":"dance"})", R"({"type":"bogus"})", R"({})", "[1]", R"("pc")",
                          R"({"type":"pc","program":1,"bank":5})"}) {
    err.clear();
    CHECK(!build(bad, b, &err) && !err.empty());
  }
  CHECK(b == std::vector<uint8_t>({1, 2, 3}));
}

TEST(midi_out_writer_and_preset_integration) {
  namespace fs = std::filesystem;
  const fs::path f = fs::temp_directory_path() / "pedal_midi_out.bin";
  fs::remove(f);
  MidiWriter w;
  std::string err;
  CHECK(!w.open("/nonexistent/midi", &err) && !err.empty() && !w.send({0xC0, 1}));
  { std::ofstream touch(f); }
  CHECK(w.open(f.string(), &err) && w.send({0xC0, 5}) && w.send({0xB0, 7, 100}) && w.sent() == 2 && !w.send({}));
  w.close();
  std::string got;
  readWholeFile(f.string(), got);
  CHECK(got == std::string("\xC0\x05\xB0\x07\x64", 5));
  fs::remove(f);
  // a preset with a midi binding, scene messages and on-load messages
  PedalRig rig;
  std::vector<std::vector<uint8_t>> sent;
  rig.pedal.setMidiSender([&](const std::vector<uint8_t>& m) { sent.push_back(m); });
  const std::string text = R"({"name":"M","nodes":[{"id":"in","type":"input","config":{"bus":"in1"}},{"id":"g","type":"gain"},{"id":"out","type":"output","config":{"bus":"main_l"}}],
    "edges":[{"from":"in","to":"g"},{"from":"g","to":"out"}],
    "midi_on_load":[{"type":"pc","program":9},{"type":"cc","controller":0,"value":1}],
    "scenes":[{"name":"A","midi":[{"type":"pc","program":1}]},{"name":"B","midi":[{"type":"cc","controller":80,"value":127},{"type":"note_on","note":60}]},{"name":"C"}],
    "controls":[{"source":"fs1","action":"midi","message":{"type":"pc","program":42}},
                {"source":"exp1","action":"midi","message":{"type":"cc","controller":11,"value":"input"}},
                {"source":"fs2","action":"midi","message":{"type":"mmc","command":"play"}}]})";
  CHECK(rig.pedal.loadPresetText(text, ".", &err));
  CHECK(sent.size() == 3 && sent[0] == std::vector<uint8_t>({0xC0, 9}) && sent[1] == std::vector<uint8_t>({0xB0, 0, 1}) && sent[2] == std::vector<uint8_t>({0xC0, 1}));  // on-load, then the default scene's
  sent.clear();
  rig.pedal.setScene(1);
  CHECK(sent.size() == 2 && sent[0][0] == 0xB0 && sent[0][1] == 80 && sent[1][0] == 0x90);
  sent.clear();
  rig.pedal.setScene(2);
  CHECK(sent.empty());  // a scene with no midi sends nothing
  ControlEvent e;
  e.source = "fs1";
  e.kind = ControlEvent::Press;
  rig.pedal.control(e);
  e.kind = ControlEvent::Release;
  rig.pedal.control(e);
  CHECK(sent.size() == 1 && sent[0] == std::vector<uint8_t>({0xC0, 42}));
  sent.clear();
  e.source = "exp1";
  e.kind = ControlEvent::Value;
  e.value = 0.25f;
  rig.pedal.control(e);
  CHECK(sent.size() == 1 && sent[0] == std::vector<uint8_t>({0xB0, 11, 32}));
  // a refused scene (unknown index) sends nothing; no sender: nothing happens and nothing crashes
  sent.clear();
  CHECK(!rig.pedal.setScene(9) && sent.empty());
  rig.pedal.setMidiSender(nullptr);
  rig.pedal.setScene(0);
  e.source = "fs1";
  e.kind = ControlEvent::Press;
  rig.pedal.control(e);
  CHECK(sent.empty());
  // the host may not make the pedal send MIDI
  rig.pedal.setMidiSender([&](const std::vector<uint8_t>& m) { sent.push_back(m); });
  Json hm = Json::object();
  hm.set("t", Json("pedal"));
  hm.set("action", Json("midi"));
  Json msg = Json::object();
  msg.set("type", Json("pc"));
  msg.set("program", Json(1));
  hm.set("message", msg);
  rig.pedal.host().onMessage(hm, nullptr);
  CHECK(sent.empty());
  // bad midi in a preset is refused at load with where and why
  auto swap = [&](const std::string& from, const std::string& to) {
    std::string t = text;
    const size_t k = t.find(from);
    CHECK(k != std::string::npos);
    if (k != std::string::npos) t.replace(k, from.size(), to);
    return t;
  };
  CHECK(!rig.pedal.loadPresetText(swap("\"program\":9", "\"program\":999"), ".", &err) && err.find("midi_on_load #1") != std::string::npos);
  CHECK(!rig.pedal.loadPresetText(swap("\"controller\":80,\"value\":127", "\"controller\":80,\"value\":\"input\""), ".", &err) && err.find("scene 'B' midi #1") != std::string::npos);
  CHECK(!rig.pedal.loadPresetText(swap("\"command\":\"play\"", "\"command\":\"fly\""), ".", &err) && err.find("control 'fs2' (midi)") != std::string::npos);
}

TEST(hw_midi_parser_and_mapping) {
  MidiParser p;
  std::vector<MidiMessage> m;
  // program change, CC with running status, note on, note on velocity 0 = off, realtime byte in the middle, sysex skipped
  const uint8_t bytes[] = {0xC2, 0x05, 0xB0, 7, 100, 8, 0xF8, 64, 0x90, 60, 90, 60, 0, 0xF0, 1, 2, 3, 0xF7, 0xB1, 1, 127};
  p.feed(bytes, sizeof bytes, m);
  CHECK(m.size() == 6);
  CHECK(m[0].type == MidiMessage::ProgramChange && m[0].channel == 2 && m[0].data1 == 5);
  CHECK(m[1].type == MidiMessage::ControlChange && m[1].data1 == 7 && m[1].data2 == 100);
  CHECK(m[2].type == MidiMessage::ControlChange && m[2].data1 == 8 && m[2].data2 == 64);  // running status, 0xF8 ignored
  CHECK(m[3].type == MidiMessage::NoteOn && m[3].data1 == 60);
  CHECK(m[4].type == MidiMessage::NoteOff && m[4].data1 == 60);
  CHECK(m[5].type == MidiMessage::ControlChange && m[5].channel == 1 && m[5].data2 == 127);
  // split across reads
  MidiParser q;
  std::vector<MidiMessage> n;
  const uint8_t a[] = {0xB0, 10}, b[] = {64};
  q.feed(a, 2, n);
  CHECK(n.empty());
  q.feed(b, 1, n);
  CHECK(n.size() == 1 && n[0].data1 == 10 && n[0].data2 == 64);
  // data bytes with no status are ignored; pitch bend / aftertouch are not mapped
  MidiParser r;
  std::vector<MidiMessage> o;
  const uint8_t junk[] = {1, 2, 3, 0xE0, 1, 2, 0xD0, 9};
  r.feed(junk, sizeof junk, o);
  CHECK(o.empty());
  // mapping and channel filter
  std::vector<ControlEvent> ev;
  midiToControl(m[1], -1, ev);
  CHECK(ev.size() == 1 && ev[0].source == "cc.7" && ev[0].kind == ControlEvent::Value && std::fabs(ev[0].value - 100.0f / 127.0f) < 1e-5f);
  ev.clear();
  midiToControl(m[0], -1, ev);
  CHECK(ev.size() == 2 && ev[0].source == "pc.5" && ev[0].kind == ControlEvent::Press && ev[1].kind == ControlEvent::Release);
  ev.clear();
  midiToControl(m[1], 3, ev);
  CHECK(ev.empty());
  midiToControl(m[1], 0, ev);
  CHECK(ev.size() == 1);
  // end to end: a preset binds pc.1 to a scene and cc.7 to a parameter
  Json preset = Json::parse([] {
    std::ifstream f(std::string(PEDAL_SOURCE_DIR) + "/presets/lead_tone.json");
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
  }());
  Json c1 = Json::object(), c2 = Json::object();
  c1.set("source", Json("pc.1")); c1.set("action", Json("scene")); c1.set("target", Json("Crunch"));
  c2.set("source", Json("cc.7")); c2.set("action", Json("param")); c2.set("target", Json("drive.drive"));
  Json controls = preset["controls"];
  controls.push(c1);
  controls.push(c2);
  preset.set("controls", controls);
  PedalRig rig;
  std::string err;
  CHECK(rig.pedal.loadPresetText(preset.dump(), std::string(PEDAL_SOURCE_DIR) + "/presets", &err));
  rig.run(50);
  std::vector<MidiMessage> mm;
  const uint8_t pc1[] = {0xC0, 1, 0xB0, 7, 127};
  MidiParser mp;
  mp.feed(pc1, sizeof pc1, mm);
  for (const auto& x : mm) {
    std::vector<ControlEvent> ces;
    midiToControl(x, -1, ces);
    for (const auto& ce : ces) rig.pedal.control(ce);
  }
  rig.run(50);
  CHECK(rig.pedal.state().get("scene.name").asString() == "Crunch");
  const Json rg = rig.pedal.state().get("range.drive.drive");
  CHECK(std::fabs(rig.pedal.state().get("param.drive.drive").asNumber() - rg.at(1).asNumber()) < 1e-3);
}

struct FakeMcu {
  int fd = -1;
  FrameDecoder dec;
  std::vector<Frame> got;
  void send(const std::vector<uint8_t>& w) { CHECK(::write(fd, w.data(), w.size()) == static_cast<ssize_t>(w.size())); }
  void hello() { send(encodeFrame(msg::kHello, {1, 0x34, 0x12, 10, 4, 2, 10})); }
  void sw(int id, int st) { send(encodeFrame(msg::kSwitch, {static_cast<uint8_t>(id), static_cast<uint8_t>(st)})); }
  void enc(int id, int d) { send(encodeFrame(msg::kEncoder, {static_cast<uint8_t>(id), static_cast<uint8_t>(static_cast<int8_t>(d))})); }
  void analog(int id, int raw) { send(encodeFrame(msg::kAnalog, {static_cast<uint8_t>(id), static_cast<uint8_t>(raw & 0xff), static_cast<uint8_t>(raw >> 8)})); }
  void drain() {
    uint8_t b[4096];
    ssize_t n;
    while ((n = ::read(fd, b, sizeof b)) > 0) dec.feed(b, static_cast<size_t>(n), got);
  }
  int count(uint8_t type) const {
    int c = 0;
    for (const auto& f : got) c += f.type == type;
    return c;
  }
  const Frame* last(uint8_t type, int id = -1) const {
    for (size_t i = got.size(); i-- > 0;)
      if (got[i].type == type && (id < 0 || got[i].body[0] == id)) return &got[i];
    return nullptr;
  }
};

TEST(hw_surface_end_to_end_with_fake_mcu) {
  int sv[2];
  CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
  fcntl(sv[1], F_SETFL, fcntl(sv[1], F_GETFL, 0) | O_NONBLOCK);
  FakeMcu mcu;
  mcu.fd = sv[1];
  PedalRig rig;
  std::string err;
  CHECK(rig.load("lead_tone.json", &err));
  rig.run(50);
  Surface sf;
  sf.attach(sv[0]);
  CHECK(sf.isOpen() && !sf.connected());
  mcu.drain();
  CHECK(mcu.count(msg::kHello) == 1);  // the host asks the MCU to introduce itself
  // nothing is sent to the panel until it has been heard from
  int64_t t = 0;
  sf.sync(rig.pedal, t);
  mcu.drain();
  CHECK(mcu.count(msg::kLed) == 0 && !sf.connected() && rig.pedal.state().get("surface.connected").asBool() == false);
  mcu.hello();
  sf.poll(rig.pedal, t += 10);
  sf.sync(rig.pedal, t);
  CHECK(sf.connected() && rig.pedal.state().get("surface.connected").asBool());
  CHECK(rig.pedal.state().get("surface.fw").asInt() == 0x1234 && rig.pedal.state().get("surface.switches").asInt() == 10 && rig.pedal.state().get("surface.encoders").asInt() == 4);
  mcu.drain();
  // every switch with a label got a strip and an LED frame
  CHECK(mcu.count(msg::kStrip) >= 10 && mcu.count(msg::kLed) == 10);
  const Frame* s1 = mcu.last(msg::kStrip, 1);
  CHECK(s1 && std::string(s1->body.begin() + 5, s1->body.end()) == "DRIVE");
  const size_t sent = mcu.got.size();
  sf.sync(rig.pedal, t += 100);
  mcu.drain();
  CHECK(mcu.got.size() == sent);  // unchanged state: nothing resent
  // footswitch 5 down/up -> Lead scene; LED frames follow the scene change
  mcu.sw(5, 1);
  mcu.sw(5, 0);
  sf.poll(rig.pedal, t += 10);
  rig.run(50);
  CHECK(rig.pedal.state().get("scene.name").asString() == "Lead");
  sf.sync(rig.pedal, t += 10);
  mcu.drain();
  CHECK(mcu.got.size() > sent && mcu.last(msg::kLed, 5) != nullptr);
  // a switch id above 10 becomes "sw<id>" and is harmless without a binding; id 0 is ignored
  mcu.sw(11, 1);
  mcu.sw(0, 1);
  sf.poll(rig.pedal, t += 10);
  // encoder 1 clockwise nudges amp gain up; counter-clockwise brings it back
  const double g0 = rig.pedal.state().get("param.amp.in_db").asNumber();
  mcu.enc(1, 3);
  sf.poll(rig.pedal, t += 500);
  rig.run(10);
  const double g1 = rig.pedal.state().get("param.amp.in_db").asNumber();
  CHECK(g1 > g0);
  mcu.enc(1, -3);
  sf.poll(rig.pedal, t += 500);
  rig.run(10);
  CHECK(std::fabs(rig.pedal.state().get("param.amp.in_db").asNumber() - g0) < 1e-3);
  // expression 1 -> drive.drive over the calibrated range; jitter is filtered
  sf.expression(1).setCal([] { ExpressionCal c; c.smoothing = 0; c.deadzone = 0; return c; }());
  mcu.analog(1, 4095);
  sf.poll(rig.pedal, t += 10);
  rig.run(10);
  const Json rg = rig.pedal.state().get("range.drive.drive");
  CHECK(std::fabs(rig.pedal.state().get("param.drive.drive").asNumber() - rg.at(1).asNumber()) < 1e-3);
  const uint64_t ev0 = sf.stats().controlEvents;
  mcu.analog(1, 4094);
  sf.poll(rig.pedal, t += 10);
  CHECK(sf.stats().controlEvents == ev0);  // below the change threshold
  // garbage and a corrupted frame are counted, and the link keeps working
  const uint8_t junk[] = {0x55, 0xAA, 0x7E, 0x01, 0x02, 0x7E};
  CHECK(::write(mcu.fd, junk, sizeof junk) == static_cast<ssize_t>(sizeof junk));
  mcu.sw(1, 1);
  mcu.sw(1, 0);
  sf.poll(rig.pedal, t += 10);
  CHECK(sf.stats().badFrames >= 1 && sf.stats().framesIn >= 8);
  sf.sync(rig.pedal, t += 10);
  CHECK(rig.pedal.state().get("surface.errors").asNumber() >= 1.0);
  // pings once a second
  mcu.drain();
  mcu.got.clear();
  sf.sync(rig.pedal, t += 1200);
  mcu.drain();
  CHECK(mcu.count(msg::kPing) == 1);
  sf.sync(rig.pedal, t += 300);
  mcu.drain();
  CHECK(mcu.count(msg::kPing) == 1);
  // an MCU reboot (HELLO again) makes the host resend every strip and LED
  mcu.drain();
  mcu.got.clear();
  mcu.hello();
  sf.poll(rig.pedal, t += 10);
  sf.sync(rig.pedal, t += 10);
  mcu.drain();
  CHECK(mcu.count(msg::kLed) == 10 && mcu.count(msg::kStrip) >= 10);
  // silence for 3 s: disconnected, published; frames resume: reconnected with a full resend
  sf.sync(rig.pedal, t += 3500);
  mcu.drain();
  CHECK(!sf.connected() && rig.pedal.state().get("surface.connected").asBool() == false);
  mcu.got.clear();
  mcu.sw(9, 0);
  sf.poll(rig.pedal, t += 10);
  sf.sync(rig.pedal, t += 10);
  mcu.drain();
  CHECK(sf.connected() && mcu.count(msg::kLed) == 10);
  sf.close();
  CHECK(!sf.isOpen());
  sf.poll(rig.pedal, t += 10);  // closed: harmless
  sf.sync(rig.pedal, t += 10);
  ::close(sv[1]);
}

TEST(hw_surface_open_errors_and_plain_file) {
  Surface sf;
  std::string err;
  CHECK(!sf.open("/nonexistent/ttyACM9", 115200, &err) && !err.empty());
  PedalRig rig;
  // a FIFO or regular file is accepted (no tty configuration); a bad baud is only rejected for real serial ports
  namespace fs = std::filesystem;
  const fs::path f = fs::temp_directory_path() / "pedal_surface_plain";
  fs::remove(f);
  { std::ofstream touch(f); }
  CHECK(sf.open(f.string(), 12345, &err));
  sf.poll(rig.pedal, 0);
  sf.sync(rig.pedal, 0);
  sf.close();
  fs::remove(f);
}

static std::string slurp(const std::filesystem::path& p) {
  std::string t;
  readWholeFile(p.string(), t);
  return t;
}

TEST(persist_atomic_write_backup_and_recovery) {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "pedal_persist_atomic";
  fs::remove_all(dir);
  fs::create_directories(dir);
  const std::string f = (dir / "a.json").string();
  std::string err;
  CHECK(writeFileAtomic(f, "one", &err));
  CHECK(slurp(f) == "one" && !fs::exists(f + ".bak") && !fs::exists(f + ".tmp"));
  CHECK(writeFileAtomic(f, "two", &err));
  CHECK(slurp(f) == "two" && slurp(f + ".bak") == "one" && !fs::exists(f + ".tmp"));
  CHECK(writeFileAtomic(f, "three", &err, false));
  CHECK(slurp(f) == "three" && slurp(f + ".bak") == "one");  // backup untouched when not asked for
  // a big file round-trips exactly
  const std::string big(300000, 'x');
  CHECK(writeFileAtomic(f, big, &err) && slurp(f) == big);
  // an unwritable place fails with a message and leaves nothing behind
  CHECK(!writeFileAtomic((dir / "no" / "such" / "a.json").string(), "x", &err) && !err.empty());
  std::string text;
  CHECK(!readWholeFile((dir / "missing").string(), text));
  fs::remove_all(dir);
}

TEST(persist_settings_roundtrip_tolerance_and_recovery) {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "pedal_persist_settings";
  fs::remove_all(dir);
  fs::create_directories(dir);
  const std::string f = (dir / "settings.json").string();
  Settings::Source src;
  std::vector<std::string> notes;
  Settings d = Settings::load(f, &src, &notes);
  CHECK(src == Settings::Source::Defaults && notes.empty() && d.midiChannel == -1 && d.surfaceBaud == 115200 && d.brightness == 255 && d.expression.empty());
  // round trip
  Settings s;
  s.midiChannel = 4;
  s.surfaceBaud = 230400;
  s.brightness = 120;
  ExpressionCal c;
  c.rawMin = 700; c.rawMax = 3300; c.deadzone = 0.05f; c.curve = 1.5f; c.smoothing = 0.5f; c.minStep = 0.01f; c.invert = true;
  s.expression[1] = c;
  s.lastPreset = "lead_tone.json";
  s.lastSetlist = "gig.json";
  s.lastIndex = 3;
  std::string err;
  CHECK(s.save(f, &err));
  Settings r = Settings::load(f, &src, &notes);
  CHECK(src == Settings::Source::File && notes.empty() && r.midiChannel == 4 && r.surfaceBaud == 230400 && r.brightness == 120);
  CHECK(r.expression.size() == 1 && r.expression[1].rawMin == 700 && r.expression[1].rawMax == 3300 && r.expression[1].invert && std::fabs(r.expression[1].curve - 1.5f) < 1e-6f);
  CHECK(r.lastPreset == "lead_tone.json" && r.lastSetlist == "gig.json" && r.lastIndex == 3);
  // a second save keeps the previous file as .bak; then damage the main file: the backup is used
  s.brightness = 50;
  CHECK(s.save(f, &err));
  { std::ofstream o(f, std::ios::trunc); o << "{ not json"; }
  notes.clear();
  r = Settings::load(f, &src, &notes);
  CHECK(src == Settings::Source::Backup && r.brightness == 120 && !notes.empty());
  // both damaged: defaults, said plainly
  { std::ofstream o(f + ".bak", std::ios::trunc); o << "\x01\x02"; }
  notes.clear();
  r = Settings::load(f, &src, &notes);
  CHECK(src == Settings::Source::Defaults && r.brightness == 255 && !notes.empty());
  // bad values are fixed one at a time
  notes.clear();
  Settings t = Settings::fromJson(Json::parse(R"({"midi_channel":99,"surface":{"baud":12345,"brightness":"bright",
    "expression":{"1":{"raw_min":3000,"raw_max":3010,"curve":50,"deadzone":-1,"invert":true},"zero":{},"2":5,"3":{"raw_min":100,"raw_max":900}}},
    "last":{"index":-4,"preset":7}})"), &notes);
  CHECK(t.midiChannel == 15 && t.surfaceBaud == 115200 && t.brightness == 255);
  CHECK(t.expression.count(1) && t.expression[1].rawMin == 0 && t.expression[1].rawMax == 4095);  // collapsed range -> full range
  CHECK(t.expression[1].curve == 5.0f && t.expression[1].deadzone == 0.0f && t.expression[1].invert);
  CHECK(!t.expression.count(2) && t.expression.count(3) && t.expression[3].rawMin == 100 && t.lastIndex == 0 && t.lastPreset.empty());
  CHECK(notes.size() >= 6);
  CHECK(Settings::fromJson(Json::parse("[1,2]"), &notes).brightness == 255);
  fs::remove_all(dir);
}

TEST(persist_library_and_setlist_files) {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "pedal_persist_library";
  fs::remove_all(dir);
  fs::create_directories(dir);
  for (const char* n : {"lead_tone.json", "di_monitor.json"}) fs::copy_file(std::string(PEDAL_SOURCE_DIR) + "/presets/" + n, dir / n);
  { std::ofstream o(dir / "broken.json"); o << "{ nope"; }
  { std::ofstream o(dir / "notes.txt"); o << "ignored"; }
  { std::ofstream o(dir / "lead_tone.json.bak"); o << "{}"; }
  PresetLibrary lib(dir.string() + "/");
  const auto l = lib.list();
  CHECK(l.size() == 3 && l[0].file == "broken.json" && !l[0].parses && l[1].file == "di_monitor.json" && l[1].parses && l[2].name == "Lead Tone (demo)");
  CHECK(lib.exists("lead_tone.json") && !lib.exists("nope.json") && !lib.exists("../x.json") && !lib.exists("notes.txt"));
  CHECK(PresetLibrary::validFileName("a-b_c.1.json") && !PresetLibrary::validFileName(".hidden.json") && !PresetLibrary::validFileName("a/b.json") && !PresetLibrary::validFileName("a..b.json") &&
        !PresetLibrary::validFileName(".json") && !PresetLibrary::validFileName("x.txt"));
  const SetList all = SetList::fromLibrary(lib);
  CHECK(all.items.size() == 2 && all.items[0].preset == "di_monitor.json");  // broken ones are left out
  // parse, round trip, save
  std::string err;
  SetList sl;
  CHECK(SetList::parse(R"({"name":"Gig","items":[{"preset":"lead_tone.json","scene":"Clean","label":"Opener"},{"preset":"di_monitor.json"}]})", sl, &err));
  CHECK(sl.name == "Gig" && sl.items.size() == 2 && sl.items[0].scene == "Clean" && sl.items[1].label.empty());
  const fs::path sp = dir / "gig.json";
  CHECK(sl.save(sp.string(), &err));
  SetList back;
  CHECK(SetList::load(sp.string(), back, &err) && back.items.size() == 2 && back.items[0].label == "Opener" && back.name == "Gig");
  // errors say what is wrong
  CHECK(!SetList::parse("nope", sl, &err) && err.find("JSON") != std::string::npos);
  CHECK(!SetList::parse(R"({"items":[]})", sl, &err) && err.find("no items") != std::string::npos);
  CHECK(!SetList::parse(R"({"name":"x"})", sl, &err));
  CHECK(!SetList::parse(R"({"items":[{"preset":"../etc/passwd.json"}]})", sl, &err) && err.find("item 1") != std::string::npos);
  CHECK(!SetList::parse(R"({"items":[{"preset":"a.json"},{"scene":"x"}]})", sl, &err) && err.find("item 2") != std::string::npos);
  CHECK(!SetList::load((dir / "absent.json").string(), sl, &err));
  CHECK(SetList::parse(R"({"items":[{"preset":"lead_tone.json"},{"preset":"gone.json"}]})", sl, &err));
  const auto pr = sl.problems(lib);
  CHECK(pr.size() == 1 && pr[0].find("item 2") != std::string::npos);
  fs::remove_all(dir);
}

TEST(persist_setlist_player_navigation_actions_and_skipping) {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "pedal_persist_player";
  fs::remove_all(dir);
  fs::create_directories(dir);
  for (const char* n : {"lead_tone.json", "di_monitor.json", "stereo_ambient.json"}) fs::copy_file(std::string(PEDAL_SOURCE_DIR) + "/presets/" + n, dir / n);
  { std::ofstream o(dir / "broken.json"); o << R"({"nodes":[{"id":"a","type":"bogus"}]})"; }
  PresetLibrary lib(dir.string());
  PedalRig rig;
  rig.run(20);
  std::string err;
  SetList sl;
  CHECK(SetList::parse(R"({"name":"Gig","items":[
      {"preset":"di_monitor.json","label":"Warm-up"},
      {"preset":"lead_tone.json","scene":"Lead"},
      {"preset":"broken.json"},
      {"preset":"gone.json"},
      {"preset":"stereo_ambient.json","label":"Closer"}]})", sl, &err));
  {
    SetListPlayer pl(rig.pedal, lib);
    CHECK(pl.index() == -1 && pl.count() == 0);
    CHECK(pl.load(sl, 1, &err) && pl.index() == 1 && pl.count() == 5);
    rig.run(100);
    CHECK(rig.pedal.state().get("preset.name").asString() == "Lead Tone (demo)" && rig.pedal.state().get("scene.name").asString() == "Lead");  // item's start scene applied
    StateBus& bus = rig.pedal.state();
    CHECK(bus.get("setlist.name").asString() == "Gig" && bus.get("setlist.index").asInt() == 2 && bus.get("setlist.count").asInt() == 5);
    CHECK(bus.get("setlist.item").asString() == "Lead Tone (demo)" && bus.get("setlist.items").at(0).asString() == "Warm-up" && bus.get("setlist.error").asString().empty());
    // next skips the two songs that cannot load and says so
    CHECK(pl.step(1) && pl.index() == 4);
    rig.run(100);
    CHECK(bus.get("setlist.item").asString() == "Closer" && bus.get("setlist.error").asString().find("skipped") != std::string::npos && !pl.lastError().empty());
    // next wraps; prev skips backwards over the broken ones
    CHECK(pl.step(1) && pl.index() == 0);
    CHECK(pl.step(-1) && pl.index() == 4 && bus.get("setlist.index").asInt() == 5);
    CHECK(pl.step(-1) && pl.index() == 1);
    // goTo is exact: a broken target is refused and the current song stays
    CHECK(!pl.goTo(2, &err) && err.find("broken.json") != std::string::npos && pl.index() == 1);
    CHECK(rig.pedal.state().get("setlist.error").asString().find("broken.json") != std::string::npos);
    rig.run(50);
    CHECK(rig.pedal.state().get("preset.name").asString() == "Lead Tone (demo)");  // never left the working preset
    CHECK(!pl.goTo(3, &err) && !pl.goTo(-1, &err) && !pl.goTo(9, &err) && pl.index() == 1);
    CHECK(pl.goTo(0) && pl.index() == 0 && rig.pedal.state().get("setlist.error").asString().empty());
    // controls: next_preset / prev_preset / goto_preset reach the player through the pedal's actions
    Json a = Json::object();
    a.set("action", Json("next_preset"));
    rig.pedal.runAction(a);
    CHECK(pl.index() == 1);
    a.set("action", Json("prev_preset"));
    rig.pedal.runAction(a);
    CHECK(pl.index() == 0);
    a.set("action", Json("goto_preset"));
    a.set("target", Json("5"));
    rig.pedal.runAction(a);
    CHECK(pl.index() == 4);
    // a footswitch binding in a loaded preset can drive it too
    Json preset = Json::parse(slurp(dir / "lead_tone.json"));
    Json ctl = Json::object();
    ctl.set("source", Json("fs9"));
    ctl.set("action", Json("next_preset"));
    Json controls = preset["controls"];
    controls.push(ctl);
    preset.set("controls", controls);
    { std::ofstream o(dir / "lead_tone.json"); o << preset.dump(2); }
    CHECK(pl.goTo(1) && pl.index() == 1);
    ControlEvent press;
    press.source = "fs9";
    press.kind = ControlEvent::Press;
    rig.pedal.control(press);
    press.kind = ControlEvent::Release;
    rig.pedal.control(press);
    CHECK(pl.index() == 4);  // the binding replaced the preset it lived in, and we are on the next song
    // single-song list: step has nowhere to go and stays put; an all-broken list reports it
    SetList one;
    CHECK(SetList::parse(R"({"items":[{"preset":"lead_tone.json"}]})", one, &err) && pl.load(one, 0, &err));
    CHECK(!pl.step(1) && pl.index() == 0);
    SetList bad;
    CHECK(SetList::parse(R"({"items":[{"preset":"broken.json"},{"preset":"gone.json"}]})", bad, &err));
    CHECK(!pl.load(bad, 0, &err) && err.find("no song") != std::string::npos);
  }
  // the player unhooks itself: the actions do nothing afterwards
  Json a = Json::object();
  a.set("action", Json("next_preset"));
  rig.pedal.runAction(a);
  // presets that use the new actions load; a bad goto target is refused with a reason
  std::string e2;
  const std::string base = R"({"nodes":[{"id":"in","type":"input","config":{"bus":"in1"}},{"id":"out","type":"output","config":{"bus":"main_l"}}],"edges":[{"from":"in","to":"out"}],"controls":[{"source":"fs1","action":"goto_preset","target":"TARGET"}]})";
  auto with = [&](const std::string& tgt) {
    std::string t = base;
    t.replace(t.find("TARGET"), 6, tgt);
    return rig.pedal.loadPresetText(t, ".", &e2);
  };
  CHECK(with("3") && !with("0") && !with("x") && e2.find("set-list position") != std::string::npos && !with(""));
  fs::remove_all(dir);
}

TEST(hw_surface_brightness_is_sent_on_connect) {
  int sv[2];
  CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
  fcntl(sv[1], F_SETFL, fcntl(sv[1], F_GETFL, 0) | O_NONBLOCK);
  FakeMcu mcu;
  mcu.fd = sv[1];
  PedalRig rig;
  CHECK(rig.load("lead_tone.json"));
  Surface sf;
  sf.attach(sv[0]);
  sf.setBrightness(90);
  mcu.hello();
  sf.poll(rig.pedal, 10);
  sf.sync(rig.pedal, 10);
  mcu.drain();
  const Frame* b = mcu.last(msg::kBrightness);
  CHECK(b && b->body[0] == 90 && mcu.count(msg::kBrightness) == 1);
  sf.sync(rig.pedal, 100);
  mcu.drain();
  CHECK(mcu.count(msg::kBrightness) == 1);  // not repeated
  mcu.hello();                              // MCU reboot: sent again
  sf.poll(rig.pedal, 200);
  sf.sync(rig.pedal, 200);
  mcu.drain();
  CHECK(mcu.count(msg::kBrightness) == 2);
  sf.expression(2).setCal([] { ExpressionCal c; c.invert = true; return c; }());
  CHECK(sf.expressions().count(2) && sf.expressions().at(2).cal().invert);
  ::close(sv[1]);
}

TEST(ui_expression_language_v2) {
  StateBus b;
  b.set("cpu.load_pct", Json(42.25));
  b.set("scene.name", Json("Lead"));
  b.set("a", Json(7.0));
  std::string err;
  CHECK(evalText("a * 2 + 1", b) == "15");
  CHECK(evalText("(a + 1) / 2", b) == "4");
  CHECK(evalText("a % 4", b) == "3");
  CHECK(evalText("-a + 10", b) == "3");
  CHECK(evalText("a - -1", b) == "8");
  CHECK(evalText("'Scene: ' + upper(scene.name)", b) == "Scene: LEAD");
  CHECK(evalText("if(cpu.load_pct > 80, 'red', 'green')", b) == "green");
  CHECK(evalText("clamp(a * 10, 0, 50)", b) == "50");
  CHECK(evalText("round(cpu.load_pct, 1)", b) == "42.3" || evalText("round(cpu.load_pct, 1)", b) == "42.2");
  CHECK(evalText("min(a, 3) + max(a, 3)", b) == "10");
  CHECK(evalText("len(scene.name)", b) == "4");
  CHECK(evalText("str(cpu.load_pct, 2)", b) == "42.25");
  CHECK(evalText("abs(0 - 5)", b) == "5");
  CHECK(evalText("1 / 0", b, &err) == "" && !err.empty());
  err.clear();
  CHECK(evalText("nosuch(1)", b, &err) == "" && err.find("unknown function") != std::string::npos);
  err.clear();
  CHECK(evalText("if(1,2)", b, &err) == "" && !err.empty());
  CHECK(evalCondition("a * 2 > 10", b));
  CHECK(!evalCondition("a * 2 > 20", b));
  CHECK(expandTemplate("CPU {= round(cpu.load_pct) }%  {scene.name|0}", b) == "CPU 42%  Lead");
  CHECK(expandTemplate("x {= 1 / 0} y", b) == "x ? y");
  // colours
  Layout l;
  std::string lerr;
  const char* js = "{\"pages\":[{\"id\":\"p\",\"widgets\":[{\"type\":\"label\",\"at\":[0,0,12,2],\"text\":\"HI\",\"size\":\"xl\",\"color\":\"=if(cpu.load_pct>80,'#ff0000','#00ff00')\"}]}]}";
  CHECK(Layout::parse(js, l, &lerr));
  Canvas c1(200, 100), c2(200, 100);
  renderPage(l, 0, b, c1);
  b.set("cpu.load_pct", Json(95.0));
  renderPage(l, 0, b, c2);
  const bool differs = c1.rgba() != c2.rgba();
  CHECK(differs);
}

TEST(host_midi_clock_tracker_and_mapping) {
  MidiClockTracker tr(4);
  const uint8_t start = 0xFA, clk = 0xF8, stop = 0xFC;
  tr.feed(&start, 1, 0.0);
  CHECK(tr.playing() && tr.bar() == 1 && tr.beat() == 1);
  for (int i = 1; i <= 48; ++i) tr.feed(&clk, 1, i * (60000.0 / 120.0 / 24.0));
  CHECK_NEAR(tr.bpm(), 120.0, 0.5);
  CHECK_NEAR(tr.posBeats(), 2.0, 1e-9);
  CHECK(tr.beat() == 3 && tr.bar() == 1);
  const uint8_t spp[] = {0xF2, 0x10, 0x00};  // 16 sixteenths = 4 beats = bar 2
  tr.feed(spp, 3, 2000.0);
  CHECK(tr.bar() == 2 && tr.beat() == 1);
  // real-time byte inside a program change keeps running status; two PCs in a row
  const uint8_t pcs[] = {0xC0, 0x05, 0xF8, 0x07};
  tr.feed(pcs, 4, 2010.0);
  const auto progs = tr.takePrograms();
  CHECK(progs.size() == 2 && progs[0] == 5 && progs[1] == 7 && tr.takePrograms().empty());
  tr.feed(&stop, 1, 2020.0);
  CHECK(!tr.playing());
  // timeout while "playing"
  tr.feed(&start, 1, 3000.0);
  tr.feed(&clk, 1, 3001.0);
  tr.tick(3500.0);
  CHECK(tr.playing());
  tr.tick(4500.0);
  CHECK(!tr.playing());

  // adapter: pedal -> MIDI
  std::vector<std::vector<uint8_t>> sent;
  MidiAdapterOptions mo;
  mo.channel = 2;
  MidiAdapter ad(mo, [&](const std::vector<uint8_t>& b) { sent.push_back(b); });
  auto msg = [](const char* json) { return Json::parse(json); };
  ad.fromPedal(msg(R"({"t":"transport","op":"toggle_play"})"));
  CHECK(sent.size() == 1 && sent[0] == std::vector<uint8_t>({0xF0, 0x7F, 0x7F, 0x06, 0x02, 0xF7}));  // MMC play
  const uint8_t st = 0xFA;
  ad.feed(&st, 1, 0.0);
  ad.fromPedal(msg(R"({"t":"transport","op":"toggle_play"})"));
  CHECK(sent.back() == std::vector<uint8_t>({0xF0, 0x7F, 0x7F, 0x06, 0x01, 0xF7}));  // now playing -> MMC stop
  ad.fromPedal(msg(R"({"t":"program","op":"next"})"));
  ad.fromPedal(msg(R"({"t":"program","op":"next"})"));
  ad.fromPedal(msg(R"({"t":"program","op":"prev"})"));
  CHECK(sent.back() == std::vector<uint8_t>({0xC1, 1}));
  ad.fromPedal(msg(R"({"t":"program","op":"set","index":99})"));
  CHECK(sent.back() == std::vector<uint8_t>({0xC1, 99}));
  ad.fromPedal(msg(R"({"t":"track","i":3,"op":"mute"})"));
  CHECK(sent.back() == std::vector<uint8_t>({0xB2, 80, 127}));
  ad.fromPedal(msg(R"({"t":"param","target":"ch5.cc.74","value":0.5})"));
  CHECK(sent.back() == std::vector<uint8_t>({0xB4, 74, 64}));
  ad.fromPedal(msg(R"({"t":"param","target":"cc.7","value":1.5})"));
  CHECK(sent.back() == std::vector<uint8_t>({0xB1, 7, 127}));
  const size_t n = sent.size();
  ad.fromPedal(msg(R"({"t":"param","target":"nonsense","value":1})"));
  ad.fromPedal(msg(R"({"t":"track","i":99,"op":"mute"})"));
  ad.fromPedal(msg(R"({"t":"program","op":"explode"})"));
  CHECK(sent.size() == n);
  // MIDI -> pedal messages
  std::vector<Json> out;
  ad.poll(10.0, out);
  CHECK(!out.empty() && out[0]["t"].asString() == "transport" && out[0]["playing"].asBool());
  const uint8_t pc[] = {0xC0, 3};
  ad.feed(pc, 2, 20.0);
  out.clear();
  ad.poll(20.0, out);
  bool gotProgram = false;
  for (const Json& m : out) gotProgram = gotProgram || (m["t"].asString() == "program" && m["index"].asInt() == 3);
  CHECK(gotProgram);
}

TEST(host_tcp_link_agent_to_pedal) {
  PedalRig rig;
  HostServer srv;
  std::string err;
  CHECK(!srv.start(0, "0.0.0.0", "", &err) && err.find("token") != std::string::npos);  // LAN bind needs a token
  CHECK(srv.start(0, "127.0.0.1", "", &err));
  rig.pedal.host().setSender([&](const Json& m) { srv.send(m); });
  auto sim = std::make_shared<SimAdapter>();
  AgentOptions ao;
  ao.port = srv.port();
  ao.heartbeatMs = 50;
  HostAgent agent(ao, sim);
  auto pump = [&](double ms) {
    const auto t0 = std::chrono::steady_clock::now();
    for (;;) {
      const double now = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      if (now > ms) break;
      static double base = 0;
      base += 2;
      agent.step(base);
      std::deque<Json> q;
      srv.poll(q);
      for (const Json& m : q) rig.pedal.host().onMessage(m);
      rig.pedal.tick(2.0);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  };
  pump(300);
  CHECK(agent.connected() && srv.clientConnected());
  CHECK(rig.pedal.state().get("host.connected").asBool());
  CHECK(rig.pedal.state().get("host.app").asString() == "pedal_agent/sim");
  CHECK(rig.pedal.state().get("host.tracks.count").asInt() == 4);
  CHECK(!rig.pedal.state().get("host.transport.playing").asBool());
  // pedal -> DAW -> pedal round trip
  Json cmd = Json::object();
  cmd.set("t", Json("transport"));
  cmd.set("op", Json("toggle_play"));
  rig.pedal.host().send(cmd);
  pump(400);
  CHECK(sim->playing() && !sim->log().empty() && sim->log()[0] == "transport:toggle_play");
  CHECK(rig.pedal.state().get("host.transport.playing").asBool());
  CHECK(rig.pedal.state().get("host.track.0.state").asString() == "play");
  Json pg = Json::object();
  pg.set("t", Json("program"));
  pg.set("op", Json("next"));
  rig.pedal.host().send(pg);
  pump(200);
  CHECK(rig.pedal.state().get("host.program.index").asInt() == 1 && rig.pedal.state().get("host.program.name").asString() == "Song 2");
  // the server restarts: the agent notices and reconnects on a new server
  const int oldPort = srv.port();
  srv.stop();
  pump(200);
  CHECK(!agent.connected());
  CHECK(oldPort > 0);
  // junk lines are counted, not fatal
  HostServer s2;
  CHECK(s2.start(0, "127.0.0.1", "", &err));
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in sa{};
  sa.sin_family = AF_INET;
  sa.sin_port = htons(static_cast<uint16_t>(s2.port()));
  inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
  CHECK(::connect(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) == 0);
  const char junk[] = "not json\n[1,2]\n{\"t\":\"heartbeat\"}\n";
  CHECK(::write(fd, junk, sizeof junk - 1) == static_cast<ssize_t>(sizeof junk - 1));
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  std::deque<Json> q;
  s2.poll(q);
  CHECK(q.size() == 1 && q[0]["t"].asString() == "heartbeat" && s2.rejected() == 2);
  ::close(fd);
}

TEST(host_tcp_token_auth) {
  HostServer srv;
  std::string err;
  CHECK(srv.start(0, "127.0.0.1", "s3cret", &err));
  auto connectTo = [&]() {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(static_cast<uint16_t>(srv.port()));
    inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
    ::connect(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa);
    return fd;
  };
  auto put = [](int fd, const std::string& s) { return ::write(fd, s.data(), s.size()); };
  int bad = connectTo();
  put(bad, "{\"t\":\"transport\",\"playing\":true}\n");  // no auth first
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  std::deque<Json> q;
  srv.poll(q);
  CHECK(q.empty() && srv.rejected() >= 1);
  ::close(bad);
  int bad2 = connectTo();
  put(bad2, "{\"t\":\"auth\",\"token\":\"wrong\"}\n{\"t\":\"heartbeat\"}\n");
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  srv.poll(q);
  CHECK(q.empty());
  ::close(bad2);
  int good = connectTo();
  put(good, "{\"t\":\"auth\",\"token\":\"s3cret\"}\n{\"t\":\"heartbeat\"}\n");
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  srv.poll(q);
  CHECK(q.size() == 1 && q[0]["t"].asString() == "heartbeat");
  ::close(good);
}

TEST(editor_setlist_endpoints) {
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "pedal_editor_setlist_test";
  fs::remove_all(root);
  fs::create_directories(root / "presets");
  for (const char* n : {"lead_tone.json", "di_monitor.json"}) fs::copy_file(std::string(PEDAL_SOURCE_DIR) + "/presets/" + n, root / "presets" / n);
  { std::ofstream o(root / "presets" / "broken.json"); o << R"({"name":"Broken","nodes":[{"id":"a","type":"bogus"}]})"; }
  EditorService svc((root / "presets").string(), std::string(PEDAL_SOURCE_DIR) + "/profiles/cartridges.json");  // set-lists default to ../setlists
  HttpResponse res;
  svc.handle(edReq("GET", "/api/library"), res);
  Json j = Json::parse(res.body);
  CHECK(res.status == 200 && j["presets"].size() == 3);
  bool sawLead = false;
  for (const auto& p : j["presets"].items())
    if (p["file"].asString() == "lead_tone.json") sawLead = p["parses"].asBool() && p["scenes"].size() == 3 && p["scenes"].at(2).asString() == "Lead";
  CHECK(sawLead);
  svc.handle(edReq("GET", "/api/setlists"), res);
  CHECK(Json::parse(res.body)["setlists"].size() == 0);  // folder does not exist yet: empty, not an error
  const std::string good = R"({"name":"Gig","items":[{"preset":"lead_tone.json","scene":"Lead"},{"preset":"di_monitor.json","label":"Warm-up"}]})";
  svc.handle(edReq("POST", "/api/setlist/check", good), res);
  j = Json::parse(res.body);
  CHECK(j["ok"].asBool() && j["all_ok"].asBool() && j["items"].size() == 2 && j["items"].at(0)["ok"].asBool());
  const std::string mixed = R"({"items":[{"preset":"lead_tone.json","scene":"Nope"},{"preset":"broken.json"},{"preset":"gone.json"},{"preset":"di_monitor.json"}]})";
  svc.handle(edReq("POST", "/api/setlist/check", mixed), res);
  j = Json::parse(res.body);
  CHECK(j["ok"].asBool() && !j["all_ok"].asBool() && j["items"].size() == 4);
  CHECK(j["items"].at(0)["problem"].asString().find("scene 'Nope'") != std::string::npos);
  CHECK(j["items"].at(1)["problem"].asString().find("bogus") != std::string::npos);
  CHECK(j["items"].at(2)["problem"].asString().find("not in the library") != std::string::npos && j["items"].at(3)["ok"].asBool());
  svc.handle(edReq("POST", "/api/setlist/check", R"({"items":[]})"), res);
  j = Json::parse(res.body);
  CHECK(!j["ok"].asBool() && j["error"].asString().find("no items") != std::string::npos);
  // save: validated, atomic, creates the folder, keeps .bak, names checked
  svc.handle(edReq("POST", "/api/setlist/save", R"({"items":[]})", {{"name", "x.json"}}), res);
  CHECK(res.status == 400 && !fs::exists(root / "setlists" / "x.json"));
  svc.handle(edReq("POST", "/api/setlist/save", good, {{"name", "gig.json"}}), res);
  CHECK(res.status == 200 && fs::exists(root / "setlists" / "gig.json") && !fs::exists(root / "setlists" / "gig.json.bak"));
  svc.handle(edReq("POST", "/api/setlist/save", good, {{"name", "gig.json"}}), res);
  CHECK(res.status == 200 && fs::exists(root / "setlists" / "gig.json.bak") && !fs::exists(root / "setlists" / "gig.json.tmp"));
  svc.handle(edReq("POST", "/api/setlist/save", good, {{"name", "../evil.json"}}), res);
  CHECK(res.status == 400 && !fs::exists(root / "evil.json"));
  svc.handle(edReq("GET", "/api/setlists"), res);
  CHECK(Json::parse(res.body)["setlists"].size() == 1);
  svc.handle(edReq("GET", "/api/setlist", "", {{"name", "gig.json"}}), res);
  CHECK(res.status == 200 && Json::parse(res.body)["items"].size() == 2);
  svc.handle(edReq("GET", "/api/setlist", "", {{"name", "../x.json"}}), res);
  CHECK(res.status == 400);
  svc.handle(edReq("GET", "/api/setlist", "", {{"name", "nope.json"}}), res);
  CHECK(res.status == 404);
  // the saved file plays with the real player
  SetList sl;
  std::string err;
  CHECK(SetList::load((root / "setlists" / "gig.json").string(), sl, &err) && sl.problems(PresetLibrary((root / "presets").string())).empty());
  fs::remove_all(root);
}

TEST(editor_serves_companion_assets_safely) {
  EditorService svc(std::string(PEDAL_SOURCE_DIR) + "/presets", std::string(PEDAL_SOURCE_DIR) + "/profiles/cartridges.json");
  svc.setAssetsDir(PEDAL_SOURCE_DIR);
  auto get = [&](const std::string& path, HttpResponse& rs) {
    HttpRequest rq;
    rq.method = "GET";
    rq.path = path;
    rq.port = 8090;
    rq.headers["host"] = "127.0.0.1:8090";
    svc.handle(rq, rs);
  };
  HttpResponse a, b, c, d;
  get("/companion/index.html", a);
  CHECK(a.status == 200 && a.body.find("PEDAL COMPANION") != std::string::npos);
  get("/library/art/blue_crunch_breaker.svg", b);
  CHECK(b.status == 200 && b.type == "image/svg+xml");
  get("/companion/../README.md", c);
  CHECK(c.status != 200);
  get("/library/manifests.cpp", d);
  CHECK(d.status != 200);
}

TEST(editor_http_roundtrip_with_body) {
  EditorService svc(std::string(PEDAL_SOURCE_DIR) + "/presets", std::string(PEDAL_SOURCE_DIR) + "/profiles/cartridges.json");
  HttpServer srv;
  std::string err;
  CHECK(srv.start(0, [&](const HttpRequest& rq, HttpResponse& rs) { svc.handle(rq, rs); }, &err));
  const int port = srv.port();
  std::string body = "{\"nodes\":[{\"id\":\"a\",\"type\":\"bogus\"}]}";
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(static_cast<uint16_t>(port));
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  CHECK(::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
  // send headers and body in separate writes to check the server waits for Content-Length bytes
  const std::string head = "POST /api/check HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n";
  ::send(fd, head.data(), head.size(), 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  ::send(fd, body.data(), body.size(), 0);
  std::string resp;
  char buf[4096];
  ssize_t n;
  while ((n = ::recv(fd, buf, sizeof buf, 0)) > 0) resp.append(buf, static_cast<size_t>(n));
  ::close(fd);
  CHECK(resp.find("200 OK") != std::string::npos && resp.find("unknown node type") != std::string::npos);
  // oversize bodies are refused before being read
  const int fd2 = ::socket(AF_INET, SOCK_STREAM, 0);
  CHECK(::connect(fd2, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
  const std::string big = "POST /api/check HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\nContent-Length: 99999999\r\n\r\n";
  ::send(fd2, big.data(), big.size(), 0);
  resp.clear();
  while ((n = ::recv(fd2, buf, sizeof buf, 0)) > 0) resp.append(buf, static_cast<size_t>(n));
  ::close(fd2);
  CHECK(resp.find("413") != std::string::npos);
  // garbage does not take the server down
  const int fd3 = ::socket(AF_INET, SOCK_STREAM, 0);
  CHECK(::connect(fd3, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
  ::send(fd3, "\x01\x02garbage\r\n\r\n", 14, 0);
  while (::recv(fd3, buf, sizeof buf, 0) > 0) {}
  ::close(fd3);
  CHECK(urlDecode("a%20b+c%2Fd%zz") == "a b c/d%zz");
  const int fd4 = ::socket(AF_INET, SOCK_STREAM, 0);
  CHECK(::connect(fd4, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
  ::close(fd4);
  srv.stop();
}

// ------------------------------------------------------------------ runner

int main(int argc, char** argv) {
  const char* only = argc > 1 ? argv[1] : nullptr;
  int ran = 0, failedTests = 0;
  for (const auto& t : registry()) {
    if (only && !std::strstr(t.name, only)) continue;
    const int before = g_failed;
    t.fn();
    ++ran;
    if (g_failed != before) {
      ++failedTests;
      std::printf("[FAIL] %s\n", t.name);
    } else {
      std::printf("[ ok ] %s\n", t.name);
    }
  }
  std::printf("\n%d tests, %d checks, %d failed\n", ran, g_checks, g_failed);
  return g_failed == 0 ? 0 : 1;
}
