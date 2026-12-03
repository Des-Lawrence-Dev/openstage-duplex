#pragma once
// A tiny local web server that shows the pedal's screen in a browser and lets you operate it: click the
// screen to tap, click FS1..FS10 to press a footswitch. It serves one PNG that the control thread keeps
// up to date, and queues taps/presses for the control thread to apply. Listens on 127.0.0.1 only.
//
// This is a development and demo tool (it is how you "hold" the pedal before the hardware exists), not
// the companion app's link to a real unit. POSIX sockets: macOS and Linux.

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pedal {

struct UiEvent {
  enum Kind { Tap, Press, Pointer, Turn } kind = Tap;
  int pointerKind = 0;  // Pointer: 0 down, 1 move, 2 up (PointerEvent::Kind)
  float x = 0, y = 0;  // Tap / Pointer: pixels on the screen
  std::string source;  // Press: fs1..fs10; Turn: knob1..knob4
  int detents = 0;     // Turn: +/- detents
};

class UiServer {
 public:
  ~UiServer() { stop(); }
  bool start(int port, int screenW, int screenH, int switches, std::string* err);
  void stop();
  int port() const { return port_; }

  void setFrame(std::vector<uint8_t> png);  // any thread
  void setStateJson(std::string json);      // any thread: what the faceplate page draws (footswitch labels and LEDs, knob positions)
  bool popEvent(UiEvent& e);                // control thread

 private:
  void serve();
  void handle(int fd);
  std::string html() const;
  int listenFd_ = -1, port_ = 0, w_ = 0, h_ = 0, switches_ = 10;
  std::thread th_;
  std::atomic<bool> stop_{false};
  std::mutex m_;
  std::vector<uint8_t> frame_;
  std::string stateJson_ = "{}";
  std::vector<UiEvent> events_;
};

}  // namespace pedal
