import json
import tempfile
import unittest
from pathlib import Path

import engine_natural_worn_reference as oracle
from engine_natural_worn_mip_interval import SCALE, box_rgb, compare_mips, decoded_interval, observed_transitions, pyramid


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

    def test_implicit_quad_distinguishes_magnification_and_minification(self):
        vertices = ((0., 0.), (8., 0.), (0., 8.))
        coords = ((0., 0.), (1., 0.), (0., 1.))
        triangle = tuple((*p, 0., 1., uv) for p, uv in zip(vertices, coords, strict=True))
        row = oracle.Fragment(.5, .25, 0, 0, triangle, (.5, .25, .25))
        self.assertEqual(oracle.implicit_lod((2, 2), row, (2, 2), 1), (0, 0, 0))
        self.assertEqual(oracle.implicit_lod((2, 2), row, (512, 512), 9), (6, 6, 6.5))
        self.assertIsNone(oracle.implicit_lod((4, 4), row, (2, 2), 1))

    def test_srgb_mip_generation_and_trilinear_in_linear_light(self):
        coarse = (2, 2, bytes((0, 0, 0, 0, 255, 255, 255, 255) * 2))
        chain = oracle.srgba8_mip_chain(coarse)
        self.assertEqual(chain[1], (1, 1, bytes((188, 188, 188, 128))))
        expected = oracle.srgb_decode(188 / 255) * .5
        self.assertEqual(oracle.trilinear_texel(chain, (.25, .25), .5), [expected] * 3)

    def test_atlas_readback_rejects_wrong_owner_and_marks_changed_mip_footprint(self):
        clear = {"codes": [], "truncated": False}
        state = {"active_texture": 33984, "texture_2d": 3, "pixel_pack_buffer": 2, "pack_alignment": 4,
                 "pack_row_length": 0, "pack_skip_rows": 0, "pack_skip_pixels": 0, "pack_swap_bytes": 0,
                 "pack_image_height": 0, "pack_skip_images": 0, "pack_lsb_first": 0}
        identity = {key: n + 1 for n, key in enumerate(oracle.IDS)}
        chain = [(size, size, bytes((192, 128, 64, 255)) * (size * size))
                 for size in (512 >> i for i in range(10))]
        offset = 0
        levels = []
        for i, (width, height, data) in enumerate(chain):
            levels.append({"level": i, "width": width, "height": height, "bytes": len(data),
                           "internal_format": 0x8C43, "offset": offset, "errors": clear})
            offset += len(data)
        record = {**identity, "schema": "natural-worn-atlas-readback.v1", "file": oracle.MIP_FILE,
                  "format": "concatenated-rgba8-texrow-zero-first", "accepted": True, "texture": 8,
                  "state_restored": True, "before": state, "after": state.copy(), "bytes": offset,
                  "levels_read": 10, "levels": levels,
                  "lod": {"min": -1000, "max": 1000, "bias": 0, "base_level": 0, "max_level": 1000,
                          "anisotropy": 1, "srgb_decode": 0x8A49},
                  "errors": {key: clear for key in ("prior", "snapshot", "setup", "profile", "restore", "post_snapshot")}}
        audit = {**identity, "worn": {"primitives": [{"texture": 7}], "atlas_readback": record,
                                      "texture_profile": {"max_level": 1000}}}
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            with self.assertRaisesRegex(ValueError, "different texture identity"):
                oracle.verify_atlas_readback(audit, root, chain, [])
            record["texture"] = 7
            payload = bytearray().join(row[2] for row in chain)
            output = root / oracle.MIP_FILE
            output.write_bytes(payload)
            vertex = (0., 0., 0., 1., (.5, .5))
            row = oracle.Fragment(.5, .25, 0, 0, (vertex,) * 3, (.25, .25, .5))
            selection = [((20, 20), row, (1., 1., 1.), [0, 0, 0, 255])]
            positive = oracle.verify_atlas_readback(audit, root, chain, selection)
            self.assertTrue(positive["selected_rgb_footprints_exact"])
            self.assertTrue(positive["all_levels_exact"])
            touched = next(oracle.linear_taps(chain[1][:2], (.5, .5)))[0]
            payload[levels[1]["offset"] + touched] ^= 1
            output.write_bytes(payload)
            result = oracle.verify_atlas_readback(audit, root, chain, selection)
            self.assertEqual(result["scope_status"], "OPEN_DRIVER_MIP_VARIATION")
            self.assertEqual(result["levels"][1]["different_bytes"], 1)
            record["after"]["pixel_pack_buffer"] = 9
            with self.assertRaisesRegex(ValueError, "state did not restore exactly"):
                oracle.verify_atlas_readback(audit, root, chain, selection)

    def test_wrong_slot_rejected_before_field_or_pixels(self):
        audit = {"worn_range": [21, 22], "actor_range": [0, 22],
                 "worn": {"queue_index": 21, "item_id": oracle.ITEM, "armor_slot": 1,
                          "admissions": 1, "flushes": 1, "draw_count": 2,
                          "own_sample_position_present": False}}
        with self.assertRaisesRegex(ValueError, "head armor slot lacks"):
            oracle.qualified_worn({}, audit, {}, (), {}, {}, ())

    def test_srgb_bounds_preserve_exact_constant_texels(self):
        self.assertEqual(decoded_interval(0), (0, 0))
        self.assertEqual(decoded_interval(255), (SCALE, SCALE))
        for code in (8, 16, 87, 123, 188, 255):
            self.assertEqual(box_rgb((code,) * 4), (code, code))
        self.assertEqual(box_rgb((1, 3, 5, 7)), (4, 4))
        self.assertEqual(box_rgb((0, 0, 255, 255)), (187, 188))

    def test_outer_intervals_and_local_family_detect_different_faults(self):
        atlas = (4, 4, bytes((0, 0, 0, 0, 255, 255, 255, 255) * 8))
        bounds = pyramid(atlas)
        self.assertEqual(bounds[1][2], bytes((187, 187, 187, 127) * 4))
        self.assertEqual(bounds[1][3], bytes((188, 188, 188, 128) * 4))
        consistent = (atlas[2], bounds[1][2], bounds[2][2])
        self.assertTrue(all(not (row["below"] or row["above"])
                            for row in observed_transitions(bounds, consistent)))
        inconsistent = (*consistent[:2], bounds[2][3])
        self.assertTrue(all(not (row["below"] or row["above"])
                            for row in compare_mips(bounds, b"".join(inconsistent))))
        self.assertEqual(observed_transitions(bounds, inconsistent)[1]["above"], 4)
        impossible = (*consistent[:2], bytes((189, 187, 187, 127)))
        self.assertEqual(compare_mips(bounds, b"".join(impossible))[-1]["above"], 1)

    def test_rgb_must_match_both_endpoints_and_exact_alpha(self):
        lower, upper = [20, 10, 3, 255], [23, 10, 3, 255]
        self.assertTrue(oracle.rgb_interval_within_limit([21, 12, 1, 255], lower, upper))
        self.assertTrue(oracle.rgb_interval_within_limit([22, 8, 5, 255], lower, upper))
        self.assertFalse(oracle.rgb_interval_within_limit([20, 10, 3, 255], lower, upper))
        self.assertFalse(oracle.rgb_interval_within_limit([23, 10, 3, 255], lower, upper))
        self.assertFalse(oracle.rgb_interval_within_limit([21, 10, 3, 254], lower, upper))


if __name__ == "__main__":
    unittest.main()
