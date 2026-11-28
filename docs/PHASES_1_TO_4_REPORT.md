# Sound Equilibrium — Phases 1–4 Engineering & Verification Report (Rev 4)

**Date:** 2026-11-27  
**Repository:** `/home/user/sound_equilibrium`  
**Overall Status:** **Phases 1–4 are NOT yet end-to-end complete.** Portable C++17 DSP, FFT, WAV recording, sample-format conversion, resampling, and lock-free stream-bridge components are **`verified`** on Linux `x86_64`; Windows WASAPI live mic/output/loopback stream code and Flutter FFI/UI wiring are authored in source and remain **`pending`** Windows MSVC compilation, Flutter SDK checks, and real-device hardware verification.  
**Reference Files Integrity:** `/home/user/uploads/` and all prior archive files remain 100% untouched.  
**Phase 5 Status:** **DISABLED / GATED** (`se_win_is_phase5_virtual_route_enabled() == 0` in C++, `SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED` rejected with `SE_ERR_INVALID_STATE`, and `PlatformCapabilities.wholeComputerLiveProcessing.supported == false` on all platforms).

---

## 1. Environment & Toolchain Audit

Executed before implementation on `Linux e2b.local 6.1.189+ #1 SMP PREEMPT_DYNAMIC x86_64 GNU/Linux`:
- **Available:** `gcc`, `g++` (Debian `14.2.0-19`), `make`, `python3`, `git`.
- **Not Available:** `flutter`, `dart`, `cmake`, `ninja`, `clang`, `mingw32-gcc` / `x86_64-w64-mingw32-g++`, `wine`, Windows SDK / MSVC, Android NDK, `aplay`, `arecord`, `pw-cli`, `pactl`, physical audio hardware.

> **Verification Policy:** **`verified`** is used **only** for checks with reproducible logs actually executed on Linux `x86_64`. Windows WASAPI builds/hardware runs and Flutter static/unit/web checks remain **`pending`**.

---

## 2. Concise Milestone Status Table

| Feature Area | Status | Evidence or Missing Requirement |
|---|---|---|
| **Room Analyzer** | **partial** | **Verified (Linux `x86_64`):** `se_fft.hpp` 4096-pt Hann FFT & relative Low/Mid/High dBFS math (`phase1_room_analyzer_fft`). **Pending:** Flutter `SystemProfile`/session storage/Markdown export (`flutter analyze`, `flutter test`) and real microphone capture on Windows hardware. |
| **Flutter UI** | **pending** | Full desktop-first Material 3 UI, conditional Web guards, device selectors, stream-health badges, and noise-gate trade-off notice authored in `app/`; **`flutter pub get`, `flutter analyze`, and `flutter test` have not run** (Flutter SDK unavailable in sandbox). |
| **Windows microphone processing** | **pending** | Portable `se_stream_bridge.hpp` (PCM16/24/32/Float32 conversion, `44.1->48 kHz` resampler, lock-free `StereoStreamRing` overrun/underrun counters) **verified** on Linux `x86_64` (standard + TSan + ASan/UBSan). `se_wasapi_adapter.cpp` (`SE_ROUTE_MIC_MONITOR`, `IAudioClient3` shared period discovery, `IMMNotificationClient` + bounded 3-attempt recovery) & Dart FFI wiring authored, **pending Windows MSVC build & real mic hardware verification**. |
| **Physical output** | **pending** | WASAPI `IAudioRenderClient` playback thread (optional, MMCSS `"Pro Audio"`, format/rate conversion, silence on underrun, never changes Windows default devices) implemented in `se_wasapi_adapter.cpp` & wired in `NativeFfiAudioEngine`; **pending Windows MSVC build & speaker/headphone hardware verification**. |
| **Microphone recording** | **partial** | **Verified (Linux `x86_64`):** non-blocking SPSC WAV writer (`16-bit`/`24-bit`, `raw`/`processed`/`paired`) + `.meta.json` sidecar + pause/resume verified with synthetic test signal & stdlib `wave`/`json` (`dropped=0`, zero TSan races). **Pending:** real Windows WASAPI microphone capture -> WAV recording on hardware & Flutter Recording Library tests. |
| **Loopback recording** | **pending** | `SE_ROUTE_LOOPBACK_CAPTURE_ONLY` implemented in `se_wasapi_adapter.cpp` (`AUDCLNT_STREAMFLAGS_LOOPBACK`, structurally **capture & recording ONLY** with zero `IAudioRenderClient` / render path) & wired in Dart FFI; **pending Windows MSVC build & real-device loopback verification**. |
| **Web** | **unavailable** | `dart:ffi` does not run on Flutter Web. Conditional imports (`audio_engine_factory.dart`, `store_factory.dart`) route Web to `WebUnavailableAudioEngine` (all Web audio features marked unavailable) and `MemoryWebStore` (explicitly labeled temporary/session-only with reload-loss banner in `AppShell`; IndexedDB scoped for Phase 6). Web build check (`flutter build web`) is **pending** Flutter SDK. |
| **Phase 5 (Whole-Computer Processing)** | **disabled/gated** | Hard-disabled in C++ (`se_win_is_phase5_virtual_route_enabled() == 0`, `SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED` returns `SE_ERR_INVALID_STATE`) and Flutter (`PlatformCapabilities.wholeComputerLiveProcessing.supported == false`) until Windows 10/11 virtual-endpoint routing, crash/reboot recovery, and device-change checks pass on hardware. |

---

## 3. Level-Only Noise-Gate Verification & C++ Engine Profile Values

### A. Explicit Gate Trade-Off (Cannot Distinguish Speech from Noise by Level Alone)
The adaptive leveler gate in `native/engine/src/se_dynamics.hpp` compares a `15 ms` fast RMS detector against a single user-adjustable level threshold (`noise_gate_floor_dbfs`, `[-80.0, -30.0] dBFS`, `3.0 dB` closing hysteresis). Because it is a **level-only threshold**, it **cannot distinguish speech from room noise**:
- Any signal **below** the gate floor — including **very quiet speech** (e.g., `-49 dBFS` under the `-45 dBFS` Speech/Podcast floor) as well as quiet room noise (`-48 dBFS`) — is held/gated (`gate_active == 1`, `0.0 dB` boost).
- Any signal **at or above** the gate floor — including **steady room noise** (`-43 dBFS` under a `-45 dBFS` floor, or `-48 dBFS` under a `-50 dBFS` floor) — is treated as active (`gate_active == 0`) and **will be boosted** toward `-18.0 dBFS` up to `+max_boost_db`.
- The threshold remains user-adjustable in the Advanced Dynamics Drawer (`app/lib/presentation/live_balance/widgets/advanced_dynamics_drawer.dart`), which now displays an inline trade-off notice directly beneath the slider.

### B. Reproducible Linux `x86_64` Gate & Stream-Bridge Logs (`make test` / `make tsan` / `make asan`)
```text
[PASS] phase2_leveler_room_noise_vs_gate:
  (-48dBFS noise @ -50 floor => gate=0, gain=5.99502 dB);
  (-48dBFS noise @ -44 floor => gate=1, gain=0 dB);
  (-55dBFS noise @ -50 floor => gate=1, gain=0 dB);
  Speech(-45 floor): [
    noise -48 => gate=1, gain=0 dB;
    noise -43 => gate=0, gain=7.99208 dB;
    quiet speech -49 => gate=1, gain=0 dB;
    soft speech -36 => gate=0, gain=7.99208 dB
  ]
[PASS] phase2_combined_eq_comp_limiter_ac_chain:
  post_eq_over_zero=1, worst_comp_gr=-17.0303 dB, worst_lim_gr=-8.67886 dB,
  max_out_abs=0.891251 (ceiling=0.891251), stereo 2:1 ratio preserved
[PASS] stream_bridge_formats_resampler_and_ring:
  PCM16/24/32/Float32 & mono/6ch OK, 44.1k->48k 1kHz detected at 996.094 Hz,
  overrun/underrun counters & TSan bridge OK (rendered_blocks=299)
```

### C. C++ Engine Profile Values (`verified` on Linux `x86_64`) — Flutter Profile Parity `pending` Flutter Checks

*(The C++ presets in `native/engine/src/se_audio_engine.cpp` are compiled and tested on Linux `x86_64`. Matching Dart definitions exist in `app/lib/domain/models/sound_profile.dart`, but Flutter profile parity remains **`pending`** until `flutter analyze` and `flutter test` execute.)*

| Factory Profile | Leveler Default | Strength / Max Boost / Max Cut | Gate Floor | Compressor | Limiter Ceiling | Trade-Off & Rationale |
|---|---|---|---|---|---|---|
| **Balanced** | **ON** | `0.45` / `+6.0` / `12.0 dB` | `-50 dBFS` | `2.0:1 @ -18 dBFS` | `-1.0 dBFS` | General leveling; holds signals below `-50 dBFS` (steady noise >= `-50 dBFS` opens gate and boosts). |
| **Speech / Podcast** | **ON** | `0.60` / `+8.0` / `14.0 dB` | `-45 dBFS` | `3.0:1 @ -20 dBFS` | `-1.0 dBFS` | Level-only `-45 dBFS` gate suppresses/holds **both** steady room noise and very quiet speech below `-45 dBFS`, while boosting any noise or speech >= `-45 dBFS` (user-adjustable in Advanced Dynamics). |
| **Music / Natural** | **OFF by default** | `0.00` / `0.0` / `0.0 dB` | `-56 dBFS` | `1.5:1 @ -14 dBFS` | `-1.0 dBFS` | Preserves musical macro-dynamics and quiet passages; user may manually opt in to `Gentle` leveling live. |
| **Movie / Dialogue** | **ON** | `0.55` / `+7.0` / `16.0 dB` | `-50 dBFS` | `3.2:1 @ -22 dBFS` | `-1.0 dBFS` | Lifts quiet dialogue above `-50 dBFS` while containing loud peaks/explosions. |
| **Gaming / Clarity** | **ON** | `0.50` / `+6.0` / `14.0 dB` | `-50 dBFS` | `2.5:1 @ -19 dBFS` | `-1.0 dBFS` | Keeps positional cues/comms audible while controlling sharp spikes. |
| **Night / Low Volume** | **ON (Strong)** | `0.70` / `+9.0` / `18.0 dB` | `-50 dBFS` | `4.0:1 @ -24 dBFS` | `-2.0 dBFS` | Tightest containment for quiet late-night listening. |

---

## 4. Windows WASAPI Integration Implemented (Source-Authored; Pending Windows Build & Hardware Checks)

Implemented across `native/engine/src/se_stream_bridge.hpp`, `native/platform/windows/{se_wasapi_adapter.h,se_wasapi_adapter.cpp}`, and `app/lib/infrastructure/audio/native_ffi_engine.dart`:
- **No silent default-device changes:** Reads current Windows defaults strictly read-only (`is_default` badge); never calls `IPolicyConfig` or changes OS default endpoints.
- **Shared-mode low-latency periods:** Queries `IAudioClient3::GetSharedModeEnginePeriod` and initializes via `IAudioClient3::InitializeSharedAudioStream` at the driver's supported minimum period where available, falling back to `IAudioClient::Initialize` shared mode.
- **Sample-format & rate conversion:** Supports `Float32`, `PCM16`, packed `PCM24`, and `PCM32` (`WAVEFORMATEX` + `WAVEFORMATEXTENSIBLE`), mono/stereo/multichannel fold/zero-fill, and zero-allocation continuous linear resampling when capture/render mix rates differ from the engine rate (`48 kHz`).
- **RT hygiene & queue telemetry:** Zero locks, heap allocations, file I/O, UI calls, or unbounded retries inside capture/render loops; queue overruns, dropped capture frames, and underruns are reported atomically via `se_win_stream_get_stats()` and forwarded to `se_audio_engine_report_xrun()`.
- **Device loss & bounded recovery:** `IMMNotificationClient` + `AUDCLNT_E_DEVICE_INVALIDATED` trigger clean RT exit, immediate Phase 4 WAV finalization with `"audio_device_disconnected"`, and at most `3` bounded recovery attempts (500 ms backoff) on the non-RT supervisor thread before settling in `SE_WIN_STATE_DEVICE_LOST`.
- **Loopback strictly capture/record-only:** `SE_ROUTE_LOOPBACK_CAPTURE_ONLY` structurally has zero `IAudioRenderClient` and zero playback output path.
- **Honest test-signal separation:** Built-in synthetic test signal is typed `AudioDeviceKind.testSignal` and flagged with a `SYNTHETIC TEST SIGNAL (NOT LIVE DEVICE)` badge so it is never presented as live hardware audio.

### Exact Windows & Cross-Target Checks Still Pending
1. **Windows MSVC DLL build (`se_audio_engine.dll`):**
   ```powershell
   cmake -S native/platform/windows -B build-win -G "Visual Studio 17 2022" -A x64
   cmake --build build-win --config Release
   ```
   *(Also verifies `static_assert(std::atomic<T>::is_always_lock_free)` on Windows x64; ARM64, Android `arm64-v8a`/`armeabi-v7a`, and macOS remain **`pending`** until compiled on their respective toolchains.)*
2. **Flutter desktop & Web validation:**
   ```powershell
   cd app
   flutter pub get
   flutter analyze
   flutter test
   flutter build web
   ```
3. **Windows 10/11 real-device hardware checks:**
   - Enumerate active mics/speakers via `se_win_enumerate_devices` (confirm `IAudioClient3` period reporting & unchanged Windows default devices).
   - Exercise `SE_ROUTE_MIC_MONITOR` with real microphone + headphones/speakers (including mismatched 44.1 kHz mic -> 48 kHz output, live meters, unity bypass, loudness-matched A/B, and `raw`/`processed`/`paired` WAV recording).
   - Unplug USB mic/headset mid-stream and mid-recording -> verify clean WAV finalization (`"audio_device_disconnected"`), bounded 3-attempt recovery, zero deadlock, and UI `Device Lost` state.
   - Exercise `SE_ROUTE_LOOPBACK_CAPTURE_ONLY` on a playing physical output -> verify WAV capture works across audio and silent intervals with zero replay/echo.
   - Full end-to-end limiter invariant (including inter-sample true-peak / platform stream behavior) remains **`pending`** real-device verification.
   - Confirm `se_win_is_phase5_virtual_route_enabled() == 0` and Phase 5 remains disabled in UI until all Phase 5 Windows virtual-endpoint, crash/reboot recovery, and device-change checks pass separately.
