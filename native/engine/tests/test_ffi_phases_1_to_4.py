"""End-to-end FFI (ctypes) + stdlib wave/json verification for Phases 1-4 native engine."""
import ctypes
import json
import os
import sys
import tempfile
import time
import wave


class SeDspConfig(ctypes.Structure):
    _fields_ = [
        ("bypass", ctypes.c_uint32),
        ("ab_mode", ctypes.c_uint32),
        ("headroom_trim_db", ctypes.c_float),
        ("output_trim_db", ctypes.c_float),
        ("eq_enabled", ctypes.c_uint32),
        ("eq_band_gains_db", ctypes.c_float * 10),
        ("leveler_enabled", ctypes.c_uint32),
        ("balance_strength", ctypes.c_float),
        ("max_boost_db", ctypes.c_float),
        ("max_cut_db", ctypes.c_float),
        ("noise_gate_floor_dbfs", ctypes.c_float),
        ("leveler_attack_ms", ctypes.c_float),
        ("leveler_release_ms", ctypes.c_float),
        ("comp_enabled", ctypes.c_uint32),
        ("comp_threshold_dbfs", ctypes.c_float),
        ("comp_ratio", ctypes.c_float),
        ("comp_knee_db", ctypes.c_float),
        ("comp_attack_ms", ctypes.c_float),
        ("comp_release_ms", ctypes.c_float),
        ("limiter_enabled", ctypes.c_uint32),
        ("limiter_ceiling_dbfs", ctypes.c_float),
        ("limiter_release_ms", ctypes.c_float),
    ]


class SeMeterFrame(ctypes.Structure):
    _fields_ = [
        ("sequence", ctypes.c_uint64),
        ("frames_processed", ctypes.c_uint64),
        ("rec_frames_written", ctypes.c_uint64),
        ("input_peak_dbfs_l", ctypes.c_float),
        ("input_peak_dbfs_r", ctypes.c_float),
        ("post_eq_peak_dbfs", ctypes.c_float),
        ("output_peak_dbfs_l", ctypes.c_float),
        ("output_peak_dbfs_r", ctypes.c_float),
        ("input_rms_dbfs", ctypes.c_float),
        ("output_rms_dbfs", ctypes.c_float),
        ("leveler_gain_db", ctypes.c_float),
        ("compressor_gr_db", ctypes.c_float),
        ("limiter_gr_db", ctypes.c_float),
        ("ab_match_gain_db", ctypes.c_float),
        ("input_clipped", ctypes.c_uint32),
        ("post_eq_over_zero", ctypes.c_uint32),
        ("output_clipped", ctypes.c_uint32),
        ("bypassed", ctypes.c_uint32),
        ("ab_mode", ctypes.c_uint32),
        ("gate_active", ctypes.c_uint32),
        ("xrun_count", ctypes.c_uint32),
        ("rec_active", ctypes.c_uint32),
        ("rec_paused", ctypes.c_uint32),
        ("rec_dropped_frames", ctypes.c_uint32),
        ("rec_queue_overflows", ctypes.c_uint32),
        ("reserved_pad", ctypes.c_uint32),
        ("callback_last_us", ctypes.c_double),
        ("callback_max_us", ctypes.c_double),
        ("reported_latency_ms", ctypes.c_float),
        ("reserved_pad_f", ctypes.c_float),
    ]


class SeRecordingRequest(ctypes.Structure):
    _fields_ = [
        ("output_dir", ctypes.c_char_p),
        ("base_filename", ctypes.c_char_p),
        ("track_selection", ctypes.c_uint32),
        ("sample_format", ctypes.c_uint32),
        ("route_mode", ctypes.c_uint32),
        ("source_device_name", ctypes.c_char_p),
        ("output_device_name", ctypes.c_char_p),
        ("profile_id", ctypes.c_char_p),
        ("profile_name", ctypes.c_char_p),
    ]


class SeRecordingStatus(ctypes.Structure):
    _fields_ = [
        ("active", ctypes.c_uint32),
        ("paused", ctypes.c_uint32),
        ("finalized", ctypes.c_uint32),
        ("dropped_frames", ctypes.c_uint32),
        ("queue_overflows", ctypes.c_uint32),
        ("input_clipped", ctypes.c_uint32),
        ("output_clipped", ctypes.c_uint32),
        ("write_error", ctypes.c_uint32),
        ("partial_file_preserved", ctypes.c_uint32),
        ("interrupt_code", ctypes.c_uint32),
        ("frames_written", ctypes.c_uint64),
        ("elapsed_seconds", ctypes.c_double),
        ("last_error", ctypes.c_int32),
    ]


METER_CB = ctypes.CFUNCTYPE(None, ctypes.POINTER(SeMeterFrame), ctypes.c_void_p)


def main() -> int:
    lib_path = os.path.abspath(
        os.path.join(os.path.dirname(__file__), "..", "libse_audio_engine.so")
    )
    lib = ctypes.CDLL(lib_path)

    lib.se_audio_engine_abi_version.restype = ctypes.c_uint32
    lib.se_profile_get_factory_preset.argtypes = [ctypes.c_uint32, ctypes.POINTER(SeDspConfig)]
    lib.se_profile_get_factory_preset.restype = ctypes.c_int32
    lib.se_audio_engine_create.argtypes = [ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32]
    lib.se_audio_engine_create.restype = ctypes.c_void_p
    lib.se_audio_engine_destroy.argtypes = [ctypes.c_void_p]
    lib.se_audio_engine_apply_config.argtypes = [ctypes.c_void_p, ctypes.POINTER(SeDspConfig)]
    lib.se_audio_engine_apply_config.restype = ctypes.c_int32
    lib.se_audio_engine_set_meter_callback.argtypes = [
        ctypes.c_void_p, METER_CB, ctypes.c_void_p, ctypes.c_uint32
    ]
    lib.se_audio_engine_set_meter_callback.restype = ctypes.c_int32
    lib.se_audio_engine_start_test_signal.argtypes = [ctypes.c_void_p]
    lib.se_audio_engine_start_test_signal.restype = ctypes.c_int32
    lib.se_audio_engine_stop_test_signal.argtypes = [ctypes.c_void_p]
    lib.se_audio_engine_stop_test_signal.restype = ctypes.c_int32
    lib.se_recorder_start.argtypes = [ctypes.c_void_p, ctypes.POINTER(SeRecordingRequest)]
    lib.se_recorder_start.restype = ctypes.c_int32
    lib.se_recorder_stop.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lib.se_recorder_stop.restype = ctypes.c_int32
    lib.se_recorder_signal_interrupted_rt.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    lib.se_recorder_signal_interrupted_rt.restype = None
    lib.se_recorder_get_status.argtypes = [ctypes.c_void_p, ctypes.POINTER(SeRecordingStatus)]
    lib.se_recorder_get_status.restype = ctypes.c_int32

    assert lib.se_audio_engine_abi_version() == 2

    eng = lib.se_audio_engine_create(48000, 2, 128)
    assert eng

    cfg = SeDspConfig()
    assert lib.se_profile_get_factory_preset(3, ctypes.byref(cfg)) == 0  # Movie / Dialogue
    assert lib.se_audio_engine_apply_config(eng, ctypes.byref(cfg)) == 0

    cb_frames = []

    @METER_CB
    def on_frame(ptr, _ud):
        cb_frames.append((ptr.contents.sequence, ptr.contents.rec_active))

    assert lib.se_audio_engine_set_meter_callback(eng, on_frame, None, 25) == 0
    assert lib.se_audio_engine_start_test_signal(eng) == 0

    with tempfile.TemporaryDirectory() as tmpdir:
        req = SeRecordingRequest(
            output_dir=tmpdir.encode("utf-8"),
            base_filename=b"ffi_paired_pcm16",
            track_selection=2,  # PAIRED
            sample_format=0,    # PCM16 (directly readable by Python stdlib wave)
            route_mode=0,       # TEST_SIGNAL
            source_device_name=b"Test Signal",
            output_device_name=b"None",
            profile_id=b"factory-movie-dialogue",
            profile_name=b"Movie / Dialogue",
        )
        assert lib.se_recorder_start(eng, ctypes.byref(req)) == 0
        time.sleep(0.35)
        assert lib.se_recorder_stop(eng, None) == 0

        raw_path = os.path.join(tmpdir, "ffi_paired_pcm16_raw.wav")
        proc_path = os.path.join(tmpdir, "ffi_paired_pcm16_processed.wav")
        meta_path = os.path.join(tmpdir, "ffi_paired_pcm16.meta.json")

        with wave.open(raw_path, "rb") as wf_raw, wave.open(proc_path, "rb") as wf_proc:
            assert wf_raw.getnchannels() == 2
            assert wf_raw.getsampwidth() == 2
            assert wf_raw.getframerate() == 48000
            assert wf_raw.getnframes() > 8000
            assert wf_proc.getnframes() == wf_raw.getnframes()
            raw_pcm = wf_raw.readframes(wf_raw.getnframes())
            proc_pcm = wf_proc.readframes(wf_proc.getnframes())
            assert raw_pcm != proc_pcm

        with open(meta_path, "r", encoding="utf-8") as mf:
            meta = json.load(mf)
            assert meta["schemaVersion"] == 1
            assert meta["trackSelection"] == "paired"
            assert meta["format"]["bitDepth"] == 16
            assert meta["health"]["droppedFrames"] == 0
            assert meta["health"]["writeError"] is False
            assert meta["soundProfileSnapshot"]["name"] == "Movie / Dialogue"

        # Verify wait-free RT device-loss signal drains & self-finalizes WAV via FFI
        req_lost = SeRecordingRequest(
            output_dir=tmpdir.encode("utf-8"),
            base_filename=b"ffi_device_lost",
            track_selection=1,  # PROCESSED
            sample_format=0,    # PCM16
            route_mode=1,       # MIC_MONITOR
            source_device_name=b"Simulated Mic",
            output_device_name=b"None",
            profile_id=b"factory-movie-dialogue",
            profile_name=b"Movie / Dialogue",
        )
        assert lib.se_recorder_start(eng, ctypes.byref(req_lost)) == 0
        time.sleep(0.15)
        lib.se_recorder_signal_interrupted_rt(eng, 1)  # SE_REC_INTERRUPT_DEVICE_LOST
        st = SeRecordingStatus()
        for _ in range(100):
            assert lib.se_recorder_get_status(eng, ctypes.byref(st)) == 0
            if st.finalized == 1 and st.active == 0:
                break
            time.sleep(0.01)
        assert st.finalized == 1 and st.active == 0
        assert st.interrupt_code == 1
        assert st.frames_written > 2000
        assert lib.se_recorder_stop(eng, b"audio_device_disconnected") == 0

        lost_wav = os.path.join(tmpdir, "ffi_device_lost_processed.wav")
        lost_meta = os.path.join(tmpdir, "ffi_device_lost.meta.json")
        with wave.open(lost_wav, "rb") as wf_lost:
            assert wf_lost.getnframes() == st.frames_written
        with open(lost_meta, "r", encoding="utf-8") as mf:
            lmeta = json.load(mf)
            assert lmeta["health"]["interruptedReason"] == "audio_device_disconnected"
            assert lmeta["health"]["writeError"] is False

    assert lib.se_audio_engine_stop_test_signal(eng) == 0
    assert lib.se_audio_engine_set_meter_callback(eng, METER_CB(0), None, 25) == 0
    lib.se_audio_engine_destroy(eng)

    assert len(cb_frames) >= 8
    assert any(rec == 1 for _, rec in cb_frames)
    print(
        f"[PASS] FFI Phases 1-4 (ABI v2): callbacks={len(cb_frames)}, "
        f"paired 16-bit WAV decoded via stdlib wave & sidecar JSON verified"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
