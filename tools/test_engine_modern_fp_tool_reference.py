import copy
import json
from pathlib import Path
import shutil
import tempfile
import unittest

from engine_modern_fp_tool_reference import (
    ASSETS,
    ITEM,
    TEXEL,
    authored_asset,
    field_gain,
    normal_columns,
    reference_probes,
    reference_rgba,
    sha256,
    verify_capture,
)
from test_engine_legacy_fp_reference import ENVIRONMENT, IDENTITY, constant_png, png_bytes


SOURCE_ASSET = Path(__file__).resolve().parents[1] / "models/items" / ITEM
MATERIAL = {"color": (1, 1, 1, 1), "metallic": 0, "roughness": 0.85, "emissive": (0, 0, 0)}


class ModernFpToolReferenceTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        assets = root / "assets"
        (assets / "textures").mkdir(parents=True)
        for name in ASSETS[:2]:
            shutil.copyfile(SOURCE_ASSET / name, assets / name)
        (assets / ASSETS[2]).write_bytes(constant_png(2, 2, TEXEL))
        self.fixture, self.report, self.png = (
            root / "fixture.json", root / "native.json", root / f"{ITEM}.png"
        )
        self.width, self.height = 320, 240
        self.hashes = {name: sha256((assets / name).read_bytes()) for name in ASSETS}
        self.fixture.write_text(json.dumps({
            "schema": "modern-fp-tool-reference-fixture.v1", "item": ITEM,
            "asset_root": str(assets), "expected_texel": TEXEL, "asset_sha256": self.hashes,
            "extent": [self.width, self.height],
        }), encoding="utf-8")
        self.geometry = authored_asset(assets, self.hashes)
        self.gain = field_gain(0, 12, ENVIRONMENT)
        model = IDENTITY.copy()
        model[14] = -2
        self.draws = [{
            "primitive": i, "node": 0, "material": material["id"], "indices": len(indices),
            "program": 42, "texture": 8, "albedo_unit": 0, "active_texture_unit": 0,
            "uniforms_present": True, "model": model, "mvp": IDENTITY, "camera": [0, 0, 0],
            "light_direction": [-0.4, 0.8, 0.6], "color": material["color"],
            "fog_color": [0.5] * 3, "emissive": material["emissive"],
            "uniform_gain": self.gain, "inspection_mode": 0, "ambient": 0.65, "fog": 0,
            "metallic": material["metallic"], "roughness": material["roughness"],
        } for i, (_, _, indices, material) in enumerate(self.geometry)]
        positions = {"eye_position": [0.0, 5.12, 0.0], "body_origin": [0.0, 3.5, 0.0],
                     "camera_position": [0.0, 5.12, 0.0]}
        audit = {
            "id": ITEM, "hand": "right", "model_path": str(assets / "model.gltf"),
            "primitives": self.draws, "matching_requests": 1, "framebuffer_srgb": False,
            "camera_view": IDENTITY, "world_epoch": 12, "streaming_frame_epoch": 32,
            "audit_sequence": 20, "item_instance": 100, "actor_id": 7, "positions": positions,
            "item_light_intensity": self.gain, "environment": ENVIRONMENT,
            "light_sample": {"physical": True, "ready": True, "state": 2, "cell": [0, 5, 0],
                             "sky": 0, "block_light": 12, "packed": 192, "field_incarnation": 5,
                             "field_revision": 2},
        }
        self.native = {
            "passed": True,
            "request": {"ids": [ITEM], "light": "interior-lit", "pin_actor": False,
                        "require_modern_fp_tool": True, "perspective": "first", "hand": "right",
                        "interaction": "", "subject": "item", "width": self.width,
                        "height": self.height},
            "frames": [{"id": ITEM, "active_item": ITEM, "file": self.png.name, "carry_hands": 0,
                        "stage": "static", "world_epoch": 12, "streaming_frame_epoch": 32,
                        "capture_sequence": 20, "active_item_instance": 100, "positions": positions,
                        "modern_fp_tool": audit}],
        }

    def write_capture(self, native):
        self.report.write_text(json.dumps(native), encoding="utf-8")
        stride = 1 + self.width * 4
        rgba = bytearray(stride * self.height)
        for x, y, _, primitive, position, normal in reference_probes(
                self.geometry, self.draws, self.width, self.height):
            color = reference_rgba(normal, position, (-0.4, 0.8, 0.6),
                                   self.geometry[primitive][3], self.gain)
            start = (self.height - 1 - y) * stride + 1 + x * 4
            rgba[start:start + 4] = bytes(color)
        self.png.write_bytes(png_bytes(self.width, self.height, rgba))

    def test_authored_shader_endpoint_with_specular_and_fog(self):
        args = ((0, 0, 1), (0, 0, -2), (0, 0, 1), MATERIAL, 0.25)
        # Blue linear = (0.05126946 + 0.035 * (1 - .85 * .65)) * .25.
        self.assertEqual(reference_rgba(*args), (103, 68, 35, 255))
        self.assertEqual(reference_rgba(*args, fog=1, fog_color=(0.25, 0.5, 0.75)),
                         (64, 128, 191, 255))
        self.assertEqual(normal_columns([2, 0, 0, 0, 0, 4, 0, 0, 0, 0, 8, 0, 0, 0, 0, 1]),
                         ((0.5, 0, 0), (0, 0.25, 0), (0, 0, 0.125)))

    def test_full_join_from_shipped_geometry_and_png(self):
        self.write_capture(self.native)
        result = verify_capture(self.report, self.fixture)
        self.assertEqual(len(result["probes"]), 3)
        self.assertEqual(result["field"]["packed"], 192)
        self.assertEqual(result["png_sha256"], sha256(self.png.read_bytes()))
        self.assertTrue(all(row["expected"] == row["actual"] for row in result["probes"]))

    def test_stale_field_or_frame_and_joint_gain_tampering(self):
        self.write_capture(self.native)
        for key, value in (("audit_sequence", 19), ("item_instance", 101)):
            with self.subTest(key=key):
                native = copy.deepcopy(self.native)
                native["frames"][0]["modern_fp_tool"][key] = value
                self.report.write_text(json.dumps(native), encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "stale tool"):
                    verify_capture(self.report, self.fixture)
        audit = self.native["frames"][0]["modern_fp_tool"]
        for key, value in (("cell", [0, 4, 0]), ("field_revision", 0), ("packed", 12)):
            with self.subTest(key=key):
                before = audit["light_sample"][key]
                audit["light_sample"][key] = value
                self.report.write_text(json.dumps(self.native), encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "current physical field"):
                    verify_capture(self.report, self.fixture)
                audit["light_sample"][key] = before
        audit["item_light_intensity"] = 0.25
        for draw in self.draws:
            draw["uniform_gain"] = 0.25
        self.report.write_text(json.dumps(self.native), encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "CPU eye-field gain"):
            verify_capture(self.report, self.fixture)

    def test_wrong_material_and_blank_framebuffer(self):
        self.write_capture(self.native)
        self.draws[2]["roughness"] = 0.5
        self.report.write_text(json.dumps(self.native), encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "roughness mismatch"):
            verify_capture(self.report, self.fixture)
        self.draws[2]["roughness"] = 0.85
        self.report.write_text(json.dumps(self.native), encoding="utf-8")
        self.png.write_bytes(constant_png(self.width, self.height, (0, 0, 0, 255)))
        with self.assertRaisesRegex(ValueError, "framebuffer RGB mismatch"):
            verify_capture(self.report, self.fixture)


if __name__ == "__main__":
    unittest.main()
