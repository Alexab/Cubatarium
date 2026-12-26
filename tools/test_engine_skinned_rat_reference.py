import json
import math
import struct
import unittest
from unittest.mock import patch

from prepare_render_references import FIXTURES, fixture

import engine_skinned_rat_reference as rat


class SkinnedRatReferenceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = rat.read_source_assets()

    def test_rat_definition_preserves_visual_and_rig_contract(self):
        old = json.loads(fixture("rat-ab4ea98df.json"))
        self.assertNotIn("ecology", old)
        self.assertEqual(old["behavior"], "wander")
        old["ecology"] = {"wariness": 5., "group_max": 6, "diet": ["grass", "berries"]}
        old["behavior_params"].update(wander_pause_min=1.5, wander_pause_max=5.)
        self.assertEqual(self.source.definition, old)

    def test_pinned_geometry_joint_weights_inverses_and_alpha(self):
        source = self.source
        self.assertEqual((len(source.positions), len(source.indices), len(source.inverse_binds)), (480, 720, 17))
        self.assertEqual(source.bind_min_y, 0.)
        self.assertEqual(source.parents, (-1, 0, 0, 2, 2, 2, 0, 6, 0, 8, 1, 10, 1, 12, 1, 14, 15))
        self.assertEqual(rat.source_geometry_hashes(source), [6041193156926765157, 6925054759587160229,
                                                               12529726006467511941, 2231730959104792453])
        self.assertEqual(source.atlas[2][3::4].count(255), 556)

    def test_binary_clock_fade_and_grounded_support(self):
        source = self.source
        start = rat.source_palette(source, "walk", .031)
        leaving = rat.source_palette(source, "idle", .10)
        frozen = rat.source_palette(source, "walk", .031, "idle", .10, 1.)
        self.assertLess(max(abs(a - b) for m, n in zip(leaving, frozen) for a, b in zip(m, n)), 1e-12)
        middle = rat.source_palette(source, "walk", .031, "idle", .10, .35)
        self.assertNotEqual(start, middle)
        self.assertNotEqual(leaving, middle)
        points = rat.skin_vertices(source, middle)
        self.assertAlmostEqual(rat.transition_lift(source, points, supported=True, fading=True, previous=.5, dt=.02),
                               .0012865757216565675)
        self.assertEqual(rat.transition_lift(source, points, supported=True, fading=False, previous=.5, dt=.02), 0.)
        self.assertAlmostEqual(rat.transition_lift(source, points, supported=False, fading=True, previous=.5, dt=.02),
                               .5 * math.exp(-.4))
        with self.assertRaisesRegex(ValueError, "clip clock"):
            rat.source_palette(source, "walk", .31)
        with self.assertRaisesRegex(ValueError, "leaving rat clip"):
            rat.source_palette(source, "walk", .03, "missing", .1, .35)
        with self.assertRaisesRegex(ValueError, "authored clip"):
            rat.expected_playback(source, "walk", "idle", 1., True, False)

    def test_source_only_visibility_uses_true_authored_alpha(self):
        camera = fixture("camera.json")
        with patch.object(rat, "SAVED_INITIAL_WORLD", FIXTURES / "camera.json"):
            result = rat.source_only(self.source)
        self.assertEqual(result["original_saved_users_sha256"], rat.sha256(camera))
        self.assertEqual(result["native_status"], "UNTESTED")
        self.assertEqual([c["source_candidate_counts"]["strict_visible_candidates"] for c in result["cases"]], [266, 276, 292, 322])
        for case in result["cases"]:
            for i, row in enumerate(case["probes"]):
                self.assertEqual(row["authored_rgba"][3], 255)
                self.assertGreaterEqual(row["margin"], rat.PROBE_MARGIN)
                for prev in case["probes"][:i]:
                    self.assertGreaterEqual(math.dist(row["pixel_gl"], prev["pixel_gl"]), rat.PROBE_SEPARATION)

    def test_masked_foreground_at_texel_boundary_cannot_admit_farther_geometry(self):
        class Sample:
            def __init__(self, u):
                self.u = u

            def perspective(self, offset):
                assert offset == 4
                return self.u, .5, 0.

        atlas = (2, 1, bytes((1, 2, 3, 0, 4, 5, 6, 255)))
        self.assertIsNone(rat.alpha_sample(Sample(.25), atlas))
        self.assertEqual(rat.alpha_sample(Sample(.75), atlas), ((1, 0), (4, 5, 6, 255), True))
        self.assertEqual(rat.alpha_sample(Sample(.49), atlas), ((0, 0), (1, 2, 3, 0), False))

    def test_own_current_field_light_differs_from_actor_eye(self):
        base = (0, 3, 0)
        _, solid, cell, sky, block = rat.own_field_cell((0, 3.501, 1.7), (.33, .25, .87), base)
        self.assertFalse(solid)
        self.assertEqual((cell, sky, block), ((0, 4, 2), 0, 13))
        self.assertTrue(rat.own_field_cell((0, 3.1, 1.7), (.33, .25, .87), base)[1])
        with self.assertRaisesRegex(ValueError, "authored room"):
            rat.own_field_cell((12, 3.5, 1.7), (.33, .25, .87), base)
        reported = {"cell": list(cell), "physical": True, "ready": True, "state": 2, "packed": block << 4,
                    "field_incarnation": 7, "field_revision": 3}
        rat.verify_sample(reported, cell, sky, block)
        with self.assertRaisesRegex(ValueError, "rat-own physical sample"):
            rat.verify_sample(reported | {"packed": 192}, cell, sky, block)

    def test_one_independent_ubo_change_is_distinguished_from_matching_cpu_hashes(self):
        expected = rat.source_palette(self.source, "idle", .22)
        hashes = rat.source_geometry_hashes(self.source)
        attrs = [{"buffer": 9, "size": size, "type": 0x1401 if i == 2 else 0x1406, "stride": 40,
                  "offset": offset, "enabled": True, "normalized": False, "integer": i == 2}
                 for i, (size, offset) in enumerate(zip((3, 2, 4, 4), (0, 12, 20, 24), strict=True))]
        evidence = {"supported": True, "readback": True, "buffer_state_restored": True, "vertex_count": 480,
                    "index_count": 720, "mode": 4, "index_type": 0x1405, "sampler_unit": 0, "vertex_buffer_bytes": 19200,
                    "index_buffer_bytes": 2880, "vao": 3, "ebo": 4, "cpu_hashes": hashes, "gpu_hashes": hashes,
                    "attributes": attrs, "before_bindings": [4, 7], "after_bindings": [4, 7],
                    "errors": {kind: {"codes": [], "truncated": False} for kind in ("prior", "snapshot", "transfer", "restore")}}
        gpu_palette = {"binding_point": 0, "declared_bytes": 6144, "indexed_start": 0, "indexed_bytes": 0,
                       "buffer_bytes": 6144, "cpu_count": 17, "read_count": 17, "buffer": 7, "block_index": 1,
                       "matrices": expected}
        self.assertEqual(rat.verify_gpu(evidence, gpu_palette, hashes, expected), 0.)
        wrong = list(expected[7])
        wrong[12] += .01
        with self.assertRaisesRegex(ValueError, "BonePalette matrix 7"):
            rat.verify_gpu(evidence, gpu_palette | {"matrices": (*expected[:7], wrong, *expected[8:])}, hashes, expected)
        with self.assertRaisesRegex(ValueError, "joint, weight or index stream"):
            rat.verify_gpu(evidence | {"gpu_hashes": [*hashes[:3], hashes[3] ^ 1]}, gpu_palette, hashes, expected)
        with self.assertRaisesRegex(ValueError, "state restoration"):
            rat.verify_gpu(evidence | {"after_bindings": [4, 0]}, gpu_palette, hashes, expected)

    def test_depth_prefix_and_opaque_rgb_are_both_required(self):
        pack = lambda v: struct.pack("<f", v)
        before, after = pack(.99), pack(.9)
        rgb = bytes((23, 24, 25, 255))
        self.assertEqual(rat.verify_pixel((0, 0), [before, after], rgb, .9, list(rgb))[1], list(rgb))
        with self.assertRaisesRegex(ValueError, "D24 before/after"):
            rat.verify_pixel((0, 0), [pack(.89), after], rgb, .9, list(rgb))
        with self.assertRaisesRegex(ValueError, "D24 before/after"):
            rat.verify_pixel((0, 0), [before, pack(.86)], rgb, .9, list(rgb))
        with self.assertRaisesRegex(ValueError, "RGBA differs"):
            rat.verify_pixel((0, 0), [before, after], bytes((23, 24, 25, 200)), .9, list(rgb))

    def test_world_pose_and_camera_matrices_do_not_define_expectations(self):
        source = self.source
        feet, eye, front = (0, 3.501, 1.7), (0, 5.12, 0), (0, -1.49, 1.7)
        view, projection = rat.camera_matrices(eye, front, (0, 1, 0), 90, .1, 512)
        vp = rat.product(projection, view)
        body = rat.body_matrix(source, feet, 18., 0.)
        camera = {"position": eye, "front": front, "world_up": (0, 1, 0), "fov_deg": 90,
                  "aspect_ratio": 1600 / 900, "near_plane": .1, "far_plane": 512,
                  "view": view, "projection": projection}
        pose = {"actor_yaw": 18., "delta": .01, "feet_position": feet, "previous_transition_lift": 0.,
                "horizontal_speed": 0., "movement_mode": 0, "on_ground": True, "in_fluid": False,
                "has_skin": True, "locomotion_state": "idle", "clip": "idle", "playback": 2 / 3,
                "loop": True, "clip_time": .22, "fade_clip": "", "fade_time": 0., "fade_weight": 0.,
                "def_yaw_offset": 180, "body_yaw": 198., "model_scale": .6, "def_offset_y": 0.,
                "bind_min_y": 0., "transition_lift": 0., "effective_feet_offset_y": 0.,
                "root_anim": rat.IDENTITY, "body_world": body, "view_projection": vp}
        self.assertEqual(rat.reconstruct_pose(source, pose, camera)[2:], (rat.product(vp, body), 0.))
        with self.assertRaisesRegex(ValueError, "rat world matrix"):
            rat.reconstruct_pose(source, pose | {"actor_yaw": 17., "body_yaw": 197.}, camera)
        with self.assertRaisesRegex(ValueError, "source rat camera view"):
            rat.reconstruct_pose(source, pose, camera | {"position": (1, eye[1], 0)})

        # This actor yaw is representable as float32, but the sum with the
        # authored 180 degrees crosses into a coarser float32 spacing.
        actor_yaw = 20. + 2**-18
        self.assertEqual(rat.source_body_yaw(source, actor_yaw), 200.)
        self.assertGreater(abs(actor_yaw + 180. - 200.), 2e-6)
        rounded_body = rat.body_matrix(source, feet, 20., 0.)
        self.assertEqual(rat.body_matrix(source, feet, actor_yaw, 0.), rounded_body)
        corrected = pose | {"actor_yaw": actor_yaw, "body_yaw": 200., "body_world": rounded_body}
        self.assertEqual(rat.reconstruct_pose(source, corrected, camera)[2:], (rat.product(vp, rounded_body), 0.))
        with self.assertRaisesRegex(ValueError, "source rat body_yaw"):
            rat.reconstruct_pose(source, corrected | {"body_yaw": actor_yaw + 180.}, camera)

    def test_same_draw_depth_requires_before_zero_after_one_and_exact_transfer(self):
        width, height = rat.EXTENT
        ids = {key: i for i, key in enumerate(rat.JOIN, 1)}
        clear = {"codes": [], "truncated": False}
        state = {"read_framebuffer": 0, "pixel_pack_buffer": 4, "pack_alignment": 4, "pack_row_length": 0,
                 "pack_skip_rows": 0, "pack_skip_pixels": 0, "pack_swap_bytes": 0}
        row = ids | {"stage": "before", "file": rat.BEFORE_DEPTH, "format": "f32-le-bottom-up", "float_bytes": 4,
                     "bytes": width * height * 4, "payload_capacity": width * height,
                     "viewport": [0, 0, width, height], "framebuffer": 0, "read_framebuffer": 0, "depth_bits": 24,
                     "component_type": 0x8C17, "samples": 0, "sample_buffers": 0, "depth_test": True,
                     "depth_write": True, "face_cull": False, "scissor": False, "stencil": False,
                     "depth_clamp": False, "polygon_offset": False, "depth_func": 0x0201, "context_core": True,
                     "polygon_mode": 0x1B02, "body_issues": 0, "context_profile_mask": 1, "depth_range": [0, 1],
                     "clear_depth": 1., "prior_errors": clear, "query_errors": clear,
                     "readback_state": {"before": state, "after": state, "before_observed": True, "after_observed": True,
                                        "setup_attempted": True, "read_attempted": True, "restore_attempted": True,
                                        "state_restored": True, "accepted": True, "receipt_inline_bytes": 400,
                                        "errors": {k: clear for k in ("prior", "snapshot", "setup", "read", "restore", "post_snapshot")}}}
        rat.validate_depth(row, ids, "before", rat.BEFORE_DEPTH)
        after = row | {"stage": "after", "file": rat.AFTER_DEPTH, "body_issues": 1}
        rat.validate_depth(after, ids, "after", rat.AFTER_DEPTH)
        with self.assertRaisesRegex(ValueError, "stage must be"):
            rat.validate_depth(after | {"body_issues": 0}, ids, "after", rat.AFTER_DEPTH)
        with self.assertRaisesRegex(ValueError, "frame/actor identity"):
            rat.validate_depth(after | {"world_epoch": 42}, ids, "after", rat.AFTER_DEPTH)


if __name__ == "__main__":
    unittest.main()
