"""Check a naturally grabbed legacy cargo's own field, depth and framebuffer."""

import argparse
import json
import math
from pathlib import Path
import struct
import zlib

from engine_legacy_fp_reference import (
    ASSET_FILES, decode_png_rgba, int_in, projected_triangles, read_legacy_geometry, require, sha256,
)
from engine_legacy_held_carrier_occlusion import (
    DEPTH_FILE as HELD_DEPTH_FILE, OBSERVATION_KEYS, check_world_depth,
    nearest, three_spread, verify_depth_profile,
)
from engine_legacy_held_carrier_reference import (
    EXTENT, FIELD_KEYS, ITEM, REQUEST, TEXEL, creature_gain_from_pair,
    require_frame_id, same_vector, verify_draws,
)
from engine_legacy_loose_reference import ORIGINAL_ASSET_SHA256, RGB_TOLERANCE, close, reference_rgba, vector
from engine_modern_fp_tool_occlusion import (
    DEPTH_TOLERANCE, FP_MVP_TOLERANCE, clip_triangle, mat_close, product, scale, transform, translate,
)
from engine_modern_fp_tool_reference import PROBE_MARGIN, PROBE_SEPARATION


DEPTH_FILE = "legacy-physical-cargo.depth-f32"
CARGO_REQUEST = {**REQUEST, "interaction": "throw", "perspective": "first"}
del CARGO_REQUEST["require_legacy_held_carrier"]
CARGO_REQUEST["require_legacy_physical_cargo"] = True
PHYSICAL_SIZE = (.24, .1, .16)
FIXTURE_SCHEMA = "s5.04.legacy-physical-cargo-native-fixture.v1"
BODY_KEYS = (*OBSERVATION_KEYS, "body_id")


def source_assets(fixture, folder):
    require(fixture["schema"] == FIXTURE_SCHEMA, "unregistered physical cargo fixture")
    root = (folder / fixture["asset_root"]).resolve()
    assets = {name: (root / name).read_bytes() for name in ASSET_FILES}
    hashes = {name: sha256(data) for name, data in assets.items()}
    require(fixture["asset_sha256"] == hashes
            and all(hashes[k] == v for k, v in ORIGINAL_ASSET_SHA256.items()),
            "staged physical cargo mesh or bin differs from the retained legacy reference")
    require(fixture["expected_texel"] == TEXEL
            and decode_png_rgba(assets[ASSET_FILES[2]]) == (2, 2, bytes(TEXEL) * 4),
            "staged cargo atlas differs from the fixed legacy reference")
    geometry = read_legacy_geometry(json.loads(assets[ASSET_FILES[0]]), assets[ASSET_FILES[1]])
    require(all(len(indices) == 36 for _, indices in geometry), "expected three original legacy source primitives")
    return geometry, hashes


def selected_body(report):
    request = report["request"]
    require(report["passed"] is True and request == CARGO_REQUEST and request["pin_actor"] is False
            and request["require_legacy_physical_cargo"] is True and len(report["frames"]) == 1,
            "report is outside the fixed unpinned grabbed cargo profile")
    frame, = report["frames"]
    cargo = frame["legacy_physical_cargo"]
    require_frame_id(frame, cargo, (*BODY_KEYS, "creature_generation"), "actual physical cargo")
    require(frame["carrier_id"] == frame["actor_id"] and frame["id"] == ITEM and frame["subject"] == "item"
            and frame["stage"] == "grabbed" and int_in(frame["carry_hands"], 1, 1)
            and frame["matching_body"] is True and frame["fp_arm_backend"] == "world_skeleton"
            and frame["throw_charge"] == 0 and int_in(frame["physical_bodies"], 1, 1),
            "selected ordinary carried body or world carry arms missing")
    grab = report["physical_grab"]
    require_frame_id(frame, grab, ("body_id", "item_instance"), "routed V grab")
    require(grab["routed_key"] == "V" and int_in(grab["before_carrier_id"], 0, 0)
            and int_in(grab["after_carrier_id"], frame["actor_id"], frame["actor_id"]),
            "selected body did not transition from loose to the actual carrier through V")
    vector(grab["body_position"], 3, "invalid placed body position")
    require(int_in(cargo["sample_requests"], 1, 1) and int_in(cargo["admissions"], 1, 1)
            and int_in(cargo["observer_inline_bytes"], 1, 2**32 - 1),
            "expected one admitted legacy cargo range and one own-field request")
    return frame, cargo


def certified_cargo(frame, cargo):
    capture = frame["cargo_field"]
    position = vector(capture["body_position"], 3, "invalid captured physical body center")
    same_vector(cargo["body_position"], position, "admitted legacy presentation position differs from physical body center")
    solid = capture["rounded_cell_solid"]
    require(type(solid) is bool and cargo["rounded_cell_solid"] is solid,
            "independent cargo solid-cell correction differs")
    cell = [math.floor(value + .5) for value in position]
    if solid:
        cell[1] += 1
    natural = cargo["sample"]
    for field in (natural, capture):
        require(field["physical"] is True and field["ready"] is True and int_in(field["state"], 2, 2)
                and int_in(field["packed"], 0, 255) and int_in(field["field_incarnation"], 1, 2**64 - 1)
                and int_in(field["field_revision"], 1, 2**64 - 1),
                "own cargo field is missing current certified Computed/Ready authority")
        require(field["cell"] == cell, "physical cargo uses another cell than its presentation center")
    require(all(natural[key] == capture[key] for key in FIELD_KEYS),
            "natural own-field request disagrees with the current capture authority")
    sky, block = capture["packed"] & 15, capture["packed"] >> 4
    require(sky == 0 and block > 0, "fixed lit room must distinguish cargo's field from the default light")
    return position, cell, (sky, block)


def independently_project_cargo(geometry, frame, position):
    same_vector(frame["physical_size"], PHYSICAL_SIZE, "physical raw_meat profile changed")
    close(frame["ground_scale"], 1., "stock cargo ground presentation scale changed")
    positions = [p for vertices, _ in geometry for p in vertices]
    low = [min(p[i] for p in positions) for i in range(3)]
    high = [max(p[i] for p in positions) for i in range(3)]
    mid = [(a + b) * .5 for a, b in zip(low, high, strict=True)]
    fitting = max(PHYSICAL_SIZE) / max(b - a for a, b in zip(low, high, strict=True))
    vp = vector(frame["view_projection"], 16, "invalid actual ordinary first-person view projection")
    return product(vp, translate(*position), scale(fitting, fitting, fitting), translate(*(-a for a in mid)))


def carry_arm_triangles(cargo, occlusion, width, height):
    first, last = cargo["actor_range"]
    rows = occlusion["body"]
    require(occlusion["body_range"] == [first, last] and len(rows) == last - first > 0,
            "actual world carry arm range is incomplete")
    result = []
    for index, row in enumerate(rows, first):
        require_frame_id(cargo, row, BODY_KEYS, "carry arm body relation")
        require(row["kind"] == "skeletal_mesh" and int_in(row["queue_index"], index, index)
                and int_in(row["mesh_hash"], 1, 2**64 - 1) and int_in(row["issues"], 1, 1)
                and int_in(row["program"], 1, 2**32 - 1) and int_in(row["texture"], 1, 2**32 - 1)
                and int_in(row["submitted_texture"], row["texture"], row["texture"])
                and row["uniforms_present"] is True and row["depth_test"] is True and row["depth_write"] is True
                and row["depth_func"] in (0x0201, 0x0203) and row["face_cull"] is False,
                "unsupported actual world skeletal carry arm issue or depth state")
        positions, indices = row["positions"], row["indices"]
        require(isinstance(positions, list) and len(positions) >= 3 and isinstance(indices, list)
                and len(indices) > 0 and len(indices) % 3 == 0 and int_in(row["index_count"], len(indices), len(indices))
                and all(int_in(i, 0, len(positions) - 1) for i in indices),
                "invalid world carry arm source primitive")
        submitted = vector(row["submitted_mvp"], 16, "invalid world carry arm source matrix")
        mat_close(row["bound_mvp"], submitted, "actual world carry arm bound MVP")
        vertices = [transform(submitted, (*vector(p, 3, "invalid carry arm source position"), 1), 4)
                    for p in positions]
        for i in range(0, len(indices), 3):
            for triangle in clip_triangle(tuple(vertices[j] for j in indices[i:i+3])):
                require(all(v[3] > 0 for v in triangle), "invalid carry arm camera-plane clip")
                a, b, c = [((x / w + 1)*width/2, (y / w + 1)*height/2, z / w) for x, y, z, w in triangle]
                area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
                if abs(area) > 1e-6:
                    result.append((index, (a, b, c, area)))
    return result


def geometry_probes(cargo, body, width, height):
    vertices = [point for _, triangle in cargo for point in triangle[:3]]
    x0 = max(0, math.floor(min(p[0] for p in vertices)))
    y0 = max(0, math.floor(min(p[1] for p in vertices)))
    x1 = min(width, math.ceil(max(p[0] for p in vertices)))
    y1 = min(height, math.ceil(max(p[1] for p in vertices)))
    visible, foremost = {}, {}
    overlapping = 0
    for y in range(y0, y1, 2):
        for x in range(x0, x1, 2):
            point = (x, y)
            item = nearest(cargo, point)
            if item is None or item.margin < PROBE_MARGIN:
                continue
            arm = nearest(body, point)
            if item.depth + DEPTH_TOLERANCE < (arm.depth if arm else 1):
                visible[point] = item
            elif arm:
                overlapping += 1
                if arm.margin >= PROBE_MARGIN and arm.depth + DEPTH_TOLERANCE < item.depth:
                    foremost[point] = (arm, item)
    counts = {"visible": len(visible), "overlapping_source_centers": overlapping,
              "strict_foreground": len(foremost)}
    try:
        selected = [(p, visible[p]) for p in three_spread(visible)]
    except ValueError as error:
        raise ValueError(f"{error}; physical cargo source candidates {counts}") from error
    if not overlapping:
        return selected, None, counts
    require(foremost, f"legacy cargo projects behind world carry arms without a strict foreground control; {counts}")
    control = max(foremost, key=lambda p: min(hit.margin for hit in foremost[p]))
    return selected, (control, *foremost[control]), counts


def verify_capture(report_path, fixture_path):
    raw, raw_fixture = report_path.read_bytes(), fixture_path.read_bytes()
    fixture = json.loads(raw_fixture)
    geometry, hashes = source_assets(fixture, fixture_path.parent)
    frame, cargo = selected_body(json.loads(raw))
    model = Path(fixture["runtime_model_path"])
    require(model.is_absolute() and model.name == "model.gltf" and Path(frame["model_path"]).resolve() == model.resolve(),
            "selected cargo uses another legacy model path")
    position, cell, channels = certified_cargo(frame, cargo)
    pair = tuple(value / 15 for value in channels)
    a0, a1 = cargo["actor_range"]
    c0, c1 = cargo["cargo_range"]
    require(all(type(i) is int for i in (a0, a1, c0, c1)) and 0 <= a0 < a1 <= c0 < c1 and c1 - c0 == 3,
            "physical cargo range must be appended after the world carry-arm range")
    for draw in cargo["primitives"]:
        require_frame_id(cargo, draw, BODY_KEYS, "actual cargo issue")
        same_vector(draw["stamped_sky_block"], pair, "cargo queue stamp differs from its certified own field")
        same_vector(draw["uniform_sky_block"], pair, "bound shader light differs from cargo's certified own field")
    # The old material validator is parameterized here by the independently
    # admitted cargo range, while the separate arm prefix is checked below.
    adapted = dict(cargo, actor_range=[c0, c1], held_range=[c0, c1])
    verify_draws(adapted, geometry, pair, fixture["expected_mesh_hashes"])
    expected_mvp = independently_project_cargo(geometry, frame, position)
    matrix_errors = [mat_close(draw["submitted_mvp"], expected_mvp, "actual legacy cargo presentation MVP")
                     for draw in cargo["primitives"]]

    width, height = EXTENT
    occlusion = cargo["occlusion"]
    require_frame_id(cargo, occlusion, BODY_KEYS, "world carry-arm mask")
    # First-person arm geometry can cross the near plane. Clip it against
    # the homogeneous frustum before assessing any world depth or color.
    body = carry_arm_triangles(cargo, occlusion, width, height)
    projected = [(c0+i, tri) for i, shape in enumerate(geometry)
                 for tri in projected_triangles([shape], [{"mvp": expected_mvp}], width, height)]
    probes, overlap, counts = geometry_probes(projected, body, width, height)

    # Only source triangles, runtime input matrices and body position have
    # selected coordinates. Now check measured depth and then deferred RGB.
    depth = occlusion["depth"]
    require_frame_id(cargo, depth, ("body_id",), "cargo depth body relation")
    require(depth["file"] == DEPTH_FILE, "wrong legacy cargo depth sidecar")
    verify_depth_profile(dict(depth, file=HELD_DEPTH_FILE), occlusion, width, height)
    payload = (report_path.parent / DEPTH_FILE).read_bytes()
    require(len(payload) == depth["bytes"], "world legacy cargo depth payload extent mismatch")
    pixels = [check_world_depth(payload, width, p, source) for p, source in probes]
    control = None
    if overlap:
        point, arm, hidden = overlap
        control = check_world_depth(payload, width, point, arm)
        require(control["observed_depth"] + DEPTH_TOLERANCE < hidden.depth,
                "actual depth cannot distinguish earlier carry-arm surface from cargo")
        control["predicted_cargo_depth"] = hidden.depth

    require(frame["file"] == "raw_meat-grabbed.png", "unexpected grabbed-stage framebuffer PNG name")
    png = (report_path.parent / frame["file"]).read_bytes()
    pw, ph, rgba = decode_png_rgba(png)
    require((pw, ph) == EXTENT, "legacy cargo RGB framebuffer extent mismatch")
    gain = creature_gain_from_pair(pair, cargo["environment"])
    expected = reference_rgba(TEXEL, gain)
    for row in pixels:
        x, gl_y = row["pixel_gl"]
        y = height - 1 - gl_y
        i = (y * width + x) * 4
        actual = list(rgba[i:i + 4])
        row.update(pixel_png=[x, y], actual_rgba=actual,
                   match=actual[3] == expected[3] and all(abs(a-b) <= RGB_TOLERANCE
                   for a, b in zip(actual[:3], expected[:3], strict=True)))
    return {"passed": all(row["match"] for row in pixels), "identity": {key: cargo[key] for key in BODY_KEYS},
            "own_cell": cell, "channels": channels, "own_field": cargo["sample"], "field_gain": gain,
            "actor_range": [a0, a1], "cargo_range": [c0, c1], "body_issues": len(occlusion["body"]),
            "cargo_issues": len(cargo["primitives"]), "max_source_matrix_error": max(matrix_errors),
            "source_candidates": counts, "visible_probes": pixels, "foreground_control": control,
            "expected_rgba": expected, "thresholds": {"margin": PROBE_MARGIN, "separation": PROBE_SEPARATION,
            "matrix": FP_MVP_TOLERANCE, "depth": DEPTH_TOLERANCE, "rgb": RGB_TOLERANCE},
            "inputs": {"report_sha256": sha256(raw), "fixture_sha256": sha256(raw_fixture),
                       "depth_sha256": sha256(payload), "capture_png_sha256": sha256(png), "asset_sha256": hashes},
            "scope": "One native first-person displayed physical legacy cargo body after ordinary V grab. Other routes remain separate."}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", required=True, type=Path)
    parser.add_argument("--fixture", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        result = verify_capture(args.report, args.fixture)
    except (OSError, ValueError, KeyError, TypeError, IndexError, OverflowError, struct.error, zlib.error) as error:
        result = {"passed": False, "error": str(error)}
    result["schema"] = "native-legacy-physical-cargo-reference.v1"
    with args.output.open("x", encoding="utf-8") as output:
        output.write(json.dumps(result, indent=2) + "\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
