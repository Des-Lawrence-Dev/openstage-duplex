#pragma once
// CLAP plugin host node: loads a .clap bundle, runs one plugin instance as a signal-chain node.
//
//   {"id":"amp","type":"clap","config":{"path":"plugins/MyAmp.clap","plugin_id":"com.vendor.amp","params":["gain","tone"]},
//    "params":{"gain":0.6}}
//
// Ports: needs one audio input and one audio output on its main port, mono or stereo. A stereo plugin is fed the
// mono lane signal on both channels and its output channels are averaged (use a stereo chain through two lanes for
// true stereo: the preset loader builds a second instance for the right lane). Extra ports (sidechain, aux) are not connected.
// Parameters: up to 16 plugin parameters are exposed as node params (by default the first 16 visible, writable ones),
// names are the plugin's own names lower-cased with non-alphanumerics replaced by '_'.
//
// Not done yet: runs in-process (a plugin crash takes the pedal down), no state save/restore, no GUI, no host extensions
// beyond the bare minimum (the host reports no extensions, so plugins that insist on thread-check or log may refuse to load).
#include <memory>
#include <string>
#include <vector>

#include "core/json.hpp"
#include "dsp/node.hpp"

namespace pedal {

struct ClapPluginInfo {
  std::string id, name, vendor, version;
};

// Lists the plugins in a .clap file without instantiating them. False and *err on failure.
bool listClapPlugins(const std::string& path, std::vector<ClapPluginInfo>& out, std::string* err);

// Returns nullptr and sets *err if the file, plugin id or its ports are unusable.
std::unique_ptr<Node> createClapNode(const std::string& id, const Json& config, const std::string& baseDir, std::string* err);

}  // namespace pedal
