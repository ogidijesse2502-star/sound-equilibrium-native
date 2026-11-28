#ifndef SOUND_EQUILIBRIUM_FFT_HPP
#define SOUND_EQUILIBRIUM_FFT_HPP

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "se_audio_engine.h"

namespace se {

/*
 * Phase 1 Room Analyzer FFT:
 * Radix-2 iterative Cooley-Tukey FFT with Hann windowing and coherent gain
 * compensation. Produces relative digital dBFS bins across 64 log-spaced display
 * frequencies (20 Hz - 20 kHz) and Low/Mid/High band averages.
 *
 * Explicitly relative dBFS — never labeled calibrated SPL or proof of feedback.
 */
class RoomAnalyzerFft {
 public:
  static constexpr uint32_t kFftSize = 4096u;
  static constexpr double kPi = 3.14159265358979323846;

  static int32_t compute(const float* mono_samples,
                         uint32_t sample_count,
                         uint32_t sample_rate_hz,
                         SeSpectrumSnapshot* out) {
    if (!mono_samples || !out || sample_count < 64u || sample_rate_hz < 8000u) {
      return SE_ERR_INVALID_ARG;
    }

    std::memset(out, 0, sizeof(SeSpectrumSnapshot));
    out->sample_rate_hz = sample_rate_hz;
    out->fft_size = kFftSize;
    out->bin_count = SE_SPECTRUM_DISPLAY_BINS;

    const uint32_t n = kFftSize;
    std::vector<double> re(n, 0.0);
    std::vector<double> im(n, 0.0);

    const uint32_t copy_n = std::min(sample_count, n);
    const uint32_t offset = sample_count - copy_n;

    double sq_sum = 0.0;
    double win_sum = 0.0;
    for (uint32_t i = 0; i < copy_n; ++i) {
      const double s = static_cast<double>(mono_samples[offset + i]);
      sq_sum += s * s;
      /* Hann window */
      const double w = 0.5 * (1.0 - std::cos((2.0 * kPi * static_cast<double>(i)) /
                                             static_cast<double>(copy_n - 1u)));
      re[i] = s * w;
      win_sum += w;
    }

    const double rms = std::sqrt(sq_sum / static_cast<double>(copy_n));
    out->overall_rms_dbfs = (rms > 1e-6) ? static_cast<float>(20.0 * std::log10(rms)) : -120.0f;

    /* In-place bit-reversal permutation */
    for (uint32_t i = 1u, j = 0u; i < n; ++i) {
      uint32_t bit = n >> 1u;
      for (; (j & bit) != 0u; bit >>= 1u) {
        j ^= bit;
      }
      j ^= bit;
      if (i < j) {
        std::swap(re[i], re[j]);
        std::swap(im[i], im[j]);
      }
    }

    /* Iterative radix-2 Cooley-Tukey butterflies */
    for (uint32_t len = 2u; len <= n; len <<= 1u) {
      const double ang = -2.0 * kPi / static_cast<double>(len);
      const double wlen_re = std::cos(ang);
      const double wlen_im = std::sin(ang);
      for (uint32_t i = 0u; i < n; i += len) {
        double w_re = 1.0;
        double w_im = 0.0;
        const uint32_t half = len >> 1u;
        for (uint32_t j = 0u; j < half; ++j) {
          const double u_re = re[i + j];
          const double u_im = im[i + j];
          const double v_re = re[i + j + half] * w_re - im[i + j + half] * w_im;
          const double v_im = re[i + j + half] * w_im + im[i + j + half] * w_re;
          re[i + j] = u_re + v_re;
          im[i + j] = u_im + v_im;
          re[i + j + half] = u_re - v_re;
          im[i + j + half] = u_im - v_im;
          const double next_w_re = w_re * wlen_re - w_im * wlen_im;
          const double next_w_im = w_re * wlen_im + w_im * wlen_re;
          w_re = next_w_re;
          w_im = next_w_im;
        }
      }
    }

    /* Single-sided magnitude spectrum normalized by Hann coherent gain (win_sum / 2). */
    const uint32_t half_n = n / 2u;
    const double scale = (win_sum > 1e-9) ? (2.0 / win_sum) : (2.0 / static_cast<double>(n));
    const double bin_hz = static_cast<double>(sample_rate_hz) / static_cast<double>(n);

    std::vector<double> mag_db(half_n + 1u, -120.0);
    std::vector<double> power(half_n + 1u, 0.0);
    for (uint32_t k = 1u; k <= half_n; ++k) {
      const double mag = std::sqrt(re[k] * re[k] + im[k] * im[k]) * scale;
      power[k] = mag * mag;
      mag_db[k] = (mag > 1e-6) ? (20.0 * std::log10(mag)) : -120.0;
    }

    /* Relative Low (20-250 Hz), Mid (250-2000 Hz), High (2000-16000 Hz) band power */
    auto band_db = [&](double f_lo, double f_hi) -> float {
      const uint32_t k_lo = std::max<uint32_t>(1u, static_cast<uint32_t>(std::floor(f_lo / bin_hz)));
      const uint32_t k_hi = std::min<uint32_t>(half_n, static_cast<uint32_t>(std::ceil(f_hi / bin_hz)));
      if (k_hi < k_lo) return -120.0f;
      double sum_p = 0.0;
      for (uint32_t k = k_lo; k <= k_hi; ++k) sum_p += power[k];
      const double avg_p = sum_p / static_cast<double>(k_hi - k_lo + 1u);
      return (avg_p > 1e-12) ? static_cast<float>(10.0 * std::log10(avg_p)) : -120.0f;
    };

    out->low_band_rel_dbfs = band_db(20.0, 250.0);
    out->mid_band_rel_dbfs = band_db(250.0, 2000.0);
    out->high_band_rel_dbfs = band_db(2000.0, std::min(16000.0, 0.45 * static_cast<double>(sample_rate_hz)));

    /* 64 log-spaced display bins from 20 Hz to min(20 kHz, Nyquist) */
    const double f_min = 20.0;
    const double f_max = std::min(20000.0, 0.48 * static_cast<double>(sample_rate_hz));
    const double log_min = std::log(f_min);
    const double log_max = std::log(f_max);

    for (uint32_t b = 0u; b < SE_SPECTRUM_DISPLAY_BINS; ++b) {
      const double t0 = static_cast<double>(b) / static_cast<double>(SE_SPECTRUM_DISPLAY_BINS);
      const double t1 = static_cast<double>(b + 1u) / static_cast<double>(SE_SPECTRUM_DISPLAY_BINS);
      const double fc = std::exp(log_min + 0.5 * (t0 + t1) * (log_max - log_min));
      const double f0 = std::exp(log_min + t0 * (log_max - log_min));
      const double f1 = std::exp(log_min + t1 * (log_max - log_min));
      out->bin_freqs_hz[b] = static_cast<float>(fc);

      const uint32_t k0 = std::max<uint32_t>(1u, static_cast<uint32_t>(std::floor(f0 / bin_hz)));
      const uint32_t k1 = std::min<uint32_t>(half_n, std::max(k0, static_cast<uint32_t>(std::ceil(f1 / bin_hz))));
      double max_db = -120.0;
      for (uint32_t k = k0; k <= k1; ++k) {
        if (mag_db[k] > max_db) max_db = mag_db[k];
      }
      out->bin_rel_dbfs[b] = static_cast<float>(max_db);
    }

    /* Relative tonal peak prominence (explicitly NOT a claim of acoustic feedback) */
    uint32_t peak_k = 1u;
    double peak_db = -120.0;
    const uint32_t k_search_lo = std::max<uint32_t>(2u, static_cast<uint32_t>(std::floor(60.0 / bin_hz)));
    const uint32_t k_search_hi = std::min<uint32_t>(half_n - 4u, static_cast<uint32_t>(std::ceil(16000.0 / bin_hz)));
    for (uint32_t k = k_search_lo; k <= k_search_hi; ++k) {
      if (mag_db[k] > peak_db) {
        peak_db = mag_db[k];
        peak_k = k;
      }
    }
    /* Local neighborhood median/mean around peak excluding +/-3 bins */
    double neigh_sum = 0.0;
    int neigh_cnt = 0;
    for (int d = -12; d <= 12; ++d) {
      if (std::abs(d) <= 3) continue;
      int idx = static_cast<int>(peak_k) + d;
      if (idx >= 1 && idx <= static_cast<int>(half_n)) {
        neigh_sum += mag_db[static_cast<uint32_t>(idx)];
        ++neigh_cnt;
      }
    }
    const double neigh_avg = (neigh_cnt > 0) ? (neigh_sum / static_cast<double>(neigh_cnt)) : -120.0;
    /* Parabolic interpolation on the log-magnitude of the peak bin and its two
     * neighbours. A Hann-windowed tone spreads over ~3 bins; without this the
     * reported frequency is quantized to sample_rate/fft_size (about 11.7 Hz at
     * 48 kHz / 4096) and 1 kHz would read as 996 Hz. Interpolation brings a
     * steady tone within a fraction of a Hz. Skipped when a neighbour sits at the
     * -120 dB floor (silence) or the parabola is not concave. */
    double peak_freq_hz = static_cast<double>(peak_k) * bin_hz;
    double peak_level_db = peak_db;
    if (peak_k >= 2u && peak_k + 1u <= half_n) {
      const double a = mag_db[peak_k - 1u];
      const double b = mag_db[peak_k];
      const double c = mag_db[peak_k + 1u];
      const double denom = a - 2.0 * b + c;
      if (a > -119.0 && c > -119.0 && denom < -1e-9) {
        const double delta = std::max(-0.5, std::min(0.5, 0.5 * (a - c) / denom));
        peak_freq_hz = (static_cast<double>(peak_k) + delta) * bin_hz;
        peak_level_db = b - 0.25 * (a - c) * delta;
      }
    }
    out->peak_tonal_freq_hz = static_cast<float>(peak_freq_hz);
    out->peak_tonal_prominence_db = static_cast<float>(std::max(0.0, peak_level_db - neigh_avg));
    out->valid = 1u;
    return SE_OK;
  }
};

}  // namespace se

#endif /* SOUND_EQUILIBRIUM_FFT_HPP */
