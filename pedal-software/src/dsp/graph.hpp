#pragma once
// A signal graph: nodes plus directed edges. Fan-out (one output feeding many
// nodes) is how splits work; several edges into a node are summed (joins) or,
// for multi-input nodes like the mixer, kept separate. compile() orders the
// graph, rejects cycles, and inserts delay compensation so parallel paths with
// different latencies (e.g. a host round trip beside a plain chain) re-align
// at every join.
//
// Stereo: a logical node may own a second (right) instance. The graph expands
// it into two physical lanes at compile time, so nodes themselves stay mono.
// Edge rules: mono->mono and stereo->stereo connect lane to lane; mono->stereo
// feeds both lanes; stereo->mono averages left and right (halving each).
// Multi-input nodes (mixer) refuse a stereo source on a mono mixer.

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "dsp/node.hpp"

namespace pedal {

class InputNode;
class OutputNode;

class Graph {
 public:
  Graph();
  ~Graph();
  Graph(const Graph&) = delete;
  Graph& operator=(const Graph&) = delete;

  static int liveCount();  // number of Graph objects alive (leak checks in tests)

  // Returns the node index, or -1 with *err set (duplicate id).
  int add(std::unique_ptr<Node> n, std::string* err = nullptr);
  // A stereo node: `left` is the node the rest of the system sees; `right` is its twin.
  int addStereo(std::unique_ptr<Node> left, std::unique_ptr<Node> right, std::string* err = nullptr);
  bool connect(const std::string& from, const std::string& to, float gain, std::string* err);
  bool compile(const AudioConfig& cfg, std::string* err);

  void process(int n);  // n <= kMaxBlock; audio thread

  int size() const { return static_cast<int>(nodes_.size()); }
  int indexOf(const std::string& id) const;
  Node* node(int i) { return nodes_[static_cast<size_t>(i)].get(); }  // left / mono instance
  const Node* node(int i) const { return nodes_[static_cast<size_t>(i)].get(); }
  int channels(int i) const { return right_[static_cast<size_t>(i)] ? 2 : 1; }
  // Audio thread: apply to every lane of logical node i.
  void setParam(int i, int pi, float v);
  void setBypass(int i, bool b);
  // Cost and memory of logical node i summed over its lanes.
  double macsPerSampleOf(int i) const;
  size_t memoryBytesOf(int i) const;
  const float* nodeOutput(int i) const { return out_[static_cast<size_t>(lphys_[static_cast<size_t>(i)])].data(); }

  const std::vector<InputNode*>& inputs() const { return inputs_; }
  const std::vector<OutputNode*>& outputs() const { return outputs_; }
  // Signal of the k-th entry of outputs() after process(); no lookups on the audio thread.
  const float* outputSignal(size_t k) const { return out_[static_cast<size_t>(outputIdx_[k])].data(); }

  int latencyToOutputs() const { return latency_; }  // worst-case input->output delay, samples
  int nodeArrival(int i) const { return outArrival_[static_cast<size_t>(lphys_[static_cast<size_t>(i)])]; }
  int edgeCompensation(const std::string& from, const std::string& to) const;
  double macsPerSecond() const { return macs_; }
  size_t overheadBytes() const { return overhead_; }  // graph-owned buffers: outputs, sums, edge delays

 private:
  struct LEdge {
    int from = 0;
    float gain = 1.0f;
  };
  struct InEdge {
    int from = 0;  // physical node index
    float gain = 1.0f;
    int comp = 0;
    DelayLine dl;
    std::vector<float> buf;
  };
  const float* fetch(InEdge& e, int n);

  int widthOf(int i) const { return channels(i); }

  std::vector<std::unique_ptr<Node>> nodes_, right_;  // logical nodes; right_[i] is null for mono
  std::unordered_map<std::string, int> byId_;
  std::vector<std::vector<LEdge>> lin_;  // logical edges into each logical node
  std::vector<Node*> phys_;              // physical lanes in execution order (after compile)
  std::vector<int> lphys_, rphys_;       // logical -> physical left / right (-1 if mono)
  std::vector<std::vector<InEdge>> in_;  // physical edges
  std::vector<std::vector<float>> out_, sum_;
  std::vector<float> silence_;
  std::vector<int> outArrival_;
  std::vector<InputNode*> inputs_;
  std::vector<OutputNode*> outputs_;
  std::vector<int> outputIdx_;
  int latency_ = 0;
  double macs_ = 0.0;
  size_t overhead_ = 0;
  bool compiled_ = false;
};

}  // namespace pedal
