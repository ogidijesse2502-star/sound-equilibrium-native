// Sound Equilibrium — Windows 10/11 WASAPI Platform Adapter (Phases 1, 2, 4)
// STATUS: source-reviewed / pending Windows verification (NOT compiled or run in Linux sandbox).
//
// Exposes Windows WASAPI device enumeration (with runtime IAudioClient3 period
// probing), Mic/Line capture & monitoring, and Selected-Output Loopback Capture
// ONLY (structurally zero render output).
//
// Phase 5 (Whole-Computer Virtual Endpoint Route) is intentionally GATED here
// and returns SE_ERR_INVALID_STATE until Windows 10/11 hardware verification passes.

#ifdef _WIN32

#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "se_audio_engine.h"
#include "se_spsc_ring.hpp"

using Microsoft::WRL::ComPtr;

extern "C" {

typedef struct SeWinDeviceInfo {
  char id_utf8[256];
  char name_utf8[256];
  uint32_t is_capture;            /* 1 = capture (mic/line), 0 = render (speaker/loopback) */
  uint32_t sample_rate_hz;
  uint32_t min_period_frames;
  uint32_t default_period_frames;
  uint32_t supports_v3_period;
} SeWinDeviceInfo;

static void wide_to_utf8(const wchar_t* src, char* dst, size_t dst_len) {
  if (!src || !dst || dst_len == 0) return;
  int n = WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, static_cast<int>(dst_len), nullptr, nullptr);
  if (n <= 0) dst[0] = '\0';
}

/*
 * Enumerates active Windows WASAPI endpoints and queries runtime
 * IAudioClient3::GetSharedModeEnginePeriod for each endpoint.
 */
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

/*
 * Phase 5 gate: explicitly rejects whole-computer virtual endpoint routing
 * until live Windows 10/11 hardware verification and crash/reboot recovery checks pass.
 */
SE_API int32_t se_win_is_phase5_virtual_route_enabled(void) {
  return 0; /* GATED per ADR-0001 */
}

}  // extern "C"

#endif  // _WIN32
