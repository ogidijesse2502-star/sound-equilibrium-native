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
    this.captureGetnextCalls = 0,
    this.capturePacketCount = 0,
    this.captureFrames = 0,
    this.captureSilentPackets = 0,
    this.captureNullDataPackets = 0,
    this.captureNonzeroSamples = 0,
    this.capturePeakAbsMicrounits = 0,
    this.captureLastGetnextHresult = 0,
    this.captureLastGetbufferHresult = 0,
    this.captureLastReleasebufferHresult = 0,
    this.captureGetmixformatHresult = 0,
    this.captureFormatChannels = 0,
    this.captureFormatBits = 0,
    this.captureFormatBlockAlign = 0,
    this.captureFormatTag = 0,
    this.captureFormatSubtype = 0,
    this.dspProcessBlockCalls = 0,
    this.dspInputNonzeroSamples = 0,
    this.dspInputPeakAbsMicrounits = 0,
    this.dspOutputNonzeroSamples = 0,
    this.dspOutputPeakAbsMicrounits = 0,
    this.meterSequence = 0,
    this.meterInputPeakDbfs = -120.0,
    this.meterOutputPeakDbfs = -120.0,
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
  final int captureGetnextCalls;
  final int capturePacketCount;
  final int captureFrames;
  final int captureSilentPackets;
  final int captureNullDataPackets;
  final int captureNonzeroSamples;
  final int capturePeakAbsMicrounits;
  final int captureLastGetnextHresult;
  final int captureLastGetbufferHresult;
  final int captureLastReleasebufferHresult;
  final int captureGetmixformatHresult;
  final int captureFormatChannels;
  final int captureFormatBits;
  final int captureFormatBlockAlign;
  final int captureFormatTag;
  final int captureFormatSubtype;
  final int dspProcessBlockCalls;
  final int dspInputNonzeroSamples;
  final int dspInputPeakAbsMicrounits;
  final int dspOutputNonzeroSamples;
  final int dspOutputPeakAbsMicrounits;
  final int meterSequence;
  final double meterInputPeakDbfs;
  final double meterOutputPeakDbfs;

  String get captureSampleFormatLabel => switch (captureFormatSubtype) {
        1 => 'IEEE float',
        2 => 'PCM',
        _ => 'unknown',
      };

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
