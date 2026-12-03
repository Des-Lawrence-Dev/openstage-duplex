#pragma once
// Built-in node types and the factory that builds them from preset JSON.
//
//   input, output              physical/logical bus endpoints
//   gain, split, gate, drive, eq, delay, reverb, cab
//   pan, width, pingpong,      cross-channel nodes; must be stereo
//   compressor
//   mixer (alias: join)        up to 8 separate inputs, per-input gain
//   neural                     WaveNet-lite model runner
//   host_send                  tap a signal off to the host (passes through)
//   host_return                a signal coming from the host (backing track etc.)
//   host_insert                send to host and return it, with dry fallback
//   clap                       a CLAP plugin loaded from a .clap file (src/plugin/clap_node.hpp)

#include <memory>
#include <string>
#include <vector>

#include "core/json.hpp"
#include "dsp/node.hpp"
#include "host/host_link.hpp"

namespace pedal {

class InputNode : public Node {
 public:
  InputNode(const std::string& id, int bus);
  int bus() const { return bus_; }
  void setSource(const float* p) { src_ = p; }  // set by the engine each block
  int maxInputs() const override { return 0; }

 protected:
  void process(const float* const* ins, int nIns, float* out, int n) override;

 private:
  int bus_;
  const float* src_ = nullptr;
};

class OutputNode : public Node {
 public:
  OutputNode(const std::string& id, int bus);
  int bus() const { return bus_; }

 protected:
  void process(const float* const* ins, int nIns, float* out, int n) override;

 private:
  int bus_;
  float lastGain_ = 1.0f;
};

struct NodeContext {
  std::string baseDir;                         // for resolving relative model/IR paths
  HostLink* link = nullptr;                    // required for host_* nodes
  double engineRate = 0.0;                     // engine sample rate, for warnings about mismatched models
  int lane = 0;                                // 0 = left/mono instance, 1 = right instance of a stereo node
  std::vector<std::string>* warnings = nullptr;
};

// config is the node's "config" object (structural settings, not live parameters).
std::unique_ptr<Node> createNode(const std::string& type, const std::string& id, const Json& config,
                                 NodeContext& ctx, std::string* err);

const std::vector<std::string>& nodeTypes();

}  // namespace pedal
