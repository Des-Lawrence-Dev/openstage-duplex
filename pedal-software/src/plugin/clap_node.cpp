#include "plugin/clap_node.hpp"

#include <dlfcn.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <mutex>

#include <clap/clap.h>

namespace pedal {
namespace {

// One loaded library per path, entry init'd once, closed when the last user goes away.
struct Lib {
  void* handle = nullptr;
  const clap_plugin_entry_t* entry = nullptr;
  const clap_plugin_factory_t* factory = nullptr;
  int refs = 0;
};
std::mutex gLibMu;
std::map<std::string, Lib> gLibs;

const Lib* acquireLib(const std::string& path, std::string* err) {
  std::lock_guard<std::mutex> lk(gLibMu);
  auto it = gLibs.find(path);
  if (it != gLibs.end()) {
    ++it->second.refs;
    return &it->second;
  }
  std::string file = path;
#ifdef __APPLE__
  {  // a .clap on macOS is a bundle directory: <name>.clap/Contents/MacOS/<name>
    struct stat st;
    if (::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
      std::string stem = path;
      while (!stem.empty() && stem.back() == '/') stem.pop_back();
      const size_t slash = stem.find_last_of('/');
      stem = stem.substr(slash == std::string::npos ? 0 : slash + 1);
      if (stem.size() > 5 && stem.compare(stem.size() - 5, 5, ".clap") == 0) stem.resize(stem.size() - 5);
      file = path + "/Contents/MacOS/" + stem;
    }
  }
#endif
  void* h = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!h) {
    if (err) *err = std::string("cannot load '") + path + "': " + dlerror();
    return nullptr;
  }
  auto* entry = static_cast<const clap_plugin_entry_t*>(dlsym(h, "clap_entry"));
  if (!entry || !entry->init || !entry->get_factory) {
    if (err) *err = "'" + path + "' is not a CLAP plugin (no clap_entry)";
    dlclose(h);
    return nullptr;
  }
  if (!clap_version_is_compatible(entry->clap_version)) {
    if (err) *err = "'" + path + "' uses an incompatible CLAP version";
    dlclose(h);
    return nullptr;
  }
  if (!entry->init(path.c_str())) {
    if (err) *err = "'" + path + "': plugin entry init failed";
    dlclose(h);
    return nullptr;
  }
  const auto* f = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
  if (!f) {
    if (err) *err = "'" + path + "' has no plugin factory";
    entry->deinit();
    dlclose(h);
    return nullptr;
  }
  Lib l;
  l.handle = h;
  l.entry = entry;
  l.factory = f;
  l.refs = 1;
  return &(gLibs[path] = l);
}

void releaseLib(const std::string& path) {
  std::lock_guard<std::mutex> lk(gLibMu);
  auto it = gLibs.find(path);
  if (it == gLibs.end()) return;
  if (--it->second.refs > 0) return;
  it->second.entry->deinit();
  dlclose(it->second.handle);
  gLibs.erase(it);
}

// ---- the (very small) host the plugin talks to
const void* hostGetExtension(const clap_host_t*, const char*) { return nullptr; }
void hostNoop(const clap_host_t*) {}
const clap_host_t* theHost() {
  static const clap_host_t h = {CLAP_VERSION_INIT, nullptr, "Pedal", "open-source", "", "0.1", hostGetExtension, hostNoop, hostNoop, hostNoop};
  return &h;
}

std::string paramKey(const std::string& name) {
  std::string k;
  for (unsigned char ch : name) k += std::isalnum(ch) ? static_cast<char>(std::tolower(ch)) : '_';
  while (!k.empty() && k.back() == '_') k.pop_back();
  while (!k.empty() && k.front() == '_') k.erase(k.begin());
  return k.empty() ? "param" : k;
}

// ---- event lists
struct InEvents {
  std::vector<clap_event_param_value_t> ev;
};
uint32_t inSize(const clap_input_events_t* l) { return static_cast<uint32_t>(static_cast<InEvents*>(l->ctx)->ev.size()); }
const clap_event_header_t* inGet(const clap_input_events_t* l, uint32_t i) {
  auto* e = static_cast<InEvents*>(l->ctx);
  return i < e->ev.size() ? &e->ev[i].header : nullptr;
}
bool outPush(const clap_output_events_t*, const clap_event_header_t*) { return true; }  // outputs (param echoes, notes) ignored

class ClapNode : public Node {
 public:
  ClapNode(const std::string& id) : Node(id, "clap") {}
  ~ClapNode() override {
    if (plugin_) {
      if (processing_) plugin_->stop_processing(plugin_);
      if (active_) plugin_->deactivate(plugin_);
      plugin_->destroy(plugin_);
    }
    if (!path_.empty()) releaseLib(path_);
  }

  bool load(const std::string& path, const std::string& pluginId, const Json& selection, std::string* err) {
    const Lib* lib = acquireLib(path, err);
    if (!lib) return false;
    path_ = path;
    const uint32_t count = lib->factory->get_plugin_count(lib->factory);
    std::string want = pluginId;
    if (want.empty()) {
      if (count == 0) {
        if (err) *err = "'" + path + "' contains no plugins";
        return false;
      }
      want = lib->factory->get_plugin_descriptor(lib->factory, 0)->id;
    }
    plugin_ = lib->factory->create_plugin(lib->factory, theHost(), want.c_str());
    if (!plugin_) {
      if (err) {
        *err = "no plugin '" + want + "' in '" + path + "' (it has:";
        for (uint32_t i = 0; i < count; ++i) *err += std::string(" ") + lib->factory->get_plugin_descriptor(lib->factory, i)->id;
        *err += ")";
      }
      return false;
    }
    if (!plugin_->init(plugin_)) {
      if (err) *err = "plugin '" + want + "' failed to initialise";
      plugin_->destroy(plugin_);
      plugin_ = nullptr;
      return false;
    }
    // audio ports
    const auto* ap = static_cast<const clap_plugin_audio_ports_t*>(plugin_->get_extension(plugin_, CLAP_EXT_AUDIO_PORTS));
    if (!ap || ap->count(plugin_, true) < 1 || ap->count(plugin_, false) < 1) {
      if (err) *err = "plugin '" + want + "' needs an audio input and an audio output port";
      return false;
    }
    clap_audio_port_info_t pi{}, po{};
    ap->get(plugin_, 0, true, &pi);
    ap->get(plugin_, 0, false, &po);
    inCh_ = static_cast<int>(pi.channel_count);
    outCh_ = static_cast<int>(po.channel_count);
    if (inCh_ < 1 || inCh_ > 2 || outCh_ < 1 || outCh_ > 2) {
      if (err) *err = "plugin '" + want + "' main port has " + std::to_string(inCh_) + " in / " + std::to_string(outCh_) + " out channels (mono or stereo supported)";
      return false;
    }
    // parameters
    params_ext_ = static_cast<const clap_plugin_params_t*>(plugin_->get_extension(plugin_, CLAP_EXT_PARAMS));
    if (params_ext_) {
      std::vector<std::string> wanted;
      for (const auto& s : selection.items()) wanted.push_back(s.asString());
      const uint32_t n = params_ext_->count(plugin_);
      for (uint32_t i = 0; i < n; ++i) {
        clap_param_info_t info{};
        if (!params_ext_->get_info(plugin_, i, &info)) continue;
        if (info.flags & (CLAP_PARAM_IS_HIDDEN | CLAP_PARAM_IS_READONLY)) continue;
        std::string key = paramKey(info.name);
        if (!wanted.empty() && std::find(wanted.begin(), wanted.end(), key) == wanted.end() &&
            std::find(wanted.begin(), wanted.end(), std::string(info.name)) == wanted.end())
          continue;
        if (params_.indexOf(key) >= 0) key += "_" + std::to_string(i);
        const int idx = params_.add(key, static_cast<float>(info.min_value), static_cast<float>(info.max_value), static_cast<float>(info.default_value));
        if (idx < 0) break;
        ids_.push_back(info.id);
        cookies_.push_back(info.cookie);
        sent_.push_back(static_cast<float>(info.default_value));
      }
      if (!wanted.empty() && ids_.size() < wanted.size()) {
        if (err) *err = "plugin '" + want + "': some requested params were not found";
        return false;
      }
    }
    latencyExt_ = static_cast<const clap_plugin_latency_t*>(plugin_->get_extension(plugin_, CLAP_EXT_LATENCY));
    info_.in.assign(2, std::vector<float>(kMaxBlock, 0.0f));
    info_.out.assign(2, std::vector<float>(kMaxBlock, 0.0f));
    return true;
  }

  int latency() const override { return latency_; }
  double macsPerSample() const override { return cost_; }
  void setCost(double c) { cost_ = c; }
  bool prepared() const { return active_; }

 protected:
  void onPrepare() override {
    if (active_) {
      if (processing_) plugin_->stop_processing(plugin_);
      processing_ = false;
      plugin_->deactivate(plugin_);
      active_ = false;
    }
    if (plugin_->activate(plugin_, cfg_.sampleRate, 1, static_cast<uint32_t>(kMaxBlock))) active_ = true;
    latency_ = (active_ && latencyExt_) ? static_cast<int>(latencyExt_->get(plugin_)) : 0;
  }

  void process(const float* const* ins, int nIns, float* out, int n) override {
    if (!active_ || nIns < 1 || !ins[0]) {
      std::fill(out, out + n, 0.0f);
      return;
    }
    if (!processing_) processing_ = plugin_->start_processing(plugin_);
    if (!processing_) {
      std::copy(ins[0], ins[0] + n, out);
      return;
    }
    // parameter changes since the last block
    events_.ev.clear();
    for (size_t i = 0; i < ids_.size(); ++i) {
      const float v = params_.value(static_cast<int>(i));
      if (v != sent_[i]) {
        clap_event_param_value_t e{};
        e.header.size = sizeof(e);
        e.header.time = 0;
        e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        e.header.type = CLAP_EVENT_PARAM_VALUE;
        e.header.flags = 0;
        e.param_id = ids_[i];
        e.cookie = cookies_[i];
        e.note_id = -1;
        e.port_index = -1;
        e.channel = -1;
        e.key = -1;
        e.value = v;
        events_.ev.push_back(e);
        sent_[i] = v;
      }
    }
    for (int c = 0; c < inCh_; ++c) std::copy(ins[0], ins[0] + n, info_.in[static_cast<size_t>(c)].begin());
    float* inPtr[2] = {info_.in[0].data(), info_.in[1].data()};
    float* outPtr[2] = {info_.out[0].data(), info_.out[1].data()};
    clap_audio_buffer_t ib{}, ob{};
    ib.data32 = inPtr;
    ib.channel_count = static_cast<uint32_t>(inCh_);
    ob.data32 = outPtr;
    ob.channel_count = static_cast<uint32_t>(outCh_);
    clap_input_events_t inEv{&events_, inSize, inGet};
    clap_output_events_t outEv{nullptr, outPush};
    clap_process_t p{};
    p.steady_time = steady_;
    p.frames_count = static_cast<uint32_t>(n);
    p.transport = nullptr;
    p.audio_inputs = &ib;
    p.audio_outputs = &ob;
    p.audio_inputs_count = 1;
    p.audio_outputs_count = 1;
    p.in_events = &inEv;
    p.out_events = &outEv;
    const clap_process_status st = plugin_->process(plugin_, &p);
    steady_ += n;
    if (st == CLAP_PROCESS_ERROR) {
      std::fill(out, out + n, 0.0f);
      return;
    }
    if (outCh_ == 1) {
      std::copy(info_.out[0].begin(), info_.out[0].begin() + n, out);
    } else {
      for (int i = 0; i < n; ++i) out[i] = 0.5f * (info_.out[0][static_cast<size_t>(i)] + info_.out[1][static_cast<size_t>(i)]);
    }
  }

 private:
  struct Bufs {
    std::vector<std::vector<float>> in, out;
  } info_;
  InEvents events_;
  std::string path_;
  const clap_plugin_t* plugin_ = nullptr;
  const clap_plugin_params_t* params_ext_ = nullptr;
  const clap_plugin_latency_t* latencyExt_ = nullptr;
  std::vector<clap_id> ids_;
  std::vector<void*> cookies_;
  std::vector<float> sent_;
  int inCh_ = 1, outCh_ = 1, latency_ = 0;
  bool active_ = false, processing_ = false;
  int64_t steady_ = 0;
  double cost_ = 500.0;
};

std::string resolvePath(const std::string& p, const std::string& baseDir) {
  if (!p.empty() && p[0] == '/') return p;
  return baseDir.empty() ? p : baseDir + "/" + p;
}

}  // namespace

bool listClapPlugins(const std::string& path, std::vector<ClapPluginInfo>& out, std::string* err) {
  const Lib* lib = acquireLib(path, err);
  if (!lib) return false;
  const uint32_t n = lib->factory->get_plugin_count(lib->factory);
  for (uint32_t i = 0; i < n; ++i) {
    const clap_plugin_descriptor_t* d = lib->factory->get_plugin_descriptor(lib->factory, i);
    if (!d) continue;
    out.push_back({d->id ? d->id : "", d->name ? d->name : "", d->vendor ? d->vendor : "", d->version ? d->version : ""});
  }
  releaseLib(path);
  return true;
}

std::unique_ptr<Node> createClapNode(const std::string& id, const Json& config, const std::string& baseDir, std::string* err) {
  const std::string path = config["path"].asString();
  if (path.empty()) {
    if (err) *err = "clap node '" + id + "': config.path is required";
    return nullptr;
  }
  auto n = std::make_unique<ClapNode>(id);
  std::string e;
  if (!n->load(resolvePath(path, baseDir), config["plugin_id"].asString(), config["params"], &e)) {
    if (err) *err = "clap node '" + id + "': " + e;
    return nullptr;
  }
  if (config["cost_macs"].isNumber()) n->setCost(config["cost_macs"].asNumber());
  return n;
}

}  // namespace pedal
