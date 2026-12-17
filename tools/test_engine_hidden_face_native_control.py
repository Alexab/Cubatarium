import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import engine_hidden_face_native_control as control


class HiddenFaceNativeControlTest(unittest.TestCase):
    def test_archive_root_is_independent_of_worktree_location(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            primary = base / "primary"
            linked = base / "another" / "nested" / "checkout"
            environment = os.environ.copy()
            initialized = subprocess.run(["git", "init", str(primary)], capture_output=True,
                                         text=True, env=environment)
            self.assertEqual(initialized.returncode, 0, initialized.stderr)
            subprocess.run(
                ["git", "-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                 "commit", "--allow-empty", "-m", "Fixture"],
                cwd=primary, env=environment, check=True, capture_output=True)
            subprocess.run(["git", "worktree", "add", "--detach", str(linked)],
                           cwd=primary, env=environment, check=True, capture_output=True)
            self.assertEqual(control.primary_checkout(primary), primary.resolve())
            self.assertEqual(control.primary_checkout(linked), primary.resolve())

    @classmethod
    def setUpClass(cls):
        # Fixed inputs from the stored air-border paint. Preserve the two
        # distinct native R1 counters from streaming and rendering.
        cls.scene = dict(name="dry-negative-cave", chunk_x_bounds=[-20, 3],
                         cave_bounds=dict(floor=-48.5, ceiling=-16.5, z_low=34.5, z_high=67.5))
        cls.rays = {control.TARGET: (-.751465, -.656488, .0657532),
                    control.NEIGHBOR: (-.713928, -.623696, -.318293)}
        cls.rows = {}
        for pixel, framebuffer, voxel in ((control.TARGET, 2.46768, 2.46758),
                                           (control.NEIGHBOR, 2.59741, 2.59732)):
            values = dict(probe_id=120, x=pixel[0], y=pixel[1], pretransparent_depth=.946258,
                          opaque_hit_distance=framebuffer, voxel_hit_distance=voxel,
                          voxel_hit_block_id=560, voxel_chunk_published_geom_rev=9,
                          opaque_draw_ready=1, opaque_surface_valid=1, opaque_vertex_light_face_index=4)
            for name, coords in (("camera_pos", control.POSE), ("ray_origin", control.POSE),
                                 ("ray_direction", cls.rays[pixel]), ("voxel_hit", control.PIXELS[pixel])):
                values.update({name + "_" + axis: value for axis, value in zip("xyz", coords)})
            cls.rows[pixel] = {"frame_epoch": 119, **{"renderer_pixel_" + k: v for k, v in values.items()}}

    def test_exact_same_frame_pose_and_published_voxel(self):
        rows = [(row, b"") for row in self.rows.values()]
        with patch.object(control, "paint_rows", return_value=rows):
            self.assertEqual(list(control.paint_phase(self.scene, None, self.rays)), [(119, 120)])
        target = self.rows[control.TARGET]
        for changed in (
                {"frame_epoch": 121},
                {"renderer_pixel_probe_id": 121},
                {"renderer_pixel_ray_origin_x": 22.00001},
                {"renderer_pixel_ray_direction_x": -0.75146},
                {"renderer_pixel_voxel_hit_z": 52},
                {"renderer_pixel_voxel_chunk_published_geom_rev": 0}):
            bad = [({**target, **changed}, b""), (self.rows[control.NEIGHBOR], b"")]
            with self.subTest(changed=changed), patch.object(control, "paint_rows", return_value=bad):
                self.assertEqual(control.paint_phase(self.scene, None, self.rays), {})
        with patch.object(control, "paint_rows", return_value=rows + rows):
            with self.assertRaisesRegex(ValueError, "duplicate same-frame"):
                control.paint_phase(self.scene, None, self.rays)

    def test_target_requires_actual_changed_depth_neighbor_and_voxel_stay(self):
        original = self.rows[control.TARGET]
        missing = original | {control.DEPTH: -1, "renderer_pixel_pretransparent_depth": 1}
        self.assertEqual(control.sample(self.scene, (119, 120), control.TARGET,
                                       [original, missing, original])["cell"], control.TARGET_CELL)
        for fault in (original, missing | {"renderer_pixel_pretransparent_depth":
                                           control.field(original, "pretransparent_depth")}):
            with self.assertRaisesRegex(ValueError, "native pretransparent depth"):
                control.sample(self.scene, (119, 120), control.TARGET, [original, fault, original])
        missing_bad_voxel = missing | {"renderer_pixel_voxel_hit_distance": 9}
        with self.assertRaisesRegex(ValueError, "independent voxel"):
            control.sample(self.scene, (119, 120), control.TARGET, [original, missing_bad_voxel, original])
        neighbor = self.rows[control.NEIGHBOR]
        with self.assertRaisesRegex(ValueError, "neighboring face"):
            control.sample(self.scene, (119, 120), control.NEIGHBOR,
                           [neighbor, neighbor | {control.DEPTH: -1}, neighbor])

    def test_shader_inserts_one_guard_and_byte_exact_rollback_on_failure(self):
        original = (control.ROOT / control.SHADER).read_bytes()
        patched = control.patched_shader(original)
        insertion = control.DISCARD
        if b"\r\n" in original:
            insertion = insertion.replace(b"\n", b"\r\n")
        self.assertEqual(patched.replace(insertion, b"", 1), original)
        with self.assertRaises(ValueError):
            control.patched_shader(patched)
        with tempfile.TemporaryDirectory() as d:
            root = Path(d).resolve()
            path = root / "bin" / control.SHADER
            path.parent.mkdir(parents=True)
            source = root / control.SHADER
            source.parent.mkdir()
            source.write_bytes(original)
            path.write_bytes(original)
            with self.assertRaisesRegex(RuntimeError, "controlled interruption"):
                with control.shader_overlay(root, root / "bin", root, "omission"):
                    self.assertEqual(path.read_bytes(), patched)
                    self.assertEqual(source.read_bytes(), original)
                    raise RuntimeError("controlled interruption")
            receipt = json.loads((root / "hidden-face-shader.json").read_bytes())
            self.assertEqual(path.read_bytes(), original)
            self.assertEqual(receipt["installed"], control.digest(patched))
            self.assertEqual(receipt["restored"], control.digest(original))


if __name__ == "__main__":
    unittest.main()
