import 'package:flutter/foundation.dart';

/// Honest per-platform audio capabilities per ADR-0001.
/// Distinguishes between implemented native C++17 DSP/recording components
/// (verified with built-in test signal on Linux) and end-to-end platform
/// audio streams (microphone capture, output rendering, loopback capture,
/// and gated Phase 5 virtual routing).
///
/// Unsupported or unwired features are rendered as disabled/unavailable with
/// an explicit reason — never as fake enabled controls.
enum TargetPlatformSlice { windows, android, web, linuxDev }

class CapabilitySupport {
  const CapabilitySupport({
    required this.supported,
    required this.reason,
  });

  final bool supported;
  final String reason;
}

class PlatformCapabilities {
  const PlatformCapabilities({
    required this.slice,
    required this.platformName,
    required this.nativeTestSignalDsp,
    required this.roomAnalyzerMic,
    required this.liveMicBalancing,
    required this.liveOutputRendering,
    required this.wavRecordingTestSignal,
    required this.wavRecordingMic,
    required this.loopbackCaptureOnly,
    required this.wholeComputerLiveProcessing,
  });

  final TargetPlatformSlice slice;
  final String platformName;

  /// Native C++17 DSP core driven via dart:ffi built-in test signal.
  final CapabilitySupport nativeTestSignalDsp;

  /// Live microphone capture into Room Analyzer FFT (pending platform stream wiring).
  final CapabilitySupport roomAnalyzerMic;

  /// Live microphone/line-in capture into C++17 DSP (pending platform stream wiring).
  final CapabilitySupport liveMicBalancing;

  /// Live output rendering to selected physical speakers/headphones (pending platform stream wiring).
  final CapabilitySupport liveOutputRendering;

  /// Local WAV PCM + .meta.json recording from built-in test signal via native SPSC worker.
  final CapabilitySupport wavRecordingTestSignal;

  /// Local WAV PCM recording from real microphone/line input (pending platform stream wiring).
  final CapabilitySupport wavRecordingMic;

  /// Windows selected-output WASAPI loopback capture (record-only; NOT system-wide processing; pending wiring).
  final CapabilitySupport loopbackCaptureOnly;

  /// Phase 5 consent-gated virtual routing — available only when the Windows WASAPI adapter is loaded; hardware validation remains pending.
  final CapabilitySupport wholeComputerLiveProcessing;

  static PlatformCapabilities forCurrentPlatform({
    bool hasNativeWindowsWasapiStreams = false,
  }) {
    if (kIsWeb) return forPlatformName('Web');
    switch (defaultTargetPlatform) {
      case TargetPlatform.windows:
        return forPlatformName(
          'Windows',
          hasNativeWindowsWasapiStreams: hasNativeWindowsWasapiStreams,
        );
      case TargetPlatform.android:
        return forPlatformName('Android');
      case TargetPlatform.linux:
        return forPlatformName('Linux');
      case TargetPlatform.macOS:
        return forPlatformName('macOS');
      case TargetPlatform.iOS:
        return forPlatformName('iOS');
      case TargetPlatform.fuchsia:
        return forPlatformName('Linux');
    }
  }

  static PlatformCapabilities forPlatformName(
    String name, {
    bool hasNativeWindowsWasapiStreams = false,
  }) {
    final normalized = name.trim().toLowerCase();
    if (normalized == 'windows') {
      final winStreamsReady = hasNativeWindowsWasapiStreams;
      return PlatformCapabilities(
        slice: TargetPlatformSlice.windows,
        platformName: 'Windows',
        nativeTestSignalDsp: const CapabilitySupport(
          supported: true,
          reason: 'Synthetic C++17 test signal via dart:ffi (NOT live device audio; pending Windows DLL build verification).',
        ),
        roomAnalyzerMic: CapabilitySupport(
          supported: winStreamsReady,
          reason: winStreamsReady
              ? 'Windows WASAPI shared-mode microphone capture wired (pending Windows 10/11 hardware verification).'
              : 'Windows WASAPI adapter symbols not loaded — build native/platform/windows DLL on Windows 10/11.',
        ),
        liveMicBalancing: CapabilitySupport(
          supported: winStreamsReady,
          reason: winStreamsReady
              ? 'Windows WASAPI mic/line capture -> C++17 DSP wired (pending Windows 10/11 hardware verification).'
              : 'Windows WASAPI adapter symbols not loaded — build native/platform/windows DLL on Windows 10/11.',
        ),
        liveOutputRendering: CapabilitySupport(
          supported: winStreamsReady,
          reason: winStreamsReady
              ? 'Windows WASAPI physical output rendering wired (optional; never changes Windows default devices).'
              : 'Windows WASAPI adapter symbols not loaded — build native/platform/windows DLL on Windows 10/11.',
        ),
        wavRecordingTestSignal: const CapabilitySupport(
          supported: true,
          reason: 'Native C++17 non-blocking SPSC WAV + sidecar writer (synthetic test signal; pending Windows build verification).',
        ),
        wavRecordingMic: CapabilitySupport(
          supported: winStreamsReady,
          reason: winStreamsReady
              ? 'Windows WASAPI microphone -> Raw/Processed/Paired WAV recording wired (pending Windows hardware verification).'
              : 'Windows WASAPI adapter symbols not loaded — build native/platform/windows DLL on Windows 10/11.',
        ),
        loopbackCaptureOnly: CapabilitySupport(
          supported: winStreamsReady,
          reason: winStreamsReady
              ? 'Windows selected-output WASAPI loopback — CAPTURE & RECORDING ONLY (no playback/render path; NOT system-wide processing; pending Windows hardware verification).'
              : 'Windows WASAPI loopback capture symbols not loaded (capture/record only — NOT system-wide processing).',
        ),
        wholeComputerLiveProcessing: CapabilitySupport(
          supported: winStreamsReady,
          reason: winStreamsReady
              ? 'Consent-gated virtual endpoint bridge is available. Select CABLE Output capture and a distinct physical render endpoint; Windows defaults are never changed. Physical validation remains pending.'
              : 'Build/load the Windows WASAPI adapter first. Virtual routing remains unavailable without the native Windows stream DLL.',
        ),
      );
    }

    if (normalized == 'web') {
      return const PlatformCapabilities(
        slice: TargetPlatformSlice.web,
        platformName: 'Web',
        nativeTestSignalDsp: CapabilitySupport(
          supported: false,
          reason: 'Unavailable on Flutter Web: dart:ffi native C++17 DSP does not run in browsers.',
        ),
        roomAnalyzerMic: CapabilitySupport(
          supported: false,
          reason: 'Unavailable on Flutter Web: Web Audio / AudioWorklet capture backend is not implemented in Phases 1–4.',
        ),
        liveMicBalancing: CapabilitySupport(
          supported: false,
          reason: 'Unavailable on Flutter Web: dart:ffi does not run on Web and no AudioWorklet DSP backend is implemented.',
        ),
        liveOutputRendering: CapabilitySupport(
          supported: false,
          reason: 'Unavailable on Flutter Web: no Web Audio output pipeline is implemented in Phases 1–4.',
        ),
        wavRecordingTestSignal: CapabilitySupport(
          supported: false,
          reason: 'Unavailable on Flutter Web: native C++17 WAV writer requires dart:ffi and local filesystem access.',
        ),
        wavRecordingMic: CapabilitySupport(
          supported: false,
          reason: 'Unavailable on Flutter Web: browser recording backend is not implemented in Phases 1–4.',
        ),
        loopbackCaptureOnly: CapabilitySupport(
          supported: false,
          reason: 'Unavailable on Flutter Web: browser display/tab capture is not implemented in Phases 1–4.',
        ),
        wholeComputerLiveProcessing: CapabilitySupport(
          supported: false,
          reason: 'Not supported on Web: browsers cannot intercept or process all OS device audio.',
        ),
      );
    }

    if (normalized == 'android') {
      return const PlatformCapabilities(
        slice: TargetPlatformSlice.android,
        platformName: 'Android',
        nativeTestSignalDsp: CapabilitySupport(
          supported: false,
          reason: 'Pending Android NDK arm64-v8a / armeabi-v7a compilation and verification.',
        ),
        roomAnalyzerMic: CapabilitySupport(
          supported: false,
          reason: 'Pending Phase 6 Android Oboe microphone capture wiring and hardware verification.',
        ),
        liveMicBalancing: CapabilitySupport(
          supported: false,
          reason: 'Pending Phase 6 Android Oboe microphone stream wiring and hardware verification.',
        ),
        liveOutputRendering: CapabilitySupport(
          supported: false,
          reason: 'Pending Phase 6 Android Oboe output stream wiring and hardware verification.',
        ),
        wavRecordingTestSignal: CapabilitySupport(
          supported: false,
          reason: 'Pending Android NDK build and storage verification.',
        ),
        wavRecordingMic: CapabilitySupport(
          supported: false,
          reason: 'Pending Phase 6 Android Oboe microphone capture wiring.',
        ),
        loopbackCaptureOnly: CapabilitySupport(
          supported: false,
          reason: 'Phase 6 slice: requires Android MediaProjection consent and can be blocked by source apps.',
        ),
        wholeComputerLiveProcessing: CapabilitySupport(
          supported: false,
          reason: 'Not supported on Android: OS does not permit system-wide playback re-injection.',
        ),
      );
    }

    return PlatformCapabilities(
      slice: TargetPlatformSlice.linuxDev,
      platformName: name.isEmpty ? 'Linux' : name,
      nativeTestSignalDsp: const CapabilitySupport(
        supported: true,
        reason: 'Native C++17 DSP core verified on Linux x86_64 using built-in test signal (libse_audio_engine.so).',
      ),
      roomAnalyzerMic: const CapabilitySupport(
        supported: false,
        reason: 'Pending platform microphone stream wiring (built-in test signal FFT verified in native C++17).',
      ),
      liveMicBalancing: const CapabilitySupport(
        supported: false,
        reason: 'Pending platform microphone capture stream wiring into native engine.',
      ),
      liveOutputRendering: const CapabilitySupport(
        supported: false,
        reason: 'Pending platform output rendering stream wiring into native engine.',
      ),
      wavRecordingTestSignal: const CapabilitySupport(
        supported: true,
        reason: 'Native C++17 non-blocking SPSC WAV + sidecar writer verified on Linux x86_64 with built-in test signal.',
      ),
      wavRecordingMic: const CapabilitySupport(
        supported: false,
        reason: 'Pending platform microphone stream wiring into native engine.',
      ),
      loopbackCaptureOnly: const CapabilitySupport(
        supported: false,
        reason: 'Windows selected-output WASAPI loopback is Windows 10/11 only (and pending Windows stream wiring).',
      ),
      wholeComputerLiveProcessing: const CapabilitySupport(
        supported: false,
        reason: 'Phase 5 virtual routing is Windows-only and remains unavailable until the native Windows adapter is loaded.',
      ),
    );
  }
}
