enum AudioDeviceKind { inputMicOrLine, outputPhysical, loopbackCaptureSource }

enum AudioPermissionState { unknown, granted, denied, permanentlyDenied }

enum AudioRouteStatus {
  idle,
  connecting,
  running,
  bypassed,
  silenceDetected,
  deviceDisconnected,
  noDevice,
  permissionDenied,
  error,
}

class AudioDevice {
  const AudioDevice({
    required this.id,
    required this.name,
    required this.kind,
    this.sampleRateHz = 48000,
    this.minPeriodFrames,
    this.defaultPeriodFrames,
    this.isDefault = false,
  });

  final String id;
  final String name;
  final AudioDeviceKind kind;
  final int sampleRateHz;
  final int? minPeriodFrames;
  final int? defaultPeriodFrames;
  final bool isDefault;
}
