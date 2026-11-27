// Sound Equilibrium — Phase 0 Isolated Windows 10/11 WASAPI Route Prototype
// STATUS: source-reviewed / pending Windows verification (NOT compiled or executed in Linux sandbox).
//
// Proves two strictly separated Windows routes:
//   1. --list          : Enumerates active Capture & Render endpoints and queries runtime
//                        IAudioClient3::GetSharedModeEnginePeriod (default/fundamental/min/max)
//                        plus IAudioClient::GetDevicePeriod.
//   2. --mode bridge   : Selected Capture (mic or Virtual Cable capture side)
//                        -> lock-free SPSC ring -> se_engine_process_block()
//                        -> Selected Physical Render (runtime-queried IAudioClient3 shared period
//                           with fallback to default shared-mode period).
//   3. --mode loopback : Selected Render Endpoint opened with AUDCLNT_STREAMFLAGS_LOOPBACK
//                        for capture/metering ONLY (structurally zero render output).
//
// Does NOT modify Windows default audio devices.
// Build & run on Windows 10/11 (Visual Studio Desktop C++ workload + CMake).

#ifndef _WIN32
#error "wasapi_route_prototype.cpp requires Windows 10/11 SDK (WASAPI)."
#endif

#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "se_engine.h"

using Microsoft::WRL::ComPtr;

namespace {

std::atomic<bool> g_stop_requested{false};

void handle_sigint(int) {
  g_stop_requested.store(true, std::memory_order_release);
}

/* Lock-free Single-Producer Single-Consumer float sample ring buffer. */
class SpscRingBuffer {
 public:
  explicit SpscRingBuffer(size_t capacity_samples)
      : mask_(next_pow2(capacity_samples) - 1),
        buffer_(mask_ + 1, 0.0f) {}

  size_t available_read() const {
    const size_t w = write_idx_.load(std::memory_order_acquire);
    const size_t r = read_idx_.load(std::memory_order_relaxed);
    return w - r;
  }

  size_t available_write() const {
    return (mask_ + 1) - available_read();
  }

  size_t push(const float* src, size_t count) {
    const size_t avail = available_write();
    const size_t to_write = (count < avail) ? count : avail;
    size_t w = write_idx_.load(std::memory_order_relaxed);
    for (size_t i = 0; i < to_write; ++i) {
      buffer_[(w + i) & mask_] = src[i];
    }
    write_idx_.store(w + to_write, std::memory_order_release);
    return to_write;
  }

  size_t pop(float* dst, size_t count) {
    const size_t avail = available_read();
    const size_t to_read = (count < avail) ? count : avail;
    size_t r = read_idx_.load(std::memory_order_relaxed);
    for (size_t i = 0; i < to_read; ++i) {
      dst[i] = buffer_[(r + i) & mask_] ;
    }
    read_idx_.store(r + to_read, std::memory_order_release);
    return to_read;
  }

 private:
  static size_t next_pow2(size_t n) {
    size_t p = 1;
    while (p < n) p <<= 1;
    return p;
  }

  const size_t mask_;
  std::vector<float> buffer_;
  std::atomic<size_t> write_idx_{0};
  std::atomic<size_t> read_idx_{0};
};

struct EndpointInfo {
  std::wstring id;
  std::wstring name;
};

struct SharedPeriodQuery {
  bool queried_v3 = false;
  uint32_t sample_rate_hz = 0;
  uint16_t channels = 0;
  UINT32 default_frames = 0;
  UINT32 fundamental_frames = 0;
  UINT32 min_frames = 0;
  UINT32 max_frames = 0;
  REFERENCE_TIME legacy_default_hns = 0;
  REFERENCE_TIME legacy_min_hns = 0;
};

std::wstring get_endpoint_name(IMMDevice* dev) {
  ComPtr<IPropertyStore> store;
  if (FAILED(dev->OpenPropertyStore(STGM_READ, &store))) {
    return L"(Unknown device)";
  }
  PROPVARIANT pv;
  PropVariantInit(&pv);
  std::wstring result = L"(Unnamed device)";
  if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &pv)) &&
      pv.vt == VT_LPWSTR && pv.pwszVal) {
    result = pv.pwszVal;
  }
  PropVariantClear(&pv);
  return result;
}

std::vector<EndpointInfo> enumerate_endpoints(IMMDeviceEnumerator* enumerator, EDataFlow flow) {
  std::vector<EndpointInfo> out;
  ComPtr<IMMDeviceCollection> collection;
  if (FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection))) {
    return out;
  }
  UINT count = 0;
  collection->GetCount(&count);
  for (UINT i = 0; i < count; ++i) {
    ComPtr<IMMDevice> dev;
    if (SUCCEEDED(collection->Item(i, &dev))) {
      LPWSTR raw_id = nullptr;
      if (SUCCEEDED(dev->GetId(&raw_id))) {
        EndpointInfo info;
        info.id = raw_id;
        info.name = get_endpoint_name(dev.Get());
        out.push_back(std::move(info));
        CoTaskMemFree(raw_id);
      }
    }
  }
  return out;
}

SharedPeriodQuery query_endpoint_periods(IMMDevice* dev) {
  SharedPeriodQuery q{};
  ComPtr<IAudioClient3> client3;
  if (FAILED(dev->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr,
                           reinterpret_cast<void**>(client3.GetAddressOf())))) {
    return q;
  }

  client3->GetDevicePeriod(&q.legacy_default_hns, &q.legacy_min_hns);

  WAVEFORMATEX* mix_fmt = nullptr;
  if (SUCCEEDED(client3->GetMixFormat(&mix_fmt)) && mix_fmt != nullptr) {
    q.sample_rate_hz = mix_fmt->nSamplesPerSec;
    q.channels = mix_fmt->nChannels;
    HRESULT hr = client3->GetSharedModeEnginePeriod(
        mix_fmt, &q.default_frames, &q.fundamental_frames, &q.min_frames, &q.max_frames);
    if (SUCCEEDED(hr) && q.min_frames > 0) {
      q.queried_v3 = true;
    }
    CoTaskMemFree(mix_fmt);
  }
  return q;
}

void print_period_query(const SharedPeriodQuery& q) {
  if (q.queried_v3 && q.sample_rate_hz > 0) {
    const double sr = static_cast<double>(q.sample_rate_hz);
    std::printf(
        "      mix=%u Hz %u ch | IAudioClient3 periods (frames/ms): "
        "min=%u (%.2f ms), fund=%u (%.2f ms), def=%u (%.2f ms), max=%u (%.2f ms)\n",
        q.sample_rate_hz, q.channels,
        q.min_frames, 1000.0 * q.min_frames / sr,
        q.fundamental_frames, 1000.0 * q.fundamental_frames / sr,
        q.default_frames, 1000.0 * q.default_frames / sr,
        q.max_frames, 1000.0 * q.max_frames / sr);
  } else {
    std::printf(
        "      IAudioClient3 shared-period query unavailable; legacy GetDevicePeriod: "
        "def=%.2f ms, min=%.2f ms\n",
        static_cast<double>(q.legacy_default_hns) / 10000.0,
        static_cast<double>(q.legacy_min_hns) / 10000.0);
  }
}

WAVEFORMATEXTENSIBLE make_float32_format(uint32_t sample_rate, uint16_t channels) {
  WAVEFORMATEXTENSIBLE wf{};
  wf.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
  wf.Format.nChannels = channels;
  wf.Format.nSamplesPerSec = sample_rate;
  wf.Format.wBitsPerSample = 32;
  wf.Format.nBlockAlign = channels * 4;
  wf.Format.nAvgBytesPerSec = sample_rate * wf.Format.nBlockAlign;
  wf.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
  wf.Samples.wValidBitsPerSample = 32;
  wf.dwChannelMask = (channels == 1) ? SPEAKER_FRONT_CENTER : (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT);
  wf.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
  return wf;
}

HRESULT init_runtime_queried_shared_stream(
    IMMDevice* device,
    const WAVEFORMATEX* fmt,
    DWORD extra_flags,
    ComPtr<IAudioClient3>& out_client,
    HANDLE event_handle,
    SharedPeriodQuery& out_query,
    UINT32& out_selected_period_frames,
    bool& out_used_v3_low_latency) {
  out_used_v3_low_latency = false;
  out_selected_period_frames = 0;

  HRESULT hr = device->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr,
                                reinterpret_cast<void**>(out_client.GetAddressOf()));
  if (FAILED(hr)) return hr;

  out_client->GetDevicePeriod(&out_query.legacy_default_hns, &out_query.legacy_min_hns);
  out_query.sample_rate_hz = fmt->nSamplesPerSec;
  out_query.channels = fmt->nChannels;

  DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY |
                extra_flags;

  /* Query driver-supported shared-mode periods at runtime before initializing. */
  if ((extra_flags & AUDCLNT_STREAMFLAGS_LOOPBACK) == 0) {
    hr = out_client->GetSharedModeEnginePeriod(
        fmt,
        &out_query.default_frames,
        &out_query.fundamental_frames,
        &out_query.min_frames,
        &out_query.max_frames);
    if (SUCCEEDED(hr) && out_query.min_frames > 0) {
      out_query.queried_v3 = true;
      hr = out_client->InitializeSharedAudioStream(flags, out_query.min_frames, fmt, nullptr);
      if (SUCCEEDED(hr)) {
        out_selected_period_frames = out_query.min_frames;
        out_used_v3_low_latency = (out_query.min_frames < out_query.default_frames);
        return out_client->SetEventHandle(event_handle);
      }
    }
  }

  /* Fallback: standard shared mode using driver's reported default period. */
  REFERENCE_TIME def_period = out_query.legacy_default_hns;
  if (def_period <= 0) def_period = 100000; /* 10 ms in 100-ns units */

  hr = out_client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, def_period, 0, fmt, nullptr);
  if (FAILED(hr)) return hr;

  out_selected_period_frames =
      static_cast<UINT32>((fmt->nSamplesPerSec * def_period) / 10000000LL);
  return out_client->SetEventHandle(event_handle);
}

void print_devices(IMMDeviceEnumerator* enumerator) {
  auto caps = enumerate_endpoints(enumerator, eCapture);
  auto rens = enumerate_endpoints(enumerator, eRender);

  std::wcout << L"\n=== Active Capture Endpoints (Mic / Line / Virtual Cable Capture Side) ===\n";
  for (size_t i = 0; i < caps.size(); ++i) {
    std::wcout << L"  [" << i << L"] " << caps[i].name << L"\n";
    ComPtr<IMMDevice> dev;
    if (SUCCEEDED(enumerator->GetDevice(caps[i].id.c_str(), &dev))) {
      print_period_query(query_endpoint_periods(dev.Get()));
    }
  }

  std::wcout << L"\n=== Active Render Endpoints (Speakers / Headphones / Virtual Cable Playback Side) ===\n";
  for (size_t i = 0; i < rens.size(); ++i) {
    std::wcout << L"  [" << i << L"] " << rens[i].name << L"\n";
    ComPtr<IMMDevice> dev;
    if (SUCCEEDED(enumerator->GetDevice(rens[i].id.c_str(), &dev))) {
      print_period_query(query_endpoint_periods(dev.Get()));
    }
  }
  std::wcout << L"\n";
}

int run_loopback_capture_only(IMMDeviceEnumerator* enumerator, size_t out_index, int duration_sec) {
  auto rens = enumerate_endpoints(enumerator, eRender);
  if (out_index >= rens.size()) {
    std::cerr << "Invalid --out-index.\n";
    return 1;
  }

  std::wcout << L"[LOOPBACK CAPTURE ONLY] Endpoint: " << rens[out_index].name << L"\n";
  std::wcout << L"NOTE: Loopback mode intentionally opens NO render stream (capture/meter only).\n";

  ComPtr<IMMDevice> dev;
  if (FAILED(enumerator->GetDevice(rens[out_index].id.c_str(), &dev))) {
    std::cerr << "Failed to open selected render endpoint.\n";
    return 1;
  }

  const uint32_t sr = 48000;
  const uint16_t ch = 2;
  auto fmt = make_float32_format(sr, ch);

  ComPtr<IAudioClient3> client;
  HRESULT hr = dev->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr,
                             reinterpret_cast<void**>(client.GetAddressOf()));
  if (FAILED(hr)) return 1;

  DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK |
                AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
  hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 200000 /* 20 ms */, 0,
                          reinterpret_cast<const WAVEFORMATEX*>(&fmt), nullptr);
  if (FAILED(hr)) {
    std::cerr << "Loopback IAudioClient::Initialize failed: 0x" << std::hex << hr << "\n";
    return 1;
  }

  ComPtr<IAudioCaptureClient> cap;
  if (FAILED(client->GetService(__uuidof(IAudioCaptureClient),
                                reinterpret_cast<void**>(cap.GetAddressOf())))) {
    return 1;
  }

  SeEngine* engine = se_engine_create(sr, ch, 480);
  SeControlParams params{};
  se_engine_default_params(&params);
  params.bypass = 1; /* Observe raw loopback level without altering anything */
  se_engine_set_params(engine, &params);

  client->Start();
  auto start_tp = std::chrono::steady_clock::now();
  auto last_print = start_tp;
  std::vector<float> dummy_out(4096 * ch, 0.0f);

  while (!g_stop_requested.load(std::memory_order_acquire)) {
    auto now = std::chrono::steady_clock::now();
    if (duration_sec > 0 &&
        std::chrono::duration_cast<std::chrono::seconds>(now - start_tp).count() >= duration_sec) {
      break;
    }

    UINT32 packet_frames = 0;
    hr = cap->GetNextPacketSize(&packet_frames);
    if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
      std::cerr << "[DEVICE LOSS] Loopback endpoint invalidated — stopping cleanly.\n";
      break;
    }
    while (packet_frames > 0) {
      BYTE* data = nullptr;
      UINT32 num_frames = 0;
      DWORD buf_flags = 0;
      hr = cap->GetBuffer(&data, &num_frames, &buf_flags, nullptr, nullptr);
      if (FAILED(hr)) break;
      if ((buf_flags & AUDCLNT_BUFFERFLAGS_SILENT) == 0 && data && num_frames > 0) {
        if (dummy_out.size() < num_frames * ch) dummy_out.resize(num_frames * ch);
        se_engine_process_block(engine, reinterpret_cast<const float*>(data), dummy_out.data(), num_frames);
      }
      cap->ReleaseBuffer(num_frames);
      if (FAILED(cap->GetNextPacketSize(&packet_frames))) break;
    }

    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_print).count() >= 500) {
      SeMeterSnapshot m{};
      se_engine_read_meters(engine, &m);
      std::printf("Loopback | frames=%llu | in_peak=(%.1f, %.1f) dBFS | rms=%.1f dBFS\n",
                  static_cast<unsigned long long>(m.frames_processed),
                  m.input_peak_dbfs_l, m.input_peak_dbfs_r, m.input_rms_dbfs);
      last_print = now;
    }
    Sleep(5);
  }

  client->Stop();
  se_engine_destroy(engine);
  return 0;
}

int run_bridge(IMMDeviceEnumerator* enumerator, size_t in_index, size_t out_index, bool bypass, int duration_sec) {
  auto caps = enumerate_endpoints(enumerator, eCapture);
  auto rens = enumerate_endpoints(enumerator, eRender);
  if (in_index >= caps.size() || out_index >= rens.size()) {
    std::cerr << "Invalid --in-index or --out-index.\n";
    return 1;
  }

  std::wcout << L"[BRIDGE ROUTE]\n"
             << L"  Capture -> " << caps[in_index].name << L"\n"
             << L"  Render  -> " << rens[out_index].name << L"\n"
             << L"  Bypass  -> " << (bypass ? L"ON (unity dry)" : L"OFF (active DSP)") << L"\n";

  ComPtr<IMMDevice> cap_dev, ren_dev;
  if (FAILED(enumerator->GetDevice(caps[in_index].id.c_str(), &cap_dev)) ||
      FAILED(enumerator->GetDevice(rens[out_index].id.c_str(), &ren_dev))) {
    std::cerr << "Failed to acquire selected endpoints.\n";
    return 1;
  }

  const uint32_t sr = 48000;
  const uint16_t ch = 2;
  auto fmt = make_float32_format(sr, ch);

  HANDLE cap_ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  HANDLE ren_ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);

  ComPtr<IAudioClient3> cap_client, ren_client;
  SharedPeriodQuery cap_q{}, ren_q{};
  UINT32 cap_period = 0, ren_period = 0;
  bool cap_ll = false, ren_ll = false;

  HRESULT hr_cap = init_runtime_queried_shared_stream(
      cap_dev.Get(), reinterpret_cast<const WAVEFORMATEX*>(&fmt), 0,
      cap_client, cap_ev, cap_q, cap_period, cap_ll);
  HRESULT hr_ren = init_runtime_queried_shared_stream(
      ren_dev.Get(), reinterpret_cast<const WAVEFORMATEX*>(&fmt), 0,
      ren_client, ren_ev, ren_q, ren_period, ren_ll);

  if (FAILED(hr_cap) || FAILED(hr_ren)) {
    std::cerr << "WASAPI init failed: cap=0x" << std::hex << hr_cap << " ren=0x" << hr_ren << "\n";
    CloseHandle(cap_ev);
    CloseHandle(ren_ev);
    return 1;
  }

  std::printf("Capture runtime period query:\n");
  print_period_query(cap_q);
  std::printf("  selected_period=%u frames (%.2f ms, below_default=%s)\n",
              cap_period, 1000.0 * cap_period / sr, cap_ll ? "YES" : "NO");

  std::printf("Render runtime period query:\n");
  print_period_query(ren_q);
  std::printf("  selected_period=%u frames (%.2f ms, below_default=%s)\n",
              ren_period, 1000.0 * ren_period / sr, ren_ll ? "YES" : "NO");

  REFERENCE_TIME cap_lat_hns = 0, ren_lat_hns = 0;
  cap_client->GetStreamLatency(&cap_lat_hns);
  ren_client->GetStreamLatency(&ren_lat_hns);
  const double est_api_latency_ms =
      static_cast<double>(cap_lat_hns + ren_lat_hns) / 10000.0 +
      (1000.0 * static_cast<double>(cap_period + ren_period)) / static_cast<double>(sr);

  std::printf("WASAPI-reported stream latency + periods (API estimate, NOT physical loopback): %.2f ms\n",
              est_api_latency_ms);

  ComPtr<IAudioCaptureClient> cap_svc;
  ComPtr<IAudioRenderClient> ren_svc;
  UINT32 ren_buf_frames = 0;
  cap_client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(cap_svc.GetAddressOf()));
  ren_client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(ren_svc.GetAddressOf()));
  ren_client->GetBufferSize(&ren_buf_frames);

  SeEngine* engine = se_engine_create(sr, ch, ren_period > 0 ? ren_period : 480);
  se_engine_set_reported_latency_ms(engine, est_api_latency_ms);
  SeControlParams params{};
  se_engine_default_params(&params);
  params.bypass = bypass ? 1u : 0u;
  se_engine_set_params(engine, &params);

  /* Ring buffer sized to absorb clock jitter without blocking. */
  SpscRingBuffer ring(sr * ch / 16);
  std::atomic<bool> device_lost{false};

  std::thread cap_thread([&]() {
    DWORD task_idx = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_idx);
    std::vector<float> zeros(4096 * ch, 0.0f);

    while (!g_stop_requested.load(std::memory_order_acquire) &&
           !device_lost.load(std::memory_order_acquire)) {
      WaitForSingleObject(cap_ev, 50);
      UINT32 pkt = 0;
      HRESULT hr = cap_svc->GetNextPacketSize(&pkt);
      if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
        device_lost.store(true, std::memory_order_release);
        break;
      }
      while (pkt > 0) {
        BYTE* data = nullptr;
        UINT32 nframes = 0;
        DWORD flags = 0;
        hr = cap_svc->GetBuffer(&data, &nframes, &flags, nullptr, nullptr);
        if (FAILED(hr)) {
          if (hr == AUDCLNT_E_DEVICE_INVALIDATED) device_lost.store(true, std::memory_order_release);
          break;
        }
        const size_t nsamples = static_cast<size_t>(nframes) * ch;
        size_t pushed = 0;
        if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || !data) {
          if (zeros.size() < nsamples) zeros.assign(nsamples, 0.0f);
          pushed = ring.push(zeros.data(), nsamples);
        } else {
          pushed = ring.push(reinterpret_cast<const float*>(data), nsamples);
        }
        if (pushed < nsamples) {
          se_engine_report_xrun(engine); /* Capture ring overflow */
        }
        cap_svc->ReleaseBuffer(nframes);
        if (FAILED(cap_svc->GetNextPacketSize(&pkt))) break;
      }
    }
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
  });

  std::thread ren_thread([&]() {
    DWORD task_idx = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_idx);
    std::vector<float> dry_block(ren_buf_frames * ch, 0.0f);

    while (!g_stop_requested.load(std::memory_order_acquire) &&
           !device_lost.load(std::memory_order_acquire)) {
      WaitForSingleObject(ren_ev, 50);
      UINT32 padding = 0;
      HRESULT hr = ren_client->GetCurrentPadding(&padding);
      if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
        device_lost.store(true, std::memory_order_release);
        break;
      }
      UINT32 avail_frames = ren_buf_frames - padding;
      if (avail_frames == 0) continue;

      BYTE* out_ptr = nullptr;
      hr = ren_svc->GetBuffer(avail_frames, &out_ptr);
      if (FAILED(hr)) {
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED) device_lost.store(true, std::memory_order_release);
        break;
      }

      const size_t needed_samples = static_cast<size_t>(avail_frames) * ch;
      if (dry_block.size() < needed_samples) dry_block.resize(needed_samples, 0.0f);
      const size_t got = ring.pop(dry_block.data(), needed_samples);
      if (got < needed_samples) {
        std::memset(dry_block.data() + got, 0, (needed_samples - got) * sizeof(float));
        se_engine_report_xrun(engine); /* Render ring underflow */
      }

      se_engine_process_block(engine, dry_block.data(), reinterpret_cast<float*>(out_ptr), avail_frames);
      ren_svc->ReleaseBuffer(avail_frames, 0);
    }
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
  });

  cap_client->Start();
  ren_client->Start();

  auto start_tp = std::chrono::steady_clock::now();
  while (!g_stop_requested.load(std::memory_order_acquire) &&
         !device_lost.load(std::memory_order_acquire)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    SeMeterSnapshot m{};
    se_engine_read_meters(engine, &m);
    std::printf(
        "Bridge | frames=%llu | in=(%.1f,%.1f) out=(%.1f,%.1f) dBFS | dyn=%+.1f dB | lim=%.1f dB | xruns=%u | cb_max=%.1f us\n",
        static_cast<unsigned long long>(m.frames_processed),
        m.input_peak_dbfs_l, m.input_peak_dbfs_r,
        m.output_peak_dbfs_l, m.output_peak_dbfs_r,
        m.applied_dynamic_gain_db, m.limiter_gain_reduction_db,
        m.xrun_count, m.callback_max_us);

    if (duration_sec > 0 &&
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start_tp).count() >= duration_sec) {
      g_stop_requested.store(true, std::memory_order_release);
    }
  }

  g_stop_requested.store(true, std::memory_order_release);
  SetEvent(cap_ev);
  SetEvent(ren_ev);
  cap_thread.join();
  ren_thread.join();

  cap_client->Stop();
  ren_client->Stop();

  if (device_lost.load()) {
    std::cerr << "[RECOVERED] Audio device invalidated; streams stopped cleanly without crash.\n";
  }

  se_engine_destroy(engine);
  CloseHandle(cap_ev);
  CloseHandle(ren_ev);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGINT, handle_sigint);
  HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (FAILED(hr)) {
    std::cerr << "CoInitializeEx failed.\n";
    return 1;
  }

  ComPtr<IMMDeviceEnumerator> enumerator;
  hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                        __uuidof(IMMDeviceEnumerator),
                        reinterpret_cast<void**>(enumerator.GetAddressOf()));
  if (FAILED(hr)) {
    std::cerr << "Failed to create IMMDeviceEnumerator.\n";
    CoUninitialize();
    return 1;
  }

  std::string mode = "list";
  size_t in_idx = 0;
  size_t out_idx = 0;
  bool bypass = false;
  int duration_sec = 15;

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--list") mode = "list";
    else if (arg == "--mode" && i + 1 < argc) mode = argv[++i];
    else if (arg == "--in-index" && i + 1 < argc) in_idx = static_cast<size_t>(std::stoul(argv[++i]));
    else if (arg == "--out-index" && i + 1 < argc) out_idx = static_cast<size_t>(std::stoul(argv[++i]));
    else if (arg == "--bypass") bypass = true;
    else if (arg == "--duration" && i + 1 < argc) duration_sec = std::stoi(argv[++i]);
  }

  int rc = 0;
  if (mode == "list") {
    print_devices(enumerator.Get());
  } else if (mode == "bridge") {
    rc = run_bridge(enumerator.Get(), in_idx, out_idx, bypass, duration_sec);
  } else if (mode == "loopback") {
    rc = run_loopback_capture_only(enumerator.Get(), out_idx, duration_sec);
  } else {
    std::cerr << "Usage:\n"
              << "  wasapi_route_prototype --list\n"
              << "  wasapi_route_prototype --mode bridge --in-index N --out-index M [--bypass] [--duration 15]\n"
              << "  wasapi_route_prototype --mode loopback --out-index M [--duration 15]\n";
    rc = 1;
  }

  CoUninitialize();
  return rc;
}
