import copy
import json
from pathlib import Path
import struct
import tempfile
import unittest

import engine_legacy_natural_worn_reference as oracle


ROOT = Path(__file__).resolve().parents[1]
MODEL = ROOT / oracle.MODEL
DEFINITION = ROOT / "content/items/leather_head.json"


class LegacyNaturalWornTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.definition_path = self.folder / "qa-definition.json"
        self.definition = {**json.loads(DEFINITION.read_bytes()), "id": oracle.ITEM, "model": oracle.MODEL}
        self.definition_path.write_text(json.dumps(self.definition), encoding="utf-8")
        self.fixture = {
            "schema": oracle.SCHEMA, "asset_root": str(MODEL.parent), "asset_sha256": oracle.ASSET_HASHES,
            "original_definition": str(DEFINITION), "original_definition_sha256": oracle.DEFINITION_HASH,
            "qa_definition": str(self.definition_path), "qa_definition_sha256": oracle.sha256(self.definition_path.read_bytes()),
            "runtime_model_path": str(MODEL), "runtime_texture_path": str(MODEL.parent / "textures/diffuse.png"),
        }

    def test_pinned_archive_four_actual_source_layouts(self):
        parts, atlas, runtime_model, runtime_atlas = oracle.source_asset(self.fixture, self.folder)
        self.assertEqual([len(part.positions) for part in parts], [24] * 4)
        self.assertEqual([len(part.indices) for part in parts], [36] * 4)
        self.assertEqual([part.texture_stem for part in parts], ["head", "edge", "accent", "binding"])
        self.assertEqual([part.mesh_hash for part in parts], [9849375707842245120, 2846789165180275520,
                                                             1331892392934957504, 3760437572491199232])
        self.assertEqual(atlas[:2], (64, 64))
        self.assertEqual(runtime_model, MODEL)
        self.assertEqual(runtime_atlas, MODEL.parent / "textures/diffuse.png")

    def test_qa_definition_cannot_self_pin_a_non_head_override(self):
        self.definition["armor"]["slots"] = ["chest"]
        self.definition_path.write_text(json.dumps(self.definition), encoding="utf-8")
        self.fixture["qa_definition_sha256"] = oracle.sha256(self.definition_path.read_bytes())
        with self.assertRaisesRegex(ValueError, "changes more than genuine head armor"):
            oracle.source_asset(self.fixture, self.folder)

    def test_encoded_level_zero_bilinear_and_opaque_filter(self):
        atlas = (2, 2, bytes([0, 12, 48, 255, 200, 12, 48, 255,
                             40, 52, 88, 255, 160, 52, 88, 0]))
        rgba, taps = oracle.sample_linear(atlas, (.5, .5))
        self.assertEqual(rgba, (100., 32., 68., 191.25))
        self.assertEqual(sum(tap["weight"] for tap in taps), 1)
        self.assertEqual([tap["rgba"][3] for tap in taps].count(0), 1)
        edge, taps = oracle.sample_linear(atlas, (-.25, .25))
        self.assertEqual(edge, (0, 12, 48, 255))
        self.assertTrue(all(tap["xy"][0] == 0 for tap in taps))
        self.assertEqual(oracle.source_rgba((99.75, 42.6, 3.4, 255.), .4), [40, 17, 1, 255])

    def audit(self):
        parts, _, _, _ = oracle.source_asset(self.fixture, self.folder)
        fit, low, high = oracle.default_fit(parts)
        camera = list(oracle.scale(1, 1, 1))
        world = list(oracle.translate(3, 4, 5))
        model = oracle.product(world, fit)
        ids = {key: number for number, key in enumerate(oracle.IDS, 1)}
        environment = {"day_night_factor": 0.25, "moon_night_factor": 0.5, "weather_sky_attenuation": 1.,
                       "precipitation_intensity": 0., "min_ambient": .2, "distance_fog": False,
                       "fog_color": [.1, .2, .3]}
        texture = {"observed": True, "framebuffer_srgb": False, "width": 64, "height": 64, "internal_format": 0x8058,
                   "red_bits": 8, "green_bits": 8, "blue_bits": 8, "alpha_bits": 8, "red_type": 0x8C17,
                   "min_filter": 0x2601, "mag_filter": 0x2601, "wrap_s": 0x812F, "wrap_t": 0x812F,
                   "base_level": 0, "sampler_binding": 0, "active_unit": 0, "max_level": 1000}
        eased = [0., 11 / 15]
        rows = []
        for attachment, _ in enumerate(oracle.ATTACHMENT_BONES):
            for primitive, part in enumerate(parts):
                rows.append({**ids, "attachment": attachment, "source_primitive": primitive, "queue_index": 1 + len(rows),
                             "mesh_hash": part.mesh_hash, "index_count": 36, "texture_stem": part.texture_stem,
                             "texture_profile": texture.copy(), "aliased_owner": True, "file_texture": True,
                             "texture": 7, "submitted_texture": 7, "program": 3, "issues": 1, "uniforms_present": True,
                             "depth_test": True, "depth_write": True, "depth_func": 0x0201, "face_cull": False,
                             "positions": [list(p) for p in part.positions], "uvs": [list(uv) for uv in part.uv],
                             "indices": list(part.indices), "submitted_mvp": list(model), "bound_mvp": list(model),
                             "stamped_sky_block": eased.copy(), "uniform_sky_block": eased.copy(), "uniform_lit_enabled": 1,
                             "uniform_tint": [1, 1, 1, 1], "uniform_fog_color": [.7, .8, 1.],
                             "uniform_fog_factor": 0, "uniform_fog_enabled": 0, "stamped_fog": 0,
                             "uniform_env_min_ambient": .2, "uniform_env_day_factor": .25,
                             "uniform_env_night_factor": .5, "uniform_env_sky_light_scale": 1})
        audit = {**ids, "actor_range": [0, 9], "worn_range": [1, 9], "environment": environment,
                 "legacy_worn": {"admissions": 1, "attachment_count": 2, "stamps": 8, "draw_count": 8, "default_wear": True,
                                 "queue_keys_qualified": True, "model_path": str(MODEL),
                                 "view_projection": camera, "source_low": list(low), "source_high": list(high),
                                 "fit": list(fit), "wear_local": camera.copy(),
                                 "attachments": [{"bone": name, "world": world.copy(), "model": list(model)}
                                                 for name in oracle.ATTACHMENT_BONES], "primitives": rows}}
        return audit, parts, camera, eased

    def test_default_fit_mvp_and_all_eight_actual_draws(self):
        audit, parts, camera, eased = self.audit()
        mvps = oracle.qualify_fit(audit, parts, camera, MODEL)
        result = oracle.qualify_draws(audit, parts, mvps, eased)
        self.assertEqual([r["attachment"] for r in result], ["hat"] * 4 + ["head"] * 4)
        self.assertEqual([r["source_primitive"] for r in result], [0, 1, 2, 3] * 2)
        self.assertEqual([r["queue_index"] for r in result], list(range(1, 9)))
        audit["legacy_worn"]["fit"][0] *= .8
        with self.assertRaisesRegex(ValueError, "uniform .55"):
            oracle.qualify_fit(audit, parts, camera, MODEL)

    def test_draw_scope_and_live_material_fail_closed(self):
        original, parts, camera, eased = self.audit()
        mvps = oracle.qualify_fit(original, parts, camera, MODEL)
        mutations = (
            ("omitted issue", lambda rows: rows.pop(), "expected eight actual indexed issues"),
            ("wrong source", lambda rows: rows[-1].update(source_primitive=0), "indexed source"),
            ("wrong file texture flag type", lambda rows: rows[4].update(file_texture=7), "indexed source"),
            ("wrong resolved texture owner", lambda rows: rows[4].update(texture=8), "indexed source"),
            ("wrong epoch", lambda rows: rows[5].update(world_epoch=9), "world_epoch mismatch"),
            ("wrong independent light", lambda rows: rows[6].update(uniform_sky_block=[1, 0]), "bound carrier light"),
            ("wrong disabled fog color", lambda rows: rows[7].update(
                uniform_fog_color=original["environment"]["fog_color"]), "default fog color"),
            ("wrong source UV", lambda rows: rows[7]["uvs"][0].__setitem__(0, .99), "vertex UV"),
            ("wrong mip filter", lambda rows: rows[5]["texture_profile"].update(min_filter=0x2703), "linear/clamp"),
        )
        for label, change, error in mutations:
            with self.subTest(label=label):
                audit = copy.deepcopy(original)
                change(audit["legacy_worn"]["primitives"])
                with self.assertRaisesRegex(ValueError, error):
                    oracle.qualify_draws(audit, parts, mvps, eased)

    def test_stale_frame_or_non_head_active_slot_rejected(self):
        ids = {key: number for number, key in enumerate((*oracle.IDS, "creature_generation"), 1)}
        audit = {**ids, "sample_requests": 1}
        frame = {**ids, "natural_legacy_worn": audit, "id": oracle.ITEM, "armor_id": oracle.ITEM, "armor_slot": 0,
                 "stage": "static", "subject": "item", "active_item": "", "matching_body": False,
                 "carry_hands": 0, "physical_bodies": 0}
        report = {"passed": True, "request": oracle.REQUEST, "frames": [frame]}
        self.assertEqual(oracle.verify_frame(report), (frame, audit))
        audit["streaming_frame_epoch"] += 1
        with self.assertRaisesRegex(ValueError, "streaming_frame_epoch mismatch"):
            oracle.verify_frame(report)
        audit["streaming_frame_epoch"] -= 1
        frame["armor_slot"] = 1
        with self.assertRaisesRegex(ValueError, "naturally fitted head armor"):
            oracle.verify_frame(report)

    def test_wearer_current_physical_field_rejects_stale_receipt(self):
        current = {"cell": [0, 4, 0], "physical": True, "ready": True, "state": 2,
                   "packed": 11 << 4, "field_incarnation": 3, "field_revision": 12}
        audit = {"body_origin": [0, 3, 0], "body_size": [.6, 2, .6], "body_center": [0, 4, 0],
                 "rounded_cell_solid": False, "sample": current.copy()}
        frame = {"positions": {"body_origin": audit["body_origin"]},
                 "carrier_field": {**current, "rounded_cell_solid": False, "body_size": audit["body_size"]}}
        self.assertEqual(oracle.certified_target(frame, audit), ([0, 4, 0], (0, 11), (0., 11 / 15)))
        audit["sample"]["field_revision"] -= 1
        with self.assertRaisesRegex(ValueError, "independent current capture sample"):
            oracle.certified_target(frame, audit)

    def test_blank_capture_and_separate_depth_witness_rejected(self):
        pixel = oracle.SOURCE_PROBES[0]
        expected = [32, 20, 11, 255]
        oracle.verify_rgba(pixel, expected, [30, 20, 12, 255])
        for wrong in ([0, 0, 0, 255], [32, 20, 11, 254]):
            with self.assertRaisesRegex(ValueError, "RGBA differs"):
                oracle.verify_rgba(pixel, expected, wrong)
        positive_hit = oracle.Hit(.75, .13, 2)
        self.assertEqual(oracle.check_world_depth(struct.pack("<f", .75), 1, (0, 0), positive_hit)["observed_depth"], .75)
        with self.assertRaisesRegex(ValueError, "D24 depth differs"):
            oracle.check_world_depth(struct.pack("<f", 1.), 1, (0, 0), positive_hit)


if __name__ == "__main__":
    unittest.main()
