import copy
import hashlib
import json
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch

import engine_fp_dig_tool_event_lifecycle as event
from engine_modern_fp_tool_occlusion import source_pose
from engine_modern_fp_tool_reference import ASSETS, TEXEL
from test_engine_legacy_fp_reference import constant_png


class FpDigToolEventTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        root = Path(temp.name)
        asset = root / "tool"
        (asset / "textures").mkdir(parents=True)
        for name in ASSETS[:2]:
            shutil.copyfile(event.ROOT / "models/items" / event.ITEM / name, asset / name)
        (asset / ASSETS[2]).write_bytes(constant_png(2, 2, TEXEL))
        hashes = {name: hashlib.sha256((asset / name).read_bytes()).hexdigest() for name in ASSETS}
        cls.fixture = root / "fixture.json"
        raw_fixture = json.dumps({"schema": "modern-fp-tool-reference-fixture.v1", "item": event.ITEM,
                                  "asset_root": asset.as_posix(), "asset_sha256": hashes}).encode()
        cls.fixture.write_bytes(raw_fixture)
        cls.fixture_hash = hashlib.sha256(raw_fixture).hexdigest()
        cls.geometry = event.authored_asset(asset, hashes)
        cls.model = asset / "model.gltf"
        cls.gltf = json.loads(cls.model.read_bytes())
        cls.arm = event.ROOT / event.ARM_REL
        cls.raw_arm = json.loads(cls.arm.read_bytes())
        preset = event.ROOT / "content/item_visual_presets.json"
        cls.preset = json.loads(preset.read_bytes())[event.PRESET]
        stock = event.ROOT / "content/items/wood_pickaxe.json"
        cls.definition = json.loads(stock.read_bytes())
        staged = root / "wood_pickaxe.json"
        staged.write_text(json.dumps(dict(cls.definition, model=cls.model.as_posix())), encoding="utf-8")
        species = event.ROOT / "models/creatures/human/creature.json"
        skin = species.parent / "textures/appearance_male_chestnut.png"
        staged_skin = root / skin.name
        shutil.copyfile(skin, staged_skin)
        cls.report = {
            "schema": "fp-dig-tool-event-lifecycle-driver.v1", "status": "PASS",
            "standalone_gameplay_dispatch": "DIRECT_RENDERER_API", "driver": "test renderer",
            "version": "3.3 Core Profile", "motion_observer_inline_bytes": 96,
            "render_inputs": {"extent": list(event.EXTENT), "actor": 41, "world_generation": 13,
                              "item_instance": 301, "item_id": event.ITEM, "hand": "right",
                              "offhand": False, "carry_hands": 0, "use_phase": 0, "bow_charge": 0},
            "assets": {"fixture": str(cls.fixture), "item_definition": str(stock),
                       "preset": str(preset), "species_definition": str(species),
                       "skin_source": str(skin), "staged_item_definition": str(staged), "staged_skin": str(staged_skin)},
            "frames": [cls.frame(i, *step) for i, step in enumerate(event.FRAME_STEPS)],
            "retirement": [{"ordinal": i, "input": cls.inputs(.1), "motion": cls.motion(elapsed, .1, -1, dig, -1)}
                           for i, (elapsed, dig) in enumerate(event.RETIREMENT)],
        }
        at_half = cls.report["frames"][2]["motion"]
        cls.report["duplicate_dig"] = {"after_ordinal": 2, "before": copy.deepcopy(at_half),
                                       "after": copy.deepcopy(at_half)}

    @staticmethod
    def inputs(dt):
        return {"dt": dt, "yaw": 90, "pitch": -12, "speed": 0}

    @classmethod
    def motion(cls, elapsed, dt, phase, dig, button):
        bob_phase, bob = event.bob_at(elapsed)
        return {"active_item": event.ITEM, "preset_id": event.PRESET if elapsed else "",
                "animation": phase, "dig": dig, "duration": .28, "dig_button": button,
                "frame_dt": dt, "bob_phase": bob_phase, "bob": list(bob), "wield_offset": [.12, -.08],
                "last_angles": [90, -12], "have_last_angles": True, "holding": False, "hold_at_end": False,
                "snapshot": {"id": event.PRESET, "easing": 1, "hold_at_end": False, "duration": .28,
                             "arm": copy.deepcopy(cls.preset["arm"])} if phase >= 0 else None}

    @classmethod
    def pose(cls, elapsed, phase, fallback=False):
        return event.expected_pose(cls.raw_arm, cls.definition, cls.gltf, cls.geometry,
                                   cls.preset, elapsed, phase, fallback)

    @classmethod
    def frame(cls, i, label, dt, elapsed, phase, dig, button):
        arms, model, mvp = cls.pose(elapsed, phase, label == "first-post-expiry")
        return {"ordinal": i, "phase": label, "input": cls.inputs(dt),
                "motion": cls.motion(elapsed, dt, phase, dig, button), "actor": 41,
                "world_generation": 13, "item_instance": 301, "tool_model": str(cls.model),
                "actual_fp_item_count": 1, "legacy_item_count": 0, "tool_matching_requests": 1, "gl_error": 0,
                "actual_tool": {"id": event.ITEM, "hand": "right", "visible_primitives": 5},
                "applied_branch": {"animation": phase, "dig": dig, "has_animation": phase >= 0,
                                   "use_held": False, "offhand_active": False, "authored_bow": False,
                                   "carry_hands": 0, "use_phase": 0, "throw_charge": 0,
                                   "bow_charge": 0, "bow_weight": 0},
                "arm_asset": {"species": "human", "source_directory": str(cls.arm.parent),
                              "source_file": cls.arm.name, "geometry": event.ARM_GEOMETRY,
                              "backend": "bone_skeleton", "appearance": "male/short/chestnut",
                              "has_source": True, "skin_texture": 3},
                "arms": [{"hand": hand, "bone": bone, "cube": cube, "indices": 36, "mesh_hash": n + 1,
                          "program": 2, "texture": 3, "mvp_location": 4, "bound_mvp": list(matrix)}
                         for n, (hand, bone, cube, matrix) in enumerate(arms)],
                "tools": [{"primitive": n, "node": 0, "material": material["id"], "indices": len(indices),
                           "program": 8, "texture": 9, "uniforms_present": True,
                           "model": list(model), "mvp": list(mvp)}
                          for n, (_, _, indices, material) in enumerate(cls.geometry)]}

    def verify(self, report=None):
        with patch.object(event, "FIXTURE_SHA", self.fixture_hash):
            return event.verify_event(self.report if report is None else report, self.fixture)

    def reject(self, change, message):
        changed = copy.deepcopy(self.report)
        change(changed)
        with self.assertRaisesRegex(ValueError, message):
            self.verify(changed)

    def test_five_poses_and_three_timer_rows(self):
        result = self.verify()
        self.assertTrue(result["duplicate_ignored"] and result["both_clocks_retired"])
        self.assertEqual(result["retirement_dig_clock"], [.35, .7, -1])
        self.assertEqual([(r["arm_issues"], r["tool_issues"]) for r in result["rows"]], [(6, 5)] * 5)

    def test_neutral_agrees_with_earlier_independent_idle_branch(self):
        pose = source_pose(self.raw_arm, self.definition, self.gltf, self.geometry, {
            "use_held": False, "offhand_active": False, "authored_bow": False,
            "carry_hands": 0, "use_phase": 0, "bow_charge": 0, "bow_weight": 0, "throw_charge": 0,
            "dig": -1, "has_animation": False, "animation": -1, "wield_offset": [.12, -.08],
            "bob_phase": 0, "bob": [0, 0]}, *event.EXTENT)
        ours = self.pose(0, -1)
        for actual, old in zip(ours[0], pose[0], strict=True):
            self.assertEqual(actual[:3], old[:3])
            event.mat_close(actual[3], old[3], "idle arm")
        event.mat_close(ours[1], pose[1], "idle tool")

    def test_half_pose_and_first_post_expiry_branches_are_distinct(self):
        idle = self.pose(.14, -1)
        half = self.pose(.14, .5)
        self.assertEqual(half[0][3:], idle[0][3:])
        self.assertNotEqual(half[1][:12], idle[1][:12])
        neutral = self.pose(.29, -1)
        fallback = self.pose(.29, -1, True)
        self.assertEqual(fallback[0][3:], neutral[0][3:])
        for wanted_index in range(15):
            self.assertAlmostEqual(fallback[1][wanted_index] - neutral[1][wanted_index],
                                   .025 if wanted_index == 14 else 0)

    def test_duplicate_restart_and_wrong_next_phase_rejected(self):
        self.reject(lambda r: r["duplicate_dig"]["after"].update(animation=0), "duplicate")
        self.reject(lambda r: r["frames"][3]["motion"].update(animation=.25), "animation")

    def test_wrong_source_preset_rejected(self):
        self.reject(lambda r: r["frames"][1]["motion"]["snapshot"]["arm"].update(rx_deg=[0, -21]),
                    "snapshot rx_deg")

    def test_stale_frame_and_wrong_equipped_instance_rejected(self):
        self.reject(lambda r: r["frames"][2].update(ordinal=1), "out-of-order")
        self.reject(lambda r: r["frames"][2].update(item_instance=300), "runtime asset identity")

    def test_foreground_draw_must_use_expected_action_branch(self):
        self.reject(lambda r: r["frames"][2]["applied_branch"].update(authored_bow=True), "animation branch")
        self.reject(lambda r: r["frames"][4]["applied_branch"].update(dig=-1), "draw fallback")

    def test_missing_or_wrong_bound_draws_rejected(self):
        self.reject(lambda r: r["frames"][1]["arms"].pop(), "six actual")
        self.reject(lambda r: r["frames"][1]["tools"].pop(), "five actual")
        self.reject(lambda r: r["frames"][1]["arms"][1].update(cube=2), "arm source cube")
        self.reject(lambda r: r["frames"][2]["tools"][2]["model"].__setitem__(12, 0), "bound model")

    def test_post_expiry_idle_pose_and_missing_retirement_rejected(self):
        idle = self.pose(.29, -1)[2]
        self.reject(lambda r: r["frames"][4]["tools"][0].update(mvp=list(idle)), "bound MVP")
        self.reject(lambda r: r["retirement"].pop(), "three actual timer")
        self.reject(lambda r: r["retirement"][-1]["motion"].update(dig=.70), "dig")


if __name__ == "__main__":
    unittest.main()
