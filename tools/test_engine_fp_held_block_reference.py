import copy
import json
import math
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch

import engine_fp_held_block_reference as oracle
from prepare_render_references import fixture


class FpHeldBlockReferenceTest(unittest.TestCase):
    def source(self):
        runtime = oracle.ROOT
        arm = json.loads(oracle.read_pinned(runtime / oracle.ARM_REL, oracle.ARM_SHA))
        definition = json.loads(oracle.read_pinned(runtime / oracle.DEFINITION_REL, oracle.DEFINITION_SHA))
        texture = oracle.read_pinned(runtime / oracle.TEXTURE_REL, oracle.TEXTURE_SHA)
        return arm, oracle.stone_atlas(definition, texture)

    def motion(self):
        return {"use_held": False, "offhand_active": False, "authored_bow": False,
                "has_animation": False, "carry_hands": 0, "use_phase": 0, "bow_charge": 0,
                "bow_weight": 0, "throw_charge": 0, "dig": -1, "wield_offset": [.12, -.08],
                "bob_phase": 0, "bob": [0, 0]}

    def binder(self, gain):
        return {"program": 9, "texture": 20, "linked": True,
                "source_uv": [n for uv in oracle.UVS for n in uv], "source_indices": list(oracle.INDICES),
                "primitive_mode": 4, "index_type": 0x1405, "vao": 4, "element_buffer": 5,
                "position_enabled": True, "position_type": 0x1406, "position_size": 3,
                "position_stride": 20, "position_offset": 0, "position_normalized": False,
                "position_integer": False, "position_buffer": 6,
                "uv_enabled": True, "uv_type": 0x1406, "uv_size": 2, "uv_stride": 20, "uv_offset": 12,
                "uv_normalized": False, "uv_integer": False, "uv_buffer": 6,
                "active_texture": 0x84C0, "sampler_binding": 0, "sampler_location": 2, "sampler_value": 0,
                "light_location": 3, "light_intensity": gain, "anim_frame_location": -1,
                "anim_frame_count_location": -1, "anim_frame_value": -1, "anim_frame_count_value": -1,
                "texture_width": 96, "texture_height": 16, "internal_format": 0x8058, "red_type": 0x8C17,
                "color_bits": [8, 8, 8, 8], "base_level": 0, "max_level": 1000,
                "min_filter": 0x2600, "mag_filter": 0x2600, "wrap_s": 0x2901, "wrap_t": 0x2901,
                "depth_test": True, "depth_write": True, "depth_func": 0x0201, "cull": False,
                "blend": True, "framebuffer_srgb": False, "blend_src_rgb": 0x0302, "blend_dst_rgb": 0x0303,
                "blend_src_alpha": 0x0302, "blend_dst_alpha": 0x0303,
                "blend_equation_rgb": 0x8006, "blend_equation_alpha": 0x8006, "color_write": [True] * 4}

    def transfer(self, color):
        before = {"read_framebuffer": 0, "pixel_pack_buffer": 0, "pack_alignment": 4,
                  "pack_row_length": 0, "pack_skip_rows": 0, "pack_skip_pixels": 0, "pack_swap_bytes": 0}
        if color:
            before.update(read_buffer=0x405, active_texture=0x84C0, unit0_texture=23)
        return {"before": before, "after": dict(before), "before_observed": True, "after_observed": True,
                "setup_attempted": True, "read_attempted": True, "restore_attempted": True,
                "state_restored": True, "accepted": True, "target_matches": True, "texture_extent_matches": True,
                "receipt_inline_bytes": 400,
                "errors": {key: {"codes": [], "truncated": False} for key in
                           ("prior", "snapshot", "setup", "read", "restore", "post_snapshot")}}

    def test_legacy_shader_matches_lf_archive_and_windows_checkout(self):
        original = fixture("legacy-item.glsl")
        name = "fshader_fp_legacy_item.glsl"
        current = oracle.read_pinned(oracle.ROOT / "shaders" / name, oracle.SHADER_HASHES[name])
        self.assertEqual(current.split(b"\r\n"), original.split(b"\n"))
        self.assertNotIn(b"\r", original)

    def test_real_stone_row_orientation_and_geometry_hash(self):
        _, atlas = self.source()
        self.assertEqual(atlas[:2], (96, 16))
        self.assertEqual(oracle.sha256(atlas[2]), "0105d671462bb01a4a8da32845829c42a32ea04582b0317387371d023556ae0a")
        self.assertEqual(oracle.mesh_hash(), 10769351474325007673)
        self.assertEqual(oracle.UVS[0], (0, 1))
        self.assertEqual(oracle.UVS[16], (oracle.f32(4 / 6), 0))
        first, second = atlas[2][:64], atlas[2][64:128]
        self.assertEqual(first, second)
        tile = oracle.decode_png_rgba((oracle.ROOT / oracle.TEXTURE_REL).read_bytes())[2]
        self.assertEqual(atlas[2][6 * 64:7 * 64], tile[64:128])
        self.assertNotEqual(atlas[2][6 * 64:7 * 64], tile[14 * 64:15 * 64])

    def test_fixed_pose_selects_three_before_any_capture_payload(self):
        arm, atlas = self.source()
        arms, socket, _, block = oracle.source_pose(arm, self.motion())
        self.assertAlmostEqual(socket[1], -.574875)
        self.assertAlmostEqual(socket[2], -.1386)
        selected, counts = oracle.select_probes(arms, block, atlas)
        self.assertEqual(counts["visible_opaque_candidates"], 1729)
        self.assertEqual([(pixel, hit.primitive) for pixel, hit, *_ in selected],
                         [((1122, 88), 4), ((990, 92), 3), ((1058, 178), 2)])
        for index, (pixel, hit, right, _, rgba) in enumerate(selected):
            self.assertGreaterEqual(hit.margin, oracle.PROBE_MARGIN)
            self.assertEqual(rgba[-1], 255)
            self.assertGreater(right, hit.depth)
            for previous, *_ in selected[:index]:
                self.assertGreaterEqual(math.dist(pixel, previous), oracle.PROBE_SEPARATION)
        for motion, error in (({"bob": [.12, 0]}, "disagrees"), ({"wield_offset": [0, 0]}, "offset exceeds"),
                              ({"offhand_active": True}, "non-idle")):
            with self.subTest(motion=motion), self.assertRaisesRegex(ValueError, error):
                oracle.source_pose(arm, self.motion() | motion)

    def test_distinguishes_wrong_live_sampler_shader_gain_and_indexed_cube(self):
        row = self.binder(.25)
        oracle.verify_binder(row, 9, 20, .25, (96, 16))
        cases = (({"wrap_s": 0x812F}, "nearest/repeat"), ({"program": 10}, "actual held stone program"),
                 ({"light_intensity": 1.}, "differs from the independent eye field"),
                 ({"source_indices": [0] * 36}, "UV/index order"), ({"source_uv": [0] * 48}, "UV/index order"),
                 ({"uv_stride": 16}, "indexed float32 VAO layout"),
                 ({"blend_dst_alpha": 1}, "depth/color state differs"))
        for change, expected in cases:
            with self.subTest(change=change), self.assertRaisesRegex(ValueError, expected):
                oracle.verify_binder(row | change, 9, 20, .25, (96, 16))

    def synthetic_capture(self, folder):
        arm, atlas = self.source()
        motion = self.motion()
        arms, socket, root, block = oracle.source_pose(arm, motion)
        environment = {"day_night_factor": 1., "moon_night_factor": 0., "weather_sky_attenuation": 1.,
                       "precipitation_intensity": 0., "min_ambient": .12}
        gain = oracle.field_gain(0, 12, environment)
        identity = {"capture_sequence": 7, "world_epoch": 3, "streaming_frame_epoch": 12,
                    "actor_id": 20, "item_instance": 0}
        width, height = oracle.EXTENT
        viewport = [0, 0, width, height]
        size = width * height * 4
        material = identity | {"id": "stone", "atlas_name": "stone", "requested": True, "issued": True,
                               "overflow": False, "unsupported": False, "left": False, "world_requested": True,
                               "world_program_ready": True, "expected_program": 9, "unlit_program": 10,
                               "catalog_atlas": 20, "mvp_location": 5, "requested_intensity": gain,
                               "root_mvp": root, "bound_mvp": block, "socket": socket,
                               "source_positions": [n for p in oracle.POSITIONS for n in p],
                               "source_mesh_hash": oracle.mesh_hash(), "binder": self.binder(gain),
                               "rgba": identity | {"file": oracle.RGBA_FILE, "format": "rgba8-bottom-up",
                                                   "width": width, "height": height, "bytes": size,
                                                   "viewport": viewport, "framebuffer": 0, "read_framebuffer": 0,
                                                   "readback": self.transfer(True)},
                               "atlas_readback": identity | {"file": oracle.ATLAS_FILE, "format": "rgba8", "level": 0,
                                                             "width": 96, "height": 16, "bytes": 96 * 16 * 4,
                                                             "texture": 20, "readback": self.transfer(True)}}
        arm_rows = [{"hand": hand, "bone": bone, "cube": ordinal, "indices": 36, "mesh_hash": 10,
                     "program": 9, "texture": 19, "mvp_location": 5, "bound_mvp": mvp}
                    for hand, bone, ordinal, mvp in arms]
        stage_specs = (("right-arm", "fp-right-arm.depth-f32", 3), ("full-viewmodel", "fp-full.depth-f32", 6))
        stages = [identity | {"stage": stage, "file": file, "arm_issue_count": count, "context_profile_mask": 1,
                              "context_core": True, "polygon_mode_raw_slots": [0x1B02, -1], "polygon_mode": 0x1B02,
                              "gl_errors": {key: [] for key in ("prior", "viewport_and_fbos", "context_profile",
                                            "depth_bits", "component_type", "depth_and_raster_state", "polygon_mode")},
                              "viewport": viewport, "framebuffer": 0, "read_framebuffer": 0, "bytes": size,
                              "format": "f32-le-bottom-up", "depth_bits": 24, "component_type": 0x8C17,
                              "samples": 0, "sample_buffers": 0, "depth_range": [0, 1], "clear_depth": 1,
                              "depth_func": 0x0201, "depth_test": True, "depth_write": True, "face_cull": False,
                              "scissor": False, "stencil": False, "depth_clamp": False, "polygon_offset": False,
                              "payload_capacity": width * height, "float_bytes": 4, "vector_inline_bytes": 24,
                              "requested_buffer_bytes": size + 39, "readback_state": self.transfer(False)}
                  for stage, file, count in stage_specs]
        positions = {"eye_position": [0., 5., 0.], "body_origin": [0., 4., 0.], "camera_position": [0., 5., 0.]}
        audit = identity | {"id": "stone", "hand": "right", "audit_sequence": 7, "positions": positions,
                            "item_light_intensity": gain, "environment": environment,
                            "light_sample": {"physical": True, "ready": True, "state": 2, "packed": 192,
                                             "sky": 0, "block_light": 12, "cell": [0, 5, 0],
                                             "field_incarnation": 2, "field_revision": 5},
                            "occlusion": {"arm_directory": str((folder / "bin" / oracle.ARM_REL).parent),
                                          "arm_file": oracle.ARM_REL.name, "species": "human",
                                          "backend": "bone_skeleton", "has_arm_source": True,
                                          "appearance": "male/short/chestnut", "geometry": oracle.ARM_GEOMETRY,
                                          "motion": motion, "arms": arm_rows, "stages": stages}, "block_material": material}
        frame = identity | {"id": "stone", "active_item": "stone", "subject": "block", "file": "stone.png",
                            "stage": "static", "carry_hands": 0, "active_count": 1, "active_item_instance": 0,
                            "positions": positions, "eye_light_packed": 192, "fp_held_block": audit}
        report = {"passed": True, "request": oracle.REQUEST, "frames": [frame]}
        report_path = folder / "native.json"
        report_path.write_text(json.dumps(report), encoding="utf-8")
        fixture_path = folder / "fixture.json"
        fixture_path.write_text("{}", encoding="utf-8")
        (folder / oracle.ATLAS_FILE).write_bytes(atlas[2])
        selected, _ = oracle.select_probes(arms, block, atlas)
        rgba, right_depth, full_depth = (bytearray(size) for _ in range(3))
        for (x, y), hit, right, _, source in selected:
            offset = 4 * (y * width + x)
            rgba[offset:offset+4] = bytes(oracle.reference_rgba(source, gain))
            struct.pack_into("<f", right_depth, offset, right)
            struct.pack_into("<f", full_depth, offset, hit.depth)
        for name, data in ((oracle.RGBA_FILE, rgba), (stage_specs[0][1], right_depth), (stage_specs[1][1], full_depth)):
            (folder / name).write_bytes(data)
        return report_path, fixture_path, report, (oracle.REQUEST, arm, atlas)

    def test_complete_join_rejects_stale_transfer_field_rgb_atlas_and_depth(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            report_path, fixture_path, report, sources = self.synthetic_capture(folder)
            # Exercise the real two-file identity check without a pre-existing bin tree.
            for name, digest in oracle.SHADER_HASHES.items():
                source = oracle.read_pinned(oracle.ROOT / "shaders" / name, digest)
                for base in (folder / "shaders", folder / "bin/shaders"):
                    base.mkdir(parents=True, exist_ok=True)
                    (base / name).write_bytes(source)
            with patch.object(oracle, "ROOT", folder), patch.object(oracle, "fixture_sources", return_value=sources):
                runtime = folder / "bin/shaders" / name
                runtime.write_bytes(source + b"\n")
                with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
                    oracle.verify_capture(report_path, fixture_path)
                runtime.write_bytes(source)
                verified = oracle.verify_capture(report_path, fixture_path)
                self.assertTrue(verified["passed"])
                x, y = verified["probes"][0]["pixel_gl"]
                offset = (y * oracle.EXTENT[0] + x) * 4
                corruptions = ((oracle.ATLAS_FILE, 0, b"\x00", "actual bound stone level-zero"),
                               (oracle.RGBA_FILE, offset, b"\x00\x00\x00\xff", "world-lit stone RGBA differs"),
                               ("fp-full.depth-f32", offset, struct.pack("<f", .8), "arm/tool depth mismatch"))
                for file, at, values, error in corruptions:
                    path = folder / file
                    original = path.read_bytes()
                    path.write_bytes(original[:at] + values + original[at+len(values):])
                    with self.subTest(file=file), self.assertRaisesRegex(ValueError, error):
                        oracle.verify_capture(report_path, fixture_path)
                    path.write_bytes(original)
                for section, key, changed, error in (("rgba", "capture_sequence", 9, "frame/actor identity"),
                                                     ("field", "packed", True, "current physical field"),
                                                     ("atlas", "pack_skip_rows", 1, "GL state differs")):
                    wrong = copy.deepcopy(report)
                    audit = wrong["frames"][0]["fp_held_block"]
                    target = {"rgba": audit["block_material"]["rgba"], "field": audit["light_sample"],
                              "atlas": audit["block_material"]["atlas_readback"]["readback"]["after"]}[section]
                    target[key] = changed
                    report_path.write_text(json.dumps(wrong), encoding="utf-8")
                    with self.subTest(section=section), self.assertRaisesRegex(ValueError, error):
                        oracle.verify_capture(report_path, fixture_path)
                report_path.write_text(json.dumps(report), encoding="utf-8")
                self.assertEqual(oracle.verify_capture(report_path, fixture_path), verified)


if __name__ == "__main__":
    unittest.main()
