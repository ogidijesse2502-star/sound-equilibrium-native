import 'dart:convert';
import 'dart:io';

import 'package:path/path.dart' as p;

import '../../domain/models/recording_models.dart';
import '../../domain/models/room_analyzer_models.dart';
import '../../domain/models/sound_profile.dart';
import '../../domain/services/schema_migrator.dart';
import 'app_store.dart';

/// Local-first versioned JSON persistence (Phases 1, 3, 4).
/// Keeps settings, Room Analyzer sessions, and SoundProfiles strictly separate
/// from the user-visible WAV recording directory.
class LocalJsonStore implements AppStore {
  LocalJsonStore({required String appDataDirPath, required String defaultRecordingsDirPath})
      : _appDataDir = Directory(appDataDirPath),
        _recordingsDir = Directory(defaultRecordingsDirPath);

  final Directory _appDataDir;
  Directory _recordingsDir;

  @override
  String get appDataDirPath => _appDataDir.path;
  @override
  String get recordingsDirPath => _recordingsDir.path;
  @override
  bool get isPersistent => true;
  @override
  String? get storageNotice => null;

  @override
  Future<void> setRecordingsDir(String path) async {
    _recordingsDir = Directory(path);
    await _recordingsDir.create(recursive: true);
  }

  @override
  Future<void> ensureDirectories() async {
    await _appDataDir.create(recursive: true);
    await _recordingsDir.create(recursive: true);
  }

  File get _systemProfileFile => File(p.join(_appDataDir.path, 'system_profile_v1.json'));
  File get _analyzerSessionsFile => File(p.join(_appDataDir.path, 'analyzer_sessions_v1.json'));
  File get _customProfilesFile => File(p.join(_appDataDir.path, 'sound_profiles_v1.json'));

  /* --- Phase 1: Room Analyzer Persistence --- */

  @override
  Future<SystemProfile> loadSystemProfile() async {
    await ensureDirectories();
    if (!await _systemProfileFile.exists()) {
      return SystemProfile(
        id: 'default-room',
        name: 'Primary Room Setup',
        updatedAtUtc: DateTime.now().toUtc(),
      );
    }
    try {
      final raw = jsonDecode(await _systemProfileFile.readAsString()) as Map<String, dynamic>;
      return SystemProfile.fromJson(raw);
    } catch (_) {
      return SystemProfile(
        id: 'default-room',
        name: 'Primary Room Setup',
        updatedAtUtc: DateTime.now().toUtc(),
      );
    }
  }

  @override
  Future<void> saveSystemProfile(SystemProfile profile) async {
    await ensureDirectories();
    const encoder = JsonEncoder.withIndent('  ');
    await _systemProfileFile.writeAsString(encoder.convert(profile.toJson()));
  }

  @override
  Future<List<AnalyzerSession>> loadAnalyzerSessions() async {
    await ensureDirectories();
    if (!await _analyzerSessionsFile.exists()) return [];
    try {
      final list = jsonDecode(await _analyzerSessionsFile.readAsString()) as List<dynamic>;
      return list
          .whereType<Map<String, dynamic>>()
          .map(SchemaMigrator.migrateAnalyzerSessionJson)
          .map(AnalyzerSession.fromJson)
          .toList();
    } catch (_) {
      return [];
    }
  }

  @override
  Future<void> saveAnalyzerSessions(List<AnalyzerSession> sessions) async {
    await ensureDirectories();
    const encoder = JsonEncoder.withIndent('  ');
    await _analyzerSessionsFile
        .writeAsString(encoder.convert(sessions.map((s) => s.toJson()).toList()));
  }

  /* --- Phase 3: Custom SoundProfile Persistence (Factory profiles are immutable constants) --- */

  @override
  Future<List<SoundProfile>> loadCustomSoundProfiles() async {
    await ensureDirectories();
    if (!await _customProfilesFile.exists()) return [];
    try {
      final list = jsonDecode(await _customProfilesFile.readAsString()) as List<dynamic>;
      return list
          .whereType<Map<String, dynamic>>()
          .map(SchemaMigrator.migrateSoundProfileJson)
          .map(SoundProfile.fromJson)
          .where((sp) => !sp.isFactory)
          .toList();
    } catch (_) {
      return [];
    }
  }

  @override
  Future<void> saveCustomSoundProfiles(List<SoundProfile> customProfiles) async {
    await ensureDirectories();
    const encoder = JsonEncoder.withIndent('  ');
    final onlyCustom = customProfiles.where((sp) => !sp.isFactory).map((s) => s.toJson()).toList();
    await _customProfilesFile.writeAsString(encoder.convert(onlyCustom));
  }

  /* --- Phase 4: Recording Library Discovery (reads .meta.json sidecars in user recording folder) --- */

  @override
  Future<List<RecordingRecord>> scanRecordingLibrary() async {
    await ensureDirectories();
    if (!await _recordingsDir.exists()) return [];

    final records = <RecordingRecord>[];
    await for (final entity in _recordingsDir.list()) {
      if (entity is File && entity.path.endsWith('.meta.json')) {
        try {
          final parsed = jsonDecode(await entity.readAsString()) as Map<String, dynamic>;
          final baseName = p.basename(entity.path).replaceAll('.meta.json', '');
          records.add(
            RecordingRecord.fromSidecarJson(
              directoryPath: _recordingsDir.path,
              baseFilename: baseName,
              json: parsed,
            ),
          );
        } catch (_) {
          // Ignore malformed sidecar files without crashing the library.
        }
      }
    }
    records.sort((a, b) => b.startedAtUtc.compareTo(a.startedAtUtc));
    return records;
  }

  @override
  Future<void> deleteRecording(RecordingRecord record) async {
    final candidates = <String>[
      p.join(record.directoryPath, '${record.baseFilename}.meta.json'),
      if (record.rawWavName != null && record.rawWavName!.isNotEmpty)
        p.join(record.directoryPath, record.rawWavName!),
      if (record.processedWavName != null && record.processedWavName!.isNotEmpty)
        p.join(record.directoryPath, record.processedWavName!),
    ];
    for (final filePath in candidates) {
      final f = File(filePath);
      if (await f.exists()) {
        await f.delete();
      }
    }
  }
}
