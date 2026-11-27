/// Room Analyzer domain models (Phase 1).
/// Strictly separated from SoundProfile (audio-effect settings).
/// All spectrum values are explicitly relative digital dBFS (uncalibrated).

class SystemProfile {
  const SystemProfile({
    this.schemaVersion = 1,
    required this.id,
    required this.name,
    this.speakers = '',
    this.microphone = '',
    this.roomNotes = '',
    required this.updatedAtUtc,
  });

  final int schemaVersion;
  final String id;
  final String name;
  final String speakers;
  final String microphone;
  final String roomNotes;
  final DateTime updatedAtUtc;

  SystemProfile copyWith({
    String? name,
    String? speakers,
    String? microphone,
    String? roomNotes,
    DateTime? updatedAtUtc,
  }) {
    return SystemProfile(
      schemaVersion: schemaVersion,
      id: id,
      name: name ?? this.name,
      speakers: speakers ?? this.speakers,
      microphone: microphone ?? this.microphone,
      roomNotes: roomNotes ?? this.roomNotes,
      updatedAtUtc: updatedAtUtc ?? DateTime.now().toUtc(),
    );
  }

  Map<String, dynamic> toJson() => {
        'schemaVersion': schemaVersion,
        'id': id,
        'name': name,
        'speakers': speakers,
        'microphone': microphone,
        'roomNotes': roomNotes,
        'updatedAtUtc': updatedAtUtc.toUtc().toIso8601String(),
      };

  factory SystemProfile.fromJson(Map<String, dynamic> json) {
    return SystemProfile(
      schemaVersion: (json['schemaVersion'] as num?)?.toInt() ?? 1,
      id: json['id'] as String? ?? 'default-room',
      name: json['name'] as String? ?? 'Default Room Setup',
      speakers: json['speakers'] as String? ?? '',
      microphone: json['microphone'] as String? ?? '',
      roomNotes: json['roomNotes'] as String? ?? '',
      updatedAtUtc: DateTime.tryParse(json['updatedAtUtc'] as String? ?? '')?.toUtc() ??
          DateTime.now().toUtc(),
    );
  }
}

class SpectrumReading {
  const SpectrumReading({
    required this.valid,
    required this.sampleRateHz,
    required this.fftSize,
    required this.binFreqsHz,
    required this.binRelDbfs,
    required this.lowBandRelDbfs,
    required this.midBandRelDbfs,
    required this.highBandRelDbfs,
    required this.overallRmsDbfs,
    required this.peakTonalFreqHz,
    required this.peakTonalProminenceDb,
  });

  final bool valid;
  final int sampleRateHz;
  final int fftSize;
  final List<double> binFreqsHz;
  final List<double> binRelDbfs;
  final double lowBandRelDbfs;
  final double midBandRelDbfs;
  final double highBandRelDbfs;
  final double overallRmsDbfs;
  final double peakTonalFreqHz;
  final double peakTonalProminenceDb;

  bool get isSilence => overallRmsDbfs <= -75.0;

  static SpectrumReading empty() => SpectrumReading(
        valid: false,
        sampleRateHz: 48000,
        fftSize: 4096,
        binFreqsHz: List<double>.filled(64, 0.0),
        binRelDbfs: List<double>.filled(64, -120.0),
        lowBandRelDbfs: -120.0,
        midBandRelDbfs: -120.0,
        highBandRelDbfs: -120.0,
        overallRmsDbfs: -120.0,
        peakTonalFreqHz: 0.0,
        peakTonalProminenceDb: 0.0,
      );
}

class PositionSample {
  const PositionSample({
    required this.id,
    required this.positionLabel,
    required this.capturedAtUtc,
    required this.lowBandRelDbfs,
    required this.midBandRelDbfs,
    required this.highBandRelDbfs,
    required this.overallRmsDbfs,
    required this.peakTonalFreqHz,
    required this.peakTonalProminenceDb,
    this.notes = '',
  });

  final String id;
  final String positionLabel;
  final DateTime capturedAtUtc;
  final double lowBandRelDbfs;
  final double midBandRelDbfs;
  final double highBandRelDbfs;
  final double overallRmsDbfs;
  final double peakTonalFreqHz;
  final double peakTonalProminenceDb;
  final String notes;

  Map<String, dynamic> toJson() => {
        'id': id,
        'positionLabel': positionLabel,
        'capturedAtUtc': capturedAtUtc.toUtc().toIso8601String(),
        'lowBandRelDbfs': lowBandRelDbfs,
        'midBandRelDbfs': midBandRelDbfs,
        'highBandRelDbfs': highBandRelDbfs,
        'overallRmsDbfs': overallRmsDbfs,
        'peakTonalFreqHz': peakTonalFreqHz,
        'peakTonalProminenceDb': peakTonalProminenceDb,
        'notes': notes,
      };

  factory PositionSample.fromJson(Map<String, dynamic> json) {
    return PositionSample(
      id: json['id'] as String? ?? '',
      positionLabel: json['positionLabel'] as String? ?? 'Unnamed Position',
      capturedAtUtc: DateTime.tryParse(json['capturedAtUtc'] as String? ?? '')?.toUtc() ??
          DateTime.now().toUtc(),
      lowBandRelDbfs: (json['lowBandRelDbfs'] as num?)?.toDouble() ?? -120.0,
      midBandRelDbfs: (json['midBandRelDbfs'] as num?)?.toDouble() ?? -120.0,
      highBandRelDbfs: (json['highBandRelDbfs'] as num?)?.toDouble() ?? -120.0,
      overallRmsDbfs: (json['overallRmsDbfs'] as num?)?.toDouble() ?? -120.0,
      peakTonalFreqHz: (json['peakTonalFreqHz'] as num?)?.toDouble() ?? 0.0,
      peakTonalProminenceDb: (json['peakTonalProminenceDb'] as num?)?.toDouble() ?? 0.0,
      notes: json['notes'] as String? ?? '',
    );
  }
}

class AnalyzerSession {
  const AnalyzerSession({
    this.schemaVersion = 1,
    required this.id,
    required this.systemProfileId,
    required this.inputDeviceName,
    this.calibrationStatus = 'uncalibrated_relative_dbfs',
    required this.createdAtUtc,
    required this.samples,
  });

  final int schemaVersion;
  final String id;
  final String systemProfileId;
  final String inputDeviceName;
  final String calibrationStatus;
  final DateTime createdAtUtc;
  final List<PositionSample> samples;

  AnalyzerSession copyWith({List<PositionSample>? samples}) {
    return AnalyzerSession(
      schemaVersion: schemaVersion,
      id: id,
      systemProfileId: systemProfileId,
      inputDeviceName: inputDeviceName,
      calibrationStatus: calibrationStatus,
      createdAtUtc: createdAtUtc,
      samples: samples ?? this.samples,
    );
  }

  Map<String, dynamic> toJson() => {
        'schemaVersion': schemaVersion,
        'id': id,
        'systemProfileId': systemProfileId,
        'inputDeviceName': inputDeviceName,
        'calibrationStatus': calibrationStatus,
        'createdAtUtc': createdAtUtc.toUtc().toIso8601String(),
        'samples': samples.map((s) => s.toJson()).toList(),
      };

  factory AnalyzerSession.fromJson(Map<String, dynamic> json) {
    final rawSamples = (json['samples'] as List<dynamic>? ?? const []);
    return AnalyzerSession(
      schemaVersion: (json['schemaVersion'] as num?)?.toInt() ?? 1,
      id: json['id'] as String? ?? '',
      systemProfileId: json['systemProfileId'] as String? ?? 'default-room',
      inputDeviceName: json['inputDeviceName'] as String? ?? 'Unknown input',
      calibrationStatus: json['calibrationStatus'] as String? ?? 'uncalibrated_relative_dbfs',
      createdAtUtc: DateTime.tryParse(json['createdAtUtc'] as String? ?? '')?.toUtc() ??
          DateTime.now().toUtc(),
      samples: rawSamples
          .whereType<Map<String, dynamic>>()
          .map(PositionSample.fromJson)
          .toList(),
    );
  }
}
