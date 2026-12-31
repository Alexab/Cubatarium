import json
from pathlib import Path
import struct
import tempfile
import unittest
import zlib

from engine_modern_item_field_observation import sha256, verify_observation


TARGET = [-326, -60, 51]
POSITION = [-326.0, -60.44, 51.0]
CAMERA = [-326.0, -39.0, 31.0]
POSE = [-326.0, -39.0, 31.430999755859375]
INSTANCE = 117625122491269154
IDENTITY = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
ENVIRONMENT = {"day_night_factor": .5, "moon_night_factor": 0.0,
               "weather_sky_attenuation": 1.0, "precipitation_intensity": 0.0,
               "min_ambient": .2}
# At day .5 and sky 15, the ambient is .079 and the sky fraction .59.
EXPECTED_GAIN = (.079 + (1.0 - .079) * .59) ** 2.2


def png_pixel(red):
    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(
            ">I", zlib.crc32(kind + payload))

    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(bytes((0, red, 80, 20, 255))))
            + chunk(b"IEND", b""))


def checksum(data):
    result = 0xcbf29ce484222325
    for byte in data:
        result = (result ^ byte) * 0x100000001b3 % 2**64
    return f"{result:016x}"


def dump(path, document):
    path.write_text(json.dumps(document), encoding="utf-8")


class ModernItemFieldObservationTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        self.captures = root / "captures"
        self.captures.mkdir()
        self.request = root / "request.json"
        self.reconstruction = root / "reconstruction.json"
        self.summary_path = self.captures / "modern_item_field_summary.json"
        dump(self.request, {"item_instance": INSTANCE, "cell": TARGET})

        runtime = root / "staged"
        self.assets = runtime / "models/items/raw_meat"
        (self.assets / "textures").mkdir(parents=True)
        model = {
            "asset": {"version": "2.0"}, "extras": {"design_version": 3},
            "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
            "meshes": [{"primitives": [{"indices": i, "material": i} for i in range(3)]}],
            "accessors": [{"type": "SCALAR", "count": 36}] * 3,
            "images": [{"uri": "textures/diffuse.png"}],
            "textures": [{"source": 0}],
            "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0},
                                                    "metallicFactor": 0, "roughnessFactor": .85}}] * 3,
        }
        assets = {"model.gltf": json.dumps(model).encode(), "model.bin": b"test binary geometry",
                  "textures/diffuse.png": png_pixel(192)}
        for name, data in assets.items():
            (self.assets / name).write_bytes(data)
        hashes = {name: sha256(data) for name, data in assets.items()}
        setup = {"staged_world": str(runtime / "worlds/clone"),
                 "model_runtime_asset_sha256": hashes, "model_historical_git_blob_sha256": hashes,
                 "scene_equals_archived_metadata": True,
                 "scene": {"lighting_fixture": {"sky_level": 15}},
                 "body_records": [{"id": 18, "instance": INSTANCE, "item": "raw_meat",
                                   "position": POSITION, "motion": "resting", "flying": False,
                                   "carrier": 0, "creature": 0}]}
        for suffix in ("prepared_world", "bot_route", "runtime_config"):
            setup["archived_" + suffix + "_sha256"] = setup[suffix + "_sha256"] = sha256(suffix.encode())
            setup["exact_" + suffix] = True
        dump(self.reconstruction, setup)
        self.summary = {"schema": "modern-loose-item-field-observation.v1",
                        "item_instance": INSTANCE, "cell": TARGET,
                        "pending_queued": False, "current_queued": False,
                        "pending_files_present": False, "current_files_present": False,
                        "phase_pair": {"status": "incomplete_observation"}}

    def frame(self, phase, sequence, incarnation=31):
        pending = phase == "pending"
        png = self.captures / f"modern_item_{phase}.png"
        payload = png_pixel(90)
        png.write_bytes(payload)
        record = {
            "schema": "modern-loose-item-field-frame.v1", "phase": phase, "source": "GL_BACK",
            "png": png.name, "capture_id": sequence, "rendered_frame_sequence": sequence,
            "receipt_frame_sequence": sequence, "streaming_frame_epoch": sequence - 5,
            "world_epoch": 4, "camera_position": POSE, "yaw": 180.0, "pitch": -25.0,
            "body_id": 73, "item_instance": INSTANCE, "on_support": True, "body_position": POSITION,
            "sample_position": POSITION, "asset_path": str(self.assets / "model.gltf"),
            "framebuffer_srgb": False, "environment": ENVIRONMENT,
            "own_sample": {"cell": TARGET, "physical": True, "rounded_cell_solid": False,
                           "state": 1 if pending else 2, "ready": not pending,
                           "packed": None if pending else 15, "field_revision": 0 if pending else 1,
                           "field_incarnation": incarnation},
            "presentation": {"source": "provisional_queue_light" if pending else "current_own_sample",
                             "sky_block": [1, 0], "cpu_gain": EXPECTED_GAIN},
            "render_inputs": {"camera": CAMERA, "light_direction": [-.4, .8, .6],
                              "fog_color": [.2, .3, .4], "ambient": .65, "fog_enabled": True,
                              "fog_horizontal": True, "fog_start": 10, "fog_end": 30, "fog_density": 2},
            "actual_draws": [{"primitive": i, "node": 0, "material": i, "index_count": 36,
                              "program": 7, "texture": 19, "uniforms_present": True,
                              "uModel": IDENTITY, "uMvp": IDENTITY, "uCamera": CAMERA,
                              "uLightDirection": [-.4, .8, .6], "uFogColor": [.2, .3, .4],
                              "uEmissive": [0, 0, 0], "uColor": [1, 1, 1, 1], "uAmbient": .65,
                              "uLightIntensity": EXPECTED_GAIN, "uFog": .25, "uMetallic": 0,
                              "uRoughness": .85, "uInspectionMode": 0, "uAlbedo": 0,
                              "active_texture_unit": 0} for i in range(3)],
        }
        dump(Path(str(png) + ".item.json"), record)
        dump(Path(str(png) + ".json"), {
            "schema": "diagnostic-capture-receipt.v1", "capture_id": sequence,
            "capture_index": sequence, "frame_sequence": sequence, "source": "GL_BACK",
            "position": [-326, -39, 31.431], "yaw": 180, "pitch": -25,
            "width": 1, "height": 1, "png": png.name, "png_fnv1a64": checksum(payload),
        })
        self.summary[phase + "_queued"] = self.summary[phase + "_files_present"] = True
        return png, record

    def verify(self):
        dump(self.summary_path, self.summary)
        return verify_observation(self.captures, self.request, self.reconstruction)

    def test_current_only_is_diagnostic_and_joins_runtime_body(self):
        self.frame("current", 8)
        result = self.verify()
        self.assertTrue(result["passed"])
        self.assertEqual(result["status"], "CURRENT_ONLY")
        self.assertFalse(result["historical_pending_observed"])
        self.assertEqual(result["frames"]["current"]["body_id"], 73)
        self.assertEqual(result["frames"]["current"]["saved_body_id"], 18)
        self.assertAlmostEqual(result["frames"]["current"]["expected_gain"], EXPECTED_GAIN)
        self.assertEqual(result["frames"]["current"]["expected_fog"], .25)

    def test_no_frames_reports_no_material_evidence(self):
        result = self.verify()
        self.assertFalse(result["passed"])
        self.assertEqual(result["status"], "NO_OBSERVATIONS")

    def test_ordered_pair_separates_pending_and_current_with_same_gain(self):
        self.frame("pending", 8)
        self.frame("current", 9)
        self.summary["phase_pair"] = {"status": "ordered_same_field_observations",
                                      "pending_precedes_current": True,
                                      "same_world_and_body": True, "same_field_incarnation": True}
        result = self.verify()
        self.assertEqual(result["status"], "ORDERED_SAME_FIELD_OBSERVATIONS")
        self.assertTrue(result["historical_pending_observed"])
        pending, current = (result["frames"][key] for key in ("pending", "current"))
        self.assertIsNone(pending["own_sample"]["packed"])
        self.assertFalse(pending["own_sample"]["ready"])
        self.assertEqual(pending["shader_gains"], current["shader_gains"])
        self.assertEqual(pending["presentation_source"], "provisional_queue_light")
        self.assertEqual(current["presentation_source"], "current_own_sample")

    def test_reversed_or_reincarnated_pair_is_not_a_transition(self):
        for pending_seq, current_seq, current_incarnation in ((9, 8, 31), (8, 9, 32)):
            with self.subTest(pending_seq=pending_seq, current_incarnation=current_incarnation):
                self.frame("pending", pending_seq)
                self.frame("current", current_seq, current_incarnation)
                self.summary["phase_pair"] = {"status": "nontransition",
                                              "pending_precedes_current": pending_seq < current_seq,
                                              "same_world_and_body": True,
                                              "same_field_incarnation": current_incarnation == 31}
                self.assertEqual(self.verify()["status"], "NONTRANSITION")

    def test_rejects_wrong_frame_and_completed_receipt(self):
        png, record = self.frame("current", 8)
        sidecar = Path(str(png) + ".item.json")
        receipt_path = Path(str(png) + ".json")
        record["receipt_frame_sequence"] = 7
        dump(sidecar, record)
        with self.assertRaisesRegex(ValueError, "readback request disagree"):
            self.verify()
        record["receipt_frame_sequence"] = 8
        dump(sidecar, record)
        receipt = json.loads(receipt_path.read_text(encoding="utf-8"))
        receipt["frame_sequence"] = 7
        dump(receipt_path, receipt)
        with self.assertRaisesRegex(ValueError, "does not join"):
            self.verify()

    def test_rejects_forged_pending_packed_value_and_wrong_instance(self):
        png, record = self.frame("pending", 8)
        sidecar = Path(str(png) + ".item.json")
        record["own_sample"]["packed"] = 0
        dump(sidecar, record)
        with self.assertRaisesRegex(ValueError, "null packed"):
            self.verify()
        record["own_sample"]["packed"] = None
        record["item_instance"] += 1
        dump(sidecar, record)
        with self.assertRaisesRegex(ValueError, "body or inventory instance"):
            self.verify()

    def test_rejects_shader_gain_fog_and_material_even_with_good_png(self):
        for key, wrong, expected in (("uLightIntensity", 1, "shader gain"),
                                     ("uFog", .5, "shader fog"),
                                     ("uRoughness", .1, "authored material")):
            with self.subTest(key=key):
                png, record = self.frame("current", 8)
                record["actual_draws"][2][key] = wrong
                dump(Path(str(png) + ".item.json"), record)
                with self.assertRaisesRegex(ValueError, expected):
                    self.verify()

    def test_actual_shader_and_cpu_cannot_jointly_forge_gain(self):
        png, record = self.frame("current", 8)
        record["presentation"]["cpu_gain"] = 1
        for draw in record["actual_draws"]:
            draw["uLightIntensity"] = 1
        dump(Path(str(png) + ".item.json"), record)
        with self.assertRaisesRegex(ValueError, "CPU material gain"):
            self.verify()

    def test_rejects_altered_png_and_changed_staged_asset(self):
        png, _ = self.frame("current", 8)
        png.write_bytes(png_pixel(91))
        with self.assertRaisesRegex(ValueError, "capture content mismatch"):
            self.verify()
        self.frame("current", 8)
        (self.assets / "model.bin").write_bytes(b"not the staged model")
        with self.assertRaisesRegex(ValueError, "asset SHA-256 mismatch"):
            self.verify()


if __name__ == "__main__":
    unittest.main()
