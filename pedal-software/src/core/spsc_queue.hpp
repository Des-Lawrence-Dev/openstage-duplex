#pragma once
// Lock-free single-producer single-consumer ring buffer. Used to move commands
// into the audio thread and state events out of it without locks or allocation.

#include <array>
#include <atomic>
#include <cstddef>
#include <vector>

namespace pedal {

template <typename T, size_t N>
class SpscQueue {
  static_assert(N >= 2 && (N & (N - 1)) == 0, "capacity must be a power of two");

 public:
  bool push(const T& v) {
    const size_t h = head_.load(std::memory_order_relaxed);
    const size_t next = (h + 1) & (N - 1);
    if (next == tail_.load(std::memory_order_acquire)) return false;  // full
    buf_[h] = v;
    head_.store(next, std::memory_order_release);
    return true;
  }

  bool pop(T& out) {
    const size_t t = tail_.load(std::memory_order_relaxed);
    if (t == head_.load(std::memory_order_acquire)) return false;  // empty
    out = buf_[t];
    tail_.store((t + 1) & (N - 1), std::memory_order_release);
    return true;
  }

  size_t sizeApprox() const {
    return (head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire)) & (N - 1);
  }

 private:
  std::array<T, N> buf_{};
  std::atomic<size_t> head_{0};
  std::atomic<size_t> tail_{0};
};

// Lock-free SPSC FIFO of audio samples (variable-length block reads/writes).
// Backs the audio link between the pedal engine and the host (USB audio).
class FloatFifo {
 public:
  explicit FloatFifo(size_t capacityPow2 = 32768) : buf_(capacityPow2), mask_(capacityPow2 - 1) {}

  size_t capacity() const { return buf_.size(); }
  size_t available() const { return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire); }
  size_t space() const { return buf_.size() - available(); }

  // Producer side. A null src writes silence. Returns samples actually written.
  size_t write(const float* src, size_t n) {
    const size_t h = head_.load(std::memory_order_relaxed);
    const size_t t = tail_.load(std::memory_order_acquire);
    const size_t room = buf_.size() - (h - t);
    if (n > room) n = room;
    for (size_t i = 0; i < n; ++i) buf_[(h + i) & mask_] = src ? src[i] : 0.0f;
    head_.store(h + n, std::memory_order_release);
    return n;
  }

  // Consumer side. Returns samples actually read.
  size_t read(float* dst, size_t n) {
    const size_t t = tail_.load(std::memory_order_relaxed);
    const size_t h = head_.load(std::memory_order_acquire);
    const size_t av = h - t;
    if (n > av) n = av;
    for (size_t i = 0; i < n; ++i) dst[i] = buf_[(t + i) & mask_];
    tail_.store(t + n, std::memory_order_release);
    return n;
  }

  // Consumer side. Drops the oldest samples so that at most `keep` remain.
  size_t discardOldest(size_t keep) {
    const size_t t = tail_.load(std::memory_order_relaxed);
    const size_t h = head_.load(std::memory_order_acquire);
    const size_t av = h - t;
    if (av <= keep) return 0;
    tail_.store(t + (av - keep), std::memory_order_release);
    return av - keep;
  }

 private:
  std::vector<float> buf_;
  size_t mask_;
  std::atomic<size_t> head_{0};
  std::atomic<size_t> tail_{0};
};

}  // namespace pedal
