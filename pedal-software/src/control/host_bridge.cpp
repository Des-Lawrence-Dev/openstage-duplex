#include "control/host_bridge.hpp"

namespace pedal {

void HostBridge::markConnected(bool c) {
  connected_ = c;
  link_.setAlive(c);
  bus_.set("host.connected", Json(c));
  if (!c) {
    bus_.set("host.transport.playing", Json(false));
    bus_.set("host.transport.recording", Json(false));
  }
}

void HostBridge::send(const Json& msg) {
  if (sender_) sender_(msg);
}

void HostBridge::tick(double dtMs, double timeoutMs) {
  sinceMsg_ += dtMs;
  if (connected_ && sinceMsg_ > timeoutMs) markConnected(false);
}

bool HostBridge::onMessage(const Json& m, std::string* err) {
  if (!m.isObject() || !m["t"].isString()) {
    if (err) *err = "host message needs a string \"t\"";
    return false;
  }
  const std::string t = m["t"].asString();
  static const char* const kKnown[] = {"hello", "transport", "tracks", "states", "marker", "program", "pedal", "heartbeat", "bye"};
  bool known = false;
  for (const char* k : kKnown) known = known || t == k;
  if (!known) {  // rejected messages must have no side effects, including on host presence
    if (err) *err = "unknown host message type '" + t + "'";
    return false;
  }
  sinceMsg_ = 0.0;

  if (t == "bye") {
    markConnected(false);
    return true;
  }
  if (!connected_) markConnected(true);  // any valid message from a host means it is there

  if (t == "hello") {
    bus_.set("host.app", Json(m["app"].asString("unknown")));
    bus_.set("host.version", Json(m["version"].asString("")));
    bus_.set("host.protocol", Json(m["protocol"].asInt(1)));
  } else if (t == "transport") {
    bus_.set("host.transport.playing", Json(m["playing"].asBool()));
    bus_.set("host.transport.recording", Json(m["recording"].asBool()));
    bus_.set("host.transport.bpm", Json(m["bpm"].asNumber()));
    bus_.set("host.transport.bar", Json(m["bar"].asInt()));
    bus_.set("host.transport.beat", Json(m["beat"].asInt()));
    bus_.set("host.transport.pos_beats", Json(m["pos_beats"].asNumber()));
  } else if (t == "tracks") {
    const Json& items = m["items"];
    const int count = static_cast<int>(items.size());
    for (const auto& it : items.items()) {
      const std::string p = "host.track." + std::to_string(it["i"].asInt()) + ".";
      bus_.set(p + "name", Json(it["name"].asString()));
      bus_.set(p + "state", Json(it["state"].asString("stop")));
      bus_.set(p + "level", Json(it["level"].asNumber()));
      bus_.set(p + "color", Json(it["color"].asString()));
    }
    bus_.set("host.tracks.count", Json(count));
    lastTrackCount_ = count;
  } else if (t == "states") {
    for (const auto& it : m["items"].items()) {
      const std::string key = it["key"].asString();
      if (!key.empty()) bus_.set("host.state." + key, it["value"]);
    }
  } else if (t == "marker") {
    bus_.set("host.marker.name", Json(m["name"].asString()));
    bus_.set("host.marker.bar", Json(m["bar"].asInt()));
  } else if (t == "program") {
    bus_.set("host.program.name", Json(m["name"].asString()));
    bus_.set("host.program.index", Json(m["index"].asInt()));
  } else if (t == "pedal") {
    if (actions_) actions_(m);
  }  // heartbeat: presence only
  return true;
}

}  // namespace pedal
