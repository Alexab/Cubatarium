import json
import tempfile
import unittest
from pathlib import Path

import engine_natural_worn_reference as oracle


ROOT = Path(__file__).resolve().parents[1]


class NaturalWornSourceTest(unittest.TestCase):
    def fixture(self):
        return {"schema": oracle.SCHEMA, "worn_asset_sha256": oracle.SOURCE_HASHES,
                "worn_definition": str(ROOT / "content/items/leather_head.json"),
                "worn_definition_sha256": oracle.DEFINITION_HASH,
                "worn_asset_root": str(ROOT / "models/items/leather_head")}

    def test_exact_genuine_two_materials(self):
        geometry, section, wear, node, atlas = oracle.source_asset(self.fixture(), ROOT)
        self.assertEqual([len(part[3]) for part in geometry], [240, 168])
        self.assertEqual([part[4]["id"] for part in geometry], [0, 1])
        self.assertEqual(section["bones"], ["hat"])
        self.assertEqual(wear["model"], "model.gltf")
        self.assertNotEqual(node, [0, 0, 0])
        self.assertEqual(atlas[:2], (512, 512))

    def test_wrong_slot_definition_even_with_self_reported_digest(self):
        fixture = self.fixture()
        changed = json.loads(Path(fixture["worn_definition"]).read_text())
        changed["armor"]["slots"] = ["chest"]
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "leather_head.json"
            path.write_text(json.dumps(changed), encoding="utf-8")
            fixture.update(worn_definition=str(path), worn_definition_sha256=oracle.sha256(path.read_bytes()))
            with self.assertRaisesRegex(ValueError, "genuine head armor definition changed"):
                oracle.source_asset(fixture, ROOT)

    def test_hat_fit_transforms_authored_center_independent_of_mvp(self):
        _, section, wear, _, _ = oracle.source_asset(self.fixture(), ROOT)
        worn = {"hat_low": [-1, 0, -1], "hat_high": [1, 2, 1],
                "hat_world": oracle.translate(3, 4, 5), "request_mvp": [0.] * 16}
        result = oracle.reconstruct_model(worn, section, wear)
        center = [(a + b) / 2 for a, b in zip(section["low"], section["high"], strict=True)]
        projected = oracle.transform(result, (*center, 1), 3)
        for value, expected in zip(projected, (3, 5.76, 5), strict=True):
            self.assertAlmostEqual(value, expected)

    def test_shader_uses_linear_texels_before_blending(self):
        atlas = (2, 1, bytes((0, 0, 0, 255, 192, 128, 64, 255)))
        expected = [oracle.srgb_decode(x / 255) * .5 for x in (192, 128, 64)]
        self.assertEqual(oracle.linear_texel(atlas, (.5, .5)), expected)
        self.assertEqual(oracle.linear_texel(atlas, (-1, .5)), [0., 0., 0.])

    def test_level_zero_refuses_minification(self):
        vertices = ((0., 0.), (8., 0.), (0., 8.))
        coords = ((0., 0.), (1., 0.), (0., 1.))
        triangle = tuple((*p, 0., 1., uv) for p, uv in zip(vertices, coords, strict=True))
        row = oracle.Fragment(.5, .25, 0, 0, triangle, (.5, .25, .25))
        self.assertTrue(oracle.level_zero_magnifies((2, 2), row, (2, 2)))
        self.assertFalse(oracle.level_zero_magnifies((2, 2), row, (512, 512)))
        self.assertFalse(oracle.level_zero_magnifies((4, 4), row, (2, 2)))

    def test_wrong_slot_rejected_before_field_or_pixels(self):
        audit = {"worn_range": [21, 22], "actor_range": [0, 22],
                 "worn": {"queue_index": 21, "item_id": oracle.ITEM, "armor_slot": 1,
                          "admissions": 1, "flushes": 1, "draw_count": 2,
                          "own_sample_position_present": False}}
        with self.assertRaisesRegex(ValueError, "head armor slot lacks"):
            oracle.qualified_worn({}, audit, {}, (), {}, {}, ())


if __name__ == "__main__":
    unittest.main()
