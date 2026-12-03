#include "ui/http_server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pedal {

static const size_t kMaxBody = 4u << 20;

std::string urlDecode(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() + 0 && std::isxdigit(static_cast<unsigned char>(s[i + 1])) && std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
      o += static_cast<char>(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
      i += 2;
    } else if (s[i] == '+') {
      o += ' ';
    } else {
      o += s[i];
    }
  }
  return o;
}

bool HttpServer::start(int port, Handler h, std::string* err) {
  if (th_.joinable()) return true;
  handler_ = std::move(h);
  listenFd_ = ::socket(AF_INET, SOCK_STREAM, 0);
  if (listenFd_ < 0) {
    if (err) *err = "cannot create socket";
    return false;
  }
  int one = 1;
  ::setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in a;
  std::memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = htons(static_cast<uint16_t>(port));
  if (::bind(listenFd_, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(listenFd_, 8) != 0) {
    if (err) *err = "cannot listen on 127.0.0.1:" + std::to_string(port) + " (is it already in use?)";
    ::close(listenFd_);
    listenFd_ = -1;
    return false;
  }
  socklen_t len = sizeof a;
  ::getsockname(listenFd_, reinterpret_cast<sockaddr*>(&a), &len);
  port_ = ntohs(a.sin_port);
  stop_ = false;
  th_ = std::thread([this] { serve(); });
  return true;
}

void HttpServer::stop() {
  stop_ = true;
  if (th_.joinable()) th_.join();
  if (listenFd_ >= 0) {
    ::close(listenFd_);
    listenFd_ = -1;
  }
}

void HttpServer::serve() {
  while (!stop_) {
    pollfd p{listenFd_, POLLIN, 0};
    if (::poll(&p, 1, 100) <= 0) continue;
    const int fd = ::accept(listenFd_, nullptr, nullptr);
    if (fd < 0) continue;
    int nosig = 1;
#ifdef SO_NOSIGPIPE
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &nosig, sizeof nosig);
#endif
    (void)nosig;
    timeval tv{3, 0};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    handle(fd);
    ::close(fd);
  }
}

static void sendAll(int fd, const char* p, size_t n) {
  while (n > 0) {
#ifdef MSG_NOSIGNAL
    const ssize_t k = ::send(fd, p, n, MSG_NOSIGNAL);
#else
    const ssize_t k = ::send(fd, p, n, 0);
#endif
    if (k <= 0) return;
    p += k;
    n -= static_cast<size_t>(k);
  }
}

static void respond(int fd, const HttpResponse& r) {
  const char* msg = r.status == 200 ? "OK" : r.status == 204 ? "No Content" : r.status == 400 ? "Bad Request" : r.status == 403 ? "Forbidden" : r.status == 413 ? "Payload Too Large" : "Not Found";
  char h[256];
  std::snprintf(h, sizeof h, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n", r.status, msg,
                r.type.c_str(), r.body.size());
  sendAll(fd, h, std::strlen(h));
  sendAll(fd, r.body.data(), r.body.size());
}

void HttpServer::handle(int fd) {
  std::string data;
  char buf[8192];
  size_t headerEnd = std::string::npos;
  while (headerEnd == std::string::npos && data.size() < 65536) {
    const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
    if (n <= 0) return;
    data.append(buf, static_cast<size_t>(n));
    headerEnd = data.find("\r\n\r\n");
  }
  HttpResponse resp;
  if (headerEnd == std::string::npos) {
    resp.status = 400;
    resp.body = "bad request";
    return respond(fd, resp);
  }
  HttpRequest req;
  req.port = port_;
  const std::string head = data.substr(0, headerEnd);
  size_t lineEnd = head.find("\r\n");
  const std::string first = head.substr(0, lineEnd);
  const size_t s1 = first.find(' '), s2 = first.find(' ', s1 + 1);
  if (s1 == std::string::npos || s2 == std::string::npos) {
    resp.status = 400;
    resp.body = "bad request line";
    return respond(fd, resp);
  }
  req.method = first.substr(0, s1);
  std::string target = first.substr(s1 + 1, s2 - s1 - 1);
  const size_t qm = target.find('?');
  if (qm != std::string::npos) {
    const std::string q = target.substr(qm + 1);
    target = target.substr(0, qm);
    size_t i = 0;
    while (i <= q.size()) {
      const size_t e = q.find('&', i);
      const std::string part = q.substr(i, e == std::string::npos ? std::string::npos : e - i);
      const size_t eq = part.find('=');
      if (!part.empty()) req.query[urlDecode(part.substr(0, eq))] = eq == std::string::npos ? "" : urlDecode(part.substr(eq + 1));
      if (e == std::string::npos) break;
      i = e + 1;
    }
  }
  req.path = urlDecode(target);
  while (lineEnd != std::string::npos && lineEnd < head.size()) {
    const size_t start = lineEnd + 2;
    lineEnd = head.find("\r\n", start);
    const std::string line = head.substr(start, lineEnd == std::string::npos ? std::string::npos : lineEnd - start);
    const size_t c = line.find(':');
    if (c == std::string::npos) continue;
    std::string k = line.substr(0, c), v = line.substr(c + 1);
    for (auto& ch : k) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    while (!v.empty() && v[0] == ' ') v.erase(0, 1);
    req.headers[k] = v;
  }
  size_t want = 0;
  auto cl = req.headers.find("content-length");
  if (cl != req.headers.end()) want = static_cast<size_t>(std::strtoull(cl->second.c_str(), nullptr, 10));
  if (want > kMaxBody) {
    resp.status = 413;
    resp.body = "body too large";
    return respond(fd, resp);
  }
  req.body = data.substr(headerEnd + 4);
  while (req.body.size() < want) {
    const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
    if (n <= 0) return;
    req.body.append(buf, static_cast<size_t>(n));
  }
  req.body.resize(want);
  handler_(req, resp);
  respond(fd, resp);
}

}  // namespace pedal
