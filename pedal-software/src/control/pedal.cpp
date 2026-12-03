#include "control/pedal.hpp"
#include "hw/midi_out.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>

namespace pedal {
namespace {

std::string dirOf(const std::string& path) {
  const size_t s = path.find_last_of('/');
  return s == std::string::npos ? std::string() : path.substr(0, s);
}

double round1(double v) { return std::round(v * 10.0) / 10.0; }

}  // namespace

Pedal::Pedal(const AudioConfig& cfg, const PedalOptions& opt)
    : cfg_(cfg), opt_(opt), host_(state_, link_), engine_(cfg, opt.overloadThreshold), thermal_(opt.thermal) {
  link_.configure(opt.hostRoundTripSamples, cfg.blockSize);
  host_.setActionHandler([this](const Json& m) { runHostAction(m); });
  state_.set("mode", Json(modeName(mode_)));
  state_.set("host.connected", Json(false));
  state_.set("safe_mode", Json(false));
  publishThermal();
}

Pedal::~Pedal() { drainEvents(); }

bool Pedal::push(const Command& c) { return engine_.pushCommand(c); }

// ------------------------------------------------------------------ presets

bool Pedal::loadPresetFile(const std::string& path, std::string* err) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    if (err) *err = "cannot open preset '" + path + "'";
    return false;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  return loadPresetText(ss.str(), dirOf(path), err);
}

bool Pedal::loadPresetText(const std::string& text, const std::string& baseDir, std::string* err) {
  auto fail = [&](const std::string& m) {
    if (err) *err = m;
    return false;
  };
  Json doc;
  try {
    doc = Json::parse(text);
  } catch (const std::exception& e) {
    return fail(e.what());
  }

  NodeContext ctx;
  ctx.baseDir = baseDir;
  ctx.link = &link_;
  PresetBuild built;
  std::string e;
  if (!buildPreset(doc, cfg_, ctx, built, &e)) return fail(e);

  const double cost = built.graph->macsPerSecond();
  BudgetReport report = evaluateBudget(*built.graph, built.def, cfg_, opt_.profile, opt_.budgetPolicy);
  if (!report.ok && !opt_.allowOverBudget) {
    std::string m = "preset refused: ";
    for (size_t i = 0; i < report.problems.size(); ++i) m += (i ? "; " : "") + report.problems[i];
    return fail(m);
  }
  if (!report.ok) report.warnings.push_back("over budget, loaded anyway (allowOverBudget)");

  // Everything the scenes touch must fit in one atomic command batch.
  std::set<std::string> touchedP, touchedB;
  for (const auto& sc : built.def.scenes) {
    for (const auto& p : sc.params) touchedP.insert(p.first);
    for (const auto& b : sc.bypass) touchedB.insert(b.first);
  }
  if (touchedP.size() + touchedB.size() > 400) return fail("scenes touch too many parameters (limit 400)");

  // Mirror of the new graph's state (what the engine will hold once it swaps in).
  std::vector<NodeMirror> mirror;
  std::map<std::string, int> index;
  for (int i = 0; i < built.graph->size(); ++i) {
    const Node* n = built.graph->node(i);
    NodeMirror m;
    m.id = n->id();
    m.type = n->type();
    for (int p = 0; p < n->params().count(); ++p) {
      m.specs.push_back(n->params().spec(p));
      m.value.push_back(n->params().target(p));
    }
    m.bypass = n->bypassed();
    m.macs = built.graph->macsPerSampleOf(i) * cfg_.sampleRate;
    index[m.id] = i;
    mirror.push_back(std::move(m));
  }

  const int latency = built.graph->latencyToOutputs();
  Command swap;
  swap.type = Command::SwapGraph;
  swap.p = built.graph.get();
  if (!push(swap)) return fail("engine command queue is full; try again");
  built.graph.release();  // the engine owns it now

  def_ = std::move(built.def);
  warnings_ = std::move(built.warnings);
  nodes_ = std::move(mirror);
  nodeIndex_ = std::move(index);
  cost_ = cost;
  report_ = std::move(report);
  refusal_.clear();
  warnings_.insert(warnings_.end(), report_.warnings.begin(), report_.warnings.end());
  latency_ = latency;
  scene_ = -1;

  baseParams_.clear();
  baseBypass_.clear();
  for (const auto& k : touchedP) {
    int ni, pi;
    if (findParam(k, ni, pi)) baseParams_[k] = nodes_[static_cast<size_t>(ni)].value[static_cast<size_t>(pi)];
  }
  for (const auto& k : touchedB) baseBypass_[k] = nodes_[static_cast<size_t>(findNode(k))].bypass;

  shed_.clear();
  publishAll();
  sendMidi(def_.midiOnLoad);
  if (!def_.scenes.empty()) applyScene(def_.defaultScene);
  applyTempoSync();
  if (thermal_.derate() < 1.0) shedToFit();
  refreshIndicators();
  return true;
}

// ------------------------------------------------------------------ state publishing

void Pedal::publishParam(int node, int pi) {
  const NodeMirror& n = nodes_[static_cast<size_t>(node)];
  const ParamSpec& sp = n.specs[static_cast<size_t>(pi)];
  state_.set("param." + n.id + "." + sp.name, Json(static_cast<double>(n.value[static_cast<size_t>(pi)])));
  Json range = Json::array();
  range.push(Json(static_cast<double>(sp.min)));
  range.push(Json(static_cast<double>(sp.max)));
  state_.set("range." + n.id + "." + sp.name, range);
}

void Pedal::runAction(const Json& a) {
  const std::string act = a["action"].asString();
  if (act == "setting" || act == "setting_step") {  // touchscreen-only: not a preset action
    if (settingsHandler_) settingsHandler_(a["target"].asString(), act == "setting" ? a["value"] : a["delta"], act == "setting_step");
    return;
  }
  BindingDef b;
  b.action = a["action"].asString();
  b.target = a["target"].asString();
  b.value = static_cast<float>(a["value"].asNumber(1.0));
  b.step = static_cast<float>(a["step"].asNumber(0.02));
  b.message = a["message"];
  if (a.has("from") && a.has("to")) {  // `param` over an explicit range (a screen knob with its own range)
    b.hasRange = true;
    b.from = static_cast<float>(a["from"].asNumber());
    b.to = static_cast<float>(a["to"].asNumber());
  }
  runBinding(b, static_cast<float>(a["amount"].asNumber(1.0)));
}

void Pedal::publishBypass(int node) {
  const NodeMirror& n = nodes_[static_cast<size_t>(node)];
  state_.set("node." + n.id + ".bypass", Json(n.bypass));
  publishChain();
}

// The signal chain as the Chain page shows it: [{id, type, on, cost}] in graph order, cost = % of the compute budget.
void Pedal::publishChain() {
  const double eff = opt_.profile.effectiveMacsPerSec();
  Json arr = Json::array();
  for (const auto& n : nodes_) {
    Json o = Json::object();
    o.set("id", Json(n.id));
    o.set("type", Json(n.type));
    o.set("on", Json(!n.bypass));
    o.set("cost", Json(round1(eff > 0 ? 100.0 * n.macs / eff : 0.0)));
    arr.push(o);
  }
  state_.set("chain.nodes", arr);
  state_.set("chain.count", Json(static_cast<int>(nodes_.size())));
}

void Pedal::publishAll() {
  publishTuner();
  state_.set("preset.name", Json(def_.name));
  state_.set("preset.cost_pct", Json(round1(report_.computePct(report_.gateMacs))));
  publishBudget();
  state_.set("preset.latency_samples", Json(latency_));
  state_.set("preset.latency_ms", Json(round1(1000.0 * latency_ / cfg_.sampleRate)));
  Json names = Json::array();
  for (const auto& s : def_.scenes) names.push(Json(s.name));
  state_.set("preset.scenes", names);
  state_.set("scene.count", Json(static_cast<int>(def_.scenes.size())));
  std::string firstEditable;
  for (int i = 0; i < static_cast<int>(nodes_.size()); ++i) {
    const NodeMirror& nm = nodes_[static_cast<size_t>(i)];
    publishBypass(i);
    for (int p = 0; p < static_cast<int>(nm.specs.size()); ++p) publishParam(i, p);
    Json pn = Json::array();
    for (const auto& sp : nm.specs) pn.push(Json(sp.name));
    state_.set("node." + nm.id + ".params", pn);
    state_.set("node." + nm.id + ".type", Json(nm.type));
    if (firstEditable.empty() && !nm.specs.empty() && nm.type != "input" && nm.type != "output") firstEditable = nm.id;
  }
  // The node the Edit page shows: keep the user's pick if it still exists, else the first block with parameters.
  const std::string sel = state_.get("ui.node").asString();
  if (findNode(sel) < 0 || sel.empty()) state_.set("ui.node", Json(firstEditable));
  publishControls();
}

// What each footswitch / knob / pedal does in this preset, for the Controls page: [{src, on, what, label}].
void Pedal::publishControls() {
  auto upper = [](std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
  };
  Json arr = Json::array();
  for (const auto& b : def_.bindings) {
    std::string what = b.action;
    if (b.action == "toggle_bypass") what = "Toggle " + b.target;
    else if (b.action == "set_bypass") what = std::string(b.value >= 0.5f ? "Bypass " : "Enable ") + b.target;
    else if (b.action == "scene") what = "Scene: " + b.target;
    else if (b.action == "next_scene") what = "Next scene";
    else if (b.action == "prev_scene") what = "Previous scene";
    else if (b.action == "param") what = "Set " + b.target;
    else if (b.action == "param_nudge") what = "Adjust " + b.target;
    else if (b.action == "tap_tempo") what = "Tap tempo (" + b.target + ")";
    else if (b.action == "host") what = "Host: " + b.message["t"].asString() + " " + b.message["op"].asString();
    else if (b.action == "mode") what = "Mode: " + b.target;
    else if (b.action == "next_preset") what = "Next song";
    else if (b.action == "prev_preset") what = "Previous song";
    else if (b.action == "goto_preset") what = "Go to song " + b.target;
    else if (b.action == "midi") what = "Send MIDI " + b.message["type"].asString();
    Json o = Json::object();
    o.set("src", Json(upper(b.source)));
    o.set("on", Json(b.on));
    o.set("what", Json(what));
    o.set("label", Json(b.label));
    arr.push(o);
  }
  state_.set("controls.list", arr);
  state_.set("controls.count", Json(static_cast<int>(arr.size())));
}

void Pedal::refreshIndicators() {
  std::set<int> seen;
  for (const auto& b : def_.bindings) {
    if (b.source.size() < 3 || b.source.compare(0, 2, "fs") != 0) continue;
    const int n = std::atoi(b.source.c_str() + 2);
    if (n < 1 || b.label.empty() || seen.count(n)) continue;
    seen.insert(n);
    bool lit = false;
    if (b.action == "toggle_bypass" || b.action == "set_bypass") {
      const int ni = findNode(b.target);
      if (ni >= 0) lit = b.action == "toggle_bypass" ? !nodes_[static_cast<size_t>(ni)].bypass
                                                      : nodes_[static_cast<size_t>(ni)].bypass == (b.value >= 0.5f);
    } else if (b.action == "scene") {
      lit = scene_ >= 0 && def_.scenes[static_cast<size_t>(scene_)].name == b.target;
    }
    const std::string p = "fs." + std::to_string(n) + ".";
    state_.set(p + "label", Json(b.label));
    state_.set(p + "color", Json(b.color));
    state_.set(p + "led", Json(lit));
  }
  // Front-panel knobs: what each one turns, so the faceplate (and the screen) can label it.
  for (int k = 1; k <= 4; ++k) {
    std::string label, target;
    for (const auto& b : def_.bindings) {
      if (b.source != "knob" + std::to_string(k)) continue;
      target = b.target;
      label = b.label;
      if (label.empty()) {
        label = b.target;  // node.param -> "NODE PARAM"
        for (auto& ch : label) ch = (ch == '_' || ch == '.') ? ' ' : static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
      }
      break;
    }
    state_.set("knob." + std::to_string(k) + ".label", Json(label));
    state_.set("knob." + std::to_string(k) + ".target", Json(target));
  }
}

// ------------------------------------------------------------------ budget

// Bypassed nodes still copy their input through: about one operation per sample.
double Pedal::liveCost(const std::vector<bool>& bypass) const {
  double c = 0.0;
  for (size_t i = 0; i < nodes_.size(); ++i) c += bypass[i] ? cfg_.sampleRate : nodes_[i].macs;
  return c;
}

double Pedal::liveMacsPerSec() const {
  std::vector<bool> b;
  for (const auto& n : nodes_) b.push_back(n.bypass);
  return liveCost(b);
}

void Pedal::publishBudget() {
  const double eff = opt_.profile.effectiveMacsPerSec();
  state_.set("budget.profile", Json(opt_.profile.name));
  state_.set("budget.policy", Json(opt_.budgetPolicy == BudgetPolicy::Strict ? "strict" : "scenes"));
  state_.set("budget.live_pct", Json(round1(100.0 * liveMacsPerSec() / eff)));
  state_.set("budget.scene_peak_pct", Json(round1(report_.computePct(report_.scenePeakMacs))));
  state_.set("budget.worst_case_pct", Json(round1(report_.computePct(report_.worstCaseMacs))));
  state_.set("budget.ram_pct", Json(round1(report_.ramPct())));
  state_.set("budget.ram_mb", Json(round1(static_cast<double>(report_.totalBytes) / 1048576.0)));
  state_.set("budget.refused", Json(refusal_));
}

const std::vector<std::string>& Pedal::shedNodes() const {
  shedNames_.clear();
  for (int ni : shed_) shedNames_.push_back(nodes_[static_cast<size_t>(ni)].id);
  return shedNames_;
}

void Pedal::forgetShed(int node) {
  for (size_t i = 0; i < shed_.size(); ++i)
    if (shed_[i] == node) {
      shed_.erase(shed_.begin() + static_cast<long>(i));
      return;
    }
}

void Pedal::publishThermal() {
  state_.set("thermal.state", Json(thermalStateName(thermal_.state())));
  state_.set("thermal.derate_pct", Json(round1(100.0 * thermal_.derate())));
  Json names = Json::array();
  for (int ni : shed_) names.push(Json(nodes_[static_cast<size_t>(ni)].id));
  state_.set("thermal.shed", names);
}

// Bypass the costliest processing nodes until the live load fits the (derated) budget.
void Pedal::shedToFit() {
  std::vector<bool> b;
  for (const auto& n : nodes_) b.push_back(n.bypass);
  std::vector<int> cand;
  for (size_t i = 0; i < nodes_.size(); ++i) {
    const std::string& t = nodes_[i].type;
    if (!b[i] && t != "input" && t != "output" && t.compare(0, 5, "host_") != 0) cand.push_back(static_cast<int>(i));
  }
  std::sort(cand.begin(), cand.end(), [&](int x, int y) { return nodes_[static_cast<size_t>(x)].macs > nodes_[static_cast<size_t>(y)].macs; });
  const double lim = limitMacs();
  for (int ni : cand) {
    if (liveCost(b) <= lim) break;
    Command c;
    c.type = Command::SetBypass;
    c.a = ni;
    c.b = 1;
    if (!push(c)) break;
    b[static_cast<size_t>(ni)] = true;
    nodes_[static_cast<size_t>(ni)].bypass = true;
    shed_.push_back(ni);
    publishBypass(ni);
  }
  publishBudget();
  refreshIndicators();
}

void Pedal::restoreShed() {
  std::vector<bool> b;
  for (const auto& n : nodes_) b.push_back(n.bypass);
  const double lim = limitMacs();
  while (!shed_.empty()) {
    const int ni = shed_.back();
    b[static_cast<size_t>(ni)] = false;
    if (liveCost(b) > lim) break;
    Command c;
    c.type = Command::SetBypass;
    c.a = ni;
    c.b = 0;
    if (!push(c)) break;
    nodes_[static_cast<size_t>(ni)].bypass = false;
    publishBypass(ni);
    shed_.pop_back();
  }
  publishBudget();
  refreshIndicators();
}

void Pedal::reportTemperature(double tempC, double dtMs) {
  const ThermalState before = thermal_.state();
  const ThermalState now = thermal_.update(tempC, dtMs);
  state_.set("thermal.temp_c", Json(round1(tempC)));
  if (now != before) {
    if (now == ThermalState::Critical) setSafeMode(true);
    else if (before == ThermalState::Critical) setSafeMode(false);
  }
  if (now >= ThermalState::Shedding) {
    if (now != ThermalState::Critical) shedToFit();
  } else if (!shed_.empty() && thermal_.restoreReady()) {
    restoreShed();
  }
  publishThermal();
}

bool Pedal::refuse(const std::string& why) {
  refusal_ = why;
  state_.set("budget.refused", Json(refusal_));
  return false;
}

// ------------------------------------------------------------------ lookups

int Pedal::findNode(const std::string& id) const {
  auto it = nodeIndex_.find(id);
  return it == nodeIndex_.end() ? -1 : it->second;
}

bool Pedal::findParam(const std::string& key, int& node, int& pi) const {
  const size_t dot = key.find('.');
  if (dot == std::string::npos) return false;
  node = findNode(key.substr(0, dot));
  if (node < 0) return false;
  const std::string pn = key.substr(dot + 1);
  const auto& specs = nodes_[static_cast<size_t>(node)].specs;
  for (size_t i = 0; i < specs.size(); ++i)
    if (specs[i].name == pn) {
      pi = static_cast<int>(i);
      return true;
    }
  return false;
}

float Pedal::param(const std::string& key) const {
  int ni, pi;
  if (!findParam(key, ni, pi)) return std::nanf("");
  return nodes_[static_cast<size_t>(ni)].value[static_cast<size_t>(pi)];
}

bool Pedal::bypassed(const std::string& node) const {
  const int ni = findNode(node);
  return ni >= 0 && nodes_[static_cast<size_t>(ni)].bypass;
}

// ------------------------------------------------------------------ parameter / bypass / scene

bool Pedal::setParamAt(int ni, int pi, float v) {
  NodeMirror& n = nodes_[static_cast<size_t>(ni)];
  const ParamSpec& sp = n.specs[static_cast<size_t>(pi)];
  v = clampf(v, sp.min, sp.max);
  Command c;
  c.type = Command::SetParam;
  c.a = ni;
  c.b = pi;
  c.f = v;
  if (!push(c)) return false;
  n.value[static_cast<size_t>(pi)] = v;
  publishParam(ni, pi);
  return true;
}

bool Pedal::setParam(const std::string& key, float v) {
  int ni, pi;
  return findParam(key, ni, pi) && setParamAt(ni, pi, v);
}

bool Pedal::setBypass(const std::string& node, bool bypass) {
  const int ni = findNode(node);
  if (ni < 0) return false;
  if (!bypass && nodes_[static_cast<size_t>(ni)].bypass && !opt_.allowOverBudget) {
    std::vector<bool> b;
    for (const auto& n : nodes_) b.push_back(n.bypass);
    b[static_cast<size_t>(ni)] = false;
    const double eff = opt_.profile.effectiveMacsPerSec(), lim = limitMacs(), after = liveCost(b);
    if (after > lim) {
      char m[220];
      std::snprintf(m, sizeof m, "cannot turn on '%s': compute budget would be %.0f%% (limit %.0f%%%s)", node.c_str(), 100.0 * after / eff,
                    100.0 * lim / eff, lim < eff ? ", reduced because the unit is hot" : "");
      return refuse(m);
    }
  }
  Command c;
  c.type = Command::SetBypass;
  c.a = ni;
  c.b = bypass ? 1 : 0;
  if (!push(c)) return false;
  nodes_[static_cast<size_t>(ni)].bypass = bypass;
  forgetShed(ni);
  refusal_.clear();
  publishBypass(ni);
  publishBudget();
  refreshIndicators();
  return true;
}

bool Pedal::toggleBypass(const std::string& node) {
  const int ni = findNode(node);
  return ni >= 0 && setBypass(node, !nodes_[static_cast<size_t>(ni)].bypass);
}

bool Pedal::applyScene(int index) {
  if (index < 0 || index >= static_cast<int>(def_.scenes.size())) return false;
  const SceneDef& sc = def_.scenes[static_cast<size_t>(index)];

  std::map<std::string, float> wantP = baseParams_;
  for (const auto& p : sc.params) wantP[p.first] = p.second;
  std::map<std::string, bool> wantB = baseBypass_;
  for (const auto& b : sc.bypass) wantB[b.first] = b.second;

  if (engine_.commandsQueued() + wantP.size() + wantB.size() + 4 > Engine::kCommandCapacity) return false;

  if (!opt_.allowOverBudget) {
    std::vector<bool> b;
    for (const auto& n : nodes_) b.push_back(n.bypass);
    for (const auto& kv : wantB) {
      const int ni = findNode(kv.first);
      if (ni >= 0) b[static_cast<size_t>(ni)] = kv.second;
    }
    const double eff = opt_.profile.effectiveMacsPerSec(), lim = limitMacs(), after = liveCost(b);
    if (after > lim) {
      char m[220];
      std::snprintf(m, sizeof m, "cannot switch to scene '%s': compute budget would be %.0f%% (limit %.0f%%%s)", sc.name.c_str(), 100.0 * after / eff,
                    100.0 * lim / eff, lim < eff ? ", reduced because the unit is hot" : "");
      return refuse(m);
    }
  }

  Command begin;
  begin.type = Command::BeginBatch;
  push(begin);
  std::vector<std::pair<int, int>> changedP;
  std::vector<int> changedB;
  for (const auto& kv : wantP) {
    int ni, pi;
    if (!findParam(kv.first, ni, pi)) continue;
    const ParamSpec& sp = nodes_[static_cast<size_t>(ni)].specs[static_cast<size_t>(pi)];
    const float v = clampf(kv.second, sp.min, sp.max);
    Command c;
    c.type = Command::SetParam;
    c.a = ni;
    c.b = pi;
    c.f = v;
    push(c);
    nodes_[static_cast<size_t>(ni)].value[static_cast<size_t>(pi)] = v;
    changedP.emplace_back(ni, pi);
  }
  for (const auto& kv : wantB) {
    const int ni = findNode(kv.first);
    if (ni < 0) continue;
    Command c;
    c.type = Command::SetBypass;
    c.a = ni;
    c.b = kv.second ? 1 : 0;
    push(c);
    nodes_[static_cast<size_t>(ni)].bypass = kv.second;
    forgetShed(ni);
    changedB.push_back(ni);
  }
  Command end;
  end.type = Command::EndBatch;
  push(end);

  for (const auto& pn : changedP) publishParam(pn.first, pn.second);
  for (int ni : changedB) publishBypass(ni);
  scene_ = index;
  refusal_.clear();
  publishBudget();
  state_.set("scene.index", Json(index));
  state_.set("scene.name", Json(sc.name));
  refreshIndicators();
  sendMidi(sc.midi);
  applyTempoSync();
  return true;
}

bool Pedal::setScene(int index) { return applyScene(index); }

bool Pedal::setSceneByName(const std::string& name) {
  for (size_t i = 0; i < def_.scenes.size(); ++i)
    if (def_.scenes[i].name == name) return applyScene(static_cast<int>(i));
  return false;
}

// ------------------------------------------------------------------ modes

bool Pedal::setMode(Mode m) {
  Command c;
  c.type = Command::SetMode;
  c.a = static_cast<int>(m);
  if (!push(c)) return false;
  mode_ = m;
  link_.setEnabled(m == Mode::Hybrid);
  state_.set("mode", Json(modeName(m)));
  return true;
}

void Pedal::setMonitor(bool on) {
  Command c;
  c.type = Command::SetMonitor;
  c.b = on ? 1 : 0;
  push(c);
  state_.set("monitor", Json(on));
}

void Pedal::setSafeMode(bool on) {
  Command c;
  c.type = Command::SetSafeMode;
  c.b = on ? 1 : 0;
  push(c);
  state_.set("safe_mode", Json(on));
}

// ------------------------------------------------------------------ controls

void Pedal::runBinding(const BindingDef& b, float value) {
  const std::string& a = b.action;
  if (a == "toggle_bypass") {
    toggleBypass(b.target);
  } else if (a == "set_bypass") {
    setBypass(b.target, b.value >= 0.5f);
  } else if (a == "scene") {
    setSceneByName(b.target);
  } else if (a == "next_scene" || a == "prev_scene") {
    const int n = sceneCount();
    if (n > 0) setScene(((scene_ < 0 ? 0 : scene_) + (a == "next_scene" ? 1 : n - 1)) % n);
  } else if (a == "param" || a == "param_nudge") {
    int ni, pi;
    if (!findParam(b.target, ni, pi)) return;
    const ParamSpec& sp = nodes_[static_cast<size_t>(ni)].specs[static_cast<size_t>(pi)];
    if (a == "param") {
      const float lo = b.hasRange ? b.from : sp.min, hi = b.hasRange ? b.to : sp.max;
      setParamAt(ni, pi, lo + clampf(value, 0.0f, 1.0f) * (hi - lo));
    } else {
      setParamAt(ni, pi, nodes_[static_cast<size_t>(ni)].value[static_cast<size_t>(pi)] + value * b.step * (sp.max - sp.min));
    }
  } else if (a == "next_preset" || a == "prev_preset") {
    if (navigator_) navigator_(a == "next_preset" ? 1 : -1, false);
  } else if (a == "goto_preset") {
    if (navigator_) navigator_(std::atoi(b.target.c_str()), true);
  } else if (a == "midi") {
    std::vector<uint8_t> bytes;
    std::string e;
    if (midiSender_ && buildMidiMessage(b.message, bytes, &e, true, value)) midiSender_(bytes);
  } else if (a == "tuner") {
    if (b.target == "on") setTunerOn(true);
    else if (b.target == "off") setTunerOn(false);
    else setTunerOn(!tunerOn_);
  } else if (a == "tap_tempo") {
    tapTempo(b.target);
  } else if (a == "host") {
    host_.send(b.message);
  } else if (a == "mode") {
    Mode m;
    if (parseMode(b.target, m)) setMode(m);
  }
}

void Pedal::tapTempo(const std::string& nodeId) {
  const double dt = nowMs_ - lastTapMs_;
  lastTapMs_ = nowMs_;
  if (dt < 150.0 || dt > 2500.0) return;
  bool synced = false;
  for (const auto& t : def_.tempoSync) synced = synced || t.node == nodeId;
  if (synced) setTempo(60000.0 / dt);  // a tap is a quarter note; the delay applies its own division
  else setParam(nodeId + ".time_ms", static_cast<float>(dt));
}

void Pedal::setTempo(double bpm) {
  if (!(bpm >= 20.0 && bpm <= 400.0)) return;
  tempo_ = bpm;
  state_.set("tempo.bpm", Json(std::round(bpm * 10.0) / 10.0));
  applyTempoSync();
}

void Pedal::applyTempoSync() {
  if (tempo_ <= 0.0) return;
  for (const auto& t : def_.tempoSync) setParam(t.node + ".time_ms", static_cast<float>(t.beats * 60000.0 / tempo_));
}

void Pedal::fire(const std::string& source, const std::string& on, float value) {
  // Copy: a binding may load a different preset in principle; never iterate a vector we might replace.
  const std::vector<BindingDef> bindings = def_.bindings;
  for (const auto& b : bindings)
    if (b.source == source && b.on == on) runBinding(b, value);
}

void Pedal::control(const ControlEvent& ev) {
  switch (ev.kind) {
    case ControlEvent::Press:
      pressed_[ev.source] = PressState();
      fire(ev.source, "press", 1.0f);
      break;
    case ControlEvent::Release: {
      auto it = pressed_.find(ev.source);
      if (it != pressed_.end()) {
        if (!it->second.holdFired && it->second.heldMs < opt_.holdMs) fire(ev.source, "tap", 1.0f);
        pressed_.erase(it);
      }
      fire(ev.source, "release", 1.0f);
      break;
    }
    case ControlEvent::Delta:
    case ControlEvent::Value: fire(ev.source, "press", ev.value); break;
  }
}

void Pedal::runHostAction(const Json& m) {
  BindingDef b;
  b.action = m["action"].asString();
  b.target = m["target"].asString();
  b.value = static_cast<float>(m["value"].asNumber(1.0));
  if (m.has("from") && m.has("to")) {
    b.hasRange = true;
    b.from = static_cast<float>(m["from"].asNumber());
    b.to = static_cast<float>(m["to"].asNumber());
  }
  // The host may only trigger the safe subset of actions: no mode changes, no outgoing host messages.
  static const std::set<std::string> allowed{"toggle_bypass", "set_bypass", "scene",   "next_scene",
                                             "prev_scene",    "param",      "param_nudge"};
  if (!allowed.count(b.action)) return;
  runBinding(b, static_cast<float>(m["amount"].asNumber(1.0)));
}

// ------------------------------------------------------------------ periodic work

void Pedal::drainEvents() {
  Event ev;
  while (engine_.popEvent(ev)) {
    switch (ev.type) {
      case Event::GraphRetired: delete static_cast<Graph*>(ev.p); break;
      case Event::MeterIn:
        state_.set("meter.in." + inputBusNames()[static_cast<size_t>(ev.a)], Json(round1(std::max(-90.0f, linToDb(ev.f)))));
        break;
      case Event::MeterOut:
        state_.set("meter.out." + outputBusNames()[static_cast<size_t>(ev.a)], Json(round1(std::max(-90.0f, linToDb(ev.f)))));
        break;
      case Event::CpuLoad: state_.set("cpu.load_pct", Json(round1(100.0 * ev.f))); break;
      case Event::SafeMode: state_.set("safe_mode", Json(ev.a != 0)); break;
    }
  }
}

void Pedal::tick(double dtMs) {
  nowMs_ += dtMs;
  drainEvents();
  tunerTick(dtMs);
  if (tempSource_) {
    pollMs_ += dtMs;
    if (pollMs_ >= 1000.0) {
      const double t = tempSource_();
      if (!std::isnan(t)) reportTemperature(t, pollMs_);
      pollMs_ = 0.0;
    }
  }
  host_.tick(dtMs);
  if (host_.connected() && state_.get("host.transport.playing").asBool()) {
    const double hb = state_.get("host.transport.bpm").asNumber();
    if (hb >= 20.0 && std::fabs(hb - tempo_) >= 0.05) setTempo(hb);  // the DAW is the tempo master while it plays
  }
  state_.set("host.underruns", Json(static_cast<double>(link_.underruns())));
  for (auto& kv : pressed_) {
    PressState& p = kv.second;
    if (p.holdFired) continue;
    p.heldMs += dtMs;
    if (p.heldMs >= opt_.holdMs) {
      p.holdFired = true;
      fire(kv.first, "hold", 1.0f);
    }
  }
}

void Pedal::processBlock(const float* const* in, int nIn, float* const* out, int nOut, int n) {
  engine_.process(in, nIn, out, nOut, n);
  if (sim_ && link_.alive()) link_.pumpSimulated(n, sim_);
}

}  // namespace pedal

namespace pedal {

void Pedal::applyTunerEngine() {
  Command c;
  c.type = Command::SetTuner;
  c.a = tunerBus_;
  c.b = (tunerOn_ ? 1 : 0) | (tunerOn_ && tunerMute_ ? 2 : 0);
  push(c);
}

void Pedal::publishTuner() {
  state_.set("tuner.on", Json(tunerOn_));
  state_.set("tuner.mute", Json(tunerMute_));
  state_.set("tuner.input", Json(tunerBus_));
  state_.set("tuner.ref", Json(tuner_.reference()));
  const auto& m = Tuner::modes()[static_cast<size_t>(tuner_.mode())];
  state_.set("tuner.mode", Json(std::string(m.id)));
  state_.set("tuner.mode_label", Json(std::string(m.label)));
  state_.set("tuner.mode_index", Json(tuner_.mode()));
  const Tuner::Display& d = tuner_.display();
  state_.set("tuner.active", Json(d.active));
  state_.set("tuner.live", Json(d.live));
  state_.set("tuner.note", Json(d.active ? d.note : std::string("-")));
  state_.set("tuner.octave", Json(d.active ? d.octave : 0));
  state_.set("tuner.cents", Json(d.active ? std::round(d.cents * 10.0) / 10.0 : 0.0));
  state_.set("tuner.freq", Json(d.active ? std::round(d.freq * 100.0) / 100.0 : 0.0));
  state_.set("tuner.string", Json(d.active ? d.string : 0));
  state_.set("tuner.in_tune", Json(d.active && d.inTune));
}

void Pedal::setTunerOn(bool on) {
  if (on == tunerOn_) return;
  tunerOn_ = on;
  if (on) {
    if (!tracker_) tracker_ = std::make_unique<PitchTracker>(cfg_.sampleRate);
    tracker_->reset();
    tuner_.reset();
    tapSeen_ = 0;
    tunerMs_ = 0.0;
  }
  applyTunerEngine();
  publishTuner();
}
void Pedal::setTunerMute(bool mute) {
  tunerMute_ = mute;
  applyTunerEngine();
  publishTuner();
}
void Pedal::setTunerInput(int bus) {
  tunerBus_ = std::max(0, std::min(kNumInputBuses - 1, bus));
  if (tracker_) tracker_->reset();
  tapSeen_ = 0;
  applyTunerEngine();
  publishTuner();
}
void Pedal::setTunerReference(double hz) {
  tuner_.setReference(hz);
  publishTuner();
}
void Pedal::setTunerMode(int index) {
  tuner_.setMode(index);
  publishTuner();
}

void Pedal::tunerTick(double dtMs) {
  if (!tunerOn_ || !tracker_) return;
  // Pull the new input samples from the engine tap and run the detector about every 40 ms.
  static thread_local std::vector<float> buf(Engine::kTapSize - 4096);
  unsigned long long total = 0;
  const unsigned long long fresh = [&] {
    unsigned long long t = 0;
    engine_.tapRead(nullptr, 0, &t);
    return t;
  }();
  if (fresh < tapSeen_) tapSeen_ = 0;
  unsigned long long want = fresh - tapSeen_;
  if (want > buf.size()) {  // fell behind (or first read): analyse only the most recent window
    want = std::min<unsigned long long>(buf.size(), 16384);
    tracker_->reset();
  }
  if (want > 0) {
    const size_t got = engine_.tapRead(buf.data(), static_cast<size_t>(want), &total);
    tracker_->push(buf.data(), got);
    tapSeen_ = total;
  }
  tunerMs_ += dtMs;
  if (tunerMs_ >= 40.0 && tracker_->ready()) {
    const PitchResult r = tracker_->analyze();
    tuner_.update(r.valid, r.freq, tunerMs_);
    tunerMs_ = 0.0;
    publishTuner();
  }
}

}  // namespace pedal
