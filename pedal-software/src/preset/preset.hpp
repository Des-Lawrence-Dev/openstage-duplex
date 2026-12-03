#pragma once
// A preset is a graph definition plus scenes and control bindings, stored as
// JSON (schema: contracts/preset-format.md). buildPreset() validates the whole
// document and returns a compiled graph, or a precise error. Nothing here runs
// on the audio thread.

#include <memory>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "dsp/graph.hpp"
#include "dsp/nodes.hpp"
#include "engine/engine.hpp"

namespace pedal {

struct SceneDef {
  std::string name;
  std::vector<std::pair<std::string, float>> params;  // "node.param" -> value
  std::vector<std::pair<std::string, bool>> bypass;   // node id -> bypassed
  std::vector<std::vector<uint8_t>> midi;             // MIDI messages sent when the scene is recalled
};

struct BindingDef {
  std::string source;      // fs1..fs10, knob1..knob4, exp1, exp2, host
  std::string on = "press";  // press | release | tap | hold   (switches only)
  std::string action;      // toggle_bypass set_bypass scene next_scene prev_scene param param_nudge tap_tempo host mode
  std::string target;      // node id, "node.param", scene name, or mode name
  std::string label;       // scribble-strip text
  std::string color;       // scribble-strip colour name
  float step = 0.02f;      // param_nudge: fraction of range per detent
  float from = 0.0f, to = 0.0f;  // param: explicit range (used when hasRange)
  bool hasRange = false;
  float value = 1.0f;      // set_bypass: 1 = bypass on
  Json message;            // host: message to send
};

// Note length in quarter notes for "1/1" "1/2" "1/4" "1/8" "1/16", with "." (dotted) or "t" (triplet). False if unknown.
bool parseDivision(const std::string& s, double& beats);

struct TempoSyncDef {
  std::string node;     // a node with a time_ms parameter (delay)
  std::string division; // "1/4", "1/8.", "1/8t", ...
  double beats = 1.0;   // length in quarter notes
};

struct PresetDef {
  std::string name;
  int defaultScene = 0;
  std::string screen;  // optional path to a live-screen layout
  std::vector<std::vector<uint8_t>> midiOnLoad;  // MIDI messages sent when the preset loads (before its first scene)
  std::vector<TempoSyncDef> tempoSync;  // nodes whose time_ms follows the tempo
  std::vector<SceneDef> scenes;
  std::vector<BindingDef> bindings;
};

struct PresetBuild {
  std::unique_ptr<Graph> graph;
  PresetDef def;
  std::vector<std::string> warnings;
};

bool buildPreset(const Json& doc, const AudioConfig& cfg, NodeContext& ctx, PresetBuild& out, std::string* err);

}  // namespace pedal
