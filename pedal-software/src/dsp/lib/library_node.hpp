#pragma once
// Pedal library adapter: exposes every modular-pedal-library model as a node of type "lib".
//
//   { "id": "od", "type": "lib", "config": { "model": "blue_crunch_breaker" },
//     "params": { "drive": 0.6, "tone": 0.5, "level": 0.5 } }
//
// Cabinet nodes take optional "speaker" and "mic" in config:
//   { "type": "lib", "config": { "model": "brit_stack_4x12", "speaker": "green_cone_25", "mic": "big_dyno_42" } }
// A mic id on its own ("model": "big_dyno_42") gives a mic-only stage.
//
// Parameter names and defaults come from library_registry.hpp (generated from the manifests); every parameter is
// 0..1. Controls the manifest marks as fixed take their model defaults. Header-only; add to nodes.cpp:
//   if (type == "lib") return createLibraryNode(id, config, err);
// and add "lib" to nodeTypes(). Include path must contain the library's core/ directory and this folder.
#include <cstring>
#include <memory>
#include <string>

#include "core/json.hpp"
#include "dsp/node.hpp"
#include "library_registry.hpp"

#include "amp_models.hpp"
#include "cab_models.hpp"
#include "delay_models.hpp"
#include "drive_models.hpp"
#include "dyn_models.hpp"
#include "mod_models.hpp"
#include "rack_models.hpp"
#include "reverb_models.hpp"

namespace pedal {
namespace libimpl {

struct Impl {
  virtual ~Impl() = default;
  virtual void prepare(double fs) = 0;
  virtual void set(int slot, float v) = 0;
  virtual void snap() = 0;
  virtual void process(const float* in, float* out, int n) = 0;
  virtual int latency() const = 0;
  virtual double macs() const = 0;
  virtual size_t bytes() const = 0;
};

template <class Eng, class Cfg, int NSlots>
struct Simple : Impl {
  Eng e; Cfg cfg; float defs[NSlots]; double cost;
  Simple(Cfg c, const float* d, double macs) : cfg(std::move(c)), cost(macs) { for (int i = 0; i < NSlots; ++i) defs[i] = d[i]; }
  void prepare(double fs) override { e.prepare(cfg, fs); for (int i = 0; i < NSlots; ++i) e.setParam(i, defs[i]); e.snapParams(); }
  void set(int s, float v) override { e.setParam(s, v); }
  void snap() override { e.snapParams(); }
  void process(const float* in, float* out, int n) override { e.process(in, out, n); }
  int latency() const override { return static_cast<int>(std::lround(e.latencySamples())); }
  double macs() const override { return cost; }
  size_t bytes() const override { return 1 << 20; }
};

struct CabImpl : Impl {
  plib::cab::CabEngine e; plib::cab::SpkCfg spk; plib::cab::CabCfg cab; plib::cab::MicCfg mic;
  bool useSpk = true, useCab = true, useMic = false; float defs[6] = {0.2f, 0.3f, 0.f, 1.f, 0.5f, 0.f};
  void prepare(double fs) override {
    e.prepare(spk, cab, mic, fs); e.useSpeaker = useSpk; e.useCab = useCab; e.useMic = useMic;
    for (int i = 0; i < 6; ++i) e.setParam(i, defs[i]);
    e.snapParams();
  }
  void set(int s, float v) override { e.setParam(s, v); }
  void snap() override { e.snapParams(); }
  void process(const float* in, float* out, int n) override { e.process(in, out, n); }
  int latency() const override { return 0; }
  double macs() const override { return 120.0; }
  size_t bytes() const override { return 1 << 18; }
};

inline std::unique_ptr<Impl> makeImpl(const plib::lib::LibEntry& le, const Json& config, std::string* err) {
  using namespace plib;
  const std::string fam = le.family;
  auto find = [&](auto& tbl, int n) -> const typename std::remove_reference<decltype(tbl[0])>::type* {
    for (int i = 0; i < n; ++i) if (!std::strcmp(tbl[i].id, le.id)) return &tbl[i];
    return nullptr;
  };
  if (fam == "drive") { auto* m = find(drive::kDriveModels, drive::kNumDriveModels); if (m) return std::make_unique<Simple<drive::DriveEngine, drive::DriveCfg, drive::kNumParams>>(m->make(), m->defaults, 300); }
  if (fam == "amp") { auto* m = find(amp::kAmpModels, amp::kNumAmpModels); if (m) return std::make_unique<Simple<amp::AmpEngine, amp::AmpCfg, amp::kNumParams>>(m->make(), m->defaults, 1200); }
  if (fam == "delay") { auto* m = find(delay::kDelayModels, delay::kNumDelayModels); if (m) return std::make_unique<Simple<delay::DelayEngine, delay::DelayCfg, delay::kNumParams>>(m->make(), m->defaults, 80); }
  if (fam == "reverb") { auto* m = find(reverb::kReverbModels, reverb::kNumReverbModels); if (m) return std::make_unique<Simple<reverb::ReverbEngine, reverb::ReverbCfg, reverb::kNumParams>>(m->make(), m->defaults, 150); }
  if (fam == "mod") { auto* m = find(mod::kModModels, mod::kNumModModels); if (m) return std::make_unique<Simple<mod::ModEngine, mod::ModCfg, mod::kNumParams>>(m->make(), m->defaults, 100); }
  if (fam == "dyn") { auto* m = find(dyn::kDynModels, dyn::kNumDynModels); if (m) return std::make_unique<Simple<dyn::DynEngine, dyn::DynCfg, dyn::kNumParams>>(m->make(), m->defaults, 90); }
  if (fam == "rack") { auto* m = find(dyn::kRackModels, dyn::kNumRackModels); if (m) return std::make_unique<Simple<dyn::DynEngine, dyn::DynCfg, dyn::kNumParams>>(m->make(), m->defaults, 120); }
  if (fam == "cab" || fam == "mic") {
    auto ci = std::make_unique<CabImpl>();
    if (fam == "cab") {
      const cab::CabInfo* c = nullptr; for (const auto& x : cab::kCabs) if (!std::strcmp(x.id, le.id)) c = &x;
      if (!c) { if (err) *err = "unknown cabinet"; return nullptr; }
      std::string sp = config["speaker"].asString(c->defaultSpeaker);
      const cab::SpkInfo* s = cab::findSpeaker(sp.c_str());
      if (!s) { if (err) *err = "unknown speaker '" + sp + "'"; return nullptr; }
      ci->spk = s->make(); ci->cab = c->make();
      std::string mc = config["mic"].asString("");
      if (!mc.empty()) {
        const cab::MicInfo* mi = nullptr; for (const auto& x : cab::kMics) if (mc == x.id) mi = &x;
        if (!mi) { if (err) *err = "unknown mic '" + mc + "'"; return nullptr; }
        ci->mic = mi->make(); ci->useMic = true;
      }
    } else {
      const cab::MicInfo* mi = nullptr; for (const auto& x : cab::kMics) if (!std::strcmp(x.id, le.id)) mi = &x;
      if (!mi) { if (err) *err = "unknown mic"; return nullptr; }
      ci->mic = mi->make(); ci->useSpk = ci->useCab = false; ci->useMic = true; ci->cab.open = 1;
      ci->cab.baffleDb = ci->cab.notchDb = ci->cab.panelDb = 0.f;
    }
    return ci;
  }
  if (err) *err = "model not found in family tables";
  return nullptr;
}

class LibraryNode : public Node {
 public:
  LibraryNode(const std::string& id, const plib::lib::LibEntry& le, std::unique_ptr<Impl> impl)
      : Node(id, "lib"), le_(le), impl_(std::move(impl)) {
    for (int i = 0; i < le.nControls; ++i) params_.add(le.controls[i].name, 0.0f, 1.0f, le.controls[i].def);
  }
  int latency() const override { return impl_->latency(); }
  double macsPerSample() const override { return impl_->macs(); }
  size_t stateBytes() const override { return impl_->bytes(); }
  const char* model() const { return le_.id; }

 protected:
  void onPrepare() override {
    impl_->prepare(cfg_.sampleRate);
    for (int i = 0; i < le_.nControls; ++i) impl_->set(le_.controls[i].slot, params_.value(i));
    impl_->snap();
  }
  void process(const float* const* ins, int, float* out, int n) override {
    for (int i = 0; i < le_.nControls; ++i) impl_->set(le_.controls[i].slot, params_.value(i));
    impl_->process(ins[0], out, n);
  }

 private:
  const plib::lib::LibEntry& le_;
  std::unique_ptr<Impl> impl_;
};

}  // namespace libimpl

inline const plib::lib::LibEntry* findLibraryEntry(const std::string& id) {
  for (int i = 0; i < plib::lib::kLibraryCount; ++i) if (id == plib::lib::kLibrary[i].id) return &plib::lib::kLibrary[i];
  return nullptr;
}

inline std::unique_ptr<Node> createLibraryNode(const std::string& id, const Json& config, std::string* err) {
  const std::string model = config["model"].asString("");
  const auto* le = findLibraryEntry(model);
  if (!le) { if (err) *err = "node '" + id + "': unknown library model '" + model + "'"; return nullptr; }
  std::string e2;
  auto impl = libimpl::makeImpl(*le, config, &e2);
  if (!impl) { if (err) *err = "node '" + id + "': " + e2; return nullptr; }
  return std::make_unique<libimpl::LibraryNode>(id, *le, std::move(impl));
}

}  // namespace pedal
