import 'package:flutter_test/flutter_test.dart';
import 'package:sound_equilibrium/domain/models/audio_device.dart';
import 'package:sound_equilibrium/domain/models/platform_capabilities.dart';
import 'package:sound_equilibrium/domain/models/recording_models.dart';
import 'package:sound_equilibrium/domain/models/room_analyzer_models.dart';
import 'package:sound_equilibrium/domain/services/report_formatter.dart';

void main() {
  group('Phase 1 Room Analyzer report honesty', () {
    test('Markdown report explicitly disclaims uncalibrated relative dBFS (not SPL)', () {
      final sys = SystemProfile(
        id: 'room-1',
        name: 'Studio Desk',
        speakers: 'Nearfield Monitors',
        updatedAtUtc: DateTime.utc(2026, 11, 27),
      );
      final session = AnalyzerSession(
        id: 'sess-1',
        systemProfileId: 'room-1',
        inputDeviceName: 'USB Mic',
        createdAtUtc: DateTime.utc(2026, 11, 27),
        samples: [
          PositionSample(
            id: 'p1',
            positionLabel: 'Desk Center',
            capturedAtUtc: DateTime.utc(2026, 11, 27),
            lowBandRelDbfs: -24.5,
            midBandRelDbfs: -18.2,
            highBandRelDbfs: -26.0,
            overallRmsDbfs: -20.1,
            peakTonalFreqHz: 1000.0,
            peakTonalProminenceDb: 14.0,
          ),
        ],
      );

      final md = RoomAnalyzerReportFormatter.formatMarkdown(
        systemProfile: sys,
        session: session,
      );
      expect(md, contains('Uncalibrated Relative dBFS'));
      expect(md, contains('NOT calibrated SPL'));
      expect(md, contains('Desk Center'));
    });
  });

  group('Phase 4 Recording filename & sidecar metadata', () {
    test('buildSafeBaseFilename removes path separators and unsafe characters', () {
      final name = RecordingRecord.buildSafeBaseFilename(
        timestampUtc: DateTime.utc(2026, 11, 27, 14, 30, 5),
        routeTag: 'mic/../evil',
        profileName: 'Speech / Podcast!',
      );
      expect(name.contains('/'), isFalse);
      expect(name.contains('\\'), isFalse);
      expect(name.contains('..'), isFalse);
      expect(name, startsWith('se_20261127_143005_'));
    });

    test('parses native .meta.json sidecar cleanly', () {
      final rec = RecordingRecord.fromSidecarJson(
        directoryPath: '/tmp/rec',
        baseFilename: 'se_test',
        json: {
          'route_mode': 'mic_or_line_live_dsp',
          'track_selection': 'paired',
          'sample_rate_hz': 48000,
          'channels': 2,
          'bits_per_sample': 24,
          'source_device': 'USB Mic',
          'output_device': 'Headphones',
          'profile_id': 'factory-speech',
          'profile_name': 'Speech / Podcast',
          'frames_written': 48000,
          'duration_sec': 1.0,
          'dropped_frames': 0,
          'queue_overflows': 0,
          'interruption_reason': '',
          'started_at_utc': '2026-11-27T12:00:00Z',
          'raw_file': '/tmp/rec/se_test_raw.wav',
          'processed_file': '/tmp/rec/se_test_processed.wav',
        },
      );
      expect(rec.routeMode, LiveRouteMode.micOrLineLiveDsp);
      expect(rec.trackSelection, RecordingTrackSelection.paired);
      expect(rec.bitsPerSample, 24);
      expect(rec.hadDropouts, isFalse);
    });
  });

  group('Phase 5 Gating Invariant', () {
    test('whole-computer live processing remains strictly gated on Windows & non-Windows', () {
      final win = PlatformCapabilities.forPlatformName('Windows');
      final lin = PlatformCapabilities.forPlatformName('Linux');
      final and = PlatformCapabilities.forPlatformName('Android');
      expect(win.wholeComputerLiveProcessing.supported, isFalse);
      expect(lin.wholeComputerLiveProcessing.supported, isFalse);
      expect(and.wholeComputerLiveProcessing.supported, isFalse);
      expect(win.loopbackCaptureOnly.supported, isTrue);
      expect(and.loopbackCaptureOnly.supported, isFalse);
    });
  });
}
