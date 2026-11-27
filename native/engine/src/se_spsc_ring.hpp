#ifndef SOUND_EQUILIBRIUM_SPSC_RING_HPP
#define SOUND_EQUILIBRIUM_SPSC_RING_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace se {

static_assert(std::atomic<uint32_t>::is_always_lock_free,
              "SpscRing requires lock-free std::atomic<uint32_t> on target architecture");

/*
 * Bounded wait-free Single-Producer / Single-Consumer ring buffer using
 * 32-bit wrap-safe monotonic indices (guaranteed lock-free on x64, ARM64, and
 * 32-bit ARMv7/x86). Used for RT-to-worker recording queues and RT-to-FFT taps.
 */
template <typename T>
class SpscRing {
 public:
  explicit SpscRing(uint32_t min_capacity)
      : capacity_(next_pow2(min_capacity < 64u ? 64u : min_capacity)),
        mask_(capacity_ - 1u),
        data_(capacity_) {}

  void clear() noexcept {
    read_idx_.store(0u, std::memory_order_relaxed);
    write_idx_.store(0u, std::memory_order_relaxed);
  }

  uint32_t capacity() const noexcept { return capacity_; }

  uint32_t available_read() const noexcept {
    const uint32_t w = write_idx_.load(std::memory_order_acquire);
    const uint32_t r = read_idx_.load(std::memory_order_relaxed);
    return static_cast<uint32_t>(w - r);
  }

  uint32_t available_write() const noexcept {
    const uint32_t w = write_idx_.load(std::memory_order_relaxed);
    const uint32_t r = read_idx_.load(std::memory_order_acquire);
    return capacity_ - static_cast<uint32_t>(w - r);
  }

  /* Wait-free single-producer push. Never blocks; returns count actually written. */
  uint32_t push(const T* src, uint32_t count) noexcept {
    const uint32_t avail = available_write();
    const uint32_t to_write = (count < avail) ? count : avail;
    if (to_write == 0u) return 0u;
    const uint32_t w = write_idx_.load(std::memory_order_relaxed);
    for (uint32_t i = 0; i < to_write; ++i) {
      data_[(w + i) & mask_] = src[i];
    }
    write_idx_.store(w + to_write, std::memory_order_release);
    return to_write;
  }

  /* Wait-free single-consumer pop. Never blocks; returns count actually read. */
  uint32_t pop(T* dst, uint32_t count) noexcept {
    const uint32_t avail = available_read();
    const uint32_t to_read = (count < avail) ? count : avail;
    if (to_read == 0u) return 0u;
    const uint32_t r = read_idx_.load(std::memory_order_relaxed);
    for (uint32_t i = 0; i < to_read; ++i) {
      dst[i] = data_[(r + i) & mask_];
    }
    read_idx_.store(r + to_read, std::memory_order_release);
    return to_read;
  }

 private:
  static uint32_t next_pow2(uint32_t n) noexcept {
    uint32_t p = 1u;
    while (p < n && p < 0x80000000u) p <<= 1u;
    return p;
  }

  const uint32_t capacity_;
  const uint32_t mask_;
  std::vector<T> data_;
  alignas(64) std::atomic<uint32_t> write_idx_{0u};
  alignas(64) std::atomic<uint32_t> read_idx_{0u};
};

}  // namespace se

#endif /* SOUND_EQUILIBRIUM_SPSC_RING_HPP */
