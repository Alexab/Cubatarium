import copy
import json
import math
from pathlib import Path
import tempfile
import unittest

import engine_fp_procedural_reference as oracle


def idle_motion():
    return {"use_held": False, "offhand_active": False, "authored_bow": False, "has_animation": False,
            "carry_hands": 0, "use_phase": 0, "bow_charge": 0, "bow_weight": 0, "throw_charge": 0, "dig": -1,
            "wield_offset": [.12, -.08], "bob_phase": 0, "bob": [0, 0]}


def source():
    arm = json.loads(oracle.read_pinned(oracle.ROOT / "bin" / oracle.ARM_REL, oracle.ARM_SHA))
    atlas = oracle.decode_png_rgba(oracle.read_pinned(oracle.ROOT / "bin" / oracle.ARM_TEXTURE_REL, oracle.ARM_TEXTURE_SHA))
    return arm, atlas


def binder():
    return {"program": 9, "texture": 22, "linked": True,
            "source_uv": [n for uv in oracle.UVS for n in uv], "source_indices": list(oracle.INDICES),
            "primitive_mode": 4, "index_type": 0x1405, "vao": 4, "element_buffer": 5,
            "position_enabled": True, "position_type": 0x1406, "position_size": 3, "position_stride": 20,
            "position_offset": 0, "position_normalized": False, "position_integer": False, "position_buffer": 6,
            "uv_enabled": True, "uv_type": 0x1406, "uv_size": 2, "uv_stride": 20, "uv_offset": 12,
            "uv_normalized": False, "uv_integer": False, "uv_buffer": 6,
            "active_texture": 0x84C0, "sampler_binding": 0, "sampler_location": 2, "sampler_value": 0,
            "light_location": 3, "light_intensity": .25, "anim_frame_location": -1, "anim_frame_count_location": -1,
            "anim_frame_value": -1, "anim_frame_count_value": -1, "texture_width": 1, "texture_height": 1,
            "internal_format": 0x8058, "red_type": 0x8C17, "color_bits": [8, 8, 8, 8], "base_level": 0,
            "max_level": 1000, "min_filter": 0x2600, "mag_filter": 0x2600, "wrap_s": 0x2901, "wrap_t": 0x2901,
            "depth_test": True, "depth_write": True, "depth_func": 0x0201, "cull": False,
            "blend": True, "framebuffer_srgb": False, "blend_src_rgb": 0x0302, "blend_dst_rgb": 0x0303,
            "blend_src_alpha": 0x0302, "blend_dst_alpha": 0x0303, "blend_equation_rgb": 0x8006,
            "blend_equation_alpha": 0x8006, "color_write": [True] * 4}


class FpProceduralReferenceTest(unittest.TestCase):
    def test_exact_fallback_transform_and_fixed_source_selector(self):
        raw_arm, _ = source()
        arms, socket, _, offset, extent, rod = oracle.source_pose(raw_arm, idle_motion())
        for actual, expected in zip(socket, (0., -.574875, -.1386), strict=True):
            self.assertAlmostEqual(actual, expected)
        for actual, expected in zip(offset, (0., -.5030458508937587, -.2736909817074158), strict=True):
            self.assertAlmostEqual(actual, expected)
        for actual, expected in zip(extent, (.0595, .20417469655494888, .3131256304791939), strict=True):
            self.assertAlmostEqual(actual, expected)
        selected, counts = oracle.select_probes(arms, rod)
        self.assertEqual(counts["visible_opaque_candidates"], 2491)
        self.assertEqual([(p, h.primitive) for p, h, _ in selected], [((1074, 174), 3), ((1162, 24), 4), ((1160, 124), 4)])
        for i, (pixel, hit, right_depth) in enumerate(selected):
            self.assertGreaterEqual(hit.margin, oracle.PROBE_MARGIN)
            self.assertGreater(right_depth, hit.depth)
            for previous, *_ in selected[:i]:
                self.assertGreaterEqual(math.dist(pixel, previous), oracle.PROBE_SEPARATION)
        self.assertEqual(oracle.mesh_hash(), 10769351474325007673)

    def test_only_model_override_is_permitted_and_must_be_absent(self):
        original = json.loads(oracle.read_pinned(oracle.ROOT / oracle.ITEM_DEFINITION, oracle.TOOL_DEF_SHA))
        with tempfile.TemporaryDirectory() as temp:
            missing = Path(temp) / "missing.gltf"
            staged = original | {"model": missing.as_posix()}
            oracle.check_item_sources(original, staged, missing)
            oracle.check_item_sources(original, staged | {"model": str(missing)}, missing)
            with self.assertRaisesRegex(ValueError, "change only"):
                oracle.check_item_sources(original, staged | {"visual": {"wield_scale": 9}}, missing)
            with self.assertRaisesRegex(ValueError, "change only"):
                oracle.check_item_sources(original, staged | {"stack_max": True}, missing)
            with self.assertRaisesRegex(ValueError, "absent external"):
                oracle.check_item_sources(original, staged, missing.with_suffix(".json"))
            missing.touch()
            with self.assertRaisesRegex(ValueError, "absent external"):
                oracle.check_item_sources(original, staged, missing)

    def test_actual_indexed_issue_and_metal_profile_reject_false_proofs(self):
        profile = binder()
        oracle.verify_binder(profile, 9, 22, .25)
        for changed, error in (({"program": 10}, "program or metal texture"), ({"source_indices": [0] * 36}, "UV/index order"),
                               ({"light_intensity": 1.}, "gain differs"), ({"uv_offset": 8}, "indexed float32 VAO layout"),
                               ({"texture_height": 16}, "normalized RGBA8"), ({"wrap_t": 0x812F}, "nearest/repeat"),
                               ({"color_write": [True, True, True, 1]}, "depth/color state")):
            with self.subTest(changed=changed), self.assertRaisesRegex(ValueError, error):
                oracle.verify_binder(profile | changed, 9, 22, .25)

    def test_draw_links_one_real_source_rod_and_all_six_arm_occluders(self):
        raw_arm, atlas = source()
        poses = oracle.source_pose(raw_arm, idle_motion())
        arms, socket, root, offset, size, rod = poses
        cubes = oracle.source_cubes(raw_arm, (arms, None, None), atlas)
        missing = oracle.ROOT / "owned/missing.gltf"
        ids = {key: n for n, key in enumerate(oracle.IDENTITY, 1)}
        material = ids | {"id": oracle.ITEM, "requested": True, "issued": True, "overflow": False,
                          "unsupported": False, "left": False, "world_requested": True, "world_program_ready": True,
                          "texture_role": "metal_solid", "source_read": False, "fallback_rod": True,
                          "parsed_part_count": 0, "part_count": 1, "issued_parts": 1, "model_path": str(missing),
                          "part_rgb": oracle.SELECTOR.copy(), "expected_program": 9, "unlit_program": 10,
                          "metal_texture": 22, "mvp_location": 5, "requested_intensity": .25,
                          "socket": socket, "root_mvp": root, "bound_mvp": rod, "part_offset": offset, "part_extent": size,
                          "source_positions": [n for p in oracle.POSITIONS for n in p], "source_mesh_hash": oracle.mesh_hash(),
                          "binder": binder()}
        arm_rows = [{"hand": cube.hand, "bone": cube.bone, "cube": cube.ordinal, "indices": 36,
                     "mesh_hash": cube.hash, "program": 9, "texture": 19, "mvp_location": 5, "bound_mvp": cube.mvp}
                    for cube in cubes]
        audit = ids | {"procedural_material": material, "occlusion": {"arms": arm_rows}}
        self.assertEqual(oracle.verify_draw(audit, poses, cubes, missing, .25)[1], 0.)
        faults = (({"issued_parts": 2}, "one actual ordinary"), ({"source_read": True}, "one actual ordinary"),
                  ({"part_rgb": list(oracle.METAL[:3])}, "source selector"), ({"part_extent": (.07, .38, .07)}, "source procedural part_extent"),
                  ({"source_mesh_hash": oracle.mesh_hash() ^ 1}, "interleaved/index FNV"),
                  ({"capture_sequence": 9}, "frame/actor identity"))
        for fields, error in faults:
            with self.subTest(fields=fields), self.assertRaisesRegex(ValueError, error):
                oracle.verify_draw(audit | {"procedural_material": material | fields}, poses, cubes, missing, .25)
        wrong = copy.deepcopy(audit)
        wrong["occlusion"]["arms"][5]["mesh_hash"] ^= 1
        with self.assertRaisesRegex(ValueError, "authored procedural arm occluder"):
            oracle.verify_draw(wrong, poses, cubes, missing, .25)

    def test_shaded_source_is_metal_texel_not_color_selector(self):
        self.assertEqual(oracle.METAL, (180, 185, 195, 255))
        expected = oracle.reference_rgba(oracle.METAL, .0673211744448954)
        self.assertEqual(expected, [49, 51, 54, 255])
        self.assertNotEqual(expected, oracle.reference_rgba((*oracle.SELECTOR, 255), .0673211744448954))
        oracle.verify_pixel((0, 0), [51, 51, 52, 255], expected)
        for wrong in ([52, 51, 54, 255], [49, 51, 54, 254], [0, 0, 0, 255]):
            with self.subTest(wrong=wrong), self.assertRaisesRegex(ValueError, "visible world-lit procedural RGBA differs"):
                oracle.verify_pixel((0, 0), wrong, expected)


if __name__ == "__main__":
    unittest.main()
