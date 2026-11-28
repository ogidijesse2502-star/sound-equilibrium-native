#ifndef SOUND_EQUILIBRIUM_STREAM_BRIDGE_HPP
#define SOUND_EQUILIBRIUM_STREAM_BRIDGE_HPP

/*
 * Portable Real-Time Stream Bridge Utilities (Phases 1, 2, 4):
 *   - Sample-format conversion (Float32, PCM16, packed PCM24, PCM32) + channel fold
 *   - Zero-allocation bounded O(1) stereo linear resampler (for mismatched capture/render rates)
 *   - Wait-free SPSC stereo ring buffer with explicit atomic overrun/underrun counters
 *
 * Strictly zero heap allocations, zero mutexes, zero syscalls on RT audio callbacks.
 * Enforces compile-time std::atomic<T>::is_always_lock_free on every RT atomic.
 */

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "se_spsc_ring.hpp"

namespace se {

enum class SampleFormat : uint32_t {
  kFloat32 = 0,
  kPcm16 = 1,
  kPcm24Packed = 2,
  kPcm32 = 3,
};

struct StereoFrame {
  float l;
  float r;
};

inline float clamp_sample(float v) noexcept {
  if (!std::isfinite(v)) return 0.0f;
  return std::max(-1.0f, std::min(1.0f, v));
}

/*
 * Converts interleaved capture buffer in arbitrary supported PCM/Float format
 * and channel count (1, 2, or multi-channel) into interleaved stereo float32.
 * Zero allocations; bounded O(frame_count * channels).
 */
inline void convert_to_stereo_float32(const uint8_t* src_bytes,
                                      uint32_t frame_count,
                                      uint32_t src_channels,
                                      SampleFormat fmt,
                                      float* dst_stereo) noexcept {
  if (!dst_stereo || frame_count == 0u) return;
  if (!src_bytes || src_channels == 0u) {
    std::memset(dst_stereo, 0, static_cast<size_t>(frame_count) * 2u * sizeof(float));
    return;
  }

  auto read_sample = [&](uint32_t frame_idx, uint32_t ch) -> float {
    const size_t sample_idx =
        static_cast<size_t>(frame_idx) * static_cast<size_t>(src_channels) + ch;
    switch (fmt) {
      case SampleFormat::kFloat32: {
        float v = 0.0f;
        std::memcpy(&v, src_bytes + sample_idx * sizeof(float), sizeof(float));
        return std::isfinite(v) ? v : 0.0f;
      }
      case SampleFormat::kPcm16: {
        int16_t s = 0;
        std::memcpy(&s, src_bytes + sample_idx * sizeof(int16_t), sizeof(int16_t));
        return static_cast<float>(s) / 32768.0f;
      }
      case SampleFormat::kPcm24Packed: {
        const uint8_t* p = src_bytes + sample_idx * 3u;
        int32_t s = static_cast<int32_t>(p[0]) |
                    (static_cast<int32_t>(p[1]) << 8) |
                    (static_cast<int32_t>(p[2]) << 16);
        if (s & 0x00800000) s |= ~0x00FFFFFF; /* Sign-extend 24-bit */
        return static_cast<float>(s) / 8388608.0f;
      }
      case SampleFormat::kPcm32: {
        int32_t s = 0;
        std::memcpy(&s, src_bytes + sample_idx * sizeof(int32_t), sizeof(int32_t));
        return static_cast<float>(static_cast<double>(s) / 2147483648.0);
      }
      default:
        return 0.0f;
    }
  };

  for (uint32_t f = 0; f < frame_count; ++f) {
    if (src_channels == 1u) {
      const float m = read_sample(f, 0u);
      dst_stereo[f * 2u + 0u] = m;
      dst_stereo[f * 2u + 1u] = m;
    } else {
      /* Preserve primary L/R stereo pair (ch 0 & 1) cleanly */
      dst_stereo[f * 2u + 0u] = read_sample(f, 0u);
      dst_stereo[f * 2u + 1u] = read_sample(f, 1u);
    }
  }
}

/*
 * Converts interleaved stereo float32 into target render buffer format & channel layout.
 * Extra channels beyond stereo (e.g., 5.1/7.1 devices) are zeroed safely so we
 * never leak uninitialized audio into surround channels.
 */
inline void convert_from_stereo_float32(const float* src_stereo,
                                        uint32_t frame_count,
                                        uint32_t dst_channels,
                                        SampleFormat fmt,
                                        uint8_t* dst_bytes) noexcept {
  if (!dst_bytes || frame_count == 0u || dst_channels == 0u) return;

  auto write_sample = [&](uint32_t frame_idx, uint32_t ch, float val) {
    const float c = clamp_sample(val);
    const size_t sample_idx =
        static_cast<size_t>(frame_idx) * static_cast<size_t>(dst_channels) + ch;
    switch (fmt) {
      case SampleFormat::kFloat32: {
        std::memcpy(dst_bytes + sample_idx * sizeof(float), &c, sizeof(float));
        break;
      }
      case SampleFormat::kPcm16: {
        const float scaled = std::max(-32768.0f, std::min(32767.0f, c * 32767.0f));
        const int16_t s = static_cast<int16_t>(std::lrintf(scaled));
        std::memcpy(dst_bytes + sample_idx * sizeof(int16_t), &s, sizeof(int16_t));
        break;
      }
      case SampleFormat::kPcm24Packed: {
        const double scaled = std::max(-8388608.0, std::min(8388607.0, static_cast<double>(c) * 8388607.0));
        const int32_t s = static_cast<int32_t>(std::llround(scaled));
        uint8_t* p = dst_bytes + sample_idx * 3u;
        p[0] = static_cast<uint8_t>(s & 0xFF);
        p[1] = static_cast<uint8_t>((s >> 8) & 0xFF);
        p[2] = static_cast<uint8_t>((s >> 16) & 0xFF);
        break;
      }
      case SampleFormat::kPcm32: {
        const double scaled = std::max(-2147483648.0, std::min(2147483647.0, static_cast<double>(c) * 2147483647.0));
        const int32_t s = static_cast<int32_t>(std::llround(scaled));
        std::memcpy(dst_bytes + sample_idx * sizeof(int32_t), &s, sizeof(int32_t));
        break;
      }
    }
  };

  for (uint32_t f = 0; f < frame_count; ++f) {
    const float l = src_stereo ? src_stereo[f * 2u + 0u] : 0.0f;
    const float r = src_stereo ? src_stereo[f * 2u + 1u] : 0.0f;
    if (dst_channels == 1u) {
      write_sample(f, 0u, 0.5f * (l + r));
    } else {
      write_sample(f, 0u, l);
      write_sample(f, 1u, r);
      for (uint32_t ch = 2u; ch < dst_channels; ++ch) {
        write_sample(f, ch, 0.0f);
      }
    }
  }
}

/*
 * Real-time stereo linear resampler with continuous phase across blocks.
 * Zero heap allocations; handles arbitrary sample-rate mismatches (e.g. 44.1 kHz <-> 48 kHz).
 */
class StereoLinearResampler {
 public:
  void configure(uint32_t input_rate_hz, uint32_t output_rate_hz) noexcept {
    in_rate_ = (input_rate_hz > 0u) ? input_rate_hz : 48000u;
    out_rate_ = (output_rate_hz > 0u) ? output_rate_hz : 48000u;
    step_ = static_cast<double>(in_rate_) / static_cast<double>(out_rate_);
    reset();
  }

  void reset() noexcept {
    phase_ = 0.0;
    prev_l_ = 0.0f;
    prev_r_ = 0.0f;
    has_prev_ = false;
  }

  bool is_passthrough() const noexcept { return in_rate_ == out_rate_; }

  /*
   * Resamples in_frames stereo float32 frames into dst_stereo (up to max_out_frames).
   * Returns exact number of output frames written.
   */
  uint32_t process(const float* in_stereo,
                   uint32_t in_frames,
                   float* out_stereo,
                   uint32_t max_out_frames) noexcept {
    if (!in_stereo || !out_stereo || in_frames == 0u || max_out_frames == 0u) return 0u;

    if (in_rate_ == out_rate_) {
      const uint32_t n = std::min(in_frames, max_out_frames);
      std::memcpy(out_stereo, in_stereo, static_cast<size_t>(n) * 2u * sizeof(float));
      prev_l_ = in_stereo[(n - 1u) * 2u + 0u];
      prev_r_ = in_stereo[(n - 1u) * 2u + 1u];
      has_prev_ = true;
      return n;
    }

    if (!has_prev_) {
      prev_l_ = in_stereo[0];
      prev_r_ = in_stereo[1];
      has_prev_ = true;
    }

    uint32_t produced = 0u;
    /* Virtual stream: index -1 is prev sample, indices [0 .. in_frames - 1] are in_stereo */
    while (produced < max_out_frames) {
      const int64_t idx0 = static_cast<int64_t>(std::floor(phase_));
      const int64_t idx1 = idx0 + 1;
      if (idx1 >= static_cast<int64_t>(in_frames)) break;

      const float frac = static_cast<float>(phase_ - static_cast<double>(idx0));
      const float l0 = (idx0 < 0) ? prev_l_ : in_stereo[static_cast<size_t>(idx0) * 2u + 0u];
      const float r0 = (idx0 < 0) ? prev_r_ : in_stereo[static_cast<size_t>(idx0) * 2u + 1u];
      const float l1 = in_stereo[static_cast<size_t>(idx1) * 2u + 0u];
      const float r1 = in_stereo[static_cast<size_t>(idx1) * 2u + 1u];

      out_stereo[produced * 2u + 0u] = l0 + frac * (l1 - l0);
      out_stereo[produced * 2u + 1u] = r0 + frac * (r1 - r0);
      ++produced;
      phase_ += step_;
    }

    phase_ -= static_cast<double>(in_frames);
    if (phase_ < -1.0) phase_ = -1.0;
    prev_l_ = in_stereo[(in_frames - 1u) * 2u + 0u];
    prev_r_ = in_stereo[(in_frames - 1u) * 2u + 1u];
    return produced;
  }

 private:
  uint32_t in_rate_ = 48000u;
  uint32_t out_rate_ = 48000u;
  double step_ = 1.0;
  double phase_ = 0.0;
  float prev_l_ = 0.0f;
  float prev_r_ = 0.0f;
  bool has_prev_ = false;
};

/*
 * Lock-free stereo bridge ring buffer connecting RT capture/DSP producer to
 * RT playback consumer. Tracks atomic overrun & underrun counts without blocking.
 */
template <size_t CapacityFrames = 16384>
class StereoStreamRing {
  static_assert(std::atomic<uint32_t>::is_always_lock_free,
                "StereoStreamRing counters must be always lock-free on target architecture");

 public:
  StereoStreamRing() : ring_(static_cast<uint32_t>(CapacityFrames)) {}

  void reset() noexcept {
    ring_.clear();
    overrun_events_.store(0u, std::memory_order_relaxed);
    dropped_frames_.store(0u, std::memory_order_relaxed);
    underrun_events_.store(0u, std::memory_order_relaxed);
    underrun_frames_.store(0u, std::memory_order_relaxed);
  }

  /* Producer (RT capture/DSP thread): non-blocking push; returns frames dropped if full. */
  uint32_t push_interleaved(const float* stereo_in, uint32_t frame_count) noexcept {
    if (!stereo_in || frame_count == 0u) return 0u;
    static_assert(sizeof(StereoFrame) == 2u * sizeof(float), "StereoFrame must match interleaved float[2]");
    const uint32_t written =
        ring_.push(reinterpret_cast<const StereoFrame*>(stereo_in), frame_count);
    const uint32_t dropped = frame_count - written;
    if (dropped > 0u) {
      overrun_events_.fetch_add(1u, std::memory_order_relaxed);
      dropped_frames_.fetch_add(dropped, std::memory_order_relaxed);
    }
    return dropped;
  }

  /* Consumer (RT render thread): non-blocking pop; zero-fills remainder on underrun. */
  uint32_t pop_interleaved(float* stereo_out, uint32_t frame_count) noexcept {
    if (!stereo_out || frame_count == 0u) return 0u;
    const uint32_t got =
        ring_.pop(reinterpret_cast<StereoFrame*>(stereo_out), frame_count);
    if (got < frame_count) {
      const uint32_t missing = frame_count - got;
      std::memset(stereo_out + static_cast<size_t>(got) * 2u, 0,
                  static_cast<size_t>(missing) * 2u * sizeof(float));
      underrun_events_.fetch_add(1u, std::memory_order_relaxed);
      underrun_frames_.fetch_add(missing, std::memory_order_relaxed);
    }
    return got;
  }

  uint32_t available_frames() const noexcept { return ring_.available_read(); }
  uint32_t overrun_events() const noexcept { return overrun_events_.load(std::memory_order_relaxed); }
  uint32_t dropped_frames() const noexcept { return dropped_frames_.load(std::memory_order_relaxed); }
  uint32_t underrun_events() const noexcept { return underrun_events_.load(std::memory_order_relaxed); }
  uint32_t underrun_frames() const noexcept { return underrun_frames_.load(std::memory_order_relaxed); }

 private:
  SpscRing<StereoFrame> ring_;
  std::atomic<uint32_t> overrun_events_{0u};
  std::atomic<uint32_t> dropped_frames_{0u};
  std::atomic<uint32_t> underrun_events_{0u};
  std::atomic<uint32_t> underrun_frames_{0u};
};

}  // namespace se

#endif /* SOUND_EQUILIBRIUM_STREAM_BRIDGE_HPP */
