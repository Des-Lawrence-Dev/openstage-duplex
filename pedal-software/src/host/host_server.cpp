#include "host/host_server.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace pedal {

bool HostServer::start(int port, const std::string& bind, const std::string& token, std::string* err) {
  auto fail = [&](const std::string& m) {
    if (err) *err = m;
    return false;
  };
  if (running_) return fail("already running");
  const std::string addr = bind.empty() ? "127.0.0.1" : bind;
  const bool loopback = addr.compare(0, 4, "127.") == 0;
  if (!loopback && token.empty()) return fail("binding to " + addr + " needs a token (--host-token)");
  token_ = token;
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return fail("socket failed");
  int one = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in sa{};
  sa.sin_family = AF_INET;
  sa.sin_port = htons(static_cast<uint16_t>(port));
  if (::inet_pton(AF_INET, addr.c_str(), &sa.sin_addr) != 1) {
    ::close(fd);
    return fail("bad bind address '" + addr + "'");
  }
  if (::bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) != 0 || ::listen(fd, 2) != 0) {
    const std::string m = std::strerror(errno);
    ::close(fd);
    return fail("cannot listen on " + addr + ":" + std::to_string(port) + ": " + m);
  }
  socklen_t len = sizeof sa;
  ::getsockname(fd, reinterpret_cast<sockaddr*>(&sa), &len);
  port_ = ntohs(sa.sin_port);
  listenFd_ = fd;
  running_ = true;
  th_ = std::thread([this] { serve(); });
  return true;
}

void HostServer::stop() {
  if (!running_.exchange(false)) return;
  if (th_.joinable()) th_.join();
  const int l = listenFd_.exchange(-1);
  if (l >= 0) ::close(l);
  const int c = clientFd_.exchange(-1);
  if (c >= 0) ::close(c);
}

void HostServer::poll(std::deque<Json>& out) {
  std::lock_guard<std::mutex> lk(m_);
  while (!in_.empty()) {
    out.push_back(std::move(in_.front()));
    in_.pop_front();
  }
}

void HostServer::send(const Json& msg) {
  const int fd = clientFd_.load();
  if (fd < 0) return;
  const std::string line = msg.dump() + "\n";
  size_t off = 0;
  int stalls = 0;
  while (off < line.size()) {
    const ssize_t n = ::send(fd, line.data() + off, line.size() - off, MSG_NOSIGNAL | MSG_DONTWAIT);
    if (n > 0) {
      off += static_cast<size_t>(n);
      continue;
    }
    if ((errno == EAGAIN || errno == EWOULDBLOCK) && ++stalls < 50) {
      ::usleep(1000);
      continue;
    }
    return;  // slow or dead client: drop the message; the read side notices a dead socket
  }
}

void HostServer::serve() {
  while (running_) {
    fd_set fds;
    FD_ZERO(&fds);
    const int l = listenFd_.load();
    FD_SET(l, &fds);
    timeval tv{0, 100000};
    if (::select(l + 1, &fds, nullptr, nullptr, &tv) <= 0) continue;
    const int c = ::accept(l, nullptr, nullptr);
    if (c < 0) continue;
    int one = 1;
    ::setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    ::fcntl(c, F_SETFL, ::fcntl(c, F_GETFL) | O_NONBLOCK);
    const int old = clientFd_.exchange(c);
    if (old >= 0) ::close(old);
    readClient(c);  // returns when the client leaves, is replaced, or the server stops
    int expect = c;
    if (clientFd_.compare_exchange_strong(expect, -1)) ::close(c);
  }
}

void HostServer::readClient(int fd) {
  std::string buf;
  bool authed = token_.empty();
  while (running_ && clientFd_.load() == fd) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(fd, &fds);
    timeval tv{0, 100000};
    const int r = ::select(fd + 1, &fds, nullptr, nullptr, &tv);
    if (r <= 0) continue;
    char tmp[4096];
    const ssize_t n = ::recv(fd, tmp, sizeof tmp, 0);
    if (n == 0) return;
    if (n < 0) {
      if (errno == EAGAIN || errno == EINTR) continue;
      return;
    }
    buf.append(tmp, static_cast<size_t>(n));
    if (buf.size() > (1u << 20)) return;  // a megabyte without a newline: not our protocol
    size_t nl;
    while ((nl = buf.find('\n')) != std::string::npos) {
      const std::string line = buf.substr(0, nl);
      buf.erase(0, nl + 1);
      if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
      Json j;
      try {
        j = Json::parse(line);
      } catch (const std::exception&) {
        ++rejected_;
        continue;
      }
      if (!j.isObject()) {
        ++rejected_;
        continue;
      }
      if (!authed) {
        if (j["t"].asString() == "auth" && j["token"].asString() == token_) {
          authed = true;
          continue;
        }
        ++rejected_;
        return;  // wrong or missing token: hang up
      }
      if (j["t"].asString() == "auth") continue;
      std::lock_guard<std::mutex> lk(m_);
      if (in_.size() < 4096) in_.push_back(std::move(j));
    }
  }
}

}  // namespace pedal
