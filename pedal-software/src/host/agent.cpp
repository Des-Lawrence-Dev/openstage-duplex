#include "host/agent.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "hw/midi_out.hpp"

namespace pedal {

// ------------------------------------------------------------------ MIDI clock tracker

void MidiClockTracker::feed(const uint8_t* data, size_t n, double nowMs) {
  for (size_t i = 0; i < n; ++i) {
    const uint8_t b = data[i];
    if (b >= 0xF8) {  // real-time: may appear anywhere, never disturbs running status
      if (b == 0xF8) {
        if (playing_) clocks_ += 1.0;
        if (lastClockMs_ >= 0.0) {
          const double dt = nowMs - lastClockMs_;
          if (dt > 0.5 && dt < 250.0) {  // 24 clocks/beat: 250 ms/clock = 10 bpm
            const double inst = 60000.0 / (dt * 24.0);
            bpm_ = bpm_ <= 0.0 ? inst : bpm_ + (inst - bpm_) * 0.05;
          }
        }
        lastClockMs_ = nowMs;
      } else if (b == 0xFA) {
        playing_ = true;
        clocks_ = 0.0;
      } else if (b == 0xFB) {
        playing_ = true;
      } else if (b == 0xFC) {
        playing_ = false;
      }
      continue;
    }
    if (b & 0x80) {
      sysex_ = (b == 0xF0);
      status_ = b;
      have_ = 0;
      if (sysex_ || b == 0xF7) { status_ = 0; need_ = 0; if (b == 0xF7) sysex_ = false; continue; }
      if (b >= 0xF0) {
        if (b == 0xF2) need_ = 2;
        else { status_ = 0; need_ = 0; }
        continue;
      }
      need_ = ((b & 0xF0) == 0xC0 || (b & 0xF0) == 0xD0) ? 1 : 2;
      continue;
    }
    if (sysex_ || status_ == 0) continue;
    d_[have_++] = b;
    if (have_ < need_) continue;
    have_ = 0;
    if (status_ == 0xF2) {
      clocks_ = 6.0 * static_cast<double>(d_[0] | (d_[1] << 7));
    } else if ((status_ & 0xF0) == 0xC0) {
      programs_.push_back(d_[0]);
    }
    // channel messages keep running status; system common (F2) clears it
    if (status_ >= 0xF0) status_ = 0;
  }
}

void MidiClockTracker::tick(double nowMs, double timeout) {
  if (playing_ && lastClockMs_ >= 0.0 && nowMs - lastClockMs_ > timeout) playing_ = false;
}

// ------------------------------------------------------------------ MIDI adapter

namespace {
Json transportMsg(bool playing, double bpm, int bar, int beat, double pos) {
  Json t = Json::object();
  t.set("t", Json("transport"));
  t.set("playing", Json(playing));
  t.set("recording", Json(false));
  t.set("bpm", Json(std::round(bpm * 10.0) / 10.0));
  t.set("bar", Json(bar));
  t.set("beat", Json(beat));
  t.set("pos_beats", Json(pos));
  return t;
}
}  // namespace

void MidiAdapter::poll(double nowMs, std::vector<Json>& out) {
  tracker_.tick(nowMs);
  const bool pl = tracker_.playing();
  const int bar = tracker_.bar(), beat = tracker_.beat();
  const double bpm = tracker_.bpm();
  if (!sentFirst_ || pl != lastPlaying_ || bar != lastBar_ || beat != lastBeat_ || std::fabs(bpm - lastBpm_) >= 0.5) {
    out.push_back(transportMsg(pl, bpm, bar, beat, tracker_.posBeats()));
    sentFirst_ = true;
    lastPlaying_ = pl;
    lastBar_ = bar;
    lastBeat_ = beat;
    lastBpm_ = bpm;
  }
  for (int p : tracker_.takePrograms()) {
    program_ = p;
    Json m = Json::object();
    m.set("t", Json("program"));
    m.set("name", Json("Program " + std::to_string(p + 1)));
    m.set("index", Json(p));
    out.push_back(m);
  }
}

void MidiAdapter::emit(const Json& m) {
  std::vector<uint8_t> b;
  std::string err;
  if (buildMidiMessage(m, b, &err, false) && out_) out_(b);
}

void MidiAdapter::fromPedal(const Json& m) {
  const std::string t = m["t"].asString(), op = m["op"].asString();
  const int ch = std::max(1, std::min(16, opt_.channel));
  auto mmc = [&](const char* cmd) {
    Json j = Json::object();
    j.set("type", Json("mmc"));
    j.set("command", Json(cmd));
    j.set("device", Json(opt_.mmcDevice));
    emit(j);
  };
  if (t == "transport") {
    if (op == "toggle_play") mmc(tracker_.playing() ? "stop" : "play");
    else if (op == "play") mmc("play");
    else if (op == "stop") mmc("stop");
    else if (op == "record") mmc("record");
    else if (op == "loop") mmc("rewind");  // MMC has no loop command; rewind is the closest portable action
  } else if (t == "program") {
    int p = program_;
    if (op == "next") p = std::min(127, p + 1);
    else if (op == "prev") p = std::max(0, p - 1);
    else if (op == "set") p = std::max(0, std::min(127, m["index"].asInt()));
    else return;
    program_ = p;
    Json j = Json::object();
    j.set("type", Json("pc"));
    j.set("channel", Json(ch));
    j.set("program", Json(p));
    emit(j);
  } else if (t == "track") {
    const int i = m["i"].asInt();
    const int cc = op == "mute" ? 80 : op == "solo" ? 81 : op == "arm" ? 82 : -1;
    if (cc < 0 || i < 1 || i > 16) return;
    Json j = Json::object();
    j.set("type", Json("cc"));
    j.set("channel", Json(i));
    j.set("controller", Json(cc));
    j.set("value", Json(127));
    emit(j);
  } else if (t == "param") {
    // target "cc.<n>" or "ch<c>.cc.<n>"
    std::string tg = m["target"].asString();
    int c = ch;
    if (tg.compare(0, 2, "ch") == 0) {
      const size_t dot = tg.find('.');
      if (dot == std::string::npos) return;
      c = std::atoi(tg.c_str() + 2);
      tg = tg.substr(dot + 1);
    }
    if (tg.compare(0, 3, "cc.") != 0 || c < 1 || c > 16) return;
    const int n = std::atoi(tg.c_str() + 3);
    if (n < 0 || n > 127) return;
    const double v = std::max(0.0, std::min(1.0, m["value"].asNumber()));
    Json j = Json::object();
    j.set("type", Json("cc"));
    j.set("channel", Json(c));
    j.set("controller", Json(n));
    j.set("value", Json(static_cast<int>(std::lround(v * 127.0))));
    emit(j);
  }
}

// ------------------------------------------------------------------ fake DAW

SimAdapter::SimAdapter() : trackState_(4, "stop") {}

void SimAdapter::fromPedal(const Json& m) {
  const std::string t = m["t"].asString(), op = m["op"].asString();
  log_.push_back(t + ":" + op);
  if (t == "transport") {
    if (op == "toggle_play") playing_ = !playing_;
    else if (op == "play") playing_ = true;
    else if (op == "stop") { playing_ = false; }
    dirty_ = true;
    for (auto& s : trackState_) if (s == "play" || s == "stop") s = playing_ ? "play" : "stop";
    tracksDirty_ = true;
  } else if (t == "program") {
    if (op == "next") ++program_;
    else if (op == "prev") program_ = std::max(0, program_ - 1);
    else if (op == "set") program_ = std::max(0, m["index"].asInt());
    Json j = Json::object();
    j.set("t", Json("program"));
    j.set("name", Json("Song " + std::to_string(program_ + 1)));
    j.set("index", Json(program_));
    extra_.push_back(j);
  } else if (t == "track") {
    const int i = m["i"].asInt();
    if (i >= 0 && i < static_cast<int>(trackState_.size())) {
      trackState_[static_cast<size_t>(i)] = (trackState_[static_cast<size_t>(i)] == op) ? "play" : op;
      tracksDirty_ = true;
    }
  }
}

void SimAdapter::poll(double nowMs, std::vector<Json>& out) {
  if (lastMs_ < 0) lastMs_ = nowMs;
  const double dt = nowMs - lastMs_;
  lastMs_ = nowMs;
  if (playing_) pos_ += dt / 1000.0 * bpm_ / 60.0;
  if (dirty_ || (playing_ && nowMs - lastSent_ >= 100.0)) {
    out.push_back(transportMsg(playing_, bpm_, static_cast<int>(pos_ / 4) + 1, static_cast<int>(pos_) % 4 + 1, pos_));
    lastSent_ = nowMs;
    dirty_ = false;
  }
  const int bar = static_cast<int>(pos_ / 4) + 1;
  if (playing_ && bar != lastMarkerBar_ && (bar - 1) % 4 == 0) {
    Json m = Json::object();
    m.set("t", Json("marker"));
    m.set("name", Json("Section " + std::to_string((bar - 1) / 4 + 1)));
    m.set("bar", Json(bar));
    out.push_back(m);
    lastMarkerBar_ = bar;
  }
  if (tracksDirty_) {
    Json items = Json::array();
    for (size_t i = 0; i < trackState_.size(); ++i) {
      Json it = Json::object();
      it.set("i", Json(static_cast<int>(i)));
      it.set("name", Json("Track " + std::to_string(i + 1)));
      it.set("state", Json(trackState_[i]));
      it.set("level", Json(0.7));
      it.set("color", Json("teal"));
      items.push(it);
    }
    Json m = Json::object();
    m.set("t", Json("tracks"));
    m.set("items", items);
    out.push_back(m);
    tracksDirty_ = false;
  }
  while (!extra_.empty()) {
    out.push_back(extra_.front());
    extra_.pop_front();
  }
}

// ------------------------------------------------------------------ agent connection

void HostAgent::disconnect() {
  if (fd_ >= 0) {
    Json bye = Json::object();
    bye.set("t", Json("bye"));
    sendJson(bye);
    ::close(fd_);
  }
  fd_ = -1;
  rx_.clear();
}

void HostAgent::sendJson(const Json& j) {
  if (fd_ < 0) return;
  const std::string line = j.dump() + "\n";
  size_t off = 0;
  int stalls = 0;
  while (off < line.size()) {
    const ssize_t n = ::send(fd_, line.data() + off, line.size() - off, MSG_NOSIGNAL | MSG_DONTWAIT);
    if (n > 0) { off += static_cast<size_t>(n); continue; }
    if ((errno == EAGAIN || errno == EWOULDBLOCK) && ++stalls < 50) { ::usleep(1000); continue; }
    ::close(fd_);
    fd_ = -1;
    return;
  }
}

bool HostAgent::tryConnect(double nowMs) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;
  sockaddr_in sa{};
  sa.sin_family = AF_INET;
  sa.sin_port = htons(static_cast<uint16_t>(opt_.port));
  if (::inet_pton(AF_INET, opt_.host.c_str(), &sa.sin_addr) != 1 || ::connect(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) != 0) {
    ::close(fd);
    return false;
  }
  int one = 1;
  ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
  ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
  fd_ = fd;
  rx_.clear();
  ++connects_;
  if (!opt_.token.empty()) {
    Json a = Json::object();
    a.set("t", Json("auth"));
    a.set("token", Json(opt_.token));
    sendJson(a);
  }
  Json h = Json::object();
  h.set("t", Json("hello"));
  h.set("app", Json("pedal_agent/" + adapter_->name()));
  h.set("version", Json("1"));
  h.set("protocol", Json(1));
  sendJson(h);
  lastBeat_ = nowMs;
  return fd_ >= 0;
}

void HostAgent::step(double nowMs) {
  if (fd_ < 0) {
    if (nowMs < nextTry_) return;
    if (!tryConnect(nowMs)) {
      retry_ = retry_ <= 0.0 ? opt_.retryMinMs : std::min(opt_.retryMaxMs, retry_ * 2.0);
      nextTry_ = nowMs + retry_;
      return;
    }
    retry_ = 0.0;
  }
  // from the pedal
  char tmp[4096];
  for (;;) {
    const ssize_t n = ::recv(fd_, tmp, sizeof tmp, MSG_DONTWAIT);
    if (n > 0) { rx_.append(tmp, static_cast<size_t>(n)); if (rx_.size() > (1u << 20)) rx_.clear(); continue; }
    if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      ::close(fd_);
      fd_ = -1;
      rx_.clear();
      nextTry_ = nowMs + opt_.retryMinMs;
      return;
    }
    break;
  }
  size_t nl;
  while ((nl = rx_.find('\n')) != std::string::npos) {
    const std::string line = rx_.substr(0, nl);
    rx_.erase(0, nl + 1);
    try {
      const Json j = Json::parse(line);
      if (j.isObject()) adapter_->fromPedal(j);
    } catch (const std::exception&) {
    }
  }
  std::vector<Json> out;
  adapter_->poll(nowMs, out);
  for (const Json& j : out) sendJson(j);
  if (fd_ >= 0 && nowMs - lastBeat_ >= opt_.heartbeatMs) {
    Json hb = Json::object();
    hb.set("t", Json("heartbeat"));
    sendJson(hb);
    lastBeat_ = nowMs;
  }
}

}  // namespace pedal
