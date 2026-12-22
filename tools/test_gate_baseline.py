"""Baseline recording and checking over synthetic flights, without a GPU."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent / "gate"))
import baseline
from test_compare_views import make_run, update, write

views = baseline.views


def make_flight(folder, run_id, *, travel=20.0, hold=15.0, slow=0, renderer="GPU A", driver="1"):
    make_run(folder, run_id)
    update(folder / "route.json", exe_sha256="e" * 64)
    write(folder / "legacy-gates.json", {"metrics": {"gl_renderer": renderer, "gl_version": driver}})
    write(folder / "smoke-verdict.json", {"components": {
        "gate_counters": {"status": "PASS"}, "route_path": {"status": "PASS"},
        "visual": {"status": "UNTESTED"}, "performance": {"status": "UNTESTED"},
        "build_provenance": {"status": "UNTESTED"}}})
    rows = ["wall_ms,forward,stopped"] + [f"{travel},1,0"] * (400 - slow) + ["80,1,0"] * slow
    # Turning at an inspection is neither travel nor the final hold.
    rows += ["500,0,0"] * 50 + [f"{hold},0,1"] * 300
    (folder / "flight-frames.csv").write_text("\n".join(rows) + "\n", encoding="utf-8")
    return folder


class GateBaselineTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.runs = [make_flight(self.root / n, n, travel=20 + i * 0.2) for i, n in enumerate("abc")]
        mock = patch.object(views, "image_ssim", return_value=0.99)
        self.score = mock.start()
        self.addCleanup(mock.stop)
        mock = patch.object(baseline, "tile_change", return_value=8.0)
        self.tile = mock.start()
        self.addCleanup(mock.stop)

    def approved(self):
        return {**baseline.record(self.runs), "approved": True}

    def test_limits_follow_the_observed_spread(self):
        result = baseline.record(self.runs)
        self.assertIs(result["approved"], False)
        self.assertEqual(self.score.call_count, 3 * 24)
        self.assertEqual(result["view_minima"], [0.98] * 24)
        self.assertAlmostEqual(result["frame_time_limits"]["travel"]["mean_ms"], 25.25)
        self.assertAlmostEqual(result["frame_time_limits"]["hold"]["p95_ms"], 18.75)
        self.assertEqual(result["tile_limits"], [25] * 24)
        self.tile.return_value = 31.0
        self.assertEqual(baseline.record(self.runs)["tile_limits"], [45] * 24)
        self.score.return_value, self.tile.return_value = 1.0, 0.0
        result = baseline.record(self.runs)
        self.assertEqual((result["view_minima"], result["tile_limits"]), ([0.995] * 24, [25] * 24))

    def test_an_unapproved_baseline_never_passes(self):
        run = make_flight(self.root / "d", "d")
        self.assertEqual(baseline.check(baseline.record(self.runs), self.runs[0], [run])["status"], "UNTESTED")
        self.assertEqual(baseline.check(self.approved(), self.runs[0], [run])["status"], "PASS")

    def test_pictures_and_frame_times_fail_on_their_own(self):
        limits = self.approved()
        slow = [make_flight(self.root / n, n, travel=26, slow=8) for n in "de"]
        result = baseline.check(limits, self.runs[0], slow[:1])
        self.assertEqual((result["status"], result["frame_times"]), ("UNTESTED", "UNTESTED"))
        result = baseline.check(limits, self.runs[0], [*slow, self.runs[1]])
        self.assertEqual((result["status"], result["pictures"], result["frame_times"]), ("FAIL", "PASS", "FAIL"))
        self.assertIn("over_50ms_percent", [row["metric"] for row in result["frame_times_over_limit"]])
        result = baseline.check(limits, self.runs[0], [slow[0], *self.runs[1:]])
        self.assertEqual((result["status"], result["frame_times"]), ("PASS", "PASS"))
        with self.assertRaisesRegex(ValueError, "given twice"):
            baseline.check(limits, self.runs[0], [slow[0], slow[0]])
        self.score.side_effect = [0.99] * 23 + [0.97]
        result = baseline.check(limits, self.runs[0], [make_flight(self.root / "f", "f")])
        self.assertEqual((result["status"], result["frame_times"]), ("FAIL", "PASS"))
        self.assertEqual([row["view"] for row in result["views_out_of_limits"]], [23])

    def test_a_small_dark_hole_fails_although_ssim_passes(self):
        limits = self.approved()
        self.tile.side_effect = [8.0] * 7 + [54.0] + [8.0] * 16
        result = baseline.check(limits, self.runs[0], [make_flight(self.root / "d", "d")])
        self.assertEqual((result["status"], result["pictures"]), ("FAIL", "FAIL"))
        self.assertEqual(result["views_out_of_limits"], [{
            "flight": str(self.root / "d"), "view": 7, "tile_change": 54.0, "limit": 25}])

    def test_reject_unstable_mixed_or_failed_flights(self):
        with self.assertRaisesRegex(ValueError, "three"):
            baseline.record(self.runs[:2])
        with self.assertRaisesRegex(ValueError, "unstable travel"):
            baseline.record([make_flight(self.root / n, n, travel=ms) for n, ms in (("1", 20), ("2", 30), ("3", 40), ("4", 41))])
        # One odd flight neither widens the limits nor stops the recording.
        odd = baseline.record([*self.runs, make_flight(self.root / "d", "d", travel=30)])
        self.assertLess(odd["frame_time_limits"]["travel"]["mean_ms"], 26)
        with self.assertRaisesRegex(ValueError, "GPUs or drivers"):
            baseline.record([*self.runs, make_flight(self.root / "e", "e", driver="2")])
        update(self.runs[1] / "route.json", exe_sha256="f" * 64)
        with self.assertRaisesRegex(ValueError, "builds"):
            baseline.record(self.runs)
        write(self.runs[1] / "smoke-verdict.json", {"components": {"gate_counters": {"status": "FAIL"}}})
        with self.assertRaisesRegex(ValueError, "not accepted"):
            baseline.record(self.runs)

    def test_reject_foreign_gpu_or_reference(self):
        limits = self.approved()
        with self.assertRaisesRegex(ValueError, "another GPU"):
            baseline.check(limits, self.runs[0], [make_flight(self.root / "f", "f", renderer="GPU B")])
        other = make_flight(self.root / "e", "e")
        capture = self.runs[0] / "captures" / "inspection_0003.png"
        capture.write_bytes(capture.read_bytes() + b"x")
        with self.assertRaisesRegex(ValueError, "not the one"):
            baseline.check(limits, self.runs[0], [other])

    def test_cli_never_overwrites_a_baseline(self):
        out = self.root / "limits.json"
        quiet = io.StringIO()
        with contextlib.redirect_stdout(quiet), contextlib.redirect_stderr(quiet):
            self.assertEqual(baseline.main(["record", str(out), *map(str, self.runs)]), 0)
            self.assertEqual(baseline.main(["record", str(out), *map(str, self.runs)]), 2)
            run = make_flight(self.root / "d", "d")
            self.assertEqual(baseline.main(["check", str(out), str(self.runs[0]), str(run)]), 2)
            update(out, approved=True)
            self.assertEqual(baseline.main(["check", str(out), str(self.runs[0]), str(run)]), 0)


if __name__ == "__main__":
    unittest.main()
