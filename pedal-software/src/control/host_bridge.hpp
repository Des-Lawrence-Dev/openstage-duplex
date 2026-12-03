#pragma once
// Control-plane link to the host (MainStage, Logic, Ableton, a plugin host, or
// the companion app). Audio travels over HostLink; everything else - transport
// state, backing-track tracks, markers, DAW-driven pedal changes - is small
// JSON messages handled here. Wire format: contracts/host-protocol.md.
//
// Host -> pedal ("t" is the message type)
//   hello      {app, version, protocol}
//   transport  {playing, recording, bpm, bar, beat, pos_beats}
//   tracks     {items:[{i, name, state: play|mute|solo|arm|stop, level, color}]}
//   states     {items:[{key, value}]}        DAW-programmed states shown on Perform
//   marker     {name, bar}
//   program    {name, index}                 host patch/set-list entry
//   pedal      {action, target, ...}         DAW timeline drives the pedal
//   heartbeat  {}
//   bye        {}
// Pedal -> host: transport / program / track / param / heartbeat commands.

#include <functional>
#include <string>

#include "control/state_bus.hpp"
#include "host/host_link.hpp"

namespace pedal {

class HostBridge {
 public:
  HostBridge(StateBus& bus, HostLink& link) : bus_(bus), link_(link) {}

  // Where outgoing messages go (USB control endpoint, socket, or a test hook).
  void setSender(std::function<void(const Json&)> s) { sender_ = std::move(s); }
  // Called when the host asks the pedal to do something (the "pedal" message).
  void setActionHandler(std::function<void(const Json&)> h) { actions_ = std::move(h); }

  bool onMessage(const Json& msg, std::string* err = nullptr);
  void send(const Json& msg);

  // Advance time; marks the host lost after `timeoutMs` without any message.
  void tick(double dtMs, double timeoutMs = 2000.0);
  bool connected() const { return connected_; }

 private:
  void markConnected(bool c);

  StateBus& bus_;
  HostLink& link_;
  std::function<void(const Json&)> sender_, actions_;
  bool connected_ = false;
  double sinceMsg_ = 0.0;
  int lastTrackCount_ = 0;
};

}  // namespace pedal
