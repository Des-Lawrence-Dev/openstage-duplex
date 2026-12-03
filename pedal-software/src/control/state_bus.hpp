#pragma once
// The state bus is the single source of truth the UI reads from: footswitch
// labels and LEDs, active scene, bypass states, meters, CPU load, and
// everything reported by the host (transport, backing-track tracks, markers).
// The touchscreen, the scribble strips and the companion app's live-screen
// designer all bind to these keys. See contracts/state-keys.md.
//
// Thread-safe (mutex). Listeners run on the thread that called set().

#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "core/json.hpp"

namespace pedal {

class StateBus {
 public:
  using Listener = std::function<void(const std::string& key, const Json& value)>;

  // Stores the value and notifies matching listeners if it changed. Returns true on change.
  bool set(const std::string& key, const Json& value);
  Json get(const std::string& key) const;
  bool has(const std::string& key) const;
  std::map<std::string, Json> snapshot(const std::string& prefix = "") const;
  uint64_t revision() const;

  // A listener with an empty prefix sees every key. Returns an id for unsubscribe().
  int subscribe(const std::string& prefix, Listener cb);
  void unsubscribe(int id);

 private:
  struct Sub {
    int id;
    std::string prefix;
    Listener cb;
  };
  mutable std::mutex m_;
  std::map<std::string, Json> values_;
  std::vector<Sub> subs_;
  int nextId_ = 1;
  uint64_t rev_ = 0;
};

}  // namespace pedal
