#ifndef SOUND_EQUILIBRIUM_TRIPLE_BUFFER_HPP
#define SOUND_EQUILIBRIUM_TRIPLE_BUFFER_HPP

#include <atomic>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace se {

/* Target-specific compile-time lock-freedom guarantees for RT-path atomics. */
static_assert(std::atomic<uint8_t>::is_always_lock_free,
              "TripleBuffer requires lock-free std::atomic<uint8_t> on target architecture");
static_assert(std::atomic<uint32_t>::is_always_lock_free,
              "RT engine requires lock-free std::atomic<uint32_t> on target architecture");
static_assert(std::atomic<float>::is_always_lock_free,
              "RT telemetry requires lock-free std::atomic<float> on target architecture");

/*
 * Formally C++17 race-free, strictly wait-free, bounded O(1) Single-Producer /
 * Single-Consumer Triple Buffer.
 *
 * Invariant: At every instant, {write_idx_, shared_ & 0x03, read_idx_} is a
 * permutation of {0, 1, 2}. Producer and consumer never access the same slot
 * concurrently; ownership transfers exclusively via memory_order_acq_rel.
 */
template <typename T>
class TripleBuffer {
  static_assert(std::is_trivially_copyable<T>::value,
                "TripleBuffer<T> requires a trivially copyable POD payload");

 public:
  TripleBuffer() : shared_(1u), write_idx_(0u), read_idx_(2u) {
    std::memset(slots_, 0, sizeof(slots_));
  }

  /* Wait-free O(1) single-producer publish (1 atomic exchange). */
  void publish(const T& value) noexcept {
    slots_[write_idx_] = value;
    const uint8_t prev =
        shared_.exchange(static_cast<uint8_t>(write_idx_ | kDirtyBit), std::memory_order_acq_rel);
    write_idx_ = static_cast<uint8_t>(prev & kIndexMask);
  }

  /* Wait-free O(1) single-consumer snapshot fetch (at most 1 atomic exchange). */
  const T& consume() noexcept {
    if ((shared_.load(std::memory_order_relaxed) & kDirtyBit) != 0u) {
      const uint8_t prev = shared_.exchange(read_idx_, std::memory_order_acq_rel);
      read_idx_ = static_cast<uint8_t>(prev & kIndexMask);
    }
    return slots_[read_idx_];
  }

 private:
  static constexpr uint8_t kIndexMask = 0x03u;
  static constexpr uint8_t kDirtyBit = 0x04u;

  alignas(64) T slots_[3];
  alignas(64) std::atomic<uint8_t> shared_;
  alignas(64) uint8_t write_idx_;
  alignas(64) uint8_t read_idx_;
};

}  // namespace se

#endif /* SOUND_EQUILIBRIUM_TRIPLE_BUFFER_HPP */
