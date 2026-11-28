#include "se_audio_engine.h"
#include "se_stream_bridge.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr float kPi = 3.14159265358979323846f;

std::atomic<int> g_meter_callbacks{0};

void on_meter_frame(const SeMeterFrame* frame, void* /*ud*/) {
  assert(frame != nullptr);
  g_meter_callbacks.fetch_add(1, std::memory_order_relaxed);
}

/* Phase 1: Hann-windowed FFT accuracy & relative Low/Mid/High separation */
void test_phase1_room_analyzer_fft() {
  constexpr uint32_t kSr = 48000u;
  constexpr uint32_t kN = 4096u;
  std::vector<float> sine_1k(kN);
  const float amp = std::pow(10.0f, -6.0f / 20.0f); /* -6 dBFS peak */
  for (uint32_t i = 0; i < kN; ++i) {
    sine_1k[i] = amp * std::sin(2.0f * kPi * 1000.0f * static_cast<float>(i) / static_cast<float>(kSr));
  }

  SeSpectrumSnapshot snap{};
  assert(se_analyzer_compute_spectrum(sine_1k.data(), kN, kSr, &snap) == SE_OK);
  assert(snap.valid == 1u);
  assert(snap.bin_count == SE_SPECTRUM_DISPLAY_BINS);
  assert(std::fabs(snap.peak_tonal_freq_hz - 1000.0f) < 15.0f);
  assert(snap.peak_tonal_prominence_db > 30.0f);
  assert(snap.mid_band_rel_dbfs > snap.low_band_rel_dbfs + 20.0f);
  assert(snap.mid_band_rel_dbfs > snap.high_band_rel_dbfs + 20.0f);

  /* Silence check */
  std::vector<float> silence(kN, 0.0f);
  SeSpectrumSnapshot sil_snap{};
  assert(se_analyzer_compute_spectrum(silence.data(), kN, kSr, &sil_snap) == SE_OK);
  assert(sil_snap.overall_rms_dbfs <= -119.0f);

  std::cout << "[PASS] phase1_room_analyzer_fft: 1kHz detected at "
            << snap.peak_tonal_freq_hz << " Hz (mid=" << snap.mid_band_rel_dbfs
            << " dBFS vs low=" << snap.low_band_rel_dbfs << " dBFS)\n";
}

/* Phase 2: 10-band Biquad EQ actual DSP gain matches evaluated UI curve */
void test_phase2_eq_matches_curve() {
  constexpr uint32_t kSr = 48000u;
  SeAudioEngine* eng = se_audio_engine_create(kSr, 2, 128);
  assert(eng != nullptr);

  SeDspConfig cfg{};
  se_dsp_default_config(&cfg);
  cfg.headroom_trim_db = 0.0f;
  cfg.output_trim_db = 0.0f;
  cfg.leveler_enabled = 0u;
  cfg.comp_enabled = 0u;
  cfg.limiter_enabled = 0u;
  cfg.eq_enabled = 1u;
  cfg.eq_band_gains_db[3] = -6.0f; /* 250 Hz cut */
  cfg.eq_band_gains_db[5] = +6.0f; /* 1000 Hz boost */
  assert(se_audio_engine_apply_config(eng, &cfg) == SE_OK);

  auto measure_tone_gain_db = [&](float freq_hz) -> float {
    std::vector<float> in(256), out(256);
    double ph = 0.0;
    const double inc = (2.0 * kPi * freq_hz) / static_cast<double>(kSr);
    double in_sq = 0.0, out_sq = 0.0;
    for (int blk = 0; blk < 120; ++blk) {
      for (uint32_t f = 0; f < 128; ++f) {
        const float s = 0.2f * static_cast<float>(std::sin(ph));
        ph += inc;
        in[f * 2 + 0] = s;
        in[f * 2 + 1] = s;
      }
      se_audio_engine_process_block(eng, in.data(), out.data(), 128);
      if (blk >= 60) { /* Measure steady-state after filter settling */
        for (uint32_t f = 0; f < 128; ++f) {
          in_sq += static_cast<double>(in[f * 2]) * in[f * 2];
          out_sq += static_cast<double>(out[f * 2]) * out[f * 2];
        }
      }
    }
    return static_cast<float>(10.0 * std::log10(out_sq / in_sq));
  };

  const float measured_1k = measure_tone_gain_db(1000.0f);
  const float expected_1k = se_eq_evaluate_curve_db(&cfg, kSr, 1000.0f);
  assert(std::fabs(measured_1k - expected_1k) < 0.25f);

  const float measured_250 = measure_tone_gain_db(250.0f);
  const float expected_250 = se_eq_evaluate_curve_db(&cfg, kSr, 250.0f);
  assert(std::fabs(measured_250 - expected_250) < 0.25f);

  se_audio_engine_destroy(eng);
  std::cout << "[PASS] phase2_eq_matches_curve: 1kHz measured=" << measured_1k
            << " dB (curve=" << expected_1k << " dB), 250Hz measured=" << measured_250
            << " dB (curve=" << expected_250 << " dB)\n";
}

/* Phase 2: Compressor, Post-Gain Limiter Invariant, Stereo Link, Loudness-Matched A/B */
void test_phase2_dynamics_and_ab() {
  constexpr uint32_t kSr = 48000u;
  SeAudioEngine* eng = se_audio_engine_create(kSr, 2, 128);
  assert(eng != nullptr);

  /* 1. Compressor attenuation test */
  SeDspConfig cfg{};
  se_dsp_default_config(&cfg);
  cfg.headroom_trim_db = 0.0f;
  cfg.eq_enabled = 0u;
  cfg.leveler_enabled = 0u;
  cfg.comp_enabled = 1u;
  cfg.comp_threshold_dbfs = -18.0f;
  cfg.comp_ratio = 4.0f;
  cfg.comp_knee_db = 0.0f;
  cfg.comp_attack_ms = 5.0f;
  cfg.comp_release_ms = 80.0f;
  cfg.limiter_enabled = 1u;
  cfg.limiter_ceiling_dbfs = -1.0f;
  assert(se_audio_engine_apply_config(eng, &cfg) == SE_OK);

  /* -6 dBFS constant peak (~0.501 linear) -> 12 dB over -18 dBFS -> 4:1 gives ~ -9 dB GR */
  std::vector<float> in(256), out(256);
  for (uint32_t f = 0; f < 128; ++f) {
    in[f * 2 + 0] = 0.5012f;
    in[f * 2 + 1] = 0.5012f;
  }
  for (int b = 0; b < 80; ++b) se_audio_engine_process_block(eng, in.data(), out.data(), 128);

  SeMeterFrame mf{};
  assert(se_audio_engine_read_meters(eng, &mf) == SE_OK);
  assert(mf.compressor_gr_db < -8.0f && mf.compressor_gr_db > -10.0f);

  /* 2. Extreme positive EQ + headroom + leveler boost + attempted +6 dB output trim -> limiter MUST hold ceiling */
  cfg.headroom_trim_db = 12.0f;
  cfg.output_trim_db = 6.0f; /* MUST clamp to 0.0 */
  cfg.eq_enabled = 1u;
  cfg.eq_band_gains_db[5] = 12.0f;
  cfg.leveler_enabled = 1u;
  cfg.balance_strength = 1.0f;
  cfg.max_boost_db = 12.0f;
  assert(se_audio_engine_apply_config(eng, &cfg) == SE_OK);

  SeDspConfig rb{};
  assert(se_audio_engine_get_config(eng, &rb) == SE_OK);
  assert(rb.output_trim_db == 0.0f);

  for (uint32_t f = 0; f < 128; ++f) {
    in[f * 2 + 0] = 0.9f;
    in[f * 2 + 1] = 0.3f; /* 3:1 stereo ratio */
  }
  for (int b = 0; b < 30; ++b) se_audio_engine_process_block(eng, in.data(), out.data(), 128);

  const float ceil_lin = std::pow(10.0f, -1.0f / 20.0f);
  for (uint32_t f = 0; f < 128; ++f) {
    assert(std::fabs(out[f * 2 + 0]) <= ceil_lin + 1e-4f);
    assert(std::fabs((out[f * 2 + 0] / out[f * 2 + 1]) - 3.0f) < 1e-3f);
  }

  /* 3. Loudness-matched Dry/Processed A/B test (fresh engine so prior +12 dB DC stress doesn't linger) */
  SeAudioEngine* ab_eng = se_audio_engine_create(kSr, 2, 128);
  assert(ab_eng != nullptr);
  se_dsp_default_config(&cfg);
  cfg.headroom_trim_db = 0.0f;
  cfg.balance_strength = 0.7f;
  cfg.max_boost_db = 9.0f;
  cfg.ab_mode = SE_AB_PROCESSED;
  assert(se_audio_engine_apply_config(ab_eng, &cfg) == SE_OK);

  /* Quiet -32 dBFS signal boosted by leveler */
  for (uint32_t f = 0; f < 128; ++f) {
    float s = 0.025f * std::sin(2.0f * kPi * 440.0f * static_cast<float>(f) / static_cast<float>(kSr));
    in[f * 2 + 0] = s;
    in[f * 2 + 1] = s;
  }
  for (int b = 0; b < 500; ++b) se_audio_engine_process_block(ab_eng, in.data(), out.data(), 128);
  SeMeterFrame wet_m{};
  assert(se_audio_engine_read_meters(ab_eng, &wet_m) == SE_OK);

  cfg.ab_mode = SE_AB_DRY_LOUDNESS_MATCHED;
  assert(se_audio_engine_apply_config(ab_eng, &cfg) == SE_OK);
  for (int b = 0; b < 20; ++b) se_audio_engine_process_block(ab_eng, in.data(), out.data(), 128);
  SeMeterFrame dry_matched_m{};
  assert(se_audio_engine_read_meters(ab_eng, &dry_matched_m) == SE_OK);
  assert(std::fabs(dry_matched_m.output_rms_dbfs - wet_m.output_rms_dbfs) < 1.5f);
  se_audio_engine_destroy(ab_eng);

  se_audio_engine_destroy(eng);
  std::cout << "[PASS] phase2_dynamics_and_ab: comp_gr=" << mf.compressor_gr_db
            << " dB, limiter ceiling held, A/B matched wet=" << wet_m.output_rms_dbfs
            << " dBFS vs dry_matched=" << dry_matched_m.output_rms_dbfs << " dBFS\n";
}

/*
 * Phase 2 Explicit Verification Case:
 * Room noise at -48 dBFS vs configured noise_gate_floor_dbfs = -50 dBFS.
 * Demonstrates quantitatively that:
 *   1) At -50 dBFS gate floor, -48 dBFS room noise IS treated as active (gate_active=0)
 *      and the leveler WILL boost it up to +max_boost_db (+6.0 dB in Balanced preset).
 *   2) Raising noise_gate_floor_dbfs to -44 dBFS (above the -48 dBFS noise floor) keeps
 *      the gate closed (gate_active=1) and holds leveler gain at 0.0 dB (no boost).
 *   3) Quieter -55 dBFS room noise stays gated (gate_active=1, 0.0 dB boost) at -50 dBFS floor.
 */
void test_phase2_leveler_room_noise_vs_gate() {
  constexpr uint32_t kSr = 48000u;

  auto run_noise_case = [&](float noise_rms_dbfs, float gate_floor_dbfs) -> SeMeterFrame {
    SeAudioEngine* eng = se_audio_engine_create(kSr, 2, 128);
    assert(eng != nullptr);

    SeDspConfig cfg{};
    se_dsp_default_config(&cfg);
    cfg.headroom_trim_db = 0.0f;
    cfg.output_trim_db = 0.0f;
    cfg.eq_enabled = 0u;
    cfg.leveler_enabled = 1u;
    cfg.balance_strength = 0.45f; /* Balanced preset */
    cfg.max_boost_db = 6.0f;
    cfg.max_cut_db = 12.0f;
    cfg.noise_gate_floor_dbfs = gate_floor_dbfs;
    cfg.comp_enabled = 0u;
    cfg.limiter_enabled = 1u;
    assert(se_audio_engine_apply_config(eng, &cfg) == SE_OK);

    /* Deterministic broadband PRNG noise calibrated to exact target RMS */
    const float target_rms = std::pow(10.0f, noise_rms_dbfs / 20.0f);
    std::vector<float> in(256), out(256);
    uint32_t rng = 0x12345678u;
    auto next_unit_rms = [&]() -> float {
      /* xorshift32 uniform in [-1, 1] has RMS = 1/sqrt(3); scale by sqrt(3) for unit RMS */
      rng ^= rng << 13;
      rng ^= rng >> 17;
      rng ^= rng << 5;
      const float u = (static_cast<float>(rng) / 2147483647.5f) - 1.0f;
      return u * 1.7320508f;
    };

    /* Run 3.0 seconds (1125 blocks of 128 frames @ 48 kHz) so slow tracker & release settle */
    for (int blk = 0; blk < 1125; ++blk) {
      for (uint32_t f = 0; f < 128; ++f) {
        const float s = target_rms * next_unit_rms();
        in[f * 2 + 0] = s;
        in[f * 2 + 1] = s;
      }
      se_audio_engine_process_block(eng, in.data(), out.data(), 128);
    }

    SeMeterFrame mf{};
    assert(se_audio_engine_read_meters(eng, &mf) == SE_OK);
    se_audio_engine_destroy(eng);
    return mf;
  };

  /* Case A: -48 dBFS room noise vs -50 dBFS gate floor -> ACTIVE and BOOSTED up to +6.0 dB */
  const SeMeterFrame case_a = run_noise_case(-48.0f, -50.0f);
  assert(case_a.gate_active == 0u);
  assert(case_a.leveler_gain_db > 5.5f && case_a.leveler_gain_db <= 6.05f);

  /* Case B: -48 dBFS room noise vs -44 dBFS gate floor -> GATED and NOT boosted */
  const SeMeterFrame case_b = run_noise_case(-48.0f, -44.0f);
  assert(case_b.gate_active == 1u);
  assert(std::fabs(case_b.leveler_gain_db) < 0.05f);

  /* Case C: -55 dBFS room noise vs -50 dBFS gate floor -> GATED and NOT boosted */
  const SeMeterFrame case_c = run_noise_case(-55.0f, -50.0f);
  assert(case_c.gate_active == 1u);
  assert(std::fabs(case_c.leveler_gain_db) < 0.05f);

  /* Case D: Actual Speech / Podcast factory preset (-45 dBFS gate floor) trade-off matrix:
   *   D1) Steady room noise at -48 dBFS (below -45 dBFS floor) -> GATED (0 dB boost)
   *   D2) Steady room noise at -43 dBFS (above -45 dBFS floor) -> ACTIVE & BOOSTED up to +8 dB
   *       (proves level-only gate cannot separate speech from noise above the floor)
   *   D3) Quiet speech-like modulated voice at -49 dBFS (below -45 dBFS floor) -> GATED (0 dB boost)
   *       (proves level-only gate also suppresses/holds speech below its floor)
   *   D4) Soft audible speech at -36 dBFS (above -45 dBFS floor) -> ACTIVE & BOOSTED
   */
  auto run_speech_preset_case = [&](float rms_dbfs, bool speech_like_tone) -> SeMeterFrame {
    SeDspConfig speech_cfg{};
    assert(se_profile_get_factory_preset(SE_PROFILE_SPEECH_PODCAST, &speech_cfg) == SE_OK);
    assert(speech_cfg.noise_gate_floor_dbfs == -45.0f);
    SeAudioEngine* speech_eng = se_audio_engine_create(kSr, 2, 128);
    assert(speech_eng != nullptr);
    assert(se_audio_engine_apply_config(speech_eng, &speech_cfg) == SE_OK);

    const float target_rms = std::pow(10.0f, rms_dbfs / 20.0f);
    std::vector<float> in(256), out(256);
    uint32_t rng = 0x12345678u;
    double ph1 = 0.0, ph2 = 0.0;
    const double inc1 = (2.0 * kPi * 220.0) / static_cast<double>(kSr);
    const double inc2 = (2.0 * kPi * 1200.0) / static_cast<double>(kSr);
    for (int blk = 0; blk < 1125; ++blk) {
      for (uint32_t f = 0; f < 128; ++f) {
        float s = 0.0f;
        if (speech_like_tone) {
          /* Unit-RMS dual-formant vocal proxy (0.707*sqrt(2) scaled) */
          const float v = 0.70710678f * static_cast<float>(std::sin(ph1)) +
                          0.70710678f * static_cast<float>(std::sin(ph2));
          ph1 += inc1;
          ph2 += inc2;
          s = target_rms * (v * 1.41421356f);
        } else {
          rng ^= rng << 13;
          rng ^= rng >> 17;
          rng ^= rng << 5;
          const float u = (static_cast<float>(rng) / 2147483647.5f) - 1.0f;
          s = target_rms * u * 1.7320508f;
        }
        in[f * 2 + 0] = s;
        in[f * 2 + 1] = s;
      }
      se_audio_engine_process_block(speech_eng, in.data(), out.data(), 128);
    }

    SeMeterFrame mf{};
    assert(se_audio_engine_read_meters(speech_eng, &mf) == SE_OK);
    se_audio_engine_destroy(speech_eng);
    return mf;
  };

  const SeMeterFrame case_d1 = run_speech_preset_case(-48.0f, false); /* Noise below -45 -> GATED */
  assert(case_d1.gate_active == 1u);
  assert(std::fabs(case_d1.leveler_gain_db) < 0.05f);

  const SeMeterFrame case_d2 = run_speech_preset_case(-43.0f, false); /* Noise above -45 -> ACTIVE/BOOSTED */
  assert(case_d2.gate_active == 0u);
  assert(case_d2.leveler_gain_db > 7.5f && case_d2.leveler_gain_db <= 8.05f);

  const SeMeterFrame case_d3 = run_speech_preset_case(-49.0f, true);  /* Quiet speech below -45 -> GATED */
  assert(case_d3.gate_active == 1u);
  assert(std::fabs(case_d3.leveler_gain_db) < 0.05f);

  const SeMeterFrame case_d4 = run_speech_preset_case(-36.0f, true);  /* Soft speech above -45 -> ACTIVE/BOOSTED */
  assert(case_d4.gate_active == 0u);
  assert(case_d4.leveler_gain_db > 5.0f && case_d4.leveler_gain_db <= 8.05f);

  std::cout << "[PASS] phase2_leveler_room_noise_vs_gate: "
            << "(-48dBFS noise @ -50 floor => gate=" << case_a.gate_active << ", gain=" << case_a.leveler_gain_db << " dB); "
            << "(-48dBFS noise @ -44 floor => gate=" << case_b.gate_active << ", gain=" << case_b.leveler_gain_db << " dB); "
            << "(-55dBFS noise @ -50 floor => gate=" << case_c.gate_active << ", gain=" << case_c.leveler_gain_db << " dB); "
            << "Speech(-45 floor): [noise -48 => gate=" << case_d1.gate_active << ", gain=" << case_d1.leveler_gain_db
            << " dB; noise -43 => gate=" << case_d2.gate_active << ", gain=" << case_d2.leveler_gain_db
            << " dB; quiet speech -49 => gate=" << case_d3.gate_active << ", gain=" << case_d3.leveler_gain_db
            << " dB; soft speech -36 => gate=" << case_d4.gate_active << ", gain=" << case_d4.leveler_gain_db << " dB]\n";
}

/*
 * Portable Stream Bridge Tests (exercised on Linux x86_64; shared by Windows WASAPI adapter):
 *  1) Sample-format conversion (Float32, PCM16, PCM24 packed, PCM32, mono->stereo, 6-ch zero-fill)
 *  2) Continuous stereo linear resampler (44.1 kHz -> 48 kHz pitch preservation via FFT)
 *  3) Lock-free StereoStreamRing overrun/underrun accounting & concurrent capture->DSP->render stress
 */
void test_stream_bridge_formats_resampler_and_ring() {
  /* 1. Format conversion round-trips */
  const float ref_stereo[4] = {0.5f, -0.25f, -0.75f, 0.125f}; /* 2 stereo frames */
  float back_stereo[4] = {};

  for (se::SampleFormat fmt : {se::SampleFormat::kFloat32, se::SampleFormat::kPcm16,
                               se::SampleFormat::kPcm24Packed, se::SampleFormat::kPcm32}) {
    std::vector<uint8_t> raw(2 * 6 * 4, 0xAA); /* 6-ch surround buffer */
    se::convert_from_stereo_float32(ref_stereo, 2, 6, fmt, raw.data());
    se::convert_to_stereo_float32(raw.data(), 2, 6, fmt, back_stereo);
    for (int i = 0; i < 4; ++i) {
      assert(std::fabs(back_stereo[i] - ref_stereo[i]) < 1e-3f);
    }
  }

  /* Mono PCM16 mic -> stereo L==R */
  const int16_t mono_pcm16[2] = {16384, -8192};
  se::convert_to_stereo_float32(reinterpret_cast<const uint8_t*>(mono_pcm16), 2, 1,
                                se::SampleFormat::kPcm16, back_stereo);
  assert(std::fabs(back_stereo[0] - 0.5f) < 1e-3f && back_stereo[0] == back_stereo[1]);
  assert(std::fabs(back_stereo[2] + 0.25f) < 1e-3f && back_stereo[2] == back_stereo[3]);

  /* 2. Resampler 44,100 Hz -> 48,000 Hz preserves 1 kHz tone frequency cleanly */
  se::StereoLinearResampler resamp;
  resamp.configure(44100u, 48000u);
  std::vector<float> in_44k(8192 * 2), out_48k(10000 * 2);
  for (uint32_t f = 0; f < 8192u; ++f) {
    const float s = 0.5f * std::sin(2.0f * kPi * 1000.0f * static_cast<float>(f) / 44100.0f);
    in_44k[f * 2 + 0] = s;
    in_44k[f * 2 + 1] = s;
  }
  uint32_t total_out = 0;
  for (uint32_t off = 0; off < 8192u; off += 256u) {
    total_out += resamp.process(in_44k.data() + off * 2u, 256u,
                                out_48k.data() + total_out * 2u,
                                10000u - total_out);
  }
  assert(total_out > 4500u);
  std::vector<float> mono_48k(4096u);
  for (uint32_t i = 0; i < 4096u; ++i) mono_48k[i] = out_48k[(i + 256u) * 2u];
  SeSpectrumSnapshot snap{};
  assert(se_analyzer_compute_spectrum(mono_48k.data(), 4096u, 48000u, &snap) == SE_OK);
  assert(std::fabs(snap.peak_tonal_freq_hz - 1000.0f) < 15.0f);

  /* 3. Ring overrun & underrun accounting */
  se::StereoStreamRing<256> small_ring;
  std::vector<float> dummy_in(300 * 2, 0.25f);
  std::vector<float> dummy_out(300 * 2, 1.0f);
  const uint32_t dropped = small_ring.push_interleaved(dummy_in.data(), 300u);
  assert(dropped > 0u);
  assert(small_ring.overrun_events() == 1u);
  assert(small_ring.dropped_frames() == dropped);

  const uint32_t popped = small_ring.pop_interleaved(dummy_out.data(), 300u);
  assert(popped == 256u);
  assert(small_ring.underrun_events() == 1u);
  assert(small_ring.underrun_frames() == 44u);
  for (uint32_t f = popped; f < 300u; ++f) {
    assert(dummy_out[f * 2 + 0] == 0.0f && dummy_out[f * 2 + 1] == 0.0f);
  }

  /* 4. Concurrent capture->DSP->ring->render thread test (verifies race-freedom under TSan) */
  SeAudioEngine* eng = se_audio_engine_create(48000u, 2u, 128u);
  assert(eng != nullptr);
  se::StereoStreamRing<4096> bridge;
  std::atomic<bool> stop{false};
  std::atomic<uint32_t> rendered_blocks{0u};

  std::thread render_t([&]() {
    std::vector<float> rbuf(128 * 2, 0.0f);
    std::vector<uint8_t> pcm_out(128 * 2 * 2, 0);
    while (!stop.load(std::memory_order_acquire)) {
      if (bridge.available_frames() >= 128u) {
        bridge.pop_interleaved(rbuf.data(), 128u);
        se::convert_from_stereo_float32(rbuf.data(), 128u, 2u, se::SampleFormat::kPcm16, pcm_out.data());
        rendered_blocks.fetch_add(1u, std::memory_order_relaxed);
      } else {
        std::this_thread::yield();
      }
    }
  });

  std::vector<float> cap_in(128 * 2, 0.1f), dsp_out(128 * 2, 0.0f);
  for (int b = 0; b < 300; ++b) {
    se_audio_engine_process_block(eng, cap_in.data(), dsp_out.data(), 128u);
    bridge.push_interleaved(dsp_out.data(), 128u);
    if (b % 20 == 0) std::this_thread::sleep_for(std::chrono::microseconds(200));
  }
  stop.store(true, std::memory_order_release);
  render_t.join();
  assert(rendered_blocks.load() > 0u);
  se_audio_engine_destroy(eng);

  std::cout << "[PASS] stream_bridge_formats_resampler_and_ring: PCM16/24/32/Float32 & mono/6ch OK, "
            << "44.1k->48k 1kHz detected at " << snap.peak_tonal_freq_hz
            << " Hz, overrun/underrun counters & TSan bridge OK (rendered_blocks="
            << rendered_blocks.load() << ")\n";
}

/*
 * Phase 2 Combined AC DSP Chain Test (Linux x86_64 unit test — sample-peak limiter):
 * Enables 10-band EQ (+12 dB at 1 kHz and 4 kHz), Adaptive Leveler, Soft-Knee Compressor,
 * and Post-Gain Safety Limiter (-1.0 dBFS) simultaneously on stereo AC multi-tone + transient
 * audio, verifying EQ overshoot, active compressor GR, active limiter GR, stereo image
 * preservation, and sample-peak ceiling adherence on every sample.
 */
void test_phase2_combined_eq_comp_limiter_ac_chain() {
  constexpr uint32_t kSr = 48000u;
  SeAudioEngine* eng = se_audio_engine_create(kSr, 2, 128);
  assert(eng != nullptr);

  SeDspConfig cfg{};
  se_dsp_default_config(&cfg);
  cfg.headroom_trim_db = 0.0f;
  cfg.output_trim_db = 6.0f; /* Attempted positive post-limiter trim -> MUST clamp to 0.0 dB */
  cfg.eq_enabled = 1u;
  cfg.eq_band_gains_db[5] = 12.0f; /* 1 kHz +12 dB */
  cfg.eq_band_gains_db[7] = 12.0f; /* 4 kHz +12 dB */
  cfg.leveler_enabled = 1u;
  cfg.balance_strength = 0.70f;
  cfg.max_boost_db = 9.0f;
  cfg.max_cut_db = 12.0f;
  cfg.comp_enabled = 1u;
  cfg.comp_threshold_dbfs = -18.0f;
  cfg.comp_ratio = 4.0f;
  cfg.comp_knee_db = 6.0f;
  cfg.comp_attack_ms = 5.0f;
  cfg.comp_release_ms = 80.0f;
  cfg.limiter_enabled = 1u;
  cfg.limiter_ceiling_dbfs = -1.0f;
  cfg.limiter_release_ms = 50.0f;
  assert(se_audio_engine_apply_config(eng, &cfg) == SE_OK);

  const float ceil_lin = std::pow(10.0f, -1.0f / 20.0f);
  std::vector<float> in(256), out(256);
  double ph1 = 0.0, ph4 = 0.0;
  const double inc1 = (2.0 * kPi * 1000.0) / static_cast<double>(kSr);
  const double inc4 = (2.0 * kPi * 4000.0) / static_cast<double>(kSr);

  bool saw_post_eq_over_zero = false;
  float worst_comp_gr = 0.0f;
  float worst_lim_gr = 0.0f;
  float max_out_abs = 0.0f;

  for (int blk = 0; blk < 200; ++blk) {
    /* Quiet-to-loud transient step at blk == 80 so leveler boosts first, then EQ+burst hits comp+limiter */
    const float amp = (blk < 80) ? 0.02f : 0.45f;
    for (uint32_t f = 0; f < 128; ++f) {
      const float wave = amp * (0.6f * static_cast<float>(std::sin(ph1)) +
                                0.4f * static_cast<float>(std::sin(ph4)));
      ph1 += inc1;
      ph4 += inc4;
      in[f * 2 + 0] = wave;         /* L = 2 * R */
      in[f * 2 + 1] = 0.5f * wave;
    }
    se_audio_engine_process_block(eng, in.data(), out.data(), 128);

    for (uint32_t f = 0; f < 128; ++f) {
      const float al = std::fabs(out[f * 2 + 0]);
      const float ar = std::fabs(out[f * 2 + 1]);
      max_out_abs = std::max(max_out_abs, std::max(al, ar));
      assert(al <= ceil_lin + 1e-4f);
      assert(ar <= ceil_lin + 1e-4f);
      if (ar > 1e-3f) {
        assert(std::fabs((out[f * 2 + 0] / out[f * 2 + 1]) - 2.0f) < 1e-3f);
      }
    }

    SeMeterFrame mf{};
    assert(se_audio_engine_read_meters(eng, &mf) == SE_OK);
    if (mf.post_eq_over_zero != 0u) saw_post_eq_over_zero = true;
    worst_comp_gr = std::min(worst_comp_gr, mf.compressor_gr_db);
    worst_lim_gr = std::min(worst_lim_gr, mf.limiter_gr_db);
  }

  assert(saw_post_eq_over_zero);
  assert(worst_comp_gr < -3.0f);
  assert(worst_lim_gr < -0.5f);

  se_audio_engine_destroy(eng);
  std::cout << "[PASS] phase2_combined_eq_comp_limiter_ac_chain: post_eq_over_zero=1, "
            << "worst_comp_gr=" << worst_comp_gr << " dB, worst_lim_gr=" << worst_lim_gr
            << " dB, max_out_abs=" << max_out_abs << " (ceiling=" << ceil_lin
            << "), stereo 2:1 ratio preserved\n";
}

/* Phase 3: Six Factory Profiles & Atomic Live Switching */
void test_phase3_factory_profiles() {
  SeAudioEngine* eng = se_audio_engine_create(48000, 2, 128);
  assert(eng != nullptr);
  std::vector<float> in(256, 0.1f), out(256, 0.0f);

  for (uint32_t id = 0; id <= SE_PROFILE_NIGHT_LOW_VOLUME; ++id) {
    SeDspConfig preset{};
    assert(se_profile_get_factory_preset(id, &preset) == SE_OK);
    if (id == SE_PROFILE_MUSIC_NATURAL) {
      /* Music / Natural intentionally disables adaptive leveling by default */
      assert(preset.leveler_enabled == 0u);
      assert(preset.balance_strength == 0.0f);
    } else {
      assert(preset.leveler_enabled == 1u);
      assert(preset.balance_strength > 0.0f);
    }
    assert(se_audio_engine_apply_config(eng, &preset) == SE_OK);
    se_audio_engine_process_block(eng, in.data(), out.data(), 128);
    for (float s : out) {
      assert(std::isfinite(s));
    }
  }
  SeDspConfig invalid{};
  assert(se_profile_get_factory_preset(99, &invalid) == SE_ERR_INVALID_ARG);

  se_audio_engine_destroy(eng);
  std::cout << "[PASS] phase3_factory_profiles: all 6 factory presets validated & atomically applied\n";
}

/* Phase 4: Paired WAV PCM Recording + Pause/Resume + Sidecar Metadata + TSan Concurrency Stress */
void test_phase4_recording_and_concurrency() {
  g_meter_callbacks.store(0);
  SeAudioEngine* eng = se_audio_engine_create(48000, 2, 128);
  assert(eng != nullptr);

  SeDspConfig speech{};
  assert(se_profile_get_factory_preset(SE_PROFILE_SPEECH_PODCAST, &speech) == SE_OK);
  assert(se_audio_engine_apply_config(eng, &speech) == SE_OK);
  assert(se_audio_engine_set_meter_callback(eng, on_meter_frame, nullptr, 20) == SE_OK);
  assert(se_audio_engine_start_test_signal(eng) == SE_OK);

  const std::string out_dir = "/tmp/se_phase4_test_rec";
  std::string mkdir_cmd = "mkdir -p " + out_dir;
  assert(std::system(mkdir_cmd.c_str()) == 0);

  SeRecordingRequest req{};
  req.output_dir = out_dir.c_str();
  req.base_filename = "session_paired_24bit";
  req.track_selection = SE_REC_TRACK_PAIRED;
  req.sample_format = SE_REC_FORMAT_PCM24;
  req.route_mode = SE_ROUTE_TEST_SIGNAL;
  req.source_device_name = "Built-in Test Signal";
  req.output_device_name = "None";
  req.profile_id = "factory-speech-podcast";
  req.profile_name = "Speech / Podcast";

  assert(se_recorder_start(eng, &req) == SE_OK);

  /* Concurrent UI parameter switches + spectrum reads + meter polls during active recording */
  std::atomic<bool> done{false};
  std::thread ui_stress([&]() {
    for (int i = 0; !done.load(std::memory_order_acquire) && i < 200; ++i) {
      SeDspConfig p{};
      se_profile_get_factory_preset(static_cast<uint32_t>(i % 6), &p);
      se_audio_engine_apply_config(eng, &p);
      SeMeterFrame mf{};
      se_audio_engine_read_meters(eng, &mf);
      if (i % 10 == 0) {
        SeSpectrumSnapshot sp{};
        se_audio_engine_read_spectrum(eng, &sp);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  assert(se_recorder_pause(eng) == SE_OK);
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  assert(se_recorder_resume(eng) == SE_OK);
  std::this_thread::sleep_for(std::chrono::milliseconds(250));

  done.store(true, std::memory_order_release);
  ui_stress.join();

  assert(se_recorder_stop(eng, nullptr) == SE_OK);
  SeRecordingStatus st{};
  assert(se_recorder_get_status(eng, &st) == SE_OK);
  assert(st.active == 0u);
  assert(st.frames_written > 10000u);
  assert(st.dropped_frames == 0u);

  assert(se_audio_engine_stop_test_signal(eng) == SE_OK);
  assert(se_audio_engine_set_meter_callback(eng, nullptr, nullptr, 20) == SE_OK);
  se_audio_engine_destroy(eng);

  /* Validate RIFF/WAVE headers & sidecar JSON on disk */
  auto verify_wav = [&](const std::string& path) -> std::vector<uint8_t> {
    std::ifstream ifs(path, std::ios::binary);
    assert(ifs.is_open());
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    assert(bytes.size() > 44u);
    assert(std::memcmp(bytes.data(), "RIFF", 4) == 0);
    assert(std::memcmp(bytes.data() + 8, "WAVE", 4) == 0);
    assert(std::memcmp(bytes.data() + 36, "data", 4) == 0);
    uint32_t data_sz = static_cast<uint32_t>(bytes[40]) |
                       (static_cast<uint32_t>(bytes[41]) << 8) |
                       (static_cast<uint32_t>(bytes[42]) << 16) |
                       (static_cast<uint32_t>(bytes[43]) << 24);
    assert(data_sz + 44u == bytes.size());
    return bytes;
  };

  auto raw_bytes = verify_wav(out_dir + "/session_paired_24bit_raw.wav");
  auto proc_bytes = verify_wav(out_dir + "/session_paired_24bit_processed.wav");
  /* Raw and processed tracks must differ (proving distinct pre/post-DSP taps) */
  assert(raw_bytes != proc_bytes);

  std::ifstream meta_ifs(out_dir + "/session_paired_24bit.meta.json");
  assert(meta_ifs.is_open());
  std::string meta_txt((std::istreambuf_iterator<char>(meta_ifs)), std::istreambuf_iterator<char>());
  assert(meta_txt.find("\"trackSelection\": \"paired\"") != std::string::npos);
  assert(meta_txt.find("\"bitDepth\": 24") != std::string::npos);

  std::cout << "[PASS] phase4_recording_and_concurrency: paired 24-bit WAV ("
            << st.frames_written << " frames, " << st.elapsed_seconds
            << " s, dropped=" << st.dropped_frames
            << "), distinct raw/processed taps & sidecar JSON verified\n";
}

}  // namespace

int main() {
  assert(se_audio_engine_abi_version() == SE_AUDIO_ENGINE_ABI_VERSION);
  std::cout << "Sound Equilibrium Phases 1-4 Native Engine Suite (ABI v"
            << se_audio_engine_abi_version() << ")\n";
  test_phase1_room_analyzer_fft();
  test_phase2_eq_matches_curve();
  test_phase2_dynamics_and_ab();
  test_phase2_leveler_room_noise_vs_gate();
  test_phase2_combined_eq_comp_limiter_ac_chain();
  test_stream_bridge_formats_resampler_and_ring();
  test_phase3_factory_profiles();
  test_phase4_recording_and_concurrency();
  std::cout << "ALL PHASES 1-4 NATIVE ENGINE TESTS PASSED\n";
  return 0;
}
