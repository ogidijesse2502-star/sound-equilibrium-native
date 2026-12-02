// Sound Equilibrium — Windows 10/11 WASAPI Platform Adapter (Phases 1, 2, 4)
// STATUS: source-reviewed / pending Windows MSVC build & hardware verification.
//
// Implements:
//  1. Active WASAPI endpoint enumeration with runtime IAudioClient3::GetSharedModeEnginePeriod
//     discovery (read-only; NEVER modifies Windows default devices).
//  2. Live Mic/Line Capture -> format conversion -> rate conversion -> se_audio_engine_process_block()
//     -> lock-free StereoStreamRing -> optional physical WASAPI playback output + WAV recording.
//  3. Selected-Output WASAPI Loopback -> format/rate conversion -> se_audio_engine_process_block()
//     for CAPTURE AND RECORDING ONLY (structurally zero IAudioRenderClient / playback path).
//  4. Device-loss detection (IMMNotificationClient + AUDCLNT_E_DEVICE_INVALIDATED) with bounded
//     non-RT recovery (max 3 attempts) and clean WAV recording finalization on disconnect.
//  5. Phase 5 consent-gated virtual endpoint capture -> DSP -> physical WASAPI render bridge.

#ifdef _WIN32

#include "se_wasapi_adapter.h"
#include "se_stream_bridge.hpp"

#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <initguid.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

static_assert(std::atomic<uint32_t>::is_always_lock_free,
              "Windows WASAPI RT state atomics must be always lock-free");
static_assert(std::atomic<int32_t>::is_always_lock_free,
              "Windows WASAPI RT HRESULT atomics must be always lock-free");

std::wstring utf8_to_wide(const char* src) {
  if (!src || src[0] == '\0') return std::wstring();
  int len = MultiByteToWideChar(CP_UTF8, 0, src, -1, nullptr, 0);
  if (len <= 1) return std::wstring();
  std::wstring out(static_cast<size_t>(len), L'\0');
  const int written = MultiByteToWideChar(CP_UTF8, 0, src, -1, &out[0], len);
  if (written <= 1) return std::wstring();
  out.resize(static_cast<size_t>(written - 1));
  return out;
}

void wide_to_utf8(const wchar_t* src, char* dst, size_t dst_len) {
  if (!src || !dst || dst_len == 0) return;
  int n = WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, static_cast<int>(dst_len), nullptr, nullptr);
  if (n <= 0) dst[0] = '\0';
}

/* Detects exact PCM / IEEE Float sample format from WASAPI WAVEFORMATEX / WAVEFORMATEXTENSIBLE */
bool detect_sample_format(const WAVEFORMATEX* fmt, se::SampleFormat& out_fmt) {
  if (!fmt) return false;
  if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && fmt->wBitsPerSample == 32) {
    out_fmt = se::SampleFormat::kFloat32;
    return true;
  }
  if (fmt->wFormatTag == WAVE_FORMAT_PCM) {
    if (fmt->wBitsPerSample == 16) {
      out_fmt = se::SampleFormat::kPcm16;
      return true;
    }
    if (fmt->wBitsPerSample == 24) {
      out_fmt = se::SampleFormat::kPcm24Packed;
      return true;
    }
    if (fmt->wBitsPerSample == 32) {
      out_fmt = se::SampleFormat::kPcm32;
      return true;
    }
    return false;
  }
  if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
      fmt->cbSize >= (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))) {
    const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
    if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) && fmt->wBitsPerSample == 32) {
      out_fmt = se::SampleFormat::kFloat32;
      return true;
    }
    if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) {
      if (fmt->wBitsPerSample == 16) {
        out_fmt = se::SampleFormat::kPcm16;
        return true;
      }
      if (fmt->wBitsPerSample == 24) {
        out_fmt = se::SampleFormat::kPcm24Packed;
        return true;
      }
      if (fmt->wBitsPerSample == 32) {
        out_fmt = se::SampleFormat::kPcm32;
        return true;
      }
    }
  }
  return false;
}

/*
 * Initializes a shared-mode WASAPI IAudioClient3 using its runtime-discovered
 * minimum period when supported (non-loopback streams), falling back cleanly to
 * IAudioClient::Initialize at the driver's default period.
 */
HRESULT init_shared_client(IMMDevice* device,
                           bool is_loopback,
                           HANDLE event_handle,
                           ComPtr<IAudioClient3>& out_client,
                           WAVEFORMATEX** out_mix_fmt,
                           uint32_t& out_period_frames,
                           uint32_t& out_used_v3,
                           std::atomic<int32_t>* mix_format_hresult = nullptr) {
  out_period_frames = 0u;
  out_used_v3 = 0u;

  HRESULT hr = device->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr,
                                reinterpret_cast<void**>(out_client.GetAddressOf()));
  if (FAILED(hr)) return hr;

  hr = out_client->GetMixFormat(out_mix_fmt);
  if (mix_format_hresult) {
    mix_format_hresult->store(static_cast<int32_t>(hr), std::memory_order_release);
  }
  if (FAILED(hr) || !(*out_mix_fmt)) return FAILED(hr) ? hr : E_FAIL;

  const DWORD flags = is_loopback
      ? AUDCLNT_STREAMFLAGS_LOOPBACK /* Timer/poll-safe because loopback emits no events in silence */
      : AUDCLNT_STREAMFLAGS_EVENTCALLBACK;

  if (!is_loopback) {
    UINT32 def_p = 0, fund_p = 0, min_p = 0, max_p = 0;
    if (SUCCEEDED(out_client->GetSharedModeEnginePeriod(*out_mix_fmt, &def_p, &fund_p, &min_p, &max_p)) &&
        min_p > 0) {
      hr = out_client->InitializeSharedAudioStream(flags, min_p, *out_mix_fmt, nullptr);
      if (SUCCEEDED(hr)) {
        out_period_frames = min_p;
        out_used_v3 = 1u;
      }
    }
  }

  if (out_used_v3 == 0u) {
    REFERENCE_TIME def_rt = 0, min_rt = 0;
    out_client->GetDevicePeriod(&def_rt, &min_rt);
    if (def_rt <= 0) def_rt = 100000; /* 10 ms fallback */
    const REFERENCE_TIME buf_duration = is_loopback ? (def_rt * 4) : def_rt;
    hr = out_client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, buf_duration, 0,
                                *out_mix_fmt, nullptr);
    if (FAILED(hr)) return hr;
    out_period_frames = static_cast<uint32_t>(
        (static_cast<double>(def_rt) / 10000000.0) * static_cast<double>((*out_mix_fmt)->nSamplesPerSec));
  }

  if (!is_loopback && event_handle != nullptr) {
    hr = out_client->SetEventHandle(event_handle);
    if (FAILED(hr)) return hr;
  }

  return S_OK;
}

/* Non-RT COM device notification listener signaling device removal/state change */
class DeviceChangeWatcher final : public IMMNotificationClient {
 public:
  DeviceChangeWatcher(std::wstring watch_in,
                      std::wstring watch_out,
                      std::atomic<uint32_t>& device_lost_flag)
      : watch_in_(std::move(watch_in)),
        watch_out_(std::move(watch_out)),
        device_lost_flag_(device_lost_flag) {}

  ULONG STDMETHODCALLTYPE AddRef() override {
    return static_cast<ULONG>(ref_count_.fetch_add(1, std::memory_order_relaxed) + 1);
  }
  ULONG STDMETHODCALLTYPE Release() override {
    ULONG n = static_cast<ULONG>(ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1);
    if (n == 0) delete this;
    return n;
  }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
      *ppv = static_cast<IMMNotificationClient*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }

  HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR pwstrDeviceId, DWORD dwNewState) override {
    if (pwstrDeviceId && dwNewState != DEVICE_STATE_ACTIVE && matches(pwstrDeviceId)) {
      device_lost_flag_.store(1u, std::memory_order_release);
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR pwstrDeviceId) override {
    if (pwstrDeviceId && matches(pwstrDeviceId)) {
      device_lost_flag_.store(1u, std::memory_order_release);
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole, LPCWSTR) override {
    return S_OK; /* Never silently switch endpoints when OS defaults change */
  }
  HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
    return S_OK;
  }

 private:
  bool matches(LPCWSTR id) const {
    return (!watch_in_.empty() && watch_in_ == id) ||
           (!watch_out_.empty() && watch_out_ == id);
  }

  std::atomic<uint32_t> ref_count_{1u};
  std::wstring watch_in_;
  std::wstring watch_out_;
  std::atomic<uint32_t>& device_lost_flag_;
};

struct WasapiSession {
  std::mutex control_mutex;

  SeAudioEngine* engine = nullptr;
  uint32_t route_mode = SE_ROUTE_MIC_MONITOR;
  uint32_t engine_sample_rate_hz = 48000u;
  bool enable_playback = false;
  bool whole_computer_consent = false;
  uint32_t max_recovery_attempts = 3u;
  std::wstring input_id;
  std::wstring output_id;

  std::atomic<uint32_t> stop_requested{0u};
  std::atomic<uint32_t> device_lost_flag{0u};
  std::atomic<uint32_t> state{SE_WIN_STATE_IDLE};
  std::atomic<uint32_t> capture_sr{0u};
  std::atomic<uint32_t> render_sr{0u};
  std::atomic<uint32_t> capture_period{0u};
  std::atomic<uint32_t> render_period{0u};
  std::atomic<uint32_t> capture_v3{0u};
  std::atomic<uint32_t> render_v3{0u};
  std::atomic<uint32_t> recovery_attempts{0u};
  std::atomic<int32_t> last_hr{S_OK};

  // Capture-path diagnostics: lock-free counters only; no logging or allocation in RT.
  std::atomic<uint32_t> capture_getnext_calls{0u};
  std::atomic<uint32_t> capture_packet_count{0u};
  std::atomic<uint32_t> capture_frames{0u};
  std::atomic<uint32_t> capture_silent_packets{0u};
  std::atomic<uint32_t> capture_null_data_packets{0u};
  std::atomic<uint32_t> capture_nonzero_samples{0u};
  std::atomic<uint32_t> capture_peak_abs_microunits{0u};
  std::atomic<int32_t> capture_last_getnext_hr{S_OK};
  std::atomic<int32_t> capture_last_getbuffer_hr{S_OK};
  std::atomic<int32_t> capture_last_releasebuffer_hr{S_OK};
  std::atomic<int32_t> capture_getmixformat_hr{S_OK};
  std::atomic<uint32_t> capture_format_channels{0u};
  std::atomic<uint32_t> capture_format_bits{0u};
  std::atomic<uint32_t> capture_format_block_align{0u};
  std::atomic<uint32_t> capture_format_tag{0u};
  std::atomic<uint32_t> capture_format_subtype{0u};
  std::atomic<uint32_t> dsp_process_block_calls{0u};
  std::atomic<uint32_t> dsp_input_nonzero_samples{0u};
  std::atomic<uint32_t> dsp_input_peak_abs_microunits{0u};
  std::atomic<uint32_t> dsp_output_nonzero_samples{0u};
  std::atomic<uint32_t> dsp_output_peak_abs_microunits{0u};

  se::StereoStreamRing<16384> bridge_ring;
  se::ClockDriftController drift_controller;
  std::thread supervisor_thread;

  void stop_and_join() {
    stop_requested.store(1u, std::memory_order_release);
    if (supervisor_thread.joinable()) {
      supervisor_thread.join();
    }
    whole_computer_consent = false;
    state.store(SE_WIN_STATE_IDLE, std::memory_order_release);
  }
};

WasapiSession g_session;

/*
 * Runs one active capture + optional render WASAPI streaming epoch until
 * stop_requested or device_lost_flag triggers.
 * Returns S_OK on clean user stop, or error/AUDCLNT_E_DEVICE_INVALIDATED on device loss.
 */
HRESULT run_single_wasapi_epoch(WasapiSession* s) {
  HRESULT hr_co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool need_uninit = SUCCEEDED(hr_co);

  ComPtr<IMMDeviceEnumerator> enumerator;
  HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void**>(enumerator.GetAddressOf()));
  if (FAILED(hr)) {
    if (need_uninit) CoUninitialize();
    return hr;
  }

  const bool is_loopback = (s->route_mode == SE_ROUTE_LOOPBACK_CAPTURE_ONLY);
  const bool is_virtual_bridge = (s->route_mode == SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED);
  const bool do_render = (!is_loopback) && s->enable_playback && (!s->output_id.empty());
  if (is_virtual_bridge && (!s->whole_computer_consent || s->input_id.empty() ||
                            s->output_id.empty() || s->input_id == s->output_id)) {
    if (need_uninit) CoUninitialize();
    return E_INVALIDARG;
  }

  ComPtr<IMMDevice> cap_dev;
  if (!s->input_id.empty()) {
    hr = enumerator->GetDevice(s->input_id.c_str(), cap_dev.GetAddressOf());
  } else {
    hr = enumerator->GetDefaultAudioEndpoint(is_loopback ? eRender : eCapture, eConsole,
                                             cap_dev.GetAddressOf());
  }
  if (FAILED(hr) || !cap_dev) {
    if (need_uninit) CoUninitialize();
    return FAILED(hr) ? hr : E_FAIL;
  }
  if (is_virtual_bridge) {
    DWORD cap_state = 0;
    ComPtr<IMMEndpoint> cap_endpoint;
    EDataFlow cap_flow = eAll;
    if (FAILED(cap_dev->GetState(&cap_state)) || cap_state != DEVICE_STATE_ACTIVE ||
        FAILED(cap_dev.As(&cap_endpoint)) || FAILED(cap_endpoint->GetDataFlow(&cap_flow)) ||
        cap_flow != eCapture) {
      if (need_uninit) CoUninitialize();
      return AUDCLNT_E_DEVICE_INVALIDATED;
    }
  }

  ComPtr<IMMDevice> ren_dev;
  if (do_render) {
    hr = enumerator->GetDevice(s->output_id.c_str(), ren_dev.GetAddressOf());
    if (FAILED(hr) || !ren_dev) {
      if (need_uninit) CoUninitialize();
      return FAILED(hr) ? hr : E_FAIL;
    }
    if (is_virtual_bridge) {
      DWORD ren_state = 0;
      ComPtr<IMMEndpoint> ren_endpoint;
      EDataFlow ren_flow = eAll;
      if (FAILED(ren_dev->GetState(&ren_state)) || ren_state != DEVICE_STATE_ACTIVE ||
          FAILED(ren_dev.As(&ren_endpoint)) || FAILED(ren_endpoint->GetDataFlow(&ren_flow)) ||
          ren_flow != eRender) {
        if (need_uninit) CoUninitialize();
        return AUDCLNT_E_DEVICE_INVALIDATED;
      }
      LPWSTR capture_id = nullptr;
      LPWSTR render_id = nullptr;
      const HRESULT cap_id_hr = cap_dev->GetId(&capture_id);
      const HRESULT ren_id_hr = ren_dev->GetId(&render_id);
      const bool ids_valid = SUCCEEDED(cap_id_hr) && SUCCEEDED(ren_id_hr) &&
                             capture_id && render_id;
      const bool same_endpoint = ids_valid && wcscmp(capture_id, render_id) == 0;
      if (capture_id) CoTaskMemFree(capture_id);
      if (render_id) CoTaskMemFree(render_id);
      if (!ids_valid || same_endpoint) {
        if (need_uninit) CoUninitialize();
        return E_INVALIDARG;
      }
    }
  }

  /* Resolve actual endpoint IDs so default-device removals are also caught by IMMNotificationClient */
  std::wstring watch_in_id = s->input_id;
  {
    LPWSTR raw_cap_id = nullptr;
    if (SUCCEEDED(cap_dev->GetId(&raw_cap_id)) && raw_cap_id) {
      watch_in_id = raw_cap_id;
      CoTaskMemFree(raw_cap_id);
    }
  }
  std::wstring watch_out_id;
  if (do_render && ren_dev) {
    watch_out_id = s->output_id;
    LPWSTR raw_ren_id = nullptr;
    if (SUCCEEDED(ren_dev->GetId(&raw_ren_id)) && raw_ren_id) {
      watch_out_id = raw_ren_id;
      CoTaskMemFree(raw_ren_id);
    }
  }

  /* Register non-RT device watcher */
  DeviceChangeWatcher* watcher =
      new DeviceChangeWatcher(std::move(watch_in_id), std::move(watch_out_id),
                              s->device_lost_flag);
  enumerator->RegisterEndpointNotificationCallback(watcher);

  HANDLE cap_event = is_loopback ? nullptr : CreateEventW(nullptr, FALSE, FALSE, nullptr);
  HANDLE ren_event = do_render ? CreateEventW(nullptr, FALSE, FALSE, nullptr) : nullptr;

  ComPtr<IAudioClient3> cap_client;
  WAVEFORMATEX* cap_mix = nullptr;
  uint32_t cap_period_frames = 0, cap_v3 = 0;
  hr = init_shared_client(cap_dev.Get(), is_loopback, cap_event, cap_client, &cap_mix,
                          cap_period_frames, cap_v3, &s->capture_getmixformat_hr);
  se::SampleFormat cap_fmt = se::SampleFormat::kFloat32;
  if (SUCCEEDED(hr) && cap_mix) {
    s->capture_format_channels.store(cap_mix->nChannels, std::memory_order_relaxed);
    s->capture_format_bits.store(cap_mix->wBitsPerSample, std::memory_order_relaxed);
    s->capture_format_block_align.store(cap_mix->nBlockAlign, std::memory_order_relaxed);
    s->capture_format_tag.store(cap_mix->wFormatTag, std::memory_order_relaxed);
    uint32_t subtype = 0u;
    if (cap_mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) subtype = 1u;
    else if (cap_mix->wFormatTag == WAVE_FORMAT_PCM) subtype = 2u;
    else if (cap_mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
             cap_mix->cbSize >= (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))) {
      const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(cap_mix);
      if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) subtype = 1u;
      else if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) subtype = 2u;
    }
    s->capture_format_subtype.store(subtype, std::memory_order_relaxed);
  }
  if (SUCCEEDED(hr) && !detect_sample_format(cap_mix, cap_fmt)) {
    hr = AUDCLNT_E_UNSUPPORTED_FORMAT;
  }

  ComPtr<IAudioCaptureClient> cap_reader;
  if (SUCCEEDED(hr)) {
    hr = cap_client->GetService(__uuidof(IAudioCaptureClient),
                                reinterpret_cast<void**>(cap_reader.GetAddressOf()));
  }

  ComPtr<IAudioClient3> ren_client;
  ComPtr<IAudioRenderClient> ren_writer;
  WAVEFORMATEX* ren_mix = nullptr;
  uint32_t ren_period_frames = 0, ren_v3 = 0;
  UINT32 ren_buffer_frames = 0;
  se::SampleFormat ren_fmt = se::SampleFormat::kFloat32;

  if (SUCCEEDED(hr) && do_render) {
    hr = init_shared_client(ren_dev.Get(), false, ren_event, ren_client, &ren_mix,
                            ren_period_frames, ren_v3);
    if (SUCCEEDED(hr) && !detect_sample_format(ren_mix, ren_fmt)) {
      hr = AUDCLNT_E_UNSUPPORTED_FORMAT;
    }
    if (SUCCEEDED(hr)) {
      hr = ren_client->GetBufferSize(&ren_buffer_frames);
    }
    if (SUCCEEDED(hr)) {
      hr = ren_client->GetService(__uuidof(IAudioRenderClient),
                                  reinterpret_cast<void**>(ren_writer.GetAddressOf()));
    }
  }

  if (FAILED(hr)) {
    if (cap_mix) CoTaskMemFree(cap_mix);
    if (ren_mix) CoTaskMemFree(ren_mix);
    if (cap_event) CloseHandle(cap_event);
    if (ren_event) CloseHandle(ren_event);
    enumerator->UnregisterEndpointNotificationCallback(watcher);
    watcher->Release();
    if (need_uninit) CoUninitialize();
    return hr;
  }

  s->bridge_ring.reset();
  s->capture_sr.store(cap_mix->nSamplesPerSec, std::memory_order_relaxed);
  s->capture_period.store(cap_period_frames, std::memory_order_relaxed);
  s->capture_v3.store(cap_v3, std::memory_order_relaxed);
  s->render_sr.store(do_render ? ren_mix->nSamplesPerSec : 0u, std::memory_order_relaxed);
  s->render_period.store(ren_period_frames, std::memory_order_relaxed);
  s->render_v3.store(ren_v3, std::memory_order_relaxed);

  /*
   * Configure bounded smoothed PI clock-drift controller for independent
   * capture/render device oscillators:
   * - Ring capacity: 16,384 stereo frames (341.33 ms @ 48 kHz).
   * - Target fill: max(cap_period + ren_period + 512, 32 ms @ engine_rate),
   *   clamped safely inside [512, 6144] frames.
   * - Correction bound: +/-500 ppm, updated ONLY from a non-RT 20 ms control thread
   *   (zero blocking device API calls such as IAudioClock from RT callbacks).
   */
  const uint32_t target_fill_frames = do_render
      ? std::min<uint32_t>(
            6144u,
            std::max<uint32_t>(
                std::max<uint32_t>(512u, cap_period_frames + ren_period_frames + 512u),
                (s->engine_sample_rate_hz * 32u) / 1000u))
      : 0u;
  if (do_render) {
    s->drift_controller.configure(s->engine_sample_rate_hz, ren_mix->nSamplesPerSec,
                                  target_fill_frames);
  } else {
    s->drift_controller.configure(s->engine_sample_rate_hz, s->engine_sample_rate_hz, 0u);
  }

  /* Report estimated shared-mode period + target bridge latency to engine telemetry */
  const float cap_ms = (1000.0f * static_cast<float>(cap_period_frames)) /
                       static_cast<float>(std::max<DWORD>(1, cap_mix->nSamplesPerSec));
  const float ren_ms = do_render
      ? (1000.0f * static_cast<float>(ren_period_frames)) /
            static_cast<float>(std::max<DWORD>(1, ren_mix->nSamplesPerSec))
      : 0.0f;
  const float bridge_ms = do_render
      ? (1000.0f * static_cast<float>(target_fill_frames)) /
            static_cast<float>(std::max<uint32_t>(1u, s->engine_sample_rate_hz))
      : 0.0f;
  se_audio_engine_set_reported_latency_ms(s->engine, cap_ms + ren_ms + bridge_ms);

  /* Pre-allocate ALL RT scratch buffers BEFORE starting streams (ZERO allocations in RT threads) */
  constexpr uint32_t kMaxScratchFrames = 8192u;
  constexpr uint32_t kMaxCapSubChunkFrames = 1024u;
  constexpr uint32_t kMaxPacketsPerWake = 16u;
  std::vector<float> cap_stereo_buf(kMaxCapSubChunkFrames * 2u, 0.0f);
  std::vector<float> cap_resampled_buf(kMaxScratchFrames * 2u, 0.0f);
  std::vector<float> dsp_out_buf(kMaxScratchFrames * 2u, 0.0f);
  std::vector<float> ren_resamp_buf(do_render ? (kMaxScratchFrames * 2u) : 0u, 0.0f);

  se::StereoLinearResampler cap_resampler;
  cap_resampler.configure(cap_mix->nSamplesPerSec, s->engine_sample_rate_hz);

  std::atomic<int32_t> rt_error{S_OK};
  std::atomic<uint32_t> epoch_done{0u};
  std::atomic<uint32_t> render_primed{0u};
  std::thread render_thread;
  std::thread drift_control_thread;

  if (do_render) {
    /*
     * Non-RT ~20 ms drift controller loop:
     * - Waits until render startup priming completes so startup fill ramp does not
     *   bias the integral state.
     * - Measures actual steady_clock dt (accurate even under Windows 15.6 ms timer ticks).
     * - Reads lock-free ring occupancy and publishes bounded (+/-500 ppm) effective_ratio
     *   to the RT render thread without ever calling COM/IAudioClock in RT callbacks.
     */
    drift_control_thread = std::thread([s, &epoch_done, &rt_error, &render_primed]() {
      auto last_tick = std::chrono::steady_clock::now();
      bool started_tracking = false;
      while (epoch_done.load(std::memory_order_acquire) == 0u &&
             s->stop_requested.load(std::memory_order_acquire) == 0u &&
             s->device_lost_flag.load(std::memory_order_acquire) == 0u &&
             rt_error.load(std::memory_order_acquire) == S_OK) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const auto now = std::chrono::steady_clock::now();
        if (render_primed.load(std::memory_order_acquire) == 0u) {
          last_tick = now;
          continue;
        }
        if (!started_tracking) {
          last_tick = now;
          started_tracking = true;
          continue;
        }
        const double dt_sec =
            std::chrono::duration<double>(now - last_tick).count();
        last_tick = now;
        const uint32_t fill = s->bridge_ring.available_frames();
        (void)s->drift_controller.update_from_occupancy(fill, dt_sec);
      }
    });

    /* Pre-fill render buffer with silence before Start() */
    BYTE* init_buf = nullptr;
    if (SUCCEEDED(ren_writer->GetBuffer(ren_buffer_frames, &init_buf)) && init_buf) {
      std::memset(init_buf, 0, static_cast<size_t>(ren_buffer_frames) * ren_mix->nBlockAlign);
      ren_writer->ReleaseBuffer(ren_buffer_frames, AUDCLNT_BUFFERFLAGS_SILENT);
    }

    const uint32_t ren_ch = ren_mix->nChannels;
    const uint32_t ren_block_align = ren_mix->nBlockAlign;

    render_thread = std::thread([&, ren_ch, ren_block_align, target_fill_frames]() {
      /* Initialize COM MTA once BEFORE raising MMCSS RT priority (zero COM setup in RT loop) */
      HRESULT ren_co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      const bool ren_need_uninit = SUCCEEDED(ren_co);

      se::StereoPullResampler ren_resampler;
      ren_resampler.reset();
      bool primed = false;
      uint32_t prime_waits = 0u;

      DWORD task_idx = 0;
      HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_idx);

      while (s->stop_requested.load(std::memory_order_acquire) == 0u &&
             s->device_lost_flag.load(std::memory_order_acquire) == 0u &&
             rt_error.load(std::memory_order_acquire) == S_OK) {
        DWORD wait_res = WaitForSingleObject(ren_event, 50);
        if (wait_res != WAIT_OBJECT_0) continue;

        UINT32 padding = 0;
        HRESULT rhr = ren_client->GetCurrentPadding(&padding);
        if (FAILED(rhr)) {
          rt_error.store(static_cast<int32_t>(rhr), std::memory_order_release);
          break;
        }
        const UINT32 avail = (ren_buffer_frames > padding) ? (ren_buffer_frames - padding) : 0u;
        if (avail == 0u) continue;
        const uint32_t to_write = std::min<uint32_t>(avail, kMaxScratchFrames);

        BYTE* dst_bytes = nullptr;
        rhr = ren_writer->GetBuffer(to_write, &dst_bytes);
        if (FAILED(rhr) || !dst_bytes) {
          rt_error.store(static_cast<int32_t>(rhr), std::memory_order_release);
          break;
        }

        /*
         * Wait briefly at startup until the capture bridge reaches target_fill_frames
         * (capped at 10 render callbacks) so initial playback starts centered instead
         * of immediately underrunning.
         */
        if (!primed) {
          if (s->bridge_ring.available_frames() >= target_fill_frames || prime_waits >= 10u) {
            primed = true;
            render_primed.store(1u, std::memory_order_release);
          } else {
            ++prime_waits;
            std::memset(dst_bytes, 0, static_cast<size_t>(to_write) * ren_block_align);
            rhr = ren_writer->ReleaseBuffer(to_write, AUDCLNT_BUFFERFLAGS_SILENT);
            if (FAILED(rhr)) {
              rt_error.store(static_cast<int32_t>(rhr), std::memory_order_release);
              break;
            }
            continue;
          }
        }

        /*
         * Lock-free pull-based resampling driven by bounded (+/-500 ppm) effective_ratio
         * published from the non-RT drift controller. Zero allocations, zero discarded frames,
         * and zero blocking device API calls in the RT render loop.
         */
        const double ratio = s->drift_controller.effective_ratio();
        const uint32_t produced =
            ren_resampler.pull_from_ring(s->bridge_ring, ratio, ren_resamp_buf.data(), to_write);
        if (produced < to_write) {
          se_audio_engine_report_xrun(s->engine);
        }

        se::convert_from_stereo_float32(ren_resamp_buf.data(), to_write, ren_ch, ren_fmt, dst_bytes);
        rhr = ren_writer->ReleaseBuffer(to_write, 0);
        if (FAILED(rhr)) {
          rt_error.store(static_cast<int32_t>(rhr), std::memory_order_release);
          break;
        }
      }

      if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
      if (ren_need_uninit) CoUninitialize();
    });
  }

  hr = cap_client->Start();
  if (SUCCEEDED(hr) && do_render) {
    hr = ren_client->Start();
  }

  if (SUCCEEDED(hr)) {
    s->state.store(SE_WIN_STATE_RUNNING, std::memory_order_release);

    const uint32_t cap_ch = cap_mix->nChannels;
    const uint32_t cap_block_align = cap_mix->nBlockAlign;

    DWORD cap_task_idx = 0;
    HANDLE cap_mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &cap_task_idx);

    while (s->stop_requested.load(std::memory_order_acquire) == 0u &&
           s->device_lost_flag.load(std::memory_order_acquire) == 0u &&
           rt_error.load(std::memory_order_acquire) == S_OK) {
      if (is_loopback) {
        /* Loopback produces no event callbacks during desktop silence; bounded short sleep */
        Sleep(5);
      } else {
        WaitForSingleObject(cap_event, 50);
      }

      UINT32 packet_frames = 0;
      HRESULT chr = cap_reader->GetNextPacketSize(&packet_frames);
      s->capture_getnext_calls.fetch_add(1u, std::memory_order_relaxed);
      s->capture_last_getnext_hr.store(static_cast<int32_t>(chr), std::memory_order_relaxed);
      if (FAILED(chr)) {
        rt_error.store(static_cast<int32_t>(chr), std::memory_order_release);
        break;
      }

      /* Strictly bounded packet drain per wake (zero unbounded retry loops in RT) */
      uint32_t packets_drained = 0u;
      while (packet_frames > 0u &&
             packets_drained < kMaxPacketsPerWake &&
             s->stop_requested.load(std::memory_order_acquire) == 0u &&
             s->device_lost_flag.load(std::memory_order_acquire) == 0u) {
        ++packets_drained;
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        chr = cap_reader->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
        s->capture_last_getbuffer_hr.store(static_cast<int32_t>(chr), std::memory_order_relaxed);
        if (FAILED(chr)) {
          rt_error.store(static_cast<int32_t>(chr), std::memory_order_release);
          break;
        }

        if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) {
          se_audio_engine_report_xrun(s->engine);
        }

        s->capture_packet_count.fetch_add(1u, std::memory_order_relaxed);
        s->capture_frames.fetch_add(frames, std::memory_order_relaxed);
        if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0) {
          s->capture_silent_packets.fetch_add(1u, std::memory_order_relaxed);
        }
        if (data == nullptr) {
          s->capture_null_data_packets.fetch_add(1u, std::memory_order_relaxed);
        }
        const bool is_silent = ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0) || (data == nullptr);

        /* Slice large packets into <= kMaxCapSubChunkFrames chunks (zero truncation on upsampling) */
        uint32_t offset = 0u;
        while (offset < frames) {
          const uint32_t sub = std::min<uint32_t>(frames - offset, kMaxCapSubChunkFrames);
          if (is_silent) {
            std::memset(cap_stereo_buf.data(), 0, static_cast<size_t>(sub) * 2u * sizeof(float));
          } else {
            const BYTE* sub_ptr = data + static_cast<size_t>(offset) * cap_block_align;
            se::convert_to_stereo_float32(sub_ptr, sub, cap_ch, cap_fmt, cap_stereo_buf.data());
          }
          if (!is_silent) {
            uint32_t nonzero_samples = 0u;
            uint32_t peak_abs_microunits = 0u;
            for (uint32_t sample_i = 0u; sample_i < sub * 2u; ++sample_i) {
              const float sample = cap_stereo_buf[sample_i];
              const float abs_sample = std::fabs(sample);
              if (sample != 0.0f) ++nonzero_samples;
              const uint32_t scaled = static_cast<uint32_t>(std::min<float>(
                  4294967.0f, abs_sample * 1000000.0f));
              peak_abs_microunits = std::max(peak_abs_microunits, scaled);
            }
            s->capture_nonzero_samples.fetch_add(nonzero_samples, std::memory_order_relaxed);
            uint32_t previous = s->capture_peak_abs_microunits.load(std::memory_order_relaxed);
            while (peak_abs_microunits > previous &&
                   !s->capture_peak_abs_microunits.compare_exchange_weak(
                       previous, peak_abs_microunits, std::memory_order_relaxed,
                       std::memory_order_relaxed)) {}
          }

          const float* eng_in = cap_stereo_buf.data();
          uint32_t eng_frames = sub;
          if (!cap_resampler.is_passthrough()) {
            eng_frames = cap_resampler.process(cap_stereo_buf.data(), sub,
                                               cap_resampled_buf.data(), kMaxScratchFrames);
            eng_in = cap_resampled_buf.data();
          }

          if (eng_frames > 0u) {
            uint32_t dsp_in_nonzero = 0u;
            uint32_t dsp_in_peak = 0u;
            for (uint32_t sample_i = 0u; sample_i < eng_frames * 2u; ++sample_i) {
              const float sample = eng_in[sample_i];
              const float abs_sample = std::fabs(sample);
              if (sample != 0.0f) ++dsp_in_nonzero;
              const uint32_t scaled = static_cast<uint32_t>(std::min<float>(
                  4294967.0f, abs_sample * 1000000.0f));
              dsp_in_peak = std::max(dsp_in_peak, scaled);
            }
            s->dsp_input_nonzero_samples.fetch_add(dsp_in_nonzero, std::memory_order_relaxed);
            uint32_t old_in_peak = s->dsp_input_peak_abs_microunits.load(std::memory_order_relaxed);
            while (dsp_in_peak > old_in_peak &&
                   !s->dsp_input_peak_abs_microunits.compare_exchange_weak(
                       old_in_peak, dsp_in_peak, std::memory_order_relaxed,
                       std::memory_order_relaxed)) {}

            s->dsp_process_block_calls.fetch_add(1u, std::memory_order_relaxed);
            se_audio_engine_process_block(s->engine, eng_in, dsp_out_buf.data(), eng_frames);

            uint32_t dsp_out_nonzero = 0u;
            uint32_t dsp_out_peak = 0u;
            for (uint32_t sample_i = 0u; sample_i < eng_frames * 2u; ++sample_i) {
              const float sample = dsp_out_buf[sample_i];
              const float abs_sample = std::fabs(sample);
              if (sample != 0.0f) ++dsp_out_nonzero;
              const uint32_t scaled = static_cast<uint32_t>(std::min<float>(
                  4294967.0f, abs_sample * 1000000.0f));
              dsp_out_peak = std::max(dsp_out_peak, scaled);
            }
            s->dsp_output_nonzero_samples.fetch_add(dsp_out_nonzero, std::memory_order_relaxed);
            uint32_t old_out_peak = s->dsp_output_peak_abs_microunits.load(std::memory_order_relaxed);
            while (dsp_out_peak > old_out_peak &&
                   !s->dsp_output_peak_abs_microunits.compare_exchange_weak(
                       old_out_peak, dsp_out_peak, std::memory_order_relaxed,
                       std::memory_order_relaxed)) {}

            if (do_render) {
              const uint32_t dropped =
                  s->bridge_ring.push_interleaved(dsp_out_buf.data(), eng_frames);
              if (dropped > 0u) {
                se_audio_engine_report_xrun(s->engine);
              }
            }
          }
          offset += sub;
        }

        chr = cap_reader->ReleaseBuffer(frames);
        s->capture_last_releasebuffer_hr.store(static_cast<int32_t>(chr), std::memory_order_relaxed);
        if (FAILED(chr)) {
          rt_error.store(static_cast<int32_t>(chr), std::memory_order_release);
          break;
        }

        chr = cap_reader->GetNextPacketSize(&packet_frames);
        s->capture_getnext_calls.fetch_add(1u, std::memory_order_relaxed);
        s->capture_last_getnext_hr.store(static_cast<int32_t>(chr), std::memory_order_relaxed);
        if (FAILED(chr)) {
          rt_error.store(static_cast<int32_t>(chr), std::memory_order_release);
          break;
        }
      }
    }

    /*
     * Wait-free RT disconnect / stop signal: notify the recording worker thread
     * atomically so it drains all remaining committed frames and finalizes WAV +
     * .meta.json off the RT thread (ZERO locks, ZERO file I/O in RT).
     */
    const bool lost_or_err =
        (s->device_lost_flag.load(std::memory_order_acquire) != 0u) ||
        (rt_error.load(std::memory_order_acquire) != S_OK);
    se_recorder_signal_interrupted_rt(
        s->engine,
        lost_or_err ? SE_REC_INTERRUPT_DEVICE_LOST : SE_REC_INTERRUPT_STREAM_STOPPED);

    if (cap_mmcss) AvRevertMmThreadCharacteristics(cap_mmcss);
    cap_client->Stop();
    if (do_render) ren_client->Stop();
  }

  /* Ensure render & drift-control threads exit cleanly */
  epoch_done.store(1u, std::memory_order_release);
  const int32_t final_rt_hr = rt_error.load(std::memory_order_acquire);
  if (render_thread.joinable()) {
    if (ren_event) SetEvent(ren_event);
    render_thread.join();
  }
  if (drift_control_thread.joinable()) {
    drift_control_thread.join();
  }

  if (cap_mix) CoTaskMemFree(cap_mix);
  if (ren_mix) CoTaskMemFree(ren_mix);
  if (cap_event) CloseHandle(cap_event);
  if (ren_event) CloseHandle(ren_event);
  enumerator->UnregisterEndpointNotificationCallback(watcher);
  watcher->Release();
  if (need_uninit) CoUninitialize();

  if (s->stop_requested.load(std::memory_order_acquire) != 0u) return S_OK;
  if (s->device_lost_flag.load(std::memory_order_acquire) != 0u) {
    return AUDCLNT_E_DEVICE_INVALIDATED;
  }
  return FAILED(hr) ? hr : static_cast<HRESULT>(final_rt_hr);
}

/* Non-RT supervisor thread with bounded device-loss recovery (max 3 attempts) */
void supervisor_loop(WasapiSession* s) {
  s->recovery_attempts.store(0u, std::memory_order_relaxed);

  for (;;) {
    s->device_lost_flag.store(0u, std::memory_order_release);
    HRESULT hr = run_single_wasapi_epoch(s);
    s->last_hr.store(static_cast<int32_t>(hr), std::memory_order_release);

    if (s->stop_requested.load(std::memory_order_acquire) != 0u) {
      s->state.store(SE_WIN_STATE_IDLE, std::memory_order_release);
      return;
    }

    /* Cleanly finalize any active Phase 4 recording on device disconnect */
    se_recorder_stop(s->engine, "audio_device_disconnected");

    const bool is_device_loss = (hr == AUDCLNT_E_DEVICE_INVALIDATED ||
                                 hr == AUDCLNT_E_SERVICE_NOT_RUNNING ||
                                 s->device_lost_flag.load(std::memory_order_acquire) != 0u);
    const uint32_t attempt = s->recovery_attempts.load(std::memory_order_relaxed);
    if (!is_device_loss || attempt >= s->max_recovery_attempts) {
      s->state.store(is_device_loss ? SE_WIN_STATE_DEVICE_LOST : SE_WIN_STATE_ERROR,
                     std::memory_order_release);
      return;
    }

    s->recovery_attempts.store(attempt + 1u, std::memory_order_relaxed);
    s->state.store(SE_WIN_STATE_RECOVERING, std::memory_order_release);

    /* Bounded 500 ms backoff before retry (interruptible by stop_requested) */
    for (int i = 0; i < 10; ++i) {
      if (s->stop_requested.load(std::memory_order_acquire) != 0u) {
        s->state.store(SE_WIN_STATE_IDLE, std::memory_order_release);
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
  }
}

}  // namespace

extern "C" {

SE_API int32_t se_win_enumerate_devices(uint32_t capture_flow,
                                        SeWinDeviceInfo* out_list,
                                        uint32_t max_count,
                                        uint32_t* out_count) {
  if (!out_count) return SE_ERR_INVALID_ARG;
  *out_count = 0;

  HRESULT hr_co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool need_uninit = SUCCEEDED(hr_co);

  ComPtr<IMMDeviceEnumerator> enumerator;
  HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void**>(enumerator.GetAddressOf()));
  if (FAILED(hr)) {
    if (need_uninit) CoUninitialize();
    return SE_ERR_INTERNAL;
  }

  /* Read current default ID (read-only; NEVER modified) */
  std::wstring default_id;
  ComPtr<IMMDevice> def_dev;
  if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(capture_flow ? eCapture : eRender,
                                                    eConsole, def_dev.GetAddressOf())) &&
      def_dev) {
    LPWSTR raw_def = nullptr;
    if (SUCCEEDED(def_dev->GetId(&raw_def)) && raw_def) {
      default_id = raw_def;
      CoTaskMemFree(raw_def);
    }
  }

  ComPtr<IMMDeviceCollection> collection;
  hr = enumerator->EnumAudioEndpoints(capture_flow ? eCapture : eRender,
                                      DEVICE_STATE_ACTIVE, &collection);
  if (FAILED(hr)) {
    if (need_uninit) CoUninitialize();
    return SE_ERR_INTERNAL;
  }

  UINT total = 0;
  collection->GetCount(&total);
  uint32_t written = 0;

  for (UINT i = 0; i < total && written < max_count; ++i) {
    ComPtr<IMMDevice> dev;
    if (FAILED(collection->Item(i, &dev))) continue;

    SeWinDeviceInfo info{};
    info.is_capture = capture_flow ? 1u : 0u;

    LPWSTR raw_id = nullptr;
    if (SUCCEEDED(dev->GetId(&raw_id)) && raw_id) {
      if (!default_id.empty() && default_id == raw_id) info.is_default = 1u;
      wide_to_utf8(raw_id, info.id_utf8, sizeof(info.id_utf8));
      CoTaskMemFree(raw_id);
    }

    ComPtr<IPropertyStore> store;
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &store))) {
      PROPVARIANT pv;
      PropVariantInit(&pv);
      if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &pv)) &&
          pv.vt == VT_LPWSTR && pv.pwszVal) {
        wide_to_utf8(pv.pwszVal, info.name_utf8, sizeof(info.name_utf8));
      }
      PropVariantClear(&pv);
    }

    ComPtr<IAudioClient3> client3;
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr,
                                reinterpret_cast<void**>(client3.GetAddressOf())))) {
      WAVEFORMATEX* mix = nullptr;
      if (SUCCEEDED(client3->GetMixFormat(&mix)) && mix) {
        info.sample_rate_hz = mix->nSamplesPerSec;
        info.channels = mix->nChannels;
        UINT32 def_p = 0, fund_p = 0, min_p = 0, max_p = 0;
        if (SUCCEEDED(client3->GetSharedModeEnginePeriod(mix, &def_p, &fund_p, &min_p, &max_p))) {
          info.supports_v3_period = 1u;
          info.min_period_frames = min_p;
          info.default_period_frames = def_p;
        }
        CoTaskMemFree(mix);
      }
    }

    if (out_list) out_list[written] = info;
    ++written;
  }

  *out_count = written;
  if (need_uninit) CoUninitialize();
  return SE_OK;
}

SE_API int32_t se_win_stream_start(SeAudioEngine* engine, const SeWinStreamConfig* cfg) {
  if (!engine || !cfg) return SE_ERR_INVALID_ARG;

  const bool virtual_bridge = (cfg->route_mode == SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED);
  if (virtual_bridge && (cfg->whole_computer_consent != 1u ||
                         !cfg->input_device_id || cfg->input_device_id[0] == '\0' ||
                         !cfg->output_device_id || cfg->output_device_id[0] == '\0')) {
    return SE_ERR_INVALID_STATE;
  }
  if (cfg->route_mode != SE_ROUTE_MIC_MONITOR &&
      cfg->route_mode != SE_ROUTE_LOOPBACK_CAPTURE_ONLY && !virtual_bridge) {
    return SE_ERR_INVALID_ARG;
  }

  std::lock_guard<std::mutex> lock(g_session.control_mutex);
  g_session.stop_and_join();

  g_session.engine = engine;
  g_session.route_mode = cfg->route_mode;
  g_session.engine_sample_rate_hz =
      (cfg->engine_sample_rate_hz >= 8000u && cfg->engine_sample_rate_hz <= 192000u)
          ? cfg->engine_sample_rate_hz
          : 48000u;
  /* Enforce structurally zero render/replay path on loopback capture */
  g_session.enable_playback = virtual_bridge ||
      ((cfg->route_mode == SE_ROUTE_MIC_MONITOR) && (cfg->enable_playback != 0u));
  g_session.whole_computer_consent = virtual_bridge && (cfg->whole_computer_consent == 1u);
  g_session.max_recovery_attempts = std::min<uint32_t>(3u, cfg->max_recovery_attempts);
  g_session.input_id = utf8_to_wide(cfg->input_device_id);
  g_session.output_id = g_session.enable_playback ? utf8_to_wide(cfg->output_device_id)
                                                  : std::wstring();
  if (virtual_bridge && (g_session.input_id.empty() || g_session.output_id.empty() ||
                         g_session.input_id == g_session.output_id)) {
    g_session.whole_computer_consent = false;
    return SE_ERR_INVALID_ARG;
  }
  g_session.stop_requested.store(0u, std::memory_order_release);
  g_session.state.store(SE_WIN_STATE_STARTING, std::memory_order_release);
  g_session.last_hr.store(S_OK, std::memory_order_release);
  g_session.capture_getnext_calls.store(0u, std::memory_order_relaxed);
  g_session.capture_packet_count.store(0u, std::memory_order_relaxed);
  g_session.capture_frames.store(0u, std::memory_order_relaxed);
  g_session.capture_silent_packets.store(0u, std::memory_order_relaxed);
  g_session.capture_null_data_packets.store(0u, std::memory_order_relaxed);
  g_session.capture_nonzero_samples.store(0u, std::memory_order_relaxed);
  g_session.capture_peak_abs_microunits.store(0u, std::memory_order_relaxed);
  g_session.capture_last_getnext_hr.store(S_OK, std::memory_order_relaxed);
  g_session.capture_last_getbuffer_hr.store(S_OK, std::memory_order_relaxed);
  g_session.capture_last_releasebuffer_hr.store(S_OK, std::memory_order_relaxed);
  g_session.capture_getmixformat_hr.store(S_OK, std::memory_order_relaxed);
  g_session.capture_format_channels.store(0u, std::memory_order_relaxed);
  g_session.capture_format_bits.store(0u, std::memory_order_relaxed);
  g_session.capture_format_block_align.store(0u, std::memory_order_relaxed);
  g_session.capture_format_tag.store(0u, std::memory_order_relaxed);
  g_session.capture_format_subtype.store(0u, std::memory_order_relaxed);
  g_session.dsp_process_block_calls.store(0u, std::memory_order_relaxed);
  g_session.dsp_input_nonzero_samples.store(0u, std::memory_order_relaxed);
  g_session.dsp_input_peak_abs_microunits.store(0u, std::memory_order_relaxed);
  g_session.dsp_output_nonzero_samples.store(0u, std::memory_order_relaxed);
  g_session.dsp_output_peak_abs_microunits.store(0u, std::memory_order_relaxed);
  g_session.bridge_ring.reset();

  g_session.supervisor_thread = std::thread(supervisor_loop, &g_session);
  return SE_OK;
}

SE_API int32_t se_win_stream_stop(void) {
  std::lock_guard<std::mutex> lock(g_session.control_mutex);
  g_session.stop_and_join();
  return SE_OK;
}

SE_API int32_t se_win_stream_get_stats(SeWinStreamStats* out_stats) {
  if (!out_stats) return SE_ERR_INVALID_ARG;
  out_stats->state = g_session.state.load(std::memory_order_acquire);
  out_stats->active_route_mode = g_session.route_mode;
  out_stats->capture_sample_rate_hz = g_session.capture_sr.load(std::memory_order_relaxed);
  out_stats->render_sample_rate_hz = g_session.render_sr.load(std::memory_order_relaxed);
  out_stats->capture_period_frames = g_session.capture_period.load(std::memory_order_relaxed);
  out_stats->render_period_frames = g_session.render_period.load(std::memory_order_relaxed);
  out_stats->capture_used_v3 = g_session.capture_v3.load(std::memory_order_relaxed);
  out_stats->render_used_v3 = g_session.render_v3.load(std::memory_order_relaxed);
  out_stats->queue_overruns = g_session.bridge_ring.overrun_events();
  out_stats->dropped_capture_frames = g_session.bridge_ring.dropped_frames();
  out_stats->queue_underruns = g_session.bridge_ring.underrun_events();
  out_stats->underrun_frames = g_session.bridge_ring.underrun_frames();
  out_stats->ring_fill_frames = g_session.bridge_ring.available_frames();
  out_stats->ring_target_frames = static_cast<uint32_t>(g_session.drift_controller.target_fill_frames());
  out_stats->ring_capacity_frames = g_session.bridge_ring.capacity_frames();
  out_stats->recovery_attempts = g_session.recovery_attempts.load(std::memory_order_relaxed);
  out_stats->drift_applied_ppm = g_session.drift_controller.applied_ppm();
  out_stats->last_hresult = g_session.last_hr.load(std::memory_order_acquire);
  out_stats->capture_getnext_calls = g_session.capture_getnext_calls.load(std::memory_order_relaxed);
  out_stats->capture_packet_count = g_session.capture_packet_count.load(std::memory_order_relaxed);
  out_stats->capture_frames = g_session.capture_frames.load(std::memory_order_relaxed);
  out_stats->capture_silent_packets = g_session.capture_silent_packets.load(std::memory_order_relaxed);
  out_stats->capture_null_data_packets = g_session.capture_null_data_packets.load(std::memory_order_relaxed);
  out_stats->capture_nonzero_samples = g_session.capture_nonzero_samples.load(std::memory_order_relaxed);
  out_stats->capture_peak_abs_microunits = g_session.capture_peak_abs_microunits.load(std::memory_order_relaxed);
  out_stats->capture_last_getnext_hresult = g_session.capture_last_getnext_hr.load(std::memory_order_relaxed);
  out_stats->capture_last_getbuffer_hresult = g_session.capture_last_getbuffer_hr.load(std::memory_order_relaxed);
  out_stats->capture_last_releasebuffer_hresult = g_session.capture_last_releasebuffer_hr.load(std::memory_order_relaxed);
  out_stats->capture_getmixformat_hresult = g_session.capture_getmixformat_hr.load(std::memory_order_relaxed);
  out_stats->capture_format_channels = g_session.capture_format_channels.load(std::memory_order_relaxed);
  out_stats->capture_format_bits = g_session.capture_format_bits.load(std::memory_order_relaxed);
  out_stats->capture_format_block_align = g_session.capture_format_block_align.load(std::memory_order_relaxed);
  out_stats->capture_format_tag = g_session.capture_format_tag.load(std::memory_order_relaxed);
  out_stats->capture_format_subtype = g_session.capture_format_subtype.load(std::memory_order_relaxed);
  out_stats->dsp_process_block_calls = g_session.dsp_process_block_calls.load(std::memory_order_relaxed);
  out_stats->dsp_input_nonzero_samples = g_session.dsp_input_nonzero_samples.load(std::memory_order_relaxed);
  out_stats->dsp_input_peak_abs_microunits = g_session.dsp_input_peak_abs_microunits.load(std::memory_order_relaxed);
  out_stats->dsp_output_nonzero_samples = g_session.dsp_output_nonzero_samples.load(std::memory_order_relaxed);
  out_stats->dsp_output_peak_abs_microunits = g_session.dsp_output_peak_abs_microunits.load(std::memory_order_relaxed);
  SeMeterFrame meter{};
  if (g_session.engine && se_audio_engine_read_meters(g_session.engine, &meter) == SE_OK) {
    out_stats->meter_sequence = meter.sequence;
    out_stats->meter_input_peak_dbfs = std::max(meter.input_peak_dbfs_l, meter.input_peak_dbfs_r);
    out_stats->meter_output_peak_dbfs = std::max(meter.output_peak_dbfs_l, meter.output_peak_dbfs_r);
  } else {
    out_stats->meter_sequence = 0u;
    out_stats->meter_input_peak_dbfs = -120.0f;
    out_stats->meter_output_peak_dbfs = -120.0f;
  }
  return SE_OK;
}

SE_API int32_t se_win_is_phase5_virtual_route_enabled(void) {
  return 1; /* Explicit per-session consent remains mandatory. */
}

}  // extern "C"

#endif  // _WIN32
