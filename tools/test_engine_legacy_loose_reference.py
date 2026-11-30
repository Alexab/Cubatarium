import copy
from itertools import combinations
import json
from pathlib import Path
import struct
import tempfile
import unittest
import zlib

from engine_legacy_loose_reference import (
    ORIGINAL_ASSET_SHA256, ORIGINAL_MESH_HASHES, field_gain, reference_rgba,
    projected_triangles, read_legacy_geometry, select_fp_probe_pixels,
    select_probe_pixels, sha256, sky_light_scale, strict_interior_pixel_centers,
    verify_capture,
)


TEXEL = [192, 128, 64, 255]
ENVIRONMENT = {"day_night_factor": 1.0, "moon_night_factor": 0.0,
               "weather_sky_attenuation": 1.0, "precipitation_intensity": 0.0,
               "min_ambient": 0.12}
# Fixed orthographic test matrix for the retained 0.24x0.10 source meat mesh.
# It supplies spread interior probes; it makes no claim about a native pose.
MVP = [4, 0, 0, 0, 0, 10, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
# Actual1600 source-only regression: ordinary yaw/settled pose from the saved
# native report. No capture color, depth readback, or observed RGB enters it.
NATIVE_1600_MVP = [
    0.34891611337661743, -0.4596417546272278, -0.6358293294906616, -0.6355810761451721,
    -4.1909511416804435e-09, 0.8103093504905701, -0.5862312316894531, -0.5860022902488708,
    -0.44120725989341736, -0.36349451541900635, -0.5028274059295654, -0.5026310682296753,
    8.106231774718253e-08, -4.76837158203125e-07, 2.48002028465271, 2.6790130138397217,
]


def constant_png(width, height, color):
    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(
            ">I", zlib.crc32(kind + payload))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(
        ">IIBBBBB", width, height, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress((b"\0" + bytes(color) * width) * height))
        + chunk(b"IEND", b""))


class LegacyLooseReferenceTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        asset_root = root / "assets"
        (asset_root / "textures").mkdir(parents=True)
        retained = Path(__file__).resolve().parents[1] / "models/items/raw_meat/_itemgen_reference"
        fixture = {"asset_root": "assets", "asset_sha256": {}, "expected_texel": TEXEL,
                   "expected_mesh_hashes": ORIGINAL_MESH_HASHES, "item_id": "raw_meat"}
        for name in ORIGINAL_ASSET_SHA256:
            data = (retained / name).read_bytes()
            self.assertEqual(sha256(data), ORIGINAL_ASSET_SHA256[name])
            (asset_root / name).write_bytes(data)
            fixture["asset_sha256"][name] = sha256(data)
        atlas = constant_png(2, 2, TEXEL)
        (asset_root / "textures/diffuse.png").write_bytes(atlas)
        fixture["asset_sha256"]["textures/diffuse.png"] = sha256(atlas)
        self.fixture = fixture
        self.fixture_path = root / "fixture.json"
        self.fixture_path.write_text(json.dumps(fixture), encoding="utf-8")
        self.report_path = root / "native.json"
        self.png = root / "raw_meat.png"
        # This is a handwritten shader-reference value, not derived from the
        # verifier under test: day1,sky0,block0 => .12*(.42+.38)=.096.
        self.png.write_bytes(constant_png(256, 256, [18, 12, 6, 255]))
        identity = {"body_id": 41, "item_instance": 123456789,
                    "streaming_frame_epoch": 102, "world_epoch": 4}
        draws = [{**identity, "mesh_hash": h, "mvp": MVP, "index_count": 36,
                  "program": 9, "texture": 1, "issues": 1, "uniforms_present": True,
                  "bound_mvp_matches": True, "bound_texture_matches": True,
                  "uniform_sky_block": [0, 0],
                  "uniform_lit_enabled": 1, "uniform_tint": [1, 1, 1, 1],
                  "uniform_fog_factor": 0, "uniform_fog_enabled": 1,
                  "uniform_fog_color": [.7, .8, 1], "uniform_env_min_ambient": .12,
                  "uniform_env_day_factor": 1, "uniform_env_night_factor": 0,
                  "uniform_env_sky_light_scale": 1} for h in ORIGINAL_MESH_HASHES]
        self.report = {"passed": True, "request": {
            "pin_actor": False, "require_legacy_loose": True, "subject": "item",
            "interaction": "", "light": "interior", "ids": ["raw_meat"],
            "width": 256, "height": 256}, "frames": [{
                "id": "raw_meat", "file": self.png.name, "capture_sequence": 3,
                **identity, "legacy_loose": {
                    **identity, "audit_sequence": 3, "item_id": "raw_meat",
                    "body_position": [1.4, -1.5, 3.6], "rounded_cell_solid": True,
                    "on_support": True, "uncarried": True, "framebuffer_srgb": False,
                    "admissions": 1, "sample_requests": 1, "environment": ENVIRONMENT,
                    "render_inputs": {"distance_fog": True, "fog_color": [.7, .8, 1]},
                    "light_sample": {"packed": 0, "cell": [1, 0, 4], "physical": True,
                                     "world_epoch": 4, "streaming_frame_epoch": 102,
                                     "state": 2, "ready": True, "sky": 0, "block_light": 0,
                                     "field_incarnation": 23, "field_revision": 2},
                    "primitives": draws}}]}

    def verify(self, report=None):
        self.report_path.write_text(json.dumps(self.report if report is None else report), encoding="utf-8")
        return verify_capture(self.report_path, self.fixture_path)

    def test_unpowered_encoded_curve_and_fog_alpha(self):
        self.assertEqual(field_gain(15, 0, ENVIRONMENT), 1)
        self.assertAlmostEqual(field_gain(0, 0, ENVIRONMENT), .096)
        self.assertEqual(reference_rgba(TEXEL, .096), [18, 12, 6, 255])
        self.assertAlmostEqual(field_gain(0, 13, ENVIRONMENT), .304)
        self.assertEqual(reference_rgba(TEXEL, .304), [58, 39, 19, 255])
        night = {**ENVIRONMENT, "day_night_factor": 0, "moon_night_factor": 1}
        self.assertAlmostEqual(field_gain(0, 0, night), .06)
        self.assertEqual(reference_rgba(TEXEL, .06), [12, 8, 4, 255])
        self.assertEqual(reference_rgba(TEXEL, .5, [.5, 1, 2, .5], .5, 1, [1, 0, .5]),
                         [152, 32, 96, 128])
        self.assertIsNone(reference_rgba([192, 128, 64, 0], 1))

    def test_weather_reference_threshold_and_clamps(self):
        self.assertEqual(sky_light_scale({**ENVIRONMENT, "precipitation_intensity": .05}), 1)
        self.assertEqual(sky_light_scale({**ENVIRONMENT, "precipitation_intensity": 1}), .88)
        self.assertEqual(sky_light_scale({**ENVIRONMENT, "weather_sky_attenuation": .1}), .82)
        self.assertEqual(sky_light_scale({**ENVIRONMENT, "weather_sky_attenuation": 3}), 1)
        with self.assertRaisesRegex(ValueError, "nonfinite"):
            field_gain(0, 0, {**ENVIRONMENT, "min_ambient": float("nan")})

    def test_positive_negative_png_same_coordinates_and_restored(self):
        positive = self.verify()
        self.assertTrue(positive["passed"])
        self.assertEqual(positive["field_gain"], .096)
        self.assertEqual(positive["expected_rgba"], [18, 12, 6, 255])
        self.assertEqual(len(positive["pixel_probes"]), 3)
        coords = [x["pixel_gl"] for x in positive["pixel_probes"]]
        original = self.png.read_bytes()
        for wrong in ([0, 0, 0, 255], TEXEL, [18, 12, 6, 253]):
            with self.subTest(wrong=wrong):
                self.png.write_bytes(constant_png(256, 256, wrong))
                negative = self.verify()
                self.assertFalse(negative["passed"])
                self.assertEqual(coords, [x["pixel_gl"] for x in negative["pixel_probes"]])
        self.png.write_bytes(original)
        self.assertEqual(positive, self.verify())

    def test_default_pair_rejected_and_original_restored(self):
        original = self.verify()
        report = copy.deepcopy(self.report)
        for draw in report["frames"][0]["legacy_loose"]["primitives"]:
            draw["uniform_sky_block"] = [1, 0]
        with self.assertRaisesRegex(ValueError, "light pair"):
            self.verify(report)
        self.assertEqual(original, self.verify())

    def test_wrong_own_field_channels_cannot_reuse_dark_pixels(self):
        original = self.verify()
        report = copy.deepcopy(self.report)
        audit = report["frames"][0]["legacy_loose"]
        audit["light_sample"].update(packed=15, sky=15)
        with self.assertRaisesRegex(ValueError, "light pair"):
            self.verify(report)
        for draw in audit["primitives"]:
            draw["uniform_sky_block"] = [1, 0]
        wrong = self.verify(report)
        self.assertFalse(wrong["passed"])
        self.assertEqual([x["pixel_gl"] for x in original["pixel_probes"]],
                         [x["pixel_gl"] for x in wrong["pixel_probes"]])

    def test_actual_issue_body_instance_and_epochs_must_join(self):
        for key in ("body_id", "item_instance", "streaming_frame_epoch", "world_epoch"):
            with self.subTest(key=key):
                report = copy.deepcopy(self.report)
                report["frames"][0]["legacy_loose"]["primitives"][1][key] += 1
                with self.assertRaisesRegex(ValueError, "join current body and frame"):
                    self.verify(report)

    def test_rejects_stale_uncertified_and_wrong_own_cell(self):
        changes = [
            ("audit_sequence", 2, "same-frame"),
            ("streaming_frame_epoch", 101, "stale"),
            ("world_epoch", 3, "stale"),
            ("body_id", 42, "settled uncarried"),
            ("item_instance", 123456788, "settled uncarried"),
            ("uncarried", False, "settled uncarried"),
            ("on_support", False, "settled uncarried"),
            ("light_sample", {"state": 1, "ready": False}, "certified"),
            ("light_sample", {"physical": False}, "certified"),
            ("light_sample", {"field_incarnation": 0}, "certified"),
            ("light_sample", {"field_revision": 0}, "certified"),
            ("light_sample", {"world_epoch": 3}, "stale own-field"),
            ("light_sample", {"streaming_frame_epoch": 101}, "stale own-field"),
            ("light_sample", {"cell": [1, -1, 4]}, "own cell"),
            ("light_sample", {"sky": 1}, "packed light"),
            ("primitives", [], "primitive identity"),
        ]
        for key, value, error in changes:
            with self.subTest(key=key, value=value):
                report = copy.deepcopy(self.report)
                audit = report["frames"][0]["legacy_loose"]
                if isinstance(value, dict):
                    audit[key].update(value)
                else:
                    audit[key] = value
                with self.assertRaisesRegex(ValueError, error):
                    self.verify(report)

    def test_non_solid_rounding_uses_no_upward_correction(self):
        report = copy.deepcopy(self.report)
        audit = report["frames"][0]["legacy_loose"]
        audit["rounded_cell_solid"] = False
        audit["light_sample"]["cell"] = [1, -1, 4]
        self.assertTrue(self.verify(report)["passed"])

    def test_wrong_material_environment_and_missing_actual_uniforms(self):
        changes = [("uniform_lit_enabled", 0), ("uniform_env_min_ambient", .2),
                   ("uniform_env_day_factor", .5), ("uniform_env_night_factor", 1),
                   ("uniform_env_sky_light_scale", .82), ("uniform_fog_factor", .5),
                   ("uniform_fog_enabled", 0), ("uniform_fog_color", [0, 0, 0]),
                   ("uniform_tint", [.5, 1, 1, 1]), ("uniform_sky_block", None)]
        for key, value in changes:
            with self.subTest(key=key):
                report = copy.deepcopy(self.report)
                report["frames"][0]["legacy_loose"]["primitives"][0][key] = value
                with self.assertRaises(ValueError):
                    self.verify(report)

    def test_issue_must_have_actual_bound_texture_mvp_and_complete_uniforms(self):
        for key, wrong in (("issues", 0), ("uniforms_present", False),
                           ("bound_mvp_matches", False), ("bound_texture_matches", False)):
            with self.subTest(key=key):
                report = copy.deepcopy(self.report)
                report["frames"][0]["legacy_loose"]["primitives"][1][key] = wrong
                with self.assertRaisesRegex(ValueError, "native legacy issue"):
                    self.verify(report)

    def test_changing_fixture_hash_does_not_redefine_original_model(self):
        asset = self.fixture_path.parent / "assets/model.gltf"
        asset.write_bytes(asset.read_bytes() + b"\n")
        self.fixture["asset_sha256"]["model.gltf"] = sha256(asset.read_bytes())
        self.fixture_path.write_text(json.dumps(self.fixture), encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "changed from the retained"):
            self.verify()

    def test_source_triple_exists_when_max_margin_seed_cannot_spread_three(self):
        asset_root = self.fixture_path.parent / "assets"
        geometry = read_legacy_geometry(json.loads((asset_root / "model.gltf").read_bytes()),
                                        (asset_root / "model.bin").read_bytes())
        draws = [{"mvp": NATIVE_1600_MVP} for _ in geometry]
        triangles = projected_triangles(geometry, draws, 1600, 900)
        eligible = strict_interior_pixel_centers(triangles, 1600, 900)
        self.assertEqual(len(eligible), 125)
        # Independently retained source preflight: these three margins are
        # .134729,.184625,.122448; their minimum squared distance is820>576.
        for point in ((791, 438), (819, 444), (797, 466)):
            self.assertIn(point, eligible)
        with self.assertRaisesRegex(ValueError, "fewer than three spread"):
            select_fp_probe_pixels(triangles, 1600, 900)
        selected = select_probe_pixels(triangles, 1600, 900)
        self.assertEqual(len(set(selected)), 3)
        for point in selected:
            self.assertIn(point, eligible)
        for a, b in combinations(selected, 2):
            self.assertGreaterEqual(sum((x - y) ** 2 for x, y in zip(a, b)), 24 ** 2)
        self.assertEqual(selected, select_probe_pixels(triangles, 1600, 900))

    def test_source_fallback_rejects_when_no_three_points_can_spread(self):
        # A thin source triangle provides a row with a pair>=24px, but less
        # than48px total span: no three row points can all be24px apart.
        triangles = [((0, 0, 0), (80, 0, 0), (0, 2, 0), 160)]
        eligible = strict_interior_pixel_centers(triangles, 100, 10)
        self.assertGreater(len(eligible), 3)
        distance = lambda a, b: sum((x - y) ** 2 for x, y in zip(a, b))
        self.assertTrue(any(distance(a, b) >= 24 ** 2 for a, b in combinations(eligible, 2)))
        self.assertFalse(any(all(distance(a, b) >= 24 ** 2 for a, b in combinations(triple, 2))
                             for triple in combinations(eligible, 3)))
        with self.assertRaisesRegex(ValueError, "fewer than three spread"):
            select_probe_pixels(triangles, 100, 10)


if __name__ == "__main__":
    unittest.main()
