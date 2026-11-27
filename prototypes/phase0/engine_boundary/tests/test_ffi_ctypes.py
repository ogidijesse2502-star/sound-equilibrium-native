"""Phase 0 C-ABI FFI boundary verification via Python ctypes.

Validates that libse_engine.so exposes a clean, ABI-stable C interface callable
from a foreign runtime (modeling Flutter dart:ffi + NativeCallable.listener)
without exposing audio buffers to UI/host threads.
"""
import ctypes
import os
import sys
import time


class SeControlParams(ctypes.Structure):
    _fields_ = [
        ("bypass", ctypes.c_uint32),
        ("input_trim_db", ctypes.c_float),
        ("output_trim_db", ctypes.c_float),
        ("balance_strength", ctypes.c_float),
        ("max_boost_db", ctypes.c_float),
        ("max_cut_db", ctypes.c_float),
        ("noise_gate_floor_dbfs", ctypes.c_float),
        ("limiter_ceiling_db", ctypes.c_float),
        ("eq_band_gains_db", ctypes.c_float * 10),
    ]


class SeMeterSnapshot(ctypes.Structure):
    _fields_ = [
        ("sequence", ctypes.c_uint64),
        ("frames_processed", ctypes.c_uint64),
        ("input_peak_dbfs_l", ctypes.c_float),
        ("input_peak_dbfs_r", ctypes.c_float),
        ("output_peak_dbfs_l", ctypes.c_float),
        ("output_peak_dbfs_r", ctypes.c_float),
        ("input_rms_dbfs", ctypes.c_float),
        ("output_rms_dbfs", ctypes.c_float),
        ("applied_dynamic_gain_db", ctypes.c_float),
        ("limiter_gain_reduction_db", ctypes.c_float),
        ("input_clipped", ctypes.c_uint32),
        ("output_clipped", ctypes.c_uint32),
        ("bypassed", ctypes.c_uint32),
        ("gate_active", ctypes.c_uint32),
        ("xrun_count", ctypes.c_uint32),
        ("reserved_pad", ctypes.c_uint32),
        ("callback_last_us", ctypes.c_double),
        ("callback_max_us", ctypes.c_double),
        ("reported_latency_ms", ctypes.c_double),
    ]


METER_CALLBACK_TYPE = ctypes.CFUNCTYPE(
    None, ctypes.POINTER(SeMeterSnapshot), ctypes.c_void_p
)


def main() -> int:
    lib_path = os.path.abspath(
        os.path.join(os.path.dirname(__file__), "..", "libse_engine.so")
    )
    lib = ctypes.CDLL(lib_path)

    lib.se_engine_abi_version.restype = ctypes.c_uint32
    lib.se_engine_default_params.argtypes = [ctypes.POINTER(SeControlParams)]
    lib.se_engine_create.argtypes = [ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32]
    lib.se_engine_create.restype = ctypes.c_void_p
    lib.se_engine_destroy.argtypes = [ctypes.c_void_p]
    lib.se_engine_set_params.argtypes = [
        ctypes.c_void_p,
        ctypes.POINTER(SeControlParams),
    ]
    lib.se_engine_set_params.restype = ctypes.c_int32
    lib.se_engine_get_params.argtypes = [
        ctypes.c_void_p,
        ctypes.POINTER(SeControlParams),
    ]
    lib.se_engine_get_params.restype = ctypes.c_int32
    lib.se_engine_read_meters.argtypes = [
        ctypes.c_void_p,
        ctypes.POINTER(SeMeterSnapshot),
    ]
    lib.se_engine_read_meters.restype = ctypes.c_int32
    lib.se_engine_set_meter_callback.argtypes = [
        ctypes.c_void_p,
        METER_CALLBACK_TYPE,
        ctypes.c_void_p,
        ctypes.c_uint32,
    ]
    lib.se_engine_set_meter_callback.restype = ctypes.c_int32
    lib.se_engine_start_simulated_rt.argtypes = [ctypes.c_void_p]
    lib.se_engine_start_simulated_rt.restype = ctypes.c_int32
    lib.se_engine_stop_simulated_rt.argtypes = [ctypes.c_void_p]
    lib.se_engine_stop_simulated_rt.restype = ctypes.c_int32

    abi = lib.se_engine_abi_version()
    assert abi == 1, f"Unexpected ABI version {abi}"

    engine = lib.se_engine_create(48000, 2, 128)
    assert engine, "Failed to create SeEngine"

    received = []

    @METER_CALLBACK_TYPE
    def on_meter(snap_ptr, _user_data):
        snap = snap_ptr.contents
        received.append(
            (snap.sequence, snap.frames_processed, snap.bypassed, snap.callback_last_us)
        )

    assert lib.se_engine_set_meter_callback(engine, on_meter, None, 25) == 0
    assert lib.se_engine_start_simulated_rt(engine) == 0

    time.sleep(0.25)

    params = SeControlParams()
    lib.se_engine_default_params(ctypes.byref(params))
    params.bypass = 1
    params.output_trim_db = 5.0  # Must clamp to 0.0 dB
    assert lib.se_engine_set_params(engine, ctypes.byref(params)) == 0

    check = SeControlParams()
    assert lib.se_engine_get_params(engine, ctypes.byref(check)) == 0
    assert check.output_trim_db == 0.0, f"Expected clamped 0.0, got {check.output_trim_db}"

    time.sleep(0.15)

    snap = SeMeterSnapshot()
    assert lib.se_engine_read_meters(engine, ctypes.byref(snap)) == 0
    assert lib.se_engine_stop_simulated_rt(engine) == 0
    assert lib.se_engine_set_meter_callback(engine, METER_CALLBACK_TYPE(0), None, 25) == 0
    lib.se_engine_destroy(engine)

    assert len(received) >= 8, f"Too few async callbacks: {len(received)}"
    assert any(r[2] == 0 for r in received), "Expected active processing frames"
    assert any(r[2] == 1 for r in received), "Expected bypassed frames"
    print(
        f"[PASS] FFI ctypes boundary: abi=v{abi}, callbacks={len(received)}, "
        f"final_frames={snap.frames_processed}, cb_max_us={snap.callback_max_us:.2f}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
