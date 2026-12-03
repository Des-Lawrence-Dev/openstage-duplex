#pragma once
// A minimal single-threaded HTTP/1.1 server for local tools (the preset editor). GET and POST, bodies up to
// 4 MB, loopback only, one request per connection. Not a general web server: no TLS, no keep-alive, no
// auth. Handlers run on the server thread, one at a time.

#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <thread>

namespace pedal {

struct HttpRequest {
  std::string method, path, body;
  std::map<std::string, std::string> query;    // url-decoded
  std::map<std::string, std::string> headers;  // lower-case names
  int port = 0;                                // the port this server listens on
};

struct HttpResponse {
  int status = 200;
  std::string type = "text/plain; charset=utf-8";
  std::string body;
};

class HttpServer {
 public:
  using Handler = std::function<void(const HttpRequest&, HttpResponse&)>;
  ~HttpServer() { stop(); }
  bool start(int port, Handler h, std::string* err);  // port 0 = any free port
  void stop();
  int port() const { return port_; }

 private:
  void serve();
  void handle(int fd);
  Handler handler_;
  int listenFd_ = -1, port_ = 0;
  std::thread th_;
  std::atomic<bool> stop_{false};
};

std::string urlDecode(const std::string& s);

}  // namespace pedal
