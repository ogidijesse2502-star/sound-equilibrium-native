import 'package:flutter/material.dart';

import '../../../domain/models/sound_profile.dart';
import '../../theme/app_theme.dart';

/// Phase 3 visible 10-band EQ bar visualization & live custom slider bank.
/// Fixed center frequencies: 31, 62, 125, 250, 500, 1k, 2k, 4k, 8k, 16k Hz.
/// Strictly represents the EQ tone stage (distinct from Dynamic Balance Strength).
class EqBarStrip extends StatelessWidget {
  const EqBarStrip({
    super.key,
    required this.bandGainsDb,
    required this.eqEnabled,
    required this.onBandChanged,
    this.compact = false,
  });

  final List<double> bandGainsDb;
  final bool eqEnabled;
  final void Function(int bandIndex, double gainDb)? onBandChanged;
  final bool compact;

  @override
  Widget build(BuildContext context) {
    if (compact) {
      return SizedBox(
        height: 34,
        child: Row(
          crossAxisAlignment: CrossAxisAlignment.center,
          children: List.generate(SoundProfile.eqBandCount, (i) {
            final gain = i < bandGainsDb.length ? bandGainsDb[i].clamp(-12.0, 12.0) : 0.0;
            final frac = (gain + 12.0) / 24.0;
            return Expanded(
              child: Padding(
                padding: const EdgeInsets.symmetric(horizontal: 1.5),
                child: Align(
                  alignment: Alignment.bottomCenter,
                  child: Container(
                    height: 6 + (frac * 26),
                    decoration: BoxDecoration(
                      color: gain.abs() < 0.05
                          ? AppTheme.textSecondary.withValues(alpha: 0.5)
                          : (gain > 0 ? AppTheme.accentTeal : AppTheme.accentBlue),
                      borderRadius: BorderRadius.circular(2),
                    ),
                  ),
                ),
              ),
            );
          }),
        ),
      );
    }

    return Container(
      padding: const EdgeInsets.all(14),
      decoration: BoxDecoration(
        color: AppTheme.bgCanvas,
        borderRadius: BorderRadius.circular(10),
        border: Border.all(color: AppTheme.borderSubtle),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              const Text(
                '10-Band Tone EQ (±12 dB) — Matches Applied Native Biquad Filter Bank',
                style: TextStyle(fontSize: 13, fontWeight: FontWeight.w600, color: AppTheme.textPrimary),
              ),
              const Spacer(),
              Text(
                eqEnabled ? 'EQ Active' : 'EQ Disabled',
                style: TextStyle(
                  fontSize: 12,
                  color: eqEnabled ? AppTheme.accentTeal : AppTheme.textSecondary,
                ),
              ),
            ],
          ),
          const SizedBox(height: 12),
          SizedBox(
            height: 200,
            child: Row(
              children: List.generate(SoundProfile.eqBandCount, (i) {
                final gain = i < bandGainsDb.length ? bandGainsDb[i].clamp(-12.0, 12.0) : 0.0;
                return Expanded(
                  child: Column(
                    children: [
                      Text(
                        '${gain >= 0 ? '+' : ''}${gain.toStringAsFixed(1)}',
                        style: TextStyle(
                          fontSize: 11,
                          fontFamily: 'monospace',
                          color: eqEnabled ? AppTheme.textPrimary : AppTheme.textSecondary,
                        ),
                      ),
                      Expanded(
                        child: RotatedBox(
                          quarterTurns: 3,
                          child: Slider(
                            value: gain,
                            min: -12.0,
                            max: 12.0,
                            divisions: 48,
                            activeColor: gain >= 0 ? AppTheme.accentTeal : AppTheme.accentBlue,
                            onChanged: (eqEnabled && onBandChanged != null)
                                ? (v) => onBandChanged!(i, v)
                                : null,
                          ),
                        ),
                      ),
                      Text(
                        SoundProfile.eqBandLabels[i],
                        style: const TextStyle(fontSize: 11, color: AppTheme.textSecondary),
                      ),
                    ],
                  ),
                );
              }),
            ),
          ),
        ],
      ),
    );
  }
}
