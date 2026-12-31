import copy
import json
import struct
import unittest

import test_engine_legacy_held_carrier_occlusion as prior
from engine_legacy_fp_reference import projected_triangles
from engine_legacy_physical_cargo_reference import (
    BODY_KEYS, CARGO_REQUEST, DEPTH_FILE, EXTENT, FIXTURE_SCHEMA, PHYSICAL_SIZE,
    carry_arm_triangles, geometry_probes, independently_project_cargo, source_assets, verify_capture,
)
from test_engine_legacy_loose_reference import constant_png


class LegacyPhysicalCargoReferenceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        inputs = type("CargoSourceFixture", (prior.LegacyHeldCarrierOcclusionTest,), {})
        inputs.setUpClass()
        cls.addClassCleanup(inputs.doClassCleanups)
        folder = inputs.fixture_path.parent
        cls.fixture = folder / "cargo-fixture.json"
        cls.report = folder / "cargo-native.json"
        cls.png = folder / "raw_meat-grabbed.png"
        cls.depth = folder / DEPTH_FILE
        fixture = json.loads(inputs.fixture_path.read_bytes())
        fixture["schema"] = FIXTURE_SCHEMA
        cls.fixture.write_text(json.dumps(fixture), encoding="utf-8")
        cls.raw = copy.deepcopy(inputs.report)
        cls.raw["request"] = CARGO_REQUEST
        frame, = cls.raw["frames"]
        cargo = frame.pop("legacy_held_carrier")
        frame["legacy_physical_cargo"] = cargo
        frame.update(body_id=9, item_instance=112, carrier_id=frame["actor_id"], stage="grabbed",
                     file=cls.png.name, fp_arm_backend="world_skeleton", physical_bodies=1,
                     carry_hands=1, matching_body=True, throw_charge=0, physical_size=list(PHYSICAL_SIZE),
                     ground_scale=1, model_path=fixture["runtime_model_path"],
                     view_projection=[1, 0, 0, 0, 0, 2.4, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1])
        cls.raw["physical_grab"] = {"body_id": 9, "item_instance": 112, "routed_key": "V",
                                     "before_carrier_id": 0, "after_carrier_id": frame["actor_id"],
                                     "body_position": [0, 0, 1]}
        ids = {key: frame[key] for key in BODY_KEYS}
        cargo.update(ids, admissions=1, actor_range=[29, 30], cargo_range=[32, 35],
                     body_position=[0, 0, 0], rounded_cell_solid=False)
        cargo["sample"]["cell"] = [0, 0, 0]
        frame["cargo_field"] = {**cargo["sample"], "body_position": [0, 0, 0], "rounded_cell_solid": False}
        geometry, _ = source_assets(fixture, folder)
        mvp = independently_project_cargo(geometry, frame, frame["cargo_field"]["body_position"])
        for i, draw in enumerate(cargo["primitives"], 32):
            draw.update(ids, queue_index=i, submitted_mvp=list(mvp), bound_mvp=list(mvp),
                        stamped_sky_block=[0, .8], uniform_sky_block=[0, .8])
        occlusion = cargo["occlusion"]
        occlusion.update(ids)
        occlusion["depth"].update(ids, file=DEPTH_FILE)
        for row in occlusion["body"]:
            row.update(ids)
        width, height = EXTENT
        mask = carry_arm_triangles(cargo, occlusion, width, height)
        projected = [(i, tri) for i, form in enumerate(geometry, 32)
                     for tri in projected_triangles([form], [{"mvp": mvp}], width, height)]
        cls.probes, cls.control, _ = geometry_probes(projected, mask, width, height)
        payload = bytearray(struct.pack("<f", 1.0) * (width * height))
        for (x, y), hit in cls.probes + [cls.control[:2]]:
            struct.pack_into("<f", payload, (y*width + x)*4, hit.depth)
        cls.depth.write_bytes(payload)
        cls.png.write_bytes(constant_png(width, height, (54, 36, 18, 255)))

    def verify(self, raw=None):
        self.report.write_text(json.dumps(self.raw if raw is None else raw), encoding="utf-8")
        return verify_capture(self.report, self.fixture)

    def reject(self, mutate, message):
        raw = copy.deepcopy(self.raw)
        frame, = raw["frames"]
        mutate(raw, frame, frame["legacy_physical_cargo"])
        with self.assertRaisesRegex(ValueError, message):
            self.verify(raw)

    def test_own_field_and_source_pose_depth_rgb_are_joined(self):
        result = self.verify()
        self.assertTrue(result["passed"])
        self.assertEqual(result["own_cell"], [0, 0, 0])
        self.assertEqual(result["channels"], (0, 12))
        self.assertAlmostEqual(result["field_gain"], .281)
        self.assertEqual(result["expected_rgba"], [54, 36, 18, 255])
        self.assertEqual(len(result["visible_probes"]), 3)
        self.assertEqual(result["actor_range"], [29, 30])
        self.assertEqual(result["cargo_range"], [32, 35])
        self.assertAlmostEqual(result["foreground_control"]["expected_depth"], .275)

    def test_routed_grab_requires_same_body_and_original_instance(self):
        self.reject(lambda r, f, a: r["physical_grab"].update(before_carrier_id=13), "transition from loose")
        self.reject(lambda r, f, a: r["physical_grab"].update(item_instance=40), "routed V grab item_instance")
        self.reject(lambda r, f, a: f.update(stage="windup"), "selected ordinary carried body")

    def test_no_stale_or_adapted_carrier_field(self):
        self.reject(lambda r, f, a: a.update(sample_requests=0), "own-field request")
        self.reject(lambda r, f, a: a["sample"].update(ready=False, state=1, packed=None), "Computed/Ready")
        self.reject(lambda r, f, a: a["sample"].update(cell=[0, 1, 0]), "another cell")
        self.reject(lambda r, f, a: a["sample"].update(field_revision=12), "current capture authority")

    def test_default_pair_no_longer_accepted(self):
        self.reject(lambda r, f, a: a["primitives"][0].update(uniform_sky_block=[1, 0]), "bound shader light")
        self.reject(lambda r, f, a: a["primitives"][0].update(stamped_sky_block=[1, 0]), "queue stamp")
        self.reject(lambda r, f, a: a.update(cargo_range=[27, 30]), "appended after")

    def test_actual_pose_must_match_body_position_and_independent_geometry(self):
        def move_both(_report, _frame, audit):
            for draw in audit["primitives"]:
                for key in ("bound_mvp", "submitted_mvp"):
                    draw[key][12] += .1
        self.reject(move_both, "presentation MVP")
        self.reject(lambda r, f, a: f.update(physical_size=[.95, .1, .16]), "physical raw_meat profile")

    def test_new_depth_sidecar_keeps_shared_restore_and_identity_guards(self):
        self.reject(lambda r, f, a: a["occlusion"]["depth"].update(file="tp-held-carrier.depth-f32"), "depth sidecar")
        self.reject(lambda r, f, a: a["occlusion"]["depth"].update(body_id=10), "cargo depth body relation")
        self.reject(lambda r, f, a: a["occlusion"]["depth"]["readback"]["after"].update(pack_row_length=12), "after GL state")

    def test_actual_carry_arm_can_cross_near_plane_without_disappearing(self):
        cargo = copy.deepcopy(self.raw["frames"][0]["legacy_physical_cargo"])
        occlusion = cargo["occlusion"]
        occlusion["body"][0]["positions"][0][2] = -1.4
        triangles = carry_arm_triangles(cargo, occlusion, *EXTENT)
        self.assertTrue(triangles)
        self.assertTrue(all(-1.0000001 <= p[2] <= 1.0000001 for _, t in triangles for p in t[:3]))
        self.assertTrue(any(abs(p[2] + 1.) < 1e-10 for _, t in triangles for p in t[:3]))

    def test_one_rgb_change_does_not_change_source_depth_selection(self):
        baseline = self.verify()
        original = self.png.read_bytes()
        try:
            self.png.write_bytes(constant_png(*EXTENT, (0, 0, 0, 255)))
            rejection = self.verify()
            self.assertFalse(rejection["passed"])
            self.assertEqual([p["pixel_gl"] for p in rejection["visible_probes"]],
                             [p["pixel_gl"] for p in baseline["visible_probes"]])
        finally:
            self.png.write_bytes(original)
        self.assertEqual(self.verify(), baseline)


if __name__ == "__main__":
    unittest.main()
