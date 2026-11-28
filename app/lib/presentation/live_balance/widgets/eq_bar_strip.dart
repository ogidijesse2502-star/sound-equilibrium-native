import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../../../domain/models/sound_profile.dart';
import '../../theme/app_theme.dart';

/// Phase 3 visible 10-band EQ bar visualization & live custom slider bank.
/// Fixed center frequencies: 31, 62, 125, 250, 500, 1k, 2k, 4k, 8k, 16k Hz.
/// Strictly represents the EQ tone stage (distinct from Dynamic Balance Strength).
/// When [evaluatedCurveDb] is provided, renders the exact applied biquad transfer curve
/// evaluated by the native engine above the 10-band sliders.
class EqBarStrip extends StatelessWidget {
  const EqBarStrip({
    super.key,
    required this.bandGainsDb,
    required this.eqEnabled,
    required this.onBandChanged,
    this.onToggleEq,
    this.onResetFlat,
    this.evaluatedCurveDb,
    this.compact = false,
  });

  final List<double> bandGainsDb;
  final bool eqEnabled;
  final void Function(int bandIndex, double gainDb)? onBandChanged;
  final ValueChanged<bool>? onToggleEq;
  final VoidCallback? onResetFlat;
  final List<double>? evaluatedCurveDb;
  final bool compact;

  /// Log-spaced probe frequencies (20 Hz .. 20 kHz) used to query the native biquad EQ curve.
  static final List<double> curveProbeFreqsHz = List<double>.generate(64, (i) {
    final t = i / 63.0;
    return 20.0 * math.pow(1000.0, t).toDouble();
  });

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
              const Expanded(
                child: Text(
                  '10-Band Tone EQ (±12 dB) — Matches Applied Native Biquad Filter Bank',
                  style: TextStyle(fontSize: 13, fontWeight: FontWeight.w600, color: AppTheme.textPrimary),
                ),
              ),
              if (onResetFlat != null)
                TextButton.icon(
                  onPressed: eqEnabled ? onResetFlat : null,
                  icon: const Icon(Icons.horizontal_rule, size: 15),
                  label: const Text('Flat', style: TextStyle(fontSize: 12)),
                ),
              const SizedBox(width: 6),
              Text(
                eqEnabled ? 'EQ On' : 'EQ Off',
                style: TextStyle(
                  fontSize: 12,
                  color: eqEnabled ? AppTheme.accentTeal : AppTheme.textSecondary,
                ),
              ),
              if (onToggleEq != null) ...[
                const SizedBox(width: 4),
                Switch(
                  value: eqEnabled,
                  onChanged: onToggleEq,
                ),
              ],
            ],
          ),
          if (evaluatedCurveDb != null && evaluatedCurveDb!.length >= 2) ...[
            const SizedBox(height: 10),
            SizedBox(
              height: 64,
              width: double.infinity,
              child: CustomPaint(
                painter: _EqResponseCurvePainter(
                  curveDb: evaluatedCurveDb!,
                  enabled: eqEnabled,
                ),
              ),
            ),
          ],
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

class _EqResponseCurvePainter extends CustomPainter {
  const _EqResponseCurvePainter({
    required this.curveDb,
    required this.enabled,
  });

  final List<double> curveDb;
  final bool enabled;

  @override
  void paint(Canvas canvas, Size size) {
    if (size.width <= 0 || size.height <= 0 || curveDb.length < 2) return;

    final zeroY = size.height * 0.5;
    final gridPaint = Paint()
      ..color = AppTheme.borderSubtle
      ..strokeWidth = 1.0;
    canvas.drawLine(Offset(0, zeroY), Offset(size.width, zeroY), gridPaint);

    final path = Path();
    for (int i = 0; i < curveDb.length; i++) {
      final x = (i / (curveDb.length - 1)) * size.width;
      final db = enabled ? curveDb[i].clamp(-12.0, 12.0) : 0.0;
      final y = zeroY - (db / 12.0) * (size.height * 0.44);
      if (i == 0) {
        path.moveTo(x, y);
      } else {
        path.lineTo(x, y);
      }
    }

    final strokePaint = Paint()
      ..color = enabled ? AppTheme.accentTeal : AppTheme.textSecondary
      ..strokeWidth = 2.0
      ..style = PaintingStyle.stroke;
    canvas.drawPath(path, strokePaint);
  }

  @override
  bool shouldRepaint(covariant _EqResponseCurvePainter oldDelegate) {
    if (oldDelegate.enabled != enabled || oldDelegate.curveDb.length != curveDb.length) {
      return true;
    }
    for (int i = 0; i < curveDb.length; i++) {
      if ((oldDelegate.curveDb[i] - curveDb[i]).abs() > 0.01) return true;
    }
    return false;
  }
}
