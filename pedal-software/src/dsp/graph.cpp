#include "dsp/graph.hpp"

#include <algorithm>
#include <atomic>
#include <deque>

#include "dsp/nodes.hpp"

namespace pedal {

namespace {
std::atomic<int> g_live{0};
constexpr int kMaxPtrs = 16;
}  // namespace

Graph::Graph() { g_live.fetch_add(1); }
Graph::~Graph() { g_live.fetch_sub(1); }
int Graph::liveCount() { return g_live.load(); }

int Graph::add(std::unique_ptr<Node> n, std::string* err) { return addStereo(std::move(n), nullptr, err); }

int Graph::addStereo(std::unique_ptr<Node> n, std::unique_ptr<Node> r, std::string* err) {
  if (byId_.count(n->id())) {
    if (err) *err = "duplicate node id '" + n->id() + "'";
    return -1;
  }
  const int idx = static_cast<int>(nodes_.size());
  byId_[n->id()] = idx;
  nodes_.push_back(std::move(n));
  if (r) r->setLane(1);
  right_.push_back(std::move(r));
  lin_.emplace_back();
  compiled_ = false;
  return idx;
}

int Graph::indexOf(const std::string& id) const {
  auto it = byId_.find(id);
  return it == byId_.end() ? -1 : it->second;
}

void Graph::setParam(int i, int pi, float v) {
  nodes_[static_cast<size_t>(i)]->params().set(pi, v);
  if (right_[static_cast<size_t>(i)]) right_[static_cast<size_t>(i)]->params().set(pi, v);
}

void Graph::setBypass(int i, bool b) {
  nodes_[static_cast<size_t>(i)]->setBypass(b);
  if (right_[static_cast<size_t>(i)]) right_[static_cast<size_t>(i)]->setBypass(b);
}

double Graph::macsPerSampleOf(int i) const {
  double m = nodes_[static_cast<size_t>(i)]->macsPerSample();
  if (right_[static_cast<size_t>(i)]) m += right_[static_cast<size_t>(i)]->macsPerSample();
  return m;
}

size_t Graph::memoryBytesOf(int i) const {
  size_t b = nodes_[static_cast<size_t>(i)]->memoryBytes();
  if (right_[static_cast<size_t>(i)]) b += right_[static_cast<size_t>(i)]->memoryBytes();
  return b;
}

bool Graph::connect(const std::string& from, const std::string& to, float gain, std::string* err) {
  const int f = indexOf(from), t = indexOf(to);
  auto fail = [&](const std::string& m) {
    if (err) *err = m;
    return false;
  };
  if (f < 0) return fail("edge from unknown node '" + from + "'");
  if (t < 0) return fail("edge to unknown node '" + to + "'");
  if (f == t) return fail("node '" + from + "' cannot feed itself");
  Node* dst = nodes_[static_cast<size_t>(t)].get();
  if (dst->maxInputs() == 0) return fail("node '" + to + "' is a source and has no inputs");
  if (dst->maxInputs() > 1 && !dst->crossLane() && static_cast<int>(lin_[static_cast<size_t>(t)].size()) >= dst->maxInputs())
    return fail("node '" + to + "' already has its maximum of " + std::to_string(dst->maxInputs()) + " inputs");
  if (dst->crossLane() && !lin_[static_cast<size_t>(t)].empty())
    return fail("node '" + to + "' (" + dst->type() + ") takes exactly one source");
  if (!dst->crossLane() && dst->maxInputs() > 1 && widthOf(f) > widthOf(t))
    return fail("stereo node '" + from + "' cannot feed mono node '" + to + "' directly: make '" + to + "' stereo or add a mono gain node between them");
  LEdge e;
  e.from = f;
  e.gain = gain;
  lin_[static_cast<size_t>(t)].push_back(e);
  compiled_ = false;
  return true;
}

bool Graph::compile(const AudioConfig& cfg, std::string* err) {
  const size_t N = nodes_.size();
  for (size_t i = 0; i < N; ++i)
    if (nodes_[i]->crossLane() && !right_[i]) {
      if (err) *err = "node '" + nodes_[i]->id() + "' (" + nodes_[i]->type() + ") works across both channels and must be stereo (\"stereo\": true)";
      return false;
    }
  for (size_t i = 0; i < N; ++i) {
    nodes_[i]->prepare(cfg);
    if (right_[i]) right_[i]->prepare(cfg);
  }

  // Topological order (Kahn) over logical nodes. Anything left over is part of a cycle.
  std::vector<int> indeg(N, 0), order;
  std::vector<std::vector<int>> succ(N);
  for (size_t t = 0; t < N; ++t)
    for (const auto& e : lin_[t]) {
      ++indeg[t];
      succ[static_cast<size_t>(e.from)].push_back(static_cast<int>(t));
    }
  std::deque<int> q;
  for (size_t i = 0; i < N; ++i)
    if (indeg[i] == 0) q.push_back(static_cast<int>(i));
  while (!q.empty()) {
    const int i = q.front();
    q.pop_front();
    order.push_back(i);
    for (int s : succ[static_cast<size_t>(i)])
      if (--indeg[static_cast<size_t>(s)] == 0) q.push_back(s);
  }
  if (order.size() != N) {
    if (err) {
      std::string names;
      for (size_t i = 0; i < N; ++i)
        if (indeg[i] > 0) names += (names.empty() ? "" : ", ") + nodes_[i]->id();
      *err = "graph contains a cycle involving: " + names;
    }
    return false;
  }

  // Expand logical nodes into physical lanes, in execution order.
  phys_.clear();
  lphys_.assign(N, -1);
  rphys_.assign(N, -1);
  for (int li : order) {
    lphys_[static_cast<size_t>(li)] = static_cast<int>(phys_.size());
    phys_.push_back(nodes_[static_cast<size_t>(li)].get());
    if (right_[static_cast<size_t>(li)]) {
      rphys_[static_cast<size_t>(li)] = static_cast<int>(phys_.size());
      phys_.push_back(right_[static_cast<size_t>(li)].get());
    }
  }
  const size_t P = phys_.size();
  in_.assign(P, {});
  for (int li : order) {
    const size_t t = static_cast<size_t>(li);
    const bool tst = right_[t] != nullptr;
    for (const auto& le : lin_[t]) {
      const size_t f = static_cast<size_t>(le.from);
      const bool fst = right_[f] != nullptr;
      for (int lane = 0; lane < (tst ? 2 : 1); ++lane) {
        const int dstPhys = lane == 0 ? lphys_[t] : rphys_[t];
        if (nodes_[t]->crossLane()) {  // both source channels feed both lanes
          for (int sl = 0; sl < 2; ++sl) {
            InEdge e;
            e.from = (fst && sl == 1) ? rphys_[f] : lphys_[f];
            e.gain = le.gain;
            in_[static_cast<size_t>(dstPhys)].push_back(std::move(e));
          }
        } else if (!tst && fst) {  // stereo -> mono: average the two lanes
          for (int sl = 0; sl < 2; ++sl) {
            InEdge e;
            e.from = sl == 0 ? lphys_[f] : rphys_[f];
            e.gain = le.gain * 0.5f;
            in_[static_cast<size_t>(dstPhys)].push_back(std::move(e));
          }
        } else {
          InEdge e;
          e.from = (fst && lane == 1) ? rphys_[f] : lphys_[f];
          e.gain = le.gain;
          in_[static_cast<size_t>(dstPhys)].push_back(std::move(e));
        }
      }
    }
  }

  // Latency alignment: every input to a node is delayed to arrive with the latest one.
  outArrival_.assign(P, 0);
  macs_ = 0.0;
  for (size_t idx = 0; idx < P; ++idx) {
    auto& edges = in_[idx];
    int inArrival = 0;
    for (const auto& e : edges) inArrival = std::max(inArrival, outArrival_[static_cast<size_t>(e.from)]);
    for (auto& e : edges) {
      e.comp = inArrival - outArrival_[static_cast<size_t>(e.from)];
      if (e.comp > 0) e.dl.init(e.comp);
      if (e.comp > 0 || e.gain != 1.0f) e.buf.assign(static_cast<size_t>(kMaxBlock), 0.0f);
    }
    outArrival_[idx] = inArrival + phys_[idx]->latency();
    macs_ += phys_[idx]->macsPerSample() * cfg.sampleRate;
  }

  out_.assign(P, std::vector<float>(static_cast<size_t>(kMaxBlock), 0.0f));
  sum_.assign(P, {});
  for (size_t i = 0; i < P; ++i)
    if (phys_[i]->maxInputs() == 1 && in_[i].size() > 1) sum_[i].assign(static_cast<size_t>(kMaxBlock), 0.0f);
  silence_.assign(static_cast<size_t>(kMaxBlock), 0.0f);

  inputs_.clear();
  outputs_.clear();
  outputIdx_.clear();
  latency_ = 0;
  for (size_t i = 0; i < P; ++i) {
    if (auto* in = dynamic_cast<InputNode*>(phys_[i])) inputs_.push_back(in);
    if (auto* out = dynamic_cast<OutputNode*>(phys_[i])) {
      outputs_.push_back(out);
      outputIdx_.push_back(static_cast<int>(i));
      latency_ = std::max(latency_, outArrival_[i]);
    }
  }
  overhead_ = silence_.size() * sizeof(float);
  for (const auto& o : out_) overhead_ += o.size() * sizeof(float);
  for (const auto& s : sum_) overhead_ += s.size() * sizeof(float);
  for (const auto& edges : in_)
    for (const auto& e : edges) overhead_ += e.buf.size() * sizeof(float) + (e.comp > 0 ? e.dl.bytes() : 0);
  compiled_ = true;
  return true;
}

int Graph::edgeCompensation(const std::string& from, const std::string& to) const {
  const int f = indexOf(from), t = indexOf(to);
  if (f < 0 || t < 0) return -1;
  for (const auto& e : in_[static_cast<size_t>(lphys_[static_cast<size_t>(t)])])
    if (e.from == lphys_[static_cast<size_t>(f)]) return e.comp;
  return -1;
}

const float* Graph::fetch(InEdge& e, int n) {
  const float* src = out_[static_cast<size_t>(e.from)].data();
  if (e.comp == 0 && e.gain == 1.0f) return src;
  float* dst = e.buf.data();
  if (e.comp == 0) {
    for (int i = 0; i < n; ++i) dst[i] = src[i] * e.gain;
  } else {
    for (int i = 0; i < n; ++i) {
      const float y = e.dl.read(e.comp);
      e.dl.write(src[i]);
      dst[i] = y * e.gain;
    }
  }
  return dst;
}

void Graph::process(int n) {
  if (!compiled_) return;
  const float* ptrs[kMaxPtrs];
  for (size_t idx = 0; idx < phys_.size(); ++idx) {
    Node* nd = phys_[idx];
    auto& edges = in_[idx];
    int nIns = 0;
    const int mi = nd->maxInputs();
    if (mi == 1) {
      if (edges.empty()) {
        ptrs[0] = silence_.data();
      } else if (edges.size() == 1) {
        ptrs[0] = fetch(edges[0], n);
      } else {
        float* s = sum_[idx].data();
        std::fill(s, s + n, 0.0f);
        for (auto& e : edges) {
          const float* p = fetch(e, n);
          for (int i = 0; i < n; ++i) s[i] += p[i];
        }
        ptrs[0] = s;
      }
      nIns = 1;
    } else if (mi > 1) {
      for (auto& e : edges) {
        if (nIns >= kMaxPtrs) break;
        ptrs[nIns++] = fetch(e, n);
      }
    }
    nd->run(ptrs, nIns, out_[idx].data(), n);
  }
}

}  // namespace pedal
