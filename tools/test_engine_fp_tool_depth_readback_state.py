import copy
import unittest

from engine_fp_tool_depth_readback_state import (
    D24_TOLERANCE, ERROR_GROUPS, HEIGHT, INCOMPLETE_MISSING_ATTACHMENT,
    INVALID_FRAMEBUFFER_OPERATION, PACK_STATE, SENTINEL, WIDTH, verify_driver,
)


def errors(*codes):
    return {"codes": list(codes), "truncated": False}


def make_receipt():
    seeded = dict(PACK_STATE, pixel_pack_buffer=55)

    def readback(*read):
        return {
            "before_observed": True, "setup_attempted": True, "read_attempted": True,
            "restore_attempted": True, "after_observed": True,
            "before": dict(seeded), "after": dict(seeded), "state_restored": True,
            "accepted": not read, "receipt_inline_bytes": 544,
            "errors": {name: errors(*read) if name == "read" else errors() for name in ERROR_GROUPS},
        }

    return {
        "schema": "fp-tool-depth-readback-state-driver.v1", "status": "PASS",
        "loader_errors": errors(0x0500),
        "gl_profile": {"version": "3.3 Core Profile", "renderer": "fixture context",
                       "context_mask": 1, "depth_bits": 24, "component_type": 0x8C17,
                       "samples": 0, "sample_buffers": 0, "draw_framebuffer": 0,
                       "read_framebuffer": 0, "viewport": [0, 0, 32, 32], "query_errors": errors()},
        "fixture": {"width": WIDTH, "height": HEIGHT, "depth_tolerance": D24_TOLERANCE},
        "fixture_scissor": {"before": {"enabled": False, "box": [0, 0, 32, 32]},
                            "after": {"enabled": False, "box": [0, 0, 32, 32]}},
        "seeded_state": seeded, "fixture_setup_errors": errors(), "sentinel_before": list(SENTINEL),
        "positive": {"source_framebuffer": 0, "readback": readback(),
                     "payload": [0.25 if n % WIDTH < WIDTH // 2 else 0.75
                                 for n in range(WIDTH * HEIGHT)],
                     "sentinel_after": list(SENTINEL), "inspection_errors": errors()},
        "negative": {"source_framebuffer": 7, "source_status": INCOMPLETE_MISSING_ATTACHMENT,
                     "setup_errors": errors(), "readback": readback(INVALID_FRAMEBUFFER_OPERATION),
                     "unmodified_client_sentinel": [-17] * (WIDTH * HEIGHT),
                     "sentinel_after": list(SENTINEL), "inspection_errors": errors()},
    }


class FpToolDepthReadbackStateTest(unittest.TestCase):
    def test_valid_client_payload_and_actual_failed_read(self):
        result = verify_driver(make_receipt())
        self.assertTrue(result["passed"])
        self.assertEqual(result["max_absolute_depth_error"], 0)
        self.assertEqual(result["positive_depth_samples"], WIDTH * HEIGHT)
        self.assertEqual(result["actual_gl_read_error"], INVALID_FRAMEBUFFER_OPERATION)
        self.assertEqual(result["untouched_pbo_bytes"], 128)

    def test_every_restored_state_term_is_independent_of_pass_boolean(self):
        for case in ("positive", "negative"):
            for key in (*PACK_STATE, "pixel_pack_buffer"):
                with self.subTest(case=case, key=key):
                    receipt = make_receipt()
                    receipt[case]["readback"]["after"][key] += 1
                    self.assertTrue(receipt[case]["readback"]["state_restored"])
                    with self.assertRaisesRegex(ValueError, "after GL state"):
                        verify_driver(receipt)

    def test_error_groups_cannot_hide_an_error_or_truncation(self):
        for stage in sorted(ERROR_GROUPS):
            with self.subTest(stage=stage):
                receipt = make_receipt()
                receipt["positive"]["readback"]["errors"][stage] = errors(0x0502)
                with self.assertRaisesRegex(ValueError, "GL errors"):
                    verify_driver(receipt)
        receipt = make_receipt()
        receipt["negative"]["readback"]["errors"]["read"]["truncated"] = True
        with self.assertRaisesRegex(ValueError, "truncated read"):
            verify_driver(receipt)

    def test_incomplete_source_requires_attempted_failed_read_and_no_payload(self):
        plain = make_receipt()
        checks = (
            ("read_attempted", False, "lifecycle"),
            ("accepted", True, "acceptance"),
            ("restore_attempted", False, "lifecycle"),
        )
        for key, value, expected in checks:
            with self.subTest(key=key):
                receipt = copy.deepcopy(plain)
                receipt["negative"]["readback"][key] = value
                with self.assertRaisesRegex(ValueError, expected):
                    verify_driver(receipt)
        plain["negative"]["unmodified_client_sentinel"][0] = 0.25
        with self.assertRaisesRegex(ValueError, "client payload"):
            verify_driver(plain)

    def test_profile_payload_and_pbo_controls(self):
        receipt = make_receipt()
        receipt["positive"]["payload"][0] = 0.75
        with self.assertRaisesRegex(ValueError, "depth values"):
            verify_driver(receipt)
        receipt = make_receipt()
        receipt["negative"]["sentinel_after"][0] += 1
        with self.assertRaisesRegex(ValueError, "PBO bytes"):
            verify_driver(receipt)
        receipt = make_receipt()
        receipt["gl_profile"]["samples"] = 4
        with self.assertRaisesRegex(ValueError, "profile is not Core"):
            verify_driver(receipt)

    def test_fixture_scissor_box_and_enabled_restore_independently(self):
        receipt = make_receipt()
        equal = {"enabled": True, "box": [-2, 1, 23, 29]}
        receipt["fixture_scissor"] = {"before": dict(equal), "after": dict(equal)}
        self.assertTrue(verify_driver(receipt)["passed"])
        for key, value in (("enabled", False), ("box", [0, 0, 32, 32])):
            with self.subTest(key=key):
                changed = copy.deepcopy(receipt)
                changed["fixture_scissor"]["after"][key] = value
                with self.assertRaisesRegex(ValueError, "fixture scissor enable or box"):
                    verify_driver(changed)


if __name__ == "__main__":
    unittest.main()
