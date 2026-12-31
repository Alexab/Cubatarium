import copy
import json
from pathlib import Path
import struct
import tempfile
import unittest
import zlib

from engine_legacy_fp_reference import field_gain, read_png_rgba, reference_rgba, sha256, verify_capture


TEXEL = [192, 128, 64, 255]
IDENTITY = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
ENVIRONMENT = {"day_night_factor": 1.0, "moon_night_factor": 0.0,
               "weather_sky_attenuation": 1.0, "precipitation_intensity": 0.0,
               "min_ambient": 0.2}


def png_bytes(width, height, encoded):
    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(
            ">I", zlib.crc32(kind + payload))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(encoded)) + chunk(b"IEND", b""))


def constant_png(width, height, color):
    return png_bytes(width, height, (b"\0" + bytes(color) * width) * height)


def legacy_geometry():
    model = {
        "asset": {"version": "2.0"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0}],
        "meshes": [{"primitives": []}],
        "images": [{"uri": "textures/diffuse.png"}],
        "bufferViews": [],
        "accessors": [],
    }
    binary = bytearray()
    for left, bottom in ((-0.90, -0.8), (0.20, -0.6), (-0.25, 0.1)):
        first = len(binary)
        binary += struct.pack("<9f", left, bottom, 0, left + 0.6, bottom, 0, left, bottom + 0.6, 0)
        binary += struct.pack("<3H", 0, 1, 2)
        position, indices = len(model["accessors"]), len(model["accessors"]) + 1
        model["bufferViews"].extend([
            {"buffer": 0, "byteOffset": first, "byteLength": 36, "target": 34962},
            {"buffer": 0, "byteOffset": first + 36, "byteLength": 6, "target": 34963},
        ])
        model["accessors"].extend([
            {"bufferView": position, "componentType": 5126, "type": "VEC3", "count": 3},
            {"bufferView": indices, "componentType": 5123, "type": "SCALAR", "count": 3},
        ])
        model["meshes"][0]["primitives"].append(
            {"attributes": {"POSITION": position, "TEXCOORD_0": 0}, "indices": indices, "mode": 4})
    model["buffers"] = [{"uri": "model.bin", "byteLength": len(binary)}]
    return json.dumps(model).encode(), binary


class LegacyFpReferenceTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        assets = root / "assets"
        (assets / "textures").mkdir(parents=True)
        model, binary = legacy_geometry()
        fixture = {"asset_root": "assets", "asset_sha256": {}, "expected_texel": TEXEL,
                   "expected_mesh_hashes": [123, 456, 789]}
        for name, data in (("model.gltf", model), ("model.bin", binary),
                           ("textures/diffuse.png", constant_png(2, 2, TEXEL))):
            (assets / name).write_bytes(data)
            fixture["asset_sha256"][name] = sha256(data)
        self.fixture_path = root / "fixture.json"
        self.fixture_path.write_text(json.dumps(fixture), encoding="utf-8")
        self.report_path = root / "native.json"
        self.png = root / "raw_meat.png"
        self.png.write_bytes(constant_png(128, 128, TEXEL))
        draws = [{"mesh_hash": value, "mvp": IDENTITY, "id": "raw_meat", "left": False,
                  "index_count": 3, "world_lighting": True, "program": 9, "texture": 1,
                  "uniform_location": 2, "uniform_light_intensity": 1.0}
                 for value in fixture["expected_mesh_hashes"]]
        self.report = {
            "passed": True,
            "request": {"pin_actor": False, "require_legacy_fp": True, "perspective": "first",
                        "subject": "item", "interaction": "", "ids": ["raw_meat"],
                        "hand": "right", "width": 128, "height": 128},
            "frames": [{"capture_sequence": 3, "file": self.png.name, "id": "raw_meat",
                        "active_item": "raw_meat", "legacy_fp": {
                            "audit_sequence": 3, "world_lighting": True,
                            "framebuffer_srgb": False, "positions": {"eye_position": [1.4, -1.5, 3.6]},
                            "light_sample": {"packed": 15, "cell": [1, -1, 4], "physical": True,
                                             "state": 2, "ready": True, "sky": 15, "block_light": 0,
                                             "field_incarnation": 1, "field_revision": 2},
                            "environment": ENVIRONMENT, "item_light_intensity": 1.0,
                            "primitives": draws,
                        }}],
        }

    def verify(self, report=None):
        self.report_path.write_text(json.dumps(self.report if report is None else report), encoding="utf-8")
        return verify_capture(self.report_path, self.fixture_path)

    def test_color_curve_and_raw_field(self):
        self.assertEqual(reference_rgba(TEXEL, 1.0), TEXEL)
        self.assertEqual(reference_rgba(TEXEL, 0.25), [102, 66, 30, 255])
        night = {**ENVIRONMENT, "day_night_factor": 0, "moon_night_factor": 1, "min_ambient": 0.192}
        self.assertAlmostEqual(field_gain(0, 0, night), 0.096 ** 2.2)

    def test_rgba_png_filters(self):
        path = self.png
        # Smooth rows make each inverse predictor observable at the second pixel.
        row = bytes([8, 10, 12, 14, 16, 18, 20, 22])
        encoded = bytearray([0, *row])
        encoded.extend([1, *row[:4], 8, 8, 8, 8])
        encoded.extend([2, *([0] * 8)])
        encoded.extend([3, 4, 5, 6, 7, 4, 4, 4, 4])
        encoded.extend([4, *([0] * 8)])
        path.write_bytes(png_bytes(2, 5, encoded))
        self.assertEqual(read_png_rgba(path), (2, 5, row * 5))
        corrupt = bytearray(path.read_bytes())
        corrupt[26] ^= 1
        path.write_bytes(corrupt)
        with self.assertRaisesRegex(ValueError, "checksum"):
            read_png_rgba(path)

    def test_valid_capture_and_blank_png(self):
        result = self.verify()
        self.assertTrue(result["passed"])
        self.assertEqual(result["expected_rgba"], TEXEL)
        self.assertEqual(len(result["pixel_probes"]), 3)
        self.assertNotEqual(result["pixel_probes"][0]["pixel_gl"], result["pixel_probes"][0]["pixel_png"])
        self.png.write_bytes(constant_png(128, 128, [0, 0, 0, 255]))
        rejected = self.verify()
        self.assertFalse(rejected["passed"])
        self.assertEqual([row["pixel_gl"] for row in result["pixel_probes"]],
                         [row["pixel_gl"] for row in rejected["pixel_probes"]])

    def test_rejects_stale_or_uncertified_capture(self):
        for key, replacement, message in (
            ("audit_sequence", 2, "same-frame"),
            ("light_sample", {"state": 1, "ready": False}, "certified"),
            ("light_sample", {"cell": [1, -2, 4]}, "sampled cell"),
            ("light_sample", {"sky": 14}, "packed light"),
            ("primitives", [], "primitive identity"),
        ):
            with self.subTest(key=key, replacement=replacement):
                report = copy.deepcopy(self.report)
                audit = report["frames"][0]["legacy_fp"]
                if isinstance(replacement, dict):
                    audit[key].update(replacement)
                else:
                    audit[key] = replacement
                with self.assertRaisesRegex(ValueError, message):
                    self.verify(report)

    def test_rejects_wrong_cpu_and_shader_gain(self):
        report = copy.deepcopy(self.report)
        audit = report["frames"][0]["legacy_fp"]
        for draw in audit["primitives"]:
            draw["uniform_light_intensity"] = 0.25
        with self.assertRaisesRegex(ValueError, "shader uniform"):
            self.verify(report)
        audit["item_light_intensity"] = 0.25
        with self.assertRaisesRegex(ValueError, "CPU gain"):
            self.verify(report)


if __name__ == "__main__":
    unittest.main()
