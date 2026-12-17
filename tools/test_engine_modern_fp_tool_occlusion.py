import copy
from pathlib import Path
import shutil
import struct
import tempfile
import unittest

from test_engine_legacy_fp_reference import constant_png
from engine_modern_fp_tool_occlusion import (
    ARM_REL, ARM_SHA, DEPTH_TOLERANCE, EXTENT, FP_MVP_TOLERANCE, ROOT,
    GL_PROFILE_QUERY_GROUPS, arm_source, authored_asset, check_depth, clip_triangle, depth_stages,
    load, raster, read_pinned, reference_depth, select_visible_and_occluded, sha256,
    source_pose, transform, verify_core_polygon_mode, verify_pose,
)
from engine_modern_fp_tool_reference import ASSETS, ITEM, PROBE_MARGIN, PROBE_SEPARATION, TEXEL


IDLE = {
    "use_held": False, "offhand_active": False, "authored_bow": False,
    "carry_hands": 0, "use_phase": 0, "bow_charge": 0, "bow_weight": 0, "throw_charge": 0,
    "dig": -1, "has_animation": False, "animation": -1,
    "wield_offset": [0, 0], "bob_phase": 0, "bob": [0, 0],
}


class FpToolSourcePoseTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        root = Path(temp.name)
        (root / "textures").mkdir()
        for name in ASSETS[:2]:
            shutil.copyfile(ROOT / "models/items" / ITEM / name, root / name)
        (root / ASSETS[2]).write_bytes(constant_png(2, 2, TEXEL))
        cls.geometry = authored_asset(root, {p: sha256((root / p).read_bytes()) for p in ASSETS})
        cls.raw_arm = load(ROOT / ARM_REL)
        cls.definition = load(ROOT / "content/items/wood_pickaxe.json")
        cls.gltf = load(root / "model.gltf")

    def poses(self, motion=IDLE):
        return source_pose(self.raw_arm, self.definition, self.gltf, self.geometry, motion, *EXTENT)

    def test_authored_shoulder_and_palm_in_source_units(self):
        read_pinned(ROOT / ARM_REL, ARM_SHA)
        socket, cubes = arm_source(self.raw_arm, "right")
        # The arm's source spans 12 world-model pixels and is fitted to .63 blocks.
        # The forearm's two cubes span 7 px vertically, bottom y=12, shoulder y=24.
        self.assertAlmostEqual(socket[0], 0)
        self.assertAlmostEqual(socket[1], (12 + .15 * 7 - 24) / 16 * .84)
        self.assertAlmostEqual(socket[2], (-2 / 16 - .04) * .84)
        self.assertEqual([(bone, index) for bone, index, _ in cubes],
                         [("rightArm", 0), ("rightForearm", 0), ("rightForearm", 1)])
        upper = cubes[0][2]
        expected = (0, (21 - 24) / 16 * .84, 0)
        for a, b in zip(transform(upper, (0, 0, 0, 1), 3), expected, strict=True):
            self.assertAlmostEqual(a, b)

    def test_issued_pose_join_rejects_wrong_cube_and_wrong_tool_matrix(self):
        arms, model, mvp = poses = self.poses()
        audit = {"occlusion": {"arms": [
            {"hand": hand, "bone": name, "cube": i, "bound_mvp": list(matrix),
             "indices": 36, "mesh_hash": 1, "program": 2, "texture": 3, "mvp_location": 4}
            for hand, name, i, matrix in arms]},
            "primitives": [{"model": list(model), "mvp": list(mvp)}]}
        self.assertEqual(verify_pose(audit, poses), 0)
        wrong = copy.deepcopy(audit)
        wrong["occlusion"]["arms"][2]["cube"] = 0
        with self.assertRaisesRegex(ValueError, "bone/cube"):
            verify_pose(wrong, poses)
        wrong = copy.deepcopy(audit)
        wrong["primitives"][0]["mvp"][12] += FP_MVP_TOLERANCE * 2
        with self.assertRaisesRegex(ValueError, "tool bound MVP"):
            verify_pose(wrong, poses)
        wrong = copy.deepcopy(audit)
        wrong["occlusion"]["arms"][1]["bound_mvp"][13] -= FP_MVP_TOLERANCE * 2
        with self.assertRaisesRegex(ValueError, "forearm|Forearm"):
            verify_pose(wrong, poses)
        with self.assertRaisesRegex(ValueError, "non-idle"):
            self.poses(dict(IDLE, dig=.25))

    def test_three_visible_probes_and_source_predicted_foreground(self):
        right, tool, left = reference_depth(*EXTENT, self.geometry, self.poses())
        visible, occluded = select_visible_and_occluded(right, tool, left)
        self.assertEqual(len(visible), 3)
        self.assertTrue(all(tool[p].margin >= PROBE_MARGIN for p in visible))
        self.assertTrue(all((a[0] - b[0])**2 + (a[1] - b[1])**2 >= PROBE_SEPARATION**2
                            for i, a in enumerate(visible) for b in visible[i + 1:]))
        self.assertNotIn(occluded, visible)
        self.assertGreater(tool[occluded].depth - right[occluded].depth, DEPTH_TOLERANCE)
        with self.assertRaisesRegex(ValueError, "foreground arm/tool"):
            select_visible_and_occluded({}, tool, left)


class FpToolDepthControlTest(unittest.TestCase):
    def test_core_single_polygon_enum_preserves_untouched_second_slot(self):
        actual = {"context_profile_mask": 1, "context_core": True,
                  "polygon_mode": 0x1B02, "polygon_mode_raw_slots": [0x1B02, -1]}
        verify_core_polygon_mode(actual)
        with self.assertRaisesRegex(ValueError, "core context"):
            verify_core_polygon_mode(dict(actual, context_profile_mask=2, context_core=False))
        with self.assertRaisesRegex(ValueError, "GL_FILL"):
            verify_core_polygon_mode(dict(actual, polygon_mode=0x1B01,
                                          polygon_mode_raw_slots=[0x1B01, -1]))
        with self.assertRaisesRegex(ValueError, "GL_FILL"):
            verify_core_polygon_mode(dict(actual, polygon_mode_raw_slots=[-1, 0x1B02]))

    def test_clip_and_independent_depth_interpolation(self):
        # One arm vertex is outside the left clip plane. The center is still
        # covered by the remaining polygon and at the known window depth .2.
        arm = ((-2, -.6, -.6, 1, 10), (.7, -.6, -.6, 1, 40), (0, .7, -.6, 1, 70))
        clipped = clip_triangle(arm)
        self.assertEqual(len(clipped), 2)
        self.assertTrue(all(-v[3] <= v[0] <= v[3] for tri in clipped for v in tri))
        self.assertTrue(any(v[0] == -1 and 10 < v[4] < 70 for tri in clipped for v in tri))
        hits = {}
        raster(arm, (0, 1, 2), 120, 120, -1, hits)
        self.assertAlmostEqual(hits[(60, 60)].depth, .2)
        tool = ((-.9, -.6, .2, 1), (.7, -.6, .2, 1), (0, .7, .2, 1))
        tool_hits = {}
        raster(tool, (0, 1, 2), 120, 120, 0, tool_hits)
        self.assertAlmostEqual(tool_hits[(60, 60)].depth, .6)

    def test_depth_receipts_require_real_format_frame_and_owner_bytes(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            width, height = 100, 60
            pixel = (20, 40)
            rows = []
            for (stage, name, arms), value in zip(
                    (("right-arm", "fp-right-arm.depth-f32", 3),
                     ("full-viewmodel", "fp-full.depth-f32", 6)), (.25, .25), strict=True):
                data = bytearray(struct.pack("<f", 1.0) * width * height)
                struct.pack_into("<f", data, (pixel[1] * width + pixel[0]) * 4, value)
                (path / name).write_bytes(data)
                rows.append({"stage": stage, "file": name, "arm_issue_count": arms,
                             "capture_sequence": 8, "streaming_frame_epoch": 55,
                             "viewport": [0, 0, width, height], "framebuffer": 0, "read_framebuffer": 0,
                             "format": "f32-le-bottom-up", "bytes": len(data), "depth_bits": 24,
                             "component_type": 0x8C17, "samples": 0, "sample_buffers": 0,
                             "depth_range": [0, 1], "clear_depth": 1, "depth_func": 0x0201,
                             "depth_test": True, "depth_write": True, "face_cull": False,
                             "context_profile_mask": 1, "context_core": True,
                             "polygon_mode": 0x1B02, "polygon_mode_raw_slots": [0x1B02, -1],
                             "gl_errors": {key: [] for key in GL_PROFILE_QUERY_GROUPS | {"prior"}},
                             "scissor": False, "stencil": False,
                             "depth_clamp": False, "polygon_offset": False,
                             "payload_capacity": width * height, "float_bytes": 4,
                             "vector_inline_bytes": 24, "requested_buffer_bytes": len(data) + 39})
            audit = {"audit_sequence": 8, "streaming_frame_epoch": 55, "occlusion": {"stages": rows}}
            buffers = depth_stages(audit, path, width, height)
            self.assertEqual(check_depth(pixel, width, buffers, .25, .25)["actual"], [.25, .25])
            # Omitting the closer arm would predict the overlapped tool at .6.
            with self.assertRaisesRegex(ValueError, "arm/tool depth"):
                check_depth(pixel, width, buffers, 1, .6)
            for key, value, expected in (
                    ("capture_sequence", 7, "stale"), ("arm_issue_count", 5, "stale"),
                    ("depth_bits", 32, "desktop depth format"), ("samples", 4, "desktop depth format"),
                    ("requested_buffer_bytes", rows[1]["bytes"], "staging owner allocation"),
                    ("gl_errors", dict(rows[1]["gl_errors"], depth_bits=[0x0500]), "GL query failed")):
                with self.subTest(key=key):
                    changed = copy.deepcopy(audit)
                    changed["occlusion"]["stages"][1][key] = value
                    with self.assertRaisesRegex(ValueError, expected):
                        depth_stages(changed, path, width, height)
            changed_buffer = bytearray(buffers[1])
            struct.pack_into("<f", changed_buffer, (pixel[1] * width + pixel[0]) * 4, .6)
            with self.assertRaisesRegex(ValueError, "arm/tool depth"):
                check_depth(pixel, width, (buffers[0], changed_buffer), .25, .25)


if __name__ == "__main__":
    unittest.main()
