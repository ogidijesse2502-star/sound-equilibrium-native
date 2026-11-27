#ifndef SOUND_EQUILIBRIUM_WAV_RECORDER_HPP
#define SOUND_EQUILIBRIUM_WAV_RECORDER_HPP

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "se_audio_engine.h"
#include "se_spsc_ring.hpp"

namespace se {

/*
 * Phase 4 Non-Blocking Local WAV PCM Recording Pipeline:
 * - RT audio callback taps raw and/or processed float32 frames into bounded
 *   wait-free SPSC rings (ZERO mutexes, ZERO allocations, ZERO disk I/O in RT).
 * - Dedicated worker thread drains SPSC rings, converts to PCM16/PCM24/Float32,
 *   writes valid RIFF/WAVE files, periodically patches RIFF/data headers (~1 s)
 *   for crash-recoverable finalization, and emits <base>.meta.json sidecar.
 */
class WavRecorder {
 public:
  WavRecorder(uint32_t sample_rate_hz, uint32_t channels)
      : sample_rate_(sample_rate_hz),
        channels_(channels),
        /* ~2 seconds of float32 stereo headroom per bounded SPSC queue */
        raw_ring_(sample_rate_hz * channels * 2u),
        proc_ring_(sample_rate_hz * channels * 2u) {}

  ~WavRecorder() {
    stop("engine_destroyed");
  }

  /* Wait-free RT tap called inside se_audio_engine_process_block(). */
  void tap_rt_block(const float* raw_in,
                    const float* proc_out,
                    uint32_t frame_count,
                    uint32_t in_clip,
                    uint32_t out_clip) noexcept {
    if (active_.load(std::memory_order_acquire) == 0u ||
        paused_.load(std::memory_order_acquire) != 0u) {
      return;
    }

    if (in_clip != 0u) input_clipped_.store(1u, std::memory_order_relaxed);
    if (out_clip != 0u) output_clipped_.store(1u, std::memory_order_relaxed);

    const uint32_t samples = frame_count * channels_;
    const uint32_t sel = track_selection_.load(std::memory_order_relaxed);

    if (sel == SE_REC_TRACK_RAW || sel == SE_REC_TRACK_PAIRED) {
      const uint32_t pushed = raw_ring_.push(raw_in, samples);
      if (pushed < samples) {
        const uint32_t lost_frames = (samples - pushed) / channels_;
        dropped_frames_.fetch_add(lost_frames, std::memory_order_relaxed);
        queue_overflows_.fetch_add(1u, std::memory_order_relaxed);
      }
    }
    if (sel == SE_REC_TRACK_PROCESSED || sel == SE_REC_TRACK_PAIRED) {
      const uint32_t pushed = proc_ring_.push(proc_out, samples);
      if (pushed < samples) {
        const uint32_t lost_frames = (samples - pushed) / channels_;
        dropped_frames_.fetch_add(lost_frames, std::memory_order_relaxed);
        queue_overflows_.fetch_add(1u, std::memory_order_relaxed);
      }
    }
  }

  int32_t start(const SeRecordingRequest& req, const SeDspConfig& profile_snapshot) {
    std::lock_guard<std::mutex> lock(control_mutex_);
    if (active_.load(std::memory_order_acquire) != 0u) {
      return SE_ERR_INVALID_STATE;
    }
    if (!req.output_dir || !req.base_filename ||
        req.output_dir[0] == '\0' || req.base_filename[0] == '\0') {
      return SE_ERR_INVALID_ARG;
    }

    meta_ = SessionMeta{};
    meta_.output_dir = req.output_dir;
    meta_.base_filename = sanitize_filename(req.base_filename);
    meta_.track_selection = req.track_selection;
    meta_.sample_format = req.sample_format;
    meta_.route_mode = req.route_mode;
    meta_.source_device = req.source_device_name ? req.source_device_name : "Unknown source";
    meta_.output_device = req.output_device_name ? req.output_device_name : "None";
    meta_.profile_id = req.profile_id ? req.profile_id : "custom";
    meta_.profile_name = req.profile_name ? req.profile_name : "Custom";
    meta_.profile_snapshot = profile_snapshot;
    meta_.started_utc = utc_iso_now();

    const bool want_raw = (req.track_selection == SE_REC_TRACK_RAW ||
                           req.track_selection == SE_REC_TRACK_PAIRED);
    const bool want_proc = (req.track_selection == SE_REC_TRACK_PROCESSED ||
                            req.track_selection == SE_REC_TRACK_PAIRED);

    raw_file_ = nullptr;
    proc_file_ = nullptr;
    if (want_raw) {
      meta_.raw_wav_name = meta_.base_filename + "_raw.wav";
      const std::string full = meta_.output_dir + "/" + meta_.raw_wav_name;
      raw_file_ = std::fopen(full.c_str(), "wb");
      if (!raw_file_ || !write_wav_header(raw_file_, 0u, req.sample_format)) {
        close_files_only();
        last_error_.store(SE_ERR_IO, std::memory_order_relaxed);
        return SE_ERR_IO;
      }
    }
    if (want_proc) {
      meta_.proc_wav_name = meta_.base_filename + "_processed.wav";
      const std::string full = meta_.output_dir + "/" + meta_.proc_wav_name;
      proc_file_ = std::fopen(full.c_str(), "wb");
      if (!proc_file_ || !write_wav_header(proc_file_, 0u, req.sample_format)) {
        close_files_only();
        last_error_.store(SE_ERR_IO, std::memory_order_relaxed);
        return SE_ERR_IO;
      }
    }

    raw_ring_.clear();
    proc_ring_.clear();
    dropped_frames_.store(0u, std::memory_order_relaxed);
    queue_overflows_.store(0u, std::memory_order_relaxed);
    input_clipped_.store(0u, std::memory_order_relaxed);
    output_clipped_.store(0u, std::memory_order_relaxed);
    frames_written_raw_.store(0u, std::memory_order_relaxed);
    frames_written_proc_.store(0u, std::memory_order_relaxed);
    last_error_.store(SE_OK, std::memory_order_relaxed);
    track_selection_.store(req.track_selection, std::memory_order_relaxed);
    paused_.store(0u, std::memory_order_release);
    worker_stop_.store(false, std::memory_order_release);
    active_.store(1u, std::memory_order_release);

    worker_thread_ = std::thread(&WavRecorder::worker_loop, this);
    return SE_OK;
  }

  int32_t pause() {
    if (active_.load(std::memory_order_acquire) == 0u) return SE_ERR_INVALID_STATE;
    paused_.store(1u, std::memory_order_release);
    return SE_OK;
  }

  int32_t resume() {
    if (active_.load(std::memory_order_acquire) == 0u) return SE_ERR_INVALID_STATE;
    paused_.store(0u, std::memory_order_release);
    return SE_OK;
  }

  int32_t stop(const char* interruption_reason) {
    std::lock_guard<std::mutex> lock(control_mutex_);
    if (active_.load(std::memory_order_acquire) == 0u) {
      return SE_OK;
    }

    /* Stop RT taps first, then let worker drain all remaining buffered frames. */
    active_.store(0u, std::memory_order_release);
    worker_stop_.store(true, std::memory_order_release);
    if (worker_thread_.joinable()) {
      worker_thread_.join();
    }

    meta_.ended_utc = utc_iso_now();
    meta_.interruption_reason = interruption_reason ? interruption_reason : "";

    /* Finalize exact WAV RIFF/data headers */
    const uint32_t bps = bytes_per_sample(meta_.sample_format);
    if (raw_file_) {
      const uint32_t data_bytes = static_cast<uint32_t>(
          frames_written_raw_.load(std::memory_order_relaxed) * channels_ * bps);
      patch_wav_header(raw_file_, data_bytes);
      std::fclose(raw_file_);
      raw_file_ = nullptr;
    }
    if (proc_file_) {
      const uint32_t data_bytes = static_cast<uint32_t>(
          frames_written_proc_.load(std::memory_order_relaxed) * channels_ * bps);
      patch_wav_header(proc_file_, data_bytes);
      std::fclose(proc_file_);
      proc_file_ = nullptr;
    }

    write_sidecar_json();
    paused_.store(0u, std::memory_order_release);
    return SE_OK;
  }

  void get_status(SeRecordingStatus* out) const noexcept {
    if (!out) return;
    out->active = active_.load(std::memory_order_acquire);
    out->paused = paused_.load(std::memory_order_acquire);
    out->dropped_frames = dropped_frames_.load(std::memory_order_relaxed);
    out->queue_overflows = queue_overflows_.load(std::memory_order_relaxed);
    out->input_clipped = input_clipped_.load(std::memory_order_relaxed);
    out->output_clipped = output_clipped_.load(std::memory_order_relaxed);
    const uint32_t sel = track_selection_.load(std::memory_order_relaxed);
    const uint64_t f = (sel == SE_REC_TRACK_RAW)
                           ? frames_written_raw_.load(std::memory_order_relaxed)
                           : frames_written_proc_.load(std::memory_order_relaxed);
    out->frames_written = f;
    out->elapsed_seconds = static_cast<double>(f) / static_cast<double>(sample_rate_);
    out->last_error = last_error_.load(std::memory_order_relaxed);
  }

  uint32_t is_active() const noexcept { return active_.load(std::memory_order_relaxed); }
  uint32_t is_paused() const noexcept { return paused_.load(std::memory_order_relaxed); }
  uint32_t dropped_frames() const noexcept { return dropped_frames_.load(std::memory_order_relaxed); }
  uint32_t queue_overflows() const noexcept { return queue_overflows_.load(std::memory_order_relaxed); }
  uint64_t frames_written() const noexcept {
    const uint32_t sel = track_selection_.load(std::memory_order_relaxed);
    return (sel == SE_REC_TRACK_RAW)
               ? frames_written_raw_.load(std::memory_order_relaxed)
               : frames_written_proc_.load(std::memory_order_relaxed);
  }

 private:
  struct SessionMeta {
    std::string output_dir;
    std::string base_filename;
    std::string raw_wav_name;
    std::string proc_wav_name;
    uint32_t track_selection = SE_REC_TRACK_PROCESSED;
    uint32_t sample_format = SE_REC_FORMAT_PCM24;
    uint32_t route_mode = SE_ROUTE_MIC_MONITOR;
    std::string source_device;
    std::string output_device;
    std::string profile_id;
    std::string profile_name;
    SeDspConfig profile_snapshot{};
    std::string started_utc;
    std::string ended_utc;
    std::string interruption_reason;
  };

  static uint32_t bytes_per_sample(uint32_t fmt) noexcept {
    if (fmt == SE_REC_FORMAT_PCM16) return 2u;
    if (fmt == SE_REC_FORMAT_FLOAT32) return 4u;
    return 3u; /* PCM24 default */
  }

  static std::string sanitize_filename(const char* raw) {
    std::string out;
    for (const char* p = raw; *p != '\0'; ++p) {
      const char c = *p;
      if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '-' || c == '_') {
        out.push_back(c);
      } else if (c == ' ') {
        out.push_back('_');
      }
    }
    return out.empty() ? "recording" : out;
  }

  static std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
      if (c == '\\') out += "\\\\";
      else if (c == '"') out += "\\\"";
      else if (c == '\n') out += "\\n";
      else if (c == '\r') out += "\\r";
      else out.push_back(c);
    }
    return out;
  }

  static std::string utc_iso_now() {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return std::string(buf);
  }

  static void put_u16_le(uint8_t* dst, uint16_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
  }

  static void put_u32_le(uint8_t* dst, uint32_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
    dst[2] = static_cast<uint8_t>((v >> 16u) & 0xFFu);
    dst[3] = static_cast<uint8_t>((v >> 24u) & 0xFFu);
  }

  bool write_wav_header(std::FILE* f, uint32_t data_bytes, uint32_t fmt) const {
    const uint16_t audio_fmt = (fmt == SE_REC_FORMAT_FLOAT32) ? 3u : 1u; /* IEEE_FLOAT or PCM */
    const uint16_t bps = static_cast<uint16_t>(bytes_per_sample(fmt));
    const uint16_t bits = static_cast<uint16_t>(bps * 8u);
    const uint16_t block_align = static_cast<uint16_t>(channels_ * bps);
    const uint32_t byte_rate = sample_rate_ * block_align;

    uint8_t hdr[44]{};
    std::memcpy(hdr + 0, "RIFF", 4);
    put_u32_le(hdr + 4, 36u + data_bytes);
    std::memcpy(hdr + 8, "WAVE", 4);
    std::memcpy(hdr + 12, "fmt ", 4);
    put_u32_le(hdr + 16, 16u);
    put_u16_le(hdr + 20, audio_fmt);
    put_u16_le(hdr + 22, static_cast<uint16_t>(channels_));
    put_u32_le(hdr + 24, sample_rate_);
    put_u32_le(hdr + 28, byte_rate);
    put_u16_le(hdr + 32, block_align);
    put_u16_le(hdr + 34, bits);
    std::memcpy(hdr + 36, "data", 4);
    put_u32_le(hdr + 40, data_bytes);
    return std::fwrite(hdr, 1, sizeof(hdr), f) == sizeof(hdr);
  }

  void patch_wav_header(std::FILE* f, uint32_t data_bytes) const {
    if (!f) return;
    std::fflush(f);
    const long pos = std::ftell(f);
    uint8_t riff_sz[4];
    uint8_t data_sz[4];
    put_u32_le(riff_sz, 36u + data_bytes);
    put_u32_le(data_sz, data_bytes);
    if (std::fseek(f, 4, SEEK_SET) == 0) {
      std::fwrite(riff_sz, 1, 4, f);
    }
    if (std::fseek(f, 40, SEEK_SET) == 0) {
      std::fwrite(data_sz, 1, 4, f);
    }
    if (pos >= 44) {
      std::fseek(f, pos, SEEK_SET);
    }
    std::fflush(f);
  }

  bool write_samples(std::FILE* f,
                     const float* src,
                     uint32_t sample_count,
                     uint32_t fmt,
                     std::vector<uint8_t>& scratch) {
    const uint32_t bps = bytes_per_sample(fmt);
    scratch.resize(static_cast<size_t>(sample_count) * bps);
    if (fmt == SE_REC_FORMAT_FLOAT32) {
      std::memcpy(scratch.data(), src, sample_count * sizeof(float));
    } else if (fmt == SE_REC_FORMAT_PCM16) {
      for (uint32_t i = 0; i < sample_count; ++i) {
        const float clamped = std::max(-1.0f, std::min(1.0f, src[i]));
        const int16_t s = static_cast<int16_t>(std::lrintf(clamped * 32767.0f));
        scratch[i * 2 + 0] = static_cast<uint8_t>(s & 0xFF);
        scratch[i * 2 + 1] = static_cast<uint8_t>((s >> 8) & 0xFF);
      }
    } else {
      /* PCM24 little-endian */
      for (uint32_t i = 0; i < sample_count; ++i) {
        const float clamped = std::max(-1.0f, std::min(1.0f, src[i]));
        int32_t s = static_cast<int32_t>(std::lrintf(clamped * 8388607.0f));
        s = std::max(-8388608, std::min(8388607, s));
        scratch[i * 3 + 0] = static_cast<uint8_t>(s & 0xFF);
        scratch[i * 3 + 1] = static_cast<uint8_t>((s >> 8) & 0xFF);
        scratch[i * 3 + 2] = static_cast<uint8_t>((s >> 16) & 0xFF);
      }
    }
    return std::fwrite(scratch.data(), 1, scratch.size(), f) == scratch.size();
  }

  void worker_loop() {
    constexpr uint32_t kChunkSamples = 4096u;
    std::vector<float> buf(kChunkSamples);
    std::vector<uint8_t> scratch;
    scratch.reserve(kChunkSamples * 4u);
    auto last_checkpoint = std::chrono::steady_clock::now();

    auto drain_one = [&](SpscRing<float>& ring, std::FILE* file, std::atomic<uint64_t>& counter) -> bool {
      if (!file) return false;
      const uint32_t got = ring.pop(buf.data(), kChunkSamples);
      if (got == 0u) return false;
      if (!write_samples(file, buf.data(), got, meta_.sample_format, scratch)) {
        last_error_.store(SE_ERR_IO, std::memory_order_relaxed);
      } else {
        counter.fetch_add(got / channels_, std::memory_order_relaxed);
      }
      return true;
    };

    while (true) {
      bool did_work = false;
      while (drain_one(raw_ring_, raw_file_, frames_written_raw_)) did_work = true;
      while (drain_one(proc_ring_, proc_file_, frames_written_proc_)) did_work = true;

      /* Periodic header checkpoint (~1 s) for crash-recoverable WAV files */
      const auto now = std::chrono::steady_clock::now();
      if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_checkpoint).count() >= 1000) {
        const uint32_t bps = bytes_per_sample(meta_.sample_format);
        if (raw_file_) {
          patch_wav_header(raw_file_, static_cast<uint32_t>(
              frames_written_raw_.load(std::memory_order_relaxed) * channels_ * bps));
        }
        if (proc_file_) {
          patch_wav_header(proc_file_, static_cast<uint32_t>(
              frames_written_proc_.load(std::memory_order_relaxed) * channels_ * bps));
        }
        last_checkpoint = now;
      }

      if (worker_stop_.load(std::memory_order_acquire) &&
          raw_ring_.available_read() == 0u &&
          proc_ring_.available_read() == 0u) {
        break;
      }
      if (!did_work) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    }
  }

  void close_files_only() {
    if (raw_file_) { std::fclose(raw_file_); raw_file_ = nullptr; }
    if (proc_file_) { std::fclose(proc_file_); proc_file_ = nullptr; }
  }

  void write_sidecar_json() const {
    const std::string path = meta_.output_dir + "/" + meta_.base_filename + ".meta.json";
    std::ofstream ofs(path, std::ios::out | std::ios::trunc);
    if (!ofs.is_open()) return;

    const char* route_str = "mic_monitor";
    if (meta_.route_mode == SE_ROUTE_TEST_SIGNAL) route_str = "test_signal";
    else if (meta_.route_mode == SE_ROUTE_LOOPBACK_CAPTURE_ONLY) route_str = "loopback_capture_only";
    else if (meta_.route_mode == SE_ROUTE_WINDOWS_VIRTUAL_BRIDGE_GATED) route_str = "windows_virtual_bridge";

    const char* track_str = "processed";
    if (meta_.track_selection == SE_REC_TRACK_RAW) track_str = "raw";
    else if (meta_.track_selection == SE_REC_TRACK_PAIRED) track_str = "paired";

    const uint32_t bit_depth = bytes_per_sample(meta_.sample_format) * 8u;
    const uint64_t frames = (meta_.track_selection == SE_REC_TRACK_RAW)
                                ? frames_written_raw_.load(std::memory_order_relaxed)
                                : frames_written_proc_.load(std::memory_order_relaxed);
    const double duration_sec = static_cast<double>(frames) / static_cast<double>(sample_rate_);

    ofs << std::fixed << std::setprecision(4);
    ofs << "{\n";
    ofs << "  \"schemaVersion\": 1,\n";
    ofs << "  \"startedAtUtc\": \"" << meta_.started_utc << "\",\n";
    ofs << "  \"endedAtUtc\": \"" << meta_.ended_utc << "\",\n";
    ofs << "  \"durationSeconds\": " << duration_sec << ",\n";
    ofs << "  \"routeMode\": \"" << route_str << "\",\n";
    ofs << "  \"sourceDeviceName\": \"" << json_escape(meta_.source_device) << "\",\n";
    ofs << "  \"outputDeviceName\": \"" << json_escape(meta_.output_device) << "\",\n";
    ofs << "  \"trackSelection\": \"" << track_str << "\",\n";
    ofs << "  \"files\": {\n";
    ofs << "    \"rawWav\": " << (meta_.raw_wav_name.empty() ? "null" : ("\"" + json_escape(meta_.raw_wav_name) + "\"")) << ",\n";
    ofs << "    \"processedWav\": " << (meta_.proc_wav_name.empty() ? "null" : ("\"" + json_escape(meta_.proc_wav_name) + "\"")) << "\n";
    ofs << "  },\n";
    ofs << "  \"format\": {\n";
    ofs << "    \"container\": \"wav_pcm\",\n";
    ofs << "    \"sampleRateHz\": " << sample_rate_ << ",\n";
    ofs << "    \"channels\": " << channels_ << ",\n";
    ofs << "    \"bitDepth\": " << bit_depth << ",\n";
    ofs << "    \"ieeeFloat\": " << (meta_.sample_format == SE_REC_FORMAT_FLOAT32 ? "true" : "false") << "\n";
    ofs << "  },\n";
    ofs << "  \"soundProfileSnapshot\": {\n";
    ofs << "    \"id\": \"" << json_escape(meta_.profile_id) << "\",\n";
    ofs << "    \"name\": \"" << json_escape(meta_.profile_name) << "\",\n";
    ofs << "    \"bypass\": " << (meta_.profile_snapshot.bypass ? "true" : "false") << ",\n";
    ofs << "    \"headroomTrimDb\": " << meta_.profile_snapshot.headroom_trim_db << ",\n";
    ofs << "    \"outputTrimDb\": " << meta_.profile_snapshot.output_trim_db << ",\n";
    ofs << "    \"eqGainsDb\": [";
    for (uint32_t b = 0; b < SE_EQ_BAND_COUNT; ++b) {
      if (b > 0) ofs << ", ";
      ofs << meta_.profile_snapshot.eq_band_gains_db[b];
    }
    ofs << "],\n";
    ofs << "    \"balanceStrength\": " << meta_.profile_snapshot.balance_strength << ",\n";
    ofs << "    \"maxBoostDb\": " << meta_.profile_snapshot.max_boost_db << ",\n";
    ofs << "    \"maxCutDb\": " << meta_.profile_snapshot.max_cut_db << ",\n";
    ofs << "    \"noiseGateFloorDbfs\": " << meta_.profile_snapshot.noise_gate_floor_dbfs << ",\n";
    ofs << "    \"limiterCeilingDbfs\": " << meta_.profile_snapshot.limiter_ceiling_dbfs << "\n";
    ofs << "  },\n";
    ofs << "  \"health\": {\n";
    ofs << "    \"droppedFrames\": " << dropped_frames_.load(std::memory_order_relaxed) << ",\n";
    ofs << "    \"queueOverflows\": " << queue_overflows_.load(std::memory_order_relaxed) << ",\n";
    ofs << "    \"inputClipped\": " << (input_clipped_.load(std::memory_order_relaxed) ? "true" : "false") << ",\n";
    ofs << "    \"outputClipped\": " << (output_clipped_.load(std::memory_order_relaxed) ? "true" : "false") << ",\n";
    ofs << "    \"interruptedReason\": "
        << (meta_.interruption_reason.empty() ? "null" : ("\"" + json_escape(meta_.interruption_reason) + "\""))
        << "\n";
    ofs << "  }\n";
    ofs << "}\n";
  }

  const uint32_t sample_rate_;
  const uint32_t channels_;
  SpscRing<float> raw_ring_;
  SpscRing<float> proc_ring_;

  mutable std::mutex control_mutex_;
  SessionMeta meta_{};
  std::FILE* raw_file_ = nullptr;
  std::FILE* proc_file_ = nullptr;

  std::atomic<uint32_t> active_{0u};
  std::atomic<uint32_t> paused_{0u};
  std::atomic<uint32_t> track_selection_{SE_REC_TRACK_PROCESSED};
  std::atomic<uint32_t> dropped_frames_{0u};
  std::atomic<uint32_t> queue_overflows_{0u};
  std::atomic<uint32_t> input_clipped_{0u};
  std::atomic<uint32_t> output_clipped_{0u};
  std::atomic<int32_t> last_error_{SE_OK};
  std::atomic<uint64_t> frames_written_raw_{0u};
  std::atomic<uint64_t> frames_written_proc_{0u};

  std::atomic<bool> worker_stop_{false};
  std::thread worker_thread_;
};

}  // namespace se

#endif /* SOUND_EQUILIBRIUM_WAV_RECORDER_HPP */
