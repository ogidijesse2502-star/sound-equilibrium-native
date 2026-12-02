import 'package:flutter_test/flutter_test.dart';
import 'package:sound_equilibrium/domain/models/platform_capabilities.dart';
import 'package:sound_equilibrium/domain/models/recording_models.dart';
import 'package:sound_equilibrium/domain/models/room_analyzer_models.dart';
import 'package:sound_equilibrium/domain/services/report_formatter.dart';
import 'package:sound_equilibrium/infrastructure/audio/web_unavailable_audio_engine.dart';
import 'package:sound_equilibrium/infrastructure/storage/memory_web_store.dart';

void main() {
  group('Phase 1 Room Analyzer report honesty', () {
    test('Markdown report explicitly disclaims relative uncalibrated dBFS (not SPL)', () {
      final sys = SystemProfile(
        id: 'room-1',
        name: 'Studio Desk',
        speakers: 'Nearfield Monitors',
        microphone: 'USB Mic',
        roomNotes: 'Treated 3x4m room',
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
      expect(md, contains('relative digital dBFS'));
      expect(md, contains('not calibrated SPL'));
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
      expect(name, startsWith('2026-11-27_14-30-05_'));
    });

    test('parses native se_wav_recorder .meta.json sidecar cleanly', () {
      final rec = RecordingRecord.fromSidecarJson(
        directoryPath: '/tmp/rec',
        baseFilename: 'se_test',
        json: {
          'schemaVersion': 1,
          'routeMode': 'test_signal',
          'trackSelection': 'paired',
          'sourceDeviceName': 'Built-in Test Signal',
          'outputDeviceName': 'None',
          'durationSeconds': 1.0,
          'startedAtUtc': '2026-11-27T12:00:00Z',
          'endedAtUtc': '2026-11-27T12:00:01Z',
          'files': {
            'rawWav': 'se_test_raw.wav',
            'processedWav': 'se_test_processed.wav',
          },
          'format': {
            'sampleRateHz': 48000,
            'channels': 2,
            'bitDepth': 24,
          },
          'soundProfileSnapshot': {
            'id': 'factory-speech-podcast',
            'name': 'Speech / Podcast',
          },
          'health': {
            'droppedFrames': 0,
            'queueOverflows': 0,
            'inputClipped': false,
            'outputClipped': false,
          },
        },
      );
      expect(rec.routeMode, 'test_signal');
      expect(rec.trackSelection, 'paired');
      expect(rec.bitDepth, 24);
      expect(rec.health.hasIssues, isFalse);
    });
  });

  group('Honest Capability & Phase 5 Consent Invariants', () {
    test('Phase 5 virtual routing is Windows-only and requires the native WASAPI adapter', () {
      for (final name in ['Linux', 'Android', 'Web']) {
        final caps = PlatformCapabilities.forPlatformName(name);
        expect(caps.wholeComputerLiveProcessing.supported, isFalse);
      }
      expect(PlatformCapabilities.forPlatformName('Windows').wholeComputerLiveProcessing.supported, isFalse);
    });

    test('Windows virtual routing is exposed only with the native WASAPI adapter', () {
      final winNoDll = PlatformCapabilities.forPlatformName(
        'Windows',
        hasNativeWindowsWasapiStreams: false,
      );
      expect(winNoDll.roomAnalyzerMic.supported, isFalse);
      expect(winNoDll.liveMicBalancing.supported, isFalse);
      expect(winNoDll.liveOutputRendering.supported, isFalse);
      expect(winNoDll.loopbackCaptureOnly.supported, isFalse);
      expect(winNoDll.wholeComputerLiveProcessing.supported, isFalse);

      final winWithDll = PlatformCapabilities.forPlatformName(
        'Windows',
        hasNativeWindowsWasapiStreams: true,
      );
      expect(winWithDll.liveMicBalancing.supported, isTrue);
      expect(winWithDll.liveOutputRendering.supported, isTrue);
      expect(winWithDll.loopbackCaptureOnly.supported, isTrue);
      expect(winWithDll.wholeComputerLiveProcessing.supported, isTrue);
    });

    test('Flutter Web marks all audio features unavailable (dart:ffi unsupported on Web)', () {
      final web = PlatformCapabilities.forPlatformName('Web');
      expect(web.nativeTestSignalDsp.supported, isFalse);
      expect(web.roomAnalyzerMic.supported, isFalse);
      expect(web.liveMicBalancing.supported, isFalse);
      expect(web.liveOutputRendering.supported, isFalse);
      expect(web.wavRecordingTestSignal.supported, isFalse);
      expect(web.wavRecordingMic.supported, isFalse);
      expect(web.loopbackCaptureOnly.supported, isFalse);
      expect(web.wholeComputerLiveProcessing.supported, isFalse);

      final stub = WebUnavailableAudioEngine();
      expect(stub.isNativeLoaded, isFalse);
      expect(stub.loadError, contains('dart:ffi'));
      stub.dispose();

      final webStore = MemoryWebStore();
      expect(webStore.isPersistent, isFalse);
      expect(webStore.storageNotice, contains('lost on page reload'));
    });
  });
}
