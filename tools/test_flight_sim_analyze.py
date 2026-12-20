"""Compatibility checks for the two near-mesh telemetry formats."""

import json
import tempfile
import unittest
from pathlib import Path

from flight_sim_analyze import analyze


class NearMeshTelemetryTest(unittest.TestCase):
    def report(self, *samples):
        periods = [{"kind": "period", **sample} for sample in samples]
        # Two warmup periods and an event must not inflate steady-period counts.
        rows = [periods[0], periods[0], {"kind": "visual_holes_enter"}, *periods]
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "perf.jsonl"
            path.write_text("\n".join(map(json.dumps, rows)), encoding="utf-8")
            return analyze(path, stop_tail_periods=2)

    def test_return_route_keeps_excursion_and_net_displacement(self):
        report = self.report(*[dict(focus_cx=x, focus_cz=-2) for x in (4, -15, 4)])
        self.assertEqual(report["metrics"]["chunks_traveled"], 19)
        self.assertEqual(report["metrics"]["chunks_displacement"], 0)
        self.assertTrue(report["gates"]["chunks_traveled_ge_3"])
        self.assertFalse(self.report(dict(focus_cx=4, focus_cz=4), {}, {})["gates"]["chunks_traveled_ge_3"])

    def test_idle_opaque_churn_separates_turns_from_still_frames(self):
        poses = [[1, 2, 3, 0, 0, 1], [1, 2, 3, 0, 0, -1]]
        counts = [10, 500, 530]
        samples = [dict(focus_cx=1, focus_cz=2, opaque_cmd_on=n) for n in counts]
        self.assertEqual(self.report(*samples)["metrics"]["opaque_idle_churn_max"], 520)
        for i, sample in enumerate(samples):
            sample["view_pose"] = poses[min(i, 1)]
        metrics = self.report(*samples)["metrics"]
        self.assertEqual(metrics["opaque_same_column_churn_max"], 520)
        self.assertEqual(metrics["opaque_idle_churn_max"], 30)

    def test_same_section_miss_streak_resets_on_retarget_and_unknown(self):
        sample = dict(focus_missing_mesh=1, miss_cx=-6, miss_cy=4, miss_cz=-6)
        metrics = self.report(sample, sample, dict(sample, miss_cy=2),
                              dict(sample, focus_missing_mesh_unknown=1), sample)["metrics"]
        self.assertEqual(metrics["miss_same_section_max_run_periods"], 2)
        self.assertEqual(metrics["miss_stuck_max_run_sec"], 10)

    def test_preload_and_inner_census_are_independent_of_witness(self):
        sample = dict(mesh_radius_census_valid=1, focus_missing_mesh=1,
                      focus_missing_mesh_rd=0, focus_missing_mesh_rd_plus_one=1,
                      focus_missing_mesh_unknown=0, focus_visual_missing_mesh_n=4,
                      focus_visual_missing_mesh_rd_n=1, focus_visual_missing_mesh_rd_plus_one_n=3,
                      unfinished_visual=5, unfinished_visual_rd_n=2, unfinished_visual_rd_plus_one_n=3)
        held = dict(sample, focus_missing_mesh_rd_plus_one=0, focus_missing_mesh_unknown=1)
        metrics = self.report({}, sample, held, dict(sample, mesh_radius_census_valid=0))["metrics"]
        self.assertEqual(metrics["mesh_radius_census_samples"], 2)
        self.assertEqual(metrics["mesh_radius_census_invalid_n"], 1)
        self.assertEqual(metrics["focus_missing_mesh_rd_rate"], 0)
        self.assertEqual(metrics["focus_missing_mesh_rd_plus_one_rate"], 2 / 3)
        self.assertEqual(metrics["focus_missing_mesh_rd_plus_one_max_run_periods"], 1)
        self.assertEqual(metrics["focus_missing_mesh_rd_max_run_periods"], 0)
        self.assertEqual(metrics["focus_visual_missing_mesh_rd_n_max"], 1)
        self.assertEqual(metrics["focus_visual_missing_mesh_rd_plus_one_n_max"], 3)
        self.assertEqual(metrics["post_stop_mesh_radius_census_samples"], 1)
        self.assertEqual(metrics["post_stop_focus_missing_mesh_unknown_rate"], 0.5)
        self.assertEqual(metrics["post_stop_unfinished_visual_rd_n_max"], 2)

    def test_incomplete_or_legacy_census_is_not_zero(self):
        metrics = self.report({"focus_missing_mesh": 1}, {"mesh_radius_census_valid": 1},
                              {"mesh_radius_census_valid": 0})["metrics"]
        self.assertEqual(metrics["mesh_radius_census_samples"], 0)
        self.assertEqual(metrics["mesh_radius_census_invalid_n"], 2)
        self.assertIsNone(metrics["focus_visual_missing_mesh_rd_n_max"])
        self.assertIsNone(metrics["post_stop_focus_missing_mesh_rd_rate"])
        self.assertIsNone(metrics["focus_missing_mesh_rd_plus_one_max_run_periods"])

    def test_missing_geometry_and_repair_pressure_are_independent(self):
        report = self.report(
            {"visual_holes": 1, "near_mesh_repair_pressure": 0},
            {"visual_holes": 0, "near_mesh_repair_pressure": 1},
            {"visual_holes": 0, "near_mesh_repair_pressure": 1},
            {"visual_holes": 0, "near_mesh_repair_pressure": 1},
        )
        metrics = report["metrics"]
        self.assertEqual(metrics["visual_holes_positive_n"], 1)
        self.assertEqual(metrics["visual_holes_rate"], 0.25)
        self.assertEqual(metrics["near_mesh_repair_pressure_positive_n"], 3)
        self.assertEqual(metrics["near_mesh_repair_pressure_rate"], 0.75)
        self.assertEqual(metrics["post_stop_near_mesh_repair_pressure_rate"], 1)
        self.assertEqual(metrics["post_stop_visual_holes_positive_n"], 0)
        self.assertFalse(report["gates"]["visual_holes_rate_le_0_10"])
        self.assertTrue(report["gates_stop"]["post_stop_visual_holes_zero"])
        semantics = report["visual_hole_signal_semantics"]
        self.assertIn("two horizontal chunks", semantics)
        self.assertIn("underfeet", semantics)
        self.assertIn("not direct framebuffer", semantics)
        self.assertNotIn("hysteresis", semantics)
        self.assertIn("hysteresis", report["near_mesh_repair_pressure_signal_semantics"])

    def test_legacy_holes_remain_a_proxy(self):
        for key in ("visual_holes", "near_focus_holes"):
            with self.subTest(key=key):
                report = self.report({key: 1}, {key: 0}, {key: 0}, {key: 0})
                metrics = report["metrics"]
                self.assertEqual(report["visual_hole_key"], key)
                self.assertIn("hysteresis", report["visual_hole_signal_semantics"])
                self.assertEqual(metrics["visual_holes_rate"], 0.25)
                self.assertEqual(metrics["near_mesh_repair_pressure_samples"], 0)
                self.assertIsNone(metrics["near_mesh_repair_pressure_positive_n"])
                self.assertIsNone(metrics["near_mesh_repair_pressure_rate"])

    def test_mixed_logs_do_not_treat_missing_pressure_as_zero(self):
        report = self.report(
            {"visual_holes": 1},
            {"visual_holes": 0, "near_mesh_repair_pressure": 1},
            {"visual_holes": 0, "near_mesh_repair_pressure": 0},
        )
        self.assertIn("mixed schemas", report["visual_hole_signal_semantics"])
        self.assertEqual(report["metrics"]["near_mesh_repair_pressure_samples"], 2)
        self.assertEqual(report["metrics"]["near_mesh_repair_pressure_rate"], 0.5)

    def test_pressure_cannot_supply_missing_coverage(self):
        report = self.report(*[{"near_mesh_repair_pressure": 0}] * 4)
        self.assertEqual(report["metrics"]["near_mesh_repair_pressure_positive_n"], 0)
        self.assertIsNone(report["metrics"]["visual_holes_positive_n"])
        self.assertFalse(report["gates"]["visual_holes_sample_coverage_ge_0_95"])


if __name__ == "__main__":
    unittest.main()
