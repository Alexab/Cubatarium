import copy
import json
from pathlib import Path
import tempfile
import unittest

import engine_full_transparent_field_reference as oracle


class FullTransparentFieldTest(unittest.TestCase):
    def test_dark_source_support_excludes_unsealed_sky_and_unknown_voxels(self):
        def closed(cell):
            x, y, z = cell
            return "air" if x == z == 0 and -2 <= y < 0 else "stone"

        proof = oracle.prove_dark_cell(closed, (0, -1, 0), 0)
        self.assertEqual((proof["sky"], proof["block"], proof["packed"]), (0, 0, 0))

        def open_roof(cell):
            return "air" if cell == (0, 0, 0) else closed(cell)

        with self.assertRaisesRegex(ValueError, "missing authored opaque roof"):
            oracle.prove_dark_cell(open_roof, (0, -1, 0), 0)

        def changed_block(cell):
            return "other_emitter" if cell == (0, -2, 0) else closed(cell)

        with self.assertRaisesRegex(ValueError, "unregistered voxel light properties"):
            oracle.prove_dark_cell(changed_block, (0, -1, 0), 0)

    def test_exact_ray_case_light_cells_and_source_over(self):
        geometry = {surface.cell: surface.material for surface in oracle.SURFACES.values()}
        geometry[(18, -39, 51)] = "stone"
        fields = {role: {"sky": 0, "block": 0} for role in oracle.SURFACES}
        crossings = oracle.prove_ray(lambda cell: geometry.get(cell, "air"))
        self.assertEqual([round(hit["distance"], 3) for hit in crossings], [2.025, 7.5, 8.275, 9.525])
        self.assertEqual([surface.sample_cell for surface in oracle.SURFACES.values()],
                         [(17, -38, 51), (14, -43, 51), (13, -43, 51), (12, -44, 51)])
        expected = oracle.color_reference(fields)
        self.assertAlmostEqual(expected["light_multiplier"]["near"], .096)
        self.assertEqual(tuple(round(x) for x in expected["opaque_rgb"]), (17, 9, 5))
        self.assertEqual(tuple(round(x) for x in expected["final_rgb"]), (13, 9, 13))
        self.assertEqual(expected["color_draw_order"], ["far", "near"])
        extra = {**geometry, (16, -40, 51): "glowstone"}
        with self.assertRaisesRegex(ValueError, "no longer sees two layers"):
            oracle.prove_ray(lambda cell: extra.get(cell, "air"))

    def current_field(self):
        return {"current": True, "render_ready": True, "state": 2, "ready": True,
                "bound_valid": True, "bound_captured": True, "bound_cpu_equal": True,
                "field_incarnation": 8, "bound_field_incarnation": 8, "field_revision": 7, "bound_field_revision": 7,
                "geometry_incarnation": 4, "live_geometry_incarnation": 4, "geometry_content": 3, "live_geometry_content": 3,
                "bound_world_epoch": 2, "bound_program": 51, "atlas_texture": 91, "table_texture": 92,
                "issued_words": [1, 3, 5, 7], "bound_words": [1, 3, 5, 7], "packed": 0, "bound_packed": 0}

    def test_readiness_binding_and_wrong_light_are_distinct_controls(self):
        field = self.current_field()
        oracle.verify_field(field, {"packed": 0}, 2, 51)
        negatives = (
            ({"state": 3}, "not a current Computed physical field"),
            ({"bound_field_revision": 6}, "owner is stale"),
            ({"live_geometry_content": 4}, "owner is stale"),
            ({"bound_words": [1, 3, 5, 8]}, "differs from the issued handles"),
            ({"packed": 15, "bound_packed": 15}, "independently authored physical field"),
        )
        for changed, error in negatives:
            with self.subTest(changed=changed), self.assertRaisesRegex(ValueError, error):
                oracle.verify_field({**field, **changed}, {"packed": 0}, 2, 51)

    def test_same_atlas_min_and_max_cannot_authorize_swapped_faces(self):
        pack = "fixed"
        face_values = [list(oracle.PALETTE[name]) for name in oracle.LAYER_FACES]
        material = {"schema": "rgb-reference-material.v1", "valid": True, "material_id": oracle.LAYER,
                    "name": "glowstone", "opaque_cube": False, "linear_texture": True, "framebuffer_srgb": False,
                    "emission": 0, "variation": 0, "gl_error": 0, "frames": 1, "texture_id": 7,
                    "width": 96, "height": 16, "stems": [f"{pack}/transparency_{name}" for name in oracle.LAYER_FACES],
                    "face_rgba_min": copy.deepcopy(face_values), "face_rgba_max": copy.deepcopy(face_values)}
        texture = {"id": 7, "observed": True, "framebuffer_srgb": False, "internal_format": 0x8058,
                   "width": 96, "height": 16, "active_unit": 0, "base_level": 0, "sampler_binding": 0,
                   "min_filter": 0x2600, "mag_filter": 0x2600, "wrap_s": 0x2901, "wrap_t": 0x2901}
        oracle.verify_atlas(material, texture, oracle.LAYER, pack)
        for name in ("face_rgba_min", "face_rgba_max"):
            material[name][1], material[name][4] = material[name][4], material[name][1]
        with self.assertRaisesRegex(ValueError, "authored ordered per-face RGBA"):
            oracle.verify_atlas(material, texture, oracle.LAYER, pack)
        opaque_faces = [list(oracle.PALETTE["floor"]) for _ in range(6)]
        floor = {**material, "material_id": oracle.FLOOR, "name": "stone", "opaque_cube": True,
                 "stems": [f"{pack}/transparency_floor"] * 6, "face_rgba_min": opaque_faces,
                 "face_rgba_max": copy.deepcopy(opaque_faces)}
        oracle.verify_atlas(floor, texture, oracle.FLOOR, pack)
        floor["face_rgba_min"][4][3] = floor["face_rgba_max"][4][3] = 254
        with self.assertRaisesRegex(ValueError, "authored ordered per-face RGBA"):
            oracle.verify_atlas(floor, texture, oracle.FLOOR, pack)

    def test_actual_shell_order_and_opaque_blocker(self):
        groups = {-1: ["opaque"], 0: ["far", "hidden", "near"], 1: ["far", "hidden", "near"], 2: ["far", "hidden", "near"]}
        depths = {"opaque": .98, "near": .92, "far": .96, "hidden": .99}
        alpha = {"opaque": 1., "near": 64 / 255, "far": 128 / 255, "hidden": 64 / 255}
        projection = [-1.002, -.2002, -1., 0.]
        self.assertEqual(oracle.color_contributors(groups, alpha, depths, .98, projection), ["far", "near"])
        with self.assertRaisesRegex(ValueError, "far-then-near blend"):
            oracle.color_contributors({**groups, 2: ["near", "far", "hidden"]}, alpha, depths, .98, projection)
        with self.assertRaisesRegex(ValueError, "hidden opaque rejection"):
            oracle.color_contributors(groups, alpha, {**depths, "hidden": .97}, .98, projection)
        with self.assertRaisesRegex(ValueError, "wrong source layer"):
            oracle.color_contributors(groups, {**alpha, "near": .6}, depths, .98, projection)

    def test_opaque_unit_alpha_composition_accepts_canonical_window_blend_only(self):
        state = {"depth_func": 0x0201, "blend": True, **oracle.STRAIGHT_ALPHA_BLEND}
        oracle.verify_opaque_composition(state, 1.)
        oracle.verify_opaque_composition({"depth_func": 0x0201, "blend": False}, 1.)
        for changed in ({"blend_dst_rgb": 1}, {"blend_src_alpha": 1}, {"blend_equation_rgb": 0x800A}):
            with self.subTest(changed=changed), self.assertRaisesRegex(ValueError, "ordinary opaque depth/color state"):
                oracle.verify_opaque_composition({**state, **changed}, 1.)
        with self.assertRaisesRegex(ValueError, "unit shader alpha multiplier"):
            oracle.verify_opaque_composition(state, .9995)

    def test_opaque_depth_guard_is_only_active_in_the_two_color_passes(self):
        disabled = {"uOpaqueDepthGuard": 0.}
        enabled = {"uOpaqueDepthGuard": 1., "uOpaqueDepthMap": 5, "uOpaqueDepthScreenSize": [1280, 720],
                   "uOpaqueDepthBias": .001, "uOpaqueDepthProjection": [-1.002, -.2002, -1., 0.]}
        oracle.verify_depth_guard(disabled, oracle.VIEWPORT, False)
        oracle.verify_depth_guard(enabled, oracle.VIEWPORT, True)
        with self.assertRaisesRegex(ValueError, "guard enable"):
            oracle.verify_depth_guard(enabled, oracle.VIEWPORT, False)
        with self.assertRaisesRegex(ValueError, "guard enable"):
            oracle.verify_depth_guard(disabled, oracle.VIEWPORT, True)
        with self.assertRaisesRegex(ValueError, "guard bias"):
            oracle.verify_depth_guard({**enabled, "uOpaqueDepthBias": .01}, oracle.VIEWPORT, True)

        for broken in (None, [-1., 0., 0., 0.], [1., 0., 0., 1.]):
            with self.subTest(broken=broken), self.assertRaisesRegex(ValueError, "projection"):
                oracle.verify_depth_guard({**enabled, "uOpaqueDepthProjection": broken}, oracle.VIEWPORT, True)

    def test_camera_axis_clearance_at_near_and_distant_surfaces(self):
        for lens in ([-1.0002, -.20002, -1., 0.], [-.002, -1., 0., 1.]):
            a, b, c, d = lens
            def window(distance):
                return .5 * (1. + (b - a * distance) / (d - c * distance))
            for distance in (1., 8., 128.):
                opaque = window(distance)
                for gap in (-1.e-4, 0., .0005, .002, .25):
                    fragment = window(distance + gap)
                    with self.subTest(lens=lens, distance=distance, gap=gap):
                        clearance = oracle.eye_depth(fragment, lens) - oracle.eye_depth(opaque, lens)
                        self.assertAlmostEqual(clearance, gap, places=8)
                        self.assertEqual(clearance > oracle.OPAQUE_GUARD_BIAS, gap > .001)

    def test_ray_triangle_and_window_identity(self):
        triangle = ((-1., -1., .4), (1., -1., .4), (0., 1., .4))
        distance, weights = oracle.ray_triangle((0., 0., 0.), (0., 0., 1.), triangle)
        self.assertAlmostEqual(distance, .4)
        self.assertEqual(weights, (.25, .25, .5))
        identity = (1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)
        self.assertEqual(oracle.project_window((0., 0., .4), identity, oracle.VIEWPORT), (640., 360., .7))
        with self.assertRaisesRegex(ValueError, "outside the projection depth"):
            oracle.project_window((0., 0., 2.), identity, oracle.VIEWPORT)

    def test_exact_external_draw_packets_fail_on_duplication(self):
        with tempfile.TemporaryDirectory() as temp:
            world = Path(temp).resolve()
            log = world / "native.log"
            keys = {"world_epoch": 1, "frame_epoch": 9, "probe_id": 7}
            draw = {"order": 0}
            external = {**keys, "schema": "full-transparent-field-draw.v1", "draw": draw}
            header = {**keys, "schema": oracle.WITNESS_SCHEMA, "world_folder": str(world),
                      "draws_external": True, "draw_count": 1, "draws": []}
            row = oracle.DRAW_MARKER + json.dumps(external) + "\n"
            end = oracle.WITNESS_MARKER + json.dumps(header) + "\n"
            log.write_text(row + end, encoding="utf-8")
            frames, materials = oracle.native_rows([log], world)
            self.assertEqual(frames[0]["draws"], [draw])
            self.assertFalse(materials)
            log.write_text(row + row + end, encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "draw count/order"):
                oracle.native_rows([log], world)


if __name__ == "__main__":
    unittest.main()
