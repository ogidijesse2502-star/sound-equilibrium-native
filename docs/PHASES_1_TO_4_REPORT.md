# Sound Equilibrium — Phases 1–4 Engineering & Verification Report (Rev 5)

**Date:** 2026-11-27  
**Repository:** `/home/user/sound_equilibrium`  
**Overall Status:** **Phases 1–4 are NOT yet end-to-end complete.** Portable C++17 DSP, FFT, RT-safe WAV recording/finalization, sample-format conversion, continuous resampling, lock-free stream bridge, and bounded clock-drift control math are **`verified`** on Linux `x86_64` (standard + TSan + ASan/UBSan); Windows WASAPI live mic/output/loopback stream code and Flutter FFI/UI wiring are authored in source and remain **`pending`** Windows MSVC/SDK compilation, Flutter SDK checks, and real-device hardware verification.  
**Reference Files Integrity:** `/home/user/uploads/` and all prior archive files remain 100% untouched.  
**Phase 5 Status:** **DISABLED / GATED** (`se_win_is_phase5_virtual_route_enabled() == 0` in C++, `SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED` rejected with `SE_ERR_INVALID_STATE`, and `PlatformCapabilities.wholeComputerLiveProcessing.supported == false` on all platforms).

---

## 1. Environment & Toolchain Audit

Executed on `Linux e2b.local 6.1.189+ #1 SMP PREEMPT_DYNAMIC x86_64 GNU/Linux`:
- **Available:** `gcc`, `g++` (Debian `14.2.0-19`), `make`, `python3`, `git`.
- **Not Available:** `flutter`, `dart`, `cmake`, `ninja`, `clang`, `mingw32-gcc` / `x86_64-w64-mingw32-g++`, `wine`, Windows SDK / MSVC, Android NDK, `aplay`, `arecord`, `pw-cli`, `pactl`, physical audio hardware.

> **Verification Policy:** **`verified`** is used **only** for checks with reproducible logs actually executed on Linux `x86_64`. Synthetic simulations never claim Windows hardware behavior is verified. Windows WASAPI builds/hardware runs and Flutter static/unit/web checks remain **`pending`**.

---

## 2. Concise Milestone Status Table

| Feature Area | Status | Evidence or Missing Requirement |
|---|---|---|
| **Room Analyzer** | **partial** | **Verified (Linux `x86_64`):** `se_fft.hpp` 4096-pt Hann FFT & relative Low/Mid/High dBFS math (`phase1_room_analyzer_fft`). **Pending:** Flutter `SystemProfile`/session storage/Markdown export (`flutter analyze`, `flutter test`) and real microphone capture on Windows hardware. |
| **DSP / Dynamics / Level-Only Gate** | **partial** | **Verified (Linux `x86_64`):** 10-band EQ curve match, loudness-matched A/B, combined EQ+comp+limiter AC chain, and Speech `-45 dBFS` level-only gate tests (`make test`, `make tsan`, `make asan`). **Pending:** full end-to-end hardware limiter invariant & Flutter profile parity (`flutter test`). |
| **Independent Clock-Drift Control** | **partial** | **Verified (Linux `x86_64` synthetic simulation ONLY):** `ClockDriftController` (`±500 ppm` clamp, `±150 ppm/s` slew, overdamped PI) + pull-based `StereoPullResampler` + `StereoStreamRing<16384>` (`341.33 ms @ 48 kHz`) tested across `+150 ppm`, `-150 ppm`, `44.1->48 kHz -80 ppm`, `±1500 ppm` saturation/xrun reporting, and 3-thread TSan concurrency. **Pending:** Windows MSVC build and physical two-device WASAPI hardware drift soak test. |
| **RT-Safe WAV Finalization** | **partial** | **Verified (Linux `x86_64`):** wait-free `se_recorder_signal_interrupted_rt()` (`0–6 us` RT atomic store), worker-thread drain & self-finalization on device loss (`5,120/5,120` queued frames saved), slow-writer overflow without RT blocking (`max_rt_block=45 us`, exact `written+dropped` accounting, whole-frame alignment), and disk-write-failure partial-WAV preservation (`writeError=true`, `partialFilePreserved=true`) under standard + TSan + ASan/UBSan + Python FFI (`wave`/`json`). **Pending:** real USB device unplug test on Windows hardware. |
| **Flutter UI** | **pending** | Desktop-first Material 3 UI, conditional Web guards, device selectors, route-specific recording capability checks, stream-health badges, and noise-gate trade-off notice authored in `app/`; **`flutter pub get`, `flutter analyze`, and `flutter test` have not run** (Flutter SDK unavailable in sandbox). |
| **Windows microphone processing** | **pending** | `se_wasapi_adapter.cpp` (`SE_ROUTE_MIC_MONITOR`, `IAudioClient3`, non-RT 20 ms `ClockDriftController` loop, `StereoPullResampler`, wait-free RT disconnect signal, bounded 3-attempt recovery) & Dart FFI wired; **pending Windows MSVC build & real mic hardware verification**. |
| **Physical output** | **pending** | WASAPI `IAudioRenderClient` pull-resampled playback thread (optional, MMCSS `"Pro Audio"`, pre-buffered to target fill, silence on underrun, never changes Windows default devices) authored in `se_wasapi_adapter.cpp`; **pending Windows MSVC build & speaker/headphone hardware verification**. |
| **Loopback recording** | **pending** | `SE_ROUTE_LOOPBACK_CAPTURE_ONLY` implemented in `se_wasapi_adapter.cpp` (`AUDCLNT_STREAMFLAGS_LOOPBACK`, structurally **capture & recording ONLY** with zero `IAudioRenderClient` / render path); **pending Windows MSVC build & real-device loopback verification**. |
| **Web** | **unavailable** | `dart:ffi` does not run on Flutter Web. Conditional imports isolate Web to `WebUnavailableAudioEngine` and `MemoryWebStore` (explicitly labeled temporary/session-only with reload-loss banner; IndexedDB scoped for Phase 6). `flutter build web` is **pending** Flutter SDK. |
| **Phase 5 (Whole-Computer Processing)** | **disabled/gated** | Hard-disabled in C++ (`se_win_is_phase5_virtual_route_enabled() == 0`, `SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED` returns `SE_ERR_INVALID_STATE`) and Flutter (`PlatformCapabilities.wholeComputerLiveProcessing.supported == false`). |

---

## 3. Correctness Risk #1 — Independent Capture & Playback Clocks

### A. Nominal Sample-Rate Conversion vs. Crystal Clock Drift
- **Nominal Sample-Rate Conversion (SRC)** converts between two known, fixed nominal sample rates (for example, `44,100 Hz` microphone capture into a `48,000 Hz` DSP engine, exact ratio `44100 / 48000 = 0.91875`). A static resampler handles nominal SRC, and when capture and render both report `48,000 Hz`, a static resampler assumes exact `1.000000` passthrough.
- **Crystal Clock Drift** occurs whenever capture and playback reside on **physically separate oscillators** (e.g., a USB microphone and motherboard/HDMI/Bluetooth speakers). Even when both endpoints report `48,000 Hz`, real quartz crystals differ by typically `±20` to `±150 ppm` (`48,000.0 Hz` vs. `48,007.2 Hz`). Over 10 minutes at `+100 ppm`, capture produces `2,880` extra frames (`60 ms`); without continuous adaptive rate tracking, any fixed-size bridge ring buffer will inevitably **overflow** (if capture is faster) or **underrun** (if render is faster).

### B. Chosen Drift-Control Architecture (`se_stream_bridge.hpp` + `se_wasapi_adapter.cpp`)
- **Why non-RT Ring-Occupancy PI Tracking (not RT `IAudioClock` polling):**
  - Calling COM/WASAPI device APIs such as `IAudioClock::GetPosition` inside real-time audio callbacks risks driver-level lock contention or kernel waits on USB/Bluetooth audio drivers.
  - Instead, a dedicated **non-RT 20 ms drift-control thread** reads `bridge_ring.available_frames()` (a single lock-free `std::atomic<uint32_t>::load()`), runs `se::ClockDriftController::update_from_occupancy()`, and publishes `effective_ratio_` to the RT render thread via a compile-time-verified lock-free `std::atomic<float>` (`is_always_lock_free`).
- **Ring Capacity & Target Occupancy:**
  - `StereoStreamRing<16384>`: **`16,384` stereo frames** = **`341.33 ms @ 48 kHz`** (`371.52 ms @ 44.1 kHz`, `170.67 ms @ 96 kHz`).
  - Default target fill: `target_fill = clamp(max(cap_period + ren_period + 512, 32 ms), 512, 6144)` = **`1,536` frames (`32.0 ms @ 48 kHz`)** nominal, leaving `~309 ms` upper overrun headroom and `32 ms` lower underrun cushion. The render thread pre-buffers silence up to `target_fill` (capped at 10 startup periods) before starting pull-resampling.
- **Bounded, Smoothed, Sample-Rate-Independent PI Controller:**
  - Fill error normalized to milliseconds (`err_ms = (smoothed_fill - target_fill) * 1000 / engine_rate_hz`) after a `500 ms` exponential smoothing filter (attenuates 10 ms packetization sawtooth by `>300x`).
  - Overdamped closed-loop dynamics (`omega_n = 0.09 rad/s`, `zeta = 1.1`, `Kp = 198.0 ppm/ms`, `Ki = 8.1 ppm/(ms·s)`) with conditional-integration anti-windup.
  - **Hard correction clamp:** **`±500 ppm` (`±0.05%`, ~0.86 cents pitch change)** — wide enough for consumer hardware crystal mismatch while bounding pitch shift and preventing runaway feedback.
  - **Slew-rate limit:** **`±150 ppm/s`** — prevents audible pitch glitches during OS scheduling jitter spikes.
- **Zero-Discard Pull-Based RT Resampling (`se::StereoPullResampler`):**
  - Replaces the previous render-thread `pop_buf` chunk-pop path (which popped `ceil(...) + 2` frames and discarded unconsumed frames).
  - Pulls exact stereo frames on demand via `StereoStreamRing::pop_one()` with continuous fractional phase in `[0.0, 1.0)`, zero discarded samples, and exact `record_underrun()` reporting if starved.

### C. Synthetic Long-Run Verification (Linux `x86_64` Simulation Only — Does NOT Verify Windows Hardware)
Executed under standard (`-O2`), ThreadSanitizer, and AddressSanitizer/UBSan builds:
```text
[PASS] synthetic_clock_drift (nominal_48k_plus_150ppm_120s): steady_fill=[1524,1576]/16384 (target=1536), applied_ppm=150.141, overruns=0 (dropped=0), underruns=0 (starved=0)
[PASS] synthetic_clock_drift (nominal_48k_minus_150ppm_120s): steady_fill=[1472,1537]/16384 (target=1536), applied_ppm=-149.98, overruns=0 (dropped=0), underruns=0 (starved=0)
[PASS] synthetic_clock_drift (mismatched_44k1_to_48k_minus_80ppm_60s): steady_fill=[1484,1542]/16384 (target=1536), applied_ppm=-77.8408, overruns=0 (dropped=0), underruns=0 (starved=0)
[PASS] synthetic_clock_drift (beyond_limit_plus_1500ppm_overrun): steady_fill=[1785,16144]/16384 (target=1536), applied_ppm=500, overruns=1724 (dropped=1724), underruns=0 (starved=0)
[PASS] synthetic_clock_drift (beyond_limit_minus_1500ppm_underrun): steady_fill=[0,1158]/16384 (target=1536), applied_ppm=-500, overruns=0 (dropped=0), underruns=391 (starved=391)
[PASS] synthetic_clock_drift_3thread_tsan: rendered=7679 frames, applied_ppm=-22.5 (race-free lock-free handoff)
```

---

## 4. Correctness Risk #2 — RT-Safe WAV Finalization After Device Loss, Overflow & Disk Failure

### A. Architecture & Failure-Mode Guarantees (`se_wav_recorder.hpp` + `se_wasapi_adapter.cpp`)
1. **Wait-Free RT Disconnect Signaling (`se_recorder_signal_interrupted_rt`):**
   - When capture stops or WASAPI reports `AUDCLNT_E_DEVICE_INVALIDATED`, the RT capture callback executes ONLY wait-free atomic stores (`accepting_rt_.store(0, release)` and `interrupt_code_.compare_exchange_strong(NONE, reason)`). **Zero locks, zero disk I/O, zero allocations, and zero waiting occur on the RT audio callback.**
2. **Worker-Thread Drain & Self-Finalization:**
   - Upon observing `interrupt_code_ != SE_REC_INTERRUPT_NONE` or `worker_stop_`, the background writer thread drains **every committed whole frame** remaining in `raw_ring_` and `proc_ring_`, patches WAV RIFF/data headers to exact byte lengths, flushes and closes WAV files, writes `<base>.meta.json` (recording `interruptedReason`, `droppedFrames`, `queueOverflows`, `writeError`, `partialFilePreserved`), and transitions `finalized_ = 1, active_ = 0`. Subsequent `se_recorder_stop()` calls from the non-RT supervisor safely join the worker without double-closing.
3. **Whole-Frame Alignment on Queue Overflow:**
   - `tap_rt_block()` checks `avail_frames = ring.available_write() / channels_` and pushes only whole interleaved frames so L/R channel alignment is never corrupted when a slow disk causes ring saturation. Every unpushed frame is atomically counted in `dropped_frames_` and `queue_overflows_` (`frames_written + dropped_frames == total_produced_frames`).
4. **Disk Write Failure & Recoverable Partial File Preservation:**
   - If `fwrite` returns short (e.g., disk full / I/O error), `WavRecorder` immediately disables RT taps (`accepting_rt_ = 0`), writes only complete whole frames within available space, counts undrained queued frames as `dropped_frames_`, **patches WAV RIFF/data headers to the exact byte length of frames committed before the failure**, flushes/closes cleanly so the partial WAV file remains valid and playable, and writes `.meta.json` with `"writeError": true`, `"partialFilePreserved": true`, and `"interruptedReason": "disk_write_error"`.

### B. Reproducible Linux `x86_64` Verification Logs (`make test` / `make tsan` / `make asan` / Python FFI)
```text
[PASS] wav_finalization_case_a_device_loss: wait-free RT signal (0 us) -> worker drained all 5120 queued frames & finalized paired WAV + .meta.json
[PASS] wav_finalization_case_b_overflow_slow_writer: written=256, dropped=4864, overflows=38 (sum=5120/5120, max_rt_block=45 us), whole-frame aligned valid WAV
[PASS] wav_finalization_case_c_disk_failure: preserved recoverable partial WAV (2048 frames / 8192 data bytes, dropped=4096), writeError=true, partialFilePreserved=true
[PASS] FFI Phases 1-4 (ABI v2): callbacks=20, paired 16-bit WAV decoded via stdlib wave & sidecar JSON verified
```

---

## 5. Level-Only Noise-Gate Verification & C++ Engine Profile Values

- **Explicit Trade-Off:** The adaptive leveler gate in `se_dynamics.hpp` is a **level-only threshold** (`noise_gate_floor_dbfs`, user-adjustable `[-80, -30] dBFS`, `3 dB` hysteresis) and cannot distinguish speech from noise. Under `Speech / Podcast` (`-45 dBFS`), signals below `-45 dBFS` (both room noise at `-48 dBFS` and quiet speech at `-49 dBFS`) are held (`gate=1, gain=0 dB`), while signals at or above `-45 dBFS` (including room noise at `-43 dBFS` and soft speech at `-36 dBFS`) open the gate and receive up to `+8.0 dB` boost.
- **`Music / Natural`:** Adaptive leveling is **OFF by default** (`leveler_enabled = 0`, `balance_strength = 0.0`).
- **C++ Preset Parity Verified on Linux `x86_64`; Flutter Profile Parity remains `pending` Flutter checks.**

---

## 6. Exact Verification Commands Executed (Linux `x86_64`) & Pending Target Checks

### Executed & Passed (`exit 0`, zero warnings/races/UB)
```bash
cd /home/user/sound_equilibrium/native/engine
make clean && make test && make tsan && make asan && make clean
```
- **Standard (`-O2 -Wall -Wextra -Werror`):** All 10 C++ test suites + `python3 tests/test_ffi_phases_1_to_4.py` passed.
- **ThreadSanitizer (`-fsanitize=thread`):** All 10 C++ test suites passed with zero data races (including 3-thread clock-drift handoff & concurrent RT recording + device-loss finalization).
- **AddressSanitizer + UBSan (`-fsanitize=address,undefined`):** All 10 C++ test suites passed with zero leaks or UB.

### Pending Checks & Required Environments
1. **Windows 10/11 MSVC + Windows SDK (`x64` / `ARM64`):**
   ```powershell
   cmake -S native/platform/windows -B build-win -G "Visual Studio 17 2022" -A x64
   cmake --build build-win --config Release
   ```
2. **Flutter 3.x / Dart 3.3+ SDK:**
   ```powershell
   cd app && flutter pub get && flutter analyze && flutter test && flutter build web
   ```
3. **Physical Windows 10/11 Audio Devices (Two Independent Devices Required for Hardware Drift Validation):**
   - Long-run (30+ minute) soak test with a USB microphone (`44.1` or `48 kHz`) routed to motherboard/HDMI/headset speakers (`48 kHz`) verifying real crystal clock drift stability, `drift_applied_ppm` telemetry, `queue_overruns == 0`, `queue_underruns == 0`, and unchanged Windows default devices.
   - Mid-recording physical USB microphone unplug confirming wait-free RT exit, complete WAV drain & finalization (`"audio_device_disconnected"`), bounded 3-attempt recovery, and zero hang.
   - Loopback capture-only verification (`SE_ROUTE_LOOPBACK_CAPTURE_ONLY`) confirming audio + silent intervals record cleanly with zero playback/echo.
   - Full end-to-end hardware limiter invariant verification and non-Linux atomic lock-free compile verification.
   - Phase 5 remains strictly disabled until all Windows 10/11 virtual-endpoint, reboot/crash recovery, and device-change checks pass.
