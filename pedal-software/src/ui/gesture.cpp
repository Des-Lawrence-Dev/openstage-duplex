#include "ui/gesture.hpp"

#include <cmath>

namespace pedal {

Gesture GestureRecognizer::make(Gesture::Kind k, float x, float y) const {
  Gesture g;
  g.kind = k;
  g.x = x;
  g.y = y;
  g.startX = sx_;
  g.startY = sy_;
  g.dx = x - sx_;
  g.dy = y - sy_;
  return g;
}

void GestureRecognizer::pointer(const PointerEvent& e, int64_t nowMs, std::vector<Gesture>& out) {
  switch (e.kind) {
    case PointerEvent::Down:
      down_ = true;
      dragging_ = false;
      longFired_ = false;
      sx_ = x_ = e.x;
      sy_ = y_ = e.y;
      t0_ = nowMs;
      return;
    case PointerEvent::Move: {
      if (!down_) return;
      x_ = e.x;
      y_ = e.y;
      if (longFired_) return;  // a long press owns the rest of this touch
      if (!dragging_) {
        if (std::hypot(x_ - sx_, y_ - sy_) <= cfg_.slopPx) return;
        dragging_ = true;
        out.push_back(make(Gesture::DragStart, sx_, sy_));
      }
      out.push_back(make(Gesture::DragMove, x_, y_));
      return;
    }
    case PointerEvent::Up: {
      if (!down_) return;
      down_ = false;
      x_ = e.x;
      y_ = e.y;
      if (longFired_) return;
      if (!dragging_) {
        out.push_back(make(Gesture::Tap, x_, y_));
        return;
      }
      dragging_ = false;
      out.push_back(make(Gesture::DragEnd, x_, y_));
      const float dx = x_ - sx_, dy = y_ - sy_, ax = std::fabs(dx), ay = std::fabs(dy);
      if (nowMs - t0_ <= cfg_.swipeMaxMs) {
        Gesture s = make(Gesture::Swipe, x_, y_);
        if (ax >= cfg_.swipeMinPx && ax >= ay * cfg_.swipeAxisRatio) s.dir = dx < 0 ? SwipeDir::Left : SwipeDir::Right;
        else if (ay >= cfg_.swipeMinPx && ay >= ax * cfg_.swipeAxisRatio) s.dir = dy < 0 ? SwipeDir::Up : SwipeDir::Down;
        if (s.dir != SwipeDir::None) out.push_back(s);
      }
      return;
    }
  }
}

void GestureRecognizer::tick(int64_t nowMs, std::vector<Gesture>& out) {
  if (down_ && !dragging_ && !longFired_ && nowMs - t0_ >= cfg_.longPressMs) {
    longFired_ = true;
    out.push_back(make(Gesture::LongPress, x_, y_));
  }
}

}  // namespace pedal
