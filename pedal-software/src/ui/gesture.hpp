#pragma once
// Turns a stream of pointer events (down / move / up, with millisecond timestamps) into gestures.
// Pure logic, no OS or rendering dependency, so it is unit-tested everywhere and shared by the touch panel
// and the browser preview.
//
//  Tap        finger down and up without leaving the slop circle, before the long-press time
//  LongPress  finger held in place for longPressMs (reported once, while still down; no Tap afterwards)
//  DragStart  finger left the slop circle (reported once, at the *start* position)
//  DragMove   each later move: x,y = current, dx,dy = offset from the start
//  DragEnd    finger lifted after a drag
//  Swipe      reported with DragEnd when the drag was quick and mostly along one axis; dir says which way

#include <cstdint>
#include <vector>

namespace pedal {

struct PointerEvent {
  enum Kind { Down, Move, Up } kind = Down;
  float x = 0, y = 0;
};

enum class SwipeDir { None, Left, Right, Up, Down };

struct Gesture {
  enum Kind { Tap, LongPress, DragStart, DragMove, DragEnd, Swipe } kind = Tap;
  float x = 0, y = 0;            // current position
  float startX = 0, startY = 0;  // where the finger went down
  float dx = 0, dy = 0;          // x - startX, y - startY
  SwipeDir dir = SwipeDir::None;
};

struct GestureConfig {
  float slopPx = 14.0f;           // movement allowed before it counts as a drag
  int longPressMs = 500;
  int swipeMaxMs = 450;           // a swipe must be this quick...
  float swipeMinPx = 70.0f;       // ...and at least this far...
  float swipeAxisRatio = 1.8f;    // ...and this much more along its main axis than the other
};

class GestureRecognizer {
 public:
  explicit GestureRecognizer(const GestureConfig& cfg = GestureConfig()) : cfg_(cfg) {}
  // Each returns the gestures produced (usually 0 or 1).
  void pointer(const PointerEvent& e, int64_t nowMs, std::vector<Gesture>& out);
  void tick(int64_t nowMs, std::vector<Gesture>& out);  // call regularly: detects the long press
  bool active() const { return down_; }
  bool dragging() const { return dragging_; }

 private:
  Gesture make(Gesture::Kind k, float x, float y) const;
  GestureConfig cfg_;
  bool down_ = false, dragging_ = false, longFired_ = false;
  float sx_ = 0, sy_ = 0, x_ = 0, y_ = 0;
  int64_t t0_ = 0;
};

}  // namespace pedal
