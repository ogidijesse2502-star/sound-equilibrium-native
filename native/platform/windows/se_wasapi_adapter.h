#ifndef SOUND_EQUILIBRIUM_WASAPI_ADAPTER_H
#define SOUND_EQUILIBRIUM_WASAPI_ADAPTER_H

/*
 * Windows 10/11 WASAPI Platform Adapter C ABI (Phases 1, 2, 4).
 *
 * Design guarantees:
 * - Never changes Windows default audio devices.
 * - Uses IAudioClient3::GetSharedModeEnginePeriod + InitializeSharedAudioStream
 *   where supported, falling back to IAudioClient::Initialize shared mode.
 * - Separates SE_ROUTE_MIC_MONITOR (capture -> DSP -> optional physical render)
 *   from SE_ROUTE_LOOPBACK_CAPTURE_ONLY (capture & recording ONLY; zero render path).
 * - Phase 5 virtual bridge requires explicit per-session consent and explicit active endpoint IDs.
 * - RT capture/render threads perform zero locks, zero heap allocations, zero disk I/O,
 *   zero UI calls, and zero unbounded retries.
 */

#include <stdint.h>
#include "se_audio_engine.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum SeWinStreamState {
  SE_WIN_STATE_IDLE = 0,
  SE_WIN_STATE_STARTING = 1,
  SE_WIN_STATE_RUNNING = 2,
  SE_WIN_STATE_DEVICE_LOST = 3,
  SE_WIN_STATE_RECOVERING = 4,
  SE_WIN_STATE_ERROR = 5
} SeWinStreamState;

typedef struct SeWinDeviceInfo {
  char id_utf8[256];
  char name_utf8[256];
  uint32_t is_capture;            /* 1 = capture (mic/line), 0 = render (speaker/loopback) */
  uint32_t is_default;            /* 1 = current Windows default for its flow (read-only) */
  uint32_t sample_rate_hz;
  uint32_t channels;
  uint32_t min_period_frames;
  uint32_t default_period_frames;
  uint32_t supports_v3_period;
} SeWinDeviceInfo;

typedef struct SeWinStreamConfig {
  uint32_t route_mode;            /* MIC_MONITOR, LOOPBACK_CAPTURE_ONLY, or consent-gated VIRTUAL_BRIDGE */
  const char* input_device_id;    /* Capture endpoint ID; VIRTUAL_BRIDGE requires explicit virtual capture ID */
  const char* output_device_id;   /* Physical render ID for MIC_MONITOR or VIRTUAL_BRIDGE; ignored for LOOPBACK */
  uint32_t engine_sample_rate_hz; /* Matches SeAudioEngine sample rate (default 48000) */
  uint32_t enable_playback;       /* 1 = render processed audio to output_device_id (MIC_MONITOR only) */
  uint32_t max_recovery_attempts; /* Bounded recovery cap on device loss (clamped [0, 3], default 3) */
  uint32_t whole_computer_consent; /* Must be 1 for SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED */
} SeWinStreamConfig;

typedef struct SeWinStreamStats {
  uint32_t state;                 /* SeWinStreamState */
  uint32_t active_route_mode;     /* SeRouteMode */
  uint32_t capture_sample_rate_hz;
  uint32_t render_sample_rate_hz;
  uint32_t capture_period_frames;
  uint32_t render_period_frames;
  uint32_t capture_used_v3;
  uint32_t render_used_v3;
  uint32_t queue_overruns;
  uint32_t dropped_capture_frames;
  uint32_t queue_underruns;
  uint32_t underrun_frames;
  uint32_t ring_fill_frames;
  uint32_t ring_target_frames;
  uint32_t ring_capacity_frames;
  uint32_t recovery_attempts;
  float drift_applied_ppm;        /* Bounded [-500, +500] ppm adaptive drift rate correction */
  int32_t last_hresult;
  uint32_t capture_getnext_calls;
  uint32_t capture_packet_count;
  uint32_t capture_frames;
  uint32_t capture_silent_packets;
  uint32_t capture_null_data_packets;
  uint32_t capture_nonzero_samples;
  uint32_t capture_peak_abs_microunits;
  int32_t capture_last_getnext_hresult;
  int32_t capture_last_getbuffer_hresult;
  int32_t capture_last_releasebuffer_hresult;
  int32_t capture_getmixformat_hresult;
  uint32_t capture_format_channels;
  uint32_t capture_format_bits;
  uint32_t capture_format_block_align;
  uint32_t capture_format_tag;
  uint32_t capture_format_subtype; /* 1 = IEEE float, 2 = PCM, 0 = other */
  uint32_t dsp_process_block_calls;
  uint32_t dsp_input_nonzero_samples;
  uint32_t dsp_input_peak_abs_microunits;
  uint32_t dsp_output_nonzero_samples;
  uint32_t dsp_output_peak_abs_microunits;
  uint64_t meter_sequence;
  float meter_input_peak_dbfs;
  float meter_output_peak_dbfs;
} SeWinStreamStats;

SE_API int32_t se_win_enumerate_devices(uint32_t capture_flow,
                                        SeWinDeviceInfo* out_list,
                                        uint32_t max_count,
                                        uint32_t* out_count);

SE_API int32_t se_win_stream_start(SeAudioEngine* engine, const SeWinStreamConfig* cfg);
SE_API int32_t se_win_stream_stop(void);
SE_API int32_t se_win_stream_get_stats(SeWinStreamStats* out_stats);

/* Returns 1 when the consent-gated virtual endpoint bridge is compiled in. */
SE_API int32_t se_win_is_phase5_virtual_route_enabled(void);

#ifdef __cplusplus
}
#endif

#endif /* SOUND_EQUILIBRIUM_WASAPI_ADAPTER_H */
