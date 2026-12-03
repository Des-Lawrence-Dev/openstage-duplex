#include "engine/budget.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

#include "host/host_link.hpp"

namespace pedal {

// ------------------------------------------------------------------ profiles

bool ResourceProfile::fromJson(const Json& j, ResourceProfile& out, std::string* err) {
  auto fail = [&](const std::string& m) {
    if (err) *err = "profile: " + m;
    return false;
  };
  if (!j.isObject()) return fail("must be an object");
  ResourceProfile p;
  p.name = j["name"].asString();
  if (p.name.empty()) return fail("needs a \"name\"");
  p.description = j["description"].asString();
  const double gmacs = j["peak_gmacs"].asNumber(-1), frac = j["usable_fraction"].asNumber(0.5);
  const double ramMb = j["ram_mb"].asNumber(-1), resMb = j["reserved_mb"].asNumber(0);
  if (gmacs <= 0) return fail("'" + p.name + "': peak_gmacs must be > 0");
  if (!(frac > 0.0 && frac <= 1.0)) return fail("'" + p.name + "': usable_fraction must be in (0, 1]");
  if (ramMb <= 0) return fail("'" + p.name + "': ram_mb must be > 0");
  if (resMb < 0 || resMb >= ramMb) return fail("'" + p.name + "': reserved_mb must be >= 0 and less than ram_mb");
  p.peakMacsPerSec = gmacs * 1e9;
  p.usableFraction = frac;
  p.ramBytes = static_cast<uint64_t>(ramMb * 1048576.0);
  p.reservedBytes = static_cast<uint64_t>(resMb * 1048576.0);
  p.illustrative = j["illustrative"].asBool(true);
  out = p;
  return true;
}

Json ResourceProfile::toJson() const {
  Json j = Json::object();
  j.set("name", name);
  j.set("description", description);
  j.set("peak_gmacs", peakMacsPerSec / 1e9);
  j.set("usable_fraction", usableFraction);
  j.set("ram_mb", static_cast<double>(ramBytes) / 1048576.0);
  j.set("reserved_mb", static_cast<double>(reservedBytes) / 1048576.0);
  j.set("illustrative", illustrative);
  return j;
}

bool loadProfiles(const std::string& path, std::vector<ResourceProfile>& out, std::string* err) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    if (err) *err = "cannot open profiles '" + path + "'";
    return false;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  try {
    const Json doc = Json::parse(ss.str());
    if (!doc["profiles"].isArray()) {
      if (err) *err = "profiles file needs a \"profiles\" array";
      return false;
    }
    std::vector<ResourceProfile> list;
    for (const auto& pj : doc["profiles"].items()) {
      ResourceProfile p;
      if (!ResourceProfile::fromJson(pj, p, err)) return false;
      for (const auto& e : list)
        if (e.name == p.name) {
          if (err) *err = "duplicate profile name '" + p.name + "'";
          return false;
        }
      list.push_back(p);
    }
    out = std::move(list);
    return true;
  } catch (const std::exception& e) {
    if (err) *err = std::string("profiles parse error: ") + e.what();
    return false;
  }
}

// ------------------------------------------------------------------ evaluation


BudgetReport evaluateBudget(const Graph& g, const PresetDef& def, const AudioConfig& cfg, const ResourceProfile& prof,
                            BudgetPolicy policy) {
  BudgetReport r;
  r.profile = prof;
  r.policy = policy;
  const double sr = cfg.sampleRate;
  const size_t N = static_cast<size_t>(g.size());

  std::vector<double> macs(N);
  std::vector<bool> byp(N);
  for (size_t i = 0; i < N; ++i) {
    const Node* n = g.node(static_cast<int>(i));
    macs[i] = g.macsPerSampleOf(static_cast<int>(i)) * sr;
    byp[i] = n->bypassed();
    NodeCost c;
    c.id = n->id();
    c.type = n->type();
    c.macsPerSec = macs[i];
    c.bytes = g.memoryBytesOf(static_cast<int>(i));
    c.channels = g.channels(static_cast<int>(i));
    c.bypassedAtLoad = byp[i];
    r.nodeBytes += c.bytes;
    r.worstCaseMacs += macs[i];
    r.nodes.push_back(std::move(c));
  }

  // A bypassed node still copies its input through: about one operation per sample.
  auto costOf = [&](const std::vector<bool>& b) {
    double c = 0.0;
    for (size_t i = 0; i < N; ++i) c += b[i] ? sr : macs[i];
    return c;
  };
  r.baseMacs = costOf(byp);
  if (def.scenes.empty()) {
    r.scenes.push_back({"(base)", r.baseMacs});
  } else {
    for (const auto& sc : def.scenes) {
      std::vector<bool> b = byp;  // nodes a scene doesn't mention keep their preset state
      for (const auto& kv : sc.bypass) {
        const int idx = g.indexOf(kv.first);
        if (idx >= 0) b[static_cast<size_t>(idx)] = kv.second;
      }
      r.scenes.push_back({sc.name, costOf(b)});
    }
  }
  for (const auto& s : r.scenes)
    if (s.macsPerSec >= r.scenePeakMacs) {
      r.scenePeakMacs = s.macsPerSec;
      r.scenePeakName = s.name;
    }

  r.graphBytes = g.overheadBytes();
  r.linkBytes = HostLink::memoryBytes();
  r.totalBytes = r.nodeBytes + r.graphBytes + r.linkBytes;

  r.gateMacs = policy == BudgetPolicy::Strict ? r.worstCaseMacs : r.scenePeakMacs;
  const double eff = prof.effectiveMacsPerSec();
  const uint64_t avail = prof.availableBytes();

  if (r.gateMacs > eff) {
    char b[300];
    const std::string which = policy == BudgetPolicy::Strict ? "all nodes active" : "scene '" + r.scenePeakName + "'";
    std::snprintf(b, sizeof b, "needs %.2f GMAC/s (%s) but the compute budget of profile '%s' is %.2f GMAC/s", r.gateMacs / 1e9, which.c_str(),
                  prof.name.c_str(), eff / 1e9);
    r.problems.push_back(b);
  }
  if (r.totalBytes > avail) {
    char b[200];
    std::snprintf(b, sizeof b, "needs %.1f MB of memory but profile '%s' has %.1f MB available", static_cast<double>(r.totalBytes) / 1048576.0,
                  prof.name.c_str(), static_cast<double>(avail) / 1048576.0);
    r.problems.push_back(std::string("memory budget: ") + b);
  }
  r.ok = r.problems.empty();

  if (r.ok) {
    if (r.computePct(r.gateMacs) >= 70.0) r.warnings.push_back("compute use is above 70% of the budget: little headroom for hotter scenes or more nodes");
    if (r.ramPct() >= 70.0) r.warnings.push_back("memory use is above 70% of what is available");
    if (policy == BudgetPolicy::Scenes && r.worstCaseMacs > eff)
      r.warnings.push_back("turning every node on at once would exceed the compute budget: the pedal will refuse a toggle that does");
  }
  if (prof.illustrative) r.warnings.push_back("profile '" + prof.name + "' is illustrative, not calibrated on real hardware");
  return r;
}

std::string formatReport(const BudgetReport& r) {
  std::string out;
  char b[256];
  const double eff = r.profile.effectiveMacsPerSec();
  std::snprintf(b, sizeof b, "Budget: profile '%s'%s  (compute %.2f GMAC/s usable of %.2f peak, memory %.0f MB available of %.0f MB)\n",
                r.profile.name.c_str(), r.profile.illustrative ? " [illustrative]" : "", eff / 1e9, r.profile.peakMacsPerSec / 1e9,
                static_cast<double>(r.profile.availableBytes()) / 1048576.0, static_cast<double>(r.profile.ramBytes) / 1048576.0);
  out += b;
  out += "  node            type          MMAC/s   % budget   memory\n";

  std::vector<const NodeCost*> sorted;
  for (const auto& n : r.nodes) sorted.push_back(&n);
  std::sort(sorted.begin(), sorted.end(), [](const NodeCost* a, const NodeCost* c) { return a->macsPerSec > c->macsPerSec; });
  for (const NodeCost* n : sorted) {
    const std::string tag = std::string(n->channels == 2 ? " [stereo]" : "") + (n->bypassedAtLoad ? "  (bypassed at load)" : "");
    std::snprintf(b, sizeof b, "  %-15s %-12s %8.1f %9.1f%% %8.1f KB%s\n", n->id.c_str(), n->type.c_str(), n->macsPerSec / 1e6,
                  100.0 * n->macsPerSec / eff, static_cast<double>(n->bytes) / 1024.0, tag.c_str());
    out += b;
  }
  out += "  scenes:";
  for (const auto& s : r.scenes) {
    std::snprintf(b, sizeof b, "  %s %.1f%%", s.name.c_str(), r.computePct(s.macsPerSec));
    out += b;
  }
  out += "\n";
  std::snprintf(b, sizeof b, "  compute: worst case (all active) %.1f%%   scene peak %.1f%%   gate (%s) %.1f%%\n", r.computePct(r.worstCaseMacs),
                r.computePct(r.scenePeakMacs), r.policy == BudgetPolicy::Strict ? "strict" : "scenes", r.computePct(r.gateMacs));
  out += b;
  std::snprintf(b, sizeof b, "  memory : nodes %.2f MB + graph %.2f MB + audio link %.2f MB = %.2f MB (%.1f%% of available)\n",
                static_cast<double>(r.nodeBytes) / 1048576.0, static_cast<double>(r.graphBytes) / 1048576.0,
                static_cast<double>(r.linkBytes) / 1048576.0, static_cast<double>(r.totalBytes) / 1048576.0, r.ramPct());
  out += b;
  out += r.ok ? "  verdict: fits\n" : "  verdict: REFUSED\n";
  for (const auto& p : r.problems) out += "    problem: " + p + "\n";
  for (const auto& w : r.warnings) out += "    warning: " + w + "\n";
  return out;
}

}  // namespace pedal
