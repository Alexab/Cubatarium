"""Verify a natural third-person inventory-held legacy carrier field and RGB."""

import argparse
import json
import math
from pathlib import Path
import zlib

from engine_legacy_fp_reference import (
    ASSET_FILES, clamp, decode_png_rgba, finite, int_in, projected_triangles,
    read_legacy_geometry, require, sha256,
)
from engine_legacy_loose_reference import (
    ORIGINAL_ASSET_SHA256, ORIGINAL_MESH_HASHES, RGB_TOLERANCE, close,
    reference_rgba, select_probe_pixels, sky_light_scale, vector,
)


ITEM = "raw_meat"
TEXEL = [192, 128, 64, 255]
EXTENT = (1600, 900)
REQUEST = {"ids": [ITEM], "light": "interior-lit", "width": EXTENT[0], "height": EXTENT[1],
           "scale": 1, "interaction": "", "perspective": "front", "mode": "creative",
           "body": "male", "subject": "item", "hand": "right", "pin_actor": False,
           "require_legacy_held_carrier": True}
FRAME_KEYS = ("world_epoch", "streaming_frame_epoch", "actor_id")
FIELD_KEYS = ("cell", "physical", "ready", "state", "packed", "field_incarnation", "field_revision")


def same_vector(actual, expected, message):
    for value, reference in zip(vector(actual, len(expected), message), expected, strict=True):
        close(value, reference, message)


def require_frame_id(left, right, keys, description):
    for key in keys:
        require(int_in(left[key], 1, 2**64 - 1) and int_in(right[key], left[key], left[key]),
                f"{description} {key} mismatch")


def certified_target(frame, audit):
    origin = vector(frame["positions"]["body_origin"], 3, "invalid captured carrier position")
    same_vector(audit["body_origin"], origin, "carrier body origin differs from capture")
    authority = frame["carrier_field"]
    size = vector(authority["body_size"], 3, "invalid captured carrier bounds")
    require(all(value > 0 for value in size), "invalid carrier body size")
    same_vector(audit["body_size"], size, "carrier body size differs from capture")
    body_center = [origin[0], origin[1] + size[1] * .5, origin[2]]
    same_vector(audit["body_center"], body_center, "wrong reconstructed carrier center")
    solid = authority["rounded_cell_solid"]
    require(type(solid) is bool and audit["rounded_cell_solid"] is solid,
            "carrier solid-cell correction differs from captured block")
    cell = [math.floor(value + .5) for value in body_center]
    if solid:
        cell[1] += 1
    source = audit["sample"]
    for sample in (source, authority):
        require(sample["physical"] is True and sample["ready"] is True and int_in(sample["state"], 2, 2)
                and int_in(sample["field_incarnation"], 1, 2**64 - 1)
                and int_in(sample["field_revision"], 1, 2**64 - 1)
                and int_in(sample["packed"], 0, 255), "carrier sample must be Computed and Ready")
        require(sample["cell"] == cell, "carrier uses another cell than its own body center")
    require(all(source[key] == authority[key] for key in FIELD_KEYS),
            "admitted field authority differs from the independent current capture sample")
    sky, block = authority["packed"] & 15, authority["packed"] >> 4
    require(sky == 0 and block > 0, "fixed interior-lit carrier requires dark sky and positive block light")
    return cell, (sky, block), (sky / 15, block / 15)


def verify_easing(presentation, target):
    prior = vector(presentation["before"], 2, "invalid prior presentation light pair")
    seeded, dt = presentation["seeded_before"], presentation["dt"]
    require(all(0 <= x <= 1 for x in prior) and finite(dt) and dt >= 0 and type(seeded) is bool,
            "invalid easing inputs")
    same_vector(presentation["target"], target, "creature target light differs from certified field")
    # First certified target seeds the cache immediately; only later targets
    # blend from the prior current state. Neither observed target nor eased
    # pair decides the independent expected result.
    blend = clamp(dt * 7.0)
    expected = tuple(a + (b - a) * blend for a, b in zip(prior, target, strict=True)) if seeded else target
    same_vector(presentation["eased"], expected, "carrier light disagrees with source easing")
    return expected


def creature_gain_from_pair(pair, env):
    """Legacy world shader's encoded color multiplier for a continuous pair."""
    sky, block = pair
    day = clamp(env["day_night_factor"] * sky_light_scale(env))
    night = clamp(env["moon_night_factor"] * (1 - day))
    ambient = env["min_ambient"]
    day_ambient = ambient * (.42 + .38 * day)
    night_ambient = ambient * (.18 + .32 * night)
    sky_ambient = night_ambient + (day_ambient - night_ambient) * day
    sky_value = sky_ambient + (1 - sky_ambient) * clamp(sky * (day + .18 * (1 - day)))
    block_floor = clamp(ambient * .04, .005, .1)
    block_strength = .9 + (.35 - .9) * day
    block_value = block_floor + (block_strength - block_floor) * block
    return clamp(max(sky_value, block_value))


def verify_draws(audit, geometry, eased, hashes):
    first, last = audit["actor_range"]
    held_first, held_last = audit["held_range"]
    require(all(type(value) is int for value in (first, last, held_first, held_last))
            and 0 <= first <= held_first < held_last <= last and held_last - held_first == 3,
            "legacy held range is outside the admitted carrier range")
    draws = audit["primitives"]
    require([row["mesh_hash"] for row in draws] == hashes == ORIGINAL_MESH_HASHES,
            "actual held legacy mesh identity or order mismatch")
    env = audit["environment"]
    require(env["distance_fog"] is False and audit["framebuffer_srgb"] is False,
            "held profile requires unconverted framebuffer RGB and disabled distance fog")
    expected_uniforms = {
        "uniform_lit_enabled": 1,
        "uniform_env_min_ambient": env["min_ambient"],
        "uniform_env_day_factor": env["day_night_factor"],
        "uniform_env_night_factor": env["moon_night_factor"],
        "uniform_env_sky_light_scale": sky_light_scale(env),
        "uniform_fog_factor": 0, "uniform_fog_enabled": 0, "stamped_fog": 0,
    }
    for index, (draw, (_, indices)) in enumerate(zip(draws, geometry, strict=True)):
        require_frame_id(audit, draw, (*FRAME_KEYS, "item_instance"), "held issue")
        require(int_in(draw["queue_index"], held_first + index, held_first + index)
                and int_in(draw["index_count"], len(indices), len(indices))
                and int_in(draw["program"], 1, 2**32 - 1) and int_in(draw["texture"], 1, 2**32 - 1)
                and int_in(draw["submitted_texture"], draw["texture"], draw["texture"])
                and int_in(draw["issues"], 1, 1) and draw["uniforms_present"] is True,
                "missing actual issued legacy program, texture, source indices or queue identity")
        submitted = vector(draw["submitted_mvp"], 16, "invalid upstream queue MVP")
        same_vector(draw["bound_mvp"], submitted, "actual bound MVP differs from admitted request")
        same_vector(draw["stamped_sky_block"], eased, "queue stamp differs from naturally eased carrier light")
        same_vector(draw["uniform_sky_block"], eased, "bound shader light differs from naturally eased carrier light")
        same_vector(draw["uniform_tint"], (1, 1, 1, 1), "legacy held light requires the neutral opaque tint")
        vector(draw["uniform_fog_color"], 3, "invalid disabled shader fog color")
        for key, expected in expected_uniforms.items():
            close(draw[key], expected, f"actual legacy held shader {key} differs from source inputs")
    return [{"mvp": draw["submitted_mvp"]} for draw in draws]


def verify_capture(report_path, fixture_path):
    raw, raw_fixture = report_path.read_bytes(), fixture_path.read_bytes()
    report, fixture = json.loads(raw), json.loads(raw_fixture)
    require(fixture["schema"] == "s5.04.legacy-held-carrier-native-fixture.v1", "unregistered held fixture")
    root = (fixture_path.parent / fixture["asset_root"]).resolve()
    assets = {name: (root / name).read_bytes() for name in ASSET_FILES}
    hashes = {name: sha256(data) for name, data in assets.items()}
    require(fixture["asset_sha256"] == hashes
            and all(hashes[name] == value for name, value in ORIGINAL_ASSET_SHA256.items()),
            "staged legacy asset does not match the sealed original")
    require(fixture["expected_texel"] == TEXEL
            and decode_png_rgba(assets[ASSET_FILES[2]]) == (2, 2, bytes(TEXEL) * 4),
            "staged atlas differs from the fixed legacy reference")
    geometry = read_legacy_geometry(json.loads(assets[ASSET_FILES[0]]), assets[ASSET_FILES[1]])
    require(all(len(indices) == 36 for _, indices in geometry), "expected three original 36-index legacy primitives")

    request = report["request"]
    require(report["passed"] is True and request == REQUEST and request["pin_actor"] is False
            and request["require_legacy_held_carrier"] is True and len(report["frames"]) == 1,
            "report does not exercise the one ordinary unpinned TP front fixture")
    frame, = report["frames"]
    audit = frame["legacy_held_carrier"]
    require(frame["id"] == frame["active_item"] == audit["item_id"] == ITEM and audit["hand"] == "right"
            and frame["stage"] == "static" and frame["subject"] == "item"
            and frame["matching_body"] is False and int_in(frame["physical_bodies"], 0, 0)
            and int_in(frame["carry_hands"], 0, 0) and int_in(frame["active_count"], 1, 1),
            "expected one ordinary active inventory item with no physical cargo or loose body")
    require_frame_id(frame, audit, (*FRAME_KEYS, "creature_generation"), "selected carrier")
    require(int_in(frame["capture_sequence"], 1, 2**64 - 1)
            and int_in(audit["audit_sequence"], frame["capture_sequence"], frame["capture_sequence"])
            and int_in(audit["cache_draw_frame"], 1, 2**64 - 1), "stale carrier render or cache frame")
    require(int_in(frame["active_item_instance"], 1, 2**64 - 1)
            and int_in(audit["item_instance"], frame["active_item_instance"], frame["active_item_instance"])
            and int_in(audit["observer_inline_bytes"], 1, 2**32 - 1)
            and int_in(audit["sample_requests"], 1, 1) and int_in(audit["held_submissions"], 1, 1)
            and int_in(audit["stamps"], 3, 3), "bad item instance, natural sample count or stamped range")
    model = Path(fixture["runtime_model_path"])
    require(model.is_absolute() and model.name == "model.gltf" and Path(audit["model_path"]).resolve() == model.resolve(),
            "actual legacy program is using another runtime model path")
    cell, channels, target = certified_target(frame, audit)
    eased = verify_easing(audit["presentation"], target)
    projected = verify_draws(audit, geometry, eased, fixture["expected_mesh_hashes"])

    width, height = EXTENT
    # Geometry selection uses original source triangles and upstream queue
    # matrices. It finishes before opening or decoding actual framebuffer RGB.
    probes = select_probe_pixels(projected_triangles(geometry, projected, width, height), width, height)
    gain = creature_gain_from_pair(eased, audit["environment"])
    expected = reference_rgba(TEXEL, gain)
    require(frame["file"] == f"{ITEM}.png", "capture PNG must have the fixture's exact name")
    png = (report_path.parent / frame["file"]).read_bytes()
    pw, ph, rgba = decode_png_rgba(png)
    require((pw, ph) == EXTENT, "capture PNG extent mismatch")
    results = []
    for x, y_gl in probes:
        y_png = height - 1 - y_gl
        i = (y_png * width + x) * 4
        actual = list(rgba[i:i + 4])
        results.append({"pixel_gl": [x, y_gl], "pixel_png": [x, y_png], "actual_rgba": actual,
                        "match": actual[3] == expected[3] and all(abs(a - b) <= RGB_TOLERANCE
                        for a, b in zip(actual[:3], expected[:3], strict=True))})
    return {"passed": all(row["match"] for row in results), "actor_id": audit["actor_id"],
            "item_instance": audit["item_instance"], "creature_generation": audit["creature_generation"],
            "capture_sequence": audit["audit_sequence"], "world_epoch": audit["world_epoch"],
            "streaming_frame_epoch": audit["streaming_frame_epoch"], "cache_draw_frame": audit["cache_draw_frame"],
            "carrier_cell": cell, "carrier_channels": channels, "certified_field": audit["sample"],
            "target": target, "expected_eased": eased, "actor_range": audit["actor_range"],
            "held_range": audit["held_range"], "mesh_hashes": fixture["expected_mesh_hashes"],
            "programs": [x["program"] for x in audit["primitives"]], "field_gain": gain,
            "expected_rgba": expected, "pixel_probes": results, "rgb_tolerance": RGB_TOLERANCE,
            "inputs": {"report_sha256": sha256(raw), "fixture_sha256": sha256(raw_fixture),
                       "capture_png_sha256": sha256(png), "asset_sha256": hashes},
            "scope": "One actual ordinary inventory-held right-hand legacy carrier field to framebuffer.",
            "open": ["Independent pose, depth and wider occlusion", "Worn, cargo, other materials and backends"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", required=True, type=Path)
    parser.add_argument("--fixture", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        result = verify_capture(args.report, args.fixture)
    except (OSError, ValueError, KeyError, TypeError, IndexError, OverflowError, zlib.error) as error:
        result = {"passed": False, "error": str(error)}
    result["schema"] = "native-legacy-held-carrier-reference.v1"
    with args.output.open("x", encoding="utf-8") as output:
        output.write(json.dumps(result, indent=2) + "\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
