"""Check held-item RGB at source-visible positions in the actual carrier scene."""

import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path
import struct
import zlib

from engine_fp_tool_depth_readback_state import verify_errors, verify_state
from engine_legacy_fp_reference import (
    ASSET_FILES, decode_png_rgba, int_in, projected_triangles, read_legacy_geometry, require, sha256,
)
from engine_legacy_held_carrier_reference import (
    EXTENT, FRAME_KEYS, ITEM, REQUEST, TEXEL, certified_target, creature_gain_from_pair,
    require_frame_id, verify_draws, verify_easing,
)
from engine_legacy_loose_reference import (
    ORIGINAL_ASSET_SHA256, RGB_TOLERANCE, reference_rgba, vector,
)
from engine_modern_fp_tool_occlusion import DEPTH_TOLERANCE, FP_MVP_TOLERANCE, mat_close
from engine_modern_fp_tool_reference import PROBE_MARGIN, PROBE_SEPARATION


OCCLUSION_REQUEST = {**REQUEST, "require_legacy_held_carrier_occlusion": True}
DEPTH_FILE = "tp-held-carrier.depth-f32"
DEPTH_STAGE = "post-world-pre-gui"
PACK_FIELDS = {"read_framebuffer", "pixel_pack_buffer", "pack_alignment", "pack_row_length",
               "pack_skip_rows", "pack_skip_pixels", "pack_swap_bytes"}
OBSERVATION_KEYS = (*FRAME_KEYS, "item_instance", "capture_sequence")


@dataclass(frozen=True)
class Hit:
    depth: float
    margin: float
    queue_index: int


def verify_field_prefix(report, fixture, fixture_path):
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
    require(all(len(indices) == 36 for _, indices in geometry), "expected three retained legacy primitives")

    request = report["request"]
    require(report["passed"] is True and request == OCCLUSION_REQUEST and request["pin_actor"] is False
            and request["require_legacy_held_carrier"] is True
            and request["require_legacy_held_carrier_occlusion"] is True and len(report["frames"]) == 1,
            "report does not exercise the one unchanged unpinned TP front fixture with occlusion")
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
            "actual held issue uses another runtime model path")
    cell, channels, target = certified_target(frame, audit)
    eased = verify_easing(audit["presentation"], target)
    held_draws = verify_draws(audit, geometry, eased, fixture["expected_mesh_hashes"])
    expected = {"carrier_cell": cell, "carrier_channels": channels, "target": target, "eased": eased,
                "gain": creature_gain_from_pair(eased, audit["environment"]), "asset_sha256": hashes}
    return frame, audit, geometry, held_draws, expected


def body_source_triangles(audit, occlusion, width, height):
    first = audit["actor_range"][0]
    held_start, held_end = audit["held_range"]
    require(occlusion["body_range"] == [first, held_start] and held_end == audit["actor_range"][1],
            "unaccounted prefix or tail of the selected carrier range")
    body = occlusion["body"]
    require(0 < len(body) == held_start - first, "missing actually issued rigid carrier body prefix")
    triangles = []
    for index, row in enumerate(body, first):
        require_frame_id(occlusion, row, OBSERVATION_KEYS, "body issue")
        kind = row["kind"]
        require(kind in ("skeletal_mesh", "textured_part") and int_in(row["queue_index"], index, index)
                and int_in(row["mesh_hash"], int(kind == "skeletal_mesh"), (2**64 - 1 if kind == "skeletal_mesh" else 0))
                and int_in(row["issues"], 1, 1) and row["uniforms_present"] is True
                and int_in(row["program"], 1, 2**32 - 1) and int_in(row["texture"], 1, 2**32 - 1)
                and int_in(row["submitted_texture"], row["texture"], row["texture"]),
                "invalid or ambiguous actual rigid body issue identity")
        require(row["depth_test"] is True and row["depth_write"] is True
                and row["depth_func"] in (0x0201, 0x0203) and type(row["face_cull"]) is bool
                and row["cull_face_mode"] in (0x0404, 0x0405) and row["front_face"] in (0x0900, 0x0901),
                "unsupported carrier body depth or face state")
        positions, indices = row["positions"], row["indices"]
        require(isinstance(positions, list) and len(positions) >= 3 and isinstance(indices, list)
                and int_in(row["index_count"], len(indices), len(indices)) and len(indices) > 0
                and len(indices) % 3 == 0 and all(int_in(i, 0, len(positions) - 1) for i in indices),
                "invalid carrier body source triangle input")
        for position in positions:
            vector(position, 3, "nonfinite carrier body source position")
        submitted = vector(row["submitted_mvp"], 16, "invalid carrier body upstream matrix")
        mat_close(row["bound_mvp"], submitted, f"body[{index}] actual bound MVP")
        for triangle in projected_triangles([(positions, indices)], [{"mvp": submitted}], width, height):
            front = (triangle[3] > 0) == (row["front_face"] == 0x0901)
            culled = row["face_cull"] and front == (row["cull_face_mode"] == 0x0404)
            if not culled:
                triangles.append((index, triangle))
    require(triangles, "no projected rigid carrier source triangles")
    return triangles


def nearest(triangles, pixel):
    x, y = pixel
    result = None
    for index, (a, b, c, area) in triangles:
        dx, dy = x + .5 - a[0], y + .5 - a[1]
        v = (dx * (c[1] - a[1]) - dy * (c[0] - a[0])) / area
        w = ((b[0] - a[0]) * dy - (b[1] - a[1]) * dx) / area
        u = 1 - v - w
        margin = min(u, v, w)
        if margin < 0:
            continue
        depth = (1 + u * a[2] + v * b[2] + w * c[2]) * .5
        if result is None or depth < result.depth:
            result = Hit(depth, margin, index)
    return result


def three_spread(visible):
    require(visible, "no independently visible strict held pixels")
    selected = [max(visible, key=lambda p: visible[p].margin)]
    limit = PROBE_SEPARATION**2

    def distance2(a, b):
        return (a[0] - b[0])**2 + (a[1] - b[1])**2

    while len(selected) < 3:
        distances = {p: min(distance2(p, q) for q in selected) for p in visible}
        candidate = max(distances, key=distances.get)
        if distances[candidate] < limit:
            break
        selected.append(candidate)
    else:
        return selected

    # Same bounded fallback as the loose-item selector. At a greedy failure
    # every point is inside a 24px disk of at most two existing samples. The
    # step-two grid bounds this graph to at most two 25*25 squares.
    points = list(visible)
    neighbors = [0] * len(points)
    for i, a in enumerate(points):
        for j in range(i + 1, len(points)):
            if distance2(a, points[j]) >= limit:
                neighbors[i] |= 1 << j
                neighbors[j] |= 1 << i
    for i in range(len(points)):
        remaining = neighbors[i] & ~((1 << (i + 1)) - 1)
        while remaining:
            j_bit = remaining & -remaining
            remaining ^= j_bit
            j = j_bit.bit_length() - 1
            candidates = remaining & neighbors[j]
            if candidates:
                k = (candidates & -candidates).bit_length() - 1
                return [points[i], points[j], points[k]]
    raise ValueError("fewer than three spread independently visible strict held pixels")


def choose_probes(held, body, width, height):
    vertices = [v for _, triangle in held for v in triangle[:3]]
    low_x = max(0, math.floor(min(v[0] for v in vertices)))
    high_x = min(width, math.ceil(max(v[0] for v in vertices)))
    low_y = max(0, math.floor(min(v[1] for v in vertices)))
    high_y = min(height, math.ceil(max(v[1] for v in vertices)))
    visible, foreground = {}, {}
    for y in range(low_y, high_y, 2):
        for x in range(low_x, high_x, 2):
            pixel = (x, y)
            item = nearest(held, pixel)
            if item is None or item.margin < PROBE_MARGIN:
                continue
            carrier = nearest(body, pixel)
            if item.depth + DEPTH_TOLERANCE < (carrier.depth if carrier else 1):
                visible[pixel] = item
            elif carrier and carrier.margin >= PROBE_MARGIN and carrier.depth + DEPTH_TOLERANCE < item.depth:
                foreground[pixel] = (carrier, item)
    counts = {"visible": len(visible), "foreground": len(foreground)}
    try:
        rgb = [(p, visible[p]) for p in three_spread(visible)]
    except ValueError as error:
        raise ValueError(f"{error}; source candidates {counts}") from error
    require(foreground, f"no independently predicted earlier rigid body foreground control; source candidates {counts}")
    control = max(foreground, key=lambda p: min(hit.margin for hit in foreground[p]))
    return rgb, (control, *foreground[control]), counts


def verify_depth_profile(depth, occlusion, width, height):
    require_frame_id(occlusion, depth, OBSERVATION_KEYS, "world depth")
    require(depth["stage"] == DEPTH_STAGE and depth["file"] == DEPTH_FILE
            and depth["format"] == "f32-le-bottom-up" and int_in(depth["float_bytes"], 4, 4)
            and int_in(depth["bytes"], width * height * 4, width * height * 4)
            and depth["viewport"] == [0, 0, width, height]
            and int_in(depth["framebuffer"], 0, 0) and int_in(depth["read_framebuffer"], 0, 0)
            and int_in(depth["context_profile_mask"], 1, 2**31 - 1) and depth["context_profile_mask"] & 1
            and depth["context_core"] is True and int_in(depth["depth_bits"], 24, 24)
            and int_in(depth["component_type"], 0x8C17, 0x8C17) and int_in(depth["samples"], 0, 0)
            and int_in(depth["sample_buffers"], 0, 0) and depth["depth_range"] == [0, 1]
            and depth["clear_depth"] == 1, "unsupported world depth profile or payload")
    errors = depth["gl_errors"]
    require(set(errors) == {"prior", "profile"}, "missing actual world depth GL query groups")
    for key in ("prior", "profile"):
        verify_errors(errors[key], [], f"world depth {key}")
    readback = depth["readback"]
    before = readback["before"]
    require(set(before) == PACK_FIELDS and before["read_framebuffer"] == depth["read_framebuffer"]
            and all(type(value) is int and value >= 0 for value in before.values())
            and before["pack_alignment"] in (1, 2, 4, 8) and before["pack_swap_bytes"] in (0, 1),
            "incomplete original world read FBO, PBO or five PACK fields")
    verify_state(readback, before, [])


def check_world_depth(payload, width, pixel, source):
    x, y = pixel
    actual, = struct.unpack_from("<f", payload, (y * width + x) * 4)
    require(0 <= actual <= 1 and abs(actual - source.depth) <= DEPTH_TOLERANCE,
            f"same-frame world D24 depth differs at bottom-left pixel {pixel}, queue index {source.queue_index}: "
            f"observed {actual:.10g}, expected {source.depth:.10g}, tolerance {DEPTH_TOLERANCE:.10g}")
    return {"pixel_gl": pixel, "queue_index": source.queue_index, "margin": source.margin,
            "expected_depth": source.depth, "observed_depth": actual}


def verify_capture(report_path, fixture_path):
    raw, raw_fixture = report_path.read_bytes(), fixture_path.read_bytes()
    fixture = json.loads(raw_fixture)
    frame, audit, geometry, held_draws, expected = verify_field_prefix(json.loads(raw), fixture, fixture_path)
    occlusion = audit["occlusion"]
    ids = {key: audit[key] for key in (*FRAME_KEYS, "item_instance")}
    ids["capture_sequence"] = frame["capture_sequence"]
    require_frame_id(ids, occlusion, OBSERVATION_KEYS, "foreground receipt")
    width, height = EXTENT
    body = body_source_triangles(audit, occlusion, width, height)
    held = [(audit["held_range"][0] + i, triangle) for i, (source, draw) in enumerate(zip(geometry, held_draws, strict=True))
            for triangle in projected_triangles([source], [draw], width, height)]
    probes, (hidden_pixel, carrier_hit, hidden_held), counts = choose_probes(held, body, width, height)

    # The source geometry fully determined every coordinate above. Neither
    # measured depth nor color is consulted in selection or ownership.
    depth = occlusion["depth"]
    verify_depth_profile(depth, occlusion, width, height)
    payload = (report_path.parent / DEPTH_FILE).read_bytes()
    require(len(payload) == depth["bytes"], "same-frame world depth payload extent mismatch")
    visible_depth = [check_world_depth(payload, width, p, source) for p, source in probes]
    foreground_depth = check_world_depth(payload, width, hidden_pixel, carrier_hit)
    require(foreground_depth["observed_depth"] + DEPTH_TOLERANCE < hidden_held.depth,
            "actual D24 does not distinguish the earlier body foreground from the held surface")
    foreground_depth["predicted_held_depth"] = hidden_held.depth

    require(frame["file"] == f"{ITEM}.png", "capture PNG must have the fixture's exact name")
    png = (report_path.parent / frame["file"]).read_bytes()
    pw, ph, rgba = decode_png_rgba(png)
    require((pw, ph) == EXTENT, "capture PNG extent mismatch")
    reference = reference_rgba(TEXEL, expected["gain"])
    for row in visible_depth:
        x, y_gl = row["pixel_gl"]
        y_png = height - 1 - y_gl
        offset = (y_png * width + x) * 4
        actual = list(rgba[offset:offset + 4])
        row.update(pixel_png=[x, y_png], actual_rgba=actual, match=actual[3] == reference[3]
                   and all(abs(a - b) <= RGB_TOLERANCE for a, b in zip(actual[:3], reference[:3], strict=True)))
    return {"passed": all(row["match"] for row in visible_depth), "identity": ids,
            "creature_generation": audit["creature_generation"], "certified_field": audit["sample"],
            "field_reference": expected, "actor_range": audit["actor_range"], "held_range": audit["held_range"],
            "actual_body_issues": len(occlusion["body"]), "actual_held_issues": len(held_draws),
            "eligible_source_centers": counts, "visible_probes": visible_depth, "foreground_control": foreground_depth,
            "expected_rgba": reference, "matrix_tolerance": FP_MVP_TOLERANCE,
            "depth_tolerance": DEPTH_TOLERANCE, "rgb_tolerance": RGB_TOLERANCE,
            "inputs": {"report_sha256": sha256(raw), "fixture_sha256": sha256(raw_fixture),
                       "depth_sha256": sha256(payload), "capture_png_sha256": sha256(png)},
            "scope": "One natural TP held item and its actual source-derived carrier foreground in R2.",
            "open": ["The cause of the specific historical R1 pixel", "Source-only pose history and body shading",
                     "Other consumers and broader S5.04/S0-S6 matrices"]}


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
    result["schema"] = "native-legacy-held-carrier-occlusion-reference.v1"
    with args.output.open("x", encoding="utf-8") as output:
        output.write(json.dumps(result, indent=2) + "\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
