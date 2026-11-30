import copy
import json
from pathlib import Path
import struct
import unittest
from unittest.mock import patch

import test_engine_legacy_held_carrier_reference as held_tests
from engine_legacy_held_carrier_occlusion import (
    DEPTH_FILE, DEPTH_STAGE, DEPTH_TOLERANCE, EXTENT, FP_MVP_TOLERANCE,
    OBSERVATION_KEYS, OCCLUSION_REQUEST, Hit, body_source_triangles,
    choose_probes, three_spread, verify_capture, verify_field_prefix,
)
from engine_legacy_fp_reference import projected_triangles
from test_engine_legacy_loose_reference import constant_png


IDENTITY = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
PROFILE_NAMES = ("prior", "snapshot", "setup", "read", "restore", "post_snapshot")


class LegacyHeldCarrierOcclusionTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        inputs = type("SourceCarrierFixture", (held_tests.LegacyHeldCarrierReferenceTest,), {})
        inputs.setUpClass()
        cls.addClassCleanup(inputs.doClassCleanups)
        cls.fixture_path = inputs.fixture_path
        cls.png_path = inputs.png_path
        cls.report_path = inputs.root / "native.json"
        cls.depth_path = inputs.root / DEPTH_FILE
        cls.report = copy.deepcopy(inputs.raw_report)
        cls.report["request"] = OCCLUSION_REQUEST
        frame, = cls.report["frames"]
        audit = frame["legacy_held_carrier"]
        audit["actor_range"] = [29, 33]
        ids = {key: frame[key] if key != "item_instance" else audit[key] for key in OBSERVATION_KEYS}
        body = {**ids, "queue_index": 29, "kind": "skeletal_mesh", "mesh_hash": 761,
                "positions": [[-.05, -.07, -.45], [.05, -.07, -.45], [-.05, .07, -.45], [.05, .07, -.45]],
                "indices": [0, 1, 2, 2, 1, 3], "index_count": 6, "issues": 1,
                "program": 84, "texture": 118, "submitted_texture": 118, "uniforms_present": True,
                "submitted_mvp": list(IDENTITY), "bound_mvp": list(IDENTITY), "depth_test": True,
                "depth_write": True, "depth_func": 0x0201, "face_cull": False,
                "cull_face_mode": 0x0405, "front_face": 0x0901}

        def no_error():
            return {"codes": [], "truncated": False}

        pack = {"read_framebuffer": 0, "pixel_pack_buffer": 3, "pack_alignment": 8, "pack_row_length": 11,
                "pack_skip_rows": 2, "pack_skip_pixels": 3, "pack_swap_bytes": 1}
        width, height = EXTENT
        depth = {**ids, "stage": DEPTH_STAGE, "file": DEPTH_FILE, "format": "f32-le-bottom-up",
                 "viewport": [0, 0, width, height], "framebuffer": 0, "read_framebuffer": 0,
                 "context_profile_mask": 1, "context_core": True, "samples": 0, "sample_buffers": 0,
                 "depth_bits": 24, "component_type": 0x8C17, "depth_range": [0, 1], "clear_depth": 1,
                 "bytes": width * height * 4, "float_bytes": 4,
                 "gl_errors": {"prior": no_error(), "profile": no_error()},
                 "readback": {"before": dict(pack), "after": dict(pack), "before_observed": True,
                              "after_observed": True, "setup_attempted": True, "read_attempted": True,
                              "restore_attempted": True, "state_restored": True, "accepted": True,
                              "receipt_inline_bytes": 544,
                              "errors": {key: no_error() for key in PROFILE_NAMES}}}
        occlusion = {**ids, "body_range": [29, 30], "body": [body], "depth": depth}
        audit["occlusion"] = occlusion

        fixture = json.loads(cls.fixture_path.read_bytes())
        _, _, geom, draws, _ = verify_field_prefix(cls.report, fixture, cls.fixture_path)
        held = [(30 + i, tri) for i, (source, draw) in enumerate(zip(geom, draws, strict=True))
                for tri in projected_triangles([source], [draw], width, height)]
        actor = body_source_triangles(audit, occlusion, width, height)
        cls.visible, cls.foreground, _ = choose_probes(held, actor, width, height)
        payload = bytearray(struct.pack("<f", 1.0) * (width * height))
        for (x, y), hit in cls.visible + [cls.foreground[:2]]:
            struct.pack_into("<f", payload, (y * width + x) * 4, hit.depth)
        cls.original_depth = bytes(payload)
        cls.depth_path.write_bytes(cls.original_depth)

    def verify(self, report=None):
        raw = self.report if report is None else report
        self.report_path.write_text(json.dumps(raw), encoding="utf-8")
        return verify_capture(self.report_path, self.fixture_path)

    def reject(self, mutate, error):
        report = copy.deepcopy(self.report)
        frame, = report["frames"]
        audit = frame["legacy_held_carrier"]
        mutate(frame, audit, audit["occlusion"])
        with self.assertRaisesRegex(ValueError, error):
            self.verify(report)

    def test_full_field_visible_depth_and_three_rgb_with_distinct_nearer_body(self):
        result = self.verify()
        self.assertTrue(result["passed"])
        self.assertEqual(result["field_reference"]["carrier_channels"], (0, 12))
        self.assertEqual(result["expected_rgba"], [42, 28, 14, 255])
        self.assertEqual(result["actual_body_issues"], 1)
        self.assertEqual(result["actual_held_issues"], 3)
        control = result["foreground_control"]
        self.assertAlmostEqual(control["expected_depth"], .275)
        self.assertGreater(control["predicted_held_depth"] - control["observed_depth"], DEPTH_TOLERANCE)
        self.assertEqual(len(result["visible_probes"]), 3)
        self.assertNotIn(control["pixel_gl"], [row["pixel_gl"] for row in result["visible_probes"]])

    def test_body_geometry_and_pose_are_required_before_capture_reads(self):
        reads = []
        original = Path.read_bytes

        def track(path):
            reads.append(path.name)
            return original(path)

        with patch.object(Path, "read_bytes", track):
            self.reject(lambda f, a, o: o["body"].clear(), "missing actually issued rigid")
            self.reject(lambda f, a, o: o["body"][0]["bound_mvp"].__setitem__(12, FP_MVP_TOLERANCE * 2),
                        "actual bound MVP")
        self.assertNotIn(DEPTH_FILE, reads)
        self.assertNotIn("raw_meat.png", reads)

    def test_r1_authority_shaders_and_frame_ids_remain_gates(self):
        self.reject(lambda f, a, o: a["sample"].update(ready=False, state=1), "Computed and Ready")
        self.reject(lambda f, a, o: a["primitives"][0].update(uniform_sky_block=[1, 0]), "bound shader light")
        self.reject(lambda f, a, o: o["body"][0].update(capture_sequence=199), "body issue capture_sequence")
        self.reject(lambda f, a, o: o["depth"].update(item_instance=113), "world depth item_instance")

    def test_body_prefix_and_actual_issue_join_fail_closed(self):
        self.reject(lambda f, a, o: a.update(actor_range=[29, 34]), "unaccounted prefix or tail")
        self.reject(lambda f, a, o: o["body"][0].update(kind="skinned_mesh"), "ambiguous actual rigid body")
        self.reject(lambda f, a, o: o["body"][0].update(issues=2), "ambiguous actual rigid body")
        self.reject(lambda f, a, o: o["body"][0].update(depth_write=False), "body depth or face state")
        self.reject(lambda f, a, o: o["body"][0]["indices"].__setitem__(0, 93), "source triangle input")

    def test_supported_back_cull_with_actual_ccw_and_unsupported_source_missing(self):
        report = copy.deepcopy(self.report)
        occlusion = report["frames"][0]["legacy_held_carrier"]["occlusion"]
        body, = occlusion["body"]
        body.update(kind="textured_part", mesh_hash=0, face_cull=True)
        self.assertTrue(self.verify(report)["passed"])
        body["front_face"] = 0x0900
        with self.assertRaisesRegex(ValueError, "no projected rigid"):
            self.verify(report)

    def test_depth_profile_exact_seven_states_and_error_groups(self):
        for field, invalid in (("depth_bits", 32), ("component_type", 0x1406), ("sample_buffers", 1),
                               ("framebuffer", 2), ("viewport", [0, 1, 1600, 900])):
            with self.subTest(field=field):
                self.reject(lambda f, a, o: o["depth"].update({field: invalid}), "world depth profile")
        self.reject(lambda f, a, o: o["depth"]["readback"]["after"].update(pack_row_length=7), "after GL state")
        self.reject(lambda f, a, o: o["depth"]["gl_errors"]["profile"].update(codes=[1280]), "world depth profile GL errors")
        self.reject(lambda f, a, o: o["depth"]["readback"]["errors"]["restore"].update(truncated=True), "restore GL errors")

    def test_corrupt_depth_fails_at_fixed_visible_and_foreground_positions(self):
        for pixel, hit in self.visible[:1] + [self.foreground[:2]]:
            x, y = pixel
            with self.subTest(pixel=pixel):
                changed = bytearray(self.original_depth)
                struct.pack_into("<f", changed, (y * EXTENT[0] + x) * 4, hit.depth + 2 * DEPTH_TOLERANCE)
                try:
                    self.depth_path.write_bytes(changed)
                    with self.assertRaisesRegex(ValueError, "same-frame world D24 depth differs"):
                        self.verify()
                finally:
                    self.depth_path.write_bytes(self.original_depth)

    def test_blank_png_cannot_change_geometric_selection_or_original_outcome(self):
        original = self.png_path.read_bytes()
        positive = self.verify()
        try:
            self.png_path.write_bytes(constant_png(*EXTENT, (0, 0, 0, 255)))
            failed = self.verify()
            self.assertFalse(failed["passed"])
            self.assertEqual(failed["foreground_control"], positive["foreground_control"])
            self.assertEqual([p["pixel_gl"] for p in failed["visible_probes"]],
                             [p["pixel_gl"] for p in positive["visible_probes"]])
        finally:
            self.png_path.write_bytes(original)
        self.assertEqual(self.verify(), positive)

    def test_incomplete_payload_fails_closed(self):
        try:
            self.depth_path.write_bytes(self.original_depth[:-4])
            with self.assertRaisesRegex(ValueError, "depth payload extent mismatch"):
                self.verify()
        finally:
            self.depth_path.write_bytes(self.original_depth)

    def test_exact_spread_fallback_preserves_threshold(self):
        # The highest margin central seed cannot pair with any 24px-separated
        # vertex even though the three peripheral points form a valid set.
        hit = Hit(.5, .2, 1)
        candidates = {(0, 0): Hit(.5, .3, 1), (-14, -10): hit, (14, -10): hit, (0, 16): hit}
        self.assertEqual(set(three_spread(candidates)), set(candidates) - {(0, 0)})
        with self.assertRaisesRegex(ValueError, "fewer than three"):
            three_spread({(0, 0): hit, (20, 0): hit, (0, 20): hit})


if __name__ == "__main__":
    unittest.main()
