/// Phase 4 Recording domain models & sidecar metadata representation.

enum RecordingTrackSelection {
  raw('Raw Input Only'),
  processed('Processed Only'),
  paired('Paired (Raw + Processed)');

  const RecordingTrackSelection(this.label);
  final String label;
}

enum RecordingSampleFormat {
  pcm16('16-bit PCM WAV', 16),
  pcm24('24-bit PCM WAV', 24),
  float32('32-bit Float WAV', 32);

  const RecordingSampleFormat(this.label, this.bitDepth);
  final String label;
  final int bitDepth;
}

class RecordingHealth {
  const RecordingHealth({
    this.droppedFrames = 0,
    this.queueOverflows = 0,
    this.inputClipped = false,
    this.outputClipped = false,
    this.writeError = false,
    this.partialFilePreserved = false,
    this.interruptedReason,
  });

  final int droppedFrames;
  final int queueOverflows;
  final bool inputClipped;
  final bool outputClipped;
  final bool writeError;
  final bool partialFilePreserved;
  final String? interruptedReason;

  bool get hasIssues =>
      droppedFrames > 0 ||
      queueOverflows > 0 ||
      inputClipped ||
      outputClipped ||
      writeError ||
      (interruptedReason != null && interruptedReason!.isNotEmpty);

  factory RecordingHealth.fromJson(Map<String, dynamic> json) {
    return RecordingHealth(
      droppedFrames: (json['droppedFrames'] as num?)?.toInt() ?? 0,
      queueOverflows: (json['queueOverflows'] as num?)?.toInt() ?? 0,
      inputClipped: json['inputClipped'] as bool? ?? false,
      outputClipped: json['outputClipped'] as bool? ?? false,
      writeError: json['writeError'] as bool? ?? false,
      partialFilePreserved: json['partialFilePreserved'] as bool? ?? false,
      interruptedReason: json['interruptedReason'] as String?,
    );
  }
}

class RecordingRecord {
  const RecordingRecord({
    this.schemaVersion = 1,
    required this.id,
    required this.directoryPath,
    required this.baseFilename,
    required this.startedAtUtc,
    required this.endedAtUtc,
    required this.durationSeconds,
    required this.routeMode,
    required this.sourceDeviceName,
    required this.outputDeviceName,
    required this.trackSelection,
    this.rawWavName,
    this.processedWavName,
    required this.sampleRateHz,
    required this.channels,
    required this.bitDepth,
    required this.profileName,
    required this.health,
  });

  final int schemaVersion;
  final String id;
  final String directoryPath;
  final String baseFilename;
  final DateTime startedAtUtc;
  final DateTime endedAtUtc;
  final double durationSeconds;
  final String routeMode;
  final String sourceDeviceName;
  final String outputDeviceName;
  final String trackSelection;
  final String? rawWavName;
  final String? processedWavName;
  final int sampleRateHz;
  final int channels;
  final int bitDepth;
  final String profileName;
  final RecordingHealth health;

  static String buildSafeBaseFilename({
    required DateTime timestampUtc,
    required String routeTag,
    required String profileName,
  }) {
    String pad2(int n) => n.toString().padLeft(2, '0');
    final stamp =
        '${timestampUtc.year}-${pad2(timestampUtc.month)}-${pad2(timestampUtc.day)}_'
        '${pad2(timestampUtc.hour)}-${pad2(timestampUtc.minute)}-${pad2(timestampUtc.second)}';
    final cleanRoute = routeTag.replaceAll(RegExp(r'[^a-zA-Z0-9_-]'), '_');
    final cleanProfile = profileName
        .toLowerCase()
        .replaceAll(RegExp(r'[^a-z0-9]+'), '_')
        .replaceAll(RegExp(r'^_+|_+$'), '');
    return '${stamp}_${cleanRoute}_${cleanProfile.isEmpty ? 'custom' : cleanProfile}';
  }

  factory RecordingRecord.fromSidecarJson({
    required String directoryPath,
    required String baseFilename,
    required Map<String, dynamic> json,
  }) {
    final files = (json['files'] as Map<String, dynamic>?) ?? const {};
    final fmt = (json['format'] as Map<String, dynamic>?) ?? const {};
    final snap = (json['soundProfileSnapshot'] as Map<String, dynamic>?) ?? const {};
    final health = (json['health'] as Map<String, dynamic>?) ?? const {};
    return RecordingRecord(
      schemaVersion: (json['schemaVersion'] as num?)?.toInt() ?? 1,
      id: baseFilename,
      directoryPath: directoryPath,
      baseFilename: baseFilename,
      startedAtUtc:
          DateTime.tryParse(json['startedAtUtc'] as String? ?? '')?.toUtc() ?? DateTime.now().toUtc(),
      endedAtUtc:
          DateTime.tryParse(json['endedAtUtc'] as String? ?? '')?.toUtc() ?? DateTime.now().toUtc(),
      durationSeconds: (json['durationSeconds'] as num?)?.toDouble() ?? 0.0,
      routeMode: json['routeMode'] as String? ?? 'mic_monitor',
      sourceDeviceName: json['sourceDeviceName'] as String? ?? 'Unknown',
      outputDeviceName: json['outputDeviceName'] as String? ?? 'None',
      trackSelection: json['trackSelection'] as String? ?? 'processed',
      rawWavName: files['rawWav'] as String?,
      processedWavName: files['processedWav'] as String?,
      sampleRateHz: (fmt['sampleRateHz'] as num?)?.toInt() ?? 48000,
      channels: (fmt['channels'] as num?)?.toInt() ?? 2,
      bitDepth: (fmt['bitDepth'] as num?)?.toInt() ?? 24,
      profileName: snap['name'] as String? ?? 'Custom',
      health: RecordingHealth.fromJson(health),
    );
  }
}
