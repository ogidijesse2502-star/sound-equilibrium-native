import '../models/room_analyzer_models.dart';

/// Generates copyable / exportable Room Analyzer session reports (Phase 1).
/// Always labels readings as relative uncalibrated dBFS and explicitly notes
/// that a tonal peak does not confirm acoustic feedback.
class RoomAnalyzerReportFormatter {
  static String formatMarkdown({
    required SystemProfile systemProfile,
    required AnalyzerSession session,
  }) {
    final buf = StringBuffer()
      ..writeln('# Sound Equilibrium — Room Analyzer Report')
      ..writeln()
      ..writeln('> **Measurement Notice:** All readings are **relative digital dBFS** '
          'from an uncalibrated microphone input (`${session.calibrationStatus}`). '
          'They are not calibrated SPL measurements, and a tonal peak alone does not '
          'confirm acoustic feedback.')
      ..writeln()
      ..writeln('## Equipment & Room Profile')
      ..writeln('- **Setup Name:** ${systemProfile.name}')
      ..writeln('- **Speakers:** ${systemProfile.speakers.isEmpty ? "(not specified)" : systemProfile.speakers}')
      ..writeln('- **Microphone:** ${systemProfile.microphone.isEmpty ? "(not specified)" : systemProfile.microphone}')
      ..writeln('- **Selected Input Device:** ${session.inputDeviceName}')
      ..writeln('- **Room / Venue Notes:** ${systemProfile.roomNotes.isEmpty ? "(none)" : systemProfile.roomNotes}')
      ..writeln('- **Session Timestamp (UTC):** ${session.createdAtUtc.toIso8601String()}')
      ..writeln()
      ..writeln('## Position Samples (Relative dBFS)')
      ..writeln();

    if (session.samples.isEmpty) {
      buf.writeln('_No position samples captured in this session._');
    } else {
      buf.writeln('| Position | Low (20–250 Hz) | Mid (250–2k Hz) | High (2k–16k Hz) | Overall RMS | Peak Tonal Bin | Notes |');
      buf.writeln('|---|---:|---:|---:|---:|---:|---|');
      for (final s in session.samples) {
        final tonal = s.peakTonalProminenceDb >= 10.0
            ? '${s.peakTonalFreqHz.toStringAsFixed(0)} Hz (+${s.peakTonalProminenceDb.toStringAsFixed(1)} dB rel)'
            : 'None prominent';
        buf.writeln(
          '| ${s.positionLabel} '
          '| ${s.lowBandRelDbfs.toStringAsFixed(1)} dBFS '
          '| ${s.midBandRelDbfs.toStringAsFixed(1)} dBFS '
          '| ${s.highBandRelDbfs.toStringAsFixed(1)} dBFS '
          '| ${s.overallRmsDbfs.toStringAsFixed(1)} dBFS '
          '| $tonal '
          '| ${s.notes} |',
        );
      }
    }
    return buf.toString();
  }
}
