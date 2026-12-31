import copy
import json
from pathlib import Path
import shutil
import tempfile
import unittest

from engine_legacy_held_carrier_reference import (
    ASSET_FILES, EXTENT, ORIGINAL_MESH_HASHES, REQUEST, TEXEL,
    certified_target, creature_gain_from_pair, sha256, verify_capture, verify_easing,
)
from test_engine_legacy_loose_reference import ENVIRONMENT, constant_png


class LegacyHeldCarrierReferenceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(directory.cleanup)
        cls.root = Path(directory.name)
        asset = cls.root / "assets"
        (asset / "textures").mkdir(parents=True)
        original = Path(__file__).resolve().parents[1] / "models/items/raw_meat/_itemgen_reference"
        for name in ASSET_FILES[:2]:
            shutil.copyfile(original / name, asset / name)
        (asset / ASSET_FILES[2]).write_bytes(constant_png(2, 2, TEXEL))
        fixture = {"schema": "s5.04.legacy-held-carrier-native-fixture.v1", "asset_root": str(asset),
                   "runtime_model_path": str(asset / "model.gltf"), "expected_texel": TEXEL,
                   "expected_mesh_hashes": ORIGINAL_MESH_HASHES,
                   "asset_sha256": {name: sha256((asset / name).read_bytes()) for name in ASSET_FILES}}
        cls.fixture_path = cls.root / "fixture.json"
        cls.fixture_path.write_text(json.dumps(fixture), encoding="utf-8")
        ids = {"actor_id": 11, "world_epoch": 3, "streaming_frame_epoch": 103}
        field = {"cell": [-2, 2, 1], "physical": True, "ready": True, "state": 2,
                 "packed": 12 << 4, "field_incarnation": 17, "field_revision": 31}
        matrix = [1, 0, 0, 0, 0, 2.4, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
        draws = [{**ids, "item_instance": 112, "queue_index": 30+i, "mesh_hash": mesh, "index_count": 36,
                  "issues": 1, "program": 84, "texture": 113, "submitted_texture": 113,
                  "submitted_mvp": list(matrix), "bound_mvp": list(matrix), "uniforms_present": True,
                  "stamped_sky_block": [0, .62], "uniform_sky_block": [0, .62], "uniform_lit_enabled": 1,
                  "uniform_tint": [1, 1, 1, 1], "uniform_fog_factor": 0, "uniform_fog_enabled": 0,
                  "stamped_fog": 0, "uniform_fog_color": [.7, .8, 1], "uniform_env_min_ambient": .12,
                  "uniform_env_day_factor": 1, "uniform_env_night_factor": 0, "uniform_env_sky_light_scale": 1}
                 for i, mesh in enumerate(ORIGINAL_MESH_HASHES)]
        cls.raw_report = {"passed": True, "request": REQUEST, "frames": [
            {**ids, "active_item_instance": 112, "creature_generation": 7, "capture_sequence": 201,
             "id": "raw_meat", "active_item": "raw_meat", "file": "raw_meat.png", "stage": "static",
             "subject": "item", "active_count": 1, "carry_hands": 0, "physical_bodies": 0,
             "matching_body": False, "positions": {"body_origin": [-1.6, .3, 1.25]},
             "carrier_field": {**field, "body_size": [.8, 1.8, .4], "rounded_cell_solid": True},
             "legacy_held_carrier": {**ids, "item_instance": 112, "item_id": "raw_meat", "hand": "right",
                                     "creature_generation": 7, "cache_draw_frame": 198, "audit_sequence": 201,
                                     "model_path": fixture["runtime_model_path"], "observer_inline_bytes": 1024,
                                     "body_origin": [-1.6, .3, 1.25], "body_size": [.8, 1.8, .4],
                                     "body_center": [-1.6, 1.2, 1.25], "rounded_cell_solid": True,
                                     "sample": dict(field), "sample_requests": 1, "held_submissions": 1,
                                     "stamps": 3, "actor_range": [0, 34], "held_range": [30, 33],
                                     "framebuffer_srgb": False,
                                     "presentation": {"before": [0, .2], "dt": .1, "seeded_before": True,
                                                      "target": [0, .8], "eased": [0, .62]},
                                     "environment": {**ENVIRONMENT, "distance_fog": False, "fog_color": [.7, .8, 1]},
                                     "primitives": draws},
             }]}
        cls.png_path = cls.root / "raw_meat.png"
        cls.png_path.write_bytes(constant_png(*EXTENT, [42, 28, 14, 255]))

    def verify(self, report=None):
        raw = self.raw_report if report is None else report
        path = self.root / "native.json"
        path.write_text(json.dumps(raw), encoding="utf-8")
        return verify_capture(path, self.fixture_path)

    def reject(self, mutate, expected):
        report = copy.deepcopy(self.raw_report)
        frame, = report["frames"]
        mutate(frame, frame["legacy_held_carrier"])
        with self.assertRaisesRegex(ValueError, expected):
            self.verify(report)

    def test_raw_source_natural_carrier_chain_and_three_rgb_probes(self):
        result = self.verify()
        self.assertTrue(result["passed"])
        self.assertEqual(result["carrier_cell"], [-2, 2, 1])
        self.assertEqual(result["carrier_channels"], (0, 12))
        self.assertAlmostEqual(result["expected_eased"][1], .62)
        self.assertAlmostEqual(result["field_gain"], .2189)
        self.assertEqual(result["expected_rgba"], [42, 28, 14, 255])
        self.assertEqual(len(result["pixel_probes"]), 3)

    def test_authority_and_packed_channels_control(self):
        self.reject(lambda f, a: a["sample"].update(ready=False, state=1, packed=None), "Computed and Ready")
        self.reject(lambda f, a: a["sample"].update(field_revision=29), "independent current capture")
        self.reject(lambda f, a: a["sample"].update(packed=14 << 4), "independent current capture")
        self.reject(lambda f, a: a["sample"].update(cell=[-1, 2, 1]), "own body center")

    def test_reconstruct_body_center_using_current_size_and_solid_correction(self):
        frame = copy.deepcopy(self.raw_report["frames"][0])
        audit = frame["legacy_held_carrier"]
        self.assertEqual(certified_target(frame, audit)[0], [-2, 2, 1])
        audit["body_center"][0] = -1
        with self.assertRaisesRegex(ValueError, "reconstructed carrier center"):
            certified_target(frame, audit)

    def test_independently_eased_vs_initially_seeded_pair(self):
        self.assertEqual(verify_easing({"before": [0, .2], "dt": .1, "seeded_before": False,
                                        "target": [0, .8], "eased": [0, .8]}, (0, .8)), (0, .8))
        self.assertAlmostEqual(creature_gain_from_pair((0, 0), ENVIRONMENT), .096)
        self.reject(lambda f, a: a["presentation"].update(target=[0, 1]), "target light")
        self.reject(lambda f, a: a["presentation"].update(eased=[0, .8]), "source easing")

    def test_wrong_carrier_generation_frame_or_item_rejected(self):
        self.reject(lambda f, a: a.update(actor_id=52), "selected carrier actor_id")
        self.reject(lambda f, a: a.update(creature_generation=6), "creature_generation")
        self.reject(lambda f, a: a.update(audit_sequence=200), "stale carrier render")
        self.reject(lambda f, a: a["primitives"][0].update(item_instance=113), "held issue item_instance")

    def test_natural_range_and_actual_program_uniforms_reject_crossed_join(self):
        self.reject(lambda f, a: a.update(held_range=[30, 34]), "range is outside")
        self.reject(lambda f, a: a["primitives"][1].update(issues=0), "missing actual issued")
        self.reject(lambda f, a: a["primitives"][1].update(stamped_sky_block=[1, 0]), "queue stamp")
        self.reject(lambda f, a: a["primitives"][1].update(uniform_sky_block=[0, .8]), "bound shader light")
        self.reject(lambda f, a: a["primitives"][1]["bound_mvp"].__setitem__(12, .1), "actual bound MVP")

    def test_wrong_framebuffer_pixels_use_same_preselected_coordinates(self):
        pristine = self.png_path.read_bytes()
        positive = self.verify()
        try:
            self.png_path.write_bytes(constant_png(*EXTENT, (0, 0, 0, 255)))
            negative = self.verify()
            self.assertFalse(negative["passed"])
            self.assertEqual([r["pixel_gl"] for r in positive["pixel_probes"]],
                             [r["pixel_gl"] for r in negative["pixel_probes"]])
        finally:
            self.png_path.write_bytes(pristine)
        self.assertEqual(self.verify(), positive)


if __name__ == "__main__":
    unittest.main()
