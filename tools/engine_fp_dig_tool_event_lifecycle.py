"""Independent source pose and timer checks for the authored FP dig_tool event."""

import argparse
import hashlib
import json
import math
from pathlib import Path

from engine_modern_fp_tool_occlusion import (
    ARM_GEOMETRY, ARM_REL, ARM_SHA, EXTENT, FP_MVP_TOLERANCE, ROOT, TOOL_DEF_SHA,
    arm_source, euler, mat_close, product, read_pinned, rotate, scale, translate, view_projection,
)
from engine_modern_fp_tool_reference import ITEM, authored_asset, numbers, require, transform


MOTION_TOLERANCE = 32 * 2**-23
FIXTURE_SHA = "59adc48baee6c3330cef9a55f4c47d90cd2141788e4d4b8447bab01b6660f42e"
# The portable receipt pins exactly the same assets but resolves their root
# relative to the receipt. Historical absolute-root captures keep their own pin.
PORTABLE_FIXTURE_SHA = "84c82d53bbfe7025230abcd84d917783c28fc3ffe470392e3b9f386bdf9562b9"
PRESET_SHA = "113c0b3cca767a65376b5c8babb0ee1066cf9a427c9281d3f6a4a04e0f8a27e4"
SPECIES_SHA = "940daef0f3f6227beae241d7ba3456be49f69489368a25cb8bcf00d62d8848e0"
SKIN_SHA = "f9a5f5ac913848f162c6b28386b5ccb4bd9ebfc9b15ce18fa55fab256d5b0f9d"
PRESET = "dig_tool"
FRAME_STEPS = (
    ("baseline", 0.0, 0.0, -1.0, -1.0, -1),
    ("active-quarter", .07, .07, .25, 0.0, 0),
    ("active-half", .07, .14, .5, 0.0, 0),
    ("active-three-quarters", .07, .21, .75, 0.0, 0),
    ("first-post-expiry", .08, .29, -1.0, 0.0, -1),
)
RETIREMENT = ((.39, .35), (.49, .7), (.59, -1))


def magnitude_error(value, expected, label):
    require(type(value) in (float, int) and math.isfinite(value)
            and abs(value - expected) <= MOTION_TOLERANCE, f"{label} differs from fixed source clock")


def verify_input(value, dt):
    require(set(value) == {"dt", "yaw", "pitch", "speed"}
            and [value[name] for name in ("yaw", "pitch", "speed")] == [90, -12, 0],
            "public Update inputs differ from the fixed action sequence")
    magnitude_error(value["dt"], dt, "Update dt")


def bob_at(elapsed):
    phase = 1.5 * elapsed
    return phase, (.008 * math.sin(phase), .006 * math.sin(2 * phase))


def verify_motion(motion, preset, elapsed, dt, phase, dig, button):
    require(motion["active_item"] == ITEM and motion["preset_id"] == ("" if elapsed == 0 else PRESET)
            and motion["have_last_angles"] is True and motion["last_angles"] == [90, -12]
            and motion["hold_at_end"] is False and motion["holding"] is False
            and type(motion["dig_button"]) is int and motion["dig_button"] == button,
            "observed scheduler owner or branch flags mismatch")
    bob_phase, bob = bob_at(elapsed)
    for key, expected in (("animation", phase), ("dig", dig), ("bob_phase", bob_phase),
                          ("frame_dt", dt), ("duration", preset["duration"])):
        magnitude_error(motion[key], expected, key)
    for key, expected in (("bob", bob), ("wield_offset", (.12, -.08))):
        for actual, source in zip(numbers(motion[key], 2, key), expected, strict=True):
            magnitude_error(actual, source, key)
    snapshot = motion["snapshot"]
    if phase < 0:
        require(snapshot is None, "idle or expired row still has an authored preset snapshot")
        return
    require(isinstance(snapshot, dict) and snapshot["id"] == PRESET and snapshot["easing"] == 1
            and snapshot["hold_at_end"] is False, "actual dig_tool sin_pi snapshot is missing")
    magnitude_error(snapshot["duration"], preset["duration"], "snapshot duration")
    require(set(snapshot["arm"]) == set(preset["arm"]), "authored snapshot keys differ")
    for key, expected in preset["arm"].items():
        for a, b in zip(numbers(snapshot["arm"][key], 2, key), expected, strict=True):
            magnitude_error(a, b, f"snapshot {key}")


def hand_profile(root, socket, presentation):
    translated = product(translate(*presentation["fp_hand_offset"]), root)
    palm = transform(translated, (*socket, 1), 3)
    return product(translate(*palm), euler(presentation.get("fp_arm_euler_deg", (0, 0, 0))),
                   translate(*(-x for x in palm)), translated)


def expected_pose(raw_arm, definition, gltf, geometry, preset, elapsed, phase, fallback):
    _, (bob_x, bob_y) = bob_at(elapsed)
    keys = preset["arm"]
    eased = math.sin(math.pi * phase) if phase >= 0 else 0.0

    def key(name):
        start, end = keys[name]
        return start + (end - start) * eased if phase >= 0 else 0.0

    vp = view_projection(*EXTENT)
    presentation = gltf["extras"]["presentation"]
    right_socket, right_cubes = arm_source(raw_arm, "right")
    _, left_cubes = arm_source(raw_arm, "left")
    z = -.3 + (.025 if fallback else key("tz"))
    right = product(translate(.52 + bob_x + key("tx"), -.86 + bob_y + key("ty"), z),
                    rotate("x", 88), rotate("y", 6),
                    rotate("y", key("ry_deg")), rotate("x", key("rx_deg")))
    right = hand_profile(right, right_socket, presentation)
    left = product(translate(-.52 - bob_x, -.86 + bob_y, -.3),
                   rotate("x", 88), rotate("y", -6))
    arms = [(hand, bone, ordinal, product(vp, root, local))
            for hand, root, cubes in (("right", right, right_cubes), ("left", left, left_cubes))
            for bone, ordinal, local in cubes]

    vertices = [p for primitive in geometry for p in primitive[0]]
    extent = max(max(p[i] for p in vertices) - min(p[i] for p in vertices) for i in range(3))
    visual = definition["visual"]
    fitted = .95 / extent * .85 * visual["wield_scale"] * visual["presentations"]["fp_scale"] * presentation["fp_scale"]
    model = product(right, translate(*right_socket), rotate("x", 28), rotate("x", -90),
                    euler(presentation["fp_euler_deg"]), scale(fitted, fitted, fitted),
                    translate(*(-x for x in presentation["right_grip"])))
    return arms, model, product(vp, model)


def verify_issues(frame, model_path, arm_path, geometry, poses):
    require(frame["actor"] == 41 and frame["world_generation"] == 13
            and frame["item_instance"] == 301 and frame["tool_matching_requests"] == 1
            and frame["actual_fp_item_count"] == 1 and frame["legacy_item_count"] == 0
            and frame["actual_tool"] == {"id": ITEM, "hand": "right", "visible_primitives": 5}
            and frame["gl_error"] == 0 and Path(frame["tool_model"]).resolve() == model_path,
            "actual equipped tool issue or runtime asset identity mismatch")
    asset = frame["arm_asset"]
    actual_arm = (Path(asset["source_directory"]) / asset["source_file"]).resolve()
    require(asset["species"] == "human" and asset["backend"] == "bone_skeleton"
            and asset["appearance"] == "male/short/chestnut" and asset["geometry"] == ARM_GEOMETRY
            and asset["has_source"] is True and type(asset["skin_texture"]) is int and asset["skin_texture"] > 0
            and actual_arm == arm_path, "actual authored arm asset or backend mismatch")
    arms, model, mvp = poses
    require(len(frame["arms"]) == len(arms) == 6, "requires six actual authored arm cube issues")
    require(len(frame["tools"]) == len(geometry) == 5, "requires five actual modern tool primitive issues")
    matrix_errors = []
    for issue, (hand, bone, cube, expected) in zip(frame["arms"], arms, strict=True):
        require((issue["hand"], issue["bone"], issue["cube"]) == (hand, bone, cube)
                and issue["indices"] == 36 and issue["mesh_hash"] > 0 and issue["program"] > 0
                and issue["mvp_location"] >= 0 and issue["texture"] == asset["skin_texture"],
                "actual bound arm source cube identity mismatch")
        matrix_errors.append(mat_close(issue["bound_mvp"], expected, f"{hand} {bone} bound MVP"))
    for i, (issue, (_, _, indices, material)) in enumerate(zip(frame["tools"], geometry, strict=True)):
        require(issue["primitive"] == i and issue["node"] == 0 and issue["material"] == material["id"]
                and issue["indices"] == len(indices) and issue["program"] > 0 and issue["texture"] > 0
                and issue["uniforms_present"] is True, "actual bound tool primitive source identity mismatch")
        matrix_errors.extend((mat_close(issue["model"], model, f"tool[{i}] bound model"),
                              mat_close(issue["mvp"], mvp, f"tool[{i}] bound MVP")))
    return max(matrix_errors)


def verify_applied_branch(actual, phase, dig):
    require(actual["has_animation"] is (phase >= 0)
            and all(actual[key] is False for key in ("use_held", "offhand_active", "authored_bow"))
            and all(actual[key] == 0 for key in ("carry_hands", "use_phase", "throw_charge", "bow_charge", "bow_weight")),
            "actual draw chose another animation branch")
    magnitude_error(actual["animation"], phase, "draw animation")
    magnitude_error(actual["dig"], dig, "draw fallback")


def verify_event(report, sealed_fixture):
    require(report["schema"] == "fp-dig-tool-event-lifecycle-driver.v1" and report["status"] == "PASS",
            "actual standalone dig event driver did not pass")
    require(report["standalone_gameplay_dispatch"] == "DIRECT_RENDERER_API"
            and isinstance(report["driver"], str) and bool(report["driver"])
            and isinstance(report["version"], str) and "Core Profile" in report["version"],
            "actual scoped Core renderer fixture is required")
    require(report["render_inputs"] == {"extent": list(EXTENT), "actor": 41, "world_generation": 13,
            "item_instance": 301, "item_id": ITEM, "hand": "right", "offhand": False,
            "carry_hands": 0, "use_phase": 0, "bow_charge": 0}, "fixed held-item invocation changed")
    require(type(report["motion_observer_inline_bytes"]) is int and report["motion_observer_inline_bytes"] > 0,
            "missing motion observer layout")
    assets = report["assets"]
    require(Path(assets["fixture"]).resolve() == sealed_fixture.resolve(), "unregistered sealed item asset fixture")
    fixture_bytes = sealed_fixture.read_bytes()
    require(hashlib.sha256(fixture_bytes).hexdigest() in (FIXTURE_SHA, PORTABLE_FIXTURE_SHA),
            "source SHA-256 mismatch: unregistered dig tool fixture")
    fixture = json.loads(fixture_bytes)
    asset_root = (sealed_fixture.parent / fixture["asset_root"]).resolve()
    geometry = authored_asset(asset_root, fixture["asset_sha256"])
    model_path = asset_root / "model.gltf"
    gltf = json.loads(model_path.read_bytes())
    item = ROOT / "content/items/wood_pickaxe.json"
    preset_path = ROOT / "content/item_visual_presets.json"
    human = ROOT / "models/creatures/human/creature.json"
    skin = ROOT / "models/creatures/human/textures/appearance_male_chestnut.png"
    for field, path in (("item_definition", item), ("preset", preset_path),
                        ("species_definition", human), ("skin_source", skin)):
        require(Path(assets[field]).resolve() == path, f"wrong observed source {field}")
    definition = json.loads(read_pinned(item, TOOL_DEF_SHA))
    require(json.loads(Path(assets["staged_item_definition"]).read_bytes()) ==
            dict(definition, model=model_path.as_posix()), "staged tool definition changed beyond model path")
    require(definition["visual"]["swing"]["dig"] == PRESET, "stock tool does not select dig_tool")
    read_pinned(human, SPECIES_SHA)
    require(read_pinned(skin, SKIN_SHA) == read_pinned(Path(assets["staged_skin"]), SKIN_SHA),
            "staged authored human skin changed")
    arm_path = ROOT / ARM_REL
    raw_arm = json.loads(read_pinned(arm_path, ARM_SHA))
    preset = json.loads(read_pinned(preset_path, PRESET_SHA))[PRESET]
    require(preset["easing"] == "sin_pi" and preset["duration"] == .28
            and set(preset["arm"]) == {"tx", "ty", "tz", "rx_deg", "ry_deg"}, "unexpected authored motion preset")

    frames = report["frames"]
    require(len(frames) == len(FRAME_STEPS), "expected five actual pose frames")
    results = []
    for index, (frame, step) in enumerate(zip(frames, FRAME_STEPS, strict=True)):
        label, dt, elapsed, phase, dig, button = step
        require(frame["phase"] == label and frame["ordinal"] == index, "stale or out-of-order pose frame")
        verify_input(frame["input"], dt)
        if phase >= 0:
            phase = elapsed / preset["duration"]
        verify_motion(frame["motion"], preset, elapsed, dt, phase, dig, button)
        verify_applied_branch(frame["applied_branch"], phase, dig)
        poses = expected_pose(raw_arm, definition, gltf, geometry, preset, elapsed, phase, label == "first-post-expiry")
        error = verify_issues(frame, model_path, arm_path, geometry, poses)
        results.append({"ordinal": index, "phase": label, "arm_issues": len(frame["arms"]),
                        "tool_issues": len(frame["tools"]), "max_matrix_error": error})
    duplicate = report["duplicate_dig"]
    require(duplicate["after_ordinal"] == 2 and duplicate["before"] == duplicate["after"] == frames[2]["motion"],
            "duplicate dig unexpectedly changed the active motion owner")
    retired = report["retirement"]
    require(len(retired) == len(RETIREMENT), "expected three actual timer retirement rows")
    for index, (row, (elapsed, dig)) in enumerate(zip(retired, RETIREMENT, strict=True)):
        require(row["ordinal"] == index, "out-of-order timer retirement row")
        verify_input(row["input"], .1)
        verify_motion(row["motion"], preset, elapsed, .1, -1, dig, -1)
    return {
        "passed": True, "rows": results, "duplicate_ignored": True,
        "first_post_expiry_fallback": {"dig": 0, "fixed_z_addition": .025},
        "retirement_dig_clock": [row["motion"]["dig"] for row in retired],
        "both_clocks_retired": True, "motion_tolerance": MOTION_TOLERANCE,
        "matrix_tolerance": FP_MVP_TOLERANCE,
        "motion_observer_inline_bytes": report["motion_observer_inline_bytes"],
        "scope": "Standalone actual right-hand authored dig_tool pose and lifecycle. Live gameplay input, other poses and RGB remain separate.",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", required=True, type=Path)
    parser.add_argument("--fixture", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        raw = args.report.read_bytes()
        result = verify_event(json.loads(raw.decode("utf-8-sig")), args.fixture)
        result["report_sha256"] = hashlib.sha256(raw).hexdigest()
    except (ValueError, KeyError, TypeError, OverflowError, IndexError, OSError) as error:
        result = {"passed": False, "error": str(error)}
    result["schema"] = "fp-dig-tool-event-lifecycle-reference.v1"
    with args.output.open("x", encoding="utf-8") as output:
        output.write(json.dumps(result, indent=2) + "\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
