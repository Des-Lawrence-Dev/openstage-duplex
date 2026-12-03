// ALSA duplex backend for the ARM Linux cartridge (and any Linux box).
// Built only when libasound is available (PEDAL_HAVE_ALSA, set by build.sh / CMake). NOT yet run against a
// real sound card: it is type-checked against a mock header (tests/mock/alsa) only.
#if defined(__linux__) && defined(PEDAL_HAVE_ALSA)
#include <alsa/asoundlib.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <thread>

#include "audio/device.hpp"

namespace pedal {
namespace {

std::string lower(std::string s) {
  for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// `match` is either an ALSA PCM name ("hw:1,0", "plughw:USB", "default") or a substring of a card name.
std::string resolvePcm(const std::string& match, std::string* cardName) {
  if (match.empty()) {
    if (cardName) *cardName = "default";
    return "default";
  }
  if (match.find(':') != std::string::npos || match == "default") {
    if (cardName) *cardName = match;
    return match;
  }
  const std::string want = lower(match);
  int card = -1;
  while (snd_card_next(&card) == 0 && card >= 0) {
    char* name = nullptr;
    if (snd_card_get_name(card, &name) == 0 && name) {
      const std::string n = name;
      std::free(name);
      if (lower(n).find(want) != std::string::npos) {
        if (cardName) *cardName = n;
        return "hw:" + std::to_string(card);
      }
    }
  }
  return std::string();
}

class AlsaDevice : public AudioDevice {
 public:
  ~AlsaDevice() override {
    stop();
    closePcm();
  }

  bool open(const DeviceOpen& o, std::string* err) override {
    auto fail = [&](const std::string& m) {
      if (err) *err = m;
      closePcm();
      return false;
    };
    std::string card;
    const std::string pcm = resolvePcm(o.match, &card);
    if (pcm.empty()) return fail("no ALSA card matching '" + o.match + "'");
    int rc = snd_pcm_open(&cap_, pcm.c_str(), SND_PCM_STREAM_CAPTURE, 0);
    if (rc < 0) return fail("cannot open capture '" + pcm + "': " + snd_strerror(rc));
    rc = snd_pcm_open(&play_, pcm.c_str(), SND_PCM_STREAM_PLAYBACK, 0);
    if (rc < 0) return fail("cannot open playback '" + pcm + "': " + snd_strerror(rc));
    unsigned rate = static_cast<unsigned>(o.sampleRate);
    snd_pcm_uframes_t period = static_cast<snd_pcm_uframes_t>(std::max(16, o.bufferFrames));
    if (!configure(cap_, rate, period, nIn_, fmtIn_, err)) return fail(err && !err->empty() ? *err : "capture setup failed");
    snd_pcm_uframes_t periodOut = period;
    unsigned rateOut = rate;
    if (!configure(play_, rateOut, periodOut, nOut_, fmtOut_, err)) return fail(err && !err->empty() ? *err : "playback setup failed");
    if (rateOut != rate) return fail("capture and playback disagree on the sample rate");
    frames_ = static_cast<int>(std::min(period, periodOut));
    snd_pcm_link(cap_, play_);  // start/stop together; failure is not fatal
    st_.name = card;
    st_.inChannels = static_cast<int>(nIn_);
    st_.outChannels = static_cast<int>(nOut_);
    st_.sampleRate = static_cast<double>(rate);
    st_.bufferFrames = frames_;
    st_.inLatencyFrames = frames_ * 2;   // estimate: one period captured + one queued
    st_.outLatencyFrames = frames_ * 2;
    return true;
  }

  bool start(AudioCallback cb, std::string* err) override {
    if (!cap_ || !play_) {
      if (err) *err = "device not open";
      return false;
    }
    if (running_) return true;
    cb_ = std::move(cb);
    running_ = true;
    thread_ = std::thread([this] { loop(); });
    return true;
  }

  void stop() override {
    if (!running_.exchange(false)) {
      if (thread_.joinable()) thread_.join();
      return;
    }
    if (thread_.joinable()) thread_.join();
  }

  const DeviceStatus& status() const override { return st_; }
  uint64_t xruns() const override { return xruns_.load(); }

 private:
  static int formatBytes(snd_pcm_format_t f) { return f == SND_PCM_FORMAT_S16_LE ? 2 : 4; }

  bool configure(snd_pcm_t* h, unsigned& rate, snd_pcm_uframes_t& period, unsigned& channels, snd_pcm_format_t& fmt, std::string* err) {
    snd_pcm_hw_params_t* hw = nullptr;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_hw_params_any(h, hw);
    int rc = snd_pcm_hw_params_set_access(h, hw, SND_PCM_ACCESS_RW_INTERLEAVED);
    if (rc < 0) {
      if (err) *err = std::string("interleaved access: ") + snd_strerror(rc);
      return false;
    }
    fmt = SND_PCM_FORMAT_S32_LE;
    if (snd_pcm_hw_params_set_format(h, hw, fmt) < 0) {
      fmt = SND_PCM_FORMAT_S16_LE;
      rc = snd_pcm_hw_params_set_format(h, hw, fmt);
      if (rc < 0) {
        if (err) *err = std::string("no S32/S16 format: ") + snd_strerror(rc);
        return false;
      }
    }
    unsigned maxCh = 0;
    snd_pcm_hw_params_get_channels_max(hw, &maxCh);
    channels = std::max(1u, std::min(maxCh, 8u));
    rc = snd_pcm_hw_params_set_channels(h, hw, channels);
    if (rc < 0) {
      if (err) *err = std::string("channels: ") + snd_strerror(rc);
      return false;
    }
    int dir = 0;
    rc = snd_pcm_hw_params_set_rate_near(h, hw, &rate, &dir);
    if (rc < 0) {
      if (err) *err = std::string("rate: ") + snd_strerror(rc);
      return false;
    }
    dir = 0;
    snd_pcm_hw_params_set_period_size_near(h, hw, &period, &dir);
    snd_pcm_uframes_t buf = period * 3;  // three periods: low latency, some headroom
    snd_pcm_hw_params_set_buffer_size_near(h, hw, &buf);
    rc = snd_pcm_hw_params(h, hw);
    if (rc < 0) {
      if (err) *err = std::string("hw params: ") + snd_strerror(rc);
      return false;
    }
    snd_pcm_hw_params_get_period_size(hw, &period, &dir);
    return true;
  }

  void closePcm() {
    if (cap_) snd_pcm_close(cap_);
    if (play_) snd_pcm_close(play_);
    cap_ = play_ = nullptr;
  }

  void loop() {
    const int n = frames_;
    std::vector<float> inPlanar(static_cast<size_t>(nIn_) * n), outPlanar(static_cast<size_t>(nOut_) * n);
    std::vector<const float*> inPtr(nIn_);
    std::vector<float*> outPtr(nOut_);
    for (unsigned c = 0; c < nIn_; ++c) inPtr[c] = inPlanar.data() + static_cast<size_t>(c) * n;
    for (unsigned c = 0; c < nOut_; ++c) outPtr[c] = outPlanar.data() + static_cast<size_t>(c) * n;
    std::vector<unsigned char> inRaw(static_cast<size_t>(nIn_) * n * formatBytes(fmtIn_));
    std::vector<unsigned char> outRaw(static_cast<size_t>(nOut_) * n * formatBytes(fmtOut_));
    // Pre-fill one period of silence so playback does not start in underrun.
    std::fill(outRaw.begin(), outRaw.end(), 0);
    snd_pcm_writei(play_, outRaw.data(), static_cast<snd_pcm_uframes_t>(n));
    snd_pcm_start(cap_);
    while (running_) {
      snd_pcm_sframes_t got = snd_pcm_readi(cap_, inRaw.data(), static_cast<snd_pcm_uframes_t>(n));
      if (got < 0) {
        ++xruns_;
        if (snd_pcm_recover(cap_, static_cast<int>(got), 1) < 0) break;
        continue;
      }
      if (got != n) continue;  // short read: skip this block rather than process garbage
      deinterleave(inRaw.data(), inPlanar.data(), nIn_, n, fmtIn_);
      std::fill(outPlanar.begin(), outPlanar.end(), 0.0f);
      cb_(inPtr.data(), static_cast<int>(nIn_), outPtr.data(), static_cast<int>(nOut_), n);
      interleave(outPlanar.data(), outRaw.data(), nOut_, n, fmtOut_);
      snd_pcm_sframes_t put = snd_pcm_writei(play_, outRaw.data(), static_cast<snd_pcm_uframes_t>(n));
      if (put < 0) {
        ++xruns_;
        if (snd_pcm_recover(play_, static_cast<int>(put), 1) < 0) break;
      }
    }
    snd_pcm_drop(play_);
    snd_pcm_drop(cap_);
  }

  static void deinterleave(const unsigned char* raw, float* planar, unsigned ch, int n, snd_pcm_format_t f) {
    for (int i = 0; i < n; ++i)
      for (unsigned c = 0; c < ch; ++c) {
        const size_t k = static_cast<size_t>(i) * ch + c;
        float v;
        if (f == SND_PCM_FORMAT_S16_LE) {
          int16_t s;
          std::memcpy(&s, raw + k * 2, 2);
          v = static_cast<float>(s) / 32768.0f;
        } else {
          int32_t s;
          std::memcpy(&s, raw + k * 4, 4);
          v = static_cast<float>(static_cast<double>(s) / 2147483648.0);
        }
        planar[static_cast<size_t>(c) * n + i] = v;
      }
  }
  static void interleave(const float* planar, unsigned char* raw, unsigned ch, int n, snd_pcm_format_t f) {
    for (int i = 0; i < n; ++i)
      for (unsigned c = 0; c < ch; ++c) {
        const size_t k = static_cast<size_t>(i) * ch + c;
        const float v = std::max(-1.0f, std::min(1.0f, planar[static_cast<size_t>(c) * n + i]));
        if (f == SND_PCM_FORMAT_S16_LE) {
          const int16_t s = static_cast<int16_t>(std::lrintf(v * 32767.0f));
          std::memcpy(raw + k * 2, &s, 2);
        } else {
          const int32_t s = static_cast<int32_t>(std::llrint(static_cast<double>(v) * 2147483647.0));
          std::memcpy(raw + k * 4, &s, 4);
        }
      }
  }

  snd_pcm_t* cap_ = nullptr;
  snd_pcm_t* play_ = nullptr;
  unsigned nIn_ = 0, nOut_ = 0;
  snd_pcm_format_t fmtIn_ = SND_PCM_FORMAT_S32_LE, fmtOut_ = SND_PCM_FORMAT_S32_LE;
  int frames_ = 0;
  DeviceStatus st_;
  AudioCallback cb_;
  std::thread thread_;
  std::atomic<bool> running_{false};
  std::atomic<uint64_t> xruns_{0};
};

}  // namespace

std::unique_ptr<AudioDevice> createPlatformDevice() { return std::unique_ptr<AudioDevice>(new AlsaDevice()); }

std::vector<DeviceInfo> listPlatformDevices() {
  std::vector<DeviceInfo> out;
  int card = -1;
  while (snd_card_next(&card) == 0 && card >= 0) {
    char* name = nullptr;
    if (snd_card_get_name(card, &name) != 0 || !name) continue;
    DeviceInfo d;
    d.id = "hw:" + std::to_string(card);
    d.name = name;
    std::free(name);
    out.push_back(d);  // channel counts are only known after open()
  }
  return out;
}

const char* platformBackendName() { return "ALSA"; }

}  // namespace pedal
#endif
