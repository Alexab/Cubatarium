import copy
import json
from pathlib import Path
import struct
import unittest
from unittest.mock import patch

import engine_modern_pending_material_reference as ref
from prepare_render_references import portable_material_inputs


class ModernPendingMaterialReferenceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with portable_material_inputs():
            cls.source = ref.load_source()
            eye, front = ref.archived_inspection_camera()
        cls.eye, cls.front = tuple(map(ref.float32, eye)), tuple(map(ref.float32, front))
        cls.view = ref.fps_camera_view(cls.eye, cls.front)
        cls.naive_view, cls.projection = ref.camera_matrices(
            cls.eye, cls.front, (0, 1, 0), 90, .1, 512, ref.EXTENT)

    def frame(self, phase="pending"):
        position = tuple(map(ref.float32, (-326, -60.439999999254944, 51)))
        model = ref.model_matrix(self.source, position, 0.)
        mvp = ref.product(self.projection, self.view, model)
        render = {"camera": list(self.eye), "ambient": .65, "light_direction": [-.4, .8, .6],
                  "fog_enabled": True, "fog_horizontal": True, "fog_start": 16., "fog_end": 32.,
                  "fog_density": .85, "fog_color": [.46, .65, .92]}
        environment = {"day_night_factor": 1., "moon_night_factor": .22, "weather_sky_attenuation": .972,
                       "precipitation_intensity": 0., "min_ambient": .12}
        gain = ref.field_gain(15, 0, environment)
        return {
            "schema": "modern-pending-material-frame.v1", "phase": phase, "item_instance": ref.INSTANCE,
            "framebuffer_srgb": False, "admissions": 1, "matching_requests": 1, "passed_capture_contract": True,
            "world_epoch": 4, "body_id": 7,
            "streaming_frame_epoch": 70, "rendered_frame_sequence": 137,
            "asset_path": str(ref.ROOT / "bin/models/items/raw_meat/model.gltf"),
            "body": {"position": position, "age": 0., "on_support": True, "flying": False,
                     "carried": False, "ground_scale": 1., "physical_size": list(ref.SIZE), "velocity": [0, 0, 0]},
            "camera": {"viewport": [0, 0, *ref.EXTENT], "position": self.eye, "front": self.front,
                       "world_up": [0., 1., 0.], "view": self.view, "projection": self.projection,
                       "fov_deg": 90., "near_plane": .1, "far_plane": 512., "aspect_ratio": 1280 / 720},
            "own_sample": {"cell": list(ref.CELL), "physical": True, "ready": phase == "current",
                           "state": 2 if phase == "current" else 1, "packed": 15 if phase == "current" else None,
                           "field_incarnation": 803, "field_revision": 1, "rounded_cell_solid": False,
                           "sample_position": model[12:15]},
            "presentation": {"source": "current_own_sample" if phase == "current" else "provisional_queue_light",
                             "sky_block": [1., 0.], "cpu_gain": gain},
            "environment": environment, "render_inputs": render,
            "actual_draws": [
                {"uniforms": {"primitive": i, "node": 0, "material": i, "index_count": len(part.indices),
                 "uniforms_present": True, "uInspectionMode": 0, "uAlbedo": 0, "active_texture_unit": 0,
                 "program": 23, "texture": 37, "uModel": model, "uMvp": mvp, "uCamera": self.eye,
                 "uLightDirection": render["light_direction"], "uFogColor": render["fog_color"], "uFog": 0.,
                 "uEmissive": part.emissive, "uColor": part.color, "uMetallic": part.metallic,
                 "uRoughness": part.roughness, "uAmbient": .65, "uLightIntensity": gain}}
                for i, part in enumerate(self.source.primitives)
            ],
        }

    def test_source_shape_and_gpu_index_rebasing(self):
        vertices, indices, ranges = ref.source_geometry(self.source)
        self.assertEqual((len(vertices), len(indices)), (3840, 816))
        self.assertEqual(ranges, [(0, 60), (240, 84), (576, 60)])
        self.assertEqual(struct.unpack_from("<I", indices, 240)[0], 36 + self.source.primitives[1].indices[0])
        self.assertEqual(sum(len(level[2]) for level in self.source.mips), 349524)

    def test_archived_view_has_discriminating_bounded_material_pixel(self):
        expected = ref.source_frame(self.frame(), self.source, "pending")
        probe = expected["probe"]
        self.assertEqual((probe["pixel"], probe["primitive"], probe["triangle"]), ((639, 358), 2, 7))
        self.assertLess(probe["depth_arithmetic_budget"], 1e-6)
        self.assertFalse(probe["strict_all_endpoints_possible"])
        self.assertTrue(probe["zero_gain_source_intervals_disjoint"])
        self.assertEqual((probe["min_rgb"], probe["max_rgb"]), ((146, 59, 53), (151, 65, 58)))

    def test_equal_gains_do_not_merge_own_and_provisional_authority(self):
        pending = ref.source_frame(self.frame(), self.source, "pending")
        current = ref.source_frame(self.frame("current"), self.source, "current")
        self.assertEqual(pending["source_gain"], current["source_gain"])
        bad = self.frame()
        bad["own_sample"]["packed"] = 0
        with self.assertRaisesRegex(ValueError, "actual typed physical own cell"):
            ref.source_frame(bad, self.source, "pending")

    def test_actual_matrix_is_membership_only_and_stale_pose_fails(self):
        frame = self.frame()
        good = ref.source_frame(frame, self.source, "pending")
        candidate = list(frame["actual_draws"][0]["uniforms"]["uMvp"])
        candidate[12] += 1e-5
        frame["actual_draws"][0]["uniforms"]["uMvp"] = candidate
        revised = ref.source_frame(frame, self.source, "pending")
        self.assertEqual(good["probe"], revised["probe"])
        candidate[12] += .05
        with self.assertRaisesRegex(ValueError, "bound item projection"):
            ref.source_frame(frame, self.source, "pending")

    def test_far_inspection_rounds_controller_target_before_look_at(self):
        frame = self.frame()
        # The deliberately tiny source Front.z survives basis collection but
        # vanishes when the controller adds it to the large f32 camera origin.
        self.assertNotEqual(frame["camera"]["front"][2], 0.)
        self.assertEqual(frame["camera"]["view"][10], 0.)
        self.assertNotEqual(self.naive_view[10], 0.)
        self.assertGreater(abs(self.naive_view[14] - self.view[14]),
                           16 * ref.UNIT_ROUNDOFF * max(map(abs, self.eye)))
        frame["camera"]["view"] = self.naive_view
        with self.assertRaisesRegex(ValueError, "actual camera view mismatch"):
            ref.source_frame(frame, self.source, "pending")

    def test_uniform_light_not_read_as_reference(self):
        frame = self.frame()
        frame["actual_draws"][2]["uniforms"]["uLightIntensity"] = 0.
        with self.assertRaisesRegex(ValueError, "actual uLightIntensity"):
            ref.source_frame(frame, self.source, "pending")

    def test_actual_before_depth_and_rgba_reject_independently(self):
        probe = ref.source_frame(self.frame(), self.source, "pending")["probe"]
        w, h = ref.EXTENT
        x, y = probe["pixel"]
        at = (y * w + x) * 4
        before, after, rgba = (bytearray(w * h * 4) for _ in range(3))
        floor = sum(ref.floor_depth((x, y), self.eye, self.view, self.projection)) * .5
        struct.pack_into("<f", before, at, floor)
        struct.pack_into("<f", after, at, probe["expected_depth"])
        rgba[at:at+4] = bytes((*probe["min_rgb"], 255))
        self.assertTrue(ref.verify_payload_depth_and_color(probe, before, after, rgba))
        bad_depth = copy.copy(before)
        struct.pack_into("<f", bad_depth, at, probe["expected_depth"])
        with self.assertRaisesRegex(ValueError, "foreground coverage"):
            ref.verify_payload_depth_and_color(probe, bad_depth, after, rgba)
        bad_rgba = copy.copy(rgba)
        bad_rgba[at:at+3] = bytes(3)
        with self.assertRaisesRegex(ValueError, "outside source RGB"):
            ref.verify_payload_depth_and_color(probe, before, after, bad_rgba)

    def test_exact_source_mip0_and_outward_chain(self):
        nominal = b"".join(level[2] for level in self.source.mips)
        self.assertTrue(all(not row["below"] and not row["above"]
                            for row in ref.compare_mips(self.source.mips, nominal)))
        changed = bytearray(nominal)
        changed[0] ^= 1
        self.assertEqual(ref.compare_mips(self.source.mips, changed)[0]["below"]
                         + ref.compare_mips(self.source.mips, changed)[0]["above"], 1)

    def test_producer_pair_geometry_and_source_first_payloads(self):
        vertices, indices, ranges = ref.source_geometry(self.source)
        vh, ih = ref.fnv64(vertices), ref.fnv64(indices)
        summary = {"schema": "modern-pending-material-summary.v1", "item_instance": ref.INSTANCE,
                   "cell": list(ref.CELL), "pending_captured": True, "current_captured": True, "failure": None}
        data = {}
        viewport = [0, 0, *ref.EXTENT]
        state = {"draw_framebuffer": 0, "read_framebuffer": 0, "viewport": viewport, "depth_test": True,
                 "read_buffer": 0x0405, "draw_buffer0": 0x0405, "color_component_type": 0x8C17,
                 "color_bits": [8, 8, 8, 8], "color_encoding": 0x2601,
                 "depth_write": True, "depth_func": 0x0201, "depth_bits": 24, "depth_component_type": 0x8C17,
                 "depth_range": [0., 1.], "clear_depth": 1., "face_cull": False, "polygon_mode": 0x1B02,
                 "stencil": False, "scissor": False, "depth_clamp": False, "polygon_offset": False,
                 "rasterizer_discard": False, "framebuffer_srgb": False, "sample_buffers": 0, "samples": 0,
                 "sample_alpha_to_coverage": False, "sample_coverage": False, "blend": True, "dither": True,
                 "color_mask": [True] * 4, "program": 23, "vertex_array": 71, "gl_subpixel_bits": 8,
                 "context_profile_mask": 1, "blend_equation_rgb": 0x8006, "blend_equation_alpha": 0x8006,
                 "blend_src_rgb": 0x0302, "blend_src_alpha": 0x0302, "blend_dst_rgb": 0x0303,
                 "blend_dst_alpha": 0x0303}
        pack = {"read_framebuffer": 0, "pixel_pack_buffer": 0, "pack_alignment": 4, "pack_row_length": 0,
                "pack_skip_rows": 0, "pack_skip_pixels": 0, "pack_swap_bytes": 0}

        def transfer(before_state):
            return {**{k: True for k in ("before_observed", "setup_attempted", "read_attempted",
                                         "restore_attempted", "after_observed", "accepted", "state_restored",
                                         "target_matches", "texture_extent_matches")},
                    "before": before_state, "after": dict(before_state), "receipt_inline_bytes": 32,
                    "errors": {key: {"codes": [], "truncated": False}
                               for key in ("prior", "snapshot", "setup", "read", "restore", "post_snapshot")}}

        rgba_transfer = transfer(pack | {"read_buffer": 0x0405, "active_texture": 0x84C0, "unit0_texture": 37})
        w, h = ref.EXTENT
        for number, phase in enumerate(("pending", "current")):
            frame = self.frame(phase)
            summary[phase] = frame
            frame["streaming_frame_epoch"] += number
            frame["rendered_frame_sequence"] += number
            frame["visit"] = {"inspection_capture_id": 27,
                              "rendered_frame_sequence": frame["rendered_frame_sequence"]}
            for i, (issue, (offset, count)) in enumerate(zip(frame["actual_draws"], ranges, strict=True)):
                issue.update(primitive=i, ordinal=i, source_node=0, source_material=i,
                             index_count=count, index_offset_bytes=offset, before_state=state, after_state=state)
            frame["gpu_geometry"] = {
                "vao": 71, "vbo": 73, "ebo": 79, "vao_before": 71, "vao_after": 71,
                "vertex_bytes": len(vertices), "index_bytes": len(indices),
                "source_vertex_fnv1a64": vh, "gpu_vertex_fnv1a64": vh, "source_index_fnv1a64": ih,
                "gpu_index_fnv1a64": ih, "membership": True, "copy_read_binding_before": 83,
                "copy_read_binding_after": 83, "array_binding_before": 73, "array_binding_after": 73,
                "attributes": [{"index": i, "offset": offset, "width": count, "enabled": True,
                                "type": 0x1406, "stride": 32, "normalized": False, "integer": False,
                                "buffer": 73, "divisor": 0}
                               for i, (offset, count) in enumerate(((0, 3), (12, 2), (20, 3)))]
            }
            frame["texture"] = {"texture": 37, "submitted_texture": 37, "sampler": 0, "active_texture_unit": 0,
                                "width": 256, "height": 256, "internal_format": 0x8C43, "min_filter": 0x2703,
                                "mag_filter": 0x2601, "wrap_s": 0x812F, "wrap_t": 0x812F, "base_level": 0,
                                "max_level": 1000, "total_bytes": 349524, "levels": [],
                                "min_lod": -1000., "max_lod": 1000., "lod_bias": 0.}
            prefix = f"modern_pending.{phase}"
            for level, (width, height, lo, _) in enumerate(self.source.mips):
                name = f"{prefix}.texture.level{level}.rgba8"
                frame["texture"]["levels"].append({"level": level, "file": name, "format": "rgba8",
                                                    "width": width, "height": height, "bytes": len(lo),
                                                    "internal_format": 0x8C43,
                                                    "readback": rgba_transfer})
                data[name] = lo
            selected = ref.source_frame(frame, self.source, phase)["probe"]
            x, y = selected["pixel"]
            at = (y * w + x) * 4
            frame["depth_stages"] = []
            for stage, v in (("before", .999), ("after", selected["expected_depth"])):
                name = f"{prefix}.{stage}.depth-f32"
                raw = bytearray(w * h * 4)
                struct.pack_into("<f", raw, at, v)
                data[name] = bytes(raw)
                frame["depth_stages"].append({"stage": stage, "file": name, "format": "f32-le-bottom-up",
                                               "width": w, "height": h, "bytes": len(raw),
                                               "state": state, "readback": transfer(pack)})
            frame["rgba"] = {"file": f"{prefix}.after.rgba8", "format": "rgba8-bottom-up",
                             "width": w, "height": h, "bytes": w * h * 4, "readback": rgba_transfer}
            raw = bytearray(w * h * 4)
            raw[at:at+4] = bytes((*selected["min_rgb"], 255))
            data[frame["rgba"]["file"]] = bytes(raw)

        reads = []
        def read(path):
            reads.append(path.name)
            return json.dumps(summary).encode() if path.name == "summary.json" else data[path.name]

        with patch.object(Path, "read_bytes", read):
            report = ref.verify_observation(Path("summary.json"), self.source)
            self.assertEqual(report["status"], "PASS")
            self.assertEqual(len(reads), 25)
            reads.clear()
            summary["current"]["gpu_geometry"]["gpu_index_fnv1a64"] ^= 1
            with self.assertRaisesRegex(ValueError, "source byte membership"):
                ref.verify_observation(Path("summary.json"), self.source)
            self.assertEqual(reads, ["summary.json"])


if __name__ == "__main__":
    unittest.main()
