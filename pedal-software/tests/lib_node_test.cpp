// Adapter test: build every library model as a pedal Node, run audio, check sane output.
// Build (from repo root, with PEDAL_SRC pointing at the pedal software's src/):
//   g++ -std=c++17 -O2 -I$PEDAL_SRC -Icore -Iintegration tests/lib_node_test.cpp $PEDAL_SRC/dsp/node.cpp -o lib_node_test
#include "library_node.hpp"
#include <cstdio>
#include <vector>
using namespace pedal;
int main() {
  int bad = 0, n = 0;
  for (int k = 0; k < plib::lib::kLibraryCount; ++k) {
    const auto& le = plib::lib::kLibrary[k];
    Json cfg = Json::object(); cfg.set("model", std::string(le.id));
    std::string err; auto node = createLibraryNode("x", cfg, &err);
    if (!node) { std::printf("FAIL %s: %s\n", le.id, err.c_str()); ++bad; continue; }
    AudioConfig ac; ac.sampleRate = 48000; ac.blockSize = 64; node->prepare(ac);
    std::vector<float> in(64), out(64); double e = 0; bool fin = true; float pk = 0;
    for (int b = 0; b < 400; ++b) {
      for (int i = 0; i < 64; ++i) in[i] = 0.1f * std::sin(2 * 3.14159265f * 196.f * (b * 64 + i) / 48000.f);
      const float* ins[1] = {in.data()}; node->run(ins, 1, out.data(), 64);
      for (float v : out) { if (!std::isfinite(v)) fin = false; if (b > 300) { e += v * v; pk = std::max(pk, std::fabs(v)); } }
    }
    ++n;
    // modulation/dyn/reverb etc. may legitimately be quiet; require finite and some output, bounded.
    if (!fin || e < 1e-12 || pk > 50.f) { std::printf("FAIL %-32s finite=%d rms=%g peak=%g\n", le.id, fin, std::sqrt(e / (100 * 64)), pk); ++bad; }
  }
  // cab with explicit speaker + mic
  { Json cfg = Json::object(); cfg.set("model", std::string("brit_stack_4x12")); cfg.set("speaker", std::string("green_cone_25")); cfg.set("mic", std::string("big_dyno_42"));
    std::string err; auto nd = createLibraryNode("c", cfg, &err); if (!nd) { std::printf("FAIL cab+mic: %s\n", err.c_str()); ++bad; } }
  { Json cfg = Json::object(); cfg.set("model", std::string("nope")); std::string err; if (createLibraryNode("c", cfg, &err)) { std::printf("FAIL: unknown model accepted\n"); ++bad; } }
  std::printf("%d models built, %d failures\n", n, bad);
  return bad ? 1 : 0;
}
