#ifndef SOUND_EQUILIBRIUM_BIQUAD_EQ_HPP
#define SOUND_EQUILIBRIUM_BIQUAD_EQ_HPP

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "se_audio_engine.h"

namespace se {

/*
 * 10-band Audio EQ Cookbook (Robert Bristow-Johnson) biquad equalizer:
 * Bands: 31, 62, 125, 250, 500, 1k, 2k, 4k, 8k, 16k Hz.
 * - Band 0 (31 Hz): Low-shelf (S = 1.0)
 * - Bands 1..8 (62..8000 Hz): Peaking EQ (Q = 1.4142, ~1 octave bandwidth)
 * - Band 9 (16000 Hz): High-shelf (S = 1.0)
 *
 * Transposed Direct Form II per channel for numerical stability in float32.
 * evaluate_curve_db() evaluates the exact transfer function |H(e^jw)| of the
 * active coefficients so UI curve preview matches applied audio DSP.
 */
class TenBandBiquadEq {
 public:
  static constexpr double kPi = 3.14159265358979323846;
  static constexpr uint32_t kMaxChannels = 8u;

  static constexpr std::array<float, SE_EQ_BAND_COUNT> kCenterFreqsHz = {
      31.0f, 62.0f, 125.0f, 250.0f, 500.0f,
      1000.0f, 2000.0f, 4000.0f, 8000.0f, 16000.0f};

  struct Coeffs {
    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a1 = 0.0;
    double a2 = 0.0;
  };

  TenBandBiquadEq() { reset_state(); }

  void configure(uint32_t sample_rate_hz, const float gains_db[SE_EQ_BAND_COUNT]) noexcept {
    const double sr = static_cast<double>(std::max<uint32_t>(8000u, sample_rate_hz));
    bool changed = (sr != sample_rate_);
    for (uint32_t b = 0; b < SE_EQ_BAND_COUNT; ++b) {
      if (std::fabs(gains_db[b] - last_gains_db_[b]) > 1e-4f) {
        changed = true;
      }
    }
    if (!changed) return;

    sample_rate_ = sr;
    for (uint32_t b = 0; b < SE_EQ_BAND_COUNT; ++b) {
      last_gains_db_[b] = gains_db[b];
      coeffs_[b] = compute_band_coeffs(b, sr, static_cast<double>(gains_db[b]));
    }
  }

  void reset_state() noexcept {
    for (uint32_t b = 0; b < SE_EQ_BAND_COUNT; ++b) {
      for (uint32_t c = 0; c < kMaxChannels; ++c) {
        z1_[b][c] = 0.0;
        z2_[b][c] = 0.0;
      }
    }
  }

  inline float process_sample(uint32_t channel, float x) noexcept {
    if (channel >= kMaxChannels) return x;
    double y = static_cast<double>(x);
    for (uint32_t b = 0; b < SE_EQ_BAND_COUNT; ++b) {
      const Coeffs& c = coeffs_[b];
      const double out = c.b0 * y + z1_[b][channel];
      z1_[b][channel] = c.b1 * y - c.a1 * out + z2_[b][channel];
      z2_[b][channel] = c.b2 * y - c.a2 * out;
      y = out;
    }
    return static_cast<float>(y);
  }

  static Coeffs compute_band_coeffs(uint32_t band_idx,
                                    double sample_rate_hz,
                                    double gain_db) noexcept {
    Coeffs out{};
    if (std::fabs(gain_db) < 1e-4) {
      return out; /* Exact unity bypass coefficients */
    }

    const double nyquist = 0.49 * sample_rate_hz;
    const double f0 = std::min(static_cast<double>(kCenterFreqsHz[band_idx]), nyquist);
    const double w0 = 2.0 * kPi * f0 / sample_rate_hz;
    const double cos_w0 = std::cos(w0);
    const double sin_w0 = std::sin(w0);
    const double A = std::pow(10.0, gain_db / 40.0);

    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a0 = 1.0, a1 = 0.0, a2 = 0.0;

    if (band_idx == 0u) {
      /* Low-shelf, S = 1.0 */
      const double alpha = (sin_w0 / 2.0) * std::sqrt(2.0);
      const double two_sqrt_a_alpha = 2.0 * std::sqrt(A) * alpha;
      b0 = A * ((A + 1.0) - (A - 1.0) * cos_w0 + two_sqrt_a_alpha);
      b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cos_w0);
      b2 = A * ((A + 1.0) - (A - 1.0) * cos_w0 - two_sqrt_a_alpha);
      a0 = (A + 1.0) + (A - 1.0) * cos_w0 + two_sqrt_a_alpha;
      a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cos_w0);
      a2 = (A + 1.0) + (A - 1.0) * cos_w0 - two_sqrt_a_alpha;
    } else if (band_idx == SE_EQ_BAND_COUNT - 1u) {
      /* High-shelf, S = 1.0 */
      const double alpha = (sin_w0 / 2.0) * std::sqrt(2.0);
      const double two_sqrt_a_alpha = 2.0 * std::sqrt(A) * alpha;
      b0 = A * ((A + 1.0) + (A - 1.0) * cos_w0 + two_sqrt_a_alpha);
      b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cos_w0);
      b2 = A * ((A + 1.0) + (A - 1.0) * cos_w0 - two_sqrt_a_alpha);
      a0 = (A + 1.0) - (A - 1.0) * cos_w0 + two_sqrt_a_alpha;
      a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cos_w0);
      a2 = (A + 1.0) - (A - 1.0) * cos_w0 - two_sqrt_a_alpha;
    } else {
      /* Peaking EQ, Q = sqrt(2) (~1-octave) */
      constexpr double kQ = 1.4142135623730951;
      const double alpha = sin_w0 / (2.0 * kQ);
      b0 = 1.0 + alpha * A;
      b1 = -2.0 * cos_w0;
      b2 = 1.0 - alpha * A;
      a0 = 1.0 + alpha / A;
      a1 = -2.0 * cos_w0;
      a2 = 1.0 - alpha / A;
    }

    out.b0 = b0 / a0;
    out.b1 = b1 / a0;
    out.b2 = b2 / a0;
    out.a1 = a1 / a0;
    out.a2 = a2 / a0;
    return out;
  }

  static float evaluate_curve_db(const float gains_db[SE_EQ_BAND_COUNT],
                                 uint32_t sample_rate_hz,
                                 float freq_hz) noexcept {
    const double sr = static_cast<double>(std::max<uint32_t>(8000u, sample_rate_hz));
    const double w = 2.0 * kPi * std::min(static_cast<double>(freq_hz), 0.49 * sr) / sr;
    const double cos_w = std::cos(w);
    const double cos_2w = std::cos(2.0 * w);
    const double sin_w = std::sin(w);
    const double sin_2w = std::sin(2.0 * w);

    double total_db = 0.0;
    for (uint32_t b = 0; b < SE_EQ_BAND_COUNT; ++b) {
      const Coeffs c = compute_band_coeffs(b, sr, static_cast<double>(gains_db[b]));
      const double num_re = c.b0 + c.b1 * cos_w + c.b2 * cos_2w;
      const double num_im = -(c.b1 * sin_w + c.b2 * sin_2w);
      const double den_re = 1.0 + c.a1 * cos_w + c.a2 * cos_2w;
      const double den_im = -(c.a1 * sin_w + c.a2 * sin_2w);
      const double num_mag2 = num_re * num_re + num_im * num_im;
      const double den_mag2 = std::max(1e-18, den_re * den_re + den_im * den_im);
      total_db += 10.0 * std::log10(std::max(1e-18, num_mag2 / den_mag2));
    }
    return static_cast<float>(total_db);
  }

 private:
  double sample_rate_ = 0.0;
  float last_gains_db_[SE_EQ_BAND_COUNT] = {999.0f};
  Coeffs coeffs_[SE_EQ_BAND_COUNT]{};
  double z1_[SE_EQ_BAND_COUNT][kMaxChannels]{};
  double z2_[SE_EQ_BAND_COUNT][kMaxChannels]{};
};

}  // namespace se

#endif /* SOUND_EQUILIBRIUM_BIQUAD_EQ_HPP */
