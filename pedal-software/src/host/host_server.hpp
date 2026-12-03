#pragma once
// Control-plane transport for the host agent: newline-delimited JSON over TCP (contracts/host-protocol.md).
// One client at a time (a new connection replaces the old one). Loopback by default; binding to another
// address requires a token, and the client's first line must then be {"t":"auth","token":"..."}.
// Threads: an accept/read thread parses lines into a queue; the caller drains it with poll() on its own
// thread and sends with send(). No TLS: use only on a trusted LAN or through an SSH tunnel.
#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#include "core/json.hpp"

namespace pedal {

class HostServer {
 public:
  ~HostServer() { stop(); }
  // bind: "127.0.0.1" (default) or "0.0.0.0" / a LAN address; a non-loopback bind needs a non-empty token.
  bool start(int port, const std::string& bind, const std::string& token, std::string* err);
  void stop();
  int port() const { return port_; }
  bool clientConnected() const { return clientFd_.load() >= 0; }
  // Moves received messages (already authenticated) to `out`.
  void poll(std::deque<Json>& out);
  void send(const Json& msg);  // dropped when no client is connected
  uint64_t rejected() const { return rejected_.load(); }  // lines that were not JSON objects / failed auth

 private:
  void serve();
  void readClient(int fd);
  std::string token_;
  std::atomic<int> listenFd_{-1}, clientFd_{-1};
  int port_ = 0;
  std::atomic<bool> running_{false};
  std::atomic<uint64_t> rejected_{0};
  std::thread th_;
  std::mutex m_;
  std::deque<Json> in_;
};

}  // namespace pedal
