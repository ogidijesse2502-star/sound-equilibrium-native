#include "se_engine.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kMinDb = -120.0f;
constexpr float kMinLinear = 1e-6f;
constexpr float kClipThreshold = 0.9999f;

inline float clampf(float v, float lo, float hi) {
  return std::max(lo, std::min(hi, v));
}

inline float db_to_linear(float db) {
  return std::pow(10.0f, db / 20.0f);
}

inline float linear_to_db(float lin) {
  if (lin <= kMinLinear) {
    return kMinDb;
  }
  return 20.0f * std::log10(lin);
}

/*
 * Formally C++17 race-free, strictly wait-free, bounded O(1) Single-Producer /
 * Single-Consumer Triple Buffer.
 *
 * Invariant: At every instant, {write_idx_, shared_ & 0x03, read_idx_} is a
 * permutation of {0, 1, 2}.
 * - Producer exclusively owns slots_[write_idx_].
 * - Consumer exclusively owns slots_[read_idx_].
 * - Ownership transfers ONLY through shared_.exchange(..., memory_order_acq_rel),
 *   establishing formal C++17 happens-before edges with zero data races, zero
 *   spin loops, zero CAS retry loops, and zero locks.
 */
template <typename T>
class TripleBuffer {
 public:
  TripleBuffer() : shared_(1u), write_idx_(0u), read_idx_(2u) {
    std::memset(slots_, 0, sizeof(slots_));
  }

  explicit TripleBuffer(const T& initial) : shared_(1u), write_idx_(0u), read_idx_(2u) {
    slots_[0] = initial;
    slots_[1] = initial;
    slots_[2] = initial;
  }

  /* Wait-free O(1) single-producer publish (1 atomic exchange). */
  void publish(const T& value) {
    slots_[write_idx_] = value;
    const uint8_t prev =
        shared_.exchange(static_cast<uint8_t>(write_idx_ | kDirtyBit), std::memory_order_acq_rel);
    write_idx_ = static_cast<uint8_t>(prev & kIndexMask);
  }

  /* Wait-free O(1) single-consumer snapshot fetch (at most 1 atomic exchange). */
  const T& consume() {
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

void sanitize_params(SeControlParams& p) {
  p.bypass = p.bypass ? 1u : 0u;
  p.input_trim_db = clampf(p.input_trim_db, -24.0f, 12.0f);
  /* Post-limiter output trim is strictly attenuation-only so ceiling is invariant. */
  p.output_trim_db = clampf(p.output_trim_db, -24.0f, 0.0f);
  p.balance_strength = clampf(p.balance_strength, 0.0f, 1.0f);
  /* Both boost and cut limits are standardized as non-negative dB magnitudes. */
  p.max_boost_db = clampf(p.max_boost_db, 0.0f, 12.0f);
  p.max_cut_db = clampf(p.max_cut_db, 0.0f, 24.0f);
  p.noise_gate_floor_dbfs = clampf(p.noise_gate_floor_dbfs, -80.0f, -30.0f);
  p.limiter_ceiling_db = clampf(p.limiter_ceiling_db, -6.0f, -0.1f);
  for (uint32_t i = 0; i < SE_EQ_BAND_COUNT; ++i) {
    p.eq_band_gains_db[i] = clampf(p.eq_band_gains_db[i], -12.0f, 12.0f);
  }
}

}  // namespace

struct SeEngine {
  uint32_t sample_rate = 48000;
  uint32_t channels = 2;
  uint32_t block_frames = 128;

  /*
   * Control plane:
   * - Non-RT callers synchronize via param_writer_mutex (single producer to param_tb).
   * - RT audio thread is the sole consumer of param_tb (strictly wait-free O(1)).
   */
  mutable std::mutex param_writer_mutex;
  TripleBuffer<SeControlParams> param_tb;
  SeControlParams last_written_params{};

  /* Real-time thread private state (accessed ONLY by RT audio callback thread) */
  SeControlParams rt_params{};
  float rt_fast_env_sq = 0.0f;    /* 20 ms fast activity/gate detector */
  float rt_slow_env_sq = 0.0f;    /* 300 ms slow program-level tracker (frozen when gated) */
  float rt_dynamic_gain_lin = 1.0f;
  float rt_limiter_gain_lin = 1.0f;
  float rt_input_trim_lin = 1.0f;
  float rt_output_trim_lin = 1.0f;
  bool rt_gate_open = false;
  uint32_t rt_gate_hold_samples = 0;
  uint64_t rt_sequence = 0;
  uint64_t rt_frames_processed = 0;
  double rt_callback_max_us = 0.0;

  /*
   * Telemetry plane:
   * - RT audio thread is the sole producer of meter_tb (strictly wait-free O(1)).
   * - Non-RT readers (telemetry thread + se_engine_read_meters) synchronize via
   *   meter_reader_mutex so meter_tb remains strictly single-consumer.
   * - RT thread NEVER touches meter_reader_mutex.
   */
  mutable std::mutex meter_reader_mutex;
  mutable TripleBuffer<SeMeterSnapshot> meter_tb;
  std::atomic<uint32_t> xrun_count{0};
  std::atomic<double> reported_latency_ms{0.0};

  /* Non-RT telemetry callback thread (models dart:ffi NativeCallable.listener) */
  std::mutex telemetry_mutex;
  SeMeterCallback meter_cb = nullptr;
  void* meter_cb_user_data = nullptr;
  std::atomic<uint32_t> meter_interval_ms{33};
  std::atomic<bool> telemetry_running{false};
  std::thread telemetry_thread;

  /* Phase 0 simulated RT driver thread */
  std::atomic<bool> sim_rt_running{false};
  std::thread sim_rt_thread;
};

static void telemetry_thread_loop(SeEngine* engine) {
  uint64_t last_sent_seq = 0;
  while (engine->telemetry_running.load(std::memory_order_acquire)) {
    const uint32_t interval =
        std::max<uint32_t>(10u, engine->meter_interval_ms.load(std::memory_order_relaxed));
    std::this_thread::sleep_for(std::chrono::milliseconds(interval));

    SeMeterSnapshot snap{};
    {
      std::lock_guard<std::mutex> lock(engine->meter_reader_mutex);
      snap = engine->meter_tb.consume();
    }
    if (snap.sequence != last_sent_seq) {
      SeMeterCallback cb = nullptr;
      void* ud = nullptr;
      {
        std::lock_guard<std::mutex> lock(engine->telemetry_mutex);
        cb = engine->meter_cb;
        ud = engine->meter_cb_user_data;
      }
      if (cb != nullptr) {
        cb(&snap, ud);
        last_sent_seq = snap.sequence;
      }
    }
  }
}

static void sim_rt_thread_loop(SeEngine* engine) {
  const uint32_t sr = engine->sample_rate;
  const uint32_t ch = engine->channels;
  const uint32_t frames = engine->block_frames;

  /* Pre-allocated outside the real-time loop: zero allocations during processing. */
  std::vector<float> in_buf(static_cast<size_t>(frames) * ch, 0.0f);
  std::vector<float> out_buf(static_cast<size_t>(frames) * ch, 0.0f);

  const auto block_period = std::chrono::microseconds(
      static_cast<int64_t>((1000000.0 * static_cast<double>(frames)) / static_cast<double>(sr)));
  auto next_wakeup = std::chrono::steady_clock::now();

  double phase = 0.0;
  const double phase_inc = (2.0 * static_cast<double>(kPi) * 440.0) / static_cast<double>(sr);
  uint64_t total_frames = 0;

  while (engine->sim_rt_running.load(std::memory_order_acquire)) {
    /*
     * Deterministic stereo test signal:
     * - 0.00..0.15 s: quiet speech-like level (-26 dBFS sine)
     * - 0.15..0.25 s: loud transient burst (+1 dBFS raw to test limiter)
     * - 0.25..0.35 s: near-silence (-70 dBFS floor to prove gate hold/decay)
     * Repeats every 0.35 s.
     */
    for (uint32_t f = 0; f < frames; ++f) {
      const double cycle_sec =
          std::fmod(static_cast<double>(total_frames) / static_cast<double>(sr), 0.35);
      float amp = 0.05f; /* ~ -26 dBFS */
      if (cycle_sec >= 0.15 && cycle_sec < 0.25) {
        amp = 1.12f; /* transient above 0 dBFS */
      } else if (cycle_sec >= 0.25) {
        amp = 0.0003f; /* ~ -70 dBFS floor */
      }
      const float sample = amp * static_cast<float>(std::sin(phase));
      phase += phase_inc;
      if (phase >= 2.0 * static_cast<double>(kPi)) {
        phase -= 2.0 * static_cast<double>(kPi);
      }

      if (ch == 1u) {
        in_buf[f] = sample;
      } else {
        in_buf[f * ch + 0] = sample;
        in_buf[f * ch + 1] = sample;
        for (uint32_t c = 2u; c < ch; ++c) {
          in_buf[f * ch + c] = 0.0f;
        }
      }
      ++total_frames;
    }

    se_engine_process_block(engine, in_buf.data(), out_buf.data(), frames);

    next_wakeup += block_period;
    const auto now = std::chrono::steady_clock::now();
    /* Xrun definition for simulated Linux RT loop: missed deadline by > 1 full block period. */
    if (now > next_wakeup + block_period) {
      engine->xrun_count.fetch_add(1u, std::memory_order_relaxed);
      next_wakeup = now;
    } else {
      std::this_thread::sleep_until(next_wakeup);
    }
  }
}

extern "C" {

SE_API uint32_t se_engine_abi_version(void) {
  return SE_ENGINE_ABI_VERSION;
}

SE_API void se_engine_default_params(SeControlParams* out_params) {
  if (!out_params) return;
  std::memset(out_params, 0, sizeof(SeControlParams));
  out_params->bypass = 0u;
  out_params->input_trim_db = -1.0f;           /* Conservative pre-EQ headroom */
  out_params->output_trim_db = 0.0f;           /* Post-limiter attenuation only (<= 0 dB) */
  out_params->balance_strength = 0.45f;        /* Conservative Balanced default */
  out_params->max_boost_db = 6.0f;             /* Non-negative magnitude (+6 dB max boost) */
  out_params->max_cut_db = 12.0f;              /* Non-negative magnitude (12 dB max cut) */
  out_params->noise_gate_floor_dbfs = -50.0f;  /* Configurable floor with 3 dB hysteresis */
  out_params->limiter_ceiling_db = -1.0f;
}

SE_API SeEngine* se_engine_create(uint32_t sample_rate,
                                  uint32_t channels,
                                  uint32_t block_frames) {
  if (sample_rate < 8000u || sample_rate > 192000u ||
      channels < 1u || channels > 8u ||
      block_frames < 16u || block_frames > 4096u) {
    return nullptr;
  }

  auto* engine = new SeEngine();
  engine->sample_rate = sample_rate;
  engine->channels = channels;
  engine->block_frames = block_frames;

  SeControlParams defaults{};
  se_engine_default_params(&defaults);
  engine->last_written_params = defaults;
  engine->rt_params = defaults;
  engine->rt_input_trim_lin = db_to_linear(defaults.input_trim_db);
  engine->rt_output_trim_lin = db_to_linear(defaults.output_trim_db);
  engine->param_tb.publish(defaults);
  (void)engine->param_tb.consume(); /* Prime consumer slot before any RT thread starts */

  SeMeterSnapshot initial{};
  initial.input_peak_dbfs_l = kMinDb;
  initial.input_peak_dbfs_r = kMinDb;
  initial.output_peak_dbfs_l = kMinDb;
  initial.output_peak_dbfs_r = kMinDb;
  initial.input_rms_dbfs = kMinDb;
  initial.output_rms_dbfs = kMinDb;
  initial.reported_latency_ms =
      (1000.0 * static_cast<double>(block_frames)) / static_cast<double>(sample_rate);
  engine->reported_latency_ms.store(initial.reported_latency_ms, std::memory_order_relaxed);
  engine->meter_tb.publish(initial);
  (void)engine->meter_tb.consume(); /* Prime reader slot */

  return engine;
}

SE_API void se_engine_destroy(SeEngine* engine) {
  if (!engine) return;
  se_engine_stop_simulated_rt(engine);

  if (engine->telemetry_running.exchange(false, std::memory_order_acq_rel)) {
    if (engine->telemetry_thread.joinable()) {
      engine->telemetry_thread.join();
    }
  }
  delete engine;
}

SE_API int32_t se_engine_set_params(SeEngine* engine, const SeControlParams* params) {
  if (!engine || !params) return SE_ERR_INVALID_ARG;
  SeControlParams copy = *params;
  sanitize_params(copy);

  std::lock_guard<std::mutex> lock(engine->param_writer_mutex);
  engine->last_written_params = copy;
  engine->param_tb.publish(copy);
  return SE_OK;
}

SE_API int32_t se_engine_get_params(const SeEngine* engine, SeControlParams* out_params) {
  if (!engine || !out_params) return SE_ERR_INVALID_ARG;
  std::lock_guard<std::mutex> lock(engine->param_writer_mutex);
  *out_params = engine->last_written_params;
  return SE_OK;
}

SE_API int32_t se_engine_read_meters(const SeEngine* engine, SeMeterSnapshot* out_meters) {
  if (!engine || !out_meters) return SE_ERR_INVALID_ARG;
  std::lock_guard<std::mutex> lock(engine->meter_reader_mutex);
  *out_meters = engine->meter_tb.consume();
  return SE_OK;
}

SE_API int32_t se_engine_set_meter_callback(SeEngine* engine,
                                            SeMeterCallback cb,
                                            void* user_data,
                                            uint32_t interval_ms) {
  if (!engine) return SE_ERR_INVALID_ARG;
  if (interval_ms < 10u) interval_ms = 10u;
  if (interval_ms > 1000u) interval_ms = 1000u;

  {
    std::lock_guard<std::mutex> lock(engine->telemetry_mutex);
    engine->meter_cb = cb;
    engine->meter_cb_user_data = user_data;
  }
  engine->meter_interval_ms.store(interval_ms, std::memory_order_relaxed);

  if (cb != nullptr) {
    if (!engine->telemetry_running.exchange(true, std::memory_order_acq_rel)) {
      engine->telemetry_thread = std::thread(telemetry_thread_loop, engine);
    }
  } else {
    if (engine->telemetry_running.exchange(false, std::memory_order_acq_rel)) {
      if (engine->telemetry_thread.joinable()) {
        engine->telemetry_thread.join();
      }
    }
  }
  return SE_OK;
}

SE_API void se_engine_set_reported_latency_ms(SeEngine* engine, double latency_ms) {
  if (!engine) return;
  engine->reported_latency_ms.store(std::max(0.0, latency_ms), std::memory_order_relaxed);
}

SE_API void se_engine_report_xrun(SeEngine* engine) {
  if (!engine) return;
  engine->xrun_count.fetch_add(1u, std::memory_order_relaxed);
}

SE_API void se_engine_process_block(SeEngine* engine,
                                    const float* interleaved_in,
                                    float* interleaved_out,
                                    uint32_t frame_count) {
  if (!engine || !interleaved_in || !interleaved_out || frame_count == 0u) {
    return;
  }

  const auto t_start = std::chrono::steady_clock::now();

  /* Strictly wait-free bounded O(1) parameter fetch via TripleBuffer. */
  engine->rt_params = engine->param_tb.consume();
  const SeControlParams& p = engine->rt_params;
  const uint32_t ch = engine->channels;
  const float sr = static_cast<float>(engine->sample_rate);

  float in_peak_l = 0.0f;
  float in_peak_r = 0.0f;
  float out_peak_l = 0.0f;
  float out_peak_r = 0.0f;
  double in_sq_sum = 0.0;
  double out_sq_sum = 0.0;
  uint32_t in_clip = 0u;
  uint32_t out_clip = 0u;
  uint32_t gate_active_flag = 0u;

  if (p.bypass != 0u) {
    /* Unity bypass: bit-exact copy of input to output. */
    for (uint32_t f = 0; f < frame_count; ++f) {
      for (uint32_t c = 0; c < ch; ++c) {
        const float s = interleaved_in[f * ch + c];
        interleaved_out[f * ch + c] = s;
        const float a = std::fabs(s);
        if (a >= kClipThreshold) {
          in_clip = 1u;
          out_clip = 1u;
        }
        if (c == 0u) {
          in_peak_l = std::max(in_peak_l, a);
          out_peak_l = in_peak_l;
        } else if (c == 1u) {
          in_peak_r = std::max(in_peak_r, a);
          out_peak_r = in_peak_r;
        }
        in_sq_sum += static_cast<double>(s) * static_cast<double>(s);
      }
    }
    out_sq_sum = in_sq_sum;
    engine->rt_dynamic_gain_lin = 1.0f;
    engine->rt_limiter_gain_lin = 1.0f;
    engine->rt_gate_open = false;
    engine->rt_gate_hold_samples = 0;
  } else {
    /*
     * Signal order invariant:
     *   Input -> Pre-EQ Headroom Trim -> [10-Band EQ in Phase 2]
     *         -> Bounded Stereo-Linked Adaptive Leveler (with hysteresis + hold + slow unity return)
     *         -> [Compressor in Phase 2]
     *         -> Final Safety Limiter (catches peaks after ALL gain-adding stages)
     *         -> Attenuation-Only Output Trim (<= 0.0 dB; cannot exceed ceiling)
     */
    const float target_in_trim = db_to_linear(p.input_trim_db);
    const float target_out_trim = db_to_linear(p.output_trim_db); /* <= 1.0 */
    const float ceiling_lin = db_to_linear(p.limiter_ceiling_db);

    const float trim_alpha = 1.0f - std::exp(-1.0f / (0.010f * sr));           /* 10 ms */
    const float fast_env_alpha = 1.0f - std::exp(-1.0f / (0.015f * sr));       /* 15 ms fast gate detector */
    const float slow_env_alpha = 1.0f - std::exp(-1.0f / (0.300f * sr));       /* 300 ms slow leveler tracker */
    const float gain_atk_alpha = 1.0f - std::exp(-1.0f / (0.080f * sr));       /* 80 ms cut */
    const float gain_rel_alpha = 1.0f - std::exp(-1.0f / (0.400f * sr));       /* 400 ms boost */
    const float gate_return_alpha = 1.0f - std::exp(-1.0f / (1.500f * sr));    /* 1500 ms smooth return to 0 dB */
    const float lim_rel_alpha = 1.0f - std::exp(-1.0f / (0.060f * sr));        /* 60 ms limiter release */
    const uint32_t hold_limit_samples = static_cast<uint32_t>(0.250f * sr);    /* 250 ms freeze hold */

    constexpr float kTargetDb = -18.0f;
    constexpr float kGateHysteresisDb = 3.0f;
    const float gate_open_db = p.noise_gate_floor_dbfs;
    const float gate_close_db = p.noise_gate_floor_dbfs - kGateHysteresisDb;

    for (uint32_t f = 0; f < frame_count; ++f) {
      engine->rt_input_trim_lin += trim_alpha * (target_in_trim - engine->rt_input_trim_lin);
      engine->rt_output_trim_lin += trim_alpha * (target_out_trim - engine->rt_output_trim_lin);

      /* Measure raw input & stereo-linked energy after headroom trim */
      float linked_sq = 0.0f;
      for (uint32_t c = 0; c < ch; ++c) {
        const float raw = interleaved_in[f * ch + c];
        const float a = std::fabs(raw);
        if (a >= kClipThreshold) in_clip = 1u;
        if (c == 0u) in_peak_l = std::max(in_peak_l, a);
        else if (c == 1u) in_peak_r = std::max(in_peak_r, a);
        in_sq_sum += static_cast<double>(raw) * static_cast<double>(raw);

        const float trimmed = raw * engine->rt_input_trim_lin;
        linked_sq += trimmed * trimmed;
      }
      linked_sq /= static_cast<float>(ch);

      /* Fast activity detector prevents upward pumping during sudden drops to silence */
      engine->rt_fast_env_sq += fast_env_alpha * (linked_sq - engine->rt_fast_env_sq);
      const float fast_db = linear_to_db(std::sqrt(std::max(0.0f, engine->rt_fast_env_sq)));

      /* Configurable silence/noise-floor gate with 3 dB hysteresis */
      if (engine->rt_gate_open) {
        if (fast_db < gate_close_db) {
          engine->rt_gate_open = false;
          engine->rt_gate_hold_samples = hold_limit_samples;
        }
      } else {
        if (fast_db >= gate_open_db) {
          engine->rt_gate_open = true;
          engine->rt_gate_hold_samples = 0u;
          /* Seed slow tracker if uninitialized so first active block tracks smoothly */
          if (engine->rt_slow_env_sq <= kMinLinear * kMinLinear) {
            engine->rt_slow_env_sq = engine->rt_fast_env_sq;
          }
        }
      }

      if (engine->rt_gate_open && p.balance_strength > 0.0f) {
        /* Update slow program-level tracker ONLY while activity gate is open */
        engine->rt_slow_env_sq += slow_env_alpha * (linked_sq - engine->rt_slow_env_sq);
        const float slow_db = linear_to_db(std::sqrt(std::max(0.0f, engine->rt_slow_env_sq)));

        /* Active bounded leveler: max_cut_db and max_boost_db are non-negative magnitudes */
        float desired_gain_db = (kTargetDb - slow_db) * p.balance_strength;
        desired_gain_db = clampf(desired_gain_db, -p.max_cut_db, p.max_boost_db);
        const float desired_gain_lin = db_to_linear(desired_gain_db);
        const float g_alpha = (desired_gain_lin < engine->rt_dynamic_gain_lin)
                                  ? gain_atk_alpha
                                  : gain_rel_alpha;
        engine->rt_dynamic_gain_lin += g_alpha * (desired_gain_lin - engine->rt_dynamic_gain_lin);
      } else {
        /* Safe silence behavior: freeze slow tracker & gain during hold, then decay smoothly to unity */
        gate_active_flag = 1u;
        if (engine->rt_gate_hold_samples > 0u) {
          engine->rt_gate_hold_samples -= 1u;
        } else {
          engine->rt_dynamic_gain_lin += gate_return_alpha * (1.0f - engine->rt_dynamic_gain_lin);
        }
      }

      /* Final Safety Limiter AFTER all gain-adding stages */
      const float pre_lim_gain = engine->rt_input_trim_lin * engine->rt_dynamic_gain_lin;
      float max_post_gain = 0.0f;
      for (uint32_t c = 0; c < ch; ++c) {
        const float v = std::fabs(interleaved_in[f * ch + c] * pre_lim_gain);
        max_post_gain = std::max(max_post_gain, v);
      }

      float target_lim_gain = 1.0f;
      if (max_post_gain > ceiling_lin) {
        target_lim_gain = ceiling_lin / max_post_gain;
      }
      if (target_lim_gain < engine->rt_limiter_gain_lin) {
        engine->rt_limiter_gain_lin = target_lim_gain; /* Instant peak catch */
      } else {
        engine->rt_limiter_gain_lin += lim_rel_alpha * (target_lim_gain - engine->rt_limiter_gain_lin);
      }

      /* Single stereo-linked scalar applied identically to all channels; output_trim <= 1.0 */
      const float total_gain = pre_lim_gain * engine->rt_limiter_gain_lin * engine->rt_output_trim_lin;
      for (uint32_t c = 0; c < ch; ++c) {
        const float y = interleaved_in[f * ch + c] * total_gain;
        interleaved_out[f * ch + c] = y;
        const float ay = std::fabs(y);
        if (ay >= kClipThreshold) out_clip = 1u;
        if (c == 0u) out_peak_l = std::max(out_peak_l, ay);
        else if (c == 1u) out_peak_r = std::max(out_peak_r, ay);
        out_sq_sum += static_cast<double>(y) * static_cast<double>(y);
      }
    }
  }

  const auto t_end = std::chrono::steady_clock::now();
  const double elapsed_us =
      std::chrono::duration<double, std::micro>(t_end - t_start).count();

  engine->rt_sequence += 1u;
  engine->rt_frames_processed += frame_count;
  if (elapsed_us > engine->rt_callback_max_us) {
    engine->rt_callback_max_us = elapsed_us;
  }

  const double denom = static_cast<double>(frame_count) * static_cast<double>(ch);
  SeMeterSnapshot snap{};
  snap.sequence = engine->rt_sequence;
  snap.frames_processed = engine->rt_frames_processed;
  snap.input_peak_dbfs_l = linear_to_db(in_peak_l);
  snap.input_peak_dbfs_r = (ch > 1u) ? linear_to_db(in_peak_r) : snap.input_peak_dbfs_l;
  snap.output_peak_dbfs_l = linear_to_db(out_peak_l);
  snap.output_peak_dbfs_r = (ch > 1u) ? linear_to_db(out_peak_r) : snap.output_peak_dbfs_l;
  snap.input_rms_dbfs = linear_to_db(static_cast<float>(std::sqrt(in_sq_sum / denom)));
  snap.output_rms_dbfs = linear_to_db(static_cast<float>(std::sqrt(out_sq_sum / denom)));
  snap.applied_dynamic_gain_db = linear_to_db(engine->rt_dynamic_gain_lin);
  snap.limiter_gain_reduction_db = linear_to_db(engine->rt_limiter_gain_lin);
  snap.input_clipped = in_clip;
  snap.output_clipped = out_clip;
  snap.bypassed = p.bypass;
  snap.gate_active = gate_active_flag;
  snap.xrun_count = engine->xrun_count.load(std::memory_order_relaxed);
  snap.callback_last_us = elapsed_us;
  snap.callback_max_us = engine->rt_callback_max_us;
  snap.reported_latency_ms = engine->reported_latency_ms.load(std::memory_order_relaxed);

  /* Strictly wait-free O(1) publish (never locks, never retries). */
  engine->meter_tb.publish(snap);
}

SE_API int32_t se_engine_start_simulated_rt(SeEngine* engine) {
  if (!engine) return SE_ERR_INVALID_ARG;
  if (engine->sim_rt_running.exchange(true, std::memory_order_acq_rel)) {
    return SE_ERR_INVALID_STATE;
  }
  engine->sim_rt_thread = std::thread(sim_rt_thread_loop, engine);
  return SE_OK;
}

SE_API int32_t se_engine_stop_simulated_rt(SeEngine* engine) {
  if (!engine) return SE_ERR_INVALID_ARG;
  if (!engine->sim_rt_running.exchange(false, std::memory_order_acq_rel)) {
    return SE_OK;
  }
  if (engine->sim_rt_thread.joinable()) {
    engine->sim_rt_thread.join();
  }
  return SE_OK;
}

}  // extern "C"
