import 'package:flutter_test/flutter_test.dart';
import 'package:sound_equilibrium/domain/models/sound_profile.dart';
import 'package:sound_equilibrium/domain/services/schema_migrator.dart';

void main() {
  group('SoundProfile Phase 3 invariants', () {
    test('provides exactly 6 read-only factory profiles with 10 EQ bands', () {
      expect(SoundProfile.factoryProfiles.length, 6);
      for (final p in SoundProfile.factoryProfiles) {
        expect(p.isFactory, isTrue);
        expect(p.eqBandGainsDb.length, 10);
        expect(p.outputTrimDb, lessThanOrEqualTo(0.0));
        expect(p.maxBoostDb, greaterThanOrEqualTo(0.0));
        expect(p.maxCutDb, greaterThanOrEqualTo(0.0));
      }
      final music = SoundProfile.factoryProfiles.firstWhere((p) => p.id == 'factory-music-natural');
      expect(music.levelerEnabled, isFalse);
      expect(music.balanceStrength, 0.0);
    });

    test('sanitized() enforces attenuation-only outputTrimDb and bounded EQ', () {
      final dirty = SoundProfile.factoryProfiles.first.copyWith(
        outputTrimDb: 6.0, // invalid positive boost post-limiter
        maxCutDb: -12.0, // negative cut magnitude must convert cleanly
        eqBandGainsDb: const [25.0, -30.0, 0, 0, 0, 0, 0, 0, 0, 0],
      );
      final clean = dirty.sanitized();
      expect(clean.outputTrimDb, 0.0);
      expect(clean.maxCutDb, 12.0);
      expect(clean.eqBandGainsDb[0], 12.0);
      expect(clean.eqBandGainsDb[1], -12.0);
    });

    test('JSON round-trip and legacy schema v0 migration work cleanly', () {
      final legacy = <String, dynamic>{
        'id': 'legacy-1',
        'name': 'Old Profile',
        'eqBandGainsDb': [1.0, 2.0, 3.0],
        'maxCutDb': -10.0,
        'outputTrimDb': 4.0,
      };
      final migrated = SchemaMigrator.migrateSoundProfileJson(legacy);
      final parsed = SoundProfile.fromJson(migrated);
      expect(parsed.schemaVersion, SoundProfile.currentSchemaVersion);
      expect(parsed.eqBandGainsDb.length, 10);
      expect(parsed.maxCutDb, 10.0);
      expect(parsed.outputTrimDb, 0.0);

      final roundTrip = SoundProfile.fromJson(parsed.toJson());
      expect(roundTrip.dspEquals(parsed), isTrue);
    });

    test('duplicateAsCustom creates mutable custom copy without mutating factory', () {
      final factory = SoundProfile.factoryProfiles.first;
      final copy = factory.duplicateAsCustom(newId: 'custom-1', newName: 'My Balanced');
      expect(copy.isFactory, isFalse);
      expect(factory.isFactory, isTrue);
      expect(copy.dspEquals(factory), isTrue);
    });

    test('strengthPreset distinguishes Gentle/Balanced/Strong from Custom cleanly', () {
      final balanced = SoundProfile.factoryProfiles.first;
      expect(balanced.strengthPreset, BalanceStrengthPreset.balanced);
      final tweaked = balanced.copyWith(maxBoostDb: 10.0);
      expect(tweaked.strengthPreset, BalanceStrengthPreset.custom);
      final strong = balanced.copyWith(
        balanceStrength: BalanceStrengthPreset.strong.defaultStrength,
        maxBoostDb: BalanceStrengthPreset.strong.defaultMaxBoostDb,
        maxCutDb: BalanceStrengthPreset.strong.defaultMaxCutDb,
      );
      expect(strong.strengthPreset, BalanceStrengthPreset.strong);
    });
  });
}
