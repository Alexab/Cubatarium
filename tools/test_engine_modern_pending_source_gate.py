import json
from dataclasses import replace
from fractions import Fraction
import unittest
from unittest.mock import patch

import engine_modern_pending_source_gate as gate
from prepare_render_references import RAW, SUMMARY, fixture, portable_material_inputs


class ModernPendingSourceGateTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        gate.optical.require(RAW[SUMMARY] == gate.SUMMARY_SHA, "unexpected original summary pin")
        cls.raw = json.loads(fixture("summary.json"))
        with portable_material_inputs():
            cls.source = gate.optical.load_source()
            cls.inputs = gate.inspection_inputs(cls.raw)["actual-r1-camera"]

    def test_exact_clamped_bilinear_breakpoints(self):
        a, b = Fraction(1, 8), Fraction(7, 8)
        self.assertEqual(gate.axis_breakpoints((a, b), 2), (a, Fraction(1, 4), Fraction(3, 4), b))
        data = bytes([0, 0, 0, 255, 100, 0, 0, 255])
        mip = (2, 1, data, data)
        self.assertEqual(gate.red_bilinear_lower(mip, (a, Fraction(0))), 0)
        expected = Fraction(gate.DECODE[100][0], gate.SCALE)
        self.assertEqual(gate.red_bilinear_lower(mip, (b, Fraction(0))), expected)
        self.assertEqual(gate.red_bilinear_lower(mip, (Fraction(1, 2), Fraction(1))), expected / 2)

    def test_original_source_proves_red_floor_despite_atlas_black(self):
        proof = gate.prove_color_discriminator(self.source)
        self.assertEqual(proof["source_triangles"], 68)
        self.assertEqual(len(proof["source_levels"]), 9)
        self.assertTrue(all(row["atlas_global_min_red_code"] == 0 for row in proof["source_levels"][:8]))
        self.assertGreaterEqual(min(Fraction(row["lower_exact"]) for row in proof["source_levels"]), gate.RED_FLOOR)
        self.assertGreater(Fraction(proof["encoded_red_code_lower_exact"]), Fraction(9, 2))
        self.assertEqual(proof["rounded_normal_minimum_red_code"], 5)

    def test_black_authored_footprint_cannot_claim_disjointness(self):
        width, height, low, high = self.source.mips[-1]
        mips = (*self.source.mips[:-1], (width, height, bytes(len(low)), high))
        with self.assertRaisesRegex(ValueError, "source red lower bound is not proven"):
            gate.prove_color_discriminator(replace(self.source, mips=mips))

    def test_two_exact_r1_raw_poses_preserve_closed_guard(self):
        for name in ("pending", "current"):
            with self.subTest(name=name):
                frame = self.raw[name]
                inputs = self.inputs | {"body": frame["body"], "environment": frame["environment"]}
                with patch.object(gate.optical, "pixel_interval", side_effect=AssertionError("color entered geometry gate")):
                    counts, pixels, _ = gate.eligible_pixels(self.source, inputs)
                self.assertEqual(counts, {"potential_item_pixels": 12, "unique_interior_depth": 0,
                                          "floor_separated": 0, "eligible_geometry": False})
                self.assertFalse(pixels)

    def test_gate_requires_nonnegative_finite_source_environment(self):
        for n in (-.01, float("inf"), float("nan")):
            with self.subTest(n=n), self.assertRaisesRegex(ValueError, "unsupported source sky-gain domain"):
                gate.eligible_pixels(self.source, self.inputs | {"environment": self.inputs["environment"]
                                                                 | {"min_ambient": n}})

    def test_original_full_optical_branch_agrees_at_source_poses(self):
        reject = gate.corpus_row(self.source, "rejected", 0, self.inputs)
        self.assertFalse(reject["frozen_full_optical_eligible"])
        accepted = gate.corpus_row(self.source, "analytic", 0, self.inputs | {"body": self.inputs["body"] | {"age": 0.}})
        self.assertTrue(accepted["expected"]["eligible_geometry"])
        self.assertTrue(accepted["frozen_full_optical_eligible"])
        self.assertEqual(len(accepted["frozen_passing_pixels"]), accepted["expected"]["floor_separated"])


if __name__ == "__main__":
    unittest.main()
