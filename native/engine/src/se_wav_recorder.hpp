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
#include <memory>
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
 * - Whole-frame pushes guarantee channel alignment is never corrupted on overflow.
 * - On capture stop or device disconnect, the RT thread calls ONLY wait-free
 *   signal_interrupted_rt(reason_code). The background writer thread drains all
 *   committed frames, patches RIFF/WAVE headers, closes files, and writes
 *   <base>.meta.json (including interruption reason, dropped frames, overflows,
 *   and write-error / partial-file preservation status).
 * - On disk write failure (e.g. disk full), the writer stops accepting new frames,
 *   patches WAV headers to the exact byte count committed prior to failure so a
 *   valid playable partial WAV is preserved whenever possible, and records the
 *   failure in .meta.json.
 */
class WavRecorder {
  static_assert(std::atomic<uint32_t>::is_always_lock_free,
                "WavRecorder RT atomics must be always lock-free");

 public:
  WavRecorder(uint32_t sample_rate_hz, uint32_t channels)
      : sample_rate_(sample_rate_hz),
        channels_(channels),
        /* Default: ~2.0 seconds of float32 headroom per bounded SPSC queue */
        default_ring_samples_(sample_rate_hz * channels * 2u),
        raw_ring_(std::make_unique<SpscRing<float>>(default_ring_samples_)),
        proc_ring_(std::make_unique<SpscRing<float>>(default_ring_samples_)) {}

  ~WavRecorder() {
    stop("engine_destroyed");
  }

  /* Test-only deterministic fault injection (0 = disabled in production). */
  void set_test_faults(uint32_t writer_delay_ms,
                       uint64_t fail_after_data_bytes,
                       uint32_t ring_capacity_frames) {
    std::lock_guard<std::mutex> lock(control_mutex_);
    test_writer_delay_ms_.store(writer_delay_ms, std::memory_order_relaxed);
    test_fail_after_bytes_.store(fail_after_data_bytes, std::memory_order_relaxed);
    test_ring_capacity_frames_ = ring_capacity_frames;
  }

  /*
   * Wait-free RT-safe disconnect / stop signal.
   * Safe to invoke from real-time audio callbacks (ZERO locks, ZERO I/O, ZERO wait).
   * The background writer thread observes this atomic, drains all committed
   * samples still in the rings, and performs WAV + .meta.json finalization.
   */
  void signal_interrupted_rt(uint32_t interrupt_code) noexcept {
    if (interrupt_code == SE_REC_INTERRUPT_NONE) return;
    accepting_rt_.store(0u, std::memory_order_release);
    uint32_t expected = SE_REC_INTERRUPT_NONE;
    (void)interrupt_code_.compare_exchange_strong(
        expected, interrupt_code, std::memory_order_acq_rel, std::memory_order_relaxed);
  }

  /* Wait-free RT tap called inside se_audio_engine_process_block(). */
  void tap_rt_block(const float* raw_in,
                    const float* proc_out,
                    uint32_t frame_count,
                    uint32_t in_clip,
                    uint32_t out_clip) noexcept {
    if (accepting_rt_.load(std::memory_order_acquire) == 0u ||
        paused_.load(std::memory_order_acquire) != 0u ||
        frame_count == 0u) {
      return;
    }

    if (in_clip != 0u) input_clipped_.store(1u, std::memory_order_relaxed);
    if (out_clip != 0u) output_clipped_.store(1u, std::memory_order_relaxed);

    const uint32_t sel = track_selection_.load(std::memory_order_relaxed);

    auto push_whole_frames = [&](SpscRing<float>& ring, const float* src) noexcept {
      if (!src) return;
      const uint32_t avail_frames = ring.available_write() / channels_;
      const uint32_t frames_to_push = (frame_count < avail_frames) ? frame_count : avail_frames;
      if (frames_to_push > 0u) {
        (void)ring.push(src, frames_to_push * channels_);
      }
      if (frames_to_push < frame_count) {
        const uint32_t lost = frame_count - frames_to_push;
        dropped_frames_.fetch_add(lost, std::memory_order_relaxed);
        queue_overflows_.fetch_add(1u, std::memory_order_relaxed);
      }
    };

    if (sel == SE_REC_TRACK_RAW || sel == SE_REC_TRACK_PAIRED) {
      push_whole_frames(*raw_ring_, raw_in);
    }
    if (sel == SE_REC_TRACK_PROCESSED || sel == SE_REC_TRACK_PAIRED) {
      push_whole_frames(*proc_ring_, proc_out);
    }
  }

  int32_t start(const SeRecordingRequest& req, const SeDspConfig& profile_snapshot) {
    std::lock_guard<std::mutex> lock(control_mutex_);

    /* Join any prior worker that self-finalized after an RT interrupt */
    if (worker_thread_.joinable()) {
      if (active_.load(std::memory_order_acquire) != 0u) {
        return SE_ERR_INVALID_STATE;
      }
      worker_thread_.join();
    }

    if (!req.output_dir || !req.base_filename ||
        req.output_dir[0] == '\0' || req.base_filename[0] == '\0') {
      return SE_ERR_INVALID_ARG;
    }

    /* Reallocate rings only off-RT before streaming starts if test override was set */
    const uint32_t target_samples = (test_ring_capacity_frames_ > 0u)
                                        ? (test_ring_capacity_frames_ * channels_)
                                        : default_ring_samples_;
    if (raw_ring_->capacity() < target_samples ||
        (test_ring_capacity_frames_ > 0u && raw_ring_->capacity() != next_pow2_pub(target_samples))) {
      raw_ring_ = std::make_unique<SpscRing<float>>(target_samples);
      proc_ring_ = std::make_unique<SpscRing<float>>(target_samples);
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

    raw_ring_->clear();
    proc_ring_->clear();
    dropped_frames_.store(0u, std::memory_order_relaxed);
    queue_overflows_.store(0u, std::memory_order_relaxed);
    input_clipped_.store(0u, std::memory_order_relaxed);
    output_clipped_.store(0u, std::memory_order_relaxed);
    write_error_.store(0u, std::memory_order_relaxed);
    partial_file_preserved_.store(0u, std::memory_order_relaxed);
    finalized_.store(0u, std::memory_order_relaxed);
    frames_written_raw_.store(0u, std::memory_order_relaxed);
    frames_written_proc_.store(0u, std::memory_order_relaxed);
    bytes_written_total_ = 0u;
    last_error_.store(SE_OK, std::memory_order_relaxed);
    interrupt_code_.store(SE_REC_INTERRUPT_NONE, std::memory_order_release);
    explicit_stop_reason_.clear();

    track_selection_.store(req.track_selection, std::memory_order_relaxed);
    paused_.store(0u, std::memory_order_release);
    worker_stop_.store(false, std::memory_order_release);
    active_.store(1u, std::memory_order_release);
    accepting_rt_.store(1u, std::memory_order_release);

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
    if (!worker_thread_.joinable() && active_.load(std::memory_order_acquire) == 0u) {
      return SE_OK;
    }

    if (interruption_reason && interruption_reason[0] != '\0') {
      std::lock_guard<std::mutex> rlock(reason_mutex_);
      if (explicit_stop_reason_.empty()) {
        explicit_stop_reason_ = interruption_reason;
      }
    }

    /* Stop RT taps first, then signal worker to drain & finalize on its own thread. */
    accepting_rt_.store(0u, std::memory_order_release);
    worker_stop_.store(true, std::memory_order_release);
    if (worker_thread_.joinable()) {
      worker_thread_.join();
    }
    paused_.store(0u, std::memory_order_release);
    return SE_OK;
  }

  void get_status(SeRecordingStatus* out) const noexcept {
    if (!out) return;
    out->active = active_.load(std::memory_order_acquire);
    out->paused = paused_.load(std::memory_order_acquire);
    out->finalized = finalized_.load(std::memory_order_acquire);
    out->dropped_frames = dropped_frames_.load(std::memory_order_relaxed);
    out->queue_overflows = queue_overflows_.load(std::memory_order_relaxed);
    out->input_clipped = input_clipped_.load(std::memory_order_relaxed);
    out->output_clipped = output_clipped_.load(std::memory_order_relaxed);
    out->write_error = write_error_.load(std::memory_order_relaxed);
    out->partial_file_preserved = partial_file_preserved_.load(std::memory_order_relaxed);
    out->interrupt_code = interrupt_code_.load(std::memory_order_acquire);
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

  static uint32_t next_pow2_pub(uint32_t n) noexcept {
    uint32_t p = 1u;
    if (n < 64u) n = 64u;
    while (p < n && p < 0x80000000u) p <<= 1u;
    return p;
  }

  static uint32_t bytes_per_sample(uint32_t fmt) noexcept {
    if (fmt == SE_REC_FORMAT_PCM16) return 2u;
    if (fmt == SE_REC_FORMAT_FLOAT32) return 4u;
    return 3u;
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
    const uint16_t audio_fmt = (fmt == SE_REC_FORMAT_FLOAT32) ? 3u : 1u;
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

  bool patch_wav_header(std::FILE* f, uint32_t data_bytes) const {
    if (!f) return false;
    std::fflush(f);
    const long pos = std::ftell(f);
    uint8_t riff_sz[4];
    uint8_t data_sz[4];
    put_u32_le(riff_sz, 36u + data_bytes);
    put_u32_le(data_sz, data_bytes);
    bool ok = true;
    if (std::fseek(f, 4, SEEK_SET) != 0 || std::fwrite(riff_sz, 1, 4, f) != 4) ok = false;
    if (std::fseek(f, 40, SEEK_SET) != 0 || std::fwrite(data_sz, 1, 4, f) != 4) ok = false;
    if (pos >= 44) {
      std::fseek(f, pos, SEEK_SET);
    }
    if (std::fflush(f) != 0) ok = false;
    return ok;
  }

  /*
   * Writes whole frames; if a simulated/real disk write failure triggers mid-chunk,
   * writes only complete frames within the remaining writable budget (never leaving
   * an odd partial frame) and returns false so the worker finalizes cleanly.
   */
  bool write_samples_atomic_frames(std::FILE* f,
                                   const float* src,
                                   uint32_t frame_count,
                                   uint32_t fmt,
                                   std::vector<uint8_t>& scratch,
                                   uint32_t& out_frames_committed) {
    out_frames_committed = 0u;
    if (!f || frame_count == 0u) return true;

    const uint32_t bps = bytes_per_sample(fmt);
    const uint32_t frame_bytes = channels_ * bps;
    const uint64_t fail_limit = test_fail_after_bytes_.load(std::memory_order_relaxed);

    uint32_t frames_to_write = frame_count;
    bool hit_simulated_limit = false;
    if (fail_limit > 0u) {
      if (bytes_written_total_ >= fail_limit) {
        return false;
      }
      const uint64_t remaining_bytes = fail_limit - bytes_written_total_;
      const uint32_t max_frames = static_cast<uint32_t>(remaining_bytes / frame_bytes);
      if (max_frames < frames_to_write) {
        frames_to_write = max_frames;
        hit_simulated_limit = true;
      }
    }

    if (frames_to_write > 0u) {
      const uint32_t sample_count = frames_to_write * channels_;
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
        for (uint32_t i = 0; i < sample_count; ++i) {
          const float clamped = std::max(-1.0f, std::min(1.0f, src[i]));
          int32_t s = static_cast<int32_t>(std::lrintf(clamped * 8388607.0f));
          s = std::max(-8388608, std::min(8388607, s));
          scratch[i * 3 + 0] = static_cast<uint8_t>(s & 0xFF);
          scratch[i * 3 + 1] = static_cast<uint8_t>((s >> 8) & 0xFF);
          scratch[i * 3 + 2] = static_cast<uint8_t>((s >> 16) & 0xFF);
        }
      }
      const size_t wrote = std::fwrite(scratch.data(), 1, scratch.size(), f);
      const uint32_t complete_frames = static_cast<uint32_t>(wrote / frame_bytes);
      out_frames_committed = complete_frames;
      bytes_written_total_ += static_cast<uint64_t>(complete_frames) * frame_bytes;
      if (wrote != scratch.size()) {
        return false;
      }
    }

    return !hit_simulated_limit;
  }

  std::string resolve_interruption_reason() const {
    {
      std::lock_guard<std::mutex> rlock(reason_mutex_);
      if (!explicit_stop_reason_.empty()) return explicit_stop_reason_;
    }
    const uint32_t code = interrupt_code_.load(std::memory_order_acquire);
    if (code == SE_REC_INTERRUPT_DEVICE_LOST) return "audio_device_disconnected";
    if (code == SE_REC_INTERRUPT_STREAM_STOPPED) return "audio_stream_stopped";
    if (code == SE_REC_INTERRUPT_DISK_WRITE_ERROR) return "disk_write_error";
    return "";
  }

  /* Executed strictly on the background writer thread — NEVER on the RT callback. */
  void finalize_on_worker() {
    meta_.ended_utc = utc_iso_now();
    meta_.interruption_reason = resolve_interruption_reason();

    const uint32_t bps = bytes_per_sample(meta_.sample_format);
    bool patched_any = false;
    if (raw_file_) {
      const uint32_t data_bytes = static_cast<uint32_t>(
          frames_written_raw_.load(std::memory_order_relaxed) * channels_ * bps);
      if (patch_wav_header(raw_file_, data_bytes)) patched_any = true;
      std::fclose(raw_file_);
      raw_file_ = nullptr;
    }
    if (proc_file_) {
      const uint32_t data_bytes = static_cast<uint32_t>(
          frames_written_proc_.load(std::memory_order_relaxed) * channels_ * bps);
      if (patch_wav_header(proc_file_, data_bytes)) patched_any = true;
      std::fclose(proc_file_);
      proc_file_ = nullptr;
    }

    if (write_error_.load(std::memory_order_relaxed) != 0u && patched_any) {
      partial_file_preserved_.store(1u, std::memory_order_release);
    }

    write_sidecar_json();
    finalized_.store(1u, std::memory_order_release);
    active_.store(0u, std::memory_order_release);
  }

  void worker_loop() {
    constexpr uint32_t kChunkFrames = 1024u;
    const uint32_t chunk_samples = kChunkFrames * channels_;
    std::vector<float> buf(chunk_samples);
    std::vector<uint8_t> scratch;
    scratch.reserve(chunk_samples * 4u);
    auto last_checkpoint = std::chrono::steady_clock::now();

    auto drain_one = [&](SpscRing<float>& ring, std::FILE* file,
                         std::atomic<uint64_t>& counter, bool& io_failed) -> bool {
      if (!file || io_failed) return false;
      const uint32_t avail_frames = ring.available_read() / channels_;
      if (avail_frames == 0u) return false;
      const uint32_t to_pop_frames = std::min(avail_frames, kChunkFrames);
      const uint32_t popped_samples = ring.pop(buf.data(), to_pop_frames * channels_);
      const uint32_t popped_frames = popped_samples / channels_;
      if (popped_frames == 0u) return false;

      const uint32_t delay_ms = test_writer_delay_ms_.load(std::memory_order_relaxed);
      if (delay_ms > 0u) {
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
      }

      uint32_t committed = 0u;
      const bool ok = write_samples_atomic_frames(file, buf.data(), popped_frames,
                                                  meta_.sample_format, scratch, committed);
      if (committed > 0u) {
        counter.fetch_add(committed, std::memory_order_relaxed);
      }
      if (!ok) {
        io_failed = true;
        accepting_rt_.store(0u, std::memory_order_release);
        write_error_.store(1u, std::memory_order_release);
        last_error_.store(SE_ERR_IO, std::memory_order_release);
        uint32_t expected = SE_REC_INTERRUPT_NONE;
        (void)interrupt_code_.compare_exchange_strong(
            expected, SE_REC_INTERRUPT_DISK_WRITE_ERROR,
            std::memory_order_acq_rel, std::memory_order_relaxed);
        const uint32_t lost = (popped_frames > committed) ? (popped_frames - committed) : 0u;
        if (lost > 0u) {
          dropped_frames_.fetch_add(lost, std::memory_order_relaxed);
        }
      }
      return true;
    };

    bool io_failed = false;

    while (true) {
      bool did_work = false;
      while (!io_failed && drain_one(*raw_ring_, raw_file_, frames_written_raw_, io_failed)) {
        did_work = true;
      }
      while (!io_failed && drain_one(*proc_ring_, proc_file_, frames_written_proc_, io_failed)) {
        did_work = true;
      }

      if (io_failed) {
        /* Count remaining undrained queued frames as dropped before preserving partial file */
        const uint32_t rem_raw = raw_file_ ? (raw_ring_->available_read() / channels_) : 0u;
        const uint32_t rem_proc = proc_file_ ? (proc_ring_->available_read() / channels_) : 0u;
        const uint32_t rem = std::max(rem_raw, rem_proc);
        if (rem > 0u) {
          dropped_frames_.fetch_add(rem, std::memory_order_relaxed);
        }
        break;
      }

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

      const bool stop_or_interrupted =
          worker_stop_.load(std::memory_order_acquire) ||
          (interrupt_code_.load(std::memory_order_acquire) != SE_REC_INTERRUPT_NONE);
      if (stop_or_interrupted &&
          (raw_ring_->available_read() / channels_) == 0u &&
          (proc_ring_->available_read() / channels_) == 0u) {
        break;
      }
      if (!did_work) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }

    finalize_on_worker();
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
    ofs << "    \"writeError\": " << (write_error_.load(std::memory_order_relaxed) ? "true" : "false") << ",\n";
    ofs << "    \"partialFilePreserved\": " << (partial_file_preserved_.load(std::memory_order_relaxed) ? "true" : "false") << ",\n";
    ofs << "    \"interruptedReason\": "
        << (meta_.interruption_reason.empty() ? "null" : ("\"" + json_escape(meta_.interruption_reason) + "\""))
        << "\n";
    ofs << "  }\n";
    ofs << "}\n";
  }

  const uint32_t sample_rate_;
  const uint32_t channels_;
  const uint32_t default_ring_samples_;
  std::unique_ptr<SpscRing<float>> raw_ring_;
  std::unique_ptr<SpscRing<float>> proc_ring_;

  mutable std::mutex control_mutex_;
  mutable std::mutex reason_mutex_;
  std::string explicit_stop_reason_;
  SessionMeta meta_{};
  std::FILE* raw_file_ = nullptr;
  std::FILE* proc_file_ = nullptr;
  uint64_t bytes_written_total_ = 0u;
  uint32_t test_ring_capacity_frames_ = 0u;

  std::atomic<uint32_t> active_{0u};
  std::atomic<uint32_t> accepting_rt_{0u};
  std::atomic<uint32_t> paused_{0u};
  std::atomic<uint32_t> finalized_{0u};
  std::atomic<uint32_t> track_selection_{SE_REC_TRACK_PROCESSED};
  std::atomic<uint32_t> dropped_frames_{0u};
  std::atomic<uint32_t> queue_overflows_{0u};
  std::atomic<uint32_t> input_clipped_{0u};
  std::atomic<uint32_t> output_clipped_{0u};
  std::atomic<uint32_t> write_error_{0u};
  std::atomic<uint32_t> partial_file_preserved_{0u};
  std::atomic<uint32_t> interrupt_code_{SE_REC_INTERRUPT_NONE};
  std::atomic<int32_t> last_error_{SE_OK};
  std::atomic<uint64_t> frames_written_raw_{0u};
  std::atomic<uint64_t> frames_written_proc_{0u};

  std::atomic<uint32_t> test_writer_delay_ms_{0u};
  std::atomic<uint64_t> test_fail_after_bytes_{0u};

  std::atomic<bool> worker_stop_{false};
  std::thread worker_thread_;
};

}  // namespace se

#endif /* SOUND_EQUILIBRIUM_WAV_RECORDER_HPP */
