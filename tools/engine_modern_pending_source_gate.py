"""Prove and exercise a source-only geometry gate for the original loose raw_meat visit."""

import argparse
from fractions import Fraction
import itertools
import json
import math
from pathlib import Path

import engine_modern_pending_material_reference as optical
from engine_natural_worn_mip_interval import DECODE, SCALE


SCHEMA = "modern-pending-source-gate-cases.v1"
SUMMARY_SHA = "31bd3b3b486f7563b135ff7d61bca680d263a8d8d54caa15b2b196a7bd800eda"
OPTICAL_SHA = "f0de2f06ccaec34360b6892fdeaf116c33ed6f9d4622d665efeceb0a17df11f7"
RED_FLOOR = Fraction(93, 1000)
AMBIENT_FLOOR = Fraction(649, 1000)
GAIN_FLOOR = Fraction(2299, 100000)
FLOOR_RADIUS = 16.
HALF = Fraction(1, 2)
AGES_PER_PROFILE = 512


def axis_breakpoints(interval, size):
    low, high = interval
    centers = (Fraction(2 * i + 1, 2 * size) for i in range(size))
    return low, *(point for point in centers if low < point < high), high


def red_bilinear_lower(mip, uv):
    width, height, codes, _ = mip
    x, y = (component * size - HALF for component, size in zip(uv, (width, height), strict=True))
    ix, iy = math.floor(x), math.floor(y)
    u, v = x - ix, y - iy
    total = Fraction(0)
    for dx, dy, weight in ((0, 0, (1-u)*(1-v)), (1, 0, u*(1-v)), (0, 1, (1-u)*v), (1, 1, u*v)):
        tx = min(width - 1, max(0, ix + dx))
        ty = min(height - 1, max(0, iy + dy))
        total += weight * DECODE[codes[4*(width*ty + tx)]][0]
    return total / SCALE


def uv_rectangles(source):
    for primitive, part in enumerate(source.primitives):
        for offset in range(0, len(part.indices), 3):
            corners = [part.uvs[i] for i in part.indices[offset:offset + 3]]
            yield primitive, offset // 3, tuple((Fraction(min(axis)), Fraction(max(axis)))
                                                for axis in zip(*corners, strict=True))


def prove_color_discriminator(source):
    """Exact red lower bound over every authored UV rectangle and all mips."""
    require = optical.require
    require(all(part.color == (1, 1, 1, 1) and part.emissive == (0, 0, 0) and part.metallic == 0
                for part in source.primitives), "unsupported source material for nonnegative red bound")
    require(Fraction(.65) >= AMBIENT_FLOOR and GAIN_FLOOR**5 < Fraction(18, 100)**11,
            "source shader ambient or sky gain proof fails")
    rectangles = tuple(uv_rectangles(source))
    require(len(rectangles) == 68 and len(source.mips) == 9, "original geometry or mip levels differ")
    normal_dots = []
    for part in source.primitives:
        for offset in range(0, len(part.indices), 3):
            fan = [tuple(map(Fraction, part.normals[i])) for i in part.indices[offset:offset+3]]
            normal_dots.extend(sum(a*b for a, b in zip(fan[0], normal, strict=True)) for normal in fan)
    require(min(normal_dots) > 0, "an authored triangle can interpolate a zero shader normal")
    levels = []
    for level, mip in enumerate(source.mips):
        width, height, lo, _ = mip
        # The bilinear function on each grid cell is affine on each axis.
        # Every rectangle/grid-cell intersection is a rectangle, whose
        # minimum is attained on a corner. Clamp only adds constant regions.
        cache = {}
        smallest = Fraction(1)
        minimum_at = None
        for primitive, triangle, bounds in rectangles:
            for uv in itertools.product(axis_breakpoints(bounds[0], width), axis_breakpoints(bounds[1], height)):
                if uv not in cache:
                    cache[uv] = red_bilinear_lower(mip, uv)
                red = cache[uv]
                if red < smallest:
                    smallest = red
                    minimum_at = {"primitive": primitive, "triangle": triangle,
                                  "uv_exact": [str(point) for point in uv]}
        require(minimum_at is not None and smallest >= RED_FLOOR, "source red lower bound is not proven")
        levels.append({"level": level, "extent": [width, height], "uv_grid_points": len(cache),
                       "atlas_global_min_red_code": min(lo[0::4]), "minimum_at": minimum_at,
                       "lower_exact": str(smallest), "lower_linear_red": float(smallest)})
    scaled = RED_FLOOR * AMBIENT_FLOOR * GAIN_FLOOR
    # sRGB is monotone. This lower input lies on the linear transfer branch.
    require(scaled < Fraction(31308, 10000000), "source red bound misses its sRGB encoding branch")
    codes = scaled * Fraction(1292, 100) * 255
    require(codes > 2*optical.RGB_ERROR + HALF, "source red floor cannot distinguish zero gain")
    return {
        "schema": "modern-pending-source-red-floor-proof.v1",
        "source_triangles": len(rectangles), "source_levels": levels,
        "minimum_triangle_normal_axis_dot_exact": str(min(normal_dots)),
        "shader_ambient_lower_exact": str(AMBIENT_FLOOR), "red_linear_atlas_lower_exact": str(RED_FLOOR),
        "sky_gain_lower_exact": str(GAIN_FLOOR), "live_expected_sky_block": [15, 0],
        "required_raw_domain": "finite scene inputs, MinAmbient >= 0, original horizontal distance fog zero",
        "encoded_red_code_lower_exact": str(codes), "encoded_red_code_lower": float(codes),
        "rounded_normal_minimum_red_code": math.floor(codes + HALF), "zero_gain_red_code": 0,
        "unchanged_rgb_allowance_codes": optical.RGB_ERROR,
        "derivation": [
            "For positive reciprocal W, interior perspective UV is a convex combination and stays inside "
            "the respective authored UV rectangle.",
            "At each level lower decoded endpoints come from the frozen source mip pyramid. "
            "The clamped bilinear minimum on every rectangle/grid intersection lies at a grid or rectangle corner. "
            "Trilinear interpolation is convex across levels, so every source LOD preserves the same lower bound.",
            "With sky15/block0 and nonnegative MinAmbient, clamped daySky gives skyFraction >= 0.18; "
            "sky=skyFraction+ambient*(1-skyFraction) is at least skyFraction. "
            "Exact rational power ordering 0.02299^5 < 0.18^11 proves a conservative gain lower bound.",
            "All materials multiply RGB by one, give zero emissive, and the ambient contribution is at least "
            "0.649 with nonnegative other terms. Horizontal fog is zero inside the unchanged 16-block minimum. "
            "The lower red rounds to at least 5, which is strictly disjoint from zero after the existing two-code "
            "allowance on both intervals.",
        ],
        "scope": "This replaces only the redundant zero-gain discriminator in the supported metadata gate. "
                 "Native color, exact texture and depth payload requirements still use the frozen optical verifier.",
    }


def eligible_pixels(source, inputs):
    """Return geometry/floor winners and their counts, without sampling colors."""
    body, camera, environment = (inputs[name] for name in ("body", "camera", "environment"))
    eye, front, up = (camera[name] for name in ("position", "front", "world_up"))
    near, far, fov, aspect = (camera[name] for name in ("near_plane", "far_plane", "fov_deg", "aspect_ratio"))
    optical.numbers(eye, 3, "ordinary source eye")
    optical.numbers(front, 3, "ordinary source front")
    optical.numbers(body["position"], 3, "ordinary source body position")
    age, = optical.numbers([body["age"]], 1, "ordinary source body age")
    optical.require(age >= 0 and abs(optical.dot(front, front) - 1) < 16*optical.UNIT_ROUNDOFF
                    and front[1] < 0, "unsupported ordinary fixed-view source pose")
    optical.require(body["on_support"] is True and body["flying"] is False and body["carried"] is False
                    and body["ground_scale"] == 1 and all(abs(a - b) <= optical.UNIT_ROUNDOFF
                    for a, b in zip(body["physical_size"], optical.SIZE, strict=True)),
                    "unsupported ordinary loose raw_meat source")
    optical.require(camera["viewport"] == [0, 0, *optical.EXTENT] and tuple(up) == (0, 1, 0) and fov == 90
                    and abs(near - .1) <= 2*optical.UNIT_ROUNDOFF and far == 512
                    and abs(aspect - optical.EXTENT[0]/optical.EXTENT[1]) <= 2*optical.UNIT_ROUNDOFF,
                    "unsupported original look-at lens or viewport")
    optical.require(all(type(value) in (int, float) and math.isfinite(value) for value in environment.values())
                    and environment["min_ambient"] >= 0,
                    "unsupported source sky-gain domain")
    model = optical.model_matrix(source, body["position"], age)
    optical.require(math.dist(eye[::2], model[12:15:2]) < FLOOR_RADIUS,
                    "unsupported horizontal zero-fog source domain")
    view = optical.fps_camera_view(eye, front)
    _, projection = optical.camera_matrices(eye, front, up, fov, near, far, optical.EXTENT)
    mesh, _ = optical.project(source, model, view, projection)
    raster = optical.raster(source, mesh)
    count = 0
    passing = set()
    for pixel, fragments in raster.items():
        frontmost = min(fragments, key=lambda fragment: fragment.depth)
        if not frontmost.interior or any(other is not frontmost and frontmost.far >= other.near for other in fragments):
            continue
        count += 1
        depth_budget = max(vertex.depth_error for vertex in frontmost.vertices)
        if optical.floor_depth(pixel, eye, view, projection)[0] - frontmost.far > 2*depth_budget:
            passing.add(pixel)
    return {"potential_item_pixels": len(raster), "unique_interior_depth": count,
            "floor_separated": len(passing), "eligible_geometry": bool(passing)}, passing, (eye, view, projection, mesh)


def corpus_row(source, prefix, index, inputs):
    counts, geometry, (eye, view, projection, mesh) = eligible_pixels(source, inputs)
    material = {"camera": eye, "ambient": .65, "light_direction": (-.4, .8, .6), "fog_color": (0, 0, 0)}
    gain = optical.field_gain(15, 0, inputs["environment"])
    candidates, frozen_counts = optical.candidate_pixels(source, mesh, material, gain, 0., all_interiors=True)
    accepted = {pixel for pixel, probe in candidates.items() if probe["zero_gain_source_intervals_disjoint"]
                and optical.material_depth_eligible(probe, optical.floor_depth(pixel, eye, view, projection))}
    optical.require(counts["potential_item_pixels"] == frozen_counts["potential_item_pixels"]
                    and counts["unique_interior_depth"] == frozen_counts["unique_interior_depth"]
                    and geometry == accepted, "source geometry gate differs from frozen full optical branch")
    return {"name": f"{prefix}-{index:03}", "input": inputs, "expected": counts,
            "frozen_full_optical_eligible": bool(accepted), "frozen_passing_pixels": sorted(accepted)}


def inspection_inputs(summary):
    raw = summary["pending"]
    camera = raw["camera"]
    anchors = {}
    eye, front = optical.archived_inspection_camera()
    for name, packet in (("archive-inspection", camera | {"position": list(map(optical.float32, eye)),
                                                         "front": list(map(optical.float32, front))}),
                         ("actual-r1-camera", camera)):
        # Bound view and projection are not an input to this gate.
        inputs = {key: value for key, value in packet.items() if key not in ("view", "projection")}
        anchors[name] = {"body": raw["body"], "camera": inputs, "environment": raw["environment"]}
    return anchors


def build_corpus(summary_path):
    optical.pinned(Path(optical.__file__), OPTICAL_SHA)
    summary = json.loads(optical.pinned(summary_path, SUMMARY_SHA))
    render = json.loads(optical.pinned(optical.CONFIG, optical.CONFIG_SHA))["render"]
    optical.require(render["distance_fog"] is True and render["distance_fog_horizontal"] is True,
                    "prepared original fog profile changed")
    source = optical.load_source()
    proof = prove_color_discriminator(source)
    rows = []
    groups = {}
    for name, raw in inspection_inputs(summary).items():
        group = []
        for index in range(AGES_PER_PROFILE):
            age = optical.float32(index / AGES_PER_PROFILE * math.tau / .4)
            inputs = raw | {"body": raw["body"] | {"age": age}}
            group.append(corpus_row(source, name, index, inputs))
        passing = [row for row in group if row["expected"]["eligible_geometry"]]
        failing = [row for row in group if not row["expected"]["eligible_geometry"]]
        optical.require(passing and failing, f"source gate controls do not bracket both outcomes for {name}")
        groups[name] = {"rows": len(group), "eligible": len(passing), "ineligible": len(failing),
                        "first_eligible": passing[0]["name"], "first_ineligible": failing[0]["name"]}
        rows.extend(group)
    for index, name in enumerate(("pending", "current")):
        frame = summary[name]
        inputs = {"body": frame["body"], "environment": frame["environment"],
                  "camera": {key: value for key, value in frame["camera"].items() if key not in ("view", "projection")}}
        row = corpus_row(source, f"native-r1-{name}", index, inputs)
        optical.require(not row["expected"]["eligible_geometry"], f"frozen first R1 {name} should be ineligible")
        rows.append(row)
    return {
        "schema": SCHEMA, "status": "SOURCE_ONLY_ORACLE_EXPECTATIONS_FROZEN",
        "source_input_sha256": {"native_r1_metadata": SUMMARY_SHA, "frozen_optical_selector": OPTICAL_SHA,
                                "prepared_runtime_config": optical.CONFIG_SHA,
                                "authored_geometry_atlas": optical.MODEL_HASHES, "item_shader": optical.SHADERS},
        "source_geometry": {"center": source.center, "positions": [part.positions for part in source.primitives],
                            "indices": [part.indices for part in source.primitives]},
        "proof": proof, "groups": groups, "rows": rows,
        "measured_rgba_depth_or_mip_payloads_read": False,
        "scope": "Fixed source case corpus for CPU parity. The two analytic sweeps sample ordinary spin "
                 "at fixed camera inputs. They do not extrapolate either live visit or change any camera.",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--summary", type=Path, required=True, help="original native R1 metadata only")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    result = build_corpus(args.summary)
    with args.output.open("x", encoding="utf-8", newline="\n") as stream:
        json.dump(result, stream, separators=(",", ":"))
        stream.write("\n")
    print(len(result["rows"]), result["groups"])
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
