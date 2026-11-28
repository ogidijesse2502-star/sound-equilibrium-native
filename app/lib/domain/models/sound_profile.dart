/// Phase 3 Versioned SoundProfile Domain Model (schemaVersion = 1).
/// Strictly separated from Room Analyzer equipment/room SystemProfile data.
///
/// Enforced sign invariants matching native/engine/include/se_audio_engine.h:
/// - maxBoostDb >= 0.0 ([0.0, 12.0] dB)
/// - maxCutDb   >= 0.0 ([0.0, 24.0] dB)
/// - outputTrimDb <= 0.0 ([-24.0, 0.0] dB — attenuation-only pre-limiter trim; limiter runs strictly last)

enum BalanceStrengthPreset {
  gentle('Gentle', 0.25, 4.0, 8.0),
  balanced('Balanced', 0.45, 6.0, 12.0),
  strong('Strong', 0.70, 9.0, 16.0),
  custom('Custom', 0.45, 6.0, 12.0);

  const BalanceStrengthPreset(
    this.label,
    this.defaultStrength,
    this.defaultMaxBoostDb,
    this.defaultMaxCutDb,
  );

  final String label;
  final double defaultStrength;
  final double defaultMaxBoostDb;
  final double defaultMaxCutDb;
}

class SoundProfile {
  const SoundProfile({
    this.schemaVersion = 1,
    required this.id,
    required this.name,
    required this.description,
    required this.isFactory,
    this.eqEnabled = true,
    required this.eqBandGainsDb,
    this.headroomTrimDb = -1.0,
    this.outputTrimDb = 0.0,
    this.levelerEnabled = true,
    this.balanceStrength = 0.45,
    this.maxBoostDb = 6.0,
    this.maxCutDb = 12.0,
    this.noiseGateFloorDbfs = -50.0,
    this.levelerAttackMs = 80.0,
    this.levelerReleaseMs = 400.0,
    this.compEnabled = true,
    this.compThresholdDbfs = -18.0,
    this.compRatio = 2.0,
    this.compKneeDb = 6.0,
    this.compAttackMs = 15.0,
    this.compReleaseMs = 150.0,
    this.limiterEnabled = true,
    this.limiterCeilingDbfs = -1.0,
    this.limiterReleaseMs = 60.0,
  }) : assert(eqBandGainsDb.length == 10);

  static const int currentSchemaVersion = 1;
  static const int eqBandCount = 10;

  static const List<int> eqBandCenterFreqsHz = [
    31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000,
  ];

  static const List<String> eqBandLabels = [
    '31', '62', '125', '250', '500', '1k', '2k', '4k', '8k', '16k',
  ];

  final int schemaVersion;
  final String id;
  final String name;
  final String description;
  final bool isFactory;

  final bool eqEnabled;
  final List<double> eqBandGainsDb;
  final double headroomTrimDb;
  final double outputTrimDb;

  final bool levelerEnabled;
  final double balanceStrength;
  final double maxBoostDb;
  final double maxCutDb;
  final double noiseGateFloorDbfs;
  final double levelerAttackMs;
  final double levelerReleaseMs;

  final bool compEnabled;
  final double compThresholdDbfs;
  final double compRatio;
  final double compKneeDb;
  final double compAttackMs;
  final double compReleaseMs;

  final bool limiterEnabled;
  final double limiterCeilingDbfs;
  final double limiterReleaseMs;

  BalanceStrengthPreset get strengthPreset {
    if ((balanceStrength - BalanceStrengthPreset.gentle.defaultStrength).abs() < 0.02 &&
        (maxBoostDb - BalanceStrengthPreset.gentle.defaultMaxBoostDb).abs() < 0.25 &&
        (maxCutDb - BalanceStrengthPreset.gentle.defaultMaxCutDb).abs() < 0.25) {
      return BalanceStrengthPreset.gentle;
    }
    if ((balanceStrength - BalanceStrengthPreset.balanced.defaultStrength).abs() < 0.02 &&
        (maxBoostDb - BalanceStrengthPreset.balanced.defaultMaxBoostDb).abs() < 0.25 &&
        (maxCutDb - BalanceStrengthPreset.balanced.defaultMaxCutDb).abs() < 0.25) {
      return BalanceStrengthPreset.balanced;
    }
    if ((balanceStrength - BalanceStrengthPreset.strong.defaultStrength).abs() < 0.02 &&
        (maxBoostDb - BalanceStrengthPreset.strong.defaultMaxBoostDb).abs() < 0.25 &&
        (maxCutDb - BalanceStrengthPreset.strong.defaultMaxCutDb).abs() < 0.25) {
      return BalanceStrengthPreset.strong;
    }
    return BalanceStrengthPreset.custom;
  }

  SoundProfile sanitized() {
    final safeBands = List<double>.generate(
      10,
      (i) => (i < eqBandGainsDb.length ? eqBandGainsDb[i] : 0.0).clamp(-12.0, 12.0),
    );
    return SoundProfile(
      schemaVersion: schemaVersion,
      id: id,
      name: name.trim().isEmpty ? 'Untitled Profile' : name.trim(),
      description: description,
      isFactory: isFactory,
      eqEnabled: eqEnabled,
      eqBandGainsDb: safeBands,
      headroomTrimDb: headroomTrimDb.clamp(-24.0, 12.0),
      outputTrimDb: outputTrimDb.clamp(-24.0, 0.0),
      levelerEnabled: levelerEnabled,
      balanceStrength: balanceStrength.clamp(0.0, 1.0),
      maxBoostDb: maxBoostDb.abs().clamp(0.0, 12.0),
      maxCutDb: maxCutDb.abs().clamp(0.0, 24.0),
      noiseGateFloorDbfs: noiseGateFloorDbfs.clamp(-80.0, -30.0),
      levelerAttackMs: levelerAttackMs.clamp(20.0, 500.0),
      levelerReleaseMs: levelerReleaseMs.clamp(100.0, 2000.0),
      compEnabled: compEnabled,
      compThresholdDbfs: compThresholdDbfs.clamp(-36.0, 0.0),
      compRatio: compRatio.clamp(1.0, 10.0),
      compKneeDb: compKneeDb.clamp(0.0, 12.0),
      compAttackMs: compAttackMs.clamp(1.0, 100.0),
      compReleaseMs: compReleaseMs.clamp(20.0, 1000.0),
      limiterEnabled: limiterEnabled,
      limiterCeilingDbfs: limiterCeilingDbfs.clamp(-6.0, -0.1),
      limiterReleaseMs: limiterReleaseMs.clamp(10.0, 500.0),
    );
  }

  SoundProfile copyWith({
    String? id,
    String? name,
    String? description,
    bool? isFactory,
    bool? eqEnabled,
    List<double>? eqBandGainsDb,
    double? headroomTrimDb,
    double? outputTrimDb,
    bool? levelerEnabled,
    double? balanceStrength,
    double? maxBoostDb,
    double? maxCutDb,
    double? noiseGateFloorDbfs,
    double? levelerAttackMs,
    double? levelerReleaseMs,
    bool? compEnabled,
    double? compThresholdDbfs,
    double? compRatio,
    double? compKneeDb,
    double? compAttackMs,
    double? compReleaseMs,
    bool? limiterEnabled,
    double? limiterCeilingDbfs,
    double? limiterReleaseMs,
  }) {
    return SoundProfile(
      schemaVersion: schemaVersion,
      id: id ?? this.id,
      name: name ?? this.name,
      description: description ?? this.description,
      isFactory: isFactory ?? this.isFactory,
      eqEnabled: eqEnabled ?? this.eqEnabled,
      eqBandGainsDb: eqBandGainsDb ?? List<double>.from(this.eqBandGainsDb),
      headroomTrimDb: headroomTrimDb ?? this.headroomTrimDb,
      outputTrimDb: outputTrimDb ?? this.outputTrimDb,
      levelerEnabled: levelerEnabled ?? this.levelerEnabled,
      balanceStrength: balanceStrength ?? this.balanceStrength,
      maxBoostDb: maxBoostDb ?? this.maxBoostDb,
      maxCutDb: maxCutDb ?? this.maxCutDb,
      noiseGateFloorDbfs: noiseGateFloorDbfs ?? this.noiseGateFloorDbfs,
      levelerAttackMs: levelerAttackMs ?? this.levelerAttackMs,
      levelerReleaseMs: levelerReleaseMs ?? this.levelerReleaseMs,
      compEnabled: compEnabled ?? this.compEnabled,
      compThresholdDbfs: compThresholdDbfs ?? this.compThresholdDbfs,
      compRatio: compRatio ?? this.compRatio,
      compKneeDb: compKneeDb ?? this.compKneeDb,
      compAttackMs: compAttackMs ?? this.compAttackMs,
      compReleaseMs: compReleaseMs ?? this.compReleaseMs,
      limiterEnabled: limiterEnabled ?? this.limiterEnabled,
      limiterCeilingDbfs: limiterCeilingDbfs ?? this.limiterCeilingDbfs,
      limiterReleaseMs: limiterReleaseMs ?? this.limiterReleaseMs,
    ).sanitized();
  }

  /// Creates an editable user copy of any profile (factory profiles remain read-only).
  SoundProfile duplicateAsCustom({required String newId, required String newName}) {
    return copyWith(
      id: newId,
      name: newName,
      isFactory: false,
    );
  }

  bool dspEquals(SoundProfile other) {
    if (eqEnabled != other.eqEnabled ||
        levelerEnabled != other.levelerEnabled ||
        compEnabled != other.compEnabled ||
        limiterEnabled != other.limiterEnabled) {
      return false;
    }
    for (var i = 0; i < 10; i++) {
      if ((eqBandGainsDb[i] - other.eqBandGainsDb[i]).abs() > 1e-3) return false;
    }
    return (headroomTrimDb - other.headroomTrimDb).abs() < 1e-3 &&
        (outputTrimDb - other.outputTrimDb).abs() < 1e-3 &&
        (balanceStrength - other.balanceStrength).abs() < 1e-3 &&
        (maxBoostDb - other.maxBoostDb).abs() < 1e-3 &&
        (maxCutDb - other.maxCutDb).abs() < 1e-3 &&
        (noiseGateFloorDbfs - other.noiseGateFloorDbfs).abs() < 1e-3 &&
        (levelerAttackMs - other.levelerAttackMs).abs() < 1e-2 &&
        (levelerReleaseMs - other.levelerReleaseMs).abs() < 1e-2 &&
        (compThresholdDbfs - other.compThresholdDbfs).abs() < 1e-3 &&
        (compRatio - other.compRatio).abs() < 1e-3 &&
        (compKneeDb - other.compKneeDb).abs() < 1e-3 &&
        (compAttackMs - other.compAttackMs).abs() < 1e-2 &&
        (compReleaseMs - other.compReleaseMs).abs() < 1e-2 &&
        (limiterCeilingDbfs - other.limiterCeilingDbfs).abs() < 1e-3 &&
        (limiterReleaseMs - other.limiterReleaseMs).abs() < 1e-2;
  }

  Map<String, dynamic> toJson() => {
        'schemaVersion': schemaVersion,
        'id': id,
        'name': name,
        'description': description,
        'isFactory': isFactory,
        'eq': {
          'enabled': eqEnabled,
          'bandsHz': eqBandCenterFreqsHz,
          'gainsDb': eqBandGainsDb,
        },
        'headroomTrimDb': headroomTrimDb,
        'outputTrimDb': outputTrimDb,
        'leveler': {
          'enabled': levelerEnabled,
          'strength': balanceStrength,
          'maxBoostDb': maxBoostDb,
          'maxCutDb': maxCutDb,
          'noiseGateFloorDbfs': noiseGateFloorDbfs,
          'attackMs': levelerAttackMs,
          'releaseMs': levelerReleaseMs,
        },
        'compressor': {
          'enabled': compEnabled,
          'thresholdDbfs': compThresholdDbfs,
          'ratio': compRatio,
          'kneeDb': compKneeDb,
          'attackMs': compAttackMs,
          'releaseMs': compReleaseMs,
        },
        'limiter': {
          'enabled': limiterEnabled,
          'ceilingDbfs': limiterCeilingDbfs,
          'releaseMs': limiterReleaseMs,
        },
      };

  factory SoundProfile.fromJson(Map<String, dynamic> json) {
    final eq = (json['eq'] as Map<String, dynamic>?) ?? const {};
    final lev = (json['leveler'] as Map<String, dynamic>?) ?? const {};
    final comp = (json['compressor'] as Map<String, dynamic>?) ?? const {};
    final lim = (json['limiter'] as Map<String, dynamic>?) ?? const {};
    final rawGains = (eq['gainsDb'] as List<dynamic>? ?? const []);
    final gains = List<double>.generate(
      10,
      (i) => i < rawGains.length ? (rawGains[i] as num).toDouble() : 0.0,
    );

    return SoundProfile(
      schemaVersion: (json['schemaVersion'] as num?)?.toInt() ?? 1,
      id: json['id'] as String? ?? 'custom-imported',
      name: json['name'] as String? ?? 'Imported Profile',
      description: json['description'] as String? ?? '',
      isFactory: json['isFactory'] as bool? ?? false,
      eqEnabled: eq['enabled'] as bool? ?? true,
      eqBandGainsDb: gains,
      headroomTrimDb: (json['headroomTrimDb'] as num?)?.toDouble() ?? -1.0,
      outputTrimDb: (json['outputTrimDb'] as num?)?.toDouble() ?? 0.0,
      levelerEnabled: lev['enabled'] as bool? ?? true,
      balanceStrength: (lev['strength'] as num?)?.toDouble() ?? 0.45,
      maxBoostDb: ((lev['maxBoostDb'] as num?)?.toDouble() ?? 6.0).abs(),
      maxCutDb: ((lev['maxCutDb'] as num?)?.toDouble() ?? 12.0).abs(),
      noiseGateFloorDbfs: (lev['noiseGateFloorDbfs'] as num?)?.toDouble() ?? -50.0,
      levelerAttackMs: (lev['attackMs'] as num?)?.toDouble() ?? 80.0,
      levelerReleaseMs: (lev['releaseMs'] as num?)?.toDouble() ?? 400.0,
      compEnabled: comp['enabled'] as bool? ?? true,
      compThresholdDbfs: (comp['thresholdDbfs'] as num?)?.toDouble() ?? -18.0,
      compRatio: (comp['ratio'] as num?)?.toDouble() ?? 2.0,
      compKneeDb: (comp['kneeDb'] as num?)?.toDouble() ?? 6.0,
      compAttackMs: (comp['attackMs'] as num?)?.toDouble() ?? 15.0,
      compReleaseMs: (comp['releaseMs'] as num?)?.toDouble() ?? 150.0,
      limiterEnabled: lim['enabled'] as bool? ?? true,
      limiterCeilingDbfs: (lim['ceilingDbfs'] as num?)?.toDouble() ?? -1.0,
      limiterReleaseMs: (lim['releaseMs'] as num?)?.toDouble() ?? 60.0,
    ).sanitized();
  }

  /// Six read-only factory starting profiles matching native/engine/src/se_audio_engine.cpp.
  static const List<SoundProfile> factoryProfiles = [
    SoundProfile(
      id: 'factory-balanced',
      name: 'Balanced',
      description: 'Neutral tone curve with conservative level smoothing.',
      isFactory: true,
      eqBandGainsDb: [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0],
      headroomTrimDb: -1.0,
      balanceStrength: 0.45,
      maxBoostDb: 6.0,
      maxCutDb: 12.0,
      compThresholdDbfs: -18.0,
      compRatio: 2.0,
    ),
    SoundProfile(
      id: 'factory-speech-podcast',
      name: 'Speech / Podcast',
      description: 'Tames low rumble and lifts voice clarity with steady leveling.',
      isFactory: true,
      eqBandGainsDb: [-4.0, -3.0, -1.5, 0.0, 0.5, 1.5, 2.5, 2.0, 0.0, -1.0],
      headroomTrimDb: -2.5,
      balanceStrength: 0.60,
      maxBoostDb: 8.0,
      maxCutDb: 14.0,
      noiseGateFloorDbfs: -45.0,
      compThresholdDbfs: -20.0,
      compRatio: 3.0,
      compAttackMs: 10.0,
      compReleaseMs: 120.0,
    ),
    SoundProfile(
      id: 'factory-music-natural',
      name: 'Music / Natural',
      description: 'Adaptive leveler OFF by default to preserve musical macro-dynamics and quiet passages; subtle EQ warmth + light safety limiting.',
      isFactory: true,
      eqBandGainsDb: [1.0, 1.0, 0.5, 0.0, 0.0, 0.0, 0.5, 0.5, 1.0, 1.0],
      headroomTrimDb: -1.5,
      levelerEnabled: false,
      balanceStrength: 0.0,
      maxBoostDb: 0.0,
      maxCutDb: 0.0,
      noiseGateFloorDbfs: -56.0,
      compThresholdDbfs: -14.0,
      compRatio: 1.5,
      compAttackMs: 25.0,
      compReleaseMs: 220.0,
    ),
    SoundProfile(
      id: 'factory-movie-dialogue',
      name: 'Movie / Dialogue',
      description: 'Keeps dialogue intelligible while controlling sudden loud peaks.',
      isFactory: true,
      eqBandGainsDb: [-2.0, -1.0, -0.5, 0.0, 1.0, 2.0, 3.0, 2.5, 0.5, 0.0],
      headroomTrimDb: -3.0,
      balanceStrength: 0.55,
      maxBoostDb: 7.0,
      maxCutDb: 16.0,
      compThresholdDbfs: -22.0,
      compRatio: 3.2,
      compAttackMs: 8.0,
      compReleaseMs: 180.0,
    ),
    SoundProfile(
      id: 'factory-gaming-clarity',
      name: 'Gaming / Clarity',
      description: 'Reduces low muddiness and emphasizes positional mid-high cues.',
      isFactory: true,
      eqBandGainsDb: [-3.0, -2.0, -1.0, -0.5, 0.5, 1.5, 2.5, 3.0, 2.0, 0.5],
      headroomTrimDb: -3.0,
      balanceStrength: 0.50,
      maxBoostDb: 6.0,
      maxCutDb: 14.0,
      compThresholdDbfs: -19.0,
      compRatio: 2.5,
      compAttackMs: 6.0,
      compReleaseMs: 110.0,
    ),
    SoundProfile(
      id: 'factory-night-low-volume',
      name: 'Night / Low Volume',
      description: 'Stronger dynamic containment for quiet late-night listening.',
      isFactory: true,
      eqBandGainsDb: [-4.0, -2.5, -1.0, 0.5, 1.0, 1.5, 2.0, 1.5, 0.5, -0.5],
      headroomTrimDb: -2.5,
      balanceStrength: 0.70,
      maxBoostDb: 9.0,
      maxCutDb: 18.0,
      compThresholdDbfs: -24.0,
      compRatio: 4.0,
      compAttackMs: 5.0,
      compReleaseMs: 160.0,
      limiterCeilingDbfs: -2.0,
    ),
  ];
}
