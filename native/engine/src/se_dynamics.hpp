#ifndef SOUND_EQUILIBRIUM_DYNAMICS_HPP
#define SOUND_EQUILIBRIUM_DYNAMICS_HPP

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "se_audio_engine.h"

namespace se {

constexpr float kMinDb = -120.0f;
constexpr float kMinLinear = 1e-6f;

inline float clampf(float v, float lo, float hi) noexcept {
  return std::max(lo, std::min(hi, v));
}

inline float db_to_lin(float db) noexcept {
  return std::pow(10.0f, db / 20.0f);
}

inline float lin_to_db(float lin) noexcept {
  return (lin <= kMinLinear) ? kMinDb : (20.0f * std::log10(lin));
}

inline float one_pole_alpha(float time_ms, float sample_rate_hz) noexcept {
  const float sec = std::max(0.0005f, time_ms * 0.001f);
  return 1.0f - std::exp(-1.0f / (sec * sample_rate_hz));
}

/*
 * Phase 2 Stereo-Linked Dynamics Chain:
 *   1. Dual-Detector Adaptive Leveler (15 ms fast gate + 300 ms frozen-when-gated slow tracker,
 *      3 dB hysteresis, 250 ms freeze hold, 1500 ms smooth unity decay, -18 dBFS relative reference).
 *   2. Soft-Knee Stereo-Linked Compressor (short-term dynamic control).
 *   3. Final Safety Peak Limiter (instant peak catch, smooth release, strictly post-gain).
 *   4. Loudness-Matched Dry/Processed A/B tracker.
 */
class DynamicsChain {
 public:
  void reset() noexcept {
    fast_env_sq_ = 0.0f;
    slow_env_sq_ = 0.0f;
    leveler_gain_lin_ = 1.0f;
    gate_open_ = false;
    gate_hold_samples_ = 0u;
    comp_env_db_ = kMinDb;
    comp_gain_lin_ = 1.0f;
    limiter_gain_lin_ = 1.0f;
    dry_rms_sq_ = 0.0f;
    wet_rms_sq_ = 0.0f;
    ab_match_gain_lin_ = 1.0f;
  }

  /* Returns stereo-linked leveler scalar gain for current frame. */
  float step_leveler(float linked_sq,
                     const SeDspConfig& cfg,
                     float sr,
                     uint32_t& out_gate_active) noexcept {
    if (cfg.leveler_enabled == 0u || cfg.balance_strength <= 0.0f) {
      leveler_gain_lin_ += one_pole_alpha(20.0f, sr) * (1.0f - leveler_gain_lin_);
      out_gate_active = 0u;
      return leveler_gain_lin_;
    }

    const float fast_alpha = one_pole_alpha(15.0f, sr);
    const float slow_alpha = one_pole_alpha(300.0f, sr);
    const float atk_alpha = one_pole_alpha(cfg.leveler_attack_ms, sr);
    const float rel_alpha = one_pole_alpha(cfg.leveler_release_ms, sr);
    const float return_alpha = one_pole_alpha(1500.0f, sr);
    const uint32_t hold_limit = static_cast<uint32_t>(0.250f * sr);

    constexpr float kTargetRefDbfs = -18.0f; /* Relative digital RMS — NOT LUFS */
    constexpr float kHysteresisDb = 3.0f;
    const float open_db = cfg.noise_gate_floor_dbfs;
    const float close_db = cfg.noise_gate_floor_dbfs - kHysteresisDb;

    fast_env_sq_ += fast_alpha * (linked_sq - fast_env_sq_);
    const float fast_db = lin_to_db(std::sqrt(std::max(0.0f, fast_env_sq_)));

    if (gate_open_) {
      if (fast_db < close_db) {
        gate_open_ = false;
        gate_hold_samples_ = hold_limit;
      }
    } else {
      if (fast_db >= open_db) {
        gate_open_ = true;
        gate_hold_samples_ = 0u;
        if (slow_env_sq_ <= kMinLinear * kMinLinear) {
          slow_env_sq_ = fast_env_sq_;
        }
      }
    }

    if (gate_open_) {
      out_gate_active = 0u;
      slow_env_sq_ += slow_alpha * (linked_sq - slow_env_sq_);
      const float slow_db = lin_to_db(std::sqrt(std::max(0.0f, slow_env_sq_)));

      float desired_db = (kTargetRefDbfs - slow_db) * cfg.balance_strength;
      desired_db = clampf(desired_db, -cfg.max_cut_db, cfg.max_boost_db);
      const float desired_lin = db_to_lin(desired_db);
      const float alpha = (desired_lin < leveler_gain_lin_) ? atk_alpha : rel_alpha;
      leveler_gain_lin_ += alpha * (desired_lin - leveler_gain_lin_);
    } else {
      out_gate_active = 1u;
      if (gate_hold_samples_ > 0u) {
        gate_hold_samples_ -= 1u;
      } else {
        leveler_gain_lin_ += return_alpha * (1.0f - leveler_gain_lin_);
      }
    }
    return leveler_gain_lin_;
  }

  /* Soft-knee stereo-linked compressor; returns scalar gain <= 1.0. */
  float step_compressor(float linked_peak_lin, const SeDspConfig& cfg, float sr) noexcept {
    if (cfg.comp_enabled == 0u || cfg.comp_ratio <= 1.001f) {
      comp_gain_lin_ += one_pole_alpha(20.0f, sr) * (1.0f - comp_gain_lin_);
      return comp_gain_lin_;
    }

    const float in_db = lin_to_db(linked_peak_lin);
    const float atk_alpha = one_pole_alpha(cfg.comp_attack_ms, sr);
    const float rel_alpha = one_pole_alpha(cfg.comp_release_ms, sr);
    const float env_alpha = (in_db > comp_env_db_) ? atk_alpha : rel_alpha;
    comp_env_db_ += env_alpha * (in_db - comp_env_db_);

    const float T = cfg.comp_threshold_dbfs;
    const float R = cfg.comp_ratio;
    const float W = cfg.comp_knee_db;
    const float overshoot = comp_env_db_ - T;

    float gr_db = 0.0f;
    if (W > 0.01f && overshoot > -0.5f * W && overshoot < 0.5f * W) {
      const float x = overshoot + 0.5f * W;
      gr_db = ((1.0f / R) - 1.0f) * (x * x) / (2.0f * W);
    } else if (overshoot >= 0.5f * W) {
      gr_db = overshoot * ((1.0f / R) - 1.0f);
    }

    comp_gain_lin_ = db_to_lin(std::min(0.0f, gr_db));
    return comp_gain_lin_;
  }

  /* Instant-attack stereo-linked safety peak limiter; returns scalar gain <= 1.0. */
  float step_limiter(float max_channel_abs, const SeDspConfig& cfg, float sr) noexcept {
    if (cfg.limiter_enabled == 0u) {
      limiter_gain_lin_ += one_pole_alpha(20.0f, sr) * (1.0f - limiter_gain_lin_);
      return limiter_gain_lin_;
    }
    const float ceiling_lin = db_to_lin(cfg.limiter_ceiling_dbfs);
    const float rel_alpha = one_pole_alpha(cfg.limiter_release_ms, sr);

    float target = 1.0f;
    if (max_channel_abs > ceiling_lin) {
      target = ceiling_lin / max_channel_abs;
    }
    if (target < limiter_gain_lin_) {
      limiter_gain_lin_ = target;
    } else {
      limiter_gain_lin_ += rel_alpha * (target - limiter_gain_lin_);
    }
    return limiter_gain_lin_;
  }

  /*
   * Tracks smoothed dry vs wet RMS to compute a bounded loudness-match gain for
   * DRY_LOUDNESS_MATCHED A/B listening. Clamped to [-12, +12] dB and passed
   * through the safety ceiling when applied so A/B listening cannot clip.
   */
  float update_ab_match(float dry_sq, float wet_sq, float sr) noexcept {
    const float alpha = one_pole_alpha(300.0f, sr);
    dry_rms_sq_ += alpha * (dry_sq - dry_rms_sq_);
    wet_rms_sq_ += alpha * (wet_sq - wet_rms_sq_);

    const float dry_rms = std::sqrt(std::max(0.0f, dry_rms_sq_));
    const float wet_rms = std::sqrt(std::max(0.0f, wet_rms_sq_));
    if (dry_rms > 1e-4f && wet_rms > 1e-4f) {
      const float match_db = clampf(lin_to_db(wet_rms) - lin_to_db(dry_rms), -12.0f, 12.0f);
      const float target_lin = db_to_lin(match_db);
      ab_match_gain_lin_ += one_pole_alpha(80.0f, sr) * (target_lin - ab_match_gain_lin_);
    }
    return ab_match_gain_lin_;
  }

  float leveler_gain_db() const noexcept { return lin_to_db(leveler_gain_lin_); }
  float compressor_gr_db() const noexcept { return lin_to_db(comp_gain_lin_); }
  float limiter_gr_db() const noexcept { return lin_to_db(limiter_gain_lin_); }
  float ab_match_gain_db() const noexcept { return lin_to_db(ab_match_gain_lin_); }

 private:
  float fast_env_sq_ = 0.0f;
  float slow_env_sq_ = 0.0f;
  float leveler_gain_lin_ = 1.0f;
  bool gate_open_ = false;
  uint32_t gate_hold_samples_ = 0u;

  float comp_env_db_ = kMinDb;
  float comp_gain_lin_ = 1.0f;
  float limiter_gain_lin_ = 1.0f;

  float dry_rms_sq_ = 0.0f;
  float wet_rms_sq_ = 0.0f;
  float ab_match_gain_lin_ = 1.0f;
};

}  // namespace se

#endif /* SOUND_EQUILIBRIUM_DYNAMICS_HPP */
