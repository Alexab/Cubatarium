"""Check one actual legacy loose-item world capture against its own physical field.

The creature shader multiplies encoded texture RGB by an unpowered light curve.
It does not use the first-person shader's sRGB decode, power, or encode steps.
Only PNG, source-triangle projection, and deterministic probe selection helpers
are shared with the existing first-person reference.
"""

import argparse
import json
import math
from pathlib import Path
import zlib

from engine_legacy_fp_reference import (
    ASSET_FILES, PROBE_SEPARATION_PX, clamp, decode_png_rgba, finite, int_in,
    projected_triangles, read_legacy_geometry, require,
    select_probe_pixels as select_fp_probe_pixels, sha256,
)


UNIFORM_TOLERANCE = 2e-6
RGB_TOLERANCE = 2
ORIGINAL_ASSET_SHA256 = {
    "model.gltf": "4d456562861c1c46162560374f16e804d09be88e4a7891ce4de431feb18b791c",
    "model.bin": "9720a6eb3d6345d148560a587b1d6a2a6783eef0e363dae8e4a5db1b66a1ef15",
}
ORIGINAL_MESH_HASHES = [4618448647543012608, 16234585054856158208, 7878815335846496960]


def strict_interior_pixel_centers(triangles, width, height):
    """The existing source-only nearest-triangle/.12-margin/step2 eligibility."""
    vertices = [point for triangle in triangles for point in triangle[:3]]
    x_min = max(0, math.floor(min(point[0] for point in vertices)))
    y_min = max(0, math.floor(min(point[1] for point in vertices)))
    x_max = min(width, math.ceil(max(point[0] for point in vertices)))
    y_max = min(height, math.ceil(max(point[1] for point in vertices)))
    eligible = []
    for y in range(y_min, y_max, 2):
        for x in range(x_min, x_max, 2):
            nearest_depth, nearest_margin = math.inf, 0.0
            for a, b, c, area in triangles:
                dx, dy = x + 0.5 - a[0], y + 0.5 - a[1]
                v = (dx * (c[1] - a[1]) - dy * (c[0] - a[0])) / area
                w = ((b[0] - a[0]) * dy - (b[1] - a[1]) * dx) / area
                u = 1.0 - v - w
                margin = min(u, v, w)
                depth = u * a[2] + v * b[2] + w * c[2]
                if margin >= 0.0 and depth < nearest_depth:
                    nearest_depth, nearest_margin = depth, margin
            if nearest_margin >= 0.12:
                eligible.append((x, y))
    return eligible


def select_probe_pixels(triangles, width, height):
    """Keep the FP selector first, then find a valid loose-only geometric triple.

    A failed max-margin seed is not proof that no three spread points exist.
    The fallback's bitset graph returns the first row-major triangle whose
    three edges are at least24px. It sees only eligible source pixel centers.
    After the greedy failure all centers lie within24px of one of at most
    two seeds. On the unchanged step2 grid, their union contains no more than
    2*25*25 centers, bounding the pair graph and its intersection search.
    """
    message = "legacy item has fewer than three spread interior probes"
    try:
        return select_fp_probe_pixels(triangles, width, height)
    except ValueError as error:
        if str(error) != message:
            raise
    eligible = strict_interior_pixel_centers(triangles, width, height)
    threshold = PROBE_SEPARATION_PX ** 2
    neighbors = [0] * len(eligible)
    for first, (x, y) in enumerate(eligible):
        for second in range(first + 1, len(eligible)):
            other_x, other_y = eligible[second]
            if (x - other_x) ** 2 + (y - other_y) ** 2 >= threshold:
                neighbors[first] |= 1 << second
                neighbors[second] |= 1 << first
    for first in range(len(eligible)):
        remaining = neighbors[first] & ~((1 << (first + 1)) - 1)
        while remaining:
            second_bit = remaining & -remaining
            second = second_bit.bit_length() - 1
            remaining ^= second_bit
            thirds = remaining & neighbors[second]
            if thirds:
                third = (thirds & -thirds).bit_length() - 1
                return [eligible[first], eligible[second], eligible[third]]
    raise ValueError(message)


def sky_light_scale(environment):
    """Independent EnvironmentLight.h weather expression, before shader lighting."""
    values = [environment[key] for key in (
        "day_night_factor", "moon_night_factor", "weather_sky_attenuation",
        "precipitation_intensity", "min_ambient")]
    require(all(map(finite, values)), "nonfinite lighting input")
    attenuation = environment["weather_sky_attenuation"]
    precipitation = environment["precipitation_intensity"]
    if precipitation > 0.05:
        attenuation *= 1.0 - 0.12 * clamp(precipitation)
    return clamp(attenuation, 0.82, 1.0)


def field_gain(sky_level, block_level, environment):
    """Independent scalar form of fshader_creature.glsl::creatureLit, lit enabled."""
    require(int_in(sky_level, 0, 15) and int_in(block_level, 0, 15),
            "invalid certified light channels")
    day_sky = clamp(environment["day_night_factor"] * sky_light_scale(environment))
    night_sky = clamp(environment["moon_night_factor"] * (1.0 - day_sky))
    ambient = environment["min_ambient"]
    day_ambient = ambient * (0.42 + 0.38 * day_sky)
    night_ambient = ambient * (0.18 + 0.32 * night_sky)
    sky_ambient = night_ambient * (1.0 - day_sky) + day_ambient * day_sky
    sky_mix = clamp(sky_level / 15.0 * (day_sky + 0.18 * (1.0 - day_sky)))
    sky = sky_ambient + (1.0 - sky_ambient) * sky_mix
    block_floor = clamp(ambient * 0.04, 0.005, 0.1)
    block_strength = 0.9 * (1.0 - day_sky) + 0.35 * day_sky
    block = block_floor + (block_strength - block_floor) * block_level / 15.0
    return clamp(max(sky, block))


def reference_rgba(texel, gain, tint=(1, 1, 1, 1), fog_factor=0,
                   fog_enabled=0, fog_color=(0, 0, 0)):
    """Encoded RGB multiplication, then creature fog; alpha has no light or fog."""
    require(len(texel) == 4 and all(int_in(ch, 0, 255) for ch in texel),
            "invalid reference texel")
    require(finite(gain) and len(tint) == 4 and all(map(finite, tint))
            and finite(fog_factor) and finite(fog_enabled)
            and len(fog_color) == 3 and all(map(finite, fog_color)),
            "nonfinite material reference")
    if texel[3] / 255.0 < 0.05:
        return None  # Source shader discards before tint/light/fog.
    fog = clamp(fog_factor) * fog_enabled
    rgb = [(texel[i] / 255.0 * tint[i] * gain) * (1.0 - fog)
           + fog_color[i] * fog for i in range(3)]
    return [*(math.floor(clamp(ch) * 255 + 0.5) for ch in rgb),
            math.floor(clamp(texel[3] / 255.0 * tint[3]) * 255 + 0.5)]


def close(actual, expected, message):
    require(finite(actual) and math.isclose(actual, expected, rel_tol=0,
                                          abs_tol=UNIFORM_TOLERANCE), message)


def vector(value, count, message):
    require(isinstance(value, list) and len(value) == count
            and all(map(finite, value)), message)
    return value


def verify_uniforms(draw, sky, block, environment, render_inputs):
    require(type(render_inputs["distance_fog"]) is bool, "invalid CPU fog enable input")
    fog_color = vector(render_inputs["fog_color"], 3, "invalid CPU fog color input")
    expected = {
        "uniform_lit_enabled": 1.0,
        "uniform_env_min_ambient": environment["min_ambient"],
        "uniform_env_day_factor": environment["day_night_factor"],
        "uniform_env_night_factor": environment["moon_night_factor"],
        "uniform_env_sky_light_scale": sky_light_scale(environment),
        # These loose requests have no creature hit flash and retain Fog's
        # source default0. No recorded shader value chooses either reference.
        "uniform_fog_factor": 0.0,
        "uniform_fog_enabled": float(render_inputs["distance_fog"]),
    }
    for name, value in expected.items():
        close(draw[name], value, f"actual legacy shader {name} disagrees with source inputs")
    light = vector(draw["uniform_sky_block"], 2, "invalid actual shader light pair")
    for actual, value in zip(light, (sky / 15, block / 15), strict=True):
        close(actual, value, "actual legacy shader light pair disagrees with own field")
    for actual in vector(draw["uniform_tint"], 4, "invalid actual shader tint"):
        close(actual, 1.0, "actual legacy shader tint disagrees with unflashed loose item")
    for actual, value in zip(vector(draw["uniform_fog_color"], 3,
                                    "invalid actual shader fog color"), fog_color, strict=True):
        close(actual, value, "actual legacy shader fog color disagrees with CPU environment")
    # Enabled/color are checked against separate CPU render inputs. With the
    # source request's factor0, neither recorded shader value chooses RGB.
    return {**expected, "uniform_sky_block": [sky / 15, block / 15],
            "uniform_tint": [1, 1, 1, 1], "uniform_fog_color": fog_color}


def verify_capture(report_path, fixture_path):
    report_path, fixture_path = Path(report_path), Path(fixture_path)
    report_bytes, fixture_bytes = report_path.read_bytes(), fixture_path.read_bytes()
    report, fixture = json.loads(report_bytes), json.loads(fixture_bytes)
    asset_root = (fixture_path.parent / fixture["asset_root"]).resolve()
    assets = {name: (asset_root / name).read_bytes() for name in ASSET_FILES}
    asset_hashes = {name: sha256(data) for name, data in assets.items()}
    require(fixture["asset_sha256"] == asset_hashes, "staged asset SHA-256 mismatch")
    require(all(asset_hashes[name] == value for name, value in ORIGINAL_ASSET_SHA256.items()),
            "legacy model or binary changed from the retained reference")
    atlas_width, atlas_height, atlas = decode_png_rgba(assets[ASSET_FILES[2]])
    texel = fixture["expected_texel"]
    require(texel == [192, 128, 64, 255] and (atlas_width, atlas_height) == (2, 2)
            and atlas == bytes(texel) * 4, "staged atlas does not match fixed reference texel")
    geometry = read_legacy_geometry(json.loads(assets[ASSET_FILES[0]]), assets[ASSET_FILES[1]])
    require(all(len(indices) == 36 for _, indices in geometry),
            "expected three original36-index legacy primitives")

    request = report["request"]
    require(report["passed"] is True and request["pin_actor"] is False
            and request["require_legacy_loose"] is True and request["subject"] == "item"
            and request["interaction"] == "" and request["light"] in ("interior", "interior-lit")
            and len(report["frames"]) == 1, "native report is not an unpinned legacy loose capture")
    frame, = report["frames"]
    audit = frame["legacy_loose"]
    item_id = fixture.get("item_id", "raw_meat")
    require(request["ids"] == [item_id] and frame["id"] == audit["item_id"] == item_id,
            "legacy loose item identity mismatch")
    require(int_in(frame["capture_sequence"], 1, 2**64 - 1)
            and audit["audit_sequence"] == frame["capture_sequence"]
            and type(audit["audit_sequence"]) is int,
            "missing actual same-frame legacy loose audit")
    for key in ("streaming_frame_epoch", "world_epoch"):
        require(int_in(frame[key], 1, 2**64 - 1)
                and type(audit[key]) is int and audit[key] == frame[key],
                f"stale legacy loose {key}")
    require(int_in(audit["body_id"], 1, 2**64 - 1)
            and int_in(audit["item_instance"], 1, 2**64 - 1)
            and type(frame["body_id"]) is int and frame["body_id"] == audit["body_id"]
            and type(frame["item_instance"]) is int
            and frame["item_instance"] == audit["item_instance"]
            and audit["uncarried"] is True and audit["on_support"] is True,
            "legacy loose body is not an identified settled uncarried body")
    require(int_in(audit["admissions"], 1, 1) and int_in(audit["sample_requests"], 1, 1),
            "expected one actual loose admission and own-field request")
    position = vector(audit["body_position"], 3, "invalid physical body position")
    require(type(audit["rounded_cell_solid"]) is bool, "unproven own-cell solid correction")
    cell = [math.floor(value + 0.5) for value in position]
    if audit["rounded_cell_solid"]:
        cell[1] += 1
    light = audit["light_sample"]
    for key in ("world_epoch", "streaming_frame_epoch"):
        require(type(light[key]) is int and light[key] == audit[key],
                f"stale own-field {key}")
    require(light["ready"] is True and light["physical"] is True and int_in(light["state"], 2, 2)
            and int_in(light["field_incarnation"], 1, 2**64 - 1)
            and int_in(light["field_revision"], 1, 2**64 - 1)
            and int_in(light["packed"], 0, 255),
            "own sample is not certified computed physical light")
    require(light["cell"] == cell, "body does not address its independently calculated own cell")
    sky, block = light["packed"] & 15, light["packed"] >> 4
    require(int_in(light["sky"], sky, sky) and int_in(light["block_light"], block, block),
            "packed light channels mismatch")
    gain = field_gain(sky, block, audit["environment"])

    hashes = fixture["expected_mesh_hashes"]
    require(hashes == ORIGINAL_MESH_HASHES
            and all(int_in(value, 1, 2**64 - 1) for value in hashes),
            "expected the three unchanged predeclared mesh hashes")
    draws = audit["primitives"]
    require([draw["mesh_hash"] for draw in draws] == hashes,
            "native loose primitive identity or order mismatch")
    uniform_references = []
    for draw, (_, indices) in zip(draws, geometry, strict=True):
        for key in ("body_id", "item_instance", "streaming_frame_epoch", "world_epoch"):
            require(type(draw[key]) is int and draw[key] == audit[key],
                    f"actual loose issue {key} does not join current body and frame")
        require(int_in(draw["index_count"], len(indices), len(indices))
                and int_in(draw["program"], 1, 2**32 - 1)
                and int_in(draw["texture"], 1, 2**32 - 1)
                and int_in(draw["issues"], 1, 1)
                and draw["uniforms_present"] is True
                and draw["bound_mvp_matches"] is True and draw["bound_texture_matches"] is True,
                "native legacy issue has invalid index, program, or texture evidence")
        uniform_references.append(verify_uniforms(draw, sky, block, audit["environment"],
                                                  audit["render_inputs"]))

    width, height = request["width"], request["height"]
    require(type(width) is int and type(height) is int and width > 0 and height > 0,
            "invalid native framebuffer extent")
    require(audit["framebuffer_srgb"] is False, "unproven native framebuffer encoding")
    # Choose every coordinate before opening or decoding the actual color PNG.
    probes = select_probe_pixels(projected_triangles(geometry, draws, width, height), width, height)
    expected = reference_rgba(texel, gain)
    png_path = report_path.parent / frame["file"]
    require(png_path.resolve().parent == report_path.parent.resolve()
            and png_path.suffix == ".png", "expected capture PNG next to report")
    png_bytes = png_path.read_bytes()
    png_width, png_height, rgba = decode_png_rgba(png_bytes)
    require((png_width, png_height) == (width, height), "capture PNG extent mismatch")
    pixels = []
    for x, y_gl in probes:
        y_png = height - 1 - y_gl
        offset = (y_png * width + x) * 4
        actual = list(rgba[offset:offset + 4])
        pixels.append({"pixel_gl": [x, y_gl], "pixel_png": [x, y_png], "actual_rgba": actual,
                       "match": all(abs(a - e) <= RGB_TOLERANCE
                                    for a, e in zip(actual[:3], expected[:3], strict=True))
                       and actual[3] == expected[3]})
    return {
        "schema": "native-legacy-loose-reference.v1",
        "passed": all(pixel["match"] for pixel in pixels),
        "scope": "one actual settled legacy loose body, own certified field, issue uniforms and normal RGB",
        "open": ["independent pose, scene depth and occlusion", "other item consumers and backends",
                 "whole items family, S5.04 and S6", "nonzero fog material response (factor0 here)"],
        "inputs": {"report_sha256": sha256(report_bytes), "fixture_sha256": sha256(fixture_bytes),
                   "capture_png_sha256": sha256(png_bytes), "asset_sha256": asset_hashes},
        "capture_sequence": frame["capture_sequence"],
        "streaming_frame_epoch": audit["streaming_frame_epoch"], "world_epoch": audit["world_epoch"],
        "body_id": audit["body_id"], "item_instance": audit["item_instance"], "item_id": item_id,
        "body_position": position, "own_cell": cell, "light_sample": light,
        "environment": audit["environment"], "render_inputs": audit["render_inputs"],
        "field_gain": gain,
        "encoding": "encoded texel*raw creatureLit*tint, then fog; no FP gamma or power",
        "mesh_hashes": hashes, "shader_programs": [draw["program"] for draw in draws],
        "shader_uniform_references": uniform_references,
        "reference_texel": texel, "expected_rgba": expected, "rgb_tolerance": RGB_TOLERANCE,
        "pixel_probes": pixels,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = verify_capture(args.report, args.fixture)
    except (OSError, ValueError, KeyError, TypeError, IndexError, OverflowError, zlib.error) as error:
        result = {"schema": "native-legacy-loose-reference.v1", "passed": False, "error": str(error)}
    args.output.write_text(json.dumps(result, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
