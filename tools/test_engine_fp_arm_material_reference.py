import copy
import json
import struct
import unittest

import engine_fp_arm_material_reference as oracle


class FpArmMaterialTest(unittest.TestCase):
    def source(self):
        raw = json.loads(oracle.read_pinned(oracle.ROOT / oracle.ARM_REL, oracle.ARM_SHA))
        atlas = oracle.decode_png_rgba(oracle.read_pinned(oracle.ROOT / oracle.ATLAS_REL, oracle.ATLAS_SHA))
        mvp = (1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)
        bones = [(hand, hand + segment, cube, mvp) for hand in ("right", "left")
                 for segment, cube in (("Arm", 0), ("Forearm", 0), ("Forearm", 1))]
        cubes = oracle.source_cubes(raw, (bones, None, None), atlas)
        return cubes, atlas

    def test_fixed_source_uv_and_actual_pose_mesh_hashes(self):
        cubes, atlas = self.source()
        self.assertEqual(atlas[:2], (256, 256))
        self.assertEqual([cube.hash for cube in cubes], [
            16991133057693695677, 5245186601463521017, 5171214681722743377,
            15248625967194185193, 17437532945752853677, 8364385593050599301,
        ])
        source = {"origin": [0, 0, 0], "size": [4, 6, 4], "uv": [1, 65]}
        normal = oracle.box_uv(source, (256, 256), False)
        mirrored = oracle.box_uv(source, (256, 256), True)
        self.assertEqual(cubes[0].uvs, normal)
        self.assertEqual(normal[0], (13.5 / 256, 74.5 / 256))
        self.assertEqual({point for point in normal}, set(mirrored))
        self.assertNotEqual(normal, mirrored)

    def test_independent_world_gain_preserves_alpha_and_unit_gain(self):
        texel = (190, 141, 106, 255)
        self.assertEqual(oracle.reference_rgba(texel, .0673211744448954), [52, 36, 25, 255])
        self.assertEqual(oracle.reference_rgba(texel, 1.), list(texel))
        self.assertEqual(oracle.reference_rgba((10, 50, 235, 192), 0.), [0, 0, 0, 192])
        self.assertNotEqual(oracle.reference_rgba(texel, .25), [round(value * .25) for value in texel[:3]] + [255])

    def issue(self):
        cube = self.source()[0][0]
        row = {"arm_issue_index": 0, "program": 9, "texture": 20, "linked": True,
               "source_uv": [component for uv in cube.uvs for component in uv],
               "source_indices": list(oracle.INDICES), "primitive_mode": 4, "index_type": 0x1405,
               "vao": 4, "element_buffer": 5,
               "position_enabled": True, "position_type": 0x1406, "position_size": 3,
               "position_stride": 20, "position_offset": 0, "position_normalized": False,
               "position_integer": False, "position_buffer": 6,
               "uv_enabled": True, "uv_type": 0x1406, "uv_size": 2, "uv_stride": 20, "uv_offset": 12,
               "uv_normalized": False, "uv_integer": False, "uv_buffer": 6,
               "active_texture": 0x84C0, "sampler_binding": 0, "sampler_location": 2, "sampler_value": 0,
               "light_location": 3, "light_intensity": .25,
               "anim_frame_location": -1, "anim_frame_count_location": -1, "anim_frame_value": -1,
               "anim_frame_count_value": -1, "texture_width": 256, "texture_height": 256,
               "internal_format": 0x8058, "red_type": 0x8C17, "color_bits": [8, 8, 8, 8],
               "base_level": 0, "max_level": 1000, "min_filter": 0x2600, "mag_filter": 0x2600,
               "wrap_s": 0x812F, "wrap_t": 0x812F,
               "depth_test": True, "depth_write": True, "depth_func": 0x0201, "cull": False, "blend": True,
               "blend_src_rgb": 0x0302, "blend_dst_rgb": 0x0303, "blend_src_alpha": 0x0302,
               "blend_dst_alpha": 0x0303, "blend_equation_rgb": 0x8006, "blend_equation_alpha": 0x8006,
               "color_write": [True] * 4, "framebuffer_srgb": False}
        return row, cube

    def test_actual_issue_cannot_use_world_gain_in_studio_program_or_wrong_binding(self):
        row, cube = self.issue()
        posed = {"program": 9, "texture": 20}
        self.assertEqual(oracle.verify_arm_issue(row, 0, posed, cube, 9, 20, .25)["mesh_hash"], cube.hash)
        controls = (
            ({"program": 10}, "authored right-arm indexed issue"),
            ({"light_intensity": 1.}, "independent current eye field"),
            ({"light_intensity": 0.}, "independent current eye field"),
            ({"anim_frame_count_location": 7, "anim_frame_count_value": 1}, "world-lit level-zero program"),
            ({"uv_offset": 8}, "source float32 position/UV layout"),
            ({"uv_buffer": 7}, "source float32 position/UV layout"),
            ({"source_uv": [0.0] * 48}, "UV/index order differs"),
            ({"min_filter": 0x2601}, "level-zero nearest/clamp atlas"),
            ({"blend_dst_alpha": 1}, "opaque depth/color composition"),
        )
        for mutate, expected in controls:
            with self.subTest(mutate=mutate), self.assertRaisesRegex(ValueError, expected):
                oracle.verify_arm_issue({**row, **mutate}, 0, posed, cube, 9, 20, .25)

    def test_readback_checks_actual_transfer_target_and_state_restoration(self):
        state = {"read_framebuffer": 0, "read_buffer": 0x0405, "pixel_pack_buffer": 2,
                 "pack_alignment": 4, "pack_row_length": 8, "pack_skip_rows": 2, "pack_skip_pixels": 3,
                 "pack_swap_bytes": 0, "active_texture": 0x84C1, "unit0_texture": 7}
        clear = {"codes": [], "truncated": False}
        receipt = {"before": state, "after": state.copy(), "before_observed": True, "after_observed": True,
                   "setup_attempted": True, "read_attempted": True, "restore_attempted": True,
                   "state_restored": True, "accepted": True, "target_matches": True,
                   "texture_extent_matches": True, "receipt_inline_bytes": 400,
                   "errors": {name: clear.copy() for name in
                              ("prior", "snapshot", "setup", "read", "restore", "post_snapshot")}}
        oracle.verify_color_readback(receipt)
        changed_extent = {**receipt, "texture_extent_matches": False}
        with self.assertRaisesRegex(ValueError, "incomplete actual FP arm color"):
            oracle.verify_color_readback(changed_extent)
        changed_state = {**receipt, "after": {**state, "read_buffer": 0x0404}}
        with self.assertRaisesRegex(ValueError, "GL state differs"):
            oracle.verify_color_readback(changed_state)
        changed_errors = copy.deepcopy(receipt)
        changed_errors["errors"]["read"]["codes"] = [0x0502]
        with self.assertRaisesRegex(ValueError, "GL error"):
            oracle.verify_color_readback(changed_errors)

    def test_exact_frame_identity_and_observed_pixel_gate(self):
        ids = {key: index for index, key in enumerate(oracle.IDENTITY, 1)}
        oracle.verify_identity(ids, ids, oracle.IDENTITY, "payload")
        with self.assertRaisesRegex(ValueError, "payload frame/actor identity differs"):
            oracle.verify_identity({**ids, "capture_sequence": 2}, ids, oracle.IDENTITY, "payload")
        pixel = (1124, 100)
        expected = [52, 36, 25, 255]
        oracle.verify_pixel(pixel, expected, [50, 36, 27, 255])
        for modified in ([49, 36, 25, 255], [52, 36, 25, 254], [190, 141, 106, 255]):
            with self.assertRaisesRegex(ValueError, "world-lit arm RGBA differs"):
                oracle.verify_pixel(pixel, expected, modified)
        hit = .9500485944466752
        ok = struct.pack("<f", hit)
        self.assertEqual(oracle.check_depth((0, 0), 1, (ok, ok), hit, hit)["expected"], (hit, hit))
        with self.assertRaisesRegex(ValueError, "arm/tool depth mismatch"):
            oracle.check_depth((0, 0), 1, (ok, struct.pack("<f", .85)), hit, hit)


if __name__ == "__main__":
    unittest.main()
