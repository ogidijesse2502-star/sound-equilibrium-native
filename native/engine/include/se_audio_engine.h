#ifndef SOUND_EQUILIBRIUM_AUDIO_ENGINE_H
#define SOUND_EQUILIBRIUM_AUDIO_ENGINE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
  #if defined(SE_AUDIO_ENGINE_BUILD_DLL)
    #define SE_API __declspec(dllexport)
  #elif defined(SE_AUDIO_ENGINE_USE_DLL)
    #define SE_API __declspec(dllimport)
  #else
    #define SE_API
  #endif
#else
  #define SE_API __attribute__((visibility("default")))
#endif

#define SE_AUDIO_ENGINE_ABI_VERSION 2u
#define SE_EQ_BAND_COUNT 10u
#define SE_SPECTRUM_DISPLAY_BINS 64u

typedef struct SeAudioEngine SeAudioEngine;

typedef enum SeStatus {
  SE_OK = 0,
  SE_ERR_INVALID_ARG = -1,
  SE_ERR_INVALID_STATE = -2,
  SE_ERR_IO = -3,
  SE_ERR_INTERNAL = -4
} SeStatus;

typedef enum SeRouteMode {
  SE_ROUTE_TEST_SIGNAL = 0,
  SE_ROUTE_MIC_MONITOR = 1,
  SE_ROUTE_LOOPBACK_CAPTURE_ONLY = 2,
  /* Phase 5 whole-computer virtual endpoint bridge remains GATED until Windows verification */
  SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED = 3
} SeRouteMode;

typedef enum SeAbMode {
  SE_AB_PROCESSED = 0,
  SE_AB_DRY_LOUDNESS_MATCHED = 1,
  SE_AB_DRY_RAW = 2
} SeAbMode;

typedef enum SeFactoryProfileId {
  SE_PROFILE_BALANCED = 0,
  SE_PROFILE_SPEECH_PODCAST = 1,
  SE_PROFILE_MUSIC_NATURAL = 2,
  SE_PROFILE_MOVIE_DIALOGUE = 3,
  SE_PROFILE_GAMING_CLARITY = 4,
  SE_PROFILE_NIGHT_LOW_VOLUME = 5
} SeFactoryProfileId;

typedef enum SeRecTrackSelection {
  SE_REC_TRACK_RAW = 0,
  SE_REC_TRACK_PROCESSED = 1,
  SE_REC_TRACK_PAIRED = 2
} SeRecTrackSelection;

typedef enum SeRecSampleFormat {
  SE_REC_FORMAT_PCM16 = 0,
  SE_REC_FORMAT_PCM24 = 1,
  SE_REC_FORMAT_FLOAT32 = 2
} SeRecSampleFormat;

/*
 * Atomic DSP configuration applied in one TripleBuffer swap so EQ and dynamics
 * always update together cleanly across block boundaries.
 *
 * Enforced sign & safety conventions:
 * - max_boost_db >= 0.0 (upward gain magnitude cap)
 * - max_cut_db   >= 0.0 (downward cut magnitude cap, applied as -max_cut_db)
 * - output_trim_db <= 0.0 (pre-limiter attenuation only; limiter runs strictly last)
 */
typedef struct SeDspConfig {
  uint32_t bypass;                          /* 0 = active, 1 = bit-exact unity dry bypass */
  uint32_t ab_mode;                         /* SeAbMode */
  float headroom_trim_db;                   /* Pre-EQ headroom trim [-24.0, +12.0] dB */
  float output_trim_db;                     /* Pre-limiter attenuation trim [-24.0, 0.0] dB */

  /* 10-band EQ: 31, 62, 125, 250, 500, 1k, 2k, 4k, 8k, 16k Hz */
  uint32_t eq_enabled;
  float eq_band_gains_db[SE_EQ_BAND_COUNT]; /* [-12.0, +12.0] dB per band */

  /* Dual-detector stereo-linked adaptive leveler */
  uint32_t leveler_enabled;
  float balance_strength;                   /* [0.0, 1.0] (Gentle=0.25, Balanced=0.45, Strong=0.70) */
  float max_boost_db;                       /* Non-negative [0.0, 12.0] dB */
  float max_cut_db;                         /* Non-negative [0.0, 24.0] dB */
  float noise_gate_floor_dbfs;              /* Configurable [-80.0, -30.0] dBFS (default -50) */
  float leveler_attack_ms;                  /* [20.0, 500.0] ms (default 80) */
  float leveler_release_ms;                 /* [100.0, 2000.0] ms (default 400) */

  /* Stereo-linked soft-knee compressor */
  uint32_t comp_enabled;
  float comp_threshold_dbfs;                /* [-36.0, 0.0] dBFS */
  float comp_ratio;                         /* [1.0, 10.0] */
  float comp_knee_db;                       /* [0.0, 12.0] dB */
  float comp_attack_ms;                     /* [1.0, 100.0] ms */
  float comp_release_ms;                    /* [20.0, 1000.0] ms */

  /* Final peak safety limiter (strictly AFTER all gain-adding stages) */
  uint32_t limiter_enabled;
  float limiter_ceiling_dbfs;               /* [-6.0, -0.1] dBFS */
  float limiter_release_ms;                 /* [10.0, 500.0] ms */
} SeDspConfig;

/*
 * Telemetry frame published wait-free from the real-time callback.
 * All levels are relative digital dBFS (never labeled SPL or LUFS).
 */
typedef struct SeMeterFrame {
  uint64_t sequence;
  uint64_t frames_processed;
  uint64_t rec_frames_written;
  float input_peak_dbfs_l;
  float input_peak_dbfs_r;
  float post_eq_peak_dbfs;
  float output_peak_dbfs_l;
  float output_peak_dbfs_r;
  float input_rms_dbfs;
  float output_rms_dbfs;
  float leveler_gain_db;
  float compressor_gr_db;                   /* <= 0.0 dB */
  float limiter_gr_db;                      /* <= 0.0 dB */
  float ab_match_gain_db;                   /* Applied dry A/B match gain in dB */
  uint32_t input_clipped;
  uint32_t post_eq_over_zero;
  uint32_t output_clipped;
  uint32_t bypassed;
  uint32_t ab_mode;
  uint32_t gate_active;
  uint32_t xrun_count;
  uint32_t rec_active;
  uint32_t rec_paused;
  uint32_t rec_dropped_frames;
  uint32_t rec_queue_overflows;
  uint32_t reserved_pad;
  double callback_last_us;
  double callback_max_us;
  float reported_latency_ms;
  float reserved_pad_f;
} SeMeterFrame;

/*
 * Room Analyzer relative FFT spectrum snapshot (Hann-windowed radix-2 FFT).
 * Readings are explicitly relative digital dBFS — never calibrated SPL.
 */
typedef struct SeSpectrumSnapshot {
  uint32_t valid;
  uint32_t sample_rate_hz;
  uint32_t fft_size;
  uint32_t bin_count;                       /* SE_SPECTRUM_DISPLAY_BINS (64) */
  float bin_freqs_hz[SE_SPECTRUM_DISPLAY_BINS];
  float bin_rel_dbfs[SE_SPECTRUM_DISPLAY_BINS];
  float low_band_rel_dbfs;                  /* 20 - 250 Hz */
  float mid_band_rel_dbfs;                  /* 250 - 2000 Hz */
  float high_band_rel_dbfs;                 /* 2000 - 16000 Hz */
  float overall_rms_dbfs;
  float peak_tonal_freq_hz;                 /* Relative tonal peak only — NOT feedback proof */
  float peak_tonal_prominence_db;
} SeSpectrumSnapshot;

/*
 * Phase 4 WAV PCM recording request (local disk via bounded SPSC queue + worker).
 */
typedef struct SeRecordingRequest {
  const char* output_dir;                   /* Existing user-selected directory */
  const char* base_filename;                /* Safe sanitized stem without extension */
  uint32_t track_selection;                 /* SeRecTrackSelection */
  uint32_t sample_format;                   /* SeRecSampleFormat */
  uint32_t route_mode;                      /* SeRouteMode */
  const char* source_device_name;
  const char* output_device_name;
  const char* profile_id;
  const char* profile_name;
} SeRecordingRequest;

typedef enum SeRecInterruptCode {
  SE_REC_INTERRUPT_NONE = 0,
  SE_REC_INTERRUPT_DEVICE_LOST = 1,
  SE_REC_INTERRUPT_STREAM_STOPPED = 2,
  SE_REC_INTERRUPT_DISK_WRITE_ERROR = 3
} SeRecInterruptCode;

typedef struct SeRecordingStatus {
  uint32_t active;
  uint32_t paused;
  uint32_t finalized;
  uint32_t dropped_frames;
  uint32_t queue_overflows;
  uint32_t input_clipped;
  uint32_t output_clipped;
  uint32_t write_error;
  uint32_t partial_file_preserved;
  uint32_t interrupt_code;                  /* SeRecInterruptCode */
  uint64_t frames_written;
  double elapsed_seconds;
  int32_t last_error;
} SeRecordingStatus;

typedef void (*SeMeterFrameCallback)(const SeMeterFrame* frame, void* user_data);

/* ABI & presets */
SE_API uint32_t se_audio_engine_abi_version(void);
SE_API void se_dsp_default_config(SeDspConfig* out_cfg);
SE_API int32_t se_profile_get_factory_preset(uint32_t factory_id, SeDspConfig* out_cfg);
SE_API void se_eq_get_center_frequencies(float out_freqs_hz[SE_EQ_BAND_COUNT]);
SE_API float se_eq_evaluate_curve_db(const SeDspConfig* cfg,
                                     uint32_t sample_rate_hz,
                                     float freq_hz);

/* Engine lifecycle */
SE_API SeAudioEngine* se_audio_engine_create(uint32_t sample_rate_hz,
                                             uint32_t channels,
                                             uint32_t block_frames);
SE_API void se_audio_engine_destroy(SeAudioEngine* engine);

/* Phase 2 & 3 control / telemetry */
SE_API int32_t se_audio_engine_apply_config(SeAudioEngine* engine, const SeDspConfig* cfg);
SE_API int32_t se_audio_engine_get_config(const SeAudioEngine* engine, SeDspConfig* out_cfg);
SE_API int32_t se_audio_engine_read_meters(const SeAudioEngine* engine, SeMeterFrame* out_frame);
SE_API int32_t se_audio_engine_set_meter_callback(SeAudioEngine* engine,
                                                  SeMeterFrameCallback cb,
                                                  void* user_data,
                                                  uint32_t interval_ms);
SE_API void se_audio_engine_set_reported_latency_ms(SeAudioEngine* engine, float latency_ms);
SE_API void se_audio_engine_report_xrun(SeAudioEngine* engine);

/* Phase 1 Room Analyzer FFT (offline helper & live engine tap) */
SE_API int32_t se_analyzer_compute_spectrum(const float* mono_samples,
                                            uint32_t sample_count,
                                            uint32_t sample_rate_hz,
                                            SeSpectrumSnapshot* out_snapshot);
SE_API int32_t se_audio_engine_read_spectrum(SeAudioEngine* engine,
                                             SeSpectrumSnapshot* out_snapshot);

/* Real-time processing entry point (strictly wait-free, zero locks/allocs/disk I/O) */
SE_API void se_audio_engine_process_block(SeAudioEngine* engine,
                                          const float* interleaved_in,
                                          float* interleaved_out,
                                          uint32_t frame_count);

/* Phase 4 non-blocking WAV PCM recording */
SE_API int32_t se_recorder_start(SeAudioEngine* engine, const SeRecordingRequest* req);
SE_API int32_t se_recorder_pause(SeAudioEngine* engine);
SE_API int32_t se_recorder_resume(SeAudioEngine* engine);
SE_API int32_t se_recorder_stop(SeAudioEngine* engine, const char* interruption_reason);
/* Wait-free RT-safe signal: tells worker thread to drain committed frames & self-finalize */
SE_API void se_recorder_signal_interrupted_rt(SeAudioEngine* engine, uint32_t interrupt_code);
SE_API int32_t se_recorder_get_status(const SeAudioEngine* engine, SeRecordingStatus* out_status);
/* Deterministic fault-injection hook for automated testing (all 0 = normal production mode) */
SE_API void se_recorder_set_test_faults(SeAudioEngine* engine,
                                        uint32_t writer_delay_ms,
                                        uint64_t fail_after_data_bytes,
                                        uint32_t ring_capacity_frames);

/* Built-in test signal generator (Phase 2 verification & headless tests) */
SE_API int32_t se_audio_engine_start_test_signal(SeAudioEngine* engine);
SE_API int32_t se_audio_engine_stop_test_signal(SeAudioEngine* engine);

#ifdef __cplusplus
}
#endif

#endif /* SOUND_EQUILIBRIUM_AUDIO_ENGINE_H */
