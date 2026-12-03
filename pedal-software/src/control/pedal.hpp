#pragma once
// Pedal: the control-thread facade over the whole system. It owns the engine,
// the host link and bridge, and the state bus; loads presets; recalls scenes;
// and turns footswitch / knob / expression events into engine commands.
//
// Threading
//   control thread  everything except processBlock()
//   audio thread    processBlock() only
// They meet at the engine's two lock-free queues.

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "control/host_bridge.hpp"
#include "control/state_bus.hpp"
#include "control/tuner.hpp"
#include "dsp/pitch.hpp"
#include <memory>
#include "engine/budget.hpp"
#include "engine/engine.hpp"
#include "engine/thermal.hpp"
#include "host/host_link.hpp"
#include "preset/preset.hpp"

namespace pedal {

struct PedalOptions {
  ResourceProfile profile = ResourceProfile::devSim();  // what the installed compute cartridge can do
  BudgetPolicy budgetPolicy = BudgetPolicy::Scenes;      // Scenes: peak scene must fit; Strict: all nodes at once
  bool allowOverBudget = false;     // true loads presets and accepts toggles that exceed the budget anyway
  int hostRoundTripSamples = 192;   // USB audio round trip assumed by host taps
  double overloadThreshold = 0.0;   // watchdog (block time / block duration); 0 = off
  double holdMs = 500.0;            // press length that counts as a "hold"
  ThermalConfig thermal;            // thresholds for load shedding on a fanless cartridge
};

struct ControlEvent {
  enum Kind { Press, Release, Delta, Value };
  std::string source;  // fs1..fs10, knob1..knob4, exp1, exp2
  Kind kind = Press;
  float value = 0.0f;  // Delta: detents (+/-); Value: 0..1
};

class Pedal {
 public:
  explicit Pedal(const AudioConfig& cfg, const PedalOptions& opt = PedalOptions());
  ~Pedal();
  Pedal(const Pedal&) = delete;
  Pedal& operator=(const Pedal&) = delete;

  // ---- control thread
  bool loadPresetText(const std::string& json, const std::string& baseDir, std::string* err);
  bool loadPresetFile(const std::string& path, std::string* err);

  bool setMode(Mode m);
  Mode mode() const { return mode_; }
  void setMonitor(bool on);
  void setSafeMode(bool on);

  bool setScene(int index);
  bool setSceneByName(const std::string& name);
  int sceneIndex() const { return scene_; }
  int sceneCount() const { return static_cast<int>(def_.scenes.size()); }

  bool setParam(const std::string& key, float value);  // "node.param", clamped to range
  float param(const std::string& key) const;           // NaN if unknown
  bool setBypass(const std::string& node, bool bypass);
  bool toggleBypass(const std::string& node);
  bool bypassed(const std::string& node) const;

  void control(const ControlEvent& ev);
  // Run a control action given as JSON ({action, target, value, step, message, amount}); the same actions a
  // footswitch binding can run. Touchscreen taps use this, so a screen can do nothing a footswitch couldn't.
  void runAction(const Json& action);
  void tick(double dtMs);  // call ~every 5-20 ms: events, hold detection, host timeout

  // ---- audio thread
  void processBlock(const float* const* in, int nIn, float* const* out, int nOut, int n);

  // ---- access
  StateBus& state() { return state_; }
  HostBridge& host() { return host_; }
  // Tempo (bpm) that tempo_sync delays follow. Set by tap tempo and by the host transport; 0 = unknown.
  double tempo() const { return tempo_; }
  void setTempo(double bpm);
  HostLink& hostLink() { return link_; }
  Engine& engine() { return engine_; }
  const PresetDef& preset() const { return def_; }
  const std::vector<std::string>& warnings() const { return warnings_; }
  double costMacsPerSec() const { return cost_; }  // every node active at once
  const BudgetReport& budget() const { return report_; }
  double liveMacsPerSec() const;  // cost of the nodes active right now
  const std::string& lastRefusal() const { return refusal_; }

  // ---- thermal (control thread)
  // Feed a temperature reading (degrees C) directly, or give the pedal a source it polls once a second.
  void reportTemperature(double tempC, double dtMs = 0.0);
  // Moves through a set-list or preset library: delta +1 / -1, or an absolute 1-based position with absolute = true.
  // Returns false if it could not (the current preset stays). Set by persist/library's SetListPlayer.
  using PresetNavigator = std::function<bool(int position, bool absolute)>;
  // Where MIDI output goes (a MidiWriter, or a test hook). Without one, midi actions and scene MIDI do nothing.
  using MidiSender = std::function<void(const std::vector<uint8_t>&)>;
  void setMidiSender(MidiSender s) { midiSender_ = std::move(s); }
  void setPresetNavigator(PresetNavigator nav) { navigator_ = std::move(nav); }
  // Device settings from the touchscreen (brightness, MIDI channel, expression calibration, ...). Actions
  // {"action":"setting","target":key,"value":v} and {"action":"setting_step","target":key,"delta":n} reach this
  // handler; presets and the host cannot send them. The handler owns the keys (see docs/ui.md); false = refused.
  using SettingsHandler = std::function<bool(const std::string& key, const Json& value, bool relative)>;
  void setSettingsHandler(SettingsHandler h) { settingsHandler_ = std::move(h); }
  // ---- tuner (control thread). On: taps the input, mutes the outputs if tuner mute is set, and publishes tuner.* state.
  void setTunerOn(bool on);
  bool tunerOn() const { return tunerOn_; }
  void setTunerMute(bool mute);
  bool tunerMute() const { return tunerMute_; }
  void setTunerInput(int bus);  // 0 = in1 (default) .. 3 = usb_in_2
  int tunerInput() const { return tunerBus_; }
  void setTunerReference(double hz);
  void setTunerMode(int index);
  const Tuner& tuner() const { return tuner_; }
  void setTemperatureSource(std::function<double()> src) { tempSource_ = std::move(src); }
  const ThermalMonitor& thermal() const { return thermal_; }
  const std::vector<std::string>& shedNodes() const;
  int latencySamples() const { return latency_; }
  const AudioConfig& config() const { return cfg_; }

  // Simulated host (tools/tests): called once per block for every claimed tap.
  void setSimulatedHost(HostLink::SimProcessor p) { sim_ = std::move(p); }

 private:
  struct NodeMirror {
    std::string id, type;
    std::vector<ParamSpec> specs;
    std::vector<float> value;
    bool bypass = false;
    double macs = 0.0;  // cost per second when active
  };
  struct PressState {
    double heldMs = 0.0;
    bool holdFired = false;
  };

  bool push(const Command& c);
  void drainEvents();
  void publishAll();
  void publishParam(int node, int pi);
  void publishBypass(int node);
  void refreshIndicators();
  void publishBudget();
  void publishThermal();
  double limitMacs() const { return opt_.profile.effectiveMacsPerSec() * thermal_.derate(); }
  void shedToFit();
  void restoreShed();
  void forgetShed(int node);
  double liveCost(const std::vector<bool>& bypass) const;
  bool refuse(const std::string& why);
  bool applyScene(int index);
  bool setParamAt(int node, int pi, float v);
  void fire(const std::string& source, const std::string& on, float value);
  void runBinding(const BindingDef& b, float value);
  void runHostAction(const Json& msg);
  void tapTempo(const std::string& nodeId);
  void applyTempoSync();
  int findNode(const std::string& id) const;
  bool findParam(const std::string& key, int& node, int& pi) const;

  AudioConfig cfg_;
  PedalOptions opt_;
  StateBus state_;
  HostLink link_;
  HostBridge host_;
  Engine engine_;
  HostLink::SimProcessor sim_;

  PresetDef def_;
  std::vector<std::string> warnings_;
  std::vector<NodeMirror> nodes_;
  std::map<std::string, int> nodeIndex_;
  std::map<std::string, float> baseParams_;  // touched-by-scenes params at their preset values
  std::map<std::string, bool> baseBypass_;
  Mode mode_ = Mode::Hybrid;
  int scene_ = -1;
  double cost_ = 0.0;
  BudgetReport report_;
  std::string refusal_;
  ThermalMonitor thermal_;
  std::function<double()> tempSource_;
  PresetNavigator navigator_;
  SettingsHandler settingsHandler_;
  void publishChain();
  void publishControls();
  MidiSender midiSender_;
  void sendMidi(const std::vector<std::vector<uint8_t>>& msgs) {
    if (midiSender_)
      for (const auto& m : msgs) midiSender_(m);
  }
  double pollMs_ = 0.0;
  std::vector<int> shed_;  // nodes bypassed by the thermal supervisor, in shed order
  mutable std::vector<std::string> shedNames_;
  int latency_ = 0;
  double nowMs_ = 0.0, lastTapMs_ = -1e9;
  double tempo_ = 0.0;  // bpm, 0 = unknown (tap tempo or host transport)
  std::map<std::string, PressState> pressed_;
  Tuner tuner_;
  std::unique_ptr<PitchTracker> tracker_;
  bool tunerOn_ = false, tunerMute_ = true;
  int tunerBus_ = 0;
  unsigned long long tapSeen_ = 0;
  double tunerMs_ = 0.0;
  void applyTunerEngine();
  void publishTuner();
  void tunerTick(double dtMs);
};

}  // namespace pedal
