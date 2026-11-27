# ADR-0001: Sound Equilibrium Audio Engine Architecture & Windows Route Decision

- **Status:** Proposed — Pending Live Windows 10/11 Hardware Verification Gate
- **Date:** 2026-11-27
- **Phase:** Phase 0 (Feasibility & Architecture Gate)
- **Primary Target:** Windows 10/11 (x64)
- **Secondary Feature Slices:** Android, Web

---

## 1. Executive Summary & Phase 0 Gate Verdict

**Architectural Choice:**
1. **Shared Portable DSP & Engine Core (C++17 behind a Versioned C ABI `se_engine.h`):** All real-time audio processing (10-band EQ, bounded adaptive leveler, compressor, peak safety limiter, metering, dry/wet bypass, and bounded lock-free recording taps) runs in platform-independent C++17 outside Flutter UI code.
2. **Flutter ↔ Native Boundary (`dart:ffi` + Lock-Free Telemetry):** Control parameters cross from Flutter to the real-time callback via a wait-free sequence lock (`SeqLockBox`). Meters publish wait-free from the real-time thread and are forwarded to Flutter from a dedicated 30 Hz non-real-time telemetry thread compatible with Dart 3.1+ `NativeCallable.listener` (zero locks, zero allocations, zero Dart VM calls on the real-time audio thread).
3. **Windows Native Audio Layer:** Direct **WASAPI (`IAudioClient3` low-latency shared mode with `IAudioClient` 10 ms fallback)** for capture, playback, and explicitly separated loopback capture (`AUDCLNT_STREAMFLAGS_LOOPBACK`).
4. **Windows Whole-Computer Live Processing Route (Phase 5):** **Virtual Playback Endpoint + Native WASAPI Capture-to-Render Bridge** (Desktop Apps → Virtual Playback Endpoint → Engine captures paired Virtual Capture Endpoint → DSP Core → Selected Physical Output).
   - Abstracted behind a `VirtualEndpointProvider` interface.
   - **Recommended initial provisioning:** Guided detection & explicit user setup of an already Microsoft-signed Virtual Audio Endpoint (such as user-installed VB-CABLE, respecting VB-Audio's donationware/licensing terms) to avoid blocking the initial release on an Extended Validation (EV) code-signing certificate, Windows Hardware Developer Program enrollment, and WHQL/HLK certification.
   - **Upgrade path:** Replace or supplement with a first-party EV + Microsoft-signed virtual audio driver (derived from a stripped, HLK-passing SysVAD/PortCls implementation) when commercial signing budget is secured.

**Honest Phase 0 Gate Verdict:**
- **PROVEN IN SANDBOX:** Portable C++17 engine boundary, wait-free control/meter seqlock, bit-exact unity bypass, stereo-linked gain & peak safety ceiling limiter, silence noise-floor boost gate, C-ABI FFI shared-library loading, and off-RT async telemetry callbacks (`0.60 µs` typical / `21.96 µs` max callback time vs `2,667 µs` 128-frame @ 48 kHz budget, `0` xruns).
- **BLOCKED / NOT RUN IN SANDBOX:** Live Windows 10/11 WASAPI compilation and end-to-end desktop audio hardware routing (`wasapi_route_prototype.cpp`) could **not** be executed because this build environment runs **Linux x86_64** with no Windows OS, no WASAPI audio stack, no Visual Studio/WDK, and no EV code-signing certificate.
- **Decision Gate Rule:** **Do not advertise or begin Phase 5 (Windows whole-computer live processing)** until `prototypes/phase0/windows_wasapi_route` is compiled and verified end-to-end on a Windows 10/11 host (see `docs/PHASE0_VERIFICATION.md`).
- **Smallest Honest First Release (Fallback Scope):** If Windows virtual-endpoint provisioning or signing remains gated, ship **Phases 1–4**: Room Analyzer + Live Microphone/Line-In Dynamic Balancing & Headphone Monitoring + Local WAV Recording (Raw / Processed / Paired) + Windows Selected-Output Loopback Recording (explicitly labeled **Capture/Record Only — Not System-Wide Live Processing**).

---

## 2. Windows Whole-Computer Audio Route Comparison

Desktop applications on Windows send audio to a Render Endpoint managed by the Windows Audio Engine (`audiodg.exe`). To process *what applications play* before it reaches physical speakers/headphones — without doubled audio or echo — four architectural options were evaluated:

| Criterion | Option A: First-Party Virtual Audio Driver (SysVAD/PortCls) | Option B (CHOSEN for Initial Phase 5): Guided Microsoft-Signed Virtual Endpoint + WASAPI Bridge | Option C (REJECTED): Windows Audio Processing Object (APO — SFX/MFX/EFX) | Option D (REJECTED for Live Processing; ACCEPTED for Phase 4 Recording): WASAPI Loopback Only |
|---|---|---|---|---|
| **Processes what desktop apps hear?** | **Yes** — apps render to virtual speaker; engine processes once and renders to physical output. | **Yes** — identical topology to Option A via signed virtual cable endpoint. | **Yes** — runs inline inside `audiodg.exe` on physical endpoint. | **No** — taps post-mix audio *after* it is already heading to physical speakers. Replaying causes echo/doubling/feedback. |
| **Installation & Signing Gate** | **Hard blocker without budget:** Windows 10/11 x64 with Secure Boot requires an **EV Code Signing Certificate**, Windows Hardware Developer Program (Partner Center) account, and Microsoft Attestation Signing (direct installer) or WHQL/HLK (Windows Update). Stock Microsoft SysVAD sample has known HLK failures and logs audio to `C:\STREAM_HOST_*.wav` by default (must be stripped). Test signing (`bcdedit /set testsigning on`) disables Secure Boot and triggers game anti-cheat blocks. | **Immediately shippable on Secure Boot & HVCI:** Uses an existing Microsoft-signed virtual audio driver installed with explicit user consent (e.g., VB-CABLE). Zero test-signing mode, zero anti-cheat conflict. Licensing terms must be followed strictly (see Section 6). | **Severe distribution friction:** Officially requires signed Driver/Extension INF + Windows 11 CAPX compliance + HLK (`Device.Audio.APO.WinPEConformance`), and an ISV cannot freely bind Extension INFs to arbitrary third-party hardware IDs via Windows Update. Unofficial registry injection (Equalizer APO style) requires `DisableProtectedAudioDG = 1` (breaks DRM/protected audio), modifies `HKLM\...\MMDevices\...\FxProperties`, and breaks across Windows/Realtek/Dolby driver updates. | **None** — standard user-mode WASAPI API (`AUDCLNT_STREAMFLAGS_LOOPBACK`). |
| **User Privileges** | Admin required for driver install/uninstall. | Admin required once during third-party virtual cable install; normal user thereafter. | Admin required for COM registration + `HKLM` registry/INF changes + Audio Service restart. | Standard user. |
| **Bypass & Restore Safety** | High: instant unity bypass in engine; restore recorded previous default playback device on exit/recovery. | High: instant unity bypass in engine; restore recorded previous default playback device on exit/recovery; app never silently switches Windows defaults. | Medium/Risky: crashing or misconfiguring an APO in `audiodg.exe` can silence the physical endpoint until registry keys are restored and `audiosrv` restarted. | N/A (read-only capture). |
| **Added Latency** | ~10–25 ms typical (capture + SPSC ring + render; lower with `IAudioClient3`). | ~10–25 ms typical (capture + SPSC ring + render; lower with `IAudioClient3`). | Lowest (~3–10 ms inline inside `audiodg.exe`). | Capture latency only (no playback). |
| **Compatibility with Vendor Audio Suites (Realtek/Dolby/Nahimic)** | Clean isolation — does not chain or collide with vendor APOs on physical hardware. | Clean isolation — does not chain or collide with vendor APOs on physical hardware. | High clash risk — only one LFX/GFX (or ordered SFX/MFX/EFX) chain per endpoint; vendor driver updates frequently overwrite `FxProperties`. | Compatible. |

### Why Option B (with Upgrade Path to Option A) Wins

1. **Zero Security Degradation:** Never sets `DisableProtectedAudioDG = 1`, never asks users to turn off Secure Boot or enable Windows Test Signing.
2. **Honest Recoverability:** Physical speakers/headphones remain untouched at the OS driver level. Restoring normal audio is always a deterministic switch back to the saved physical render endpoint (plus in-engine unity bypass).
3. **Architecture Reuse:** The exact same C++17 WASAPI Bridge (`capture -> SPSC ring -> se_engine_process_block -> render`) handles Microphone/Line-in monitoring (Phase 2), Virtual Cable system routing (Phase 5), and seamlessly supports a future first-party EV/WHQL-signed virtual driver (Option A) with zero UI or DSP rewrite.

---

## 3. Signal Flow & Threading Architecture

### 3.1 Three Strictly Separated Signal Routes

```text
ROUTE 1 — Microphone / Line-In Live Balance & Monitoring (Windows, Android, Web where supported)
  Selected Mic / Line Input
     ├── [Tap A: Raw Meter / Raw WAV Queue (optional)]
     ├── [Room Analyzer FFT Ring (when Room Analyzer workspace active)]
     └── Headroom Trim -> 10-Band EQ -> Bounded Adaptive Leveler -> Compressor -> Peak Limiter -> Output Trim
                                                               ├── [Tap B: Processed Meter / Processed WAV Queue]
                                                               └── Selected Physical Output (Bypass = Dry Unity Copy)

ROUTE 2 — Windows Loopback Capture ONLY (Phase 4 — Explicitly Labeled "Capture / Record Only")
  Selected Windows Render Endpoint (AUDCLNT_STREAMFLAGS_LOOPBACK)
     ├── [Raw Loopback Meter / Raw WAV Queue]
     └── Optional Offline/Record-Tap DSP -> [Processed WAV Queue]
     (STRUCTURALLY ZERO RENDER OUTPUT — prevents echo, doubling, and acoustic feedback)

ROUTE 3 — Windows Whole-Computer Live Processing (Phase 5 — Gated on Live Windows Verification)
  Desktop Applications
     └──► Virtual Playback Endpoint (e.g., Virtual Cable Input — user-consented setup)
            └──► Paired Virtual Capture Endpoint (e.g., Virtual Cable Output)
                   └──► WASAPI Capture Thread (MMCSS "Pro Audio")
                          └──► Lock-Free SPSC Drift Ring
                                 └──► WASAPI Render Thread (MMCSS "Pro Audio")
                                        └──► se_engine_process_block() [Headroom -> EQ -> Leveler -> Comp -> Limiter -> Trim]
                                               ├── [Optional Recording Tap -> Bounded SPSC Queue -> Disk Writer Thread]
                                               └──► Selected Physical Speakers / Headphones
```

### 3.2 Real-Time Threading & Flutter FFI Boundary

```text
┌────────────────────────────────────────────────────────────────────────────┐
│ Flutter UI Isolate (Dart)                                                  │
│  - Widgets render immutable state only (no audio buffers, no DSP)          │
│  - Writes SeControlParams via dart:ffi -> se_engine_set_params()           │
│  - Receives SeMeterSnapshot via NativeCallable.listener (30 Hz) or polling │
└───────────────────┬────────────────────────────────────▲───────────────────┘
                    │ C ABI (se_engine.h v1)             │ Non-RT Telemetry Thread (30 Hz)
                    ▼                                    │ (reads SeqLockBox<SeMeterSnapshot>)
┌───────────────────────────────────────┐                │
│ Wait-Free Control SeqLockBox          │                │
└───────────────────┬───────────────────┘                │
                    │ try_read() (WAIT-FREE)             │ write() (WAIT-FREE)
                    ▼                                    │
┌────────────────────────────────────────────────────────────────────────────┐
│ Native Real-Time Audio Callback Thread (WASAPI MMCSS / Oboe / AudioWorklet)│
│  CONTRACT: ZERO mutexes, ZERO heap allocs, ZERO disk I/O, ZERO Dart calls  │
│  - Runs se_engine_process_block()                                          │
│  - Copies raw/processed frames into bounded lock-free Recording SPSC Queue │
└───────────────────────────────────────┬────────────────────────────────────┘
                                        │ lock-free pop (non-blocking; counts dropouts on overflow)
                                        ▼
┌────────────────────────────────────────────────────────────────────────────┐
│ Recording Worker Thread (Phase 4)                                          │
│  - Writes WAV PCM chunks & periodic header updates + JSON sidecar metadata │
└────────────────────────────────────────────────────────────────────────────┘
```

---

## 4. Platform Capability Matrix

Every platform exposes **only** capabilities backed by its native audio APIs; unsupported controls must be disabled with an explicit reason.

| Capability | Windows 10/11 (Primary) | Android (Slice) | Web (Slice) | Web Hosting (e.g. Railway) |
|---|---|---|---|---|
| **Room Analyzer (Mic FFT, Relative Readings, Sessions, Report)** | Full (WASAPI capture) | Full (Oboe / AAudio with runtime `RECORD_AUDIO`) | Supported where `getUserMedia` + Web Audio API available | Serves static web UI only; no access to user audio devices |
| **Mic / Line Live Balancing + Monitoring** | Full (`IAudioClient3` shared low-latency) | Supported (Oboe low-latency; headphones advised to avoid feedback) | Supported via `AudioWorklet` where browser allows low-latency playback | N/A |
| **Local WAV Recording (Raw / Processed / Paired)** | Full (bounded queue -> local folder + sidecar JSON) | Full (app/user-selected storage + sidecar JSON) | Downloadable WAV blob (memory/OPFS bounded) | N/A |
| **Selected-Output Loopback Recording (Capture Only)** | Full (`AUDCLNT_STREAMFLAGS_LOOPBACK`) | Conditional (`AudioPlaybackCapture` API 29+ requires user MediaProjection consent; source apps can block capture via `ALLOW_CAPTURE_BY_NONE`) | Conditional (`getDisplayMedia` requires user tab/screen selection and may deliver no audio track) | N/A |
| **Whole-Computer System-Wide Live Processing** | **Gated Phase 5** via Virtual Endpoint + WASAPI Bridge (requires explicit setup, bypass, restore) | **Not Supported** (OS architecture prohibits arbitrary system-wide playback interception/re-injection) | **Not Supported** (Browser sandbox cannot intercept or process OS-wide audio) | **Not Supported** |

---

## 5. Core Data Model (Versioned Local Persistence)

Room/equipment information (`SystemProfile`, `AnalyzerSession`) is strictly separated from sound-effect presets (`SoundProfile`) and recording records (`Recording`). All persisted records carry an integer `schemaVersion` for deterministic forward migrations.

### 5.1 Room Analyzer Domain (`SystemProfile` & `AnalyzerSession`)

```json
{
  "schemaVersion": 1,
  "systemProfile": {
    "id": "uuid-v4",
    "name": "Living Room Monitors",
    "speakers": "2x Nearfield Studio Monitors",
    "microphone": "USB Condenser Mic (uncalibrated — relative readings only)",
    "roomNotes": "4.2m x 3.5m treated desk corner",
    "updatedAtUtc": "2026-11-27T12:00:00Z"
  },
  "analyzerSession": {
    "id": "uuid-v4",
    "systemProfileId": "uuid-v4",
    "inputDeviceId": "wasapi-endpoint-id",
    "inputDeviceName": "USB Microphone",
    "sampleRateHz": 48000,
    "fftSize": 4096,
    "windowFunction": "hann",
    "calibrationStatus": "uncalibrated_relative_dbfs",
    "createdAtUtc": "2026-11-27T12:05:00Z",
    "samples": [
      {
        "id": "uuid-v4",
        "positionLabel": "Listening Seat Center",
        "capturedAtUtc": "2026-11-27T12:05:30Z",
        "lowBandRelDb": -24.1,
        "midBandRelDb": -21.8,
        "highBandRelDb": -26.4,
        "spectrumBinsDbfs": [],
        "notes": "Relative reading; consistent mic orientation"
      }
    ]
  }
}
```

### 5.2 Live Balancing Domain (`SoundProfile` v1)

Fixed 10-band center frequencies (Hz): **`[31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000]`**.
Factory profiles (`Balanced`, `Speech / Podcast`, `Music / Natural`, `Movie / Dialogue`, `Gaming / Clarity`, `Night / Low Volume`) are marked `isFactory: true` (read-only); users duplicate or save current controls to create editable custom profiles (`isFactory: false`).

```json
{
  "schemaVersion": 1,
  "id": "factory-balanced",
  "name": "Balanced",
  "description": "Gentle tonal neutrality and conservative level smoothing.",
  "isFactory": true,
  "eq": {
    "enabled": true,
    "bandsHz": [31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000],
    "gainsDb": [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0]
  },
  "headroomTrimDb": -1.0,
  "outputTrimDb": 0.0,
  "leveler": {
    "enabled": true,
    "presetMode": "balanced",
    "strength": 0.45,
    "maxBoostDb": 6.0,
    "maxCutDb": -12.0,
    "noiseGateFloorDbfs": -55.0,
    "attackMs": 80.0,
    "releaseMs": 400.0
  },
  "compressor": {
    "enabled": true,
    "thresholdDbfs": -18.0,
    "ratio": 2.0,
    "kneeDb": 6.0,
    "attackMs": 15.0,
    "releaseMs": 150.0,
    "stereoLinked": true
  },
  "limiter": {
    "enabled": true,
    "ceilingDbfs": -1.0,
    "releaseMs": 60.0,
    "stereoLinked": true
  },
  "noiseReduction": null
}
```

### 5.3 Recording Metadata Sidecar (`Recording` v1)

Saved alongside every `.wav` file (`<recording_name>.meta.json`) inside the user-visible recording folder, separate from app settings storage:

```json
{
  "schemaVersion": 1,
  "id": "uuid-v4",
  "startedAtUtc": "2026-11-27T12:15:00Z",
  "endedAtUtc": "2026-11-27T12:20:00Z",
  "durationSeconds": 300.0,
  "platform": "windows",
  "routeMode": "mic_monitor | loopback_capture | virtual_endpoint_bridge",
  "sourceDeviceName": "USB Microphone",
  "outputDeviceName": "Headphones (USB Audio)",
  "trackSelection": "raw | processed | paired",
  "files": {
    "rawWav": "2026-11-27_12-15-00_mic_raw.wav",
    "processedWav": "2026-11-27_12-15-00_mic_processed.wav"
  },
  "format": {
    "container": "wav_pcm",
    "sampleRateHz": 48000,
    "channels": 2,
    "bitDepth": 24
  },
  "soundProfileSnapshot": { "...exact SoundProfile v1 object active at start..." },
  "health": {
    "droppedFrames": 0,
    "queueOverflows": 0,
    "inputClipped": false,
    "outputClipped": false,
    "interruptedReason": null
  }
}
```

---

## 6. Library, Driver & License Audit

| Component | Role | License | Notes & Constraints |
|---|---|---|---|
| **Windows Core Audio / WASAPI (`IAudioClient3`, `IMMDeviceEnumerator`, MMCSS)** | Windows capture, render, loopback | Windows OS / SDK | Zero third-party runtime dependencies; direct access to `IAudioClient3` low-latency shared mode and exact `AUDCLNT_E_DEVICE_INVALIDATED` device-loss handling. |
| **miniaudio** (`miniaudio.h` v0.11.x) | Optional cross-platform helper / test harness | **MIT-0 or Public Domain** (dual) | Single-file C library supporting WASAPI (including loopback), AAudio, ALSA/PulseAudio; permissive for commercial/OSS use. Note: direct WASAPI gives finer control over `IAudioClient3` shared periods and MMCSS on Windows. |
| **PortAudio** | Alternative evaluated | **MIT** | Mature, permissive, but lacks native `IAudioClient3` low-latency shared-period negotiation without custom patches. Not selected over direct WASAPI. |
| **Google Oboe** (Phase 6 Android) | Android low-latency C++ audio I/O | **Apache-2.0** | Official Google C++ library over AAudio (API 27+) / OpenSL ES fallback with `LatencyTuner`. Selected for Phase 6 Android native adapter. |
| **Flutter SDK & `dart:ffi`** | UI & application shell | **BSD-3-Clause** | Provides `NativeCallable.listener` (Dart 3.1+) for safe cross-thread async meter notifications. |
| **VB-CABLE** (Candidate Phase 5 Virtual Endpoint) | User-installed Microsoft-signed virtual audio cable | **Donationware** (VB-Audio) | Per VB-Audio licensing: AS-IS bundling/guided use is permitted only when end users clearly see VB-CABLE as VB-Audio and can donate/license; commercial/organizational bulk deployments require volume licenses. Do **not** silently bundle or rebrand. |
| **Microsoft SysVAD Sample** (Future Option A reference) | Reference WDM/PortCls virtual audio driver | **MS-PL** | Sample only — writes audio to `C:\STREAM_HOST_*.wav` by default and fails stock HLK tests. Productionizing requires removing file logging, implementing real loopback/buffer routing, EV code signing cert, Partner Center Hardware account, and Microsoft attestation/WHQL signing. |

---

## 7. Latency Budget & Targets

Windows 10/11 shared-mode WASAPI defaults to a **10 ms** engine period (`IAudioClient::Initialize`), while `IAudioClient3::InitializeSharedAudioStream` unlocks hardware-supported periods as low as **2.67–3.0 ms** (128 frames @ 48 kHz) on modern drivers (many USB class drivers remain at 10 ms).

| Stage | Target (Low-Latency `IAudioClient3` @ 48 kHz) | Fallback (Standard Shared Mode @ 48 kHz) | Measured in Phase 0 |
|---|---|---|---|
| Capture WASAPI period | 2.67 ms (128 frames) | 10.0 ms (480 frames) | Not run (Linux sandbox) |
| Lock-free SPSC drift margin | 2.67 ms (1 period pre-fill) | 5.0–10.0 ms | Implemented in prototype |
| DSP Core (`se_engine_process_block`) | < 0.25 ms (< 10% of quantum) | < 0.50 ms | **0.0006 ms typical / 0.022 ms max** (Linux x64, 128 frames) |
| Render WASAPI period | 2.67 ms (128 frames) | 10.0 ms (480 frames) | Not run (Linux sandbox) |
| **Total End-to-End Target** | **~8–12 ms** | **~25–35 ms** | **Must be measured on Windows 10/11 hardware before Phase 5 sign-off** |

---

## 8. Risk Register

| ID | Risk | Severity | Likelihood | Mitigation |
|---|---|---|---|---|
| **R1** | No Windows 10/11 host or Flutter/Visual Studio toolchain in current build sandbox blocks live WASAPI verification. | High | Realized | Clearly reported as Phase 0 blocker; portable C++17 engine + FFI contract verified on Linux; runnable Windows WASAPI prototype (`wasapi_route_prototype.cpp`) provided with exact Windows build/test steps. |
| **R2** | Clock drift between independent capture (mic or virtual cable) and physical render devices causes gradual buffer underrun/overrun. | High | High | Phase 0 prototype uses lock-free SPSC ring; Phase 2/5 must add fractional sample-rate/drift compensation (e.g. tiny dynamic resampling ratio tracking ring fill level) for multi-hour stability. |
| **R3** | Virtual audio driver signing/licensing prevents single-click bundled system-wide install. | High | High | Decouple Phase 5 behind `VirtualEndpointProvider`; support user-guided Microsoft-signed virtual cable first; if blocked for distribution, ship honest Phases 1–4 release without claiming system-wide processing. |
| **R4** | Users accidentally route physical speaker loopback back into the same physical speaker, causing feedback/echo. | High | Medium | Structurally separate Loopback Capture (zero render stream) from Bridge/Monitoring; detect matching endpoint hardware/friendly IDs and warn when monitoring mic to speakers instead of headphones. |
| **R5** | Aggressive automatic leveling boosts room noise during silence or flattens musical transients. | Medium | High | Enforce noise-floor gate (-55 dBFS), conservative default strength, hard `maxBoostDb` cap (+6 dB default), stereo-linked gain, and loudness-matched dry/processed A/B comparison. |
| **R6** | Uncalibrated phone/USB mic readings misinterpreted as calibrated SPL or proof of acoustic feedback. | Medium | High | Explicitly label all Room Analyzer values as relative dBFS (`uncalibrated_relative_dbfs`), never SPL or LUFS, and avoid claiming a tonal peak confirms feedback. |

---

## 9. Primary References Verified

- Microsoft Learn — [Windows 11 APIs for Audio Processing Objects (CAPX & HLK)](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/windows-11-apis-for-audio-processing-objects)
- Microsoft Learn — [Low Latency Audio on Windows (`IAudioClient3`)](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/low-latency-audio)
- Microsoft Learn — [WASAPI Loopback Recording](https://learn.microsoft.com/en-us/windows/win32/coreaudio/loopback-recording)
- Microsoft Q&A — [Windows Hardware Developer Program, EV Signing & Virtual Audio Driver Submission](https://learn.microsoft.com/en-us/answers/questions/5688020/how-to-submit-a-virtual-audio-driver-to-microsoft)
- Microsoft Q&A — [Third-Party User-Mode APO Signing & Secure Boot Constraints](https://learn.microsoft.com/en-us/answers/questions/6055984/can-a-third-party-signed-user-mode-audio-processin)
- VB-Audio — [VB-CABLE Official Licensing & Distribution Terms](https://vb-audio.com/Services/licensing.htm)
- miniaudio — [miniaudio.h (MIT-0 / Public Domain)](https://raw.githubusercontent.com/mackron/miniaudio/master/miniaudio.h)
- Google Oboe — [Oboe Android C++ Audio Library (Apache-2.0)](https://google.github.io/oboe/_oboe_8h_source.html)
- Dart / Flutter — [`NativeCallable.listener` async FFI callbacks](https://github.com/flutter/flutter/issues/63255)
