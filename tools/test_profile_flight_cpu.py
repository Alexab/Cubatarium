"""Cross-platform checks for the optional Windows flight profile."""
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch, Mock

import profile_flight_cpu as cpu


def sample(start, end, value=120):
    return dict(begin_us=start, end_us=end, performance_pct=value,
                frequency_mhz=2000, performance_pct_2=165)


def frame(n, end, cpu_time=0):
    return dict(frame=n, steady_us=end, wall_ms=10, processor=2, main_cpu_us=cpu_time)


class CpuProfileTest(unittest.TestCase):
    def test_overlap_preserves_boost(self):
        rows = list(cpu.align([frame(2, 20000), frame(3, 30000, 15625)],
                              [sample(500, 12500, 50), sample(12500, 30000, 150)]))
        self.assertEqual([r["performance_pct"] for r in rows], [125, 150])
        self.assertEqual(rows[1]["endpoint_processor_pct"], 165)
        self.assertEqual(rows[1]["frequency_mhz"], 2000)
        self.assertIsNone(rows[0]["main_cpu_delta_us"])
        self.assertEqual(rows[1]["main_cpu_delta_us"], 15625)

    def test_no_interpolation(self):
        for samples in ([], [sample(10001, 20000)], [sample(10000, 19999)],
                        [sample(10000, 12000), sample(12001, 20000)]):
            row, = cpu.align([frame(2, 20000)], samples)
            self.assertIsNone(row["performance_pct"])

    def test_independent_invalid_counters(self):
        for unavailable in (None, float('nan'), 0, -1):
            s = sample(10000, 20000)
            s["frequency_mhz"] = unavailable
            del s["performance_pct_2"]
            row, = cpu.align([frame(2, 20000)], [s])
            self.assertEqual(row["performance_pct"], 120)
            self.assertIsNone(row["endpoint_processor_pct"])
            self.assertIsNone(row["frequency_mhz"])

    def test_cpu_time_missing_and_recovery(self):
        frames = [frame(n, n*10000, t) for n, t in enumerate([20, -1, 50, 50], 2)]
        self.assertEqual([r["main_cpu_delta_us"] for r in cpu.align(frames, [])],
                         [None, None, None, 0])

    def test_reject_bad_intervals(self):
        for samples in ([sample(20, 20)], [sample(20, 30), sample(29, 40)],
                        [sample(20, 30), sample(5, 15)]):
            with self.assertRaises(ValueError):
                list(cpu.align([], samples))
        for bad in (frame(4, 30000), frame(3, 30010), frame(3, 30000, 50)):
            with self.assertRaises(ValueError):
                list(cpu.align([frame(2, 20000, 100), bad], []))

    def test_join_different_clocks_refused_and_no_overwrite(self):
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d)
            (folder / "flight-frames.csv").write_text(
                "frame,steady_us,wall_ms,processor,main_cpu_us\n2,20000,10,2,100\n")
            csv = folder / "cpu-samples.csv"
            header = "begin_us,end_us,performance_pct\n"
            csv.write_text(header + "30000,40000,120\n")
            with self.assertRaisesRegex(ValueError, "no valid CPU"):
                cpu.join_profile(folder)
            csv.write_text(header + "10000,20000,120\n")
            self.assertEqual(cpu.join_profile(folder), 1)
            with self.assertRaises(FileExistsError):
                cpu.join_profile(folder)

    @patch.object(cpu.time, "sleep")
    @patch.object(cpu, "CpuCounters")
    def test_query_failure_keeps_samples_and_closes(self, counters, sleep):
        proc = Mock()
        proc.poll.return_value = None
        counters.return_value.sample.side_effect = [sample(10, 20), OSError()]
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "cpu-samples.csv"
            with self.assertRaises(OSError):
                cpu.wait_for_flight(proc, path)
            counters.return_value.close.assert_called_once()
            self.assertEqual(cpu.read_rows(path), [sample(10, 20)])
