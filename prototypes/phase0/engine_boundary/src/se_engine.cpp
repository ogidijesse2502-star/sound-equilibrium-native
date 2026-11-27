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
 * Wait-free single-writer seqlock for POD structs.
 * Readers can either call try_read (wait-free, used on RT audio thread)
 * or read_blocking_free (bounded retry loop, used on non-RT threads).
 */
template <typename T>
class SeqLockBox {
 public:
  SeqLockBox() : seq_(0) { std::memset(&data_, 0, sizeof(T)); }

  void write(const T& value) {
    uint64_t s = seq_.load(std::memory_order_relaxed);
    seq_.store(s + 1, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_release);
    data_ = value;
    std::atomic_thread_fence(std::memory_order_release);
    seq_.store(s + 2, std::memory_order_release);
  }

  /* Wait-free read for real-time audio thread: never spins. */
  bool try_read(T& out) const {
    uint64_t s1 = seq_.load(std::memory_order_acquire);
    if ((s1 & 1u) != 0u) {
      return false;
    }
    T tmp = data_;
    std::atomic_thread_fence(std::memory_order_acquire);
    uint64_t s2 = seq_.load(std::memory_order_acquire);
    if (s1 != s2) {
      return false;
    }
    out = tmp;
    return true;
  }

  /* Bounded retry read for UI / telemetry threads. */
  bool read(T& out, int max_attempts = 16) const {
    for (int i = 0; i < max_attempts; ++i) {
      if (try_read(out)) {
        return true;
      }
    }
    return false;
  }

 private:
  std::atomic<uint64_t> seq_;
  T data_;
};

void sanitize_params(SeControlParams& p) {
  p.bypass = p.bypass ? 1u : 0u;
  p.input_trim_db = clampf(p.input_trim_db, -24.0f, 12.0f);
  p.output_trim_db = clampf(p.output_trim_db, -24.0f, 12.0f);
  p.balance_strength = clampf(p.balance_strength, 0.0f, 1.0f);
  p.max_boost_db = clampf(p.max_boost_db, 0.0f, 12.0f);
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

  /* Control plane (UI thread writes, RT thread wait-free reads) */
  std::mutex param_writer_mutex;
  SeqLockBox<SeControlParams> param_box;
  SeControlParams last_written_params{};

  /* Real-time thread private state (touched ONLY by RT callback) */
  SeControlParams rt_params{};
  float rt_env_rms = 0.0f;
  float rt_dynamic_gain_lin = 1.0f;
  float rt_limiter_gain_lin = 1.0f;
  float rt_input_trim_lin = 1.0f;
  float rt_output_trim_lin = 1.0f;
  uint64_t rt_sequence = 0;
  uint64_t rt_frames_processed = 0;
  uint32_t rt_xrun_count = 0;
  double rt_callback_max_us = 0.0;

  /* Telemetry plane (RT thread writes, UI/telemetry thread reads) */
  SeqLockBox<SeMeterSnapshot> meter_box;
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
    const uint32_t interval = std::max<uint32_t>(10u, engine->meter_interval_ms.load(std::memory_order_relaxed));
    std::this_thread::sleep_for(std::chrono::milliseconds(interval));

    SeMeterSnapshot snap{};
    if (engine->meter_box.read(snap) && snap.sequence != last_sent_seq) {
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
     * - 0..0.15 s: quiet speech-like level (-26 dBFS sine)
     * - 0.15..0.25 s: loud transient burst (+1 dBFS raw to test limiter)
     * - 0.25..0.35 s: near-silence (-70 dBFS floor to prove boost gate holds)
     * Repeats every 0.35 s.
     */
    for (uint32_t f = 0; f < frames; ++f) {
      const double cycle_sec = std::fmod(static_cast<double>(total_frames) / static_cast<double>(sr), 0.35);
      float amp = 0.05f; /* ~ -26 dBFS */
      if (cycle_sec >= 0.15 && cycle_sec < 0.25) {
        amp = 1.12f; /* transient above 0 dBFS to exercise limiter */
      } else if (cycle_sec >= 0.25) {
        amp = 0.0003f; /* ~ -70 dBFS noise floor */
      }
      const float sample_l = amp * static_cast<float>(std::sin(phase));
      const float sample_r = amp * static_cast<float>(std::sin(phase * 1.0));
      phase += phase_inc;
      if (phase >= 2.0 * static_cast<double>(kPi)) {
        phase -= 2.0 * static_cast<double>(kPi);
      }

      if (ch == 1) {
        in_buf[f] = sample_l;
      } else {
        in_buf[f * ch + 0] = sample_l;
        in_buf[f * ch + 1] = sample_r;
        for (uint32_t c = 2; c < ch; ++c) {
          in_buf[f * ch + c] = 0.0f;
        }
      }
      ++total_frames;
    }

    se_engine_process_block(engine, in_buf.data(), out_buf.data(), frames);

    next_wakeup += block_period;
    const auto now = std::chrono::steady_clock::now();
    if (now > next_wakeup + block_period) {
      engine->rt_xrun_count += 1;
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
  out_params->input_trim_db = 0.0f;
  out_params->output_trim_db = 0.0f;
  out_params->balance_strength = 0.45f; /* conservative Balanced starting strength */
  out_params->max_boost_db = 6.0f;      /* capped automatic upward boost */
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
  engine->param_box.write(defaults);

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
  engine->meter_box.write(initial);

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
  engine->param_box.write(copy);
  return SE_OK;
}

SE_API int32_t se_engine_get_params(const SeEngine* engine, SeControlParams* out_params) {
  if (!engine || !out_params) return SE_ERR_INVALID_ARG;
  if (!engine->param_box.read(*out_params)) {
    return SE_ERR_INTERNAL;
  }
  return SE_OK;
}

SE_API int32_t se_engine_read_meters(const SeEngine* engine, SeMeterSnapshot* out_meters) {
  if (!engine || !out_meters) return SE_ERR_INVALID_ARG;
  if (!engine->meter_box.read(*out_meters)) {
    return SE_ERR_INTERNAL;
  }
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

SE_API void se_engine_process_block(SeEngine* engine,
                                    const float* interleaved_in,
                                    float* interleaved_out,
                                    uint32_t frame_count) {
  if (!engine || !interleaved_in || !interleaved_out || frame_count == 0u) {
    return;
  }

  const auto t_start = std::chrono::steady_clock::now();

  /* Wait-free parameter fetch: never blocks the real-time audio thread. */
  SeControlParams latest{};
  if (engine->param_box.try_read(latest)) {
    engine->rt_params = latest;
  }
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
  } else {
    /*
     * Phase 0 minimal stereo-linked signal path proving real parameter control:
     * headroom trim -> gated bounded stereo-linked leveler -> peak safety limiter -> output trim.
     * Full 10-band EQ, compressor, and matched-loudness A/B are implemented in Phase 2.
     */
    const float target_in_trim = db_to_linear(p.input_trim_db);
    const float target_out_trim = db_to_linear(p.output_trim_db);
    const float ceiling_lin = db_to_linear(p.limiter_ceiling_db);

    /* Smoothing coefficients (one-pole per sample) */
    const float trim_alpha = 1.0f - std::exp(-1.0f / (0.010f * sr));       /* 10 ms */
    const float env_alpha = 1.0f - std::exp(-1.0f / (0.150f * sr));        /* 150 ms RMS follower */
    const float gain_atk_alpha = 1.0f - std::exp(-1.0f / (0.080f * sr));   /* 80 ms cut */
    const float gain_rel_alpha = 1.0f - std::exp(-1.0f / (0.400f * sr));   /* 400 ms slow boost */
    const float lim_rel_alpha = 1.0f - std::exp(-1.0f / (0.060f * sr));    /* 60 ms limiter release */

    /* Target reference -18 dBFS relative level; gate below -55 dBFS so silence never ramps up */
    constexpr float kTargetDb = -18.0f;
    constexpr float kNoiseGateDb = -55.0f;
    constexpr float kMaxCutDb = -12.0f;

    for (uint32_t f = 0; f < frame_count; ++f) {
      engine->rt_input_trim_lin += trim_alpha * (target_in_trim - engine->rt_input_trim_lin);
      engine->rt_output_trim_lin += trim_alpha * (target_out_trim - engine->rt_output_trim_lin);

      /* Measure raw input & linked stereo energy */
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

      /* Slow envelope follower */
      engine->rt_env_rms += env_alpha * (linked_sq - engine->rt_env_rms);
      const float env_db = linear_to_db(std::sqrt(std::max(0.0f, engine->rt_env_rms)));

      /* Bounded adaptive dynamic gain (held smoothly toward unity below noise gate) */
      float desired_gain_db = 0.0f;
      if (env_db > kNoiseGateDb && p.balance_strength > 0.0f) {
        desired_gain_db = (kTargetDb - env_db) * p.balance_strength;
        desired_gain_db = clampf(desired_gain_db, kMaxCutDb, p.max_boost_db);
      }
      const float desired_gain_lin = db_to_linear(desired_gain_db);
      const float g_alpha = (desired_gain_lin < engine->rt_dynamic_gain_lin)
                                ? gain_atk_alpha
                                : gain_rel_alpha;
      engine->rt_dynamic_gain_lin += g_alpha * (desired_gain_lin - engine->rt_dynamic_gain_lin);

      /* Compute stereo-linked peak after trim + leveler for safety limiter */
      float max_post_level = 0.0f;
      const float pre_lim_gain = engine->rt_input_trim_lin * engine->rt_dynamic_gain_lin;
      for (uint32_t c = 0; c < ch; ++c) {
        const float v = std::fabs(interleaved_in[f * ch + c] * pre_lim_gain);
        max_post_level = std::max(max_post_level, v);
      }

      float target_lim_gain = 1.0f;
      if (max_post_level > ceiling_lin) {
        target_lim_gain = ceiling_lin / max_post_level;
      }
      if (target_lim_gain < engine->rt_limiter_gain_lin) {
        engine->rt_limiter_gain_lin = target_lim_gain; /* instant peak catch */
      } else {
        engine->rt_limiter_gain_lin += lim_rel_alpha * (target_lim_gain - engine->rt_limiter_gain_lin);
      }

      /* Apply ONE identical stereo-linked scalar gain across all channels (preserves stereo image) */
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
  snap.xrun_count = engine->rt_xrun_count;
  snap.callback_last_us = elapsed_us;
  snap.callback_max_us = engine->rt_callback_max_us;
  snap.reported_latency_ms = engine->reported_latency_ms.load(std::memory_order_relaxed);

  engine->meter_box.write(snap);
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
