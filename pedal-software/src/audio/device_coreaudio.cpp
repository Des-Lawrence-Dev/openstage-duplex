// CoreAudio backend (macOS). One AUHAL unit drives a single duplex device: input arrives through
// AudioUnitRender on bus 1, output is written in the render callback on bus 0. Both are
// non-interleaved float32, so they map straight onto the pedal's buses.
//
// STATUS: written against the CoreAudio headers but NOT yet run on a Mac with the UMC404HD attached.
// Treat the first run as a bring-up (see docs/live-audio.md).
#if defined(__APPLE__)

#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <cstring>

#include "audio/device.hpp"

namespace pedal {
namespace {

#if defined(MAC_OS_VERSION_12_0) && MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_VERSION_12_0
constexpr AudioObjectPropertyElement kElem = kAudioObjectPropertyElementMain;
#else
constexpr AudioObjectPropertyElement kElem = kAudioObjectPropertyElementMaster;
#endif

AudioObjectPropertyAddress addr(AudioObjectPropertySelector sel, AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
  AudioObjectPropertyAddress a;
  a.mSelector = sel;
  a.mScope = scope;
  a.mElement = kElem;
  return a;
}

std::string cfToString(CFStringRef s) {
  if (!s) return "";
  char buf[256];
  if (!CFStringGetCString(s, buf, sizeof buf, kCFStringEncodingUTF8)) return "";
  return buf;
}

std::string deviceName(AudioDeviceID d) {
  CFStringRef s = nullptr;
  UInt32 size = sizeof s;
  AudioObjectPropertyAddress a = addr(kAudioObjectPropertyName);
  if (AudioObjectGetPropertyData(d, &a, 0, nullptr, &size, &s) != noErr || !s) return "";
  std::string r = cfToString(s);
  CFRelease(s);
  return r;
}

int channelCount(AudioDeviceID d, AudioObjectPropertyScope scope) {
  AudioObjectPropertyAddress a = addr(kAudioDevicePropertyStreamConfiguration, scope);
  UInt32 size = 0;
  if (AudioObjectGetPropertyDataSize(d, &a, 0, nullptr, &size) != noErr || size == 0) return 0;
  std::vector<char> raw(size);
  auto* list = reinterpret_cast<AudioBufferList*>(raw.data());
  if (AudioObjectGetPropertyData(d, &a, 0, nullptr, &size, list) != noErr) return 0;
  int n = 0;
  for (UInt32 i = 0; i < list->mNumberBuffers; ++i) n += static_cast<int>(list->mBuffers[i].mNumberChannels);
  return n;
}

double nominalRate(AudioDeviceID d) {
  Float64 r = 0;
  UInt32 size = sizeof r;
  AudioObjectPropertyAddress a = addr(kAudioDevicePropertyNominalSampleRate);
  return AudioObjectGetPropertyData(d, &a, 0, nullptr, &size, &r) == noErr ? r : 0.0;
}

AudioDeviceID defaultDevice(bool input) {
  AudioDeviceID d = kAudioObjectUnknown;
  UInt32 size = sizeof d;
  AudioObjectPropertyAddress a = addr(input ? kAudioHardwarePropertyDefaultInputDevice : kAudioHardwarePropertyDefaultOutputDevice);
  if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, &d) != noErr) return kAudioObjectUnknown;
  return d;
}

std::vector<AudioDeviceID> allDevices() {
  AudioObjectPropertyAddress a = addr(kAudioHardwarePropertyDevices);
  UInt32 size = 0;
  if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, nullptr, &size) != noErr) return {};
  std::vector<AudioDeviceID> ids(size / sizeof(AudioDeviceID));
  if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, ids.data()) != noErr) return {};
  return ids;
}

std::string lower(std::string s) {
  for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

UInt32 u32Prop(AudioDeviceID d, AudioObjectPropertySelector sel, AudioObjectPropertyScope scope) {
  UInt32 v = 0, size = sizeof v;
  AudioObjectPropertyAddress a = addr(sel, scope);
  if (AudioObjectGetPropertyData(d, &a, 0, nullptr, &size, &v) != noErr) return 0;
  return v;
}

class CoreAudioDevice : public AudioDevice {
 public:
  ~CoreAudioDevice() override {
    stop();
    release();
  }

  bool open(const DeviceOpen& o, std::string* err) override {
    release();
    const std::string want = lower(o.match);
    dev_ = kAudioObjectUnknown;
    if (want.empty()) {
      dev_ = defaultDevice(true);
    } else {
      for (AudioDeviceID d : allDevices())
        if (lower(deviceName(d)).find(want) != std::string::npos && channelCount(d, kAudioObjectPropertyScopeInput) > 0 &&
            channelCount(d, kAudioObjectPropertyScopeOutput) > 0) {
          dev_ = d;
          break;
        }
    }
    if (dev_ == kAudioObjectUnknown) {
      if (err) *err = "no duplex audio device matches '" + o.match + "' (try --list-devices)";
      return false;
    }
    st_ = DeviceStatus();
    st_.name = deviceName(dev_);
    st_.inChannels = channelCount(dev_, kAudioObjectPropertyScopeInput);
    st_.outChannels = channelCount(dev_, kAudioObjectPropertyScopeOutput);
    if (st_.inChannels == 0 || st_.outChannels == 0) {
      if (err) *err = "'" + st_.name + "' needs both inputs and outputs";
      return false;
    }

    // Sample rate: ask, then read back what the driver chose.
    Float64 rate = o.sampleRate;
    AudioObjectPropertyAddress ar = addr(kAudioDevicePropertyNominalSampleRate);
    AudioObjectSetPropertyData(dev_, &ar, 0, nullptr, sizeof rate, &rate);
    st_.sampleRate = nominalRate(dev_);
    if (std::abs(st_.sampleRate - o.sampleRate) > 0.5) {
      if (err) *err = "'" + st_.name + "' would not switch to " + std::to_string(static_cast<int>(o.sampleRate)) + " Hz (it is at " +
                      std::to_string(static_cast<int>(st_.sampleRate)) + " Hz)";
      return false;
    }

    // Buffer size: ask, then read back.
    UInt32 frames = static_cast<UInt32>(o.bufferFrames);
    AudioObjectPropertyAddress ab = addr(kAudioDevicePropertyBufferFrameSize);
    AudioObjectSetPropertyData(dev_, &ab, 0, nullptr, sizeof frames, &frames);
    st_.bufferFrames = static_cast<int>(u32Prop(dev_, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal));
    if (st_.bufferFrames <= 0) st_.bufferFrames = o.bufferFrames;

    const auto lat = [&](AudioObjectPropertyScope s) {
      return static_cast<int>(u32Prop(dev_, kAudioDevicePropertyLatency, s) + u32Prop(dev_, kAudioDevicePropertySafetyOffset, s)) + st_.bufferFrames;
    };
    st_.inLatencyFrames = lat(kAudioObjectPropertyScopeInput);
    st_.outLatencyFrames = lat(kAudioObjectPropertyScopeOutput);
    return true;
  }

  bool start(AudioCallback cb, std::string* err) override {
    if (dev_ == kAudioObjectUnknown) {
      if (err) *err = "open() first";
      return false;
    }
    if (running_) return true;
    cb_ = std::move(cb);
    const int nIn = st_.inChannels, nOut = st_.outChannels;
    maxFrames_ = std::max(4096, st_.bufferFrames * 4);
    inBuf_.assign(static_cast<size_t>(nIn), std::vector<float>(static_cast<size_t>(maxFrames_), 0.0f));
    inPtr_.assign(static_cast<size_t>(nIn), nullptr);
    outPtr_.assign(static_cast<size_t>(nOut), nullptr);
    inListRaw_.assign(sizeof(AudioBufferList) + sizeof(AudioBuffer) * static_cast<size_t>(nIn), 0);
    for (int c = 0; c < nIn; ++c) inPtr_[static_cast<size_t>(c)] = inBuf_[static_cast<size_t>(c)].data();

    AudioComponentDescription d;
    std::memset(&d, 0, sizeof d);
    d.componentType = kAudioUnitType_Output;
    d.componentSubType = kAudioUnitSubType_HALOutput;
    d.componentManufacturer = kAudioUnitManufacturer_Apple;
    AudioComponent comp = AudioComponentFindNext(nullptr, &d);
    if (!comp || AudioComponentInstanceNew(comp, &unit_) != noErr) return fail(err, "cannot create the CoreAudio unit");

    UInt32 one = 1;
    if (!ok(AudioUnitSetProperty(unit_, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, 1, &one, sizeof one), err, "enable input")) return false;
    if (!ok(AudioUnitSetProperty(unit_, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Output, 0, &one, sizeof one), err, "enable output")) return false;
    if (!ok(AudioUnitSetProperty(unit_, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &dev_, sizeof dev_), err, "select device"))
      return false;

    UInt32 maxF = static_cast<UInt32>(maxFrames_);
    AudioUnitSetProperty(unit_, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &maxF, sizeof maxF);

    AudioStreamBasicDescription f;
    std::memset(&f, 0, sizeof f);
    f.mSampleRate = st_.sampleRate;
    f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = kAudioFormatFlagsNativeFloatPacked | kAudioFormatFlagIsNonInterleaved;
    f.mFramesPerPacket = 1;
    f.mBytesPerFrame = sizeof(float);
    f.mBytesPerPacket = sizeof(float);
    f.mBitsPerChannel = 32;
    f.mChannelsPerFrame = static_cast<UInt32>(nIn);
    // Input: the client side of the input bus is the OUTPUT scope of element 1.
    if (!ok(AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 1, &f, sizeof f), err, "input format")) return false;
    f.mChannelsPerFrame = static_cast<UInt32>(nOut);
    // Output: the client side of the output bus is the INPUT scope of element 0.
    if (!ok(AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &f, sizeof f), err, "output format")) return false;

    AURenderCallbackStruct rc;
    rc.inputProc = &CoreAudioDevice::render;
    rc.inputProcRefCon = this;
    if (!ok(AudioUnitSetProperty(unit_, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &rc, sizeof rc), err, "render callback")) return false;

    AudioObjectPropertyAddress ao = addr(kAudioDeviceProcessorOverload);
    AudioObjectAddPropertyListener(dev_, &ao, &CoreAudioDevice::overload, this);
    listening_ = true;

    if (!ok(AudioUnitInitialize(unit_), err, "initialise")) return false;
    initialised_ = true;
    if (!ok(AudioOutputUnitStart(unit_), err, "start (is microphone access allowed for this app in System Settings > Privacy & Security?)")) return false;
    running_ = true;
    return true;
  }

  void stop() override {
    if (unit_ && running_) AudioOutputUnitStop(unit_);  // returns after the render callback has finished
    running_ = false;
    if (listening_) {
      AudioObjectPropertyAddress ao = addr(kAudioDeviceProcessorOverload);
      AudioObjectRemovePropertyListener(dev_, &ao, &CoreAudioDevice::overload, this);
      listening_ = false;
    }
    if (unit_) {
      if (initialised_) AudioUnitUninitialize(unit_);
      AudioComponentInstanceDispose(unit_);
      unit_ = nullptr;
      initialised_ = false;
    }
  }

  const DeviceStatus& status() const override { return st_; }
  uint64_t xruns() const override { return xruns_.load(); }

 private:
  void release() { dev_ = kAudioObjectUnknown; }

  static bool fail(std::string* err, const std::string& m) {
    if (err) *err = m;
    return false;
  }
  static bool ok(OSStatus s, std::string* err, const char* what) {
    if (s == noErr) return true;
    if (err) *err = std::string("CoreAudio: could not ") + what + " (OSStatus " + std::to_string(static_cast<int>(s)) + ")";
    return false;
  }

  static OSStatus overload(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* self) {
    static_cast<CoreAudioDevice*>(self)->xruns_.fetch_add(1);
    return noErr;
  }

  static OSStatus render(void* ref, AudioUnitRenderActionFlags* flags, const AudioTimeStamp* ts, UInt32 /*bus*/, UInt32 frames, AudioBufferList* io) {
    auto* s = static_cast<CoreAudioDevice*>(ref);
    const int nIn = s->st_.inChannels;
    const int nOut = static_cast<int>(io->mNumberBuffers);
    if (static_cast<int>(frames) > s->maxFrames_) {  // cannot happen with MaximumFramesPerSlice set, but never overrun
      for (UInt32 c = 0; c < io->mNumberBuffers; ++c) std::memset(io->mBuffers[c].mData, 0, io->mBuffers[c].mDataByteSize);
      return noErr;
    }
    auto* list = reinterpret_cast<AudioBufferList*>(s->inListRaw_.data());
    list->mNumberBuffers = static_cast<UInt32>(nIn);
    for (int c = 0; c < nIn; ++c) {
      list->mBuffers[c].mNumberChannels = 1;
      list->mBuffers[c].mDataByteSize = frames * sizeof(float);
      list->mBuffers[c].mData = s->inBuf_[static_cast<size_t>(c)].data();
    }
    const OSStatus e = AudioUnitRender(s->unit_, flags, ts, 1, frames, list);
    if (e != noErr)
      for (int c = 0; c < nIn; ++c) std::memset(s->inBuf_[static_cast<size_t>(c)].data(), 0, frames * sizeof(float));
    for (int c = 0; c < nOut && c < static_cast<int>(s->outPtr_.size()); ++c) s->outPtr_[static_cast<size_t>(c)] = static_cast<float*>(io->mBuffers[c].mData);
    if (s->cb_) s->cb_(s->inPtr_.data(), nIn, s->outPtr_.data(), std::min(nOut, static_cast<int>(s->outPtr_.size())), static_cast<int>(frames));
    return noErr;
  }

  AudioDeviceID dev_ = kAudioObjectUnknown;
  AudioUnit unit_ = nullptr;
  DeviceStatus st_;
  AudioCallback cb_;
  bool running_ = false, initialised_ = false, listening_ = false;
  int maxFrames_ = 4096;
  std::vector<std::vector<float>> inBuf_;
  std::vector<const float*> inPtr_;
  std::vector<float*> outPtr_;
  std::vector<char> inListRaw_;
  std::atomic<uint64_t> xruns_{0};
};

}  // namespace

std::unique_ptr<AudioDevice> createPlatformDevice() { return std::unique_ptr<AudioDevice>(new CoreAudioDevice()); }

std::vector<DeviceInfo> listPlatformDevices() {
  std::vector<DeviceInfo> out;
  const AudioDeviceID di = defaultDevice(true), dout = defaultDevice(false);
  for (AudioDeviceID d : allDevices()) {
    DeviceInfo i;
    i.id = std::to_string(d);
    i.name = deviceName(d);
    i.inputs = channelCount(d, kAudioObjectPropertyScopeInput);
    i.outputs = channelCount(d, kAudioObjectPropertyScopeOutput);
    i.rate = nominalRate(d);
    i.isDefaultIn = d == di;
    i.isDefaultOut = d == dout;
    out.push_back(i);
  }
  return out;
}

const char* platformBackendName() { return "CoreAudio"; }

}  // namespace pedal

#endif  // __APPLE__
