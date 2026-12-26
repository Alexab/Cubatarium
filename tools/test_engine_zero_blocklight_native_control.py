import copy
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import engine_build_provenance
import engine_s6_shader_overlay as overlay
import engine_smoke_fixtures
import engine_smoke_run as smoke
import engine_zero_blocklight_native_control as control
import flight_sim_run
from prepare_render_references import fixture


class ZeroBlocklightNativeControlTest(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name).resolve()
        self.runtime = self.root / "bin"
        self.tracked = self.root / control.SHADER
        self.shader = self.runtime / control.SHADER
        self.tracked.parent.mkdir(parents=True)
        self.shader.parent.mkdir(parents=True)
        self.ordinary = (control.ROOT / control.SHADER).read_bytes()
        self.zero = control.zero_shader(self.ordinary)
        self.tracked.write_bytes(self.ordinary)
        self.shader.write_bytes(self.ordinary)
        self.provenance = {"status": "PASS", "record": {"source": {"files": {
            control.SHADER: control.ORDINARY_SHA}}}}

    def test_historical_controls_remain_separate_from_live_checkout(self):
        for path, apply, expected in (
                ("greedy-961c30149.glsl", lambda data: control.zero_shader(data, historical=True),
                 control.HISTORICAL_ZERO_SHA),
                ("greedy-b3c580729.glsl", control.previous_shader, control.PREVIOUS_ZERO_SHA)):
            with self.subTest(path=path):
                data = fixture(path)
                zero = apply(data)
                self.assertEqual(control.digest(zero), expected)
                self.assertEqual(zero.replace(control.HISTORICAL_WRITE, b"", 1), data)
                with self.assertRaises(ValueError):
                    control.zero_shader(data)
                with self.assertRaises(ValueError):
                    apply(self.ordinary)

    def test_current_patch_and_sha_guards(self):
        # The control must override the fetch before any sky/ambient expression.
        tail = b"        " + control.BOUND_FETCH + b"\r\n    }\r\n"
        self.assertIn(tail + control.AFTER_FETCH, self.ordinary)
        self.assertIn(tail + control.ZERO_WRITE + control.AFTER_FETCH, self.zero)
        self.assertEqual(self.zero.replace(control.ZERO_WRITE, b"", 1), self.ordinary)
        self.assertEqual(control.digest(self.zero), control.ZERO_SHA)
        for bad in (self.ordinary + b"\n", self.ordinary + control.AFTER_FETCH, self.zero,
                    self.ordinary.replace(control.BOUND_FETCH, b"block01 = 1.0;", 1)):
            with self.assertRaises(ValueError):
                control.zero_shader(bad)
        with patch.object(control, "ZERO_SHA", "0" * 64):
            with self.assertRaisesRegex(ValueError, "generated zero-blocklight shader"):
                control.zero_shader(self.ordinary)

    def test_runtime_only_three_phases_and_rollback(self):
        cases = [(phase, None) for phase in control.PHASES] + [("zero", RuntimeError()), ("zero", KeyboardInterrupt())]
        for index, (phase, error) in enumerate(cases):
            with self.subTest(phase=phase, error=error):
                out = self.root / f"case-{index}"
                out.mkdir()
                expected = self.zero if phase == "zero" else self.ordinary

                def exercise():
                    with control.shader_overlay(self.root, self.runtime, out, phase, self.provenance):
                        self.assertEqual(self.shader.read_bytes(), expected)
                        self.assertEqual(self.tracked.read_bytes(), self.ordinary)
                        if error is not None:
                            raise error

                if error is None:
                    exercise()
                else:
                    with self.assertRaises(type(error)):
                        exercise()
                self.assertEqual(self.shader.read_bytes(), self.ordinary)
                self.assertEqual(self.tracked.read_bytes(), self.ordinary)
                receipt = json.loads((out / control.SHADER_RECEIPT).read_bytes())
                self.assertEqual(receipt["before_rollback"], control.digest(expected))
                self.assertEqual(receipt["restored"], control.ORDINARY_SHA)
                self.assertEqual((out / control.VARIANT).exists(), phase == "zero")

    def test_interrupt_during_atomic_install_rolls_back(self):
        replace = overlay.replace_bytes

        def interrupt_after_replace(path, data):
            replace(path, data)
            if data == self.zero:
                raise KeyboardInterrupt()

        with patch.object(overlay, "replace_bytes", side_effect=interrupt_after_replace):
            with self.assertRaises(KeyboardInterrupt):
                with control.shader_overlay(self.root, self.runtime, self.root, "zero", self.provenance):
                    self.fail("interrupted install must not reach the phase body")
        self.assertEqual(self.shader.read_bytes(), self.ordinary)
        self.assertEqual(self.tracked.read_bytes(), self.ordinary)

    def test_rejects_wrong_provenance_and_desynchronized_runtime(self):
        for invalid in ({"status": "UNTESTED"}, {"status": "PASS", "record": {"source": {"files": {}}}}):
            with self.assertRaisesRegex(ValueError, "Release provenance"):
                control.shader_overlay(self.root, self.runtime, self.root, "zero", invalid)
        self.shader.write_bytes(self.zero)
        with self.assertRaisesRegex(ValueError, "runtime fragment shader differs"):
            with control.shader_overlay(self.root, self.runtime, self.root, "zero", self.provenance):
                self.fail("mismatched runtime must not reach the phase body")
        self.assertEqual(self.shader.read_bytes(), self.zero)
        self.assertEqual(self.tracked.read_bytes(), self.ordinary)

    def test_smoke_excludes_dual_controls_before_runtime_checks(self):
        with patch.object(flight_sim_run, "exe_writable") as exe_check:
            with self.assertRaisesRegex(ValueError, "mutually exclusive"):
                smoke.run(control.WORLD, self.root / "out", **control.RUN_OPTIONS,
                          hidden_face_phase="omission", zero_blocklight_phase="zero")
        exe_check.assert_not_called()

    def test_smoke_holds_lease_after_provenance_and_through_rollback(self):
        config = self.runtime / "config.json"
        original_config = b'{"render_distance_chunks": 4}'
        config.write_bytes(original_config)
        world = self.runtime / "worlds" / control.WORLD
        world.mkdir(parents=True)
        (world / "world_data.json").write_bytes(b"{}")
        lease = self.runtime / ".engine-smoke.lock"
        out = self.root / "out"
        writes = []
        replace = overlay.replace_bytes

        def build_check(*_):
            self.assertFalse(lease.exists())
            self.assertEqual(self.shader.read_bytes(), self.ordinary)
            return self.provenance

        def run_stage(*_, **__):
            self.assertTrue(lease.is_file())
            self.assertEqual(self.shader.read_bytes(), self.zero)
            self.assertEqual(self.tracked.read_bytes(), self.ordinary)
            raise KeyboardInterrupt()

        def replace_during_lease(path, data):
            self.assertTrue(lease.is_file())
            writes.append(data)
            replace(path, data)

        with (patch.object(smoke, "ROOT", self.root),
              patch.object(flight_sim_run, "exe_writable", return_value=True),
              patch.object(engine_build_provenance, "inspect_build", side_effect=build_check) as verified,
              patch.object(overlay, "replace_bytes", side_effect=replace_during_lease),
              patch.object(engine_smoke_fixtures, "prepare_lit_negative_cave", side_effect=run_stage) as stopped):
            with self.assertRaises(KeyboardInterrupt):
                smoke.run(control.WORLD, out, **control.RUN_OPTIONS, zero_blocklight_phase="zero")
        verified.assert_called_once()
        stopped.assert_called_once()
        self.assertEqual(writes, [self.zero, self.ordinary])
        self.assertEqual(self.shader.read_bytes(), self.ordinary)
        self.assertEqual(config.read_bytes(), original_config)
        self.assertFalse(lease.exists())
        self.assertTrue((out / control.SHADER_RECEIPT).is_file())

    def test_expected_failure_requires_independent_color_and_normal_gpu_field(self):
        field = dict(status="PASS", faults=0, checked=30, source_counts={"bound_gpu": 30},
                     positive_expected=30, missing_bound_fields=0, missing_coverage=[])
        rgb = dict(status="FAIL", reason="analytic_positive_floor_normal_rgb", checked=30,
                   faults=1, missing_coverage=[], examples=[dict(valid_material=True, surface_ok=True,
                                                               actual_rgba=[1, 2, 3, 255],
                                                               predicted_rgba=[9, 10, 11, 255])])
        parts = {key: {"status": "PASS"} for key in control.LIVE_COMPONENTS}
        parts.update({control.FIELD: field, control.RGB: rgb, "performance": {"status": "UNTESTED"}})
        control.check_phase("zero", parts, field, rgb)
        for bad, messages in (
                ({control.FIELD: field | {"source_counts": {"bound_gpu": 0}}}, "GPU-bound"),
                ({control.RGB: rgb | {"status": "PASS"}}, "independent color comparison"),
                ({control.RGB: rgb | {"missing_coverage": ["samples"]}}, "independent RGB coverage"),
                ({control.RGB: rgb | {"examples": [rgb["examples"][0] | {"valid_material": False}]}}, "color comparison"),
                ({"other": {"status": "FAIL"}}, "unrelated")):
            changed = copy.deepcopy(parts) | bad
            with self.assertRaisesRegex(ValueError, messages):
                control.check_phase("zero", changed, changed[control.FIELD], changed[control.RGB])
        normal = rgb | {"status": "PASS", "faults": 0, "examples": []}
        for phase in ("baseline", "restored"):
            control.check_phase(phase, parts | {control.RGB: normal}, field, normal)


if __name__ == "__main__":
    unittest.main()
