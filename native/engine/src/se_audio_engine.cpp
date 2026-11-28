#include "se_audio_engine.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "se_biquad_eq.hpp"
#include "se_dynamics.hpp"
#include "se_fft.hpp"
#include "se_spsc_ring.hpp"
#include "se_triple_buffer.hpp"
#include "se_wav_recorder.hpp"

namespace {

constexpr float kClipThreshold = 0.9999f;

void sanitize_config(SeDspConfig& c) noexcept {
  c.bypass = c.bypass ? 1u : 0u;
  if (c.ab_mode > SE_AB_DRY_RAW) c.ab_mode = SE_AB_PROCESSED;
  c.headroom_trim_db = se::clampf(c.headroom_trim_db, -24.0f, 12.0f);
  /* Pre-limiter output trim is strictly attenuation-only in [-24.0, 0.0] dB. */
  c.output_trim_db = se::clampf(c.output_trim_db, -24.0f, 0.0f);

  c.eq_enabled = c.eq_enabled ? 1u : 0u;
  for (uint32_t b = 0; b < SE_EQ_BAND_COUNT; ++b) {
    c.eq_band_gains_db[b] = se::clampf(c.eq_band_gains_db[b], -12.0f, 12.0f);
  }

  c.leveler_enabled = c.leveler_enabled ? 1u : 0u;
  c.balance_strength = se::clampf(c.balance_strength, 0.0f, 1.0f);
  c.max_boost_db = se::clampf(c.max_boost_db, 0.0f, 12.0f);
  c.max_cut_db = se::clampf(c.max_cut_db, 0.0f, 24.0f);
  c.noise_gate_floor_dbfs = se::clampf(c.noise_gate_floor_dbfs, -80.0f, -30.0f);
  c.leveler_attack_ms = se::clampf(c.leveler_attack_ms, 20.0f, 500.0f);
  c.leveler_release_ms = se::clampf(c.leveler_release_ms, 100.0f, 2000.0f);

  c.comp_enabled = c.comp_enabled ? 1u : 0u;
  c.comp_threshold_dbfs = se::clampf(c.comp_threshold_dbfs, -36.0f, 0.0f);
  c.comp_ratio = se::clampf(c.comp_ratio, 1.0f, 10.0f);
  c.comp_knee_db = se::clampf(c.comp_knee_db, 0.0f, 12.0f);
  c.comp_attack_ms = se::clampf(c.comp_attack_ms, 1.0f, 100.0f);
  c.comp_release_ms = se::clampf(c.comp_release_ms, 20.0f, 1000.0f);

  c.limiter_enabled = c.limiter_enabled ? 1u : 0u;
  c.limiter_ceiling_dbfs = se::clampf(c.limiter_ceiling_dbfs, -6.0f, -0.1f);
  c.limiter_release_ms = se::clampf(c.limiter_release_ms, 10.0f, 500.0f);
}

}  // namespace

struct SeAudioEngine {
  uint32_t sample_rate = 48000u;
  uint32_t channels = 2u;
  uint32_t block_frames = 128u;

  /* Control plane (UI writers serialize via config_writer_mutex; RT consumes wait-free) */
  mutable std::mutex config_writer_mutex;
  se::TripleBuffer<SeDspConfig> config_tb;
  SeDspConfig last_written_cfg{};

  /* RT-exclusive DSP state (touched ONLY inside se_audio_engine_process_block) */
  SeDspConfig rt_cfg{};
  se::TenBandBiquadEq rt_eq;
  se::DynamicsChain rt_dyn;
  float rt_headroom_lin = 1.0f;
  float rt_out_trim_lin = 1.0f;
  uint64_t rt_sequence = 0u;
  uint64_t rt_frames_processed = 0u;
  double rt_callback_max_us = 0.0;
  /* Pre-allocated RT scratch buffer for processed tap (before A/B switch) */
  std::vector<float> rt_wet_scratch;
  std::vector<float> rt_mono_scratch;

  /* Telemetry plane (RT publishes wait-free; non-RT readers serialize via meter_reader_mutex) */
  mutable std::mutex meter_reader_mutex;
  mutable se::TripleBuffer<SeMeterFrame> meter_tb;
  std::atomic<uint32_t> xrun_count{0u};
  std::atomic<float> reported_latency_ms{0.0f};

  /* Room Analyzer FFT mono tap (RT pushes wait-free; UI reads off-RT) */
  se::SpscRing<float> analyzer_ring;
  std::mutex analyzer_reader_mutex;
  std::vector<float> analyzer_window_buf;

  /* Phase 4 non-blocking WAV recorder */
  se::WavRecorder recorder;

  /* Non-RT telemetry emitter thread (drives dart:ffi NativeCallable.listener) */
  std::mutex telemetry_mutex;
  SeMeterFrameCallback meter_cb = nullptr;
  void* meter_cb_user_data = nullptr;
  std::atomic<uint32_t> meter_interval_ms{33u};
  std::atomic<bool> telemetry_running{false};
  std::thread telemetry_thread;

  /* Built-in test-signal driver thread */
  std::atomic<bool> test_sig_running{false};
  std::thread test_sig_thread;

  SeAudioEngine(uint32_t sr, uint32_t ch, uint32_t blk)
      : sample_rate(sr),
        channels(ch),
        block_frames(blk),
        rt_wet_scratch(static_cast<size_t>(std::max<uint32_t>(blk, 4096u)) * ch, 0.0f),
        rt_mono_scratch(std::max<uint32_t>(blk, 4096u), 0.0f),
        analyzer_ring(16384u),
        analyzer_window_buf(se::RoomAnalyzerFft::kFftSize, 0.0f),
        recorder(sr, ch) {}
};

static void telemetry_loop(SeAudioEngine* eng) {
  uint64_t last_seq = 0u;
  while (eng->telemetry_running.load(std::memory_order_acquire)) {
    const uint32_t interval =
        std::max<uint32_t>(10u, eng->meter_interval_ms.load(std::memory_order_relaxed));
    std::this_thread::sleep_for(std::chrono::milliseconds(interval));

    SeMeterFrame snap{};
    {
      std::lock_guard<std::mutex> lock(eng->meter_reader_mutex);
      snap = eng->meter_tb.consume();
    }
    if (snap.sequence != last_seq) {
      SeMeterFrameCallback cb = nullptr;
      void* ud = nullptr;
      {
        std::lock_guard<std::mutex> lock(eng->telemetry_mutex);
        cb = eng->meter_cb;
        ud = eng->meter_cb_user_data;
      }
      if (cb) {
        cb(&snap, ud);
        last_seq = snap.sequence;
      }
    }
  }
}

static void test_signal_loop(SeAudioEngine* eng) {
  const uint32_t sr = eng->sample_rate;
  const uint32_t ch = eng->channels;
  const uint32_t frames = eng->block_frames;

  std::vector<float> in_buf(static_cast<size_t>(frames) * ch, 0.0f);
  std::vector<float> out_buf(static_cast<size_t>(frames) * ch, 0.0f);

  const auto period = std::chrono::microseconds(
      static_cast<int64_t>((1000000.0 * static_cast<double>(frames)) / static_cast<double>(sr)));
  auto next_tp = std::chrono::steady_clock::now();

  double ph1 = 0.0, ph2 = 0.0;
  const double inc1 = (2.0 * se::RoomAnalyzerFft::kPi * 440.0) / static_cast<double>(sr);
  const double inc2 = (2.0 * se::RoomAnalyzerFft::kPi * 1000.0) / static_cast<double>(sr);
  uint64_t total = 0u;

  while (eng->test_sig_running.load(std::memory_order_acquire)) {
    for (uint32_t f = 0; f < frames; ++f) {
      const double sec = std::fmod(static_cast<double>(total) / static_cast<double>(sr), 1.0);
      float amp = 0.12f;
      if (sec >= 0.60 && sec < 0.75) amp = 0.95f;      /* transient */
      else if (sec >= 0.75) amp = 0.0004f;             /* quiet noise floor */

      const float s = amp * (0.7f * static_cast<float>(std::sin(ph1)) +
                             0.3f * static_cast<float>(std::sin(ph2)));
      ph1 += inc1;
      ph2 += inc2;
      if (ph1 >= 2.0 * se::RoomAnalyzerFft::kPi) ph1 -= 2.0 * se::RoomAnalyzerFft::kPi;
      if (ph2 >= 2.0 * se::RoomAnalyzerFft::kPi) ph2 -= 2.0 * se::RoomAnalyzerFft::kPi;

      for (uint32_t c = 0; c < ch; ++c) {
        in_buf[f * ch + c] = s;
      }
      ++total;
    }

    se_audio_engine_process_block(eng, in_buf.data(), out_buf.data(), frames);

    next_tp += period;
    const auto now = std::chrono::steady_clock::now();
    if (now > next_tp + period) {
      eng->xrun_count.fetch_add(1u, std::memory_order_relaxed);
      next_tp = now;
    } else {
      std::this_thread::sleep_until(next_tp);
    }
  }
}

extern "C" {

SE_API uint32_t se_audio_engine_abi_version(void) {
  return SE_AUDIO_ENGINE_ABI_VERSION;
}

SE_API void se_eq_get_center_frequencies(float out_freqs_hz[SE_EQ_BAND_COUNT]) {
  if (!out_freqs_hz) return;
  for (uint32_t b = 0; b < SE_EQ_BAND_COUNT; ++b) {
    out_freqs_hz[b] = se::TenBandBiquadEq::kCenterFreqsHz[b];
  }
}

SE_API float se_eq_evaluate_curve_db(const SeDspConfig* cfg,
                                     uint32_t sample_rate_hz,
                                     float freq_hz) {
  if (!cfg || cfg->eq_enabled == 0u) return 0.0f;
  return se::TenBandBiquadEq::evaluate_curve_db(cfg->eq_band_gains_db, sample_rate_hz, freq_hz);
}

SE_API void se_dsp_default_config(SeDspConfig* out_cfg) {
  if (!out_cfg) return;
  std::memset(out_cfg, 0, sizeof(SeDspConfig));
  out_cfg->bypass = 0u;
  out_cfg->ab_mode = SE_AB_PROCESSED;
  out_cfg->headroom_trim_db = -1.0f;
  out_cfg->output_trim_db = 0.0f;

  out_cfg->eq_enabled = 1u;
  out_cfg->leveler_enabled = 1u;
  out_cfg->balance_strength = 0.45f; /* Balanced */
  out_cfg->max_boost_db = 6.0f;
  out_cfg->max_cut_db = 12.0f;
  out_cfg->noise_gate_floor_dbfs = -50.0f;
  out_cfg->leveler_attack_ms = 80.0f;
  out_cfg->leveler_release_ms = 400.0f;

  out_cfg->comp_enabled = 1u;
  out_cfg->comp_threshold_dbfs = -18.0f;
  out_cfg->comp_ratio = 2.0f;
  out_cfg->comp_knee_db = 6.0f;
  out_cfg->comp_attack_ms = 15.0f;
  out_cfg->comp_release_ms = 150.0f;

  out_cfg->limiter_enabled = 1u;
  out_cfg->limiter_ceiling_dbfs = -1.0f;
  out_cfg->limiter_release_ms = 60.0f;
}

SE_API int32_t se_profile_get_factory_preset(uint32_t factory_id, SeDspConfig* out_cfg) {
  if (!out_cfg) return SE_ERR_INVALID_ARG;
  se_dsp_default_config(out_cfg);

  /*
   * Six blueprint factory profiles (read-only starting points).
   * EQ order: [31, 62, 125, 250, 500, 1k, 2k, 4k, 8k, 16k] Hz.
   * Profiles with positive EQ include conservative pre-EQ headroom_trim_db.
   */
  auto set_eq = [&](const float g[SE_EQ_BAND_COUNT]) {
    for (uint32_t i = 0; i < SE_EQ_BAND_COUNT; ++i) out_cfg->eq_band_gains_db[i] = g[i];
  };

  switch (factory_id) {
    case SE_PROFILE_BALANCED: {
      const float g[10] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
      set_eq(g);
      out_cfg->headroom_trim_db = -1.0f;
      out_cfg->balance_strength = 0.45f;
      out_cfg->max_boost_db = 6.0f;
      out_cfg->max_cut_db = 12.0f;
      out_cfg->comp_threshold_dbfs = -18.0f;
      out_cfg->comp_ratio = 2.0f;
      return SE_OK;
    }
    case SE_PROFILE_SPEECH_PODCAST: {
      /* Roll off low rumble, lift vocal presence (2k-4k), tame sibilance slightly */
      const float g[10] = {-4.0f, -3.0f, -1.5f, 0.0f, 0.5f, 1.5f, 2.5f, 2.0f, 0.0f, -1.0f};
      set_eq(g);
      out_cfg->headroom_trim_db = -2.5f;
      out_cfg->balance_strength = 0.60f;
      out_cfg->max_boost_db = 8.0f;
      out_cfg->max_cut_db = 14.0f;
      out_cfg->noise_gate_floor_dbfs = -45.0f; /* Suppresses steady room/mic noise below -45 dBFS (incl. -48 dBFS) */
      out_cfg->comp_threshold_dbfs = -20.0f;
      out_cfg->comp_ratio = 3.0f;
      out_cfg->comp_attack_ms = 10.0f;
      out_cfg->comp_release_ms = 120.0f;
      return SE_OK;
    }
    case SE_PROFILE_MUSIC_NATURAL: {
      /*
       * Preserve musical macro-dynamics and quiet intros/outros:
       * Adaptive leveler is DISABLED by default on Music / Natural so a -18 dBFS
       * RMS target does not flatten crescendos or boost quiet passages. Users can
       * opt in to Gentle leveling live and save a custom profile if desired.
       */
      const float g[10] = {1.0f, 1.0f, 0.5f, 0.0f, 0.0f, 0.0f, 0.5f, 0.5f, 1.0f, 1.0f};
      set_eq(g);
      out_cfg->headroom_trim_db = -1.5f;
      out_cfg->leveler_enabled = 0u;
      out_cfg->balance_strength = 0.0f;
      out_cfg->max_boost_db = 0.0f;
      out_cfg->max_cut_db = 0.0f;
      out_cfg->noise_gate_floor_dbfs = -56.0f;
      out_cfg->comp_threshold_dbfs = -14.0f;
      out_cfg->comp_ratio = 1.5f;
      out_cfg->comp_attack_ms = 25.0f;
      out_cfg->comp_release_ms = 220.0f;
      return SE_OK;
    }
    case SE_PROFILE_MOVIE_DIALOGUE: {
      /* Control explosions/bass peaks while lifting dialogue clarity */
      const float g[10] = {-2.0f, -1.0f, -0.5f, 0.0f, 1.0f, 2.0f, 3.0f, 2.5f, 0.5f, 0.0f};
      set_eq(g);
      out_cfg->headroom_trim_db = -3.0f;
      out_cfg->balance_strength = 0.55f;
      out_cfg->max_boost_db = 7.0f;
      out_cfg->max_cut_db = 16.0f;
      out_cfg->comp_threshold_dbfs = -22.0f;
      out_cfg->comp_ratio = 3.2f;
      out_cfg->comp_attack_ms = 8.0f;
      out_cfg->comp_release_ms = 180.0f;
      return SE_OK;
    }
    case SE_PROFILE_GAMING_CLARITY: {
      /* Reduce sub-bass mud; emphasize positional/cue mid-high detail */
      const float g[10] = {-3.0f, -2.0f, -1.0f, -0.5f, 0.5f, 1.5f, 2.5f, 3.0f, 2.0f, 0.5f};
      set_eq(g);
      out_cfg->headroom_trim_db = -3.0f;
      out_cfg->balance_strength = 0.50f;
      out_cfg->max_boost_db = 6.0f;
      out_cfg->max_cut_db = 14.0f;
      out_cfg->comp_threshold_dbfs = -19.0f;
      out_cfg->comp_ratio = 2.5f;
      out_cfg->comp_attack_ms = 6.0f;
      out_cfg->comp_release_ms = 110.0f;
      return SE_OK;
    }
    case SE_PROFILE_NIGHT_LOW_VOLUME: {
      /* Keep quiet passages intelligible and clamp sudden loud peaks */
      const float g[10] = {-4.0f, -2.5f, -1.0f, 0.5f, 1.0f, 1.5f, 2.0f, 1.5f, 0.5f, -0.5f};
      set_eq(g);
      out_cfg->headroom_trim_db = -2.5f;
      out_cfg->balance_strength = 0.70f; /* Strong */
      out_cfg->max_boost_db = 9.0f;
      out_cfg->max_cut_db = 18.0f;
      out_cfg->comp_threshold_dbfs = -24.0f;
      out_cfg->comp_ratio = 4.0f;
      out_cfg->comp_attack_ms = 5.0f;
      out_cfg->comp_release_ms = 160.0f;
      out_cfg->limiter_ceiling_dbfs = -2.0f;
      return SE_OK;
    }
    default:
      return SE_ERR_INVALID_ARG;
  }
}

SE_API SeAudioEngine* se_audio_engine_create(uint32_t sample_rate_hz,
                                             uint32_t channels,
                                             uint32_t block_frames) {
  if (sample_rate_hz < 8000u || sample_rate_hz > 192000u ||
      channels < 1u || channels > se::TenBandBiquadEq::kMaxChannels ||
      block_frames < 16u || block_frames > 4096u) {
    return nullptr;
  }

  auto* eng = new SeAudioEngine(sample_rate_hz, channels, block_frames);
  SeDspConfig def{};
  se_dsp_default_config(&def);
  eng->last_written_cfg = def;
  eng->rt_cfg = def;
  eng->rt_headroom_lin = se::db_to_lin(def.headroom_trim_db);
  eng->rt_out_trim_lin = se::db_to_lin(def.output_trim_db);
  eng->rt_eq.configure(sample_rate_hz, def.eq_band_gains_db);
  eng->config_tb.publish(def);
  (void)eng->config_tb.consume();

  SeMeterFrame init_m{};
  init_m.input_peak_dbfs_l = se::kMinDb;
  init_m.input_peak_dbfs_r = se::kMinDb;
  init_m.post_eq_peak_dbfs = se::kMinDb;
  init_m.output_peak_dbfs_l = se::kMinDb;
  init_m.output_peak_dbfs_r = se::kMinDb;
  init_m.input_rms_dbfs = se::kMinDb;
  init_m.output_rms_dbfs = se::kMinDb;
  const float default_lat =
      (1000.0f * static_cast<float>(block_frames)) / static_cast<float>(sample_rate_hz);
  init_m.reported_latency_ms = default_lat;
  eng->reported_latency_ms.store(default_lat, std::memory_order_relaxed);
  eng->meter_tb.publish(init_m);
  (void)eng->meter_tb.consume();

  return eng;
}

SE_API void se_audio_engine_destroy(SeAudioEngine* engine) {
  if (!engine) return;
  se_audio_engine_stop_test_signal(engine);
  engine->recorder.stop("engine_destroyed");

  if (engine->telemetry_running.exchange(false, std::memory_order_acq_rel)) {
    if (engine->telemetry_thread.joinable()) {
      engine->telemetry_thread.join();
    }
  }
  delete engine;
}

SE_API int32_t se_audio_engine_apply_config(SeAudioEngine* engine, const SeDspConfig* cfg) {
  if (!engine || !cfg) return SE_ERR_INVALID_ARG;
  SeDspConfig copy = *cfg;
  sanitize_config(copy);

  std::lock_guard<std::mutex> lock(engine->config_writer_mutex);
  engine->last_written_cfg = copy;
  engine->config_tb.publish(copy);
  return SE_OK;
}

SE_API int32_t se_audio_engine_get_config(const SeAudioEngine* engine, SeDspConfig* out_cfg) {
  if (!engine || !out_cfg) return SE_ERR_INVALID_ARG;
  std::lock_guard<std::mutex> lock(engine->config_writer_mutex);
  *out_cfg = engine->last_written_cfg;
  return SE_OK;
}

SE_API int32_t se_audio_engine_read_meters(const SeAudioEngine* engine, SeMeterFrame* out_frame) {
  if (!engine || !out_frame) return SE_ERR_INVALID_ARG;
  std::lock_guard<std::mutex> lock(engine->meter_reader_mutex);
  *out_frame = engine->meter_tb.consume();
  return SE_OK;
}

SE_API int32_t se_audio_engine_set_meter_callback(SeAudioEngine* engine,
                                                  SeMeterFrameCallback cb,
                                                  void* user_data,
                                                  uint32_t interval_ms) {
  if (!engine) return SE_ERR_INVALID_ARG;
  interval_ms = std::max<uint32_t>(10u, std::min<uint32_t>(1000u, interval_ms));
  {
    std::lock_guard<std::mutex> lock(engine->telemetry_mutex);
    engine->meter_cb = cb;
    engine->meter_cb_user_data = user_data;
  }
  engine->meter_interval_ms.store(interval_ms, std::memory_order_relaxed);

  if (cb != nullptr) {
    if (!engine->telemetry_running.exchange(true, std::memory_order_acq_rel)) {
      engine->telemetry_thread = std::thread(telemetry_loop, engine);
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

SE_API void se_audio_engine_set_reported_latency_ms(SeAudioEngine* engine, float latency_ms) {
  if (!engine) return;
  engine->reported_latency_ms.store(std::max(0.0f, latency_ms), std::memory_order_relaxed);
}

SE_API void se_audio_engine_report_xrun(SeAudioEngine* engine) {
  if (!engine) return;
  engine->xrun_count.fetch_add(1u, std::memory_order_relaxed);
}

SE_API int32_t se_analyzer_compute_spectrum(const float* mono_samples,
                                            uint32_t sample_count,
                                            uint32_t sample_rate_hz,
                                            SeSpectrumSnapshot* out_snapshot) {
  return se::RoomAnalyzerFft::compute(mono_samples, sample_count, sample_rate_hz, out_snapshot);
}

SE_API int32_t se_audio_engine_read_spectrum(SeAudioEngine* engine,
                                             SeSpectrumSnapshot* out_snapshot) {
  if (!engine || !out_snapshot) return SE_ERR_INVALID_ARG;
  std::lock_guard<std::mutex> lock(engine->analyzer_reader_mutex);

  /* Drain newly captured mono samples into rolling 4096-sample FFT window */
  constexpr uint32_t kFftN = se::RoomAnalyzerFft::kFftSize;
  constexpr uint32_t kChunkN = 2048u;
  static_assert(kChunkN < kFftN, "Chunk drain size must be smaller than FFT window");
  float tmp[kChunkN];
  while (true) {
    const uint32_t got = engine->analyzer_ring.pop(tmp, kChunkN);
    if (got == 0u) break;
    std::memmove(engine->analyzer_window_buf.data(),
                 engine->analyzer_window_buf.data() + got,
                 (kFftN - got) * sizeof(float));
    std::memcpy(engine->analyzer_window_buf.data() + (kFftN - got), tmp, got * sizeof(float));
  }

  return se::RoomAnalyzerFft::compute(
      engine->analyzer_window_buf.data(), kFftN, engine->sample_rate, out_snapshot);
}

SE_API void se_audio_engine_process_block(SeAudioEngine* engine,
                                          const float* interleaved_in,
                                          float* interleaved_out,
                                          uint32_t frame_count) {
  if (!engine || !interleaved_in || !interleaved_out || frame_count == 0u) return;

  const auto t_start = std::chrono::steady_clock::now();

  /* Wait-free O(1) atomic configuration fetch */
  engine->rt_cfg = engine->config_tb.consume();
  const SeDspConfig& cfg = engine->rt_cfg;
  const uint32_t ch = engine->channels;
  const float sr = static_cast<float>(engine->sample_rate);
  const uint32_t safe_frames =
      std::min<uint32_t>(frame_count, static_cast<uint32_t>(engine->rt_mono_scratch.size()));

  engine->rt_eq.configure(engine->sample_rate, cfg.eq_band_gains_db);

  float in_peak_l = 0.0f, in_peak_r = 0.0f;
  float post_eq_peak = 0.0f;
  float out_peak_l = 0.0f, out_peak_r = 0.0f;
  double in_sq_sum = 0.0, out_sq_sum = 0.0;
  uint32_t in_clip = 0u, post_eq_over = 0u, out_clip = 0u;
  uint32_t gate_active_any = 0u;

  /* Prepare wet output buffer (used both for playback and for processed WAV tap) */
  float* wet_buf = (safe_frames * ch <= engine->rt_wet_scratch.size())
                       ? engine->rt_wet_scratch.data()
                       : interleaved_out;

  if (cfg.bypass != 0u) {
    /* Bit-exact unity bypass */
    for (uint32_t f = 0; f < safe_frames; ++f) {
      float mono = 0.0f;
      for (uint32_t c = 0; c < ch; ++c) {
        const float s = interleaved_in[f * ch + c];
        interleaved_out[f * ch + c] = s;
        wet_buf[f * ch + c] = s;
        mono += s;
        const float a = std::fabs(s);
        if (a >= kClipThreshold) { in_clip = 1u; out_clip = 1u; }
        if (c == 0u) { in_peak_l = std::max(in_peak_l, a); out_peak_l = in_peak_l; }
        else if (c == 1u) { in_peak_r = std::max(in_peak_r, a); out_peak_r = in_peak_r; }
        in_sq_sum += static_cast<double>(s) * static_cast<double>(s);
      }
      engine->rt_mono_scratch[f] = mono / static_cast<float>(ch);
    }
    out_sq_sum = in_sq_sum;
  } else {
    const float target_headroom = se::db_to_lin(cfg.headroom_trim_db);
    const float target_out_trim = se::db_to_lin(cfg.output_trim_db); /* <= 1.0 */
    const float trim_alpha = se::one_pole_alpha(10.0f, sr);
    const float ceiling_lin = se::db_to_lin(cfg.limiter_ceiling_dbfs);

    float frame_eq[se::TenBandBiquadEq::kMaxChannels];

    for (uint32_t f = 0; f < safe_frames; ++f) {
      engine->rt_headroom_lin += trim_alpha * (target_headroom - engine->rt_headroom_lin);
      engine->rt_out_trim_lin += trim_alpha * (target_out_trim - engine->rt_out_trim_lin);

      float mono = 0.0f;
      float dry_sq = 0.0f;
      float post_eq_sq = 0.0f;

      /* Stage 1 & 2: Raw meter + Pre-EQ Headroom Trim + 10-Band EQ */
      for (uint32_t c = 0; c < ch; ++c) {
        const float raw = interleaved_in[f * ch + c];
        mono += raw;
        dry_sq += raw * raw;
        const float ar = std::fabs(raw);
        if (ar >= kClipThreshold) in_clip = 1u;
        if (c == 0u) in_peak_l = std::max(in_peak_l, ar);
        else if (c == 1u) in_peak_r = std::max(in_peak_r, ar);
        in_sq_sum += static_cast<double>(raw) * static_cast<double>(raw);

        float x = raw * engine->rt_headroom_lin;
        if (cfg.eq_enabled != 0u) {
          x = engine->rt_eq.process_sample(c, x);
        }
        frame_eq[c] = x;
        const float ax = std::fabs(x);
        if (ax > post_eq_peak) post_eq_peak = ax;
        if (ax >= kClipThreshold) post_eq_over = 1u;
        post_eq_sq += x * x;
      }
      engine->rt_mono_scratch[f] = mono / static_cast<float>(ch);
      dry_sq /= static_cast<float>(ch);
      post_eq_sq /= static_cast<float>(ch);

      /* Stage 3: Dual-detector stereo-linked adaptive leveler */
      uint32_t g_act = 0u;
      const float lev_gain = engine->rt_dyn.step_leveler(post_eq_sq, cfg, sr, g_act);
      if (g_act != 0u) gate_active_any = 1u;

      /* Stage 4: Stereo-linked soft-knee compressor */
      float post_lev_peak = 0.0f;
      for (uint32_t c = 0; c < ch; ++c) {
        const float v = std::fabs(frame_eq[c] * lev_gain);
        if (v > post_lev_peak) post_lev_peak = v;
      }
      const float comp_gain = engine->rt_dyn.step_compressor(post_lev_peak, cfg, sr);

      /* Stage 5: Output trim (applied stereo-linked BEFORE final safety limiter) */
      const float pre_lim_gain = lev_gain * comp_gain * engine->rt_out_trim_lin;

      /* Stage 6: Final safety peak limiter strictly LAST in the real signal path */
      float pre_lim_peak = 0.0f;
      for (uint32_t c = 0; c < ch; ++c) {
        const float v = std::fabs(frame_eq[c] * pre_lim_gain);
        if (v > pre_lim_peak) pre_lim_peak = v;
      }
      const float lim_gain = engine->rt_dyn.step_limiter(pre_lim_peak, cfg, sr);

      const float total_wet_gain = pre_lim_gain * lim_gain;
      float wet_sq = 0.0f;
      for (uint32_t c = 0; c < ch; ++c) {
        const float wy = frame_eq[c] * total_wet_gain;
        wet_buf[f * ch + c] = wy;
        wet_sq += wy * wy;
      }
      wet_sq /= static_cast<float>(ch);

      /* Loudness-matched A/B tracking */
      const float ab_match_lin = engine->rt_dyn.update_ab_match(dry_sq, wet_sq, sr);

      /* Select audible output according to A/B comparison mode */
      if (cfg.ab_mode == SE_AB_DRY_RAW) {
        for (uint32_t c = 0; c < ch; ++c) {
          interleaved_out[f * ch + c] = interleaved_in[f * ch + c];
        }
      } else if (cfg.ab_mode == SE_AB_DRY_LOUDNESS_MATCHED) {
        /* Apply matched dry gain, stereo-linked, clamped to safety ceiling so A/B never clips */
        float dry_peak = 0.0f;
        for (uint32_t c = 0; c < ch; ++c) {
          const float v = std::fabs(interleaved_in[f * ch + c] * ab_match_lin);
          if (v > dry_peak) dry_peak = v;
        }
        const float safe_scale = (dry_peak > ceiling_lin) ? (ceiling_lin / dry_peak) : 1.0f;
        const float g = ab_match_lin * safe_scale;
        for (uint32_t c = 0; c < ch; ++c) {
          interleaved_out[f * ch + c] = interleaved_in[f * ch + c] * g;
        }
      } else {
        for (uint32_t c = 0; c < ch; ++c) {
          interleaved_out[f * ch + c] = wet_buf[f * ch + c];
        }
      }

      /* Output meters */
      for (uint32_t c = 0; c < ch; ++c) {
        const float y = interleaved_out[f * ch + c];
        const float ay = std::fabs(y);
        if (ay >= kClipThreshold) out_clip = 1u;
        if (c == 0u) out_peak_l = std::max(out_peak_l, ay);
        else if (c == 1u) out_peak_r = std::max(out_peak_r, ay);
        out_sq_sum += static_cast<double>(y) * static_cast<double>(y);
      }
    }
  }

  /* Wait-free Room Analyzer FFT mono tap (drops silently if UI isn't consuming) */
  (void)engine->analyzer_ring.push(engine->rt_mono_scratch.data(), safe_frames);

  /* Wait-free Phase 4 recording tap (raw = input, processed = wet DSP output) */
  engine->recorder.tap_rt_block(interleaved_in, wet_buf, safe_frames, in_clip, out_clip);

  const auto t_end = std::chrono::steady_clock::now();
  const double elapsed_us =
      std::chrono::duration<double, std::micro>(t_end - t_start).count();

  engine->rt_sequence += 1u;
  engine->rt_frames_processed += safe_frames;
  if (elapsed_us > engine->rt_callback_max_us) engine->rt_callback_max_us = elapsed_us;

  const double denom = static_cast<double>(safe_frames) * static_cast<double>(ch);
  SeMeterFrame snap{};
  snap.sequence = engine->rt_sequence;
  snap.frames_processed = engine->rt_frames_processed;
  snap.rec_frames_written = engine->recorder.frames_written();
  snap.input_peak_dbfs_l = se::lin_to_db(in_peak_l);
  snap.input_peak_dbfs_r = (ch > 1u) ? se::lin_to_db(in_peak_r) : snap.input_peak_dbfs_l;
  snap.post_eq_peak_dbfs = se::lin_to_db(post_eq_peak);
  snap.output_peak_dbfs_l = se::lin_to_db(out_peak_l);
  snap.output_peak_dbfs_r = (ch > 1u) ? se::lin_to_db(out_peak_r) : snap.output_peak_dbfs_l;
  snap.input_rms_dbfs = se::lin_to_db(static_cast<float>(std::sqrt(in_sq_sum / denom)));
  snap.output_rms_dbfs = se::lin_to_db(static_cast<float>(std::sqrt(out_sq_sum / denom)));
  snap.leveler_gain_db = cfg.bypass ? 0.0f : engine->rt_dyn.leveler_gain_db();
  snap.compressor_gr_db = cfg.bypass ? 0.0f : engine->rt_dyn.compressor_gr_db();
  snap.limiter_gr_db = cfg.bypass ? 0.0f : engine->rt_dyn.limiter_gr_db();
  snap.ab_match_gain_db = cfg.bypass ? 0.0f : engine->rt_dyn.ab_match_gain_db();
  snap.input_clipped = in_clip;
  snap.post_eq_over_zero = post_eq_over;
  snap.output_clipped = out_clip;
  snap.bypassed = cfg.bypass;
  snap.ab_mode = cfg.ab_mode;
  snap.gate_active = gate_active_any;
  snap.xrun_count = engine->xrun_count.load(std::memory_order_relaxed);
  snap.rec_active = engine->recorder.is_active();
  snap.rec_paused = engine->recorder.is_paused();
  snap.rec_dropped_frames = engine->recorder.dropped_frames();
  snap.rec_queue_overflows = engine->recorder.queue_overflows();
  snap.callback_last_us = elapsed_us;
  snap.callback_max_us = engine->rt_callback_max_us;
  snap.reported_latency_ms = engine->reported_latency_ms.load(std::memory_order_relaxed);

  engine->meter_tb.publish(snap);
}

SE_API int32_t se_recorder_start(SeAudioEngine* engine, const SeRecordingRequest* req) {
  if (!engine || !req) return SE_ERR_INVALID_ARG;
  SeDspConfig snapshot{};
  se_audio_engine_get_config(engine, &snapshot);
  return engine->recorder.start(*req, snapshot);
}

SE_API int32_t se_recorder_pause(SeAudioEngine* engine) {
  if (!engine) return SE_ERR_INVALID_ARG;
  return engine->recorder.pause();
}

SE_API int32_t se_recorder_resume(SeAudioEngine* engine) {
  if (!engine) return SE_ERR_INVALID_ARG;
  return engine->recorder.resume();
}

SE_API int32_t se_recorder_stop(SeAudioEngine* engine, const char* interruption_reason) {
  if (!engine) return SE_ERR_INVALID_ARG;
  return engine->recorder.stop(interruption_reason);
}

SE_API void se_recorder_signal_interrupted_rt(SeAudioEngine* engine, uint32_t interrupt_code) {
  if (!engine) return;
  engine->recorder.signal_interrupted_rt(interrupt_code);
}

SE_API int32_t se_recorder_get_status(const SeAudioEngine* engine, SeRecordingStatus* out_status) {
  if (!engine || !out_status) return SE_ERR_INVALID_ARG;
  engine->recorder.get_status(out_status);
  return SE_OK;
}

SE_API void se_recorder_set_test_faults(SeAudioEngine* engine,
                                        uint32_t writer_delay_ms,
                                        uint64_t fail_after_data_bytes,
                                        uint32_t ring_capacity_frames) {
  if (!engine) return;
  engine->recorder.set_test_faults(writer_delay_ms, fail_after_data_bytes, ring_capacity_frames);
}

SE_API int32_t se_audio_engine_start_test_signal(SeAudioEngine* engine) {
  if (!engine) return SE_ERR_INVALID_ARG;
  if (engine->test_sig_running.exchange(true, std::memory_order_acq_rel)) {
    return SE_ERR_INVALID_STATE;
  }
  engine->test_sig_thread = std::thread(test_signal_loop, engine);
  return SE_OK;
}

SE_API int32_t se_audio_engine_stop_test_signal(SeAudioEngine* engine) {
  if (!engine) return SE_ERR_INVALID_ARG;
  if (!engine->test_sig_running.exchange(false, std::memory_order_acq_rel)) {
    return SE_OK;
  }
  if (engine->test_sig_thread.joinable()) {
    engine->test_sig_thread.join();
  }
  return SE_OK;
}

}  // extern "C"
