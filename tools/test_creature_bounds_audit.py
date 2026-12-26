import unittest

import numpy as np

import creature_bounds_audit as audit


class PoseReviewTests(unittest.TestCase):
    def setUp(self):
        self.name = "owl"
        review = audit.REVIEWS[self.name]
        self.old = np.array(review.rest)
        self.bind = np.array(review.bind)
        self.peak = np.array(review.peak)
        self.drivers = dict(review.excursions)

    def approved(self, axes="xz", tolerance=.25):
        return audit.reviewed(self.name, self.old, (self.bind, self.peak, self.drivers),
                              set(axes), tolerance)

    def test_only_exact_pose_and_axes_are_approved(self):
        self.assertTrue(self.approved())
        self.assertFalse(self.approved("xyz"))
        self.assertFalse(self.approved("x"))
        self.assertFalse(self.approved(tolerance=.05))
        self.drivers["x"] = ("fly", "body", "wing_lower_right")
        self.assertFalse(self.approved())

    def test_changed_mesh_or_collision_box_requires_new_review(self):
        for values in (self.old, self.bind, self.peak):
            for axis in range(3):
                with self.subTest(values=values, axis=axis):
                    saved = values[axis]
                    values[axis] += .00001
                    self.assertFalse(self.approved())
                    values[axis] = saved

    def test_shipping_assets_have_only_reviewed_excursions(self):
        seen = set()
        for name, _, data, measured in audit.audit():
            old = np.array(data["bounds"]["rest"])
            box = np.maximum(measured[1], audit.MIN_BOX)
            axes = {a for a, err in zip("xyz", np.abs(box / old - 1)) if err > .25}
            if axes:
                self.assertTrue(audit.reviewed(name, old, measured, axes, .25), name)
                seen.add(name)
        self.assertEqual(seen, set(audit.REVIEWS))


if __name__ == "__main__":
    unittest.main()
