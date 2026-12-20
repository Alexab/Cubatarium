"""Sample Windows CPU clocks alongside a flight on the system QPC timeline.

Use the flight runner's frame timestamps, not the wall time of log writes.
% Processor Performance is relative to nominal and may exceed 100. Processor
Frequency is the separate MHz value reported by Windows, sometimes static.
Add --profile-cpu to engine_smoke_run.py --flight-timing play on Windows.
Neither measures the exact frequency experienced by a thread during a frame.
"""
import csv
import ctypes as ct
import math
import os
from pathlib import Path
import sys
import time


class CounterValue(ct.Structure):
    _fields_ = [("status", ct.c_uint32), ("value", ct.c_double)]


class CpuCounters:
    def __init__(self):
        self.api = ct.WinDLL("pdh")
        self.query = ct.c_void_p()
        self.counters = {}
        self.api.PdhAddEnglishCounterW.argtypes = [ct.c_void_p, ct.c_wchar_p, ct.c_size_t,
                                                  ct.POINTER(ct.c_void_p)]
        self.check(self.api.PdhOpenQueryW(None, 0, ct.byref(self.query)))
        try:
            self.add("frequency_mhz", "_Total", "Processor Frequency")
            self.add("performance_pct", "_Total", "% Processor Performance")
            for i in range(min(64, os.cpu_count() or 1)):
                self.add(f"performance_pct_{i}", f"0,{i}", "% Processor Performance")
            self.check(self.api.PdhCollectQueryData(self.query))
            self.last_us = time.perf_counter_ns() // 1000
        except BaseException:
            self.close()
            raise

    @staticmethod
    def check(code):
        if code:
            raise OSError(f"PDH status 0x{code & 0xffffffff:08x}")

    def add(self, name, instance, counter):
        path = rf"\Processor Information({instance})\{counter}"
        handle = ct.c_void_p()
        self.check(self.api.PdhAddEnglishCounterW(self.query, path, 0, ct.byref(handle)))
        self.counters[name] = handle

    def close(self):
        self.api.PdhCloseQuery(self.query)

    def sample(self):
        start = time.perf_counter_ns() // 1000
        self.check(self.api.PdhCollectQueryData(self.query))
        end = time.perf_counter_ns() // 1000
        now = (start + end) // 2
        row = dict(begin_us=self.last_us, end_us=now, read_us=end-start)
        self.last_us = now
        for name, handle in self.counters.items():
            value = CounterValue()
            # PDH_FMT_DOUBLE | PDH_FMT_NOCAP100 keeps turbo frequencies.
            rc = self.api.PdhGetFormattedCounterValue(handle, 0x8200, None, ct.byref(value))
            valid = not rc and value.status in (0, 1) and math.isfinite(value.value)
            row[name] = value.value if valid else None
        return row


def wait_for_flight(proc, destination):
    """Sample the flight runner from its parent without blocking game frames."""
    if destination.exists():
        raise FileExistsError(destination)
    counters = CpuCounters()
    rows = []
    try:
        while proc.poll() is None:
            time.sleep(.1)
            rows.append(counters.sample())
    finally:
        counters.close()
        if rows:
            with destination.open("x", encoding="utf-8", newline="") as stream:
                writer = csv.DictWriter(stream, fieldnames=rows[0])
                writer.writeheader()
                writer.writerows(rows)


def align(frames, samples):
    """Join QPC intervals by overlap. Do not extrapolate or fill counter gaps."""
    previous = None
    cursor = 0
    for sample in samples:
        start, end = sample["begin_us"], sample["end_us"]
        if not (0 < start < end and math.isfinite(end)) or (previous and start < previous):
            raise ValueError("invalid or overlapping CPU samples")
        previous = end
    previous = None
    for frame in frames:
        end = frame["steady_us"]
        start = end - round(frame["wall_ms"] * 1000)
        if not 0 < start < end or (previous and (
                abs(previous["steady_us"] - start) > 2 or frame["frame"] != previous["frame"] + 1)):
            raise ValueError("missing frame or inconsistent QPC interval")
        while cursor < len(samples) and samples[cursor]["end_us"] <= start:
            cursor += 1
        columns = ["frequency_mhz", "performance_pct", f"performance_pct_{int(frame['processor'])}"]
        weights = [0] * len(columns)
        sums = [0.] * len(columns)
        for i in range(cursor, len(samples)):
            row = samples[i]
            if row["begin_us"] >= end:
                break
            overlap = min(row["end_us"], end) - max(row["begin_us"], start)
            for k, name in enumerate(columns):
                value = row.get(name)
                if value is not None and math.isfinite(value) and value > 0:
                    sums[k] += value * overlap
                    weights[k] += overlap
        result = dict(frame=frame["frame"], steady_us=end)
        for k, name in enumerate(("frequency_mhz", "performance_pct", "endpoint_processor_pct")):
            result[name] = sums[k] / weights[k] if weights[k] == end - start else None
        # CPU time is quantized by Windows. Sum over long windows, never use
        # one frame's delta as an exact measure of the time spent off-CPU.
        result["main_cpu_delta_us"] = None
        if previous and previous["main_cpu_us"] >= 0 and frame["main_cpu_us"] >= 0:
            delta = frame["main_cpu_us"] - previous["main_cpu_us"]
            if delta < 0:
                raise ValueError("main thread time went backwards")
            result["main_cpu_delta_us"] = delta
        previous = frame
        yield result


def read_rows(path):
    with path.open(newline="", encoding="utf-8") as stream:
        return [{k: float(v) if v else None for k, v in row.items()} for row in csv.DictReader(stream)]


def join_profile(folder):
    frames = read_rows(folder / "flight-frames.csv")
    samples = read_rows(folder / "cpu-samples.csv")
    rows = list(align(frames, samples))
    if not rows or not any(r["performance_pct"] is not None for r in rows):
        raise ValueError("no valid CPU samples on the flight clock")
    with (folder / "cpu-frames.csv").open("x", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0])
        writer.writeheader()
        writer.writerows(rows)
    return len(rows)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("Usage: python -B tools/profile_flight_cpu.py <flight-artifact-directory>")
    print("Frames aligned:", join_profile(Path(sys.argv[1])))
