import copy
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from engine_air_pocket import BOX, START
from engine_wet_rgb_reference import CASES, evaluate, predict


# Hand-computed, rounded bytes. At eight blocks the dry floor is half
# atmospheric tint. The wet floor first mixes halfway with water due
# to the atmospheric handoff, then halfway with air. Alpha cases use
# the authored 128/255 far layer before the authored 64/255 near layer.
GOLDEN = {
    "dry_near": ((180, 96, 48), (180, 96, 48)),
    "dry_far": ((174, 144, 136), (174, 144, 136)),
    "wet_near": ((141, 92, 80), (141, 92, 80)),
    "wet_far": ((135, 140, 168), (135, 140, 168)),
    "air_pocket": ((180, 96, 48), (180, 96, 48)),
    "transparent_layers": ((180, 96, 48), (131, 96, 132)),
}


def _rgba(rgb):
    r, g, b = rgb
    return (r << 24) | (g << 16) | (b << 8) | 255


def _evidence(name):
    case = CASES[name]
    wet = name in ("wet_near", "wet_far")
    receipt = dict(schema="engine-wet-rgb-join.v1", case=name,
                   frame_epoch=45, probe_id=8, pixel=[410, 301])
    row = dict(kind="renderer_pixel_probe", frame_epoch=45,
               renderer_pixel_probe_id=8, renderer_pixel_x=410, renderer_pixel_y=301,
               renderer_pixel_sample_steady_ms=3740.0,
               renderer_pixel_marker_mode=False, renderer_pixel_marker_visible=False,
               renderer_pixel_shader_light_debug_mode=0,
               renderer_pixel_shader_precipitation=0.0,
               renderer_pixel_shader_wetness=0.0,
               renderer_pixel_opaque_surface_valid=1,
               renderer_pixel_opaque_vertex_light_block_id=560,
               renderer_pixel_opaque_vertex_light_face_index=4,
               renderer_pixel_opaque_hit_distance={
                   "dry_near": 2.0, "wet_near": 2.0, "dry_far": 8.0,
                   "wet_far": 8.0, "air_pocket": 2.025, "transparent_layers": 8.275,
               }[name],
               renderer_pixel_fog_state_valid=1,
               renderer_pixel_fog_enabled=int(name != "transparent_layers"),
               renderer_pixel_air_fog_enabled=0,
               renderer_pixel_underwater_fog_submerged=int(wet),
               renderer_pixel_underwater_fog_enabled=int(wet or name == "air_pocket"),
               renderer_pixel_fog_start=4.0, renderer_pixel_fog_end=12.0,
               renderer_pixel_fog_min_blend=0.0,
               renderer_pixel_fog_density=1.0, renderer_pixel_fog_env_multiplier=1.0,
               renderer_pixel_fog_color_r=168 / 255, renderer_pixel_fog_color_g=192 / 255,
               renderer_pixel_fog_color_b=224 / 255,
               renderer_pixel_underwater_fog_start=0.0,
               renderer_pixel_underwater_fog_end=8.0,
               renderer_pixel_underwater_fog_min_blend=.25,
               renderer_pixel_pretransparent_rgba=_rgba(GOLDEN[name][0]),
               renderer_pixel_rgba=_rgba(GOLDEN[name][1]))
    for axis, camera, direction in zip("xyz", case.camera, (-.6, -.8, 0.0)):
        row["renderer_pixel_camera_pos_" + axis] = camera
        row["renderer_pixel_ray_origin_" + axis] = camera
        row["renderer_pixel_ray_direction_" + axis] = direction
    return receipt, row


def _pocket_rows():
    return [dict(schema="diagnostic-bot-trace.v1", time=i / 2, steady_tick_ms=1000 + i * 500,
                 position=START, eye_in_fluid=False, air_pocket_above_in_fluid=True,
                 air_pocket_side_in_fluid=True) for i in range(12)]


class WetRgbReferenceTest(unittest.TestCase):
    def test_frozen_rgb_for_six_authored_poses(self):
        for name, (before, after) in GOLDEN.items():
            with self.subTest(case=name):
                expected = predict(CASES[name])
                self.assertEqual(tuple(round(v) for v in expected["pretransparent_rgb"]), before)
                self.assertEqual(tuple(round(v) for v in expected["final_rgb"]), after)
                receipt, row = _evidence(name)
                result = evaluate(name, receipt, [row], pocket_rows=_pocket_rows())
                self.assertEqual(result["status"], "PASS", result)
                self.assertEqual(result["observed"]["final_rgb"], after)

    def test_optical_transitions_have_independent_distances(self):
        wet_near = predict(CASES["wet_near"])
        wet_far = predict(CASES["wet_far"])
        dry_far = predict(CASES["dry_far"])
        pocket = predict(CASES["air_pocket"])
        self.assertAlmostEqual(wet_near["water_distance"], 2)
        self.assertAlmostEqual(wet_far["water_distance"], 8)
        self.assertAlmostEqual(wet_far["atmospheric_weight"], .5)
        self.assertEqual(wet_near["atmospheric_weight"], 0)
        self.assertEqual(dry_far["water_distance"], 0)
        self.assertEqual(pocket["water_distance"], 0)
        self.assertFalse(pocket["submerged"])
        self.assertEqual(predict(CASES["transparent_layers"])["transparent_layers"], 2)

    def test_dry_color_and_global_wet_tint_fail_their_own_controls(self):
        for case, wrong in (("wet_near", GOLDEN["dry_near"][0]),
                            ("wet_far", GOLDEN["dry_far"][0]),
                            ("air_pocket", GOLDEN["wet_near"][0]),
                            ("dry_far", GOLDEN["dry_near"][0])):
            receipt, row = _evidence(case)
            for key in ("pretransparent_rgba", "rgba"):
                with self.subTest(case=case, pass_name=key):
                    altered = dict(row, **{"renderer_pixel_" + key: _rgba(wrong)})
                    result = evaluate(case, receipt, [altered], pocket_rows=_pocket_rows())
                    self.assertEqual(result["status"], "FAIL")
                    self.assertEqual(result["faulty_passes"],
                                     ["pretransparent_rgb" if key == "pretransparent_rgba" else "final_rgb"])

    def test_transparency_detects_wrong_order_opacity_and_foreground_depth(self):
        receipt, row = _evidence("transparent_layers")
        for wrong in ((104, 111, 150), (180, 96, 48), (232, 24, 96), (220, 33, 186)):
            with self.subTest(wrong_rgb=wrong):
                result = evaluate("transparent_layers", receipt,
                                  [dict(row, renderer_pixel_rgba=_rgba(wrong))])
                self.assertEqual(result["status"], "FAIL")
                self.assertEqual(result["faulty_passes"], ["final_rgb"])
        row["renderer_pixel_opaque_hit_distance"] += 1
        self.assertEqual(evaluate("transparent_layers", receipt, [row])["reason"],
                         "optical_opaque_floor_mismatch")

    def test_join_missing_and_duplicate_observations(self):
        receipt, row = _evidence("wet_far")
        for key in ("frame_epoch", "renderer_pixel_probe_id", "renderer_pixel_x", "renderer_pixel_y"):
            foreign = dict(row, **{key: row[key] + 1})
            self.assertEqual(evaluate("wet_far", receipt, [foreign])["status"], "UNTESTED")
        self.assertEqual(evaluate("wet_far", receipt, [row, copy.deepcopy(row)])["status"], "FAIL")
        missing_pass = dict(row)
        del missing_pass["renderer_pixel_pretransparent_rgba"]
        self.assertEqual(evaluate("wet_far", receipt, [missing_pass])["status"], "UNTESTED")
        wrong_case = dict(receipt, case="dry_far")
        self.assertEqual(evaluate("wet_far", wrong_case, [row])["reason"], "invalid_optical_join")

    def test_wrong_camera_phase_material_and_fog_state_fail(self):
        receipt, row = _evidence("wet_far")
        for key, value, reason in (
            ("renderer_pixel_ray_direction_y", -.7, "optical_pose_mismatch"),
            ("renderer_pixel_camera_pos_x", 23, "optical_pose_mismatch"),
            ("renderer_pixel_ray_origin_x", 23, "optical_pose_mismatch"),
            ("renderer_pixel_marker_mode", True, "optical_opaque_floor_mismatch"),
            ("renderer_pixel_shader_light_debug_mode", 1, "optical_opaque_floor_mismatch"),
            ("renderer_pixel_shader_wetness", .5, "optical_opaque_floor_mismatch"),
            ("renderer_pixel_opaque_vertex_light_block_id", 376, "optical_opaque_floor_mismatch"),
            ("renderer_pixel_underwater_fog_submerged", 0, "optical_fog_state_mismatch"),
            ("renderer_pixel_fog_enabled", 0, "optical_fog_state_mismatch"),
            ("renderer_pixel_underwater_fog_end", 12, "optical_fog_profile_mismatch"),
            ("renderer_pixel_fog_color_b", .25, "optical_fog_profile_mismatch"),
        ):
            with self.subTest(field=key):
                result = evaluate("wet_far", receipt, [dict(row, **{key: value})])
                self.assertEqual(result["status"], "FAIL")
                self.assertEqual(result["reason"], reason)

    def test_air_pocket_requires_wet_neighbors_at_paint_and_enabled_per_column_fog(self):
        receipt, row = _evidence("air_pocket")
        self.assertEqual(evaluate("air_pocket", receipt, [row])["reason"],
                         "missing_air_pocket_medium_witness")
        version = evaluate("air_pocket", receipt, [row], pocket_rows=_pocket_rows())
        self.assertEqual(version["air_pocket_medium_ticks"], [3500, 4000])
        self.assertEqual(evaluate("air_pocket", receipt, [dict(row, renderer_pixel_sample_steady_ms=23)],
                                  pocket_rows=_pocket_rows())["status"], "UNTESTED")
        for key, val in (("eye_in_fluid", True), ("air_pocket_above_in_fluid", False),
                         ("air_pocket_side_in_fluid", False), ("position", [3, -41.88, 51])):
            bad_rows = _pocket_rows()
            bad_rows[5] = dict(bad_rows[5], **{key: val})
            self.assertEqual(evaluate("air_pocket", receipt, [row], pocket_rows=bad_rows)["status"], "FAIL")
        result = evaluate("air_pocket", receipt, [dict(row, renderer_pixel_underwater_fog_enabled=0)],
                          pocket_rows=_pocket_rows())
        self.assertEqual(result["reason"], "optical_fog_state_mismatch")

    def test_cli_preserves_pass_fail_and_untested(self):
        script = Path(__file__).with_name("engine_wet_rgb_reference.py")
        receipt, row = _evidence("air_pocket")
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            join = root / "join.json"
            trace = root / "native-perf.jsonl"
            join.write_text(json.dumps(receipt), encoding="utf-8")
            report = root / "flight_sim_report.json"
            run = dict(exit_code=0, teleport_cruise=False, diagnostic_relocations_after_start=0,
                       perf_jsonl=str(trace))
            report.write_text(json.dumps(run), encoding="utf-8")
            (root / "fixture.json").write_text(json.dumps(dict(
                name="air-pocket-negative-cave", starting_eye=START, air_pocket_box=BOX,
                carved_water_cells=150)), encoding="utf-8")
            (root / "config.air-pocket.json").write_text(json.dumps(
                {"physics": {"enable_fluids": False}}), encoding="utf-8")
            (root / "diagnostic_bot.jsonl").write_text(
                "".join(json.dumps(item) + "\n" for item in _pocket_rows()), encoding="utf-8")
            command = [sys.executable, "-B", str(script), "--case", "air_pocket",
                       "--receipt", str(join), "--trace", str(trace)]
            env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")
            trace.write_text(json.dumps(row) + "\n", encoding="utf-8")
            self.assertEqual(subprocess.run(command, check=False, capture_output=True, env=env).returncode, 2)
            command.extend(("--pocket-artifacts", str(root)))
            for data, expected in (("", 2), (json.dumps(row) + "\n", 0), ("!\n", 1)):
                trace.write_text(data, encoding="utf-8")
                result = subprocess.run(command, check=False, capture_output=True, text=True, env=env)
                self.assertEqual(result.returncode, expected, result.stderr)
                self.assertEqual(json.loads(result.stdout)["status"], ("PASS", "FAIL", "UNTESTED")[expected])
            run["perf_jsonl"] = str(root / "other-perf.jsonl")
            report.write_text(json.dumps(run), encoding="utf-8")
            trace.write_text(json.dumps(row) + "\n", encoding="utf-8")
            result = subprocess.run(command, check=False, capture_output=True, text=True, env=env)
            self.assertEqual(result.returncode, 1)
            self.assertEqual(json.loads(result.stdout)["reason"], "invalid_air_pocket_capture_join")


if __name__ == "__main__":
    unittest.main()
