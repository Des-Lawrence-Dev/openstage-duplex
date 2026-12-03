#pragma once
// Resource budgeting: how much compute and memory a preset needs against what
// the installed compute cartridge can provide.
//
// Two budgets are enforced:
//   compute  multiply-accumulate equivalents per second (transcendentals like tanh
//            counted as kTranscendentalCostMacs), against a *usable fraction* of the
//            cartridge's peak so the audio thread keeps headroom for cache misses,
//            OS jitter and the UI.
//   memory   every byte the preset holds (model weights, history, delay lines,
//            impulse responses, graph buffers, audio-link FIFOs) against the RAM left
//            after the system reserve.
//
// A preset can be gated two ways (BudgetPolicy):
//   Scenes   (default) the most expensive *scene* must fit. Nodes that no scene turns on
//            are free to exist, and the pedal refuses a footswitch toggle or scene change
//            that would push the live load over budget (see Pedal::setBypass).
//   Strict   every node must fit at once, so nothing can ever be refused at run time.
//
// Figures are estimates from a cost model. Calibrate a profile with benchmarkNeural()
// on the real cartridge, and trust measured load (cpu.load_pct) over estimates.

#include <cstdint>
#include <string>
#include <vector>

#include "core/json.hpp"
#include "dsp/graph.hpp"
#include "preset/preset.hpp"

namespace pedal {

enum class BudgetPolicy { Scenes, Strict };

struct ResourceProfile {
  std::string name = "dev-sim";
  std::string description = "Development default for the simulator (not a real cartridge)";
  double peakMacsPerSec = 4.0e9;       // sustained cost-model units per second at full tilt
  double usableFraction = 0.5;         // share of peak we allow the audio thread to plan on
  uint64_t ramBytes = 2ull << 30;      // total RAM on the cartridge
  uint64_t reservedBytes = 512ull << 20;  // OS, UI, companion link, caches
  bool illustrative = true;            // true until the numbers come from a calibrated real cartridge

  double effectiveMacsPerSec() const { return peakMacsPerSec * usableFraction; }
  uint64_t availableBytes() const { return ramBytes > reservedBytes ? ramBytes - reservedBytes : 0; }

  static ResourceProfile devSim() { return ResourceProfile(); }
  static bool fromJson(const Json& j, ResourceProfile& out, std::string* err);
  Json toJson() const;
};

// File format: { "profiles": [ { "name", "description", "peak_gmacs", "usable_fraction",
//                                "ram_mb", "reserved_mb", "illustrative" } ] }
bool loadProfiles(const std::string& path, std::vector<ResourceProfile>& out, std::string* err);

struct NodeCost {
  std::string id, type;
  double macsPerSec = 0.0;  // cost when active
  uint64_t bytes = 0;
  int channels = 1;  // 2 for stereo nodes (cost and memory already include both lanes)
  bool bypassedAtLoad = false;
};

struct SceneCost {
  std::string name;
  double macsPerSec = 0.0;
};

struct BudgetReport {
  ResourceProfile profile;
  BudgetPolicy policy = BudgetPolicy::Scenes;
  std::vector<NodeCost> nodes;    // graph order
  std::vector<SceneCost> scenes;  // "(base)" if the preset has no scenes
  double worstCaseMacs = 0.0;     // every node active at once
  double baseMacs = 0.0;          // the preset as loaded, before any scene
  double scenePeakMacs = 0.0;
  std::string scenePeakName;
  double gateMacs = 0.0;          // the figure compared with the budget under `policy`
  uint64_t nodeBytes = 0, graphBytes = 0, linkBytes = 0, totalBytes = 0;
  bool ok = true;
  std::vector<std::string> problems;  // reasons a preset is refused
  std::vector<std::string> warnings;

  double computePct(double macs) const { return 100.0 * macs / profile.effectiveMacsPerSec(); }
  double ramPct() const {
    return profile.availableBytes() ? 100.0 * static_cast<double>(totalBytes) / static_cast<double>(profile.availableBytes()) : 100.0;
  }
};

BudgetReport evaluateBudget(const Graph& g, const PresetDef& def, const AudioConfig& cfg, const ResourceProfile& profile,
                            BudgetPolicy policy);

// Human-readable table: cost per node (largest first), per-scene totals, memory and verdict.
std::string formatReport(const BudgetReport& r);

}  // namespace pedal
