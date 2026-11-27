/// Deterministic versioned schema migration helpers (Phases 1–4).
/// Preserves user settings and profiles safely across future schema upgrades.
class SchemaMigrator {
  static const int currentSoundProfileSchema = 1;
  static const int currentRoomAnalyzerSchema = 1;

  /// Migrates any older or legacy SoundProfile JSON payload to schemaVersion 1.
  /// Normalizes negative maxCutDb (legacy Revision 1 drafts) to non-negative magnitude.
  static Map<String, dynamic> migrateSoundProfileJson(Map<String, dynamic> raw) {
    final copy = Map<String, dynamic>.from(raw);
    final version = (copy['schemaVersion'] as num?)?.toInt() ?? 0;

    if (version < 1) {
      copy['schemaVersion'] = 1;
    }

    if (copy['leveler'] is Map<String, dynamic>) {
      final lev = Map<String, dynamic>.from(copy['leveler'] as Map<String, dynamic>);
      if (lev['maxCutDb'] is num) {
        lev['maxCutDb'] = (lev['maxCutDb'] as num).toDouble().abs();
      }
      if (lev['maxBoostDb'] is num) {
        lev['maxBoostDb'] = (lev['maxBoostDb'] as num).toDouble().abs();
      }
      copy['leveler'] = lev;
    }

    if (copy['outputTrimDb'] is num) {
      final outTrim = (copy['outputTrimDb'] as num).toDouble();
      if (outTrim > 0.0) copy['outputTrimDb'] = 0.0;
    }
    return copy;
  }

  static Map<String, dynamic> migrateAnalyzerSessionJson(Map<String, dynamic> raw) {
    final copy = Map<String, dynamic>.from(raw);
    if ((copy['schemaVersion'] as num?)?.toInt() == null) {
      copy['schemaVersion'] = currentRoomAnalyzerSchema;
    }
    copy.putIfAbsent('calibrationStatus', () => 'uncalibrated_relative_dbfs');
    return copy;
  }
}
