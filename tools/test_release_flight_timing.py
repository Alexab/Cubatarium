import math
import unittest

from release_flight_timing import LIGHT_ORIGINS, phases, summary

LIMITS = dict(p95_ms=50, max_ms=250, above_100ms_fraction=.01)


def sample(i, ms=20, moving=1, stopped=0):
    return dict(frame=i, wall_ms=ms, forward=moving, stopped=stopped, blocked=1)


def mesh_sample(i, **changes):
    row = dict(sample(i), mesh_radius_census_valid=1, missing=1,
               focus_missing_mesh_rd=0, focus_missing_mesh_rd_plus_one=1,
               focus_missing_mesh_unknown=0, focus_visual_missing_mesh_rd_n=1,
               focus_visual_missing_mesh_rd_plus_one_n=0, unfinished_visual_rd_n=2,
               unfinished_visual_rd_plus_one_n=1)
    return {**row, **changes}


class FlightTimingTest(unittest.TestCase):
    def test_real_fps_and_nearest_rank(self):
        rows = [sample(i) for i in range(2, 20)] + [sample(20, 45), sample(21, 595)]
        result = summary(rows, LIMITS)
        self.assertAlmostEqual(result["fps"], 20)
        self.assertEqual(result["p95_ms"], 45)
        self.assertEqual(result["max_ms"], 595)
        self.assertEqual(result["over_100_ms"], 1)
        self.assertTrue(result["stutter_review"])
        self.assertNotIn("mesh_radius", result)

    def test_radius_counts_and_repair_witness_use_independent_samples(self):
        rows = [mesh_sample(2, census_calls=3, census_hits=2, census_full=1, census_incremental=2),
                mesh_sample(3, census_calls=1, census_hits=1, census_full=0, census_incremental=1),
                mesh_sample(4, census_calls=1, census_hits=0, census_full=0, census_incremental=1,
                            focus_visual_missing_mesh_rd_n=0,
                            focus_visual_missing_mesh_rd_plus_one_n=1),
                mesh_sample(5, census_calls=0, census_hits=0, census_full=0, census_incremental=0,
                            mesh_radius_census_valid=0, focus_missing_mesh_rd_plus_one=0,
                            focus_missing_mesh_unknown=1)]
        result = summary(rows, LIMITS)["mesh_radius"]
        self.assertEqual((result["valid_frames"], result["invalid_frames"]), (3, 1))
        self.assertEqual(result["unknown_witness_frames"], 1)
        self.assertEqual(result["rd"], dict(witness_frames=0, missing_frames=2,
                         max_missing_columns=1, missing_with_refresh_frames=1,
                         missing_without_refresh_frames=1))
        self.assertEqual(result["rd_plus_one"]["witness_frames"], 3)
        self.assertEqual(result["rd_plus_one"]["missing_frames"], 1)
        self.assertEqual(result["rd_plus_one"]["missing_without_refresh_frames"], 0)

    def test_missing_coverage_is_not_a_clean_frame(self):
        result = summary([mesh_sample(2, mesh_radius_census_valid=0)], LIMITS)["mesh_radius"]
        self.assertIsNone(result["rd"]["missing_frames"])
        self.assertIsNone(result["rd_plus_one"]["max_missing_columns"])
        self.assertEqual(result["rd_plus_one"]["witness_frames"], 1)
        older = summary([mesh_sample(2)], LIMITS)["mesh_radius"]
        self.assertNotIn("missing_with_refresh_frames", older["rd"])

    def test_invalid_mesh_counters(self):
        for bad in (dict(missing=0), dict(focus_missing_mesh_rd=1, missing=2),
                    dict(mesh_radius_census_valid=2), dict(focus_visual_missing_mesh_rd_n=3),
                    dict(focus_visual_missing_mesh_rd_plus_one_n=.5), dict(census_full=0),
                    dict(census_calls=0, census_hits=0, census_full=1, census_incremental=-1),
                    dict(census_calls=2, census_hits=0, census_full=1, census_incremental=0),
                    dict(census_calls=1, census_hits=1, census_full=1, census_incremental=0)):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                summary([mesh_sample(2, **bad)], LIMITS)

    def test_blocked_forward_counts_and_stop_is_separate(self):
        rows = [sample(2, 50, 0), sample(3, 5001), sample(4, 20, 0, 1)]
        group = phases(rows, 4)
        self.assertEqual(group["motion"], rows[1:2])
        self.assertEqual(group["stop"], rows[2:])
        self.assertEqual(group["other"], rows[:1])

    def test_light_columns_are_disjoint_and_cover_nonreused_edits(self):
        row = dict(sample(2), columns=3, reused=1, relight_ms=8)
        row.update({name + suffix: 0 for name in LIGHT_ORIGINS for suffix in ("_calls", "_ms")})
        row.update(light_near_level_calls=1, light_near_level_ms=5,
                   light_far_geometry_calls=1, light_far_geometry_ms=3)
        self.assertEqual(phases([row], 2)["motion"], [row])
        for bad in (dict(columns=4), dict(light_near_level_ms=6),
                    dict(light_ring_level_ms=.1, relight_ms=10), dict(light_far_geometry_ms=-1)):
            with self.assertRaises(ValueError):
                phases([{**row, **bad}], 2)

    def test_gaps_and_invalid_samples(self):
        for rows in ([sample(2)], [sample(2), sample(4)], [sample(2), sample(3, math.nan)],
                     [sample(2), sample(3, 0)], [sample(2, 10, 0, 1), sample(3)]):
            with self.assertRaises(ValueError):
                phases(rows, 3)


if __name__ == "__main__":
    unittest.main()
