#include "se_engine.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

std::atomic<int> g_cb_count{0};
std::atomic<uint64_t> g_cb_last_seq{0};
std::thread::id g_main_tid;

void on_meter_snapshot(const SeMeterSnapshot* snap, void* /*user_data*/) {
  assert(snap != nullptr);
  assert(std::this_thread::get_id() != g_main_tid);
  g_cb_last_seq.store(snap->sequence, std::memory_order_relaxed);
  g_cb_count.fetch_add(1, std::memory_order_relaxed);
}

void test_unity_bypass() {
  SeEngine* eng = se_engine_create(48000, 2, 128);
  assert(eng != nullptr);

  SeControlParams p{};
  se_engine_default_params(&p);
  p.bypass = 1;
  assert(se_engine_set_params(eng, &p) == SE_OK);

  std::vector<float> in(256), out(256, -99.0f);
  for (size_t i = 0; i < in.size(); ++i) {
    in[i] = 0.25f * std::sin(0.1f * static_cast<float>(i));
  }
  se_engine_process_block(eng, in.data(), out.data(), 128);

  for (size_t i = 0; i < in.size(); ++i) {
    assert(in[i] == out[i]); /* Bit-exact unity bypass */
  }

  SeMeterSnapshot m{};
  assert(se_engine_read_meters(eng, &m) == SE_OK);
  assert(m.bypassed == 1u);
  assert(m.frames_processed == 128u);

  se_engine_destroy(eng);
  std::cout << "[PASS] unity_bypass: bit-exact dry passthrough verified\n";
}

void test_stereo_link_and_post_gain_limiter_invariant() {
  SeEngine* eng = se_engine_create(48000, 2, 128);
  assert(eng != nullptr);

  SeControlParams p{};
  se_engine_default_params(&p);
  p.bypass = 0;
  p.input_trim_db = 12.0f;       /* Maximum positive input gain */
  p.output_trim_db = 6.0f;       /* Attempt positive output trim -> MUST clamp to 0.0 dB */
  p.balance_strength = 0.8f;
  p.max_boost_db = 12.0f;
  p.limiter_ceiling_db = -1.0f;  /* ~0.89125 linear */
  assert(se_engine_set_params(eng, &p) == SE_OK);

  SeControlParams readback{};
  assert(se_engine_get_params(eng, &readback) == SE_OK);
  assert(readback.output_trim_db == 0.0f);

  /* Asymmetric stereo transient: L = 1.5, R = 0.5 (exact 3:1 ratio). */
  std::vector<float> in(256), out(256, 0.0f);
  for (uint32_t f = 0; f < 128; ++f) {
    in[f * 2 + 0] = 1.5f;
    in[f * 2 + 1] = 0.5f;
  }

  for (int blk = 0; blk < 20; ++blk) {
    se_engine_process_block(eng, in.data(), out.data(), 128);
  }

  const float ceiling_lin = std::pow(10.0f, -1.0f / 20.0f);
  for (uint32_t f = 0; f < 128; ++f) {
    const float yl = out[f * 2 + 0];
    const float yr = out[f * 2 + 1];
    assert(std::fabs(yl) <= ceiling_lin + 1e-4f);
    assert(std::fabs((yl / yr) - 3.0f) < 1e-4f);
  }

  SeMeterSnapshot m{};
  assert(se_engine_read_meters(eng, &m) == SE_OK);
  assert(m.input_clipped == 1u);
  assert(m.output_clipped == 0u);
  assert(m.limiter_gain_reduction_db < -1.0f);

  se_engine_destroy(eng);
  std::cout << "[PASS] stereo_link_and_post_gain_limiter_invariant: "
               "output_trim clamped <=0 dB, L/R ratio preserved, peaks <= -1.0 dBFS\n";
}

void test_max_cut_sign_convention() {
  SeEngine* eng = se_engine_create(48000, 2, 128);
  assert(eng != nullptr);

  SeControlParams p{};
  se_engine_default_params(&p);
  p.bypass = 0;
  p.input_trim_db = 0.0f;
  p.balance_strength = 1.0f;
  p.max_boost_db = 6.0f;
  p.max_cut_db = 6.0f; /* Non-negative magnitude: caps cut at -6.0 dB */
  assert(se_engine_set_params(eng, &p) == SE_OK);

  /* Drive sustained 0 dBFS stereo signal (~ -3 dBFS RMS -> well above -18 dBFS target) */
  std::vector<float> in(256), out(256, 0.0f);
  for (uint32_t f = 0; f < 128; ++f) {
    float s = 0.9f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(f) / 48000.0f);
    in[f * 2 + 0] = s;
    in[f * 2 + 1] = s;
  }
  for (int blk = 0; blk < 400; ++blk) {
    se_engine_process_block(eng, in.data(), out.data(), 128);
  }

  SeMeterSnapshot m{};
  assert(se_engine_read_meters(eng, &m) == SE_OK);
  assert(m.applied_dynamic_gain_db <= -5.5f && m.applied_dynamic_gain_db >= -6.05f);

  se_engine_destroy(eng);
  std::cout << "[PASS] max_cut_sign_convention: non-negative max_cut_db=6.0 applied as "
            << m.applied_dynamic_gain_db << " dB\n";
}

void test_silence_gate_hysteresis_and_smooth_decay() {
  SeEngine* eng = se_engine_create(48000, 2, 128);
  assert(eng != nullptr);

  SeControlParams p{};
  se_engine_default_params(&p);
  p.bypass = 0;
  p.input_trim_db = 0.0f;
  p.balance_strength = 1.0f;
  p.max_boost_db = 12.0f;
  p.noise_gate_floor_dbfs = -45.0f;
  assert(se_engine_set_params(eng, &p) == SE_OK);

  /* 1. Feed -52 dBFS ambient noise (below -45 dBFS floor): must NOT boost upward. */
  std::vector<float> quiet(256, 0.0025f), out(256, 0.0f);
  for (int blk = 0; blk < 500; ++blk) {
    se_engine_process_block(eng, quiet.data(), out.data(), 128);
  }
  SeMeterSnapshot m_quiet{};
  assert(se_engine_read_meters(eng, &m_quiet) == SE_OK);
  assert(m_quiet.gate_active == 1u);
  assert(std::fabs(m_quiet.applied_dynamic_gain_db) < 0.05f);

  /* 2. Feed -30 dBFS speech-like signal (above -45 dBFS): leveler boosts smoothly. */
  std::vector<float> speech(256, 0.0316f);
  for (int blk = 0; blk < 400; ++blk) {
    se_engine_process_block(eng, speech.data(), out.data(), 128);
  }
  SeMeterSnapshot m_speech{};
  assert(se_engine_read_meters(eng, &m_speech) == SE_OK);
  assert(m_speech.gate_active == 0u);
  assert(m_speech.applied_dynamic_gain_db > 4.0f);

  /* 3. Drop to digital silence for 100 ms (inside 250 ms hold window): gain holds without snapping or ramping up. */
  std::vector<float> silence(256, 0.0f);
  for (int blk = 0; blk < 38; ++blk) {
    se_engine_process_block(eng, silence.data(), out.data(), 128);
  }
  SeMeterSnapshot m_hold{};
  assert(se_engine_read_meters(eng, &m_hold) == SE_OK);
  assert(m_hold.applied_dynamic_gain_db <= m_speech.applied_dynamic_gain_db + 0.1f);

  /* 4. Continue silence for 6 seconds: gain smoothly decays back toward 0 dB unity. */
  for (int blk = 0; blk < 2250; ++blk) {
    se_engine_process_block(eng, silence.data(), out.data(), 128);
  }
  SeMeterSnapshot m_decayed{};
  assert(se_engine_read_meters(eng, &m_decayed) == SE_OK);
  assert(m_decayed.gate_active == 1u);
  assert(std::fabs(m_decayed.applied_dynamic_gain_db) < 0.5f);

  se_engine_destroy(eng);
  std::cout << "[PASS] silence_gate_hysteresis_and_smooth_decay: "
               "quiet=" << m_quiet.applied_dynamic_gain_db
            << " dB, speech=+" << m_speech.applied_dynamic_gain_db
            << " dB, post_silence=" << m_decayed.applied_dynamic_gain_db << " dB\n";
}

/*
 * Multi-threaded concurrency stress test for ThreadSanitizer (-fsanitize=thread)
 * and ASan/UBSan. Hammers control writes, control reads, meter reads, RT audio
 * callback, and async telemetry callbacks simultaneously.
 */
void test_concurrent_race_free_stress() {
  g_main_tid = std::this_thread::get_id();
  g_cb_count.store(0);
  g_cb_last_seq.store(0);

  SeEngine* eng = se_engine_create(48000, 2, 128);
  assert(eng != nullptr);
  assert(se_engine_set_meter_callback(eng, on_meter_snapshot, nullptr, 15) == SE_OK);
  assert(se_engine_start_simulated_rt(eng) == SE_OK);

  std::atomic<bool> stop_stress{false};

  /* Writer thread 1 & 2: rapidly mutate control parameters concurrently */
  auto writer_fn = [&](int id) {
    SeControlParams p{};
    se_engine_default_params(&p);
    for (int i = 0; !stop_stress.load(std::memory_order_acquire) && i < 2000; ++i) {
      p.bypass = static_cast<uint32_t>((i + id) % 2);
      p.balance_strength = 0.2f + 0.6f * static_cast<float>(i % 5) / 4.0f;
      p.noise_gate_floor_dbfs = -60.0f + static_cast<float>(i % 20);
      assert(se_engine_set_params(eng, &p) == SE_OK);
      SeControlParams check{};
      assert(se_engine_get_params(eng, &check) == SE_OK);
    }
  };

  /* Reader thread: rapidly polls meters concurrently with the telemetry thread */
  auto reader_fn = [&]() {
    SeMeterSnapshot snap{};
    while (!stop_stress.load(std::memory_order_acquire)) {
      assert(se_engine_read_meters(eng, &snap) == SE_OK);
      assert(snap.output_peak_dbfs_l <= 20.0f);
    }
  };

  std::thread w1(writer_fn, 0);
  std::thread w2(writer_fn, 1);
  std::thread r1(reader_fn);

  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  stop_stress.store(true, std::memory_order_release);

  w1.join();
  w2.join();
  r1.join();

  assert(se_engine_stop_simulated_rt(eng) == SE_OK);
  assert(se_engine_set_meter_callback(eng, nullptr, nullptr, 15) == SE_OK);

  SeMeterSnapshot final_snap{};
  assert(se_engine_read_meters(eng, &final_snap) == SE_OK);
  assert(g_cb_count.load() >= 5);
  assert(final_snap.frames_processed > 10000u);

  se_engine_destroy(eng);
  std::cout << "[PASS] concurrent_race_free_stress: callbacks=" << g_cb_count.load()
            << ", frames=" << final_snap.frames_processed << " (zero data races)\n";
}

/*
 * Reproducible Linux-only DSP microbenchmark + 5.0 s real-time-paced run.
 * Explicitly reports method, duration, percentiles, and simulated xrun definition.
 */
void run_linux_benchmark() {
  std::cout << "\n=== Linux-Only Reproducible Phase 0 DSP Benchmark ===\n";
  constexpr uint32_t kSr = 48000;
  constexpr uint32_t kCh = 2;
  constexpr uint32_t kBlockFrames = 128; /* 2.667 ms quantum */
  constexpr size_t kBlocks = 100000;     /* 266.67 seconds of audio */

  SeEngine* eng = se_engine_create(kSr, kCh, kBlockFrames);
  assert(eng != nullptr);
  SeControlParams p{};
  se_engine_default_params(&p);
  p.bypass = 0;
  assert(se_engine_set_params(eng, &p) == SE_OK);

  std::vector<float> in(kBlockFrames * kCh), out(kBlockFrames * kCh);
  for (uint32_t f = 0; f < kBlockFrames; ++f) {
    float s = 0.25f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(f) / kSr);
    in[f * 2 + 0] = s;
    in[f * 2 + 1] = s * 0.8f;
  }

  /* Warmup 1,000 blocks */
  for (size_t i = 0; i < 1000; ++i) {
    se_engine_process_block(eng, in.data(), out.data(), kBlockFrames);
  }

  std::vector<double> durations_us;
  durations_us.reserve(kBlocks);

  for (size_t i = 0; i < kBlocks; ++i) {
    auto t0 = std::chrono::steady_clock::now();
    se_engine_process_block(eng, in.data(), out.data(), kBlockFrames);
    auto t1 = std::chrono::steady_clock::now();
    durations_us.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
  }

  std::sort(durations_us.begin(), durations_us.end());
  auto pct = [&](double q) {
    size_t idx = static_cast<size_t>(q * static_cast<double>(durations_us.size() - 1));
    return durations_us[idx];
  };

  std::printf("Microbenchmark (Linux userspace, %zu blocks x %u frames @ %u Hz = %.2f s audio):\n",
              kBlocks, kBlockFrames, kSr,
              (static_cast<double>(kBlocks) * kBlockFrames) / static_cast<double>(kSr));
  std::printf("  min=%.3f us | p50=%.3f us | p95=%.3f us | p99=%.3f us | max=%.3f us (quantum=2666.7 us)\n",
              pct(0.0), pct(0.50), pct(0.95), pct(0.99), pct(1.0));
  se_engine_destroy(eng);

  /* 5.0-second real-time-paced simulated audio loop on Linux container */
  SeEngine* rt_eng = se_engine_create(kSr, kCh, kBlockFrames);
  assert(rt_eng != nullptr);
  assert(se_engine_start_simulated_rt(rt_eng) == SE_OK);
  std::this_thread::sleep_for(std::chrono::seconds(5));
  assert(se_engine_stop_simulated_rt(rt_eng) == SE_OK);

  SeMeterSnapshot rt_snap{};
  assert(se_engine_read_meters(rt_eng, &rt_snap) == SE_OK);
  std::printf("Simulated-RT Paced Run (5.0 s wall-clock, 128-frame/2.667 ms quantum, Linux container):\n");
  std::printf("  frames=%llu | cb_last=%.3f us | cb_max=%.3f us | sim_xruns=%u\n",
              static_cast<unsigned long long>(rt_snap.frames_processed),
              rt_snap.callback_last_us, rt_snap.callback_max_us, rt_snap.xrun_count);
  std::printf("  xrun_definition: steady_clock::now() > next_wakeup + 1 block_period (>2.667 ms overrun)\n");
  se_engine_destroy(rt_eng);
}

}  // namespace

int main(int argc, char** argv) {
  assert(se_engine_abi_version() == SE_ENGINE_ABI_VERSION);
  std::cout << "Sound Equilibrium Phase 0 Engine Boundary Harness (ABI v"
            << se_engine_abi_version() << ")\n";
  test_unity_bypass();
  test_stereo_link_and_post_gain_limiter_invariant();
  test_max_cut_sign_convention();
  test_silence_gate_hysteresis_and_smooth_decay();
  test_concurrent_race_free_stress();

  bool do_bench = false;
  for (int i = 1; i < argc; ++i) {
    if (std::string(argv[i]) == "--bench") do_bench = true;
  }
  if (do_bench) {
    run_linux_benchmark();
  }

  std::cout << "ALL PHASE 0 ENGINE BOUNDARY TESTS PASSED\n";
  return 0;
}
