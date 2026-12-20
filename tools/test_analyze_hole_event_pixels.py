"""Verify joins across the legacy and split coverage/repair telemetry."""
import json
from pathlib import Path
import tempfile
import unittest

from analyze_hole_event_pixels import analyze, EVENT_PIXEL_FLAG


def event(**fields):
    return dict(kind="visual_holes_enter", frame_epoch=10, movement_speed=4.5,
                miss_cx=-5, miss_cy=3, miss_cz=1, near_focus_hole_probe_result=1,
                miss_screen_ray_candidate=1, **fields)


def ray(epoch, chunk, pixel):
    x, y, z = chunk
    return dict(kind="screen_ray_candidate_trace", frame_epoch=epoch, cx=x, cy=y, cz=z,
                screen_ray_selected=1, screen_ray_row=0, screen_ray_x=pixel + .5,
                screen_ray_y=9.5)


def pixel(epoch, x, source=10):
    return dict(kind="renderer_pixel_probe", frame_epoch=epoch,
                renderer_pixel_probe_event_frame_epoch=source,
                renderer_pixel_probe_trigger_flags=EVENT_PIXEL_FLAG,
                renderer_pixel_x=x, renderer_pixel_y=70, renderer_pixel_rgba=0x102030FF)


class HolePixelsTest(unittest.TestCase):
    def report(self, *rows):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "perf.jsonl"
            path.write_text("\n".join(map(json.dumps, rows)), encoding="utf-8")
            return analyze(path)

    def test_legacy_miss_chunk_and_delayed_pixel(self):
        result = self.report(event(), ray(10, (-5, 3, 1), 11),
                             ray(11, (-5, 3, 1), 12), pixel(11, 12))
        record, = result["events"]
        self.assertEqual(record["miss_chunk"], [-5, 3, 1])
        self.assertNotIn("repair_miss_chunk", record)
        self.assertEqual(record["pixel_capture_epoch_deltas"], [1])
        self.assertEqual(record["selected_ray_rows_for_miss_chunk"], 1)
        self.assertEqual(record["matched_pixel_samples"][0]["pixel_x"], 12)
        self.assertEqual(result["counts"]["query_miss_and_screen_ray_candidate_events"], 1)

    def test_new_coverage_and_repair_are_different(self):
        result = self.report(
            event(visual_hole_cx=0, visual_hole_cy=0, visual_hole_cz=0,
                  near_mesh_repair_pressure=1),
            ray(10, (-5, 3, 1), 12), ray(10, (0, 0, 0), 24),
            pixel(10, 12), pixel(10, 24))
        record, = result["events"]
        self.assertEqual(record["miss_chunk"], [0, 0, 0])
        self.assertEqual(record["repair_miss_chunk"], [-5, 3, 1])
        self.assertEqual(record["miss_chunk_source"], "visual_hole")
        sample, = record["matched_pixel_samples"]
        self.assertEqual(sample["candidate_chunk"], [0, 0, 0])
        self.assertEqual(sample["pixel_x"], 24)
        self.assertEqual(result["counts"]["query_miss_and_screen_ray_candidate_events"], 0)

    def test_new_witness_missing_never_falls_back_to_repair(self):
        for fields in (dict(near_mesh_repair_pressure=1), dict(visual_hole_cx=-5),
                       dict(visual_hole_cx=-5, visual_hole_cy=3, visual_hole_cz=True)):
            with self.subTest(fields=fields):
                result = self.report(event(**fields), ray(10, (-5, 3, 1), 12), pixel(10, 12))
                record, = result["events"]
                self.assertIsNone(record["miss_chunk"])
                self.assertEqual(record["miss_chunk_source"], "unavailable")
                self.assertEqual(record["matched_pixel_samples"], [])

    def test_pressure_event_and_its_pixels_cannot_supply_a_hole_match(self):
        repair = event()
        repair.update(kind="near_mesh_repair_pressure_enter", frame_epoch=11)
        result = self.report(
            event(visual_hole_cx=-5, visual_hole_cy=3, visual_hole_cz=1, near_mesh_repair_pressure=0),
            repair, ray(12, (-5, 3, 1), 12), pixel(12, 12, source=11), pixel(12, 30))
        self.assertEqual(result["counts"]["visual_holes_enter_events"], 1)
        self.assertEqual(result["counts"]["exact_selected_ray_pixel_matches"], 0)
        self.assertEqual(result["events"][0]["event_pixel_rows"], 1)


if __name__ == "__main__":
    unittest.main()
