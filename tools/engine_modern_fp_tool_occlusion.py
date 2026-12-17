"""Independent idle FP tool/arm pose and depth reference for the fixed tool rooms."""

import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path
import struct

from engine_modern_fp_tool_reference import (
    ITEM, PROBE_MARGIN, PROBE_SEPARATION, RGB_TOLERANCE, ROOM_LEVELS, TEXEL,
    authored_asset, cross, normal_columns, numbers, read_png_rgba, reference_rgba,
    require, sha256, transform, unit, verify_draws, verify_field,
)


ROOT = Path(__file__).resolve().parents[1]
ARM_REL = Path("models/creatures/human/appearance/male_short.geo.json")
ARM_SHA = "a9941d73ce3f369721db98697f5009526e4cf5a7b9c03b623968bdcab299ff96"
TOOL_DEF_SHA = "28b79aef86306077ec405869d1e5dc64f75b0611ce696fcf94550abb2f4d60ff"
ARM_GEOMETRY = "geometry.zombie.v1.8"
EXTENT = (1600, 900)
FP_MVP_TOLERANCE = 128 * 2**-23
DEPTH_TOLERANCE = FP_MVP_TOLERANCE + 4 / (2**24 - 1)
GL_PROFILE_QUERY_GROUPS = {
    "viewport_and_fbos", "context_profile", "depth_bits", "component_type",
    "depth_and_raster_state", "polygon_mode",
}

# An authored nondegenerate cube has six faces. No culling or depth discard
# applies to this fixed shader. The UV split only duplicates the face vertices.
CUBE_POSITIONS = tuple((x, y, z) for z in (-.5, .5) for y in (-.5, .5) for x in (-.5, .5))
CUBE_INDICES = tuple(i for a, b, c, d in ((0, 1, 2, 3), (4, 5, 6, 7),
                                         (0, 2, 4, 6), (1, 3, 5, 7),
                                         (0, 1, 4, 5), (2, 3, 6, 7))
                     for i in (a, b, c, c, b, d))


def read_pinned(path, expected):
    data = path.read_bytes()
    require(sha256(data) == expected, f"source SHA-256 mismatch: {path}")
    return data


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def product(*matrices):
    result, *rest = matrices
    for matrix in rest:
        result = tuple(value for col in range(0, 16, 4)
                       for value in transform(result, matrix[col:col + 4], 4))
    return result


def translate(x, y, z):
    return (1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1)


def scale(x, y, z):
    return (x, 0, 0, 0, 0, y, 0, 0, 0, 0, z, 0, 0, 0, 0, 1)


def rotate(axis, degrees):
    angle = math.radians(degrees)
    c, s = math.cos(angle), math.sin(angle)
    if axis == "x":
        return (1, 0, 0, 0, 0, c, s, 0, 0, -s, c, 0, 0, 0, 0, 1)
    if axis == "y":
        return (c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1)
    return (c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)


def euler(angles):
    return product(*(rotate(axis, angle) for axis, angle in zip("xyz", angles, strict=True)))


def view_projection(width, height):
    forward = unit((.05, -.15, -1))
    side = unit(cross(forward, (0, 1, 0)))
    up = cross(side, forward)
    view = tuple(value for n in range(3) for value in (side[n], up[n], -forward[n], 0)) + (0, 0, 0, 1)
    fov, near, far = math.radians(72), .05, 10
    f = 1 / math.tan(fov / 2)
    perspective = (f * height / width, 0, 0, 0, 0, f, 0, 0,
                   0, 0, (far + near) / (near - far), -1,
                   0, 0, 2 * near * far / (near - far), 0)
    return product(perspective, view)


def mat_close(actual, expected, label):
    actual = numbers(actual, 16, label)
    maximum = max(abs(a - b) for a, b in zip(actual, expected, strict=True))
    require(maximum <= FP_MVP_TOLERANCE, f"{label} exceeds fixed float32 error bound")
    return maximum


def bounds(cubes, relative_to):
    low = tuple(min(origin[i] for origin, _ in cubes) - relative_to[i] for i in range(3))
    high = tuple(max(origin[i] + extent[i] for origin, extent in cubes) - relative_to[i] for i in range(3))
    return low, high


def sub(a, b):
    return tuple(x - y for x, y in zip(a, b, strict=True))


def in_blocks(value, name):
    return tuple(x / 16 for x in numbers(value, 3, name))


def arm_source(raw, hand):
    bone_list = raw[ARM_GEOMETRY]["bones"]
    bones = {bone["name"]: bone for bone in bone_list}
    require(len(bones) == len(bone_list), "duplicate arm skeleton bone")

    def chain(name):
        result = []
        while name:
            require(name in bones and name not in result, "invalid arm parent chain")
            bone = bones[name]
            require(not bone.get("rotation") and not bone.get("bind_pose_rotation"),
                    "unsupported rotation in fixed idle arm skeleton")
            result.append(name)
            name = bone.get("parent")
        return result

    shoulder = hand + "Arm"
    palm = hand + "Item"
    shoulder_pivot = in_blocks(bones[shoulder]["pivot"], "shoulder pivot")
    selected = []
    for bone in bone_list:
        # Other species bones need not meet the fixed arm branch.
        names = set()
        name = bone["name"]
        while name:
            require(name in bones and name not in names, "invalid arm source parent")
            names.add(name)
            name = bones[name].get("parent")
        if shoulder not in names:
            continue
        chain(bone["name"])
        for i, cube in enumerate(bone.get("cubes", [])):
            require(set(cube) == {"origin", "size", "uv"}, "unsupported arm cube shape")
            origin = in_blocks(cube["origin"], "arm cube origin")
            extent = in_blocks(cube["size"], "arm cube size")
            require(min(extent) > 0, "degenerate source arm cube")
            selected.append((bone["name"], i, origin, extent))
    require([(bone, i) for bone, i, _, _ in selected] ==
            [(shoulder, 0), (hand + "Forearm", 0), (hand + "Forearm", 1)],
            "unexpected source bone or cube count")
    low, high = bounds([(a, b) for _, _, a, b in selected], shoulder_pivot)
    fit_scale = .63 / (high[1] - low[1])
    fit_center = ((low[0] + high[0]) / 2, high[1], (low[2] + high[2]) / 2)
    fit = product(scale(fit_scale, fit_scale, fit_scale), translate(*(-x for x in fit_center)))
    palm_pivot = in_blocks(bones[palm]["pivot"], "palm anchor")
    source_bone = next(name for name in chain(palm) if bones[name].get("cubes"))
    low, high = bounds([(a, b) for name, _, a, b in selected if name == source_bone], palm_pivot)
    anchor = ((low[0] + high[0]) / 2, low[1] + .15 * (high[1] - low[1]), low[2] - .04)
    into_arm = sub(palm_pivot, shoulder_pivot)
    socket = transform(fit, (*(x + y for x, y in zip(into_arm, anchor, strict=True)), 1), 3)
    # The first-person left hand has one mirror in the root and one in the arm draw.
    arm_cubes = [
        (name, i, product(
            fit, translate(*(x + d / 2 - p for x, d, p in zip(origin, extent, shoulder_pivot, strict=True))),
            scale(*extent)))
        for name, i, origin, extent in selected
    ]
    return socket, arm_cubes


def source_pose(raw_arm, definition, gltf, geometry, motion, width, height):
    require(motion["use_held"] is False and motion["offhand_active"] is False
            and motion["authored_bow"] is False
            and all(motion[n] == 0 for n in ("carry_hands", "use_phase", "bow_charge", "bow_weight", "throw_charge"))
            and motion["dig"] < 0 and (motion["has_animation"] is False or motion["animation"] < 0),
            "unsupported non-idle first-person pose")
    wx, wy = numbers(motion["wield_offset"], 2, "raw wield motion")
    phase = numbers((motion["bob_phase"],), 1, "raw walk bob phase")[0]
    bx, by = .008 * math.sin(phase), .006 * math.sin(2 * phase)
    require(all(abs(a - b) <= FP_MVP_TOLERANCE
                for a, b in zip(numbers(motion["bob"], 2, "applied bob"), (bx, by), strict=True)),
            "applied bob disagrees with its source phase")
    vp = view_projection(width, height)
    pose = gltf["extras"]["presentation"]
    arm_rows = []
    right_root = right_socket = None
    for hand, sign in (("right", 1), ("left", -1)):
        socket, cubes = arm_source(raw_arm, hand)
        root = product(translate(sign * (.40 + wx + bx), -.78 + wy + by, -.30),
                       rotate("x", 88), rotate("y", sign * 6))
        if hand == "right":
            root = product(translate(*numbers(pose["fp_hand_offset"], 3, "authored hand offset")), root)
            palm = transform(root, (*socket, 1), 3)
            root = product(translate(*palm), euler(pose.get("fp_arm_euler_deg", (0, 0, 0))),
                           translate(*(-value for value in palm)), root)
            right_root, right_socket = root, socket
        arm_rows.extend((hand, name, ordinal, product(vp, root, local))
                        for name, ordinal, local in cubes)
    positions = [point for primitive in geometry for point in primitive[0]]
    extent = max(max(p[axis] for p in positions) - min(p[axis] for p in positions) for axis in range(3))
    visual = definition["visual"]
    tool_scale = .95 / extent * .85 * visual["wield_scale"] * visual["presentations"]["fp_scale"] * pose["fp_scale"]
    item = product(right_root, translate(*right_socket), rotate("x", 28), rotate("x", -90),
                   euler(pose["fp_euler_deg"]), scale(tool_scale, tool_scale, tool_scale),
                   translate(*(-value for value in pose["right_grip"])))
    return arm_rows, item, product(vp, item)


def verify_pose(audit, poses):
    arms, model, mvp = poses
    observed = audit["occlusion"]["arms"]
    require(len(observed) == len(arms) == 6, "six authored arm cube issues are required")
    errors = []
    for actual, (hand, bone, cube, expected) in zip(observed, arms, strict=True):
        require((actual["hand"], actual["bone"], actual["cube"]) == (hand, bone, cube)
                and actual["indices"] == len(CUBE_INDICES) and actual["mesh_hash"] > 0
                and actual["program"] > 0 and actual["texture"] > 0 and actual["mvp_location"] >= 0,
                "issued arm bone/cube source identity mismatch")
        errors.append(mat_close(actual["bound_mvp"], expected, f"{hand} {bone}[{cube}] bound MVP"))
    for actual in audit["primitives"]:
        errors.append(mat_close(actual["model"], model, "tool bound model"))
        errors.append(mat_close(actual["mvp"], mvp, "tool bound MVP"))
    return max(errors)


def clip_triangle(vertices):
    """Clip homogeneous positions and carry pre-divide vertex varyings."""
    polygon = list(vertices)
    for axis in range(3):
        for sign in (-1, 1):
            if not polygon:
                return []
            output = []
            a = polygon[-1]
            da = a[3] + sign * a[axis]
            for b in polygon:
                db = b[3] + sign * b[axis]
                if (da >= 0) != (db >= 0):
                    t = da / (da - db)
                    output.append(tuple(x + t * (y - x) for x, y in zip(a, b, strict=True)))
                if db >= 0:
                    output.append(b)
                a, da = b, db
            polygon = output
    return [(polygon[0], polygon[i], polygon[i + 1]) for i in range(1, len(polygon) - 1)]


@dataclass
class Hit:
    depth: float
    margin: float
    primitive: int
    triangle: tuple
    weights: tuple

    def perspective(self, start):
        weights = tuple(w * t[3] for w, t in zip(self.weights, self.triangle, strict=True))
        return tuple(sum(t[i] * w for t, w in zip(self.triangle, weights, strict=True)) / sum(weights)
                     for i in range(start, start + 3))


def raster(vertices, indices, width, height, primitive, hits):
    for first in range(0, len(indices), 3):
        for clipped in clip_triangle(tuple(vertices[i] for i in indices[first:first + 3])):
            require(all(v[3] > 0 for v in clipped), "degenerate camera-plane clip")
            a, b, c = triangle = tuple(((x / w + 1) * width / 2, (y / w + 1) * height / 2,
                                         (z / w + 1) / 2, 1 / w, *attrs) for x, y, z, w, *attrs in clipped)
            bx, by, cx, cy = b[0] - a[0], b[1] - a[1], c[0] - a[0], c[1] - a[1]
            area = bx * cy - by * cx
            if abs(area) < 1e-8:
                continue
            left = max(0, math.floor(min(v[0] for v in triangle)))
            bottom = max(0, math.floor(min(v[1] for v in triangle)))
            right = min(width, math.ceil(max(v[0] for v in triangle)))
            top = min(height, math.ceil(max(v[1] for v in triangle)))
            for y in range(bottom + bottom % 2, top, 2):
                for x in range(left + left % 2, right, 2):
                    dx, dy = x + .5 - a[0], y + .5 - a[1]
                    v, w = (dx * cy - dy * cx) / area, (bx * dy - by * dx) / area
                    weights = (1 - v - w, v, w)
                    margin = min(weights)
                    if margin < 0:
                        continue
                    depth = sum(t[2] * weight for t, weight in zip(triangle, weights, strict=True))
                    previous = hits.get((x, y))
                    if previous is None or depth < previous.depth:
                        hits[x, y] = Hit(depth, margin, primitive, triangle, weights)


def reference_depth(width, height, geometry, poses):
    arms, model, tool_mvp = poses
    right, left, tool = {}, {}, {}
    for hand, _, _, mvp in arms:
        vertices = tuple(transform(mvp, (*p, 1), 4) for p in CUBE_POSITIONS)
        raster(vertices, CUBE_INDICES, width, height, -1, right if hand == "right" else left)
    columns = normal_columns(model)
    for i, (xyz, normals, indices, _) in enumerate(geometry):
        vertices = tuple((*transform(tool_mvp, (*p, 1), 4), *transform(model, (*p, 1), 3),
                          *(sum(columns[col][row] * n[col] for col in range(3)) for row in range(3)))
                         for p, n in zip(xyz, normals, strict=True))
        raster(vertices, indices, width, height, i, tool)
    return right, tool, left


def select_visible_and_occluded(right, tool, left):
    def depth(hits, pixel):
        hit = hits.get(pixel)
        return hit.depth if hit else 1.0

    visible = {
        pixel: hit for pixel, hit in tool.items()
        if hit.margin >= PROBE_MARGIN and
        hit.depth + DEPTH_TOLERANCE < min(depth(right, pixel), depth(left, pixel))
    }
    require(visible, "no independently visible strict tool pixels")
    selected = [max(visible, key=lambda pixel: (visible[pixel].margin, pixel))]
    while len(selected) < 3:
        def distance(pixel):
            return min((pixel[0] - x) ** 2 + (pixel[1] - y) ** 2 for x, y in selected)

        candidate = max(visible, key=lambda pixel: (distance(pixel), pixel))
        require(distance(candidate) >= PROBE_SEPARATION**2,
                "fewer than three spread independently visible tool probes")
        selected.append(candidate)
    occluded = [
        pixel for pixel in right.keys() & tool.keys()
        if min(right[pixel].margin, tool[pixel].margin) >= PROBE_MARGIN
        and right[pixel].depth + DEPTH_TOLERANCE < min(tool[pixel].depth, depth(left, pixel))
    ]
    require(occluded, "no independent foreground arm/tool depth control could be selected")
    hidden = max(occluded, key=lambda pixel: (min(right[pixel].margin, tool[pixel].margin), pixel))
    return selected, hidden


def verify_core_polygon_mode(row):
    profile = row["context_profile_mask"]
    raw = row["polygon_mode_raw_slots"]
    require(type(profile) is int and profile & 1 and row["context_core"] is True,
            "actual OpenGL core context required")
    require(isinstance(raw, list) and len(raw) == 2 and all(type(value) is int for value in raw)
            and row["polygon_mode"] == raw[0] == 0x1B02,
            "actual OpenGL core polygon mode must be GL_FILL")


def depth_stages(audit, folder, width, height):
    stages = audit["occlusion"]["stages"]
    require(len(stages) == 2, "two depth stages are required")
    result = []
    for row, (stage, filename, arms) in zip(stages, (
            ("right-arm", "fp-right-arm.depth-f32", 3),
            ("full-viewmodel", "fp-full.depth-f32", 6)), strict=True):
        require((row["stage"], row["file"], row["arm_issue_count"]) == (stage, filename, arms)
                and row["capture_sequence"] == audit["audit_sequence"]
                and row["streaming_frame_epoch"] == audit["streaming_frame_epoch"],
                "stale or out-of-order arm depth receipt")
        verify_core_polygon_mode(row)
        errors = row["gl_errors"]
        require(set(errors) == GL_PROFILE_QUERY_GROUPS | {"prior"}
                and all(errors[group] == [] for group in GL_PROFILE_QUERY_GROUPS)
                and isinstance(errors["prior"], list) and len(errors["prior"]) < 16
                and all(type(error) is int and error > 0 for error in errors["prior"]),
                "depth profile GL query failed or was not recorded")
        require(row["viewport"] == [0, 0, width, height]
                and row["framebuffer"] == row["read_framebuffer"] == 0
                and row["format"] == "f32-le-bottom-up" and row["bytes"] == width * height * 4
                and row["depth_bits"] == 24 and row["component_type"] == 0x8C17
                and row["samples"] == 0 and row["sample_buffers"] == 0
                and row["depth_range"] == [0, 1] and row["clear_depth"] == 1
                and row["depth_func"] == 0x0201 and row["depth_test"] is True
                and row["depth_write"] is True
                and all(row[key] is False for key in
                        ("face_cull", "scissor", "stencil", "depth_clamp", "polygon_offset")),
                "unsupported desktop depth format or GL state")
        require(row["payload_capacity"] == width * height and row["float_bytes"] == 4
                and row["vector_inline_bytes"] == 24 and row["requested_buffer_bytes"] == row["bytes"] + 39,
                "depth staging owner allocation does not match the pinned Windows Release profile")
        data = (folder / filename).read_bytes()
        require(len(data) == row["bytes"], "depth payload extent mismatch")
        result.append(data)
    return result


def check_depth(pixel, width, stages, expected_right, expected_final):
    x, y = pixel
    values = [struct.unpack_from("<f", stage, (y * width + x) * 4)[0] for stage in stages]
    expected = (expected_right, expected_final)
    require(all(0.0 <= a <= 1.0 and abs(a - b) <= DEPTH_TOLERANCE
                for a, b in zip(values, expected, strict=True)),
            f"independent arm/tool depth mismatch at bottom-left pixel {pixel}")
    return {"expected": expected, "actual": values}


def verify_capture(report_path, fixture_path):
    report, fixture = load(report_path), load(fixture_path)
    request = report["request"]
    room = request["light"]
    width, height = EXTENT
    require(fixture["schema"] == "modern-fp-tool-reference-fixture.v1" and fixture["item"] == ITEM
            and fixture["extent"] == [width, height] and fixture["expected_texel"] == list(TEXEL),
            "unexpected preregistered tool fixture")
    require(report["passed"] is True and request["pin_actor"] is False
            and request["require_modern_fp_tool"] is True and request["require_fp_tool_occlusion"] is True
            and request["ids"] == [ITEM] and request["interaction"] == "" and request["perspective"] == "first"
            and request["hand"] == "right" and request["subject"] == "item" and room in ROOM_LEVELS
            and [request["width"], request["height"]] == [width, height] and len(report["frames"]) == 1,
            "unexpected fixed viewmodel occlusion run profile")
    frame, = report["frames"]
    audit = frame["modern_fp_tool"]
    at = Path(fixture["asset_root"]).resolve()
    require(frame["id"] == frame["active_item"] == audit["id"] == ITEM and audit["hand"] == "right"
            and frame["file"] == f"{ITEM}.png" and frame["stage"] == "static" and frame["carry_hands"] == 0
            and Path(audit["model_path"]).resolve() == at / "model.gltf",
            "wrong equipped tool or resolved model path")
    geometry = authored_asset(at, fixture["asset_sha256"])
    occlusion = audit["occlusion"]
    arm_path = Path(occlusion["arm_directory"]) / occlusion["arm_file"]
    require(occlusion["species"] == "human" and occlusion["backend"] == "bone_skeleton"
            and occlusion["has_arm_source"] is True and occlusion["appearance"] == "male/short/chestnut"
            and occlusion["geometry"] == ARM_GEOMETRY and arm_path.resolve() == ROOT / "bin" / ARM_REL,
            "effective authored arm source/backend does not match preregistration")
    raw_arm = json.loads(read_pinned(arm_path, ARM_SHA))
    read_pinned(ROOT / ARM_REL, ARM_SHA)
    definition = json.loads(read_pinned(ROOT / "content/items/wood_pickaxe.json", TOOL_DEF_SHA))
    gain = verify_field(frame, audit, room)
    direction = verify_draws(audit, geometry, gain)
    poses = source_pose(raw_arm, definition, load(at / "model.gltf"), geometry, occlusion["motion"], width, height)
    matrix_error = verify_pose(audit, poses)
    right, tool, left = reference_depth(width, height, geometry, poses)
    visible, hidden = select_visible_and_occluded(right, tool, left)

    # Neither the visible probes nor the foreground control reads any observed pixel or depth.
    stages = depth_stages(audit, report_path.parent, width, height)
    hidden_depth = check_depth(hidden, width, stages, right[hidden].depth, right[hidden].depth)
    png = report_path.parent / frame["file"]
    png_width, png_height, rgba = read_png_rgba(png)
    require((png_width, png_height) == (width, height), "normal PNG extent mismatch")
    probes = []
    for pixel in visible:
        x, y = pixel
        hit = tool[pixel]
        depth = check_depth(pixel, width, stages, right[pixel].depth if pixel in right else 1.0, hit.depth)
        row = height - 1 - y
        offset = 4 * (row * width + x)
        expected = reference_rgba(hit.perspective(7), hit.perspective(4),
                                  direction, geometry[hit.primitive][3], gain)
        actual = tuple(rgba[offset:offset + 4])
        require(actual[3] == 255 and all(abs(a - b) <= RGB_TOLERANCE
                                         for a, b in zip(actual[:3], expected[:3], strict=True)),
                f"visible tool RGB mismatch at ({x}, {row}): expected {expected}, got {actual}")
        probes.append({"pixel": [x, row], "primitive": hit.primitive, "depth": depth,
                       "margin": hit.margin, "expected_rgba": expected, "actual_rgba": actual})
    return {
        "schema": "modern-fp-tool-occlusion-reference.v1", "passed": True, "room": room,
        "report_sha256": sha256(report_path.read_bytes()), "png_sha256": sha256(png.read_bytes()),
        "fixture_sha256": sha256(fixture_path.read_bytes()), "depth_sha256": [sha256(data) for data in stages],
        "arm_sha256": ARM_SHA, "max_matrix_error": matrix_error, "matrix_tolerance": FP_MVP_TOLERANCE,
        "depth_tolerance": DEPTH_TOLERANCE, "expected_gain": gain, "probes": probes,
        "foreground_arm_control": {"pixel": [hidden[0], height - 1 - hidden[1]],
                                   "tool_depth": tool[hidden].depth, "depth": hidden_depth},
        "scope": "Fixed idle viewmodel spatial pose, tool RGB and arm/tool depth. Arm shading and motion history are open.",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = verify_capture(args.report, args.fixture)
    except (ValueError, KeyError, TypeError, IndexError, OSError, StopIteration, struct.error) as exc:
        result = {"schema": "modern-fp-tool-occlusion-reference.v1", "passed": False, "error": str(exc)}
    args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
