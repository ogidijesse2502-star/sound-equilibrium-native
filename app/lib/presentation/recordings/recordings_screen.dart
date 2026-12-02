import 'package:flutter/material.dart';
import 'package:path/path.dart' as p;

import '../../application/live_balance_controller.dart';
import '../../application/recording_controller.dart';
import '../../domain/models/live_engine_state.dart';
import '../../domain/models/recording_models.dart';
import '../../infrastructure/platform/desktop_shell.dart';
import '../theme/app_theme.dart';

/// Phase 4 Workspace: Local WAV PCM / Float32 Recording & Recording Library.
/// Writes lossless 16-bit PCM, 24-bit PCM, or 32-bit Float WAV files + .meta.json
/// sidecar locally via the native bounded SPSC queue + disk worker thread.
class RecordingsScreen extends StatelessWidget {
  const RecordingsScreen({
    super.key,
    required this.recordingController,
    required this.liveController,
  });

  final RecordingController recordingController;
  final LiveBalanceController liveController;

  String _formatDuration(double seconds) {
    final totalSec = seconds.isFinite && seconds >= 0 ? seconds.floor() : 0;
    final mins = (totalSec ~/ 60).toString().padLeft(2, '0');
    final secs = (totalSec % 60).toString().padLeft(2, '0');
    return '$mins:$secs';
  }

  Future<void> _startRecordingFlow(BuildContext context) async {
    recordingController.clearError();
    if (!liveController.isRunning) {
      await liveController.startLiveEngine();
      if (!liveController.isRunning) {
        if (context.mounted) {
          ScaffoldMessenger.of(context).showSnackBar(
            SnackBar(
              content: Text(
                liveController.statusMessage ??
                    'Start the audio engine with a valid device before recording.',
              ),
            ),
          );
        }
        return;
      }
    }

    final mode = liveController.routeMode;
    final srcName = switch (mode) {
      LiveRouteMode.testSignal => 'Built-in Synthetic Test Signal (NOT Live Device)',
      LiveRouteMode.loopbackCaptureOnly =>
        liveController.selectedOutput?.name ?? 'Selected Output (Loopback)',
      LiveRouteMode.micMonitor => liveController.selectedInput?.name ?? 'Selected Microphone',
      LiveRouteMode.windowsWholeComputerGated => 'Experimental (recording unavailable)',
    };
    final outName = mode == LiveRouteMode.loopbackCaptureOnly
        ? 'None (Loopback Capture / Record Only)'
        : (liveController.selectedOutput?.name ?? 'None');

    await recordingController.startRecording(
      routeMode: mode,
      sourceDeviceName: srcName,
      outputDeviceName: outName,
      activeProfile: liveController.workingProfile,
    );
  }

  Future<void> _showChangeFolderDialog(BuildContext context) async {
    final pathCtrl = TextEditingController(text: recordingController.destinationDir);
    final updated = await showDialog<String>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Change Saved Recordings Folder'),
        content: TextField(
          controller: pathCtrl,
          autofocus: true,
          decoration: const InputDecoration(
            labelText: 'Folder Path',
            hintText: r'C:\Users\YourName\SoundEquilibriumRecordings',
            border: OutlineInputBorder(),
          ),
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(ctx), child: const Text('Cancel')),
          FilledButton(
            onPressed: () => Navigator.pop(ctx, pathCtrl.text.trim()),
            child: const Text('Use Folder'),
          ),
        ],
      ),
    );
    if (updated != null && updated.isNotEmpty) {
      try {
        await recordingController.setDestinationDir(updated);
      } catch (e) {
        if (context.mounted) {
          ScaffoldMessenger.of(context).showSnackBar(
            SnackBar(content: Text('Could not open folder "$updated": $e')),
          );
        }
      }
    }
  }

  Future<void> _confirmDeleteRecording(BuildContext context, RecordingRecord rec) async {
    final confirmed = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Delete Recording?'),
        content: Text(
          'Permanently delete "${rec.baseFilename}" and its WAV/metadata files from:\n${rec.directoryPath}',
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(ctx, false), child: const Text('Cancel')),
          FilledButton(
            style: FilledButton.styleFrom(backgroundColor: AppTheme.accentRed),
            onPressed: () => Navigator.pop(ctx, true),
            child: const Text('Delete'),
          ),
        ],
      ),
    );
    if (confirmed == true) {
      await recordingController.deleteRecording(rec);
    }
  }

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
        final elapsedSeconds = meters.recFramesWritten / 48000.0;

        return ListView(
          padding: const EdgeInsets.all(20),
          children: [
            const Text(
              'Local WAV Recording & Library',
              style: TextStyle(fontSize: 22, fontWeight: FontWeight.w700),
            ),
            const SizedBox(height: 4),
            const Text(
              'Recordings stay 100% local. Supports Live Microphone / Line-In, Windows Output Loopback (capture & record only — zero live replay/echo), and Built-in Test Signal. Whole-computer virtual routing (Phase 5) requires explicit per-session consent; Windows default devices are never changed by the app.',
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

            // Active Recording Status Banner
            if (isRec)
              Container(
                margin: const EdgeInsets.only(bottom: 14),
                padding: const EdgeInsets.all(14),
                decoration: BoxDecoration(
                  color: (isPaused ? AppTheme.accentAmber : AppTheme.accentRed).withValues(alpha: 0.14),
                  borderRadius: BorderRadius.circular(10),
                  border: Border.all(
                    color: isPaused ? AppTheme.accentAmber : AppTheme.accentRed,
                    width: 1.5,
                  ),
                ),
                child: Wrap(
                  spacing: 16,
                  runSpacing: 8,
                  crossAxisAlignment: WrapCrossAlignment.center,
                  children: [
                    Row(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        Icon(
                          isPaused ? Icons.pause_circle_filled : Icons.fiber_manual_record,
                          color: isPaused ? AppTheme.accentAmber : AppTheme.accentRed,
                          size: 20,
                        ),
                        const SizedBox(width: 8),
                        Text(
                          isPaused ? 'RECORDING PAUSED' : 'RECORDING ACTIVE',
                          style: TextStyle(
                            fontWeight: FontWeight.w700,
                            color: isPaused ? AppTheme.accentAmber : AppTheme.accentRed,
                          ),
                        ),
                      ],
                    ),
                    Text(
                      'Elapsed: ${_formatDuration(elapsedSeconds)}',
                      style: const TextStyle(fontFamily: 'monospace', fontWeight: FontWeight.w700),
                    ),
                    Text(
                      'File: ${recordingController.activeBaseFilename ?? ''}',
                      style: const TextStyle(fontSize: 12, fontFamily: 'monospace'),
                    ),
                    Text(
                      'Frames: ${meters.recFramesWritten}  |  Dropped: ${meters.recDroppedFrames}  |  Overflows: ${meters.recQueueOverflows}',
                      style: TextStyle(
                        fontSize: 12,
                        fontFamily: 'monospace',
                        color: meters.recDroppedFrames > 0 ? AppTheme.accentRed : AppTheme.accentTeal,
                      ),
                    ),
                  ],
                ),
              ),

            Card(
              child: Padding(
                padding: const EdgeInsets.all(16),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    // Route & Engine Status
                    Wrap(
                      spacing: 10,
                      runSpacing: 8,
                      crossAxisAlignment: WrapCrossAlignment.center,
                      children: [
                        const Text(
                          'Recording Route:',
                          style: TextStyle(fontSize: 13, fontWeight: FontWeight.w600),
                        ),
                        ChoiceChip(
                          label: const Text('Mic / Line-In'),
                          selected: liveController.routeMode == LiveRouteMode.micMonitor,
                          onSelected: (!isRec && caps.liveMicBalancing.supported)
                              ? (_) => liveController.setRouteMode(LiveRouteMode.micMonitor)
                              : null,
                        ),
                        ChoiceChip(
                          label: const Text('Windows Output Loopback (Capture Only)'),
                          selected: liveController.routeMode == LiveRouteMode.loopbackCaptureOnly,
                          onSelected: (!isRec && caps.loopbackCaptureOnly.supported)
                              ? (_) => liveController.setRouteMode(LiveRouteMode.loopbackCaptureOnly)
                              : null,
                        ),
                        ChoiceChip(
                          label: const Text('Built-in Test Signal'),
                          selected: liveController.routeMode == LiveRouteMode.testSignal,
                          onSelected: (!isRec && caps.nativeTestSignalDsp.supported)
                              ? (_) => liveController.setRouteMode(LiveRouteMode.testSignal)
                              : null,
                        ),
                        Tooltip(
                          message: caps.wholeComputerLiveProcessing.reason,
                          child: const ChoiceChip(
                            label: Text('Whole-Computer Live (Phase 5 Disabled)'),
                            selected: false,
                            onSelected: null,
                          ),
                        ),
                      ],
                    ),
                    const SizedBox(height: 10),
                    Wrap(
                      spacing: 14,
                      runSpacing: 6,
                      crossAxisAlignment: WrapCrossAlignment.center,
                      children: [
                        Text(
                          'Engine: ${liveController.isRunning ? liveController.status.label : "Idle (will start automatically on Record)"}',
                          style: TextStyle(
                            fontSize: 12,
                            color: liveController.isRunning
                                ? AppTheme.accentTeal
                                : AppTheme.textSecondary,
                          ),
                        ),
                        Text(
                          'Active Profile: ${liveController.workingProfile.name}',
                          style: const TextStyle(fontSize: 12, color: AppTheme.textSecondary),
                        ),
                        if (liveController.routeMode == LiveRouteMode.micMonitor)
                          Text(
                            'Input: ${liveController.selectedInput?.name ?? "None selected"}',
                            style: const TextStyle(fontSize: 12, color: AppTheme.textSecondary),
                          ),
                        if (liveController.routeMode == LiveRouteMode.loopbackCaptureOnly)
                          Text(
                            'Loopback Source: ${liveController.selectedOutput?.name ?? "None selected"}',
                            style: const TextStyle(fontSize: 12, color: AppTheme.textSecondary),
                          ),
                      ],
                    ),
                    const Divider(height: 22),

                    // Saved-file location + Open / Change Folder
                    Row(
                      children: [
                        const Icon(Icons.folder_outlined, size: 18, color: AppTheme.accentBlue),
                        const SizedBox(width: 8),
                        Expanded(
                          child: SelectableText(
                            'Saved Location: ${recordingController.destinationDir}',
                            style: const TextStyle(
                              fontSize: 12,
                              color: AppTheme.textPrimary,
                              fontFamily: 'monospace',
                            ),
                          ),
                        ),
                        const SizedBox(width: 8),
                        if (recordingController.store.isPersistent) ...[
                          OutlinedButton.icon(
                            icon: const Icon(Icons.folder_open, size: 16),
                            label: const Text('Open Folder'),
                            onPressed: () async {
                              final ok = await openFolderInFileManager(
                                recordingController.destinationDir,
                              );
                              if (!ok && context.mounted) {
                                ScaffoldMessenger.of(context).showSnackBar(
                                  const SnackBar(
                                    content: Text('Could not open recordings folder in file manager.'),
                                  ),
                                );
                              }
                            },
                          ),
                          const SizedBox(width: 8),
                          OutlinedButton.icon(
                            icon: const Icon(Icons.drive_file_move_outline, size: 16),
                            label: const Text('Change'),
                            onPressed: isRec ? null : () => _showChangeFolderDialog(context),
                          ),
                        ],
                      ],
                    ),
                    const SizedBox(height: 14),

                    // Track & Format selectors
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
                              label: Text('16-bit PCM'),
                            ),
                            ButtonSegment(
                              value: RecordingSampleFormat.pcm24,
                              label: Text('24-bit PCM'),
                            ),
                            ButtonSegment(
                              value: RecordingSampleFormat.float32,
                              label: Text('32-bit Float'),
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

                    // Primary Record / Pause / Stop buttons
                    Row(
                      children: [
                        if (!isRec)
                          FilledButton.icon(
                            style: FilledButton.styleFrom(backgroundColor: AppTheme.accentRed),
                            icon: const Icon(Icons.fiber_manual_record),
                            label: const Text('Start Recording'),
                            onPressed: !canRecordCurrentRoute
                                ? null
                                : () => _startRecordingFlow(context),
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
                      ],
                    ),
                  ],
                ),
              ),
            ),
            const SizedBox(height: 18),

            // Recording Library Header
            Row(
              children: [
                Text(
                  'Recording Library (${recordingController.library.length})',
                  style: const TextStyle(fontSize: 16, fontWeight: FontWeight.w700),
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
                      'No local recordings found in this folder yet. Select a route and click Start Recording to save lossless WAV tracks.',
                      style: TextStyle(color: AppTheme.textSecondary),
                    ),
                  ),
                ),
              )
            else
              ...recordingController.library.map((rec) {
                final rawPath = rec.rawWavName != null && rec.rawWavName!.isNotEmpty
                    ? p.join(rec.directoryPath, rec.rawWavName!)
                    : null;
                final procPath = rec.processedWavName != null && rec.processedWavName!.isNotEmpty
                    ? p.join(rec.directoryPath, rec.processedWavName!)
                    : null;
                final primaryFilePath = procPath ?? rawPath;
                final fileSummary = [
                  if (rec.rawWavName != null && rec.rawWavName!.isNotEmpty) rec.rawWavName!,
                  if (rec.processedWavName != null && rec.processedWavName!.isNotEmpty)
                    rec.processedWavName!,
                ].join('  |  ');

                return Card(
                  margin: const EdgeInsets.only(bottom: 10),
                  child: Padding(
                    padding: const EdgeInsets.all(14),
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Row(
                          children: [
                            Icon(
                              rec.health.hasIssues
                                  ? Icons.warning_amber
                                  : Icons.audio_file_outlined,
                              color: rec.health.hasIssues
                                  ? AppTheme.accentAmber
                                  : AppTheme.accentTeal,
                            ),
                            const SizedBox(width: 10),
                            Expanded(
                              child: Text(
                                rec.baseFilename,
                                style: const TextStyle(
                                  fontFamily: 'monospace',
                                  fontSize: 13,
                                  fontWeight: FontWeight.w600,
                                ),
                              ),
                            ),
                            Chip(
                              label: Text(rec.trackSelection, style: const TextStyle(fontSize: 11)),
                              visualDensity: VisualDensity.compact,
                            ),
                          ],
                        ),
                        const SizedBox(height: 6),
                        Text(
                          'Route: ${rec.routeMode}  |  Profile: ${rec.profileName}  |  '
                          '${rec.sampleRateHz} Hz / ${rec.bitDepth}-bit  |  '
                          'Duration: ${_formatDuration(rec.durationSeconds)} (${rec.durationSeconds.toStringAsFixed(1)} s)  |  '
                          'Dropped: ${rec.health.droppedFrames}',
                          style: const TextStyle(fontSize: 12, color: AppTheme.textSecondary),
                        ),
                        if (fileSummary.isNotEmpty) ...[
                          const SizedBox(height: 4),
                          SelectableText(
                            'Files: $fileSummary',
                            style: const TextStyle(
                              fontSize: 11,
                              fontFamily: 'monospace',
                              color: AppTheme.textSecondary,
                            ),
                          ),
                        ],
                        if (rec.health.interruptedReason != null &&
                            rec.health.interruptedReason!.isNotEmpty) ...[
                          const SizedBox(height: 4),
                          Text(
                            'Notice: Recording finalized after "${rec.health.interruptedReason}"',
                            style: const TextStyle(fontSize: 11, color: AppTheme.accentAmber),
                          ),
                        ],
                        const SizedBox(height: 10),
                        Wrap(
                          spacing: 8,
                          runSpacing: 8,
                          children: [
                            if (procPath != null)
                              OutlinedButton.icon(
                                icon: const Icon(Icons.play_arrow, size: 16),
                                label: const Text('Play Processed'),
                                onPressed: () => openFileWithDefaultApp(procPath),
                              ),
                            if (rawPath != null)
                              OutlinedButton.icon(
                                icon: const Icon(Icons.play_arrow_outlined, size: 16),
                                label: const Text('Play Raw'),
                                onPressed: () => openFileWithDefaultApp(rawPath),
                              ),
                            if (primaryFilePath != null && recordingController.store.isPersistent)
                              OutlinedButton.icon(
                                icon: const Icon(Icons.folder_open, size: 16),
                                label: const Text('Show in Explorer'),
                                onPressed: () => revealFileInFileManager(primaryFilePath),
                              ),
                            if (recordingController.store.isPersistent)
                              TextButton.icon(
                                style: TextButton.styleFrom(foregroundColor: AppTheme.accentRed),
                                icon: const Icon(Icons.delete_outline, size: 16),
                                label: const Text('Delete'),
                                onPressed: () => _confirmDeleteRecording(context, rec),
                              ),
                          ],
                        ),
                      ],
                    ),
                  ),
                );
              }),
          ],
        );
      },
    );
  }
}
