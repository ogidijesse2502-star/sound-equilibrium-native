#ifndef SOUND_EQUILIBRIUM_SE_ENGINE_H
#define SOUND_EQUILIBRIUM_SE_ENGINE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
  #if defined(SE_ENGINE_BUILD_DLL)
    #define SE_API __declspec(dllexport)
  #elif defined(SE_ENGINE_USE_DLL)
    #define SE_API __declspec(dllimport)
  #else
    #define SE_API
  #endif
#else
  #define SE_API __attribute__((visibility("default")))
#endif

#define SE_ENGINE_ABI_VERSION 1u
#define SE_EQ_BAND_COUNT 10u

typedef struct SeEngine SeEngine;

typedef enum SeStatus {
  SE_OK = 0,
  SE_ERR_INVALID_ARG = -1,
  SE_ERR_INVALID_STATE = -2,
  SE_ERR_INTERNAL = -3
} SeStatus;

typedef enum SeRouteMode {
  SE_ROUTE_MODE_TEST_SIGNAL = 0,
  SE_ROUTE_MODE_MIC_MONITOR = 1,
  SE_ROUTE_MODE_LOOPBACK_CAPTURE = 2,
  SE_ROUTE_MODE_VIRTUAL_ENDPOINT_BRIDGE = 3
} SeRouteMode;

/*
 * Control parameters transferred from UI/Application thread to Real-Time audio
 * callback via a formally C++17 race-free, bounded O(1) wait-free TripleBuffer.
 *
 * Sign conventions:
 * - max_boost_db >= 0.0 (maximum upward dynamic gain magnitude in dB)
 * - max_cut_db   >= 0.0 (maximum downward dynamic attenuation magnitude in dB)
 * - output_trim_db <= 0.0 (post-limiter attenuation only; no post-limiter gain
 *   stage may push peaks above limiter_ceiling_db)
 */
typedef struct SeControlParams {
  uint32_t bypass;                          /* 0 = active processing, 1 = unity bypass */
  float input_trim_db;                      /* Pre-EQ headroom / input trim [-24.0, +12.0] dB */
  float output_trim_db;                     /* Post-limiter attenuation trim [-24.0, 0.0] dB */
  float balance_strength;                   /* Dynamic balancing strength [0.0, 1.0] */
  float max_boost_db;                       /* Non-negative upward gain cap [0.0, +12.0] dB */
  float max_cut_db;                         /* Non-negative downward cut cap [0.0, +24.0] dB */
  float noise_gate_floor_dbfs;              /* Configurable silence gate [-80.0, -30.0] dBFS */
  float limiter_ceiling_db;                 /* Final safety ceiling [-6.0, -0.1] dBFS */
  float eq_band_gains_db[SE_EQ_BAND_COUNT]; /* 31,62,125,250,500,1k,2k,4k,8k,16k Hz */
} SeControlParams;

/*
 * Telemetry snapshot published wait-free from the real-time callback via TripleBuffer.
 * Values are relative digital levels in dBFS (never labeled SPL or LUFS).
 */
typedef struct SeMeterSnapshot {
  uint64_t sequence;
  uint64_t frames_processed;
  float input_peak_dbfs_l;
  float input_peak_dbfs_r;
  float output_peak_dbfs_l;
  float output_peak_dbfs_r;
  float input_rms_dbfs;
  float output_rms_dbfs;
  float applied_dynamic_gain_db;
  float limiter_gain_reduction_db;
  uint32_t input_clipped;
  uint32_t output_clipped;
  uint32_t bypassed;
  uint32_t gate_active;                     /* 1 when silence/noise gate is holding/decaying */
  uint32_t xrun_count;
  uint32_t reserved_pad;
  double callback_last_us;
  double callback_max_us;
  double reported_latency_ms;
} SeMeterSnapshot;

/*
 * Async telemetry callback designed for Flutter dart:ffi NativeCallable.listener.
 * Guaranteed to execute on a non-real-time telemetry thread, NEVER inside the
 * real-time audio callback.
 */
typedef void (*SeMeterCallback)(const SeMeterSnapshot* snapshot, void* user_data);

SE_API uint32_t se_engine_abi_version(void);
SE_API void se_engine_default_params(SeControlParams* out_params);

SE_API SeEngine* se_engine_create(uint32_t sample_rate,
                                  uint32_t channels,
                                  uint32_t block_frames);
SE_API void se_engine_destroy(SeEngine* engine);

SE_API int32_t se_engine_set_params(SeEngine* engine, const SeControlParams* params);
SE_API int32_t se_engine_get_params(const SeEngine* engine, SeControlParams* out_params);
SE_API int32_t se_engine_read_meters(const SeEngine* engine, SeMeterSnapshot* out_meters);

SE_API int32_t se_engine_set_meter_callback(SeEngine* engine,
                                            SeMeterCallback cb,
                                            void* user_data,
                                            uint32_t interval_ms);

/*
 * Real-time audio processing entry point (called from WASAPI / Oboe / miniaudio
 * audio thread or Phase 0 simulated RT thread).
 * Strict RT contract: no heap allocations, no mutex locks, no spin loops,
 * no disk I/O, no UI/Dart VM calls.
 */
SE_API void se_engine_process_block(SeEngine* engine,
                                    const float* interleaved_in,
                                    float* interleaved_out,
                                    uint32_t frame_count);

/*
 * Phase 0 isolated real-time simulation helpers:
 * Generates a deterministic stereo test signal on a dedicated worker thread at
 * real block cadence and drives se_engine_process_block + the telemetry thread.
 */
SE_API int32_t se_engine_start_simulated_rt(SeEngine* engine);
SE_API int32_t se_engine_stop_simulated_rt(SeEngine* engine);
SE_API void se_engine_set_reported_latency_ms(SeEngine* engine, double latency_ms);
SE_API void se_engine_report_xrun(SeEngine* engine);

#ifdef __cplusplus
}
#endif

#endif /* SOUND_EQUILIBRIUM_SE_ENGINE_H */
