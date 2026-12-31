import copy
import math
import struct
import unittest
from unittest.mock import patch

from prepare_render_references import FIXTURES, fixture

import engine_rigid_walker_reference as walker


def facts(state="idle", phase=0., speed=0., stance=0., pitch=0., look=0., grounded=True):
    return {"state": state, "anim_phase": phase, "horizontal_speed": speed, "stance_blend": stance,
            "body_pitch": pitch, "look_at_weight": look, "on_ground": grounded}


class RigidWalkerReferenceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = walker.read_source_assets()

    def test_authored_ten_parts_six_atlases_and_two_mesh_layouts(self):
        source = self.source
        self.assertEqual(tuple(p.name for p in source.parts), walker.PARTS)
        self.assertEqual(sum(p.mesh == walker.BOX for p in source.parts), 8)
        self.assertEqual(tuple(p.name for p in source.parts if p.mesh == walker.RIGID_HEAD), ("head", "snout"))
        self.assertEqual(tuple(p.name for p in source.parts if p.pivot), ("leg_fl", "leg_fr", "leg_bl", "leg_br"))
        self.assertEqual(len(source.atlases), 6)
        self.assertTrue(all(a[:2] == (32, 32) and a[2][3::4].count(255) == 1024 for a in source.atlases.values()))
        self.assertEqual(walker.mesh_hashes(walker.BOX), [12331690013336325061, 8067715483819089957])
        self.assertEqual(walker.mesh_hashes(walker.RIGID_HEAD), [1164282509243525229, 8067715483819089957])
        with self.assertRaisesRegex(ValueError, "unsupported ordinary"):
            walker.mesh_hashes(2)

    def test_quadruped_uses_raw_phase_speed_look_and_authored_part_ids(self):
        source = self.source
        poses, _ = walker.part_poses(source, facts("walk", .62, 1.4))
        self.assertAlmostEqual(poses["leg_fl"][1][0], math.sin(.62) * 28 * .7, delta=2e-6)
        self.assertEqual(poses["leg_fl"], poses["leg_br"])
        self.assertEqual(poses["leg_fr"][1][0], -poses["leg_fl"][1][0])
        self.assertEqual(poses["leg_fr"], poses["leg_bl"])
        self.assertEqual(poses["head"], poses["snout"])
        with_look, _ = walker.part_poses(source, facts("walk", .62, 1.4, pitch=-18., look=.25))
        self.assertEqual(with_look["head"], ((0., 0., 0.), (-4.5, 0., 0.)))
        self.assertNotIn("head_1", with_look)
        self.assertNotIn("head_2", with_look)
        run, _ = walker.part_poses(source, facts("run", 1.1, 2.6))
        self.assertAlmostEqual(run["leg_fl"][1][0], math.sin(1.1) * 28 * 1.3 * 1.3, delta=4e-6)
        paused, _ = walker.part_poses(source, facts("walk", .62, .01))
        self.assertEqual(paused["leg_fl"][1][0], 0.)
        self.assertNotEqual(paused["tail"][1][0], 0.)

    def test_upper_drop_does_not_move_the_explicit_leg_pivots(self):
        source = self.source
        feet = (0., 3.501, 1.7)
        ordinary, *_ = walker.source_models(source, facts(), feet, 0., .45, .35, 0.)
        crouched, _, presenter, drop, _ = walker.source_models(source, facts("crouch", stance=.5),
                                                               feet, 0., .45, .35, .25)
        self.assertEqual(presenter, .5)
        self.assertAlmostEqual(drop, .05)
        self.assertAlmostEqual(ordinary[0][13] - crouched[0][13], .05)
        self.assertEqual(ordinary[6:], crouched[6:])
        moved, _, _, _, _ = walker.source_models(source, facts("walk", .62, 1.4), feet, 0., .45, .45, 0.)
        part = source.parts[6]
        fixed_world_pivot = tuple(v + w for v, w in zip(feet, part.pivot, strict=True))
        pivot_in_mesh = (*((v - c) / s for v, c, s in zip(part.pivot, part.center, part.size, strict=True)), 1.)
        for predicted, actual in zip(fixed_world_pivot, walker.transform(moved[6], pivot_in_mesh, 3), strict=True):
            self.assertAlmostEqual(predicted, actual)

    def test_all_ten_source_occluders_leave_three_separated_torso_probes(self):
        camera = fixture("camera.json")
        with patch.object(walker, "SAVED_INITIAL_WORLD", FIXTURES / "camera.json"):
            result = walker.source_only(self.source)
        self.assertEqual(result["original_saved_users_sha256"], walker.sha256(camera))
        self.assertEqual(result["native_status"], "UNTESTED")
        self.assertEqual([case["source_candidate_counts"]["strict_visible_torso_candidates"] for case in result["cases"]],
                         [1284, 1655, 465, 1344])
        for case in result["cases"]:
            self.assertEqual(tuple(case["source_candidate_counts"]["part_raster"]), walker.PARTS)
            for i, probe in enumerate(case["probes"]):
                self.assertEqual(probe["source_rgba"][3], 255)
                self.assertGreaterEqual(probe["margin"], walker.PROBE_MARGIN)
                for previous in case["probes"][:i]:
                    self.assertGreaterEqual(math.dist(probe["pixel_gl"], previous["pixel_gl"]), walker.PROBE_SEPARATION)

    def pose_receipt(self):
        feet = (0., 3.501, 1.7)
        eye = (0., 5.12, 0.)
        front = (0., -1.17, 1.7)
        view, projection = walker.camera_matrices(eye, front, (0, 1, 0), 90., .1, 512.)
        facts_row = facts("walk", .62, 1.4) | {"archetype": walker.ARCHETYPE, "mode": 0, "in_fluid": False}
        pose = {"creature_id": walker.SPECIES, "definition_id": walker.SPECIES, "backend": "rigid_voxels",
                "texture_layout": "rigid_crop", "pose_archetype": walker.ARCHETYPE, "presenter_ran": True,
                "external_motion": False, "facts": facts_row, "delta": .016, "feet_position": feet, "bounds_size": [.59, .9, 1.125],
                "actor_yaw": 90., "body_yaw": 90., "def_yaw_offset": 0., "eye_height": .45,
                "view_eye_height": .45, "stance_blend": 0., "presenter_crouch": 0., "crouch_drop": 0.,
                "config": {"walk_speed": 2., "leg_swing": 28., "tail_swing": 12., "body_bob": .03,
                           "run_speed_multiplier": 1.3, "fly_body_pitch": 10.},
                "view_projection": walker.product(projection, view)}
        camera = {"position": eye, "front": front, "world_up": [0, 1, 0], "fov_deg": 90., "near_plane": .1,
                  "far_plane": 512., "aspect_ratio": 1600 / 900, "view": view, "projection": projection}
        return pose, camera

    def test_pose_receipt_is_checked_against_input_archetype_and_camera(self):
        pose, camera = self.pose_receipt()
        source = self.source
        inferred = walker.verify_pose(source, pose, camera)
        self.assertEqual(inferred[3], 0.)
        self.assertEqual(len(inferred[0]), 10)
        with self.assertRaisesRegex(ValueError, "source body yaw"):
            walker.verify_pose(source, pose | {"body_yaw": 85.}, camera)
        with self.assertRaisesRegex(ValueError, "source rigid walker camera view"):
            walker.verify_pose(source, pose, camera | {"front": [0, -.24, 1.7]})
        with self.assertRaisesRegex(ValueError, "authored presenter"):
            walker.verify_pose(source, pose | {"external_motion": True}, camera)

    def test_positive_field_uses_body_center_at_rounding_boundary(self):
        pose, _ = self.pose_receipt()
        environment = {"day_night_factor": 1., "moon_night_factor": 0., "weather_sky_attenuation": 1.,
                       "precipitation_intensity": 0., "min_ambient": .12, "distance_fog": False}
        expected_pair = [0., 13 / 15.]
        light = {"body_origin": pose["feet_position"], "body_size": pose["bounds_size"], "body_center": [0., 3.951, 1.7],
                 "sample_requests": 1, "physical": True, "ready": True, "state": 2, "field_incarnation": 3, "field_revision": 4,
                 "rounded_cell_solid": False, "cell": [0, 4, 2], "packed": 208, "environment": environment,
                 "seeded_before": False, "before": [0., 0.], "target": expected_pair, "eased": expected_pair, "dt": .016}
        self.assertEqual(walker.verify_light(light, pose, [0, 3, 0])[2]["block_light"], 13)
        with self.assertRaisesRegex(ValueError, "authored room field"):
            walker.verify_light(light | {"cell": [0, 5, 0], "packed": 192}, pose, [0, 3, 0])
        with self.assertRaisesRegex(ValueError, "disagrees with source easing"):
            walker.verify_light(light | {"eased": [.9, 0.]}, pose, [0, 3, 0])

    def part_receipts(self, predicted, pair, environment):
        models, mvps, poses, _ = predicted
        rows = []
        texture_handles = {name: i for i, name in enumerate(sorted(walker.TEXTURE_SHA, reverse=True), 1)}
        for i, (part, model, mvp) in enumerate(zip(self.source.parts, models, mvps, strict=True)):
            stem = f"{walker.SPECIES}/{part.material}"
            offset, euler = poses.get(part.name, (walker.ZERO, walker.ZERO))
            handle, buffer = texture_handles[part.material], 12 + part.mesh
            hashes = walker.mesh_hashes(part.mesh)
            attrs = [{"buffer": buffer, "size": n, "type": 0x1406, "stride": 20, "offset": at,
                      "enabled": True, "normalized": False, "integer": False} for n, at in ((3, 0), (2, 12))]
            gpu = {"supported": True, "readback": True, "buffer_state_restored": True, "mode": 4, "index_type": 0x1405,
                   "sampler_unit": 0, "vertex_buffer_bytes": 480, "index_buffer_bytes": 144, "draw_framebuffer": 0,
                   "viewport": [0, 0, 1600, 900], "vao": buffer, "ebo": buffer + 30, "expected_program": 3,
                   "attributes": attrs, "cpu_hashes": hashes, "gpu_hashes": hashes, "before_array_buffer": 0,
                   "after_array_buffer": 0, "depth_test": True, "depth_write": True, "depth_func": 0x0201, "cull": True,
                   "cull_face_mode": walker.CULL_BACK, "front_face": walker.FRONT_FACE, "blend": False, "color_write": [True] * 4,
                   "errors": {name: {"codes": [], "truncated": False} for name in ("prior", "snapshot", "transfer", "restore")}}
            issue = {"texture": handle, "submitted_texture": handle, "program": 3, "uniforms_present": True, "issues": 1,
                     "index_count": 36, "submitted_mvp": mvp, "bound_mvp": mvp, "light": pair, "tint": [1.] * 4,
                     "lit_enabled": 1., "fog_factor": 0., "fog_enabled": 0., "fog_color": [.7, .8, 1.],
                     "env_min_ambient": environment["min_ambient"], "env_day_factor": 1., "env_night_factor": 0.,
                     "env_sky_light_scale": 1.}
            texture = {"width": 32, "height": 32, "color_bits": [8] * 4, "red_type": 0x8C17, "internal_format": 0x8058,
                       "min_filter": 0x2600, "mag_filter": 0x2600, "wrap_s": 0x812F, "wrap_t": 0x812F, "base_level": 0,
                       "max_level": 1000, "sampler_binding": 0, "active_unit": 0, "framebuffer_srgb": False, "observed": True}
            rows.append({"id": part.name, "source_index": i, "queue_index": 20 + i, "mesh_kind": part.mesh,
                         "primary_texture_key": stem, "base_texture_key": stem, "texture_key": stem, "has_part_pose": part.name in poses,
                         "pose_offset": offset, "pose_euler": euler, "model": model, "stamped_light": pair, "stamped_fog": 0.,
                         "applied_hit_flash": 0., "gpu": gpu, "issue": issue, "texture_profile": texture})
        for order, row in enumerate(sorted(rows, key=lambda p: p["issue"]["texture"])):
            row.update(issue_order=order, flush_index=7 + order)
        return {"actor_range": [20, 30], "flush_first": 7, "parts": rows}

    def test_ten_part_queue_binders_follow_the_source_not_live_pose_or_hashes(self):
        pose, camera = self.pose_receipt()
        predicted = walker.verify_pose(self.source, pose, camera)
        pair = [0., 13 / 15.]
        environment = {"day_night_factor": 1., "moon_night_factor": 0., "weather_sky_attenuation": 1.,
                       "precipitation_intensity": 0., "min_ambient": .12, "distance_fog": False}
        audit = self.part_receipts(predicted, pair, environment)
        self.assertEqual(len(walker.verify_parts(audit, self.source, predicted, pair, environment)[0]), 6)
        for index, scope, key, replacement, error in (
            (2, "gpu", "gpu_hashes", [0, 0], "index bytes differ"),
            (4, "gpu", "front_face", 0x0900, "authored CCW/back"),
            (3, "issue", "bound_mvp", predicted[1][0], "bound_mvp exceeds"),
        ):
            copied = copy.deepcopy(audit)
            copied["parts"][index][scope][key] = replacement
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, error):
                walker.verify_parts(copied, self.source, predicted, pair, environment)
        copied = copy.deepcopy(audit)
        copied["parts"][5]["issue_order"] = 42
        with self.assertRaisesRegex(ValueError, "stable texture-order flush"):
            walker.verify_parts(copied, self.source, predicted, pair, environment)

    def test_same_frame_torso_after_depth_must_match_source_before_color(self):
        pack = lambda x: struct.pack("<f", x)
        rgb = bytes([30, 20, 10, 255])
        self.assertEqual(walker.verify_pixel((0, 0), [pack(.99), pack(.95)], rgb, .95, list(rgb))[1], list(rgb))
        with self.assertRaisesRegex(ValueError, "unobstructed D24"):
            walker.verify_pixel((0, 0), [pack(.94), pack(.95)], rgb, .95, list(rgb))
        with self.assertRaisesRegex(ValueError, "torso RGBA differs"):
            walker.verify_pixel((0, 0), [pack(.99), pack(.95)], rgb, .95, [34, 20, 10, 255])


if __name__ == "__main__":
    unittest.main()
