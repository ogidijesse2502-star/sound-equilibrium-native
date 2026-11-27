/// Honest per-platform audio capabilities per ADR-0001.
/// Unsupported features must be rendered as disabled/unavailable with a reason,
/// never as fake enabled controls.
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
    required this.roomAnalyzerMic,
    required this.liveMicBalancing,
    required this.wavRecordingMic,
    required this.loopbackCaptureOnly,
    required this.wholeComputerLiveProcessing,
  });

  final TargetPlatformSlice slice;
  final CapabilitySupport roomAnalyzerMic;
  final CapabilitySupport liveMicBalancing;
  final CapabilitySupport wavRecordingMic;
  final CapabilitySupport loopbackCaptureOnly;
  final CapabilitySupport wholeComputerLiveProcessing;

  static PlatformCapabilities forCurrentPlatform({
    required bool isWindows,
    required bool isAndroid,
    required bool isWeb,
  }) {
    if (isWindows) {
      return const PlatformCapabilities(
        slice: TargetPlatformSlice.windows,
        roomAnalyzerMic: CapabilitySupport(
          supported: true,
          reason: 'Supported via Windows WASAPI microphone capture (relative dBFS).',
        ),
        liveMicBalancing: CapabilitySupport(
          supported: true,
          reason: 'Supported via Windows WASAPI capture + native C++17 DSP + selected output.',
        ),
        wavRecordingMic: CapabilitySupport(
          supported: true,
          reason: 'Supported via non-blocking SPSC queue to local WAV PCM + sidecar JSON.',
        ),
        loopbackCaptureOnly: CapabilitySupport(
          supported: true,
          reason:
              'Selected-output WASAPI loopback CAPTURE ONLY (records playback; does not process desktop audio).',
        ),
        wholeComputerLiveProcessing: CapabilitySupport(
          supported: false,
          reason:
              'Phase 5 GATED: requires Windows 10/11 hardware verification of the provisional virtual-endpoint route, licensing, crash recovery, device changes, reboot, bypass, and restore.',
        ),
      );
    }
    if (isAndroid) {
      return const PlatformCapabilities(
        slice: TargetPlatformSlice.android,
        roomAnalyzerMic: CapabilitySupport(
          supported: true,
          reason: 'Supported via microphone permission (relative uncalibrated readings).',
        ),
        liveMicBalancing: CapabilitySupport(
          supported: true,
          reason: 'Supported for microphone input (Phase 6 Android Oboe slice).',
        ),
        wavRecordingMic: CapabilitySupport(
          supported: true,
          reason: 'Supported for microphone input to local WAV storage.',
        ),
        loopbackCaptureOnly: CapabilitySupport(
          supported: false,
          reason:
              'Phase 6 slice: requires Android MediaProjection consent and can be blocked by source apps.',
        ),
        wholeComputerLiveProcessing: CapabilitySupport(
          supported: false,
          reason: 'Not supported on Android: OS does not permit system-wide playback re-injection.',
        ),
      );
    }
    if (isWeb) {
      return const PlatformCapabilities(
        slice: TargetPlatformSlice.web,
        roomAnalyzerMic: CapabilitySupport(
          supported: true,
          reason: 'Supported where browser microphone APIs permit (Phase 6 Web slice).',
        ),
        liveMicBalancing: CapabilitySupport(
          supported: false,
          reason: 'Phase 6 Web slice: requires browser AudioWorklet support.',
        ),
        wavRecordingMic: CapabilitySupport(
          supported: false,
          reason: 'Phase 6 Web slice: browser-bounded download export.',
        ),
        loopbackCaptureOnly: CapabilitySupport(
          supported: false,
          reason:
              'Phase 6 Web slice: browser tab/display capture requires user choice and may omit audio.',
        ),
        wholeComputerLiveProcessing: CapabilitySupport(
          supported: false,
          reason: 'Not supported on Web: browsers cannot intercept or process all OS device audio.',
        ),
      );
    }
    return const PlatformCapabilities(
      slice: TargetPlatformSlice.linuxDev,
      roomAnalyzerMic: CapabilitySupport(
        supported: true,
        reason: 'Development test-signal & native C++17 FFT verification mode.',
      ),
      liveMicBalancing: CapabilitySupport(
        supported: true,
        reason: 'Development test-signal native C++17 DSP verification mode.',
      ),
      wavRecordingMic: CapabilitySupport(
        supported: true,
        reason: 'Supported via native C++17 non-blocking WAV recorder.',
      ),
      loopbackCaptureOnly: CapabilitySupport(
        supported: false,
        reason: 'Windows WASAPI loopback capture is only available on Windows 10/11.',
      ),
      wholeComputerLiveProcessing: CapabilitySupport(
        supported: false,
        reason: 'Phase 5 GATED: Windows 10/11 target only, pending hardware verification.',
      ),
    );
  }
}
