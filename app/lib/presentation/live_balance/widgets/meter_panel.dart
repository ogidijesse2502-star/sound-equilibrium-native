import 'package:flutter/material.dart';

import '../../../domain/models/audio_device.dart';
import '../../../domain/models/live_engine_state.dart';
import '../../theme/app_theme.dart';

/// Phase 2 Real-time telemetry meter panel (driven by native 30 Hz NativeCallable.listener).
/// Uses explicit relative dBFS and dB gain-change units (never mislabeled as LUFS or SPL).
class MeterPanel extends StatelessWidget {
  const MeterPanel({
    super.key,
    required this.meters,
    this.streamHealth = const StreamHealthStats(),
    this.isSyntheticTestSignal = false,
  });

  final MeterSnapshot meters;
  final StreamHealthStats streamHealth;
  final bool isSyntheticTestSignal;

  @override
  Widget build(BuildContext context) {
    return Card(
      child: Padding(
        padding: const EdgeInsets.all(14),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Wrap(
              spacing: 8,
              runSpacing: 6,
              crossAxisAlignment: WrapCrossAlignment.center,
              children: [
                Text(
                  isSyntheticTestSignal
                      ? 'Synthetic Test-Signal Meters (NOT Live Device Audio — Relative dBFS)'
                      : 'Live Signal Meters & Dynamics Telemetry (Relative dBFS)',
                  style: const TextStyle(fontSize: 13, fontWeight: FontWeight.w600),
                ),
                if (isSyntheticTestSignal)
                  const _Badge(
                    label: 'SYNTHETIC TEST SIGNAL',
                    color: AppTheme.accentAmber,
                  ),
                _Badge(
                  label: meters.outputClipped ? 'OUTPUT CLIP' : 'CEILING SAFE',
                  color: meters.outputClipped ? AppTheme.accentRed : AppTheme.accentTeal,
                ),
                _Badge(
                  label: 'XRuns: ${meters.xrunCount}',
                  color: meters.xrunCount > 0 ? AppTheme.accentAmber : AppTheme.textSecondary,
                ),
                if (!isSyntheticTestSignal && streamHealth.state != NativeStreamState.idle) ...[
                  _Badge(
                    label: 'Stream: ${streamHealth.state.label}',
                    color: streamHealth.state == NativeStreamState.running
                        ? AppTheme.accentTeal
                        : AppTheme.accentAmber,
                  ),
                  _Badge(
                    label: 'Overruns: ${streamHealth.queueOverruns} (Drop: ${streamHealth.droppedCaptureFrames})',
                    color: streamHealth.queueOverruns > 0 ? AppTheme.accentRed : AppTheme.textSecondary,
                  ),
                  _Badge(
                    label: 'Underruns: ${streamHealth.queueUnderruns}',
                    color: streamHealth.queueUnderruns > 0 ? AppTheme.accentAmber : AppTheme.textSecondary,
                  ),
                  if (streamHealth.ringCapacityFrames > 0 && streamHealth.ringTargetFrames > 0)
                    _Badge(
                      label:
                          'Ring: ${streamHealth.ringFillFrames}/${streamHealth.ringCapacityFrames} '
                          '(Drift: ${streamHealth.driftAppliedPpm >= 0 ? '+' : ''}${streamHealth.driftAppliedPpm.toStringAsFixed(1)} ppm)',
                      color: AppTheme.accentBlue,
                    ),
                ],
                _Badge(
                  label: 'DSP: ${meters.callbackLastUs.toStringAsFixed(1)} µs',
                  color: AppTheme.accentBlue,
                ),
              ],
            ),
            if (!isSyntheticTestSignal && streamHealth.state != NativeStreamState.idle &&
                streamHealth.captureGetnextCalls > 0) ...[
              const SizedBox(height: 8),
              Text(
                'Capture diagnostics: ${streamHealth.capturePacketCount} packets / ${streamHealth.captureFrames} frames; '
                'silent ${streamHealth.captureSilentPackets}; null ${streamHealth.captureNullDataPackets}; '
                'non-zero samples ${streamHealth.captureNonzeroSamples}; peak '
                '${(streamHealth.capturePeakAbsMicrounits / 1000000.0).toStringAsFixed(4)}; '
                'format ${streamHealth.captureFormatChannels}ch ${streamHealth.captureFormatBits}-bit '
                '${streamHealth.captureSampleFormatLabel} '
                'align ${streamHealth.captureFormatBlockAlign}; HRESULTs '
                'mix 0x${streamHealth.captureGetmixformatHresult.toRadixString(16)}, '
                'next 0x${streamHealth.captureLastGetnextHresult.toRadixString(16)}, '
                'buffer 0x${streamHealth.captureLastGetbufferHresult.toRadixString(16)}, '
                'release 0x${streamHealth.captureLastReleasebufferHresult.toRadixString(16)}; '
                'DSP calls ${streamHealth.dspProcessBlockCalls}; in nz ${streamHealth.dspInputNonzeroSamples} '
                'peak ${(streamHealth.dspInputPeakAbsMicrounits / 1000000.0).toStringAsFixed(4)}; '
                'out nz ${streamHealth.dspOutputNonzeroSamples} '
                'peak ${(streamHealth.dspOutputPeakAbsMicrounits / 1000000.0).toStringAsFixed(4)}; '
                'native meter #${streamHealth.meterSequence} '
                'in ${streamHealth.meterInputPeakDbfs.toStringAsFixed(1)} dBFS '
                'out ${streamHealth.meterOutputPeakDbfs.toStringAsFixed(1)} dBFS',
                style: const TextStyle(fontSize: 10, color: AppTheme.textSecondary, fontFamily: 'monospace'),
              ),
            ],
            const SizedBox(height: 12),
            _MeterBar(
              label: 'Input Peak L/R',
              valueDbfs: meters.inputPeakDbfsL > meters.inputPeakDbfsR
                  ? meters.inputPeakDbfsL
                  : meters.inputPeakDbfsR,
              secondaryText: 'RMS ${meters.inputRmsDbfs.toStringAsFixed(1)} dBFS',
              color: meters.inputClipped ? AppTheme.accentRed : AppTheme.accentBlue,
            ),
            const SizedBox(height: 8),
            _MeterBar(
              label: 'Output Peak L/R',
              valueDbfs: meters.outputPeakDbfsL > meters.outputPeakDbfsR
                  ? meters.outputPeakDbfsL
                  : meters.outputPeakDbfsR,
              secondaryText: 'RMS ${meters.outputRmsDbfs.toStringAsFixed(1)} dBFS',
              color: meters.outputClipped ? AppTheme.accentRed : AppTheme.accentTeal,
            ),
            const SizedBox(height: 12),
            Wrap(
              spacing: 12,
              runSpacing: 8,
              children: [
                _StatTile(
                  label: 'Adaptive Leveler',
                  value: '${meters.levelerGainDb >= 0 ? '+' : ''}${meters.levelerGainDb.toStringAsFixed(2)} dB',
                  accent: meters.gateActive ? AppTheme.textSecondary : AppTheme.accentTeal,
                  subtitle: meters.gateActive ? 'Noise Gate Held' : 'Active Tracking',
                ),
                _StatTile(
                  label: 'Compressor GR',
                  value: '${meters.compressorGrDb.toStringAsFixed(2)} dB',
                  accent: AppTheme.accentBlue,
                  subtitle: 'Stereo-Linked',
                ),
                _StatTile(
                  label: 'Safety Limiter GR',
                  value: '${meters.limiterGrDb.toStringAsFixed(2)} dB',
                  accent: meters.limiterGrDb < -0.5 ? AppTheme.accentAmber : AppTheme.accentTeal,
                  subtitle: 'Post-Gain Stage',
                ),
                _StatTile(
                  label: 'A/B Match Gain',
                  value: '${meters.abMatchGainDb >= 0 ? '+' : ''}${meters.abMatchGainDb.toStringAsFixed(2)} dB',
                  accent: AppTheme.textPrimary,
                  subtitle: meters.abMode.label,
                ),
              ],
            ),
          ],
        ),
      ),
    );
  }
}

class _MeterBar extends StatelessWidget {
  const _MeterBar({
    required this.label,
    required this.valueDbfs,
    required this.secondaryText,
    required this.color,
  });

  final String label;
  final double valueDbfs;
  final String secondaryText;
  final Color color;

  @override
  Widget build(BuildContext context) {
    final norm = ((valueDbfs.clamp(-60.0, 0.0) + 60.0) / 60.0).clamp(0.0, 1.0);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Row(
          children: [
            Text(label, style: const TextStyle(fontSize: 12, color: AppTheme.textSecondary)),
            const Spacer(),
            Text(
              '${valueDbfs.toStringAsFixed(1)} dBFS  ($secondaryText)',
              style: const TextStyle(fontSize: 12, fontFamily: 'monospace'),
            ),
          ],
        ),
        const SizedBox(height: 4),
        ClipRRect(
          borderRadius: BorderRadius.circular(4),
          child: LinearProgressIndicator(
            value: norm,
            minHeight: 8,
            backgroundColor: AppTheme.bgCanvas,
            valueColor: AlwaysStoppedAnimation<Color>(color),
          ),
        ),
      ],
    );
  }
}

class _StatTile extends StatelessWidget {
  const _StatTile({
    required this.label,
    required this.value,
    required this.accent,
    required this.subtitle,
  });

  final String label;
  final String value;
  final Color accent;
  final String subtitle;

  @override
  Widget build(BuildContext context) {
    return Container(
      width: 168,
      padding: const EdgeInsets.all(10),
      decoration: BoxDecoration(
        color: AppTheme.bgCanvas,
        borderRadius: BorderRadius.circular(8),
        border: Border.all(color: AppTheme.borderSubtle),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(label, style: const TextStyle(fontSize: 11, color: AppTheme.textSecondary)),
          const SizedBox(height: 4),
          Text(
            value,
            style: TextStyle(fontSize: 16, fontWeight: FontWeight.w700, color: accent, fontFamily: 'monospace'),
          ),
          const SizedBox(height: 2),
          Text(subtitle, style: const TextStyle(fontSize: 10, color: AppTheme.textSecondary)),
        ],
      ),
    );
  }
}

class _Badge extends StatelessWidget {
  const _Badge({required this.label, required this.color});

  final String label;
  final Color color;

  @override
  Widget build(BuildContext context) {
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 3),
      decoration: BoxDecoration(
        color: color.withValues(alpha: 0.14),
        borderRadius: BorderRadius.circular(20),
        border: Border.all(color: color.withValues(alpha: 0.4)),
      ),
      child: Text(label, style: TextStyle(fontSize: 11, color: color, fontWeight: FontWeight.w600)),
    );
  }
}
