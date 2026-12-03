// Platform backend stub for systems without a live backend (everything except macOS for now).
#if !defined(__APPLE__) && !(defined(__linux__) && defined(PEDAL_HAVE_ALSA))
#include "audio/device.hpp"

namespace pedal {
std::unique_ptr<AudioDevice> createPlatformDevice() { return nullptr; }
std::vector<DeviceInfo> listPlatformDevices() { return {}; }
const char* platformBackendName() { return "none"; }
}  // namespace pedal
#endif
