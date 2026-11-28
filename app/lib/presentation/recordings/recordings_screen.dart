import 'package:flutter/material.dart';

import '../../application/live_balance_controller.dart';
import '../../application/recording_controller.dart';
import '../../domain/models/live_engine_state.dart';
import '../../domain/models/recording_models.dart';
import '../theme/app_theme.dart';

/// Phase 4 Workspace: Local WAV PCM Recording & Recording Library.
/// Writes lossless 16-bit or 24-bit WAV files + .meta.json sidecar locally
/// via the native bounded SPSC queue + disk worker thread.
class RecordingsScreen extends StatelessWidget {
  const RecordingsScreen({
    super.key,
    required this.recordingController,
    required this.liveController,
  });

  final RecordingController recordingController;
  final LiveBalanceController liveController;

  @override
  Widget build(BuildContext context) {
    return AnimatedBuilder(
      animation: Listenable.merge([recordingController, liveController]),
      builder: (context, _) {
        final meters = liveController.meters;
        final caps = liveController.capabilities;
        final isRec = recordingController.isRecording;
        final isPaused = recordingController.isPaused;
        final routeCap = switch (liveController.routeMode) {
          LiveRouteMode.testSignal => caps.wavRecordingTestSignal,
          LiveRouteMode.micMonitor => caps.wavRecordingMic,
          LiveRouteMode.loopbackCaptureOnly => caps.loopbackCaptureOnly,
          LiveRouteMode.windowsWholeComputerGated => caps.wholeComputerLiveProcessing,
        };
        final canRecordCurrentRoute = routeCap.supported;

        return ListView(
          padding: const EdgeInsets.all(20),
          children: [
            const Text(
              'Local WAV Recording & Library (Phase 4)',
              style: TextStyle(fontSize: 22, fontWeight: FontWeight.w700),
            ),
            const SizedBox(height: 4),
            const Text(
              'All recordings stay 100% local. Live mic and Windows selected-output loopback stream wiring are pending real-device integration; Windows loopback is capture/record-only (not system-wide live processing).',
              style: TextStyle(fontSize: 13, color: AppTheme.textSecondary),
            ),
            const SizedBox(height: 14),

            if (!canRecordCurrentRoute)
              Container(
                margin: const EdgeInsets.only(bottom: 12),
                padding: const EdgeInsets.all(12),
                decoration: BoxDecoration(
                  color: AppTheme.accentAmber.withValues(alpha: 0.14),
                  borderRadius: BorderRadius.circular(8),
                  border: Border.all(color: AppTheme.accentAmber),
                ),
                child: Text(routeCap.reason),
              ),

            if (recordingController.errorMessage != null)
              Container(
                margin: const EdgeInsets.only(bottom: 12),
                padding: const EdgeInsets.all(12),
                decoration: BoxDecoration(
                  color: AppTheme.accentRed.withValues(alpha: 0.14),
                  borderRadius: BorderRadius.circular(8),
                  border: Border.all(color: AppTheme.accentRed),
                ),
                child: Text(recordingController.errorMessage!),
              ),

            Card(
              child: Padding(
                padding: const EdgeInsets.all(16),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      'Destination Folder: ${recordingController.destinationDir}',
                      style: const TextStyle(fontSize: 12, color: AppTheme.textSecondary, fontFamily: 'monospace'),
                    ),
                    const SizedBox(height: 12),
                    Wrap(
                      spacing: 12,
                      runSpacing: 10,
                      crossAxisAlignment: WrapCrossAlignment.center,
                      children: [
                        SegmentedButton<RecordingTrackSelection>(
                          segments: const [
                            ButtonSegment(
                              value: RecordingTrackSelection.raw,
                              label: Text('Raw Only'),
                            ),
                            ButtonSegment(
                              value: RecordingTrackSelection.processed,
                              label: Text('Processed Only'),
                            ),
                            ButtonSegment(
                              value: RecordingTrackSelection.paired,
                              label: Text('Paired Raw + Processed'),
                            ),
                          ],
                          selected: {recordingController.trackSelection},
                          onSelectionChanged: (isRec || !canRecordCurrentRoute)
                              ? null
                              : (s) => recordingController.setTrackSelection(s.first),
                        ),
                        SegmentedButton<RecordingSampleFormat>(
                          segments: const [
                            ButtonSegment(
                              value: RecordingSampleFormat.pcm16,
                              label: Text('16-bit PCM WAV'),
                            ),
                            ButtonSegment(
                              value: RecordingSampleFormat.pcm24,
                              label: Text('24-bit PCM WAV'),
                            ),
                          ],
                          selected: {recordingController.sampleFormat},
                          onSelectionChanged: (isRec || !canRecordCurrentRoute)
                              ? null
                              : (s) => recordingController.setSampleFormat(s.first),
                        ),
                      ],
                    ),
                    const SizedBox(height: 16),
                    Row(
                      children: [
                        if (!isRec)
                          FilledButton.icon(
                            style: FilledButton.styleFrom(backgroundColor: AppTheme.accentRed),
                            icon: const Icon(Icons.fiber_manual_record),
                            label: const Text('Start Recording'),
                            onPressed: !canRecordCurrentRoute
                                ? null
                                : () {
                                    final mode = liveController.routeMode;
                                    final srcName = switch (mode) {
                                      LiveRouteMode.testSignal =>
                                          'Built-in Synthetic Test Signal (NOT Live Device)',
                                      LiveRouteMode.loopbackCaptureOnly =>
                                          liveController.selectedOutput?.name ?? 'Selected Output (Loopback)',
                                      LiveRouteMode.micMonitor =>
                                          liveController.selectedInput?.name ?? 'Selected Microphone',
                                      LiveRouteMode.windowsWholeComputerGated => 'Gated',
                                    };
                                    final outName = mode == LiveRouteMode.loopbackCaptureOnly
                                        ? 'None (Loopback Capture / Record Only)'
                                        : (liveController.selectedOutput?.name ?? 'None');
                                    recordingController.startRecording(
                                      routeMode: mode,
                                      sourceDeviceName: srcName,
                                      outputDeviceName: outName,
                                      activeProfile: liveController.workingProfile,
                                    );
                                  },
                          )
                        else ...[
                          OutlinedButton.icon(
                            icon: Icon(isPaused ? Icons.play_arrow : Icons.pause),
                            label: Text(isPaused ? 'Resume' : 'Pause'),
                            onPressed: isPaused
                                ? recordingController.resumeRecording
                                : recordingController.pauseRecording,
                          ),
                          const SizedBox(width: 10),
                          FilledButton.icon(
                            icon: const Icon(Icons.stop),
                            label: const Text('Stop & Finalize WAV'),
                            onPressed: () => recordingController.stopRecording(),
                          ),
                        ],
                        const SizedBox(width: 16),
                        if (isRec)
                          Text(
                            'Frames written: ${meters.recFramesWritten}  |  Dropped: ${meters.recDroppedFrames}  |  Overflows: ${meters.recQueueOverflows}',
                            style: TextStyle(
                              fontSize: 12,
                              fontFamily: 'monospace',
                              color: meters.recDroppedFrames > 0
                                  ? AppTheme.accentRed
                                  : AppTheme.accentTeal,
                            ),
                          ),
                      ],
                    ),
                  ],
                ),
              ),
            ),
            const SizedBox(height: 16),

            Row(
              children: [
                const Text(
                  'Recording Library (.wav + .meta.json)',
                  style: TextStyle(fontSize: 16, fontWeight: FontWeight.w700),
                ),
                const Spacer(),
                OutlinedButton.icon(
                  icon: const Icon(Icons.refresh, size: 16),
                  label: const Text('Rescan Folder'),
                  onPressed: recordingController.refreshLibrary,
                ),
              ],
            ),
            const SizedBox(height: 10),

            if (recordingController.library.isEmpty)
              const Card(
                child: Padding(
                  padding: EdgeInsets.all(24),
                  child: Center(
                    child: Text(
                      'No local recordings found yet. Start Live Engine and click Start Recording to capture lossless WAV tracks.',
                      style: TextStyle(color: AppTheme.textSecondary),
                    ),
                  ),
                ),
              )
            else
              ...recordingController.library.map(
                (rec) => Card(
                  margin: const EdgeInsets.only(bottom: 10),
                  child: ListTile(
                    leading: Icon(
                      rec.health.hasIssues ? Icons.warning_amber : Icons.audio_file_outlined,
                      color: rec.health.hasIssues ? AppTheme.accentAmber : AppTheme.accentTeal,
                    ),
                    title: Text(rec.baseFilename, style: const TextStyle(fontFamily: 'monospace', fontSize: 13)),
                    subtitle: Text(
                      'Route: ${rec.routeMode}  |  Profile: ${rec.profileName}  |  '
                      '${rec.sampleRateHz} Hz / ${rec.bitDepth}-bit  |  '
                      '${rec.durationSeconds.toStringAsFixed(2)} s  |  Dropped: ${rec.health.droppedFrames}',
                      style: const TextStyle(fontSize: 12, color: AppTheme.textSecondary),
                    ),
                    trailing: Chip(
                      label: Text(rec.trackSelection, style: const TextStyle(fontSize: 11)),
                      visualDensity: VisualDensity.compact,
                    ),
                  ),
                ),
              ),
          ],
        );
      },
    );
  }
}
