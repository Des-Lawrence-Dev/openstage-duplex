#include "engine/engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "dsp/nodes.hpp"

#if defined(__SSE__)
#include <xmmintrin.h>
#endif

namespace pedal {

const char* modeName(Mode m) {
  switch (m) {
    case Mode::Standalone: return "standalone";
    case Mode::Interface: return "interface";
    case Mode::Hybrid: return "hybrid";
  }
  return "?";
}

bool parseMode(const std::string& s, Mode& out) {
  if (s == "standalone") out = Mode::Standalone;
  else if (s == "interface") out = Mode::Interface;
  else if (s == "hybrid") out = Mode::Hybrid;
  else return false;
  return true;
}

namespace {

// Keeps denormals from wrecking CPU time in feedback paths (reverb/delay tails, filters).
struct ScopedFlushDenormals {
#if defined(__SSE__)
  unsigned saved;
  ScopedFlushDenormals() : saved(_mm_getcsr()) { _mm_setcsr(saved | 0x8040u); }
  ~ScopedFlushDenormals() { _mm_setcsr(saved); }
#elif defined(__aarch64__)
  // FPCR.FZ (bit 24) flushes denormals to zero. Written for the ARM cartridge; not yet run on real ARM hardware.
  unsigned long long saved = 0;
  ScopedFlushDenormals() {
    __asm__ volatile("mrs %0, fpcr" : "=r"(saved));
    const unsigned long long v = saved | (1ull << 24);
    __asm__ volatile("msr fpcr, %0" : : "r"(v));
  }
  ~ScopedFlushDenormals() { __asm__ volatile("msr fpcr, %0" : : "r"(saved)); }
#endif
};

// Output safety limiter: transparent below 0.95, smooth knee above, hard ceiling at 1.0.
inline float safetyLimit(float x) {
  const float a = std::fabs(x);
  if (a <= 0.95f) return x;
  const float y = 0.95f + 0.05f * std::tanh((a - 0.95f) / 0.05f);
  return x < 0 ? -y : y;
}

}  // namespace

Engine::Engine(const AudioConfig& cfg, double overloadThreshold) : cfg_(cfg), overloadThreshold_(overloadThreshold) {
  silence_.assign(static_cast<size_t>(kMaxBlock), 0.0f);
  tapBuf_ = std::vector<std::atomic<float>>(kTapSize);
  for (auto& v : tapBuf_) v.store(0.0f, std::memory_order_relaxed);
  busA_.assign(kNumOutputBuses, std::vector<float>(static_cast<size_t>(kMaxBlock), 0.0f));
  busB_.assign(kNumOutputBuses, std::vector<float>(static_cast<size_t>(kMaxBlock), 0.0f));
  fadeTotal_ = std::max(1, static_cast<int>(cfg.sampleRate * 0.010));  // 10 ms preset crossfade
  meterInterval_ = std::max(1, static_cast<int>(cfg.sampleRate / 30.0));
}

Engine::~Engine() {
  Command c;
  while (cmds_.pop(c))
    if (c.type == Command::SwapGraph) delete static_cast<Graph*>(c.p);
  for (int i = 0; i < npending_; ++i)
    if (pending_[i].type == Command::SwapGraph) delete static_cast<Graph*>(pending_[i].p);
  Event e;
  while (events_.pop(e))
    if (e.type == Event::GraphRetired) delete static_cast<Graph*>(e.p);
  delete active_;
  delete fading_;
  for (Graph* g : stuck_) delete g;
}

void Engine::retire(Graph* g) {
  if (!g) return;
  Event e;
  e.type = Event::GraphRetired;
  e.p = g;
  if (events_.push(e)) return;
  for (Graph*& s : stuck_)
    if (!s) {
      s = g;  // event queue full: park it and retry next block
      return;
    }
  // Eight parked graphs means the control thread has stopped draining events; free as a last resort.
  delete g;
}

void Engine::apply(const Command& c) {
  switch (c.type) {
    case Command::SetParam:
      if (active_ && c.a >= 0 && c.a < active_->size()) active_->setParam(c.a, c.b, c.f);
      break;
    case Command::SetBypass:
      if (active_ && c.a >= 0 && c.a < active_->size()) active_->setBypass(c.a, c.b != 0);
      break;
    case Command::SwapGraph: {
      Graph* g = static_cast<Graph*>(c.p);
      if (fading_) retire(fading_);  // a swap during a swap: drop the older outgoing graph
      fading_ = active_;
      fadeLeft_ = fading_ ? fadeTotal_ : 0;
      active_ = g;
      break;
    }
    case Command::SetMode:
      if (c.a != static_cast<int>(mode_)) {
        mode_ = static_cast<Mode>(c.a);
        modeFade_ = 0.0f;
      }
      break;
    case Command::SetMonitor: monitor_ = c.b != 0; break;
    case Command::SetSafeMode: safe_ = c.b != 0; overloadCount_ = 0; break;
    case Command::SetMasterDb: masterLin_ = dbToLin(c.f); break;
    case Command::SetTuner:
      tapBus_ = std::clamp(c.a, 0, kNumInputBuses - 1);
      tapOn_ = (c.b & 1) != 0;
      tunerMute_ = (c.b & 2) != 0;
      break;
    default: break;
  }
}

void Engine::drain() {
  Command c;
  while (cmds_.pop(c)) {
    if (c.type == Command::BeginBatch) {
      batching_ = true;
      npending_ = 0;
    } else if (c.type == Command::EndBatch) {
      for (int i = 0; i < npending_; ++i) apply(pending_[i]);  // the whole batch lands in one block
      npending_ = 0;
      batching_ = false;
    } else if (batching_) {
      if (npending_ < 512) pending_[npending_++] = c;
    } else {
      apply(c);
    }
  }
}

void Engine::runGraph(Graph* g, const float* const* ins, float* const* outs, int n) {
  for (InputNode* in : g->inputs()) in->setSource(ins[in->bus()]);
  g->process(n);
  const auto& outputs = g->outputs();
  for (size_t k = 0; k < outputs.size(); ++k) {
    const float* src = g->outputSignal(k);
    float* dst = outs[outputs[k]->bus()];
    for (int i = 0; i < n; ++i) dst[i] += src[i];
  }
}

void Engine::process(const float* const* in, int nIn, float* const* out, int nOut, int n) {
  ScopedFlushDenormals guard;
  const float* inOff[kNumInputBuses];
  float* outOff[kNumOutputBuses];
  int done = 0;
  while (done < n) {
    const int chunk = std::min(kMaxBlock, n - done);
    for (int b = 0; b < kNumInputBuses; ++b) inOff[b] = (b < nIn && in && in[b]) ? in[b] + done : nullptr;
    for (int b = 0; b < kNumOutputBuses; ++b) outOff[b] = (b < nOut && out && out[b]) ? out[b] + done : nullptr;
    processChunk(inOff, kNumInputBuses, outOff, kNumOutputBuses, chunk);
    done += chunk;
  }
}

void Engine::processChunk(const float* const* in, int nIn, float* const* out, int nOut, int n) {
  const auto t0 = std::chrono::steady_clock::now();
  drain();
  for (Graph*& s : stuck_)
    if (s) {
      Event e;
      e.type = Event::GraphRetired;
      e.p = s;
      if (events_.push(e)) s = nullptr;
    }

  const float* ins[kNumInputBuses];
  for (int b = 0; b < kNumInputBuses; ++b) ins[b] = (b < nIn && in[b]) ? in[b] : silence_.data();
  float* A[kNumOutputBuses];
  float* B[kNumOutputBuses];
  for (int b = 0; b < kNumOutputBuses; ++b) {
    A[b] = busA_[static_cast<size_t>(b)].data();
    B[b] = busB_[static_cast<size_t>(b)].data();
    std::fill(A[b], A[b] + n, 0.0f);
  }

  // Bus indices: see types.hpp (inputs: in1 in2 usb_in_1..4; outputs: main_l main_r usb_out_1..4 phones_l phones_r).
  if (safe_) {
    for (int b : {0, 1, 2, 6, 7}) std::copy(ins[0], ins[0] + n, A[b]);
  } else if (mode_ == Mode::Interface) {
    std::copy(ins[0], ins[0] + n, A[2]);  // in1 -> usb_out_1
    std::copy(ins[1], ins[1] + n, A[3]);  // in2 -> usb_out_2
    for (int i = 0; i < n; ++i) {
      const float mon = monitor_ ? ins[0][i] : 0.0f;
      A[0][i] = ins[2][i] + mon;  // usb_in_1 (+ direct monitor) -> main_l
      A[1][i] = ins[3][i] + mon;  // usb_in_2 (+ direct monitor) -> main_r
      A[6][i] = A[0][i];
      A[7][i] = A[1][i];
    }
  } else if (active_) {
    runGraph(active_, ins, A, n);
    if (fading_) {
      for (int b = 0; b < kNumOutputBuses; ++b) std::fill(B[b], B[b] + n, 0.0f);
      runGraph(fading_, ins, B, n);
      for (int i = 0; i < n; ++i) {
        const float g = 1.0f - static_cast<float>(std::max(fadeLeft_, 0)) / static_cast<float>(fadeTotal_);
        for (int b = 0; b < kNumOutputBuses; ++b) A[b][i] = A[b][i] * g + B[b][i] * (1.0f - g);
        if (fadeLeft_ > 0) --fadeLeft_;
      }
      if (fadeLeft_ == 0) {
        retire(fading_);
        fading_ = nullptr;
      }
    }
  }

  // Master stage: gain, mode-change fade-in, safety limiter. Also meters.
  const float fadeStep = 1.0f / static_cast<float>(std::max(1, fadeTotal_));
  for (int i = 0; i < n; ++i) {
    if (modeFade_ < 1.0f) modeFade_ = std::min(1.0f, modeFade_ + fadeStep);
    const float tgt = tunerMute_ ? 0.0f : 1.0f;
    if (tunerGain_ < tgt) tunerGain_ = std::min(tgt, tunerGain_ + fadeStep);
    else if (tunerGain_ > tgt) tunerGain_ = std::max(tgt, tunerGain_ - fadeStep);
    for (int b = 0; b < kNumOutputBuses; ++b) A[b][i] = safetyLimit(A[b][i] * masterLin_ * modeFade_ * tunerGain_);
  }
  if (tapOn_) {
    unsigned long long w = tapWritten_.load(std::memory_order_relaxed);
    for (int i = 0; i < n; ++i) tapBuf_[static_cast<size_t>((w + static_cast<unsigned long long>(i)) % kTapSize)].store(ins[tapBus_][i], std::memory_order_relaxed);
    tapWritten_.store(w + static_cast<unsigned long long>(n), std::memory_order_release);
  }
  for (int b = 0; b < kNumInputBuses; ++b)
    for (int i = 0; i < n; ++i) inPeak_[b] = std::max(inPeak_[b], std::fabs(ins[b][i]));
  for (int b = 0; b < kNumOutputBuses; ++b) {
    for (int i = 0; i < n; ++i) outPeak_[b] = std::max(outPeak_[b], std::fabs(A[b][i]));
    if (b < nOut && out[b]) std::copy(A[b], A[b] + n, out[b]);
  }

  // Load measurement, watchdog and meter events.
  const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  const double ratio = elapsed / (static_cast<double>(n) / cfg_.sampleRate);
  load_ = load_ * 0.95 + ratio * 0.05;
  if (overloadThreshold_ > 0.0 && !safe_) {
    overloadCount_ = ratio > overloadThreshold_ ? overloadCount_ + 1 : std::max(0, overloadCount_ - 1);
    if (overloadCount_ >= 8) {
      safe_ = true;
      Event e;
      e.type = Event::SafeMode;
      e.a = 1;
      emit(e);
    }
  }
  meterSamples_ += n;
  if (meterSamples_ >= meterInterval_) {
    meterSamples_ = 0;
    for (int b = 0; b < kNumInputBuses; ++b) {
      Event e;
      e.type = Event::MeterIn;
      e.a = b;
      e.f = inPeak_[b];
      emit(e);
      inPeak_[b] = 0.0f;
    }
    for (int b = 0; b < kNumOutputBuses; ++b) {
      Event e;
      e.type = Event::MeterOut;
      e.a = b;
      e.f = outPeak_[b];
      emit(e);
      outPeak_[b] = 0.0f;
    }
    Event e;
    e.type = Event::CpuLoad;
    e.f = static_cast<float>(load_);
    emit(e);
  }
}

}  // namespace pedal

namespace pedal {
size_t Engine::tapRead(float* dst, size_t n, unsigned long long* total) const {
  const unsigned long long w = tapWritten_.load(std::memory_order_acquire);
  if (total) *total = w;
  n = std::min<unsigned long long>(n, std::min<unsigned long long>(w, kTapSize - 4096));
  const unsigned long long start = w - n;
  for (size_t i = 0; i < n; ++i) dst[i] = tapBuf_[static_cast<size_t>((start + i) % kTapSize)].load(std::memory_order_relaxed);
  return n;
}
}  // namespace pedal
