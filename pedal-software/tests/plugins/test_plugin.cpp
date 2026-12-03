// A tiny CLAP plugin used only by the test suite: proves the host's loading, ports, parameters, latency and
// stereo handling without needing anyone else's plugin.
//   pedal.test.gain    mono: "Gain" 0..2 (default 1), "Tone" 0..1 (one-pole low-pass, default 0), 16 samples of latency
//   pedal.test.stereo  stereo: left = input, right = input x 3
//   pedal.test.noaudio no audio ports (must be rejected by the host)
#include <clap/clap.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

enum Kind { Gain, Stereo, NoAudio };

struct P {
  clap_plugin_t plugin;
  Kind kind;
  float gain = 1.0f, tone = 0.0f, lp = 0.0f;
  std::vector<float> dl = std::vector<float>(16, 0.0f);
  size_t pos = 0;
};

const char* kFeatures[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, nullptr};
clap_plugin_descriptor_t desc(const char* id, const char* name) {
  clap_plugin_descriptor_t d{};
  d.clap_version = CLAP_VERSION_INIT;
  d.id = id;
  d.name = name;
  d.vendor = "pedal tests";
  d.version = "1.0";
  d.features = kFeatures;
  return d;
}
clap_plugin_descriptor_t gDesc[3] = {desc("pedal.test.gain", "Test Gain"), desc("pedal.test.stereo", "Test Stereo"), desc("pedal.test.noaudio", "Test No Audio")};

uint32_t apCount(const clap_plugin_t* p, bool) { return reinterpret_cast<P*>(p->plugin_data)->kind == NoAudio ? 0 : 1; }
bool apGet(const clap_plugin_t* p, uint32_t i, bool, clap_audio_port_info_t* info) {
  if (i != 0) return false;
  std::memset(info, 0, sizeof(*info));
  info->id = 0;
  std::strcpy(info->name, "main");
  info->flags = CLAP_AUDIO_PORT_IS_MAIN;
  const bool st = reinterpret_cast<P*>(p->plugin_data)->kind == Stereo;
  info->channel_count = st ? 2 : 1;
  info->port_type = st ? CLAP_PORT_STEREO : CLAP_PORT_MONO;
  info->in_place_pair = CLAP_INVALID_ID;
  return true;
}
const clap_plugin_audio_ports_t kAudioPorts = {apCount, apGet};

uint32_t pCount(const clap_plugin_t* p) { return reinterpret_cast<P*>(p->plugin_data)->kind == Gain ? 2 : 0; }
bool pInfo(const clap_plugin_t*, uint32_t i, clap_param_info_t* info) {
  std::memset(info, 0, sizeof(*info));
  info->id = 100 + i;
  info->flags = CLAP_PARAM_IS_AUTOMATABLE;
  if (i == 0) {
    std::strcpy(info->name, "Gain");
    info->min_value = 0;
    info->max_value = 2;
    info->default_value = 1;
  } else if (i == 1) {
    std::strcpy(info->name, "Tone Amount");
    info->min_value = 0;
    info->max_value = 1;
    info->default_value = 0;
  } else {
    return false;
  }
  return true;
}
bool pValue(const clap_plugin_t* p, clap_id id, double* v) {
  auto* d = reinterpret_cast<P*>(p->plugin_data);
  *v = id == 100 ? d->gain : d->tone;
  return true;
}
bool pText(const clap_plugin_t*, clap_id, double v, char* out, uint32_t n) {
  std::snprintf(out, n, "%.2f", v);
  return true;
}
bool pFromText(const clap_plugin_t*, clap_id, const char* t, double* v) {
  *v = std::atof(t);
  return true;
}
void applyEvents(P* d, const clap_input_events_t* ev) {
  for (uint32_t i = 0; i < ev->size(ev); ++i) {
    const clap_event_header_t* h = ev->get(ev, i);
    if (h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE) {
      const auto* e = reinterpret_cast<const clap_event_param_value_t*>(h);
      if (e->param_id == 100) d->gain = static_cast<float>(e->value);
      if (e->param_id == 101) d->tone = static_cast<float>(e->value);
    }
  }
}
void pFlush(const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t*) { applyEvents(reinterpret_cast<P*>(p->plugin_data), in); }
const clap_plugin_params_t kParams = {pCount, pInfo, pValue, pText, pFromText, pFlush};

uint32_t latGet(const clap_plugin_t* p) { return reinterpret_cast<P*>(p->plugin_data)->kind == Gain ? 16 : 0; }
const clap_plugin_latency_t kLatency = {latGet};

bool plInit(const clap_plugin_t*) { return true; }
void plDestroy(const clap_plugin_t* p) { delete reinterpret_cast<P*>(p->plugin_data); }
bool plActivate(const clap_plugin_t*, double, uint32_t, uint32_t) { return true; }
void plDeactivate(const clap_plugin_t*) {}
bool plStart(const clap_plugin_t*) { return true; }
void plStop(const clap_plugin_t*) {}
void plReset(const clap_plugin_t*) {}
clap_process_status plProcess(const clap_plugin_t* p, const clap_process_t* pr) {
  auto* d = reinterpret_cast<P*>(p->plugin_data);
  applyEvents(d, pr->in_events);
  const uint32_t n = pr->frames_count;
  const clap_audio_buffer_t& in = pr->audio_inputs[0];
  clap_audio_buffer_t& out = pr->audio_outputs[0];
  if (d->kind == Stereo) {
    for (uint32_t i = 0; i < n; ++i) {
      out.data32[0][i] = in.data32[0][i];
      out.data32[1][i] = in.data32[0][i] * 3.0f;
    }
    return CLAP_PROCESS_CONTINUE;
  }
  const float a = 1.0f - 0.95f * d->tone;  // tone 0 = bypass-ish, 1 = heavy low-pass
  for (uint32_t i = 0; i < n; ++i) {
    d->lp += a * (in.data32[0][i] * d->gain - d->lp);
    const float x = d->tone > 0.0f ? d->lp : in.data32[0][i] * d->gain;
    const float y = d->dl[d->pos];
    d->dl[d->pos] = x;
    d->pos = (d->pos + 1) % d->dl.size();
    out.data32[0][i] = y;
  }
  return CLAP_PROCESS_CONTINUE;
}
const void* plExt(const clap_plugin_t*, const char* id) {
  if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kAudioPorts;
  if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kParams;
  if (!std::strcmp(id, CLAP_EXT_LATENCY)) return &kLatency;
  return nullptr;
}
void plMain(const clap_plugin_t*) {}

uint32_t fCount(const clap_plugin_factory_t*) { return 3; }
const clap_plugin_descriptor_t* fDesc(const clap_plugin_factory_t*, uint32_t i) { return i < 3 ? &gDesc[i] : nullptr; }
const clap_plugin_t* fCreate(const clap_plugin_factory_t*, const clap_host_t*, const char* id) {
  for (int i = 0; i < 3; ++i)
    if (!std::strcmp(id, gDesc[i].id)) {
      auto* p = new P();
      p->kind = static_cast<Kind>(i);
      p->plugin = {&gDesc[i], p, plInit, plDestroy, plActivate, plDeactivate, plStart, plStop, plReset, plProcess, plExt, plMain};
      return &p->plugin;
    }
  return nullptr;
}
const clap_plugin_factory_t kFactory = {fCount, fDesc, fCreate};

bool eInit(const char*) { return true; }
void eDeinit() {}
const void* eFactory(const char* id) { return !std::strcmp(id, CLAP_PLUGIN_FACTORY_ID) ? &kFactory : nullptr; }

}  // namespace

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {CLAP_VERSION_INIT, eInit, eDeinit, eFactory};
