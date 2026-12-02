# ADR-0001 (Amended): Sound Equilibrium Audio Engine Architecture & Windows Route Decision

- **Status:** Amended after Phase 0 Architecture Review — **Phase 5 Strictly Gated** on Live Windows 10/11 End-to-End Hardware Verification
- **Date:** 2026-11-27 (Revision 2)
- **Phase:** Phase 0 (Feasibility & Architecture Gate)
- **Primary Target:** Windows 10/11 (x64)
- **Secondary Feature Slices:** Android, Web

---

## 1. Claim Status Taxonomy & Master Verification Matrix

Every engineering claim in this ADR carries one of four explicit statuses:

- **`verified`**: Compiled, executed, and observed directly in the current environment with reproducible commands and captured output.
- **`source-reviewed`**: Inspected directly in primary documentation or pinned upstream source code (not runtime-executed here).
- **`pending Windows verification`**: Prototype source and test protocol exist, but require a Windows 10/11 hardware host with Visual Studio / Windows SDK and active audio endpoints to compile and verify.
- **`blocked`**: Cannot be executed in the current Linux sandbox due to missing OS/SDK/toolchain/signing prerequisites.

| Area / Claim | Status | Basis / Reference |
|---|---|---|
| Portable C++17 engine core compiles cleanly (`-Wall -Wextra -Werror`) and exports C ABI `v1` (`se_engine.h`) | **`verified`** | Built & run on Linux x64 (`g++ 14.2.0`); see Section 9 & `docs/PHASE0_VERIFICATION.md` |
| Lock-free `TripleBuffer<T>` control/meter exchange is C++17 race-free, bounded O(1), and non-blocking on RT thread | **`verified`** | Formal C++17 memory-model proof (Section 3.3) + ThreadSanitizer (`-fsanitize=thread`) & ASan/UBSan stress pass |
| Unity bypass, stereo-linked gain, non-negative `maxCutDb`/`maxBoostDb`, dual-detector silence gate hold/decay, and post-gain limiter ceiling invariant | **`verified`** | Automated C++17 unit tests in `tests/test_engine_boundary.cpp` |
| Cross-language C-ABI shared-library loading & off-RT async listener callback (`ctypes` modeling `NativeCallable.listener`) | **`verified`** | `tests/test_ffi_ctypes.py` against `libse_engine.so` |
| Linux-only DSP block throughput (100,000 blocks) & 5.0 s simulated-RT run | **`verified`** | Executed on Linux container (`make bench`); strictly separated from Windows hardware latency (Section 9) |
| Microsoft EV certificate, Partner Center registration, Attestation vs WHCP/HLK, and Preproduction signing rules | **`source-reviewed`** | Inspected directly on Microsoft Learn (`hardware-program-register`, `code-signing-reqs` updated 2026-04-14, `driver-signing-offerings`, `code-signing-attestation`) |
| Microsoft SysVAD sample behavior (`savedata.cpp` wave logging path & HLK offload/loopback exceptions) | **`source-reviewed`** | Inspected directly at pinned `microsoft/Windows-driver-samples` commit `1fd430c78971c31b624b0773bbea825d8b480d55` |
| Candidate library licenses (WASAPI OS SDK, `miniaudio` MIT-0/PD, `PortAudio` MIT, Google `Oboe` Apache-2.0, VB-CABLE Donationware/Commercial) | **`source-reviewed`** | Primary license headers / official licensing pages |
| Windows WASAPI prototype (`wasapi_route_prototype.cpp`) runtime `IAudioClient3::GetSharedModeEnginePeriod` query, bridge routing, and loopback-only separation | **`source-reviewed`** / **`pending Windows verification`** | C++17 source prepared; cannot compile or run without Windows 10/11 + Windows SDK |
| Dart `dart:ffi` `NativeCallable.listener` binding (`se_engine_ffi.dart`) execution in Flutter desktop runner | **`source-reviewed`** / **`blocked`** | Static contract reviewed against `se_engine.h`; Flutter/Dart SDK not installed in Linux sandbox |
| Provisional Virtual-Endpoint (e.g., VB-CABLE) route: licensing clearance, install/uninstall, app-crash recovery, device unplug/replug, reboot/sleep, bypass, restore, and end-to-end latency | **`pending Windows verification`** / **`blocked`** | No Windows 10/11 host, virtual audio endpoint driver, or physical audio loopback rig in sandbox |
| First-party EV/WHCP-signed Windows virtual audio driver | **`blocked`** | Requires EV certificate, Entra ID org enrollment in Windows Hardware Developer Program, WDK build, and HLK/WHCP certification |

---

## 2. Phase Gating Decision & Whether Phases 1–4 Can Proceed Independently

1. **Phase 5 (Windows Whole-Computer Live Processing) remains STRICTLY GATED.** No system-wide Windows processing feature may be built into product screens or advertised until `prototypes/phase0/windows_wasapi_route` and the provisional virtual-endpoint lifecycle checklist (Section 4.2) pass end-to-end on real Windows 10/11 hardware.
2. **Can Phases 1–4 proceed independently?** **YES — with explicit verification boundaries:**
   - **Phases 1–3** (clean Flutter application shell, Room Analyzer, portable C++17 10-band EQ + adaptive leveler + compressor + limiter + matched-loudness A/B, and versioned `SoundProfile` v1 persistence + 6 factory profiles + Custom editor) and **Phase 4 Microphone/Line WAV recording** (bounded lock-free queue + worker thread + `.meta.json` sidecar) have **zero architectural dependency** on the Phase 5 whole-computer virtual endpoint route.
   - **Required honesty boundary during Phases 1–4:** Any platform-native feature requiring Windows WASAPI hardware (live mic monitoring in Phase 2, selected-output loopback recording in Phase 4) or Flutter desktop execution (`dart:ffi`) must remain explicitly marked **`pending Windows verification`** until compiled and verified on a Windows 10/11 host with Flutter and Visual Studio.
3. **Smallest Honest First Release (Fallback Scope if Phase 5 remains gated):** Ship Phases 1–4 only — Room Analyzer (relative dBFS) + Live Mic/Line Dynamic Balancing & Headphone Monitoring + Local WAV Recording (Raw / Processed / Paired) + Windows Selected-Output Loopback Recording (clearly labeled **Capture / Record Only — Not System-Wide Processing**).

---

## 3. Flutter ↔ Native Boundary & Race-Free Concurrency Design

### 3.1 Why `SeqLockBox` Was Replaced (`verified`)

The initial Phase 0 prototype used a `SeqLockBox<T>` that performed concurrent non-atomic reads (`T tmp = data_`) alongside non-atomic writes (`data_ = value`) guarded by sequence counters and fences. Under the C++17 memory model (`[intro.races]`), concurrent non-atomic access to the same memory location where at least one access is a write is **formally a data race (Undefined Behavior)** — even if torn reads are subsequently discarded.

### 3.2 Replacement: Formally Race-Free, Wait-Free Bounded O(1) `TripleBuffer<T>` (`verified`)

`prototypes/phase0/engine_boundary/src/se_engine.cpp` replaces `SeqLockBox<T>` with a **Single-Producer / Single-Consumer `TripleBuffer<T>`**:

- **Storage:** Three disjoint cache-line-aligned slots `T slots_[3]` plus one `std::atomic<uint8_t> shared_` (bits `0..1` hold the middle slot index in `{0, 1, 2}`; bit `2` is `kDirtyBit`), producer-owned `uint8_t write_idx_`, and consumer-owned `uint8_t read_idx_`.
- **Ownership Invariant:** At every instant, `{write_idx_, shared_ & 0x03, read_idx_}` is a permutation of `{0, 1, 2}`.
- **Producer `publish(const T& value)`:**
  1. Writes `slots_[write_idx_] = value` (exclusive access — neither `read_idx_` nor `shared_` references `write_idx_`).
  2. Executes a single `shared_.exchange(write_idx_ | kDirtyBit, std::memory_order_acq_rel)` and assigns `write_idx_ = prev & 0x03`.
- **Consumer `consume()`:**
  1. Performs a single relaxed load `shared_.load(std::memory_order_relaxed)`.
  2. If `kDirtyBit` is set, executes a single `shared_.exchange(read_idx_, std::memory_order_acq_rel)` and assigns `read_idx_ = prev & 0x03`.
  3. Returns `const T&` to `slots_[read_idx_]` (exclusive access).

### 3.3 C++17 Memory-Model Race-Freedom & Bounded RT Proof (`verified`)

1. **Bounded & Non-Blocking on RT Audio Thread:** Both `param_tb.consume()` (called at start of `se_engine_process_block`) and `meter_tb.publish(snap)` (called at end of `se_engine_process_block`) execute **at most one atomic `exchange`**, with **zero mutexes, zero spin loops, zero CAS retry loops, zero heap allocations, and zero syscalls**. Execution is strictly **wait-free O(1)**.
2. **All Concurrently Accessed Fields Are Race-Free:**
   - `param_tb`: Non-RT UI callers serialize writes under `param_writer_mutex` (establishing single-producer ordering); the RT thread is the sole consumer. `se_engine_get_params()` reads `last_written_params` under `param_writer_mutex` without touching `param_tb` consumer slots.
   - `meter_tb`: The RT thread is the sole producer (`meter_tb.publish()` touches zero mutexes). Non-RT readers (`se_engine_read_meters()` and the 30 Hz telemetry thread) serialize `meter_tb.consume()` under `meter_reader_mutex` (establishing single-consumer ordering).
   - Every other cross-thread scalar (`xrun_count`, `reported_latency_ms`, `meter_interval_ms`, `telemetry_running`, `sim_rt_running`) is `std::atomic<T>`.
   - Release-acquire synchronization on `shared_.exchange(..., std::memory_order_acq_rel)` establishes formal *synchronizes-with* / *happens-before* edges across every slot transfer, ensuring producer writes happen-before consumer reads and consumer reads happen-before subsequent slot reuse by the producer.
3. **Empirical Sanitizer Verification (`verified`):** Compiled and passed `make tsan` (`-fsanitize=thread`) and `make asan` (`-fsanitize=address,undefined`) under multi-threaded concurrent stress (`test_concurrent_race_free_stress`: 2 concurrent param-writer threads + 1 meter-polling reader thread + 30 Hz telemetry thread + simulated RT audio thread) with **zero data races and zero UB**.

#### 3.3.1 Target-Specific C++17 Atomic Lock-Free Guarantees (`verified` on x86_64; compile-time enforced on all targets)

To guarantee that no real-time audio callback can ever silently fall back to a runtime mutex inside `libatomic` on any supported target architecture, the production native engine (`native/engine/`) restricts all RT-path atomics to **32-bit-or-smaller types** and enforces lock-freedom at compile time with `static_assert`:

| Atomic Field (RT Path) | C++ Type | Windows x64 / Linux x64 | Android ARM64 (`aarch64`) | Android ARMv7 / x86 (32-bit) | Enforcement |
|---|---|---|---|---|---|
| `TripleBuffer<T>::shared_` | `std::atomic<uint8_t>` | Always lock-free (`LOCK XCHG`) | Always lock-free (`LDAXR`/`STLXR` or `SWPAL`) | Always lock-free (`LDREXB`/`STREXB`) | `static_assert(std::atomic<uint8_t>::is_always_lock_free)` |
| `SpscRingBuffer::write_idx_`, `read_idx_` | `std::atomic<uint32_t>` | Always lock-free | Always lock-free | Always lock-free | `static_assert(std::atomic<uint32_t>::is_always_lock_free)` |
| `xrun_count`, `rec_dropped_frames`, `rec_active` | `std::atomic<uint32_t>` | Always lock-free | Always lock-free | Always lock-free | `static_assert(std::atomic<uint32_t>::is_always_lock_free)` |
| `reported_latency_ms` | `std::atomic<float>` (replaces `double` on RT path) | Always lock-free | Always lock-free | Always lock-free (avoids 64-bit `double` lock fallback on 32-bit targets) | `static_assert(std::atomic<float>::is_always_lock_free)` |

*(Note: 64-bit counters such as `frames_processed` and `sequence` are owned exclusively by the single RT audio thread as plain non-atomic `uint64_t` and published inside `TripleBuffer<SeMeterSnapshot>`, so they never require 64-bit atomic RMW instructions.)*

### 3.4 Threading Diagram

```text
Flutter UI Isolate (Dart)
  ├── se_engine_set_params() ──► [param_writer_mutex] ──► TripleBuffer<SeControlParams>::publish()
  │                                                               │ (wait-free O(1) acq_rel)
  │                                                               ▼
  │                                        RT Audio Callback Thread (ZERO locks/allocs/Dart calls)
  │                                          se_engine_process_block()
  │                                                               │ (wait-free O(1) acq_rel)
  │                                                               ▼
  └── NativeCallable.listener ◄── 30 Hz Telemetry Thread ◄── [meter_reader_mutex] ◄── TripleBuffer<SeMeterSnapshot>
      (non-RT thread only)                                   ▲
                                   se_engine_read_meters() ──┘
```

---

## 4. Windows Whole-Computer Audio Route Comparison & Provisional Status

### 4.1 Route Comparison (`source-reviewed`)

| Criterion | Option A: First-Party Virtual Audio Driver (SysVAD/PortCls) | Option B (PROVISIONAL Target for Phase 5): User-Consented Signed Virtual Endpoint + WASAPI Bridge | Option C (REJECTED): Windows Audio Processing Object (APO — SFX/MFX/EFX) | Option D (REJECTED for Live Processing; ACCEPTED for Phase 4 Recording): WASAPI Loopback |
|---|---|---|---|---|
| **Processes what desktop apps hear?** | Yes (apps → virtual output → engine → physical output). | Yes (identical topology via signed virtual cable). | Yes (runs inline inside `audiodg.exe`). | **No** — taps post-mix playback heading to physical speakers; replaying causes echo/feedback. |
| **Signing & Distribution Gate (`source-reviewed`)** | Requires EV cert + Microsoft Entra ID Partner Center Hardware enrollment + WHCP/HLK certification for production/Windows Update (Attestation is testing-only). See Section 5. | Relies on an existing Microsoft-signed virtual audio cable (e.g., VB-CABLE). **NOT release-ready until licensing, install, crash recovery, device-change, reboot, bypass, and restore are verified on Windows.** | Official Windows 11 APOs require CAPX API compliance + HLK (`Device.Audio.APO.WinPEConformance`) and cannot freely target arbitrary third-party hardware IDs via Extension INF. Unofficial registry injection requires `DisableProtectedAudioDG = 1` (breaks DRM/protected audio) and clashes with vendor APOs. | Standard user-mode WASAPI (`AUDCLNT_STREAMFLAGS_LOOPBACK`). |
| **Bypass & Recovery Risk** | Clean engine bypass + default-device restore; still requires crash-recovery handling if app terminates while virtual device is Windows default. | Clean engine bypass + default-device restore; **must prove app-crash recovery & reboot behavior** (if app dies while virtual cable is Windows default, playback is silent until restored). | High risk: broken COM/registry state in `audiodg.exe` can silence physical endpoints until registry keys are restored and `audiosrv` restarted. | Read-only capture (no routing change). |

### 4.2 Provisional Status of the VB-CABLE / Virtual-Endpoint Route (`pending Windows verification`)

The VB-CABLE virtual-endpoint route is **explicitly PROVISIONAL — NOT release-ready**. Before Phase 5 may be authorized or marketed, **all seven** of the following gates must be exercised and passed on Windows 10/11 hardware:

1. **Licensing clearance:** Legal/distribution compliance with VB-Audio licensing (`source-reviewed` at `https://vb-audio.com/Services/licensing.htm`: VB-CABLE is Donationware; AS-IS distribution is permitted only when end users clearly see VB-CABLE as a VB-Audio application and can donate/license; professional/organizational deployments require volume licenses; VB-CABLE A+B/C+D cannot be bundled). No silent bundling or rebranding.
2. **Clean install & uninstall:** Verified on Windows 10 and Windows 11 (x64) with Secure Boot and HVCI enabled.
3. **App-crash / forced-kill recovery:** Kill Sound Equilibrium via Task Manager (`taskkill /F`) while Windows default output is routed to the virtual cable. Document exact recovery architecture (e.g., lightweight external watchdog or explicit startup-recovery + tray/manual restore flow so the user is never stranded with silent audio).
4. **Device changes (`IMMNotificationClient`):** Unplug/disable USB/Bluetooth/HDMI speakers mid-stream, confirm clean stop without deadlock, replug, and verify recovery.
5. **Reboot & sleep/hibernate resume:** Verify Windows playback state after reboot/wake when Sound Equilibrium is not running (must not leave the PC silently routed to an unbridged virtual cable).
6. **Instant unity bypass:** Verify audible dry passthrough without clicks or doubled playback.
7. **Restore-previous-devices:** Verify deterministic rollback to the user's pre-session physical playback endpoint.

---

## 5. Clarified Microsoft EV Certificate, Driver Submission & Pinned SysVAD Analysis (`source-reviewed`)

### 5.1 Current Microsoft Driver Signing Requirements (`source-reviewed`)

Verified directly against Microsoft Learn (`hardware-program-register`, `code-signing-reqs` last updated `2026-04-14`, `driver-signing-offerings`, `code-signing-attestation`):

1. **Hardware Developer Program Enrollment (`hardware-program-register`):**
   - Requires an organization Microsoft Entra ID **global administrator** account, a designated **legal contact** able to sign agreements, company identity/D-U-N-S verification, and uploading a valid **Extended Validation (EV) code-signing certificate** from a Microsoft-approved CA.
2. **Certificate Usage on Submissions (`code-signing-reqs`):**
   - The Partner Center Hardware dashboard account **must have at least one valid EV certificate associated with it** at the time of submission (required for both Attestation and WHCP submissions).
   - While Microsoft strongly recommends signing individual submissions with an EV certificate, individual CAB/HLKX submissions may be signed with any SHA-2 (`/fd sha256`) Authenticode certificate registered to the Partner Center account.
3. **Production vs. Testing Signing Offerings (`driver-signing-offerings`, `code-signing-attestation`):**
   - **WHCP (HLK-tested & dashboard-signed):** Recommended for production public releases and **required** to publish drivers to **Windows Update for retail audiences**. Produces a Windows Certified driver trusted across supported OS versions.
   - **Attestation Signing:** Officially positioned by Microsoft **for testing scenarios only** (Windows 10 Desktop and later; no HLK test run required). Attestation-signed drivers **cannot be published to retail Windows Update** (only test flights via **CoDev** or **Test Registry Key / Surface SSRK**), are **not Windows Certified**, do not support DUA, and do not emit ELAM or Windows Hello PE attributes.
   - **Preproduction Signing:** Allows early bring-up with Secure Boot and HVCI enabled **only on explicitly provisioned test devices**; not trusted on retail machines.

### 5.2 Pinned SysVAD Sample Audit (`source-reviewed`)

- **Repository:** `https://github.com/microsoft/Windows-driver-samples`
- **Pinned Commit:** **`1fd430c78971c31b624b0773bbea825d8b480d55`** (committed `2025-01-15T17:32:38Z`, `[audio/sysvad] Use C++17 (#1247)`)
- **Inspected file behavior at pinned commit:**
  - `audio/sysvad/savedata.cpp` (lines 40–44): `CSaveData` writes host/offload audio streams to disk under `\DriverData\Audio_Samples\Sysvad\STREAM...` (`DEFAULT_FILE_FOLDER1 = L"\\DriverData\\Audio_Samples"`, `DEFAULT_FILE_FOLDER2 = L"\\DriverData\\Audio_Samples\\Sysvad"`, `DEFAULT_FILE_NAME = L"\\DriverData\\Audio_Samples\\Sysvad\\STREAM"`, `HOST`/`OFFLOAD` suffixes) via `ZwCreateFile`/`ZwWriteFile`. Any production derivative must strip all kernel disk-writing code for privacy and compliance. *(Corrects an inaccurate secondary-source path cited in Revision 1.)*
  - `audio/sysvad/README.md` (HLK testing section): Explicitly documents that SysVAD does not implement real audio mixing, simulates capture/loopback by generating a sine tone, and is **expected to fail the HLK Hardware Offload of Audio Processing Test** on offload endpoints (missing mixer/volume/mute/peak meter nodes) and loopback endpoints (sine tone instead of real stream mixing).
  - `audio/sysvad/README.md` (Setup the target computer): Manual deployment of unsigned/test-signed builds requires `bcdedit /set TESTSIGNING ON` and suspending Secure Boot/BitLocker — strictly a development/test workflow, unsuitable for retail users.

---

## 6. DSP Architecture Review: Silence Gate, Sign Conventions, EQ Headroom & Limiter Order

### 6.1 Sign Conventions (`verified` in `se_engine.h` / `se_engine.cpp`)

To eliminate mixed-sign errors across UI, JSON serialization, and DSP:
- **`maxBoostDb >= 0.0`** (`[0.0, 12.0]` dB): non-negative magnitude of maximum upward dynamic gain.
- **`maxCutDb >= 0.0`** (`[0.0, 24.0]` dB): non-negative magnitude of maximum downward dynamic attenuation (applied internally as `clamp(desired_gain_db, -max_cut_db, +max_boost_db)`).
- **`outputTrimDb <= 0.0`** (`[-24.0, 0.0]` dB): attenuation-only post-limiter trim.

### 6.2 Replacing Fixed `-55 dBFS` Gate with Dual-Detector Activity-Gated Silence Handling (`verified`)

A fixed `-55 dBFS` threshold fails in two common cases: (a) quiet acoustic/mic signals dipping below `-55 dBFS` lose leveling abruptly, and (b) noisy laptop/room mics with `-48 dBFS` ambient floor sit above `-55 dBFS` and get boosted during pauses. Furthermore, using only a slow RMS follower for gating causes upward gain pumping while the slow envelope decays into silence.

**Amended Specification (implemented in `se_engine.cpp` and verified by `test_silence_gate_hysteresis_and_smooth_decay`):**
1. **Configurable floor:** `noise_gate_floor_dbfs` exposed in `SeControlParams` (`[-80.0, -30.0]` dBFS, conservative default `-50.0 dBFS`, editable in Advanced controls).
2. **Dual-time-constant detector:**
   - **Fast activity detector (`15 ms` RMS)** controls gate open/close with **`3.0 dB` hysteresis** (opens at `>= floor`, closes at `< floor - 3.0 dB`). Prevents chattering on borderline signals and closes before the slow leveler can pump decaying tails.
   - **Slow program-level tracker (`300 ms` RMS)** drives leveler gain **and freezes immediately when the gate closes**, so pauses never drag the loudness estimate downward.
3. **Safe silence behavior:**
   - Below gate floor, hold current gain frozen for **`250 ms`** (prevents syllable-gap pumping on natural speech).
   - If silence continues past `250 ms`, smoothly decay `dynamic_gain_lin` toward **`1.0` (`0 dB` unity)** with a **`1500 ms` time constant** — zero clicks, zero runaway boost in silence or ambient noise.
4. **Strength Presets, Reference Level & Downstream Dynamics Coordination (`verified` in `native/engine/`):**
   - **Target reference level:** `-18.0 dBFS` relative digital RMS (explicitly **not** broadcast LUFS; no ITU-R BS.1770 claim is made unless a full K-weighted integrated loudness meter is implemented).
   - **User-facing Balance Strength mapping** (kept strictly distinct from EQ bars):
     - `Gentle`: `strength = 0.25`, `maxBoostDb = 4.0`, `maxCutDb = 8.0`
     - `Balanced` (default): `strength = 0.45`, `maxBoostDb = 6.0`, `maxCutDb = 12.0`
     - `Strong`: `strength = 0.70`, `maxBoostDb = 9.0`, `maxCutDb = 16.0`
     - Custom/Advanced exposes continuous `strength [0.0, 1.0]`, `maxBoostDb [0.0, 12.0]`, `maxCutDb [0.0, 24.0]`, `attackMs [20, 500]` (default `80 ms` for cuts), `releaseMs [100, 2000]` (default `400 ms` for boosts), and `noiseGateFloorDbfs [-80, -30]` (default `-50 dBFS`).
   - **Role split between Leveler, Compressor, and Final Limiter:**
     - **Adaptive Leveler:** Slow (`300 ms` RMS tracker, `80/400 ms` gain smoothing) gradual macro-loudness riding within one source.
     - **Stereo-Linked Compressor (Phase 2):** Faster short-term dynamic control (`threshold [-36, 0] dBFS`, `ratio [1.0, 10.0]`, soft `knee [0, 12] dB`, `attack [1, 100] ms`, `release [20, 1000] ms`, stereo-linked peak/RMS detection).
     - **Final Safety Limiter:** Instant-attack stereo-linked peak ceiling (`[-6.0, -0.1] dBFS`, `release [10, 500] ms`) catching peaks after ALL gain-adding stages (pre-EQ trim, positive EQ bands, leveler boost, compressor makeup).
   - **Loudness-Matched Dry/Processed A/B Comparison:** Tracks smoothed dry RMS vs processed RMS (`300 ms` window). When `ab_mode == DRY_MATCHED`, applies an attenuation-only trim (or bounded match gain `<= 0 dB` relative to ceiling, clamped through the safety ceiling) so toggling Dry vs Processed compares tonal/dynamic quality at matched perceived loudness without bias or clipping.

### 6.3 Positive EQ Headroom & Post-Gain Limiter Ordering (`verified` invariant; EQ biquad bank deferred to Phase 2)

```text
Selected Input (float32)
  └──► Pre-EQ Headroom Trim ([-24, +12] dB)
         └──► 10-Band EQ ([-12, +12] dB per band; Phase 2 float32 biquads)
                └──► Bounded Stereo-Linked Adaptive Leveler ([-maxCutDb, +maxBoostDb])
                       └──► Stereo-Linked Compressor (Phase 2)
                              └──► FINAL SAFETY LIMITER (ceiling [-6.0, -0.1] dBFS)
                                     └──► Attenuation-Only Output Trim ([-24.0, 0.0] dB)
                                            └──► Output
```

**Enforced Invariants:**
1. **Internal 32-bit float headroom:** All internal DSP operates in IEEE `float32`, preventing intermediate integer clipping when positive EQ boosts (`+6` to `+12 dB`) sum on hot input signals.
2. **Pre-EQ Headroom Management:** Default `input_trim_db = -1.0 dB`; in Phase 2/3, factory profiles with positive EQ bands carry explicit conservative `headroomTrimDb`, and custom EQ editing will expose pre-EQ headroom + intermediate post-EQ peak telemetry so users see when positive EQ drives the limiter hard.
3. **Post-Gain Limiter Invariant (`verified`):** Every stage capable of adding positive gain (input trim, positive EQ bands, leveler upward boost, compressor makeup gain) sits **strictly before** the Final Safety Limiter. Post-limiter `output_trim_db` is clamped to **`<= 0.0 dB`** (attenuation only, e.g., for loudness-matched A/B attenuation), guaranteeing that processed output peaks never exceed `limiter_ceiling_db` (verified by `test_stereo_link_and_post_gain_limiter_invariant`, including `+12 dB` input trim and attempted `+6 dB` output trim).

---

## 7. Platform Capability Matrix & Core Data Model

### 7.1 Platform Capability Matrix (`source-reviewed`)

| Capability | Windows 10/11 (Primary) | Android (Slice) | Web (Slice) | Web Hosting (e.g. Railway) |
|---|---|---|---|---|
| Room Analyzer (Mic FFT, Relative dBFS, Sessions, Report) | Full (WASAPI capture) | Full (Oboe / AAudio + `RECORD_AUDIO`) | Where `getUserMedia` + Web Audio permitted | Static UI only; zero local audio access |
| Mic / Line Live Balancing + Monitoring | Full (`IAudioClient3` shared) | Supported (Oboe; headphones advised) | `AudioWorklet` where browser permits | N/A |
| Local WAV Recording (Raw / Processed / Paired) | Full (bounded SPSC queue + worker + `.meta.json`) | Full (local storage + `.meta.json`) | Downloadable WAV blob | N/A |
| Selected-Output Loopback Recording (Capture Only) | Full (`AUDCLNT_STREAMFLAGS_LOOPBACK`) | Conditional (`AudioPlaybackCapture` API 29+, user consent, source apps may block) | Conditional (`getDisplayMedia`, user-selected, may lack audio track) | N/A |
| Whole-Computer Live Processing | **PROVISIONAL / GATED Phase 5** (Virtual Endpoint + WASAPI Bridge) | Not Supported | Not Supported | Not Supported |

### 7.2 Versioned Data Model Summary (`source-reviewed` schema v1)

- **Room Analyzer (`SystemProfile`, `AnalyzerSession`, `PositionSample`):** Strictly separate from sound-effect profiles; all spectrum readings tagged `calibrationStatus: "uncalibrated_relative_dbfs"` (never SPL or LUFS).
- **Sound Balancing (`SoundProfile` v1):**
  - Fixed 10 EQ bands: `[31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000]` Hz.
  - Factory profiles (`isFactory: true`, read-only): `Balanced`, `Speech / Podcast`, `Music / Natural`, `Movie / Dialogue`, `Gaming / Clarity`, `Night / Low Volume`.
  - Standardized fields: `headroomTrimDb` (`[-24, +12]`), `outputTrimDb` (`[-24, 0]`), `leveler.maxBoostDb` (`[0, 12]`), `leveler.maxCutDb` (`[0, 24]`), `leveler.noiseGateFloorDbfs` (`[-80, -30]`, default `-50`), `limiter.ceilingDbfs` (`[-6.0, -0.1]`).
- **Recording (`Recording` v1 sidecar `.meta.json`):** Stores route mode, devices, track selection (`raw`/`processed`/`paired`), WAV PCM format, full `SoundProfile` v1 snapshot, dropped frames / queue overflows, clipping flags, and interruption reason.

---

## 8. Runtime WASAPI Period Discovery & Latency Goals (`pending Windows verification`)

Windows WASAPI shared-mode periodicities are hardware- and driver-dependent (`source-reviewed` via Microsoft Learn `low-latency-audio`). Accordingly:

1. **Runtime Query Required:** `prototypes/phase0/windows_wasapi_route/src/wasapi_route_prototype.cpp` queries `IAudioClient3::GetSharedModeEnginePeriod()` at runtime for every endpoint (`min`, `fundamental`, `default`, `max` frames and ms) in both `--list` and `--mode bridge`, initializing `InitializeSharedAudioStream` with the driver's reported minimum period and falling back to `IAudioClient::Initialize` at the driver's default period when unavailable.
2. **Latency Figures Are Design Goals Only (NOT Verified Measurements):**

| Route / Stage | Design Goal (Low-Latency Driver) | Design Goal (10 ms Shared Driver) | Status |
|---|---|---|---|
| Capture WASAPI period (queried at runtime) | ~2.67–3.0 ms (driver-dependent) | ~10.0 ms | **`pending Windows verification`** |
| Drift-absorbing SPSC ring margin | ~2.67–5.0 ms | ~5.0–10.0 ms | **`pending Windows verification`** |
| DSP Core (`se_engine_process_block`) | < 0.25 ms (< 10% of 2.67 ms quantum) | < 0.50 ms | Linux-only measured (`p50 = 7.43 µs`); Windows **`pending Windows verification`** |
| Render WASAPI period (queried at runtime) | ~2.67–3.0 ms (driver-dependent) | ~10.0 ms | **`pending Windows verification`** |
| **End-to-End Physical Round-Trip Goal** | **<= 15 ms (goal)** | **<= 35 ms (goal)** | **`pending Windows verification`** (must be measured via physical/electrical impulse loopback on Windows 10/11) |

---

## 9. Separated Performance Evidence: Linux Measurements vs. Windows Status

### 9.1 Actually Measured on Linux (`verified` — Linux Sandbox Only)

- **Source files:** `prototypes/phase0/engine_boundary/include/se_engine.h`, `src/se_engine.cpp`, `tests/test_engine_boundary.cpp`
- **Environment:** `Linux e2b.local 6.1.189+ #1 SMP PREEMPT_DYNAMIC x86_64 GNU/Linux`, `g++ (Debian 14.2.0-19) 14.2.0`, `2 vCPU Intel(R) Xeon(R) Processor @ 2.60GHz` (unprivileged virtualized container; no RT kernel or MMCSS priority).
- **Reproducible commands:**
  ```bash
  cd prototypes/phase0/engine_boundary
  make clean && make test
  make tsan
  make asan
  make bench
  ```
- **Method 1 — Pure DSP Block Microbenchmark:** `1,000` warmup blocks + `100,000` consecutive active (non-bypassed) stereo blocks of `128` frames @ `48,000 Hz` (`266.67 seconds` of simulated stereo audio; quantum = `2,666.7 µs`). Measured wall-clock per call with `std::chrono::steady_clock`:
  - `min = 7.283 µs` | **`p50 = 7.429 µs`** | **`p95 = 19.115 µs`** | **`p99 = 40.931 µs`** | `max = 576.822 µs` *(note: max reflects container OS preemption tail on a non-RT Linux VM; Phase 0 DSP does not yet include the Phase 2 10-band biquad EQ or compressor).*
- **Method 2 — Simulated-RT Paced Run:** `5.0 seconds` wall-clock on a dedicated worker thread paced at `128` frames / `48,000 Hz` (`2,666.7 µs` per wakeup):
  - `frames_processed = 240,128` | `cb_last = 7.546 µs` | `cb_max = 41.502 µs` | `sim_xruns = 0`.
  - **Explicit Xrun Definition (Linux simulation only):** `steady_clock::now() > next_wakeup + block_period` (worker thread fell behind its scheduled quantum by `> 2.667 ms`). This does **not** measure Windows WASAPI hardware ring underruns/overruns.
- **Sanitizer Evidence:** `make tsan` (`-fsanitize=thread`) and `make asan` (`-fsanitize=address,undefined`) both exited `0` with zero reported races, leaks, or undefined behavior.

### 9.2 Windows 10/11 Runtime Results (`pending Windows verification` / `blocked`)

- **Windows WASAPI compile (`CMake` / MSVC):** `blocked` in Linux sandbox (`pending Windows verification`).
- **Windows `IAudioClient3` runtime period discovery & bridge latency:** `pending Windows verification`.
- **Windows WASAPI hardware xruns (ring overflow/underflow under MMCSS `"Pro Audio"`):** `pending Windows verification`.
- **Windows virtual-endpoint end-to-end route (including crash recovery, reboot, device change, bypass, restore):** `pending Windows verification`.

---

## 10. Library & Driver License Audit (`source-reviewed`)

| Component | Role | License | Status / Notes |
|---|---|---|---|
| Windows Core Audio / WASAPI (`IAudioClient3`, `IMMDeviceEnumerator`, MMCSS) | Windows capture, render, loopback | Windows OS / SDK | `source-reviewed`; zero external runtime dependency |
| `miniaudio` (`miniaudio.h` v0.11.x) | Optional cross-platform helper | MIT-0 or Public Domain | `source-reviewed` |
| `PortAudio` | Evaluated alternative (not chosen for Windows primary) | MIT | `source-reviewed` |
| Google `Oboe` | Phase 6 Android low-latency C++ I/O | Apache-2.0 | `source-reviewed` |
| Flutter SDK & `dart:ffi` | UI shell & FFI bridge | BSD-3-Clause | `source-reviewed` |
| VB-CABLE | Provisional Phase 5 virtual endpoint candidate | Donationware / Commercial Volume License (VB-Audio) | `source-reviewed`; **provisional** — requires explicit licensing compliance & Windows verification before shipping |
| Microsoft SysVAD (`1fd430c78971c31b624b0773bbea825d8b480d55`) | Future Option A reference driver | MS-PL | `source-reviewed`; requires stripping `savedata.cpp` logging, implementing real audio routing/mixing, EV cert, and WHCP/HLK certification |

---

## 11. Primary References (`source-reviewed`)

- Microsoft Learn — [Register for the Microsoft Windows Hardware Developer Program](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/hardware-program-register)
- Microsoft Learn — [Driver code signing requirements](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-reqs) (updated 2026-04-14)
- Microsoft Learn — [Driver signing options and best practices (WHCP, Attestation, Preproduction)](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/driver-signing-offerings)
- Microsoft Learn — [Attestation sign Windows drivers](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-attestation)
- Microsoft Learn — [Low Latency Audio (`IAudioClient3`)](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/low-latency-audio)
- Microsoft Learn — [Windows 11 APIs for Audio Processing Objects (CAPX & HLK)](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/windows-11-apis-for-audio-processing-objects)
- Microsoft `Windows-driver-samples` (pinned commit `1fd430c78971c31b624b0773bbea825d8b480d55`) — [`audio/sysvad/README.md`](https://raw.githubusercontent.com/microsoft/Windows-driver-samples/1fd430c78971c31b624b0773bbea825d8b480d55/audio/sysvad/README.md) & [`audio/sysvad/savedata.cpp`](https://raw.githubusercontent.com/microsoft/Windows-driver-samples/1fd430c78971c31b624b0773bbea825d8b480d55/audio/sysvad/savedata.cpp)
- VB-Audio — [Official Licensing & Distribution Terms](https://vb-audio.com/Services/licensing.htm)
- `miniaudio` — [`miniaudio.h` (MIT-0 / Public Domain)](https://raw.githubusercontent.com/mackron/miniaudio/master/miniaudio.h)
- Google `Oboe` — [`Oboe.h` (Apache-2.0)](https://google.github.io/oboe/_oboe_8h_source.html)


## Revision 3 — Consent-Gated Phase 5 Prototype Source (2026-12-02)

The original production gate remains in force: **Phase 5 is not production-qualified and must not be represented as verified** until the Windows 10/11 virtual-endpoint lifecycle checklist passes on real hardware. A consent-gated prototype implementation is now present on the `phase5-7` working branch so it can be compiled and validated. This does not waive the hardware gate or authorize a system-wide default-device switch.

Prototype safeguards: each activation requires a fresh application consent flag, explicit capture and render endpoint IDs, active endpoint checks, correct capture/render flow checks, and rejection of a shared endpoint. The app does not modify Windows default devices. The first PLM test must use a test tone directed to CABLE Input while OS defaults remain unchanged. A desktop-wide test requires separate user approval for a manual, reversible Windows default-playback switch and restoration. Until all physical acceptance tests and independent review pass, release builds must label this path experimental and Antseed must treat it as unverified.
