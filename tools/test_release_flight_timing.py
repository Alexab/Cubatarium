import math
import unittest

from release_flight_timing import LIGHT_ORIGINS, phases, summary

LIMITS = dict(p95_ms=50, max_ms=250, above_100ms_fraction=.01)


def sample(i, ms=20, moving=1, stopped=0):
    return dict(frame=i, wall_ms=ms, forward=moving, stopped=stopped, blocked=1)


class FlightTimingTest(unittest.TestCase):
    def test_real_fps_and_nearest_rank(self):
        rows = [sample(i) for i in range(2, 20)] + [sample(20, 45), sample(21, 595)]
        result = summary(rows, LIMITS)
        self.assertAlmostEqual(result["fps"], 20)
        self.assertEqual(result["p95_ms"], 45)
        self.assertEqual(result["max_ms"], 595)
        self.assertEqual(result["over_100_ms"], 1)
        self.assertTrue(result["stutter_review"])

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
