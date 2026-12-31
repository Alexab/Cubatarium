import copy
import json
from pathlib import Path
import re
import struct
import tempfile
import unittest
from unittest.mock import patch
import zlib

from engine_creature_torso_material_reference import (
    APPEARANCE, ARM_GEOMETRY, ARM_SHA, ATLAS_KEY, ATLAS_SHA, DEPTH_FILE, EXTENT, HELMET_HASHES, REQUEST,
    OUTLINE_HALF, OUTLINE_INDICES, OUTLINE_POINTS, authored_torso, clip_outline, helm_source, outline_control,
    project, qualify_outline, quantized_opaque_color, sample_atlas, select_torso, verify_capture,
)
from engine_legacy_fp_reference import decode_png_rgba
from engine_modern_fp_tool_occlusion import DEPTH_TOLERANCE, Hit, product, scale, translate
from test_engine_fp_tool_depth_readback_state import errors, make_receipt


ROOT = Path(__file__).resolve().parent.parent
GEOMETRY = ROOT / "models/creatures/human/appearance/male_short.geo.json"
ATLAS = ROOT / "models/creatures/human/textures/appearance_male_chestnut.png"
WORN_ROOT = ROOT / "models/items/leather_head"
ENV = {"day_night_factor": 1, "moon_night_factor": 0, "weather_sky_attenuation": 1,
       "precipitation_intensity": 0, "min_ambient": .12, "distance_fog": False, "fog_color": [.5, .6, .7]}


def capture_png(width, height, rgba):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    stride = width * 4
    rows = b"".join(b"\0" + rgba[start:start+stride] for start in range(0, len(rgba), stride))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def outline_issue(ids, camera):
    torch = [0, 5, 2]
    mvp = product(camera, translate(*torch))
    draw = {"order": 0, "issues": 1, "draw_mode": 1, "index_count": len(OUTLINE_INDICES),
            "break_target": True, "cell": torch, "block": 570, "depth_test": True, "depth_write": True,
            "depth_func": 0x0201, "before_body": True, "line_width": 2, "uniforms_present": True,
            "program": 46, "vertex_array": 98, "element_buffer": 69, "submitted_mvp": mvp, "bound_mvp": mvp,
            "low": [c-OUTLINE_HALF for c in torch], "high": [c+OUTLINE_HALF for c in torch],
            "submitted_color": [0, 0, 0, .6], "bound_color": [0, 0, 0, .6]}
    return {**ids, "passes": 1, "break_target": True, "place_target": False, "issue_count": 1,
            "break_in_reach": True, "holding_block": False, "has_place_cell": True, "halo_draws": 2,
            "source_vertex_array": 98, "source_element_buffer": 69, "positions": OUTLINE_POINTS,
            "indices": list(OUTLINE_INDICES), "issues": [draw]}


class TorsoMaterialTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        base = tempfile.TemporaryDirectory()
        cls.addClassCleanup(base.cleanup)
        cls.root = Path(base.name)
        cls.report_path = cls.root / "native.json"
        cls.fixture_path = cls.root / "fixture.json"
        cls.fixture = {"schema": "s5.04.natural-worn-body-native-fixture.v1",
                       "worn_asset_root": WORN_ROOT.as_posix(), "worn_asset_sha256": HELMET_HASHES,
                       "worn_runtime_model_path": (WORN_ROOT / "model.gltf").as_posix(),
                       "torso_geometry": GEOMETRY.as_posix(), "torso_geometry_sha256": ARM_SHA,
                       "torso_atlas": ATLAS.as_posix(), "torso_atlas_sha256": ATLAS_SHA,
                       "torso_runtime_geometry_path": GEOMETRY.as_posix(), "torso_runtime_texture_path": ATLAS.as_posix()}
        cls.fixture_path.write_text(json.dumps(cls.fixture), encoding="utf-8")
        positions, uv, indices = authored_torso(json.loads(GEOMETRY.read_bytes()))
        pose = scale(.20, .24, .15)
        view = translate(0, -5, -2.25)
        projection = scale(.25, .125, .20)
        camera = product(projection, view)
        from_clip = product(translate(0, 5, 2.25), scale(4, 8, 5))
        frame_ids = {"actor_id": 52, "armor_instance": 81, "world_epoch": 11, "streaming_frame_epoch": 612,
                     "capture_sequence": 412, "creature_generation": 9}
        joint_ids = {key: value for key, value in frame_ids.items() if key != "creature_generation"}
        body = {**joint_ids, "queue_index": 3, "kind": "skeletal_mesh", "mesh_hash": 761,
                "positions": positions, "indices": indices, "index_count": len(indices), "issues": 1,
                "program": 84, "texture": 118, "submitted_texture": 118, "uniforms_present": True,
                "submitted_mvp": pose, "bound_mvp": pose, "depth_test": True,
                "depth_write": True, "depth_func": 0x0201, "face_cull": False}
        material = {**body, "uniform_sky_block": [0, .8], "uniform_lit_enabled": 1,
                    "uniform_tint": [1, 1, 1, 1], "uniform_fog_factor": 0, "uniform_fog_enabled": 0,
                    "uniform_fog_color": ENV["fog_color"], "uniform_env_min_ambient": .12,
                    "uniform_env_day_factor": 1, "uniform_env_night_factor": 0, "uniform_env_sky_light_scale": 1}
        torso = {"bone": "body", "cube": 0, "queue_index": 3, "geometry_file": GEOMETRY.as_posix(),
                 "geometry_id": ARM_GEOMETRY, "appearance_key": APPEARANCE, "effective_skin": "",
                 "texture_key": ATLAS_KEY, "texture_path": ATLAS.as_posix(), "resolved_texture_id": 118,
                 "body_world": product(from_clip, pose), "uvs": uv, "material": material,
                 "texture_profile": {"width": 256, "height": 256, "internal_format": 0x8058, "red_bits": 8,
                                     "green_bits": 8, "blue_bits": 8, "alpha_bits": 8, "red_type": 0x8C17,
                                     "min_filter": 0x2600, "mag_filter": 0x2600, "wrap_s": 0x812F, "wrap_t": 0x812F,
                                     "base_level": 0, "max_level": 1000, "sampler_binding": 0, "active_unit": 0,
                                     "framebuffer_srgb": False, "observed": True}}
        parts, node = helm_source(cls.fixture, cls.root)
        helmet = translate(0, .67, 0)
        helmet_model = product(from_clip, helmet)
        helmet_mesh = product(helmet_model, node)
        helmet_mvp = product(camera, helmet_mesh)
        worn = {"item_id": "leather_head", "armor_slot": 0, "admissions": 1, "flushes": 1, "draw_count": 2,
                "queue_index": 4, "model_path": cls.fixture["worn_runtime_model_path"],
                "own_sample_position_present": False, "view_projection": camera, "request_mvp": helmet,
                "request_model": helmet_model, "primitives": [
                    {"primitive": idx, "node": 1, "material": material_id, "index_count": len(part),
                     "uniforms_present": True, "program": 85, "texture": 120, "model": helmet_mesh, "mvp": helmet_mvp}
                    for idx, (_, part, material_id) in enumerate(parts)]}
        w, h = EXTENT
        depth = {**joint_ids, "stage": "post-world-pre-gui", "file": DEPTH_FILE, "format": "f32-le-bottom-up",
                 "viewport": [0, 0, w, h], "framebuffer": 0, "read_framebuffer": 0,
                 "context_profile_mask": 1, "context_core": True, "samples": 0, "sample_buffers": 0,
                 "depth_bits": 24, "component_type": 0x8C17, "depth_range": [0, 1], "clear_depth": 1,
                 "bytes": w*h*4, "float_bytes": 4, "gl_errors": {"prior": errors(), "profile": errors()},
                 "readback": make_receipt()["positive"]["readback"]}
        field = {"cell": [0, 5, 0], "ready": True, "physical": True, "state": 2, "packed": 192,
                 "field_incarnation": 95, "field_revision": 2}
        joint = {**frame_ids, "actor_range": [3, 5], "body_range": [3, 4], "worn_range": [4, 5],
                 "body": [body], "torso": torso, "worn": worn, "depth": depth, "sample": field,
                 "selection_outline": outline_issue(joint_ids, camera),
                 "sample_requests": 1, "body_origin": [0, 4, 0], "body_center": [0, 5, 0],
                 "body_size": [.6, 2, .6], "rounded_cell_solid": False, "environment": ENV,
                 "presentation": {"before": [0, .8], "target": [0, .8], "eased": [0, .8],
                                  "seeded_before": True, "dt": .033}}
        frame = {**frame_ids, "id": "leather_head", "armor_slot": 0, "armor_id": "leather_head",
                 "file": "leather_head.png", "subject": "item", "stage": "static",
                 "active_item": "", "carry_hands": 0, "physical_bodies": 0, "matching_body": False,
                 "positions": {"body_origin": [0, 4, 0]}, "camera_projection": projection, "camera_view": view,
                 "carrier_field": {**field, "body_size": [.6, 2, .6], "rounded_cell_solid": False},
                 "natural_worn_body": joint}
        # No measured room inputs. Use the fixed synthetic pose to generate
        # fixture bytes with independently explicit field and depth responses.
        cls.report = json.loads(json.dumps({"passed": True, "request": REQUEST, "frames": [frame],
                                            "initial_positions": {"body_origin": [0, 3.5, 0]}}))
        hits, occlusion = {}, {}
        project(positions, indices, pose, w, h, 3, hits, uv)
        for points, part, _ in parts:
            project(points, part, helmet_mvp, w, h, 4, occlusion)
        lines = qualify_outline(cls.report, cls.report["frames"][0]["natural_worn_body"], camera)
        selected, _ = select_torso(hits, occlusion, decode_png_rgba(ATLAS.read_bytes()), lines)
        cls.line_pixel = outline_control(hits, occlusion, lines)["pixel_gl"]
        cls.probes = [pixel for pixel, _, _, _ in selected]
        cls.depth_payload = bytearray(struct.pack("<f", 1) * (w*h))
        cls.png_pixels = bytearray(bytes((0, 0, 0, 255)) * (w*h))
        for (x, y), _, _, texel in selected:
            struct.pack_into("<f", cls.depth_payload, (y*w + x)*4, .4625)
            i = ((h - 1 - y)*w + x)*4
            cls.png_pixels[i:i+4] = bytes(round(c * .281) for c in texel[:3]) + b"\xff"
        x, y = cls.line_pixel
        struct.pack_into("<f", cls.depth_payload, (y*w + x)*4, .4245)

    def setUp(self):
        self.raw = copy.deepcopy(self.report)
        self.frame, = self.raw["frames"]
        self.joint = self.frame["natural_worn_body"]
        self.png_path = self.root / "leather_head.png"
        self.depth_path = self.root / DEPTH_FILE
        self.png_path.write_bytes(capture_png(*EXTENT, self.png_pixels))
        self.depth_path.write_bytes(self.depth_payload)

    def verify(self):
        self.report_path.write_text(json.dumps(self.raw), encoding="utf-8")
        return verify_capture(self.report_path, self.fixture_path)

    def test_canonical_body_source_and_uv_grid(self):
        positions, uv, indices = authored_torso(json.loads(GEOMETRY.read_bytes()))
        header = (ROOT / "src/Creatures/Visual/CreaturePartMeshData.h").read_text(encoding="utf-8")
        cpp_positions = tuple(float(v) for v in re.findall(r"(-?\d+\.\d+)f", header.split("kCreaturePartPositions[]")[1].split("};")[0]))
        cpp_indices = [int(v) for v in re.findall(r"\d+", header.split("kCreaturePartIndices[]")[1].split("};")[0])]
        self.assertEqual(cpp_positions, tuple(p for vertex in positions for p in vertex))
        self.assertEqual(cpp_indices, indices)
        self.assertEqual(uv[0], (17.5 / 256, 49.5 / 256))
        self.assertEqual(uv[8], (12.5 / 256, 49.5 / 256))
        self.assertEqual([len(part) for _, part, _ in helm_source(self.fixture, self.root)[0]], [240, 168])

    def test_nearest_texture_convention_alpha_and_opaque_curve(self):
        def hit(u, v):
            return Hit(.5, .2, 3, ((0, 0, 0, 1, u, v, 0),)*3, (.3, .3, .4))

        atlas = bytes((192, 128, 64, 255, 0, 0, 0, 0, 32, 16, 8, 255, 0, 0, 0, 0))
        self.assertEqual(sample_atlas(hit(.25, .25), 2, 2, atlas), ((0, 0), (192, 128, 64, 255)))
        self.assertEqual(sample_atlas(hit(.25, .75), 2, 2, atlas), ((0, 1), (32, 16, 8, 255)))
        self.assertIsNone(sample_atlas(hit(.75, .25), 2, 2, atlas))
        self.assertIsNone(sample_atlas(hit(.5, .25), 2, 2, atlas))
        self.assertEqual(quantized_opaque_color((192, 128, 64, 255), (0, .8), ENV), [54, 36, 18, 255])

    def test_three_source_textured_probes_and_depth(self):
        result = self.verify()
        self.assertEqual(len(result["probes"]), 3)
        self.assertEqual([p["pixel_gl"] for p in result["probes"]], self.probes)
        self.assertEqual(result["field"]["channels"], (0, 12))
        line = result["selection_line_control"]
        self.assertEqual(line["pixel_gl"], self.line_pixel)
        self.assertNotIn(self.line_pixel, self.probes)
        self.assertAlmostEqual(line["expected_depth"], .4245)
        self.assertAlmostEqual(line["observed_depth"], .4245)
        for probe in result["probes"]:
            self.assertEqual(probe["expected_rgba"], probe["observed_rgba"])
            self.assertAlmostEqual(probe["expected_depth"], .4625)

    def test_wrong_bound_light_pending_field_and_texture_refuse(self):
        self.joint["torso"]["material"]["uniform_sky_block"] = [1, 0]
        with self.assertRaisesRegex(ValueError, "wrong independently eased"):
            self.verify()
        self.joint["torso"]["material"]["uniform_sky_block"] = [0, .8]
        self.joint["torso"]["texture_profile"]["min_filter"] = 0x2601
        with self.assertRaisesRegex(ValueError, "not the normalized RGBA8 nearest"):
            self.verify()
        self.joint["sample"]["ready"] = False
        with self.assertRaisesRegex(ValueError, "Computed and Ready"):
            self.verify()

    def test_observed_uv_or_helmet_matrix_cannot_drive_reference(self):
        reads = []
        original = Path.read_bytes

        def read(path):
            reads.append(path.name)
            return original(path)

        with patch.object(Path, "read_bytes", read):
            self.joint["torso"]["uvs"][0][0] += .01
            with self.assertRaisesRegex(ValueError, "authored Box UV"):
                self.verify()
            self.joint["torso"]["uvs"][0][0] -= .01
            self.joint["worn"]["primitives"][0]["mvp"][12] = .1
            with self.assertRaisesRegex(ValueError, "actual helmet MVP uniform"):
                self.verify()
        self.assertNotIn(DEPTH_FILE, reads)
        self.assertNotIn("leather_head.png", reads)

    def test_wrong_frame_depth_or_world_profile_refuse(self):
        self.joint["depth"]["capture_sequence"] += 1
        with self.assertRaisesRegex(ValueError, "same-frame torso depth capture_sequence"):
            self.verify()
        self.joint["depth"]["capture_sequence"] -= 1
        self.joint["depth"]["samples"] = 4
        with self.assertRaisesRegex(ValueError, "unsupported world depth profile"):
            self.verify()
        self.joint["depth"]["samples"] = 0
        x, y = self.probes[0]
        damaged = bytearray(self.depth_payload)
        struct.pack_into("<f", damaged, (y*EXTENT[0] + x)*4, .4625 - 2*DEPTH_TOLERANCE)
        self.depth_path.write_bytes(damaged)
        with self.assertRaisesRegex(ValueError, "world D24 depth differs"):
            self.verify()

    def test_pixel_only_change_is_refused_without_choosing_another(self):
        x, y = self.probes[0]
        w, h = EXTENT
        damaged = bytearray(self.png_pixels)
        offset = ((h - 1 - y)*w + x)*4
        damaged[offset:offset+4] = bytes((233, 55, 73, 255))
        self.png_path.write_bytes(capture_png(w, h, damaged))
        with self.assertRaisesRegex(ValueError, "source torso RGB differs"):
            self.verify()

    def test_outline_attests_same_ordered_source_issue_before_readbacks(self):
        outline = self.joint["selection_outline"]
        original = Path.read_bytes
        reads = []

        def read(path):
            reads.append(path.name)
            return original(path)

        with patch.object(Path, "read_bytes", read):
            outline["streaming_frame_epoch"] += 1
            with self.assertRaisesRegex(ValueError, "same-frame selection outline pass streaming_frame_epoch"):
                self.verify()
            outline["streaming_frame_epoch"] -= 1
            for key, invalid in (("break_in_reach", False), ("holding_block", True), ("halo_draws", 1)):
                previous = outline[key]
                outline[key] = invalid
                with self.assertRaisesRegex(ValueError, "selection geometry disagrees"):
                    self.verify()
                outline[key] = previous
            for field in ("submitted_color", "bound_color"):
                rgba = outline["issues"][0][field]
                rgba[3] = 1
                with self.assertRaisesRegex(ValueError, "selection line color"):
                    self.verify()
                rgba[3] = .6
            outline["issues"][0]["depth_write"] = False
            with self.assertRaisesRegex(ValueError, "actual selection line issue/state is unsupported"):
                self.verify()
            outline["issues"][0]["depth_write"] = True
            outline["issues"][0]["bound_mvp"][12] += .1
            with self.assertRaisesRegex(ValueError, "selection line bound MVP"):
                self.verify()
        self.assertNotIn(DEPTH_FILE, reads)
        self.assertNotIn("leather_head.png", reads)

    def test_line_control_cannot_be_replaced_by_hidden_torso(self):
        x, y = self.line_pixel
        damaged = bytearray(self.depth_payload)
        struct.pack_into("<f", damaged, 4*(y*EXTENT[0] + x), .4625)
        self.depth_path.write_bytes(damaged)
        with self.assertRaisesRegex(ValueError, "source selection-line D24 depth differs"):
            self.verify()

    def test_homogeneous_line_clip_carries_depth_without_endpoint_fitting(self):
        self.assertEqual(clip_outline((-2, 0, -.5, 1), (0, 0, .5, 1), 100, 80),
                         [(0, 40, .5), (50, 40, .75)])
        self.assertIsNone(clip_outline((-2, 0, 0, 1), (-3, 0, 0, 1), 100, 80))


if __name__ == "__main__":
    unittest.main()
