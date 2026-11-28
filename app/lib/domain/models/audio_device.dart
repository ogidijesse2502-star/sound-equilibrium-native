enum AudioDeviceKind {
  testSignal,
  inputMicOrLine,
  outputPhysical,
  loopbackCaptureSource,
}

enum AudioPermissionState { unknown, granted, denied, permanentlyDenied }

enum AudioRouteStatus {
  idle('Stopped'),
  connecting('Connecting...'),
  running('Live Processing Active'),
  bypassed('BYPASSED (Dry Pass-Through)'),
  silenceDetected('Silence Detected'),
  deviceDisconnected('Device Disconnected'),
  recovering('Recovering...'),
  noDevice('No Device Selected'),
  permissionDenied('Permission Denied'),
  error('Error');

  const AudioRouteStatus(this.label);
  final String label;
}

enum NativeStreamState {
  idle('Idle'),
  starting('Starting'),
  running('Running'),
  deviceLost('Device Lost'),
  recovering('Recovering (Bounded)'),
  error('Stream Error');

  const NativeStreamState(this.label);
  final String label;
}

class StreamHealthStats {
  const StreamHealthStats({
    this.state = NativeStreamState.idle,
    this.captureSampleRateHz = 0,
    this.renderSampleRateHz = 0,
    this.capturePeriodFrames = 0,
    this.renderPeriodFrames = 0,
    this.captureUsedV3 = false,
    this.renderUsedV3 = false,
    this.queueOverruns = 0,
    this.droppedCaptureFrames = 0,
    this.queueUnderruns = 0,
    this.underrunFrames = 0,
    this.ringFillFrames = 0,
    this.ringTargetFrames = 0,
    this.ringCapacityFrames = 0,
    this.recoveryAttempts = 0,
    this.driftAppliedPpm = 0.0,
    this.lastHresult = 0,
  });

  final NativeStreamState state;
  final int captureSampleRateHz;
  final int renderSampleRateHz;
  final int capturePeriodFrames;
  final int renderPeriodFrames;
  final bool captureUsedV3;
  final bool renderUsedV3;
  final int queueOverruns;
  final int droppedCaptureFrames;
  final int queueUnderruns;
  final int underrunFrames;
  final int ringFillFrames;
  final int ringTargetFrames;
  final int ringCapacityFrames;
  final int recoveryAttempts;
  final double driftAppliedPpm;
  final int lastHresult;

  bool get hasQueueIssues => queueOverruns > 0 || droppedCaptureFrames > 0 || queueUnderruns > 0;
}

class AudioDevice {
  const AudioDevice({
    required this.id,
    required this.name,
    required this.kind,
    this.sampleRateHz = 48000,
    this.channels = 2,
    this.minPeriodFrames,
    this.defaultPeriodFrames,
    this.supportsV3Period = false,
    this.isDefault = false,
  });

  final String id;
  final String name;
  final AudioDeviceKind kind;
  final int sampleRateHz;
  final int channels;
  final int? minPeriodFrames;
  final int? defaultPeriodFrames;
  final bool supportsV3Period;
  final bool isDefault;

  bool get isSyntheticTestSignal => kind == AudioDeviceKind.testSignal;
}
