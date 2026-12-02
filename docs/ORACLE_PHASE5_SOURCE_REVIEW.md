# Oracle Review — Phase 5 Virtual Audio Bridge

**Review date:** 2026-12-02  
**Commit reviewed:** `2a2c4f2` on `phase5-7`  
**Review type:** Oracle-host source-level review. This is not a substitute for a separate human/peer review, Windows MSVC execution, or PLM hardware acceptance.

## Findings

| Area | Finding | Status |
|---|---|---|
| Consent | The native start ABI rejects Phase 5 without `whole_computer_consent == 1`; Flutter also rejects missing consent. UI consent resets after stop, route change, and start failure. | Source reviewed |
| Endpoint selection | The route requires explicit capture and render IDs. It rejects empty IDs, conversion failures, equal IDs, inactive endpoints, and incorrect capture/render flow types. | Source reviewed |
| Signal path | The virtual route uses the existing WASAPI capture client, format conversion/resampler, `se_audio_engine_process_block`, lock-free ring, drift controller, and separate WASAPI render client. | Source reviewed |
| Bypass | The route uses the engine's existing atomic DSP configuration/bypass path; it does not create a parallel render stream. | Source reviewed; runtime test pending |
| Real-time constraints | No new locks, allocations, UI calls, disk I/O, or unbounded loops were added to the capture/render callback path. New endpoint validation runs before streaming. | Source reviewed |
| Device loss/recovery | Existing endpoint notification and bounded supervisor recovery are reused; configured recovery remains capped at three attempts. | Source reviewed; hardware test pending |
| Windows policy | The adapter does not call a Windows default-device setter. It opens only the explicitly selected endpoint IDs. App instructions describe manual, user-controlled default playback switching/restoration for system-wide tests. | Source reviewed |
| Encoding safety | The UTF-8-to-wide conversion buffer sizing was corrected to allocate space for the terminating NUL before resizing the resulting string. | Source reviewed |

## Required follow-up / blockers

1. Windows 2022 CI must compile the changed WASAPI adapter and pass Flutter analysis/tests. The CI run on the initial Phase 5 commit is still pending at review time.
2. Add automated Windows tests for missing consent, invalid/inactive endpoint IDs, wrong endpoint flow, start/stop idempotence, and cleanup on initialization failure. The current portable native suite does not exercise WASAPI.
3. Deploy the Windows Release artifact to PLM and verify the VB-CABLE capture endpoint and physical render endpoint with a controlled test tone while Windows defaults remain unchanged.
4. Obtain separate user approval before any desktop-wide test that manually changes Windows default playback to CABLE Input. Record and restore the original default manually; do not change microphone defaults.
5. Run bypass, device removal/recovery, physical output switching, app stop/restart, and Windows restart checks. Capture measured latency, ring occupancy, underruns/overruns and recovery attempts.
6. Obtain a separate peer/human review before removing the draft PR status or claiming production qualification.

## Oracle disposition

**Conditionally acceptable as an experimental implementation only. Not production-qualified.** The source-level safeguards are present, but Phase 5 must remain marked experimental until the Windows CI, PLM physical acceptance matrix, and separate review are complete.
