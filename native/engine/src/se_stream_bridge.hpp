#ifndef SOUND_EQUILIBRIUM_STREAM_BRIDGE_HPP
#define SOUND_EQUILIBRIUM_STREAM_BRIDGE_HPP

/*
 * Portable Real-Time Stream Bridge Utilities (Phases 1, 2, 4):
 *   - Sample-format conversion (Float32, PCM16, packed PCM24, PCM32) + channel fold
 *   - Pull-based continuous stereo linear resampler with lock-free drift-adjusted ratio
 *   - Bounded, smoothed PI ring-occupancy clock-drift controller (+/-500 ppm clamp)
 *   - Wait-free SPSC stereo ring buffer (16,384 frames = 341.33 ms @ 48 kHz) with
 *     explicit atomic overrun/underrun/dropped-frame counters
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

static_assert(std::atomic<uint32_t>::is_always_lock_free,
              "se_stream_bridge requires lock-free std::atomic<uint32_t>");
static_assert(std::atomic<float>::is_always_lock_free,
              "se_stream_bridge requires lock-free std::atomic<float>");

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
      dst_stereo[f * 2u + 0u] = read_sample(f, 0u);
      dst_stereo[f * 2u + 1u] = read_sample(f, 1u);
    }
  }
}

/*
 * Converts interleaved stereo float32 into target render buffer format & channel layout.
 * Extra channels beyond stereo (e.g., 5.1/7.1 devices) are zeroed safely.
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
        const double scaled =
            std::max(-8388608.0, std::min(8388607.0, static_cast<double>(c) * 8388607.0));
        const int32_t s = static_cast<int32_t>(std::llround(scaled));
        uint8_t* p = dst_bytes + sample_idx * 3u;
        p[0] = static_cast<uint8_t>(s & 0xFF);
        p[1] = static_cast<uint8_t>((s >> 8) & 0xFF);
        p[2] = static_cast<uint8_t>((s >> 16) & 0xFF);
        break;
      }
      case SampleFormat::kPcm32: {
        const double scaled =
            std::max(-2147483648.0, std::min(2147483647.0, static_cast<double>(c) * 2147483647.0));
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
 * Lock-free stereo bridge ring buffer connecting RT capture/DSP producer to
 * RT playback consumer.
 * Default capacity: 16,384 stereo frames = 341.33 ms @ 48,000 Hz (371.52 ms @ 44,100 Hz).
 * Tracks atomic overrun & underrun counts without blocking.
 */
template <size_t CapacityFrames = 16384>
class StereoStreamRing {
 public:
  static constexpr uint32_t kCapacityFrames = static_cast<uint32_t>(CapacityFrames);

  StereoStreamRing() : ring_(kCapacityFrames) {}

  void reset() noexcept {
    ring_.clear();
    overrun_events_.store(0u, std::memory_order_relaxed);
    dropped_frames_.store(0u, std::memory_order_relaxed);
    underrun_events_.store(0u, std::memory_order_relaxed);
    underrun_frames_.store(0u, std::memory_order_relaxed);
  }

  uint32_t capacity_frames() const noexcept { return ring_.capacity(); }

  /* Producer (RT capture/DSP thread): non-blocking push; returns frames dropped if full. */
  uint32_t push_interleaved(const float* stereo_in, uint32_t frame_count) noexcept {
    if (!stereo_in || frame_count == 0u) return 0u;
    static_assert(sizeof(StereoFrame) == 2u * sizeof(float),
                  "StereoFrame must match interleaved float[2]");
    const uint32_t written =
        ring_.push(reinterpret_cast<const StereoFrame*>(stereo_in), frame_count);
    const uint32_t dropped = frame_count - written;
    if (dropped > 0u) {
      overrun_events_.fetch_add(1u, std::memory_order_relaxed);
      dropped_frames_.fetch_add(dropped, std::memory_order_relaxed);
    }
    return dropped;
  }

  /* Consumer (RT render thread): pops one frame without blocking; returns false on underrun. */
  bool pop_one(StereoFrame& out_frame) noexcept {
    if (ring_.pop(&out_frame, 1u) == 1u) return true;
    out_frame = StereoFrame{0.0f, 0.0f};
    return false;
  }

  /* Records an underrun event + missing frame count from RT pull consumer. */
  void record_underrun(uint32_t missing_frames) noexcept {
    if (missing_frames == 0u) return;
    underrun_events_.fetch_add(1u, std::memory_order_relaxed);
    underrun_frames_.fetch_add(missing_frames, std::memory_order_relaxed);
  }

  /* Consumer bulk pop; zero-fills remainder on underrun. */
  uint32_t pop_interleaved(float* stereo_out, uint32_t frame_count) noexcept {
    if (!stereo_out || frame_count == 0u) return 0u;
    const uint32_t got =
        ring_.pop(reinterpret_cast<StereoFrame*>(stereo_out), frame_count);
    if (got < frame_count) {
      const uint32_t missing = frame_count - got;
      std::memset(stereo_out + static_cast<size_t>(got) * 2u, 0,
                  static_cast<size_t>(missing) * 2u * sizeof(float));
      record_underrun(missing);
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

/*
 * Real-time push-side linear resampler (capture rate -> engine rate) with
 * continuous fractional phase across block boundaries and zero heap allocations.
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
 * Bounded, Smoothed PI Ring-Occupancy Clock-Drift Controller:
 *   - Compensates actual hardware oscillator drift between independent capture
 *     and playback devices (even when both report nominally equal 48,000 Hz).
 *   - Runs ONLY on a non-RT control tick (or lock-free pure-math update) using
 *     ring.available_frames() — NEVER calls blocking OS/COM/IAudioClock APIs
 *     from an RT audio callback.
 *   - Hard correction clamp: +/- kMaxCorrectionPpm (default +/-500 ppm = +/-0.05%,
 *     ~0.86 cents pitch change — imperceptible while covering real crystal drift).
 *   - Publishes drift correction to RT pull resampler via lock-free std::atomic<float>.
 */
class ClockDriftController {
 public:
  static constexpr float kDefaultMaxCorrectionPpm = 500.0f; /* +/- 0.05% hard clamp */
  static constexpr double kMaxSlewPpmPerSec = 150.0;        /* Smooth ramp; prevents pitch glitches */

  void configure(uint32_t engine_rate_hz,
                 uint32_t render_rate_hz,
                 uint32_t target_fill_frames,
                 float max_correction_ppm = kDefaultMaxCorrectionPpm) noexcept {
    engine_rate_hz_ = static_cast<double>(std::max<uint32_t>(8000u, engine_rate_hz));
    nominal_ratio_ = (render_rate_hz > 0u)
                         ? (engine_rate_hz_ / static_cast<double>(render_rate_hz))
                         : 1.0;
    target_fill_ = static_cast<double>(std::max<uint32_t>(128u, target_fill_frames));
    max_ppm_ = std::max(50.0f, std::min(2000.0f, max_correction_ppm));
    reset();
  }

  void reset() noexcept {
    smoothed_fill_ = target_fill_;
    integral_ppm_ = 0.0;
    slewed_ppm_ = 0.0;
    applied_ppm_.store(0.0f, std::memory_order_relaxed);
    effective_ratio_.store(static_cast<float>(nominal_ratio_), std::memory_order_release);
    last_observed_fill_.store(static_cast<uint32_t>(target_fill_), std::memory_order_relaxed);
    initialized_ = false;
  }

  /*
   * Non-RT periodic update (e.g. every dt_sec = 0.01 .. 0.02 s).
   * Pure arithmetic + atomic store; zero locks, zero device API calls.
   *
   * Plant model (normalized to milliseconds, sample-rate independent):
   *   d(err_ms)/dt = 1e-3 * (drift_ppm - applied_ppm)   [ms/s]
   * Overdamped PI (omega_n = 0.09 rad/s, zeta = 1.1):
   *   Kp_ms = 2 * zeta * omega_n / 1e-3 = 198.0 ppm/ms
   *   Ki_ms = (omega_n^2) / 1e-3        =   8.1 ppm/(ms * s)
   * Followed by +/-max_ppm_ clamp and +/-150 ppm/s slew-rate limiter.
   *
   * Sign convention:
   *   err_ms = (smoothed_fill - target_fill) * 1000 / engine_rate_hz
   *   Capture faster than render -> fill grows (err_ms > 0) -> consume faster (+ppm).
   *   Capture slower than render -> fill shrinks (err_ms < 0) -> consume slower (-ppm).
   */
  float update_from_occupancy(uint32_t current_fill_frames, double dt_sec) noexcept {
    last_observed_fill_.store(current_fill_frames, std::memory_order_relaxed);
    const double dt = std::max(0.001, std::min(0.25, dt_sec));
    const double fill = static_cast<double>(current_fill_frames);

    if (!initialized_) {
      smoothed_fill_ = fill;
      initialized_ = true;
    } else {
      /* 500 ms smoothing filter suppresses packetization / period jitter */
      const double alpha = 1.0 - std::exp(-dt / 0.500);
      smoothed_fill_ += alpha * (fill - smoothed_fill_);
    }

    const double err_ms = ((smoothed_fill_ - target_fill_) * 1000.0) / engine_rate_hz_;

    constexpr double kKpMs = 198.0;
    constexpr double kKiMs = 8.1;

    const double p_ppm = kKpMs * err_ms;
    const double lim = static_cast<double>(max_ppm_);

    /* Conditional integration anti-windup */
    const double next_i = integral_ppm_ + (kKiMs * err_ms * dt);
    const double raw_total = p_ppm + next_i;
    if ((raw_total > -lim && raw_total < lim) ||
        (raw_total >= lim && err_ms < 0.0) ||
        (raw_total <= -lim && err_ms > 0.0)) {
      integral_ppm_ = std::max(-lim, std::min(lim, next_i));
    }

    const double target_ppm = std::max(-lim, std::min(lim, p_ppm + integral_ppm_));

    /* Bounded slew rate prevents audible pitch jumps during OS scheduling spikes */
    const double max_step = kMaxSlewPpmPerSec * dt;
    const double delta = target_ppm - slewed_ppm_;
    if (delta > max_step) {
      slewed_ppm_ += max_step;
    } else if (delta < -max_step) {
      slewed_ppm_ -= max_step;
    } else {
      slewed_ppm_ = target_ppm;
    }
    slewed_ppm_ = std::max(-lim, std::min(lim, slewed_ppm_));

    const float ppm_f = static_cast<float>(slewed_ppm_);
    const double eff_ratio = nominal_ratio_ * (1.0 + slewed_ppm_ * 1e-6);

    applied_ppm_.store(ppm_f, std::memory_order_relaxed);
    effective_ratio_.store(static_cast<float>(eff_ratio), std::memory_order_release);
    return ppm_f;
  }

  /* Wait-free RT reader */
  double effective_ratio() const noexcept {
    return static_cast<double>(effective_ratio_.load(std::memory_order_acquire));
  }
  float applied_ppm() const noexcept { return applied_ppm_.load(std::memory_order_relaxed); }
  uint32_t last_observed_fill() const noexcept {
    return last_observed_fill_.load(std::memory_order_relaxed);
  }
  double target_fill_frames() const noexcept { return target_fill_; }
  float max_correction_ppm() const noexcept { return max_ppm_; }

 private:
  double engine_rate_hz_ = 48000.0;
  double nominal_ratio_ = 1.0;
  double target_fill_ = 1536.0;
  float max_ppm_ = kDefaultMaxCorrectionPpm;
  double smoothed_fill_ = 1536.0;
  double integral_ppm_ = 0.0;
  double slewed_ppm_ = 0.0;
  bool initialized_ = false;

  std::atomic<float> applied_ppm_{0.0f};
  std::atomic<float> effective_ratio_{1.0f};
  std::atomic<uint32_t> last_observed_fill_{0u};
};

/*
 * Pull-Based Continuous Stereo Resampler (RT Render Thread):
 *   - Reads frames on demand from StereoStreamRing using the lock-free
 *     effective_ratio published by ClockDriftController.
 *   - Maintains exact fractional phase in [0.0, 1.0) across blocks with ZERO
 *     discarded samples and ZERO heap allocations.
 *   - Handles BOTH nominal rate differences (e.g., 48 kHz -> 44.1 kHz) AND
 *     subtle independent-clock drift (e.g., 48,000 Hz vs 48,007 Hz) seamlessly.
 */
class StereoPullResampler {
 public:
  void reset() noexcept {
    phase_ = 0.0;
    s0_ = StereoFrame{0.0f, 0.0f};
    s1_ = StereoFrame{0.0f, 0.0f};
    primed_ = false;
  }

  template <size_t CapacityFrames>
  uint32_t pull_from_ring(StereoStreamRing<CapacityFrames>& ring,
                          double step_ratio,
                          float* out_stereo,
                          uint32_t out_frames) noexcept {
    if (!out_stereo || out_frames == 0u) return 0u;
    const double step = std::max(0.1, std::min(10.0, step_ratio));

    uint32_t underrun_count = 0u;

    if (!primed_) {
      if (!ring.pop_one(s0_) || !ring.pop_one(s1_)) {
        std::memset(out_stereo, 0, static_cast<size_t>(out_frames) * 2u * sizeof(float));
        ring.record_underrun(out_frames);
        return 0u;
      }
      phase_ = 0.0;
      primed_ = true;
    }

    for (uint32_t f = 0; f < out_frames; ++f) {
      while (phase_ >= 1.0) {
        s0_ = s1_;
        if (!ring.pop_one(s1_)) {
          s1_ = StereoFrame{0.0f, 0.0f};
          ++underrun_count;
          phase_ = 0.0;
          break;
        }
        phase_ -= 1.0;
      }

      const float frac = static_cast<float>(phase_);
      out_stereo[f * 2u + 0u] = s0_.l + frac * (s1_.l - s0_.l);
      out_stereo[f * 2u + 1u] = s0_.r + frac * (s1_.r - s0_.r);
      phase_ += step;
    }

    if (underrun_count > 0u) {
      ring.record_underrun(underrun_count);
    }
    return out_frames - underrun_count;
  }

 private:
  double phase_ = 0.0;
  StereoFrame s0_{0.0f, 0.0f};
  StereoFrame s1_{0.0f, 0.0f};
  bool primed_ = false;
};

}  // namespace se

#endif /* SOUND_EQUILIBRIUM_STREAM_BRIDGE_HPP */
