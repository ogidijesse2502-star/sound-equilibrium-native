# Phase 0 Verification & Evidence Log (Amended)

**Date:** 2026-11-27 (Revision 2)  
**Linux Execution Environment:** `Linux e2b.local 6.1.189+ #1 SMP PREEMPT_DYNAMIC x86_64 GNU/Linux` | `g++ (Debian 14.2.0-19) 14.2.0` | `2 vCPU Intel(R) Xeon(R) Processor @ 2.60GHz`  
**Unavailable in Current Sandbox:** Windows 10/11 OS & WASAPI runtime, Visual Studio / MSVC / Windows SDK / WDK, Flutter / Dart SDK, EV Code Signing Certificate, virtual audio driver, physical audio loopback hardware.

---

## 1. Linux-Verified Checks (`verified`)

All commands below were executed in `/home/user/sound_equilibrium/prototypes/phase0/engine_boundary`:

| Check ID | Check Description | Command | Status | Observed Evidence |
|---|---|---|---|---|
| **P0-01** | Fresh repo created; `/home/user/uploads/` untouched | `git status --short` | **`verified`** | Clean repo at `/home/user/sound_equilibrium`; `/home/user/uploads/` unmodified |
| **P0-02** | Strict C++17 shared library & harness build | `make clean && make test` | **`verified`** | Compiled `libse_engine.so` and `test_engine_boundary` with `-std=c++17 -O2 -Wall -Wextra -Werror` (exit `0`, zero warnings) |
| **P0-03** | Bit-exact unity bypass | `./test_engine_boundary` | **`verified`** | `[PASS] unity_bypass: bit-exact dry passthrough verified` |
| **P0-04** | Stereo-linked limiting + post-gain limiter ceiling invariant (`output_trim_db` clamped `<= 0 dB`) | `./test_engine_boundary` | **`verified`** | `[PASS] stereo_link_and_post_gain_limiter_invariant: output_trim clamped <=0 dB, L/R ratio preserved, peaks <= -1.0 dBFS` |
| **P0-05** | Non-negative `max_cut_db` sign convention | `./test_engine_boundary` | **`verified`** | `[PASS] max_cut_sign_convention: non-negative max_cut_db=6.0 applied as -5.99802 dB` |
| **P0-06** | Dual-detector configurable silence gate (3 dB hysteresis + 250 ms hold + smooth 1500 ms decay to unity) | `./test_engine_boundary` | **`verified`** | `[PASS] silence_gate_hysteresis_and_smooth_decay: quiet=0 dB, speech=+11.5357 dB, post_silence=0.499643 dB` |
| **P0-07** | Cross-language C-ABI FFI shared-library + off-RT async listener callback (`ctypes`) | `python3 tests/test_ffi_ctypes.py` | **`verified`** | `[PASS] FFI ctypes boundary: abi=v1, callbacks=16, final_frames=19328, cb_max_us=10.94` |
| **P0-08** | C++17 memory-model race freedom of `TripleBuffer<T>` under concurrent stress | `make tsan` (`-fsanitize=thread`) | **`verified`** | Exit `0`, zero ThreadSanitizer warnings across 2 writer threads + polling reader + 30 Hz telemetry thread + RT worker (`callbacks=26, frames=19328`) |
| **P0-09** | Memory safety & undefined behavior check | `make asan` (`-fsanitize=address,undefined`) | **`verified`** | Exit `0`, zero ASan/UBSan findings (`callbacks=26, frames=19200`) |
| **P0-10** | Reproducible Linux-only DSP microbenchmark (100,000 blocks x 128 frames @ 48 kHz = 266.67 s audio) | `make bench` | **`verified`** | `min=7.283 us \| p50=7.429 us \| p95=19.115 us \| p99=40.931 us \| max=576.822 us` (quantum = `2666.7 us`) |
| **P0-11** | Reproducible Linux-only 5.0 s simulated-RT paced run | `make bench` | **`verified`** | `frames=240128 \| cb_last=7.546 us \| cb_max=41.502 us \| sim_xruns=0` (`xrun` = `steady_clock::now() > next_wakeup + 1 block_period`) |

---

## 2. Source-Reviewed Checks (`source-reviewed`)

| Check ID | Check Description | Status | Primary Source Inspected |
|---|---|---|---|
| **P0-12** | Microsoft EV cert, Hardware Program registration, Attestation vs WHCP/HLK, Preproduction signing | **`source-reviewed`** | Microsoft Learn (`hardware-program-register`, `code-signing-reqs` 2026-04-14, `driver-signing-offerings`, `code-signing-attestation`) |
| **P0-13** | Pinned Microsoft SysVAD sample inspection | **`source-reviewed`** | `microsoft/Windows-driver-samples` commit `1fd430c78971c31b624b0773bbea825d8b480d55` (`audio/sysvad/savedata.cpp` lines 40–44 & `audio/sysvad/README.md`) |
| **P0-14** | Candidate audio library & VB-CABLE licensing terms | **`source-reviewed`** | `miniaudio.h`, `Oboe.h`, `vb-audio.com/Services/licensing.htm` |

---

## 3. Windows & Flutter Checks Not Executed (`pending Windows verification` / `blocked`)

| Check ID | Check Description | Status | Blocker / Next Action |
|---|---|---|---|
| **P0-15** | Compile & execute `dart:ffi` `NativeCallable.listener` (`se_engine_ffi.dart`) in Flutter desktop runner | **`blocked`** | Flutter/Dart SDK not installed in Linux sandbox; verify on Windows/dev host in Phase 1/2 |
| **P0-16** | Compile `wasapi_route_prototype.cpp` with MSVC / Windows SDK | **`pending Windows verification`** / **`blocked`** | Requires Windows 10/11 + Visual Studio C++ workload |
| **P0-17** | Runtime `IAudioClient3::GetSharedModeEnginePeriod` discovery (`--list`) on physical & virtual endpoints | **`pending Windows verification`** | Run `wasapi_route_prototype.exe --list` on Windows 10/11 |
| **P0-18** | Mic/line-in WASAPI bridge (`--mode bridge`) & loopback capture-only (`--mode loopback`) hardware test | **`pending Windows verification`** | Run on Windows 10/11; record hardware xruns & latency |
| **P0-19** | Provisional virtual-endpoint (e.g. VB-CABLE) full lifecycle: licensing clearance, install/uninstall, app-crash/forced-kill recovery, device unplug/replug, reboot/sleep resume, bypass, restore-previous-device, physical impulse latency | **`pending Windows verification`** / **`blocked`** | **Phase 5 hard gate.** Do not start Phase 5 or advertise system-wide processing until every sub-item passes on Windows 10/11 hardware |
