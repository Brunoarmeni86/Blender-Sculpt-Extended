# SPDX-License-Identifier: GPL-2.0-or-later
"""Record wall time and sampled direct Blender working-set peaks."""
import subprocess
import sys
import time

if sys.platform == "win32":
    import ctypes
    from ctypes import wintypes

    class ProcessMemoryCounters(ctypes.Structure):
        _fields_ = [
            ("cb", wintypes.DWORD),
            ("page_fault_count", wintypes.DWORD),
            ("peak_working_set_size", ctypes.c_size_t),
            ("working_set_size", ctypes.c_size_t),
            ("quota_peak_paged_pool_usage", ctypes.c_size_t),
            ("quota_paged_pool_usage", ctypes.c_size_t),
            ("quota_peak_nonpaged_pool_usage", ctypes.c_size_t),
            ("quota_nonpaged_pool_usage", ctypes.c_size_t),
            ("pagefile_usage", ctypes.c_size_t),
            ("peak_pagefile_usage", ctypes.c_size_t),
        ]

    get_process_memory_info = ctypes.WinDLL("psapi.dll").GetProcessMemoryInfo
    get_process_memory_info.argtypes = (
        wintypes.HANDLE, ctypes.POINTER(ProcessMemoryCounters), wintypes.DWORD)
    get_process_memory_info.restype = wintypes.BOOL


def run_native(command, *, stream, env, timeout, telemetry):
    """Run one Blender subprocess with the same timeout and merged output."""
    start = time.monotonic()
    peak = None
    samples = 0
    try:
        if sys.platform != "win32":
            return subprocess.run(command, env=env, stdout=stream, stderr=subprocess.STDOUT,
                                  timeout=timeout, check=False).returncode
        with subprocess.Popen(command, env=env, stdout=stream, stderr=subprocess.STDOUT) as proc:
            counters = ProcessMemoryCounters()
            counters.cb = ctypes.sizeof(counters)
            deadline = start + timeout
            try:
                while True:
                    # CPython Popen keeps the Windows process handle valid until
                    # the Popen object is released, including while it is exiting.
                    if get_process_memory_info(int(proc._handle), ctypes.byref(counters), counters.cb):
                        if counters.peak_working_set_size > 0:
                            samples += 1
                            peak = max(peak or 0, counters.peak_working_set_size)
                    remaining = deadline - time.monotonic()
                    if remaining <= 0:
                        raise subprocess.TimeoutExpired(command, timeout)
                    try:
                        return proc.wait(timeout=min(remaining, 0.25))
                    except subprocess.TimeoutExpired:
                        continue
            except BaseException:
                proc.kill()
                proc.wait()
                raise
    finally:
        telemetry.update(seconds=round(time.monotonic() - start, 3),
                         peak_working_set_bytes=peak, memory_samples=samples)
