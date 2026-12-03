#include "preset/preset.hpp"
#include "hw/midi_out.hpp"

#include <cmath>
#include <set>

namespace pedal {
namespace {

bool splitParamKey(const std::string& key, std::string& node, std::string& param) {
  const size_t dot = key.find('.');
  if (dot == std::string::npos || dot == 0 || dot + 1 >= key.size()) return false;
  node = key.substr(0, dot);
  param = key.substr(dot + 1);
  return true;
}

bool validParamKey(const Graph& g, const std::string& key, std::string* err) {
  std::string n, p;
  if (!splitParamKey(key, n, p)) {
    if (err) *err = "'" + key + "' is not of the form node.param";
    return false;
  }
  const int idx = g.indexOf(n);
  if (idx < 0) {
    if (err) *err = "unknown node '" + n + "' in '" + key + "'";
    return false;
  }
  if (g.node(idx)->params().indexOf(p) < 0) {
    if (err) *err = "node '" + n + "' (" + g.node(idx)->type() + ") has no parameter '" + p + "'";
    return false;
  }
  return true;
}

const std::set<std::string>& knownActions() {
  static const std::set<std::string> a{"toggle_bypass", "set_bypass", "scene",   "next_scene", "prev_scene",
                                       "param",         "param_nudge", "tap_tempo", "host",       "mode",
                                       "next_preset",   "prev_preset", "goto_preset", "midi", "tuner"};
  return a;
}

}  // namespace

bool buildPreset(const Json& doc, const AudioConfig& cfg, NodeContext& ctx, PresetBuild& out, std::string* err) {
  auto fail = [&](const std::string& m) {
    if (err) *err = m;
    return false;
  };
  if (!doc.isObject()) return fail("preset must be a JSON object");
  if (doc["version"].asInt(1) != 1) return fail("unsupported preset version " + std::to_string(doc["version"].asInt()));

  out.def = PresetDef();
  out.def.name = doc["name"].asString("Untitled");
  out.def.screen = doc["screen"].asString();
  auto graph = std::make_unique<Graph>();
  std::vector<std::string> warnings;
  ctx.warnings = &warnings;
  ctx.engineRate = cfg.sampleRate;

  // --- nodes
  if (!doc["nodes"].isArray() || doc["nodes"].size() == 0) return fail("preset needs a non-empty \"nodes\" array");
  for (const Json& nj : doc["nodes"].items()) {
    const std::string id = nj["id"].asString(), type = nj["type"].asString();
    if (id.empty() || type.empty()) return fail("every node needs \"id\" and \"type\"");
    if (id.find('.') != std::string::npos) return fail("node id '" + id + "' must not contain '.'");
    std::string e;
    ctx.lane = 0;
    auto node = createNode(type, id, nj["config"], ctx, &e);
    if (!node) return fail(e);
    std::unique_ptr<Node> right;
    if (nj["stereo"].asBool(false)) {
      if (type == "split") return fail("node '" + id + "': a split node cannot be stereo");
      Json rc = nj["config"].isObject() ? nj["config"] : Json::object();
      const char* key = (type == "input" || type == "output") ? "bus_r" : (type.compare(0, 5, "host_") == 0 ? "tap_r" : nullptr);
      if (key) {
        if (!rc.has(key)) return fail("node '" + id + "': a stereo " + type + " needs \"" + key + "\" in its config");
        rc.set(key == std::string("bus_r") ? "bus" : "tap", rc[key]);
      }
      ctx.lane = 1;
      right = createNode(type, id + "#r", rc, ctx, &e);
      ctx.lane = 0;
      if (!right) return fail(e);
    }
    for (const auto& kv : nj["params"].members()) {
      const int pi = node->params().indexOf(kv.first);
      if (pi < 0) return fail("node '" + id + "' (" + type + ") has no parameter '" + kv.first + "'");
      const ParamSpec& sp = node->params().spec(pi);
      const float v = static_cast<float>(kv.second.asNumber());
      if (v < sp.min || v > sp.max)
        warnings.push_back("node '" + id + "' parameter '" + kv.first + "' = " + std::to_string(v) + " clamped to [" +
                           std::to_string(sp.min) + ", " + std::to_string(sp.max) + "]");
      node->params().set(pi, v);
    }
    node->setBypass(nj["bypass"].asBool(false));
    if (right) {
      right->params() = node->params();
      right->setBypass(node->bypassed());
    }
    if (graph->addStereo(std::move(node), std::move(right), &e) < 0) return fail(e);
  }

  // --- edges: explicit objects and/or chain shorthand
  for (const Json& ej : doc["edges"].items()) {
    std::string e;
    const float gain = ej.has("gain_db") ? dbToLin(static_cast<float>(ej["gain_db"].asNumber())) : 1.0f;
    if (!graph->connect(ej["from"].asString(), ej["to"].asString(), gain, &e)) return fail(e);
  }
  for (const Json& cj : doc["chains"].items()) {
    if (!cj.isArray() || cj.size() < 2) return fail("each chain needs at least two node ids");
    for (size_t i = 0; i + 1 < cj.size(); ++i) {
      std::string e;
      if (!graph->connect(cj.at(i).asString(), cj.at(i + 1).asString(), 1.0f, &e)) return fail(e);
    }
  }

  std::string e;
  if (!graph->compile(cfg, &e)) return fail(e);
  if (graph->outputs().empty()) warnings.push_back("preset has no output nodes: it will be silent");

  // --- scenes
  std::set<std::string> sceneNames;
  for (const Json& sj : doc["scenes"].items()) {
    SceneDef sc;
    sc.name = sj["name"].asString();
    if (sc.name.empty()) return fail("every scene needs a \"name\"");
    if (!sceneNames.insert(sc.name).second) return fail("duplicate scene name '" + sc.name + "'");
    for (const auto& kv : sj["params"].members()) {
      if (!validParamKey(*graph, kv.first, &e)) return fail("scene '" + sc.name + "': " + e);
      sc.params.emplace_back(kv.first, static_cast<float>(kv.second.asNumber()));
    }
    for (const auto& kv : sj["bypass"].members()) {
      if (graph->indexOf(kv.first) < 0) return fail("scene '" + sc.name + "': unknown node '" + kv.first + "'");
      sc.bypass.emplace_back(kv.first, kv.second.asBool());
    }
    for (size_t mi = 0; mi < sj["midi"].size(); ++mi) {
      std::vector<uint8_t> bytes;
      if (!buildMidiMessage(sj["midi"].at(mi), bytes, &e, false)) return fail("scene '" + sc.name + "' midi #" + std::to_string(mi + 1) + ": " + e);
      sc.midi.push_back(std::move(bytes));
    }
    out.def.scenes.push_back(std::move(sc));
  }
  for (size_t mi = 0; mi < doc["midi_on_load"].size(); ++mi) {
    std::vector<uint8_t> bytes;
    if (!buildMidiMessage(doc["midi_on_load"].at(mi), bytes, &e, false)) return fail("midi_on_load #" + std::to_string(mi + 1) + ": " + e);
    out.def.midiOnLoad.push_back(std::move(bytes));
  }
  for (size_t ti = 0; ti < doc["tempo_sync"].size(); ++ti) {
    const Json& tj = doc["tempo_sync"].at(ti);
    TempoSyncDef t;
    t.node = tj["node"].asString();
    t.division = tj["division"].asString("1/4");
    const int ni = graph->indexOf(t.node);
    if (ni < 0) return fail("tempo_sync #" + std::to_string(ti + 1) + ": unknown node '" + t.node + "'");
    if (graph->node(ni)->params().indexOf("time_ms") < 0) return fail("tempo_sync #" + std::to_string(ti + 1) + ": node '" + t.node + "' has no time_ms parameter");
    if (!parseDivision(t.division, t.beats)) return fail("tempo_sync #" + std::to_string(ti + 1) + ": unknown division '" + t.division + "' (use 1/1 1/2 1/4 1/8 1/16, optionally with . or t)");
    out.def.tempoSync.push_back(t);
  }
  out.def.defaultScene = doc["default_scene"].asInt(0);
  if (!out.def.scenes.empty() && (out.def.defaultScene < 0 || out.def.defaultScene >= static_cast<int>(out.def.scenes.size())))
    return fail("default_scene is out of range");

  // --- control bindings
  for (const Json& bj : doc["controls"].items()) {
    BindingDef b;
    b.source = bj["source"].asString();
    b.on = bj["on"].asString("press");
    b.action = bj["action"].asString();
    b.target = bj["target"].asString();
    b.label = bj["label"].asString();
    b.color = bj["color"].asString();
    b.step = static_cast<float>(bj["step"].asNumber(0.02));
    b.value = static_cast<float>(bj["value"].asNumber(1.0));
    b.message = bj["message"];
    if (bj.has("from") && bj.has("to")) {
      b.hasRange = true;
      b.from = static_cast<float>(bj["from"].asNumber());
      b.to = static_cast<float>(bj["to"].asNumber());
    }
    if (b.source.empty()) return fail("every control binding needs a \"source\"");
    if (!knownActions().count(b.action)) return fail("control '" + b.source + "': unknown action '" + b.action + "'");
    if (b.on != "press" && b.on != "release" && b.on != "tap" && b.on != "hold")
      return fail("control '" + b.source + "': \"on\" must be press, release, tap or hold");

    const std::string where = "control '" + b.source + "' (" + b.action + "): ";
    if (b.action == "toggle_bypass" || b.action == "set_bypass" || b.action == "tap_tempo") {
      if (graph->indexOf(b.target) < 0) return fail(where + "unknown node '" + b.target + "'");
      if (b.action == "tap_tempo" && graph->node(graph->indexOf(b.target))->params().indexOf("time_ms") < 0)
        return fail(where + "node '" + b.target + "' has no time_ms parameter");
    } else if (b.action == "param" || b.action == "param_nudge") {
      if (!validParamKey(*graph, b.target, &e)) return fail(where + e);
    } else if (b.action == "scene") {
      if (!sceneNames.count(b.target)) return fail(where + "unknown scene '" + b.target + "'");
    } else if (b.action == "mode") {
      Mode m;
      if (!parseMode(b.target, m)) return fail(where + "unknown mode '" + b.target + "'");
    } else if (b.action == "midi") {
      std::vector<uint8_t> probe;
      if (!buildMidiMessage(b.message, probe, &e, true)) return fail(where + e);
    } else if (b.action == "goto_preset") {
      if (b.target.empty() || b.target.find_first_not_of("0123456789") != std::string::npos || b.target == "0")
        return fail(where + "target must be a set-list position, 1 or more");
    } else if (b.action == "host") {
      if (!b.message.isObject()) return fail(where + "needs a \"message\" object");
    }
    out.def.bindings.push_back(std::move(b));
  }

  out.graph = std::move(graph);
  out.warnings = std::move(warnings);
  ctx.warnings = nullptr;
  return true;
}

bool parseDivision(const std::string& s, double& beats) {
  if (s.size() < 3 || s[0] != '1' || s[1] != '/') return false;
  std::string d = s.substr(2);
  char mod = 0;
  if (!d.empty() && (d.back() == '.' || d.back() == 't')) {
    mod = d.back();
    d.pop_back();
  }
  double whole;
  if (d == "1") whole = 4.0;
  else if (d == "2") whole = 2.0;
  else if (d == "4") whole = 1.0;
  else if (d == "8") whole = 0.5;
  else if (d == "16") whole = 0.25;
  else return false;
  beats = mod == '.' ? whole * 1.5 : mod == 't' ? whole * 2.0 / 3.0 : whole;
  return true;
}

}  // namespace pedal
