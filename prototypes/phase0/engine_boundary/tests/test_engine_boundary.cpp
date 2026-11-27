#include "se_engine.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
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

void test_stereo_link_and_limiter_ceiling() {
  SeEngine* eng = se_engine_create(48000, 2, 128);
  assert(eng != nullptr);

  SeControlParams p{};
  se_engine_default_params(&p);
  p.bypass = 0;
  p.balance_strength = 0.6f;
  p.limiter_ceiling_db = -1.0f; /* ~0.89125 linear */
  assert(se_engine_set_params(eng, &p) == SE_OK);

  /* Asymmetric stereo transient: L = 1.5 (above 0 dBFS), R = 0.5 (ratio 3:1).
   * Stereo-linked limiting MUST preserve exact L/R ratio of 3.0 and clamp L <= ceiling. */
  std::vector<float> in(256), out(256, 0.0f);
  for (uint32_t f = 0; f < 128; ++f) {
    in[f * 2 + 0] = 1.5f;
    in[f * 2 + 1] = 0.5f;
  }

  se_engine_process_block(eng, in.data(), out.data(), 128);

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
  std::cout << "[PASS] stereo_link_and_limiter_ceiling: L/R ratio preserved & peaks clamped <= -1.0 dBFS\n";
}

void test_silence_noise_gate_no_runaway_boost() {
  SeEngine* eng = se_engine_create(48000, 2, 128);
  assert(eng != nullptr);

  SeControlParams p{};
  se_engine_default_params(&p);
  p.bypass = 0;
  p.balance_strength = 1.0f;
  p.max_boost_db = 12.0f;
  assert(se_engine_set_params(eng, &p) == SE_OK);

  /* Feed 2 seconds of -70 dBFS floor noise (below -55 dBFS gate). */
  std::vector<float> in(256, 0.0003f), out(256, 0.0f);
  for (int blk = 0; blk < 750; ++blk) {
    se_engine_process_block(eng, in.data(), out.data(), 128);
  }

  SeMeterSnapshot m{};
  assert(se_engine_read_meters(eng, &m) == SE_OK);
  assert(std::fabs(m.applied_dynamic_gain_db) < 0.05f);

  se_engine_destroy(eng);
  std::cout << "[PASS] silence_noise_gate: applied_dynamic_gain_db=" << m.applied_dynamic_gain_db
            << " dB (no runaway boost in silence)\n";
}

void test_simulated_rt_and_async_telemetry() {
  g_main_tid = std::this_thread::get_id();
  g_cb_count.store(0);
  g_cb_last_seq.store(0);

  SeEngine* eng = se_engine_create(48000, 2, 128); /* 2.667 ms quantum */
  assert(eng != nullptr);
  assert(se_engine_set_meter_callback(eng, on_meter_snapshot, nullptr, 25) == SE_OK);
  assert(se_engine_start_simulated_rt(eng) == SE_OK);

  /* Let it run for 350 ms active, toggle bypass mid-stream, run 150 ms more. */
  std::this_thread::sleep_for(std::chrono::milliseconds(350));

  SeMeterSnapshot active_snap{};
  assert(se_engine_read_meters(eng, &active_snap) == SE_OK);

  SeControlParams p{};
  assert(se_engine_get_params(eng, &p) == SE_OK);
  p.bypass = 1;
  assert(se_engine_set_params(eng, &p) == SE_OK);
  std::this_thread::sleep_for(std::chrono::milliseconds(150));

  SeMeterSnapshot bypass_snap{};
  assert(se_engine_read_meters(eng, &bypass_snap) == SE_OK);

  assert(se_engine_stop_simulated_rt(eng) == SE_OK);
  assert(se_engine_set_meter_callback(eng, nullptr, nullptr, 25) == SE_OK);

  const int callbacks = g_cb_count.load();
  assert(callbacks >= 10);
  assert(bypass_snap.bypassed == 1u);
  assert(bypass_snap.frames_processed > 16000u);
  /* 128 frames @ 48 kHz = 2667 us budget. DSP block should stay far below budget. */
  assert(bypass_snap.callback_max_us < 1000.0);

  std::cout << "[PASS] simulated_rt_and_telemetry: callbacks=" << callbacks
            << ", frames=" << bypass_snap.frames_processed
            << ", cb_last_us=" << bypass_snap.callback_last_us
            << ", cb_max_us=" << bypass_snap.callback_max_us
            << ", xruns=" << bypass_snap.xrun_count << "\n";

  se_engine_destroy(eng);
}

}  // namespace

int main() {
  assert(se_engine_abi_version() == SE_ENGINE_ABI_VERSION);
  std::cout << "Sound Equilibrium Phase 0 Engine Boundary Harness (ABI v"
            << se_engine_abi_version() << ")\n";
  test_unity_bypass();
  test_stereo_link_and_limiter_ceiling();
  test_silence_noise_gate_no_runaway_boost();
  test_simulated_rt_and_async_telemetry();
  std::cout << "ALL PHASE 0 ENGINE BOUNDARY TESTS PASSED\n";
  return 0;
}
