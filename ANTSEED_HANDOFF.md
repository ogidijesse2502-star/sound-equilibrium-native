# Sound Equilibrium — Antseed Engineering Handover

**Working branch:** `phase5-7`  
**Canonical repository:** `ogidijesse2502-star/sound-equilibrium-native`  
**Baseline:** original Rev 10 history retained; `main` is not the Phase 5 work branch.

## Handover status

This document is an engineering handover draft, not a declaration that Phase 5 is complete. The virtual route is implemented in source but is not yet Windows-build or hardware validated. Antseed must not treat pending items as accepted.

| Area | Status | Evidence / next action |
|---|---|---|
| Original Rev 10 source and Git history | Preserved | Keep original ZIP and bundle; do not rewrite `main`. |
| Phase 1–4 native and Flutter baseline | Passed Windows CI | Run `46876445619` completed successfully for `0295371`; Windows native verifier and Flutter checks passed. |
| Linux native test suite | Passed locally | `make -C native/engine test`; all native and Python FFI tests passed. |
| Windows native tests | Passed | Run `46876445619` completed successfully after the bounded 3-second polling fix; the `> 10,000` frame assertion remains unchanged. |
| VB-CABLE driver on PLM | Installed / enumerated | CABLE Input, CABLE Output and CABLE In 16ch report `OK`; no default device change was made. |
| Phase 5 virtual-endpoint WASAPI bridge | Implemented in working tree; unverified | Separate consent-gated capture/render route now uses explicit active capture and render endpoint IDs and the existing DSP/ring/resampler/recovery pipeline. Await Windows CI and PLM physical tests before production use. |
| Physical routing, bypass, device loss, recovery, device switching and restart tests | Not run | Requires a Windows build and an explicitly consented, reversible audio-routing session on PLM. |
| Oracle source review | Completed (conditional) | `docs/ORACLE_PHASE5_SOURCE_REVIEW.md`; source-level only. Separate peer/human review and all Windows/PLM validation remain pending. |

## Phase 5 target architecture

The intended PLM route uses the installed VB-CABLE endpoints as a virtual bridge:

1. Windows applications render into **CABLE Input** (VB-CABLE playback endpoint).
2. The corresponding **CABLE Output** recording endpoint is opened as the WASAPI capture source.
3. Sound Equilibrium converts the captured format to stereo float, resamples to the engine rate, processes through `se_audio_engine_process_block`, and sends frames through the bounded lock-free bridge ring.
4. A separate WASAPI render client outputs processed audio to the user-selected physical speakers/headphones.
5. The existing bounded drift controller, endpoint notification watcher, and recovery supervisor are reused where appropriate.

WASAPI loopback capture is not this route: it is capture/recording only and must never be described as whole-computer live processing.

## Consent and safety contract

- Whole-computer routing must require a fresh, explicit user opt-in in the application before the route can start.
- Show the exact virtual capture endpoint and physical output endpoint before activation.
- Never silently change the Windows default playback or recording device.
- The first PLM validation should use a controlled test tone directed specifically to CABLE Input while Windows defaults remain unchanged. A desktop-wide test requires separate explicit user approval to manually switch the Windows default playback device to CABLE Input and manually restore the recorded original afterward.
- Provide a clear stop/bypass control and a recovery path that stops the bridge and tells the user how to restore the previously selected Windows default output. Do not claim automatic restoration unless a supported, tested device-policy implementation is added.
- Bypass must be bit-exact dry pass-through at the engine DSP boundary, not silence and not a second unprocessed render path.
- Never allow simultaneous feedback loops (physical output looped back into the virtual input).
- On crash, device loss, or app exit, close WASAPI clients and leave Windows device policy unchanged by the application.
- Do not change microphone defaults; this route is playback-only.

## Required implementation sequence

1. Get the Phase 1–4 Windows 2022 CI baseline green without relaxing tests.
2. Implemented in source: distinct virtual-bridge route mode and required per-session consent field; existing mic-monitor and loopback modes retain their prior behavior.
3. Implemented in source: explicit capture/render IDs, active-state and endpoint-flow checks, and same-endpoint rejection.
4. Implemented in source: virtual capture -> DSP -> lock-free ring -> WASAPI render uses existing bounded drift and recovery machinery.
5. Existing atomic DSP configuration supplies runtime processed/dry bypass; confirm it during Windows live-stream tests.
6. Implemented in app source: explicit consent checkbox, virtual capture/render endpoint selection and manual default-device restoration instructions.
7. Added Windows API guard tests for missing consent and missing endpoint IDs. Pending: inactive/wrong-flow endpoint tests, start/stop idempotence, bypass and failure-cleanup tests.
8. Build the Windows app and native DLL, stage them without overwriting unrelated PLM files, then run controlled physical tests.
9. Record measured latency, underruns/overruns, recovery attempts, endpoint IDs, Windows version, and test outcomes.
10. Oracle performs an independent code and evidence review before Antseed accepts implementation ownership.

## PLM acceptance matrix

| Test | Required evidence | Status |
|---|---|---|
| Baseline build | Green Windows CI and reproducible local Windows build | Pending |
| Virtual endpoint discovery | CABLE Output capture endpoint and CABLE Input playback endpoint identified by stable IDs | Installed endpoints enumerated; adapter discovery test pending |
| Explicit consent | Route refuses to start without consent; UI shows exact endpoints | Pending |
| Live routing | Test tone and ordinary desktop audio reach selected physical output after DSP | Pending |
| Bypass | Toggle processed/dry audio without interruption or gain jump | Pending |
| Device loss | Unplug/disable selected output; bounded recovery and clear state | Pending |
| Recovery | Reconnect endpoint; stream resumes or reports bounded terminal failure | Pending |
| Device switching | Switch physical output while running; no feedback or silent stuck stream | Pending |
| Stop and restoration | Stop closes streams; Windows defaults remain unchanged by app; user can restore previous default | Pending |
| Restart/crash recovery | After app and OS restart, no stuck stream or forced default-device change | Pending |
| Independent review | Oracle review notes and accepted fixes attached | Pending |

## Antseed operating rules

- Work only on `phase5-7`; do not force-push or rewrite `main`.
- Preserve the original Rev 10 ZIP and Git bundle.
- Do not weaken tests, delete assertions, widen DSP tolerances, or label simulated tests as hardware tests.
- Keep the WASAPI real-time path free of locks, allocations, disk I/O, UI calls and unbounded retries.
- Do not introduce a custom kernel driver or APO without a separately reviewed architecture decision; VB-CABLE is the current test bridge, not a Sound Equilibrium-owned signed driver.
- Treat PLM as the physical Windows validation machine and Oracle as independent reviewer/build coordinator.
- Report blockers honestly; do not claim Phase 5 complete until every required acceptance item has evidence.

## Current immediate checkpoint

Run Windows CI on the new Phase 5 implementation. If it fails, retrieve the Windows verifier artifact, fix the exact failure without weakening tests, and rerun. Do not perform system-wide PLM routing until the user separately approves the temporary Windows default playback switch.
