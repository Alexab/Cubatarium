"""Verify the fixed native wood_pickaxe rooms against an independent GLSL reference."""

import argparse
import json
import math
from pathlib import Path
import struct

from engine_legacy_fp_reference import (
    clamp,
    field_gain,
    finite,
    int_in,
    read_png_rgba,
    require,
    sha256,
)


ITEM = "wood_pickaxe"
ASSETS = ("model.gltf", "model.bin", "textures/diffuse.png")
INDICES = (420, 84, 234, 42, 216)
ROOM_LEVELS = {"interior-lit": (0, 12), "interior-dark": (0, 0)}
ROOM_EYE_CELL = [0, 5, 0]
TEXEL = (192, 128, 64, 255)
PROBE_MARGIN = 0.12
PROBE_SEPARATION = 24
RGB_TOLERANCE = 2


def numbers(values, size, label):
    require(isinstance(values, (list, tuple)) and len(values) == size
            and all(map(finite, values)), f"invalid {label}")
    return tuple(values)


def close(actual, expected, label):
    require(finite(actual) and math.isclose(actual, expected, abs_tol=2e-6, rel_tol=0),
            f"{label} mismatch")


def vector_close(actual, expected, label):
    for a, b in zip(numbers(actual, len(expected), label), expected, strict=True):
        close(a, b, label)


def transform(matrix, vector, output_size):
    return tuple(sum(matrix[col * 4 + row] * value for col, value in enumerate(vector))
                 for row in range(output_size))


def dot(a, b):
    return sum(x * y for x, y in zip(a, b, strict=True))


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0])


def unit(v):
    length_squared = dot(v, v)
    require(length_squared > 0, "undefined direction for shader reference")
    return tuple(a / math.sqrt(length_squared) for a in v)


def normal_columns(model):
    a, b, c = (model[i:i + 3] for i in (0, 4, 8))
    columns = (cross(b, c), cross(c, a), cross(a, b))
    determinant = dot(a, columns[0])
    require(abs(determinant) > 1e-10, "singular item model")
    return tuple(tuple(x / determinant for x in col) for col in columns)


def srgb_decode(c):
    return c / 12.92 if c < 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def srgb_encode(c):
    return c * 12.92 if c < 0.0031308 else 1.055 * max(c, 0.0) ** (1 / 2.4) - 0.055


def reference_rgba(normal, position, direction, material, gain, *, ambient=0.65,
                   camera=(0, 0, 0), fog=0.0, fog_color=(0.5, 0.5, 0.5)):
    n, light = unit(normal), unit(direction)
    view = unit(tuple(c - p for c, p in zip(camera, position, strict=True)))
    half = unit(tuple(a + b for a, b in zip(light, view, strict=True)))
    diffuse = max(dot(n, light), 0.0)
    roughness = clamp(material["roughness"], 0.1, 1.0)
    highlight = max(dot(n, half), 0.0) ** (64.0 * (1.0 - roughness) + 8.0 * roughness)
    rgb = []
    for i, encoded in enumerate(TEXEL[:3]):
        albedo = srgb_decode(encoded / 255.0) * material["color"][i]
        metallic = material["metallic"]
        specular = ((1.0 - metallic) * 0.035 + metallic * albedo * 0.16)
        lit = (albedo * (ambient + (1.0 - ambient) * diffuse) +
               specular * highlight * (1.0 - roughness * 0.65))
        linear = (lit * gain + material["emissive"][i]) * (1 - fog) + srgb_decode(fog_color[i]) * fog
        rgb.append(round(clamp(srgb_encode(linear)) * 255))
    return (*rgb, 255)


def source_accessor(model, data, index, kind, component, record):
    accessor = model["accessors"][index]
    view = model["bufferViews"][accessor["bufferView"]]
    require(accessor["type"] == kind and accessor["componentType"] == component
            and not accessor.get("normalized") and "sparse" not in accessor
            and view["buffer"] == 0 and "byteStride" not in view,
            "unsupported tool accessor layout")
    offset = accessor.get("byteOffset", 0)
    start = view.get("byteOffset", 0)
    size = accessor["count"] * record.size
    require(0 <= start <= start + view["byteLength"] <= len(data)
            and 0 <= offset < offset + size <= view["byteLength"],
            "tool accessor exceeds its source buffer view")
    return tuple(record.iter_unpack(data[start + offset:start + offset + size]))


def authored_asset(asset_root, hashes):
    require(set(hashes) == set(ASSETS), "missing tool asset hash")
    sources = tuple((asset_root / name).read_bytes() for name in ASSETS)
    require(all(sha256(data) == hashes[name] for name, data in zip(ASSETS, sources, strict=True)),
            "predeclared tool asset SHA-256 mismatch")
    width, height, texels = read_png_rgba(asset_root / ASSETS[2])
    require((width, height) == (2, 2) and texels == bytes(TEXEL) * 4,
            "predeclared 2x2 tool atlas texel mismatch")
    model = json.loads(sources[0])
    require(model["asset"]["version"] == "2.0" and model["extras"]["design_version"] == 3
            and model.get("scene", 0) == 0 and model["scenes"] == [{"nodes": [0]}]
            and model["nodes"] == [{"name": ITEM, "mesh": 0}]
            and not any(model.get(key) for key in ("skins", "animations", "extensionsRequired"))
            and len(model["meshes"]) == 1 and model["images"] == [{"uri": ASSETS[2]}]
            and model["buffers"] == [{"uri": ASSETS[1], "byteLength": len(sources[1])}],
            "unexpected source node, model buffer, or atlas")
    primitives = model["meshes"][0]["primitives"]
    require(len(primitives) == len(INDICES), "unexpected authored tool primitive count")
    geometry = []
    for primitive, expected_count in zip(primitives, INDICES, strict=True):
        attrs = primitive["attributes"]
        require(primitive.get("mode", 4) == 4
                and set(attrs) == {"POSITION", "NORMAL", "TEXCOORD_0"},
                "unsupported tool primitive")
        xyz, normals = (source_accessor(model, sources[1], attrs[key], "VEC3", 5126,
                                       struct.Struct("<fff"))
                        for key in ("POSITION", "NORMAL"))
        indices = tuple(index for (index,) in source_accessor(
            model, sources[1], primitive["indices"], "SCALAR", 5125,
            struct.Struct("<I")))
        require(len(indices) == expected_count and len(xyz) == len(normals)
                and max(indices) < len(xyz)
                and all(all(map(finite, vertex)) for vertex in (*xyz, *normals)),
                "invalid authored tool triangle geometry")
        material_id = primitive["material"]
        material = model["materials"][material_id]
        pbr = material["pbrMetallicRoughness"]
        require(pbr["baseColorTexture"] == {"index": 0} and model["textures"][0]["source"] == 0
                and material.get("alphaMode", "OPAQUE") == "OPAQUE", "unsupported tool material")
        geometry.append((xyz, normals, indices, {
            "id": material_id,
            "color": numbers(pbr.get("baseColorFactor", [1, 1, 1, 1]), 4, "source color"),
            "emissive": numbers(material.get("emissiveFactor", [0, 0, 0]), 3, "source emissive"),
            "metallic": pbr.get("metallicFactor", 1),
            "roughness": pbr.get("roughnessFactor", 1),
        }))
    return geometry


def verify_field(frame, audit, room):
    require(all(int_in(frame[key], 1, 2**64 - 1)
                for key in ("capture_sequence", "streaming_frame_epoch", "world_epoch",
                            "active_item_instance"))
            and frame["capture_sequence"] == audit["audit_sequence"]
            and frame["streaming_frame_epoch"] == audit["streaming_frame_epoch"]
            and frame["world_epoch"] == audit["world_epoch"]
            and frame["active_item_instance"] == audit["item_instance"]
            and int_in(audit["actor_id"], 1, 2**64 - 1) and frame["positions"] == audit["positions"],
            "stale tool frame, actor position, or instance")
    light = audit["light_sample"]
    eye = numbers(audit["positions"]["eye_position"], 3, "physical actor eye")
    sky, block = ROOM_LEVELS[room]
    require(light["physical"] is True and light["ready"] is True and light["state"] == 2
            and int_in(light["field_incarnation"], 1, 2**64 - 1)
            and int_in(light["field_revision"], 1, 2**64 - 1)
            and light["cell"] == [math.floor(n + 0.5) for n in eye] == ROOM_EYE_CELL
            and light["sky"] == sky and light["block_light"] == block
            and light["packed"] == (sky | (block << 4)),
            "tool eye lacks the predeclared current physical field")
    expected = field_gain(sky, block, audit["environment"])
    close(audit["item_light_intensity"], expected, "CPU eye-field gain")
    return expected


def verify_draws(audit, geometry, gain):
    camera_view = numbers(audit["camera_view"], 16, "game camera view")
    direction = transform(camera_view, (-0.4, 0.8, 0.6), 3)
    draws = audit["primitives"]
    require(len(draws) == len(geometry) and audit["matching_requests"] == 1
            and audit["framebuffer_srgb"] is False, "unexpected tool draw count or framebuffer transfer")
    for i, (draw, (_, _, indices, material)) in enumerate(zip(draws, geometry, strict=True)):
        require(draw["primitive"] == i and draw["node"] == 0
                and draw["indices"] == len(indices) and draw["material"] == material["id"]
                and int_in(draw["program"], 1, 2**32 - 1)
                and int_in(draw["texture"], 1, 2**32 - 1)
                and draw["program"] == draws[0]["program"] and draw["texture"] == draws[0]["texture"]
                and draw["uniforms_present"] is True and draw["albedo_unit"] == 0
                and draw["active_texture_unit"] == 0 and draw["inspection_mode"] == 0,
                "missing or incorrect normal tool material issue")
        vector_close(draw["camera"], (0, 0, 0), "FP camera")
        vector_close(draw["light_direction"], direction, "world-derived FP light direction")
        vector_close(draw["color"], material["color"], "base color")
        vector_close(draw["emissive"], material["emissive"], "emissive")
        vector_close(draw["fog_color"], (0.5, 0.5, 0.5), "FP fog color")
        for key, expected in (("roughness", material["roughness"]), ("metallic", material["metallic"]),
                              ("ambient", 0.65), ("fog", 0.0), ("uniform_gain", gain)):
            close(draw[key], expected, key)
        vector_close(draw["model"], numbers(draws[0]["model"], 16, "tool model"), "shared model")
        vector_close(draw["mvp"], numbers(draws[0]["mvp"], 16, "tool MVP"), "shared MVP")
    return direction


def triangle_vertices(xyz, normals, model, mvp, width, height):
    inverse_transpose = normal_columns(model)
    result = []
    for p, n in zip(xyz, normals, strict=True):
        x, y, z, w = transform(mvp, (*p, 1), 4)
        require(w > 0 and abs(z) < w, "unsupported tool near or far clipping")
        normal = tuple(sum(inverse_transpose[i][row] * n[i] for i in range(3))
                       for row in range(3))
        result.append(((x / w + 1) * width / 2, (y / w + 1) * height / 2, z / w,
                       1 / w, transform(model, (*p, 1), 3), normal))
    return result


def reference_probes(geometry, draws, width, height):
    """Choose strict interior centers from the actual projected source geometry."""
    nearest = {}
    for primitive, ((xyz, normals, indices, _), draw) in enumerate(zip(geometry, draws, strict=True)):
        vertices = triangle_vertices(xyz, normals, draw["model"], draw["mvp"], width, height)
        for first in range(0, len(indices), 3):
            triangle = tuple(vertices[index] for index in indices[first:first + 3])
            a, b, c = triangle
            bx, by, cx, cy = b[0] - a[0], b[1] - a[1], c[0] - a[0], c[1] - a[1]
            area = bx * cy - by * cx
            if abs(area) < 1e-6:
                continue
            left = max(0, math.floor(min(v[0] for v in triangle)))
            bottom = max(0, math.floor(min(v[1] for v in triangle)))
            right = min(width, math.ceil(max(v[0] for v in triangle)))
            top = min(height, math.ceil(max(v[1] for v in triangle)))
            for y in range(bottom + bottom % 2, top, 2):
                for x in range(left + left % 2, right, 2):
                    dx, dy = x + 0.5 - a[0], y + 0.5 - a[1]
                    v, w = (dx * cy - dy * cx) / area, (bx * dy - by * dx) / area
                    weights = (1 - v - w, v, w)
                    margin = min(weights)
                    if margin < 0:
                        continue
                    depth = sum(t[2] * weight for t, weight in zip(triangle, weights, strict=True))
                    previous = nearest.get((x, y))
                    if previous is None or depth < previous[0]:
                        nearest[x, y] = (depth, margin, primitive, triangle, weights)
    eligible = {pixel: row for pixel, row in nearest.items() if row[1] >= PROBE_MARGIN}
    require(eligible, "tool has no strict interior probe centers")
    centers = [max(eligible, key=lambda pixel: (eligible[pixel][1], pixel))]
    while len(centers) < 3:
        def distance(pixel):
            return min((pixel[0] - x) ** 2 + (pixel[1] - y) ** 2 for x, y in centers)

        chosen = max(eligible, key=lambda pixel: (distance(pixel), pixel))
        require(distance(chosen) >= PROBE_SEPARATION ** 2,
                "tool has fewer than three spread strict interior probes")
        centers.append(chosen)
    result = []
    for x, y in centers:
        _, margin, primitive, triangle, weights = eligible[x, y]
        perspective = tuple(t[3] * w for t, w in zip(triangle, weights, strict=True))
        denominator = sum(perspective)
        vectors = [tuple(sum(t[attribute][i] * w for t, w in zip(triangle, perspective, strict=True))
                         / denominator for i in range(3)) for attribute in (4, 5)]
        result.append((x, y, margin, primitive, *vectors))
    return result


def verify_capture(report_path, fixture_path):
    report_bytes, fixture_bytes = report_path.read_bytes(), fixture_path.read_bytes()
    report = json.loads(report_bytes.decode("utf-8-sig"))
    fixture = json.loads(fixture_bytes.decode("utf-8-sig"))
    require(fixture["schema"] == "modern-fp-tool-reference-fixture.v1"
            and fixture["item"] == ITEM and fixture["expected_texel"] == list(TEXEL),
            "unexpected preregistered tool fixture")
    asset_root = Path(fixture["asset_root"]).resolve()
    geometry = authored_asset(asset_root, fixture["asset_sha256"])
    request = report["request"]
    room = request["light"]
    require(report["passed"] is True and request["pin_actor"] is False
            and request["require_modern_fp_tool"] is True and request["ids"] == [ITEM]
            and request["perspective"] == "first" and request["hand"] == "right"
            and request["interaction"] == "" and request["subject"] == "item" and room in ROOM_LEVELS
            and [request["width"], request["height"]] == fixture["extent"]
            and len(report["frames"]) == 1, "unexpected native tool run profile")
    frame, = report["frames"]
    audit = frame["modern_fp_tool"]
    require(frame["id"] == frame["active_item"] == audit["id"] == ITEM
            and audit["hand"] == "right" and frame["file"] == f"{ITEM}.png"
            and frame["stage"] == "static" and frame["carry_hands"] == 0
            and Path(audit["model_path"]).resolve() == asset_root / ASSETS[0],
            "wrong equipped tool, hand, or actual model path")
    gain = verify_field(frame, audit, room)
    direction = verify_draws(audit, geometry, gain)
    width, height = fixture["extent"]
    probes = reference_probes(geometry, audit["primitives"], width, height)

    png = report_path.parent / frame["file"]
    png_width, png_height, rgba = read_png_rgba(png)
    require((png_width, png_height) == (width, height), "tool PNG extent mismatch")
    rows = []
    for x, y, margin, primitive, position, normal in probes:
        row = height - 1 - y
        offset = 4 * (row * width + x)
        expected = reference_rgba(normal, position, direction, geometry[primitive][3], gain)
        actual = tuple(rgba[offset:offset + 4])
        require(actual[3] == 255 and all(abs(a - b) <= RGB_TOLERANCE
                                         for a, b in zip(actual[:3], expected[:3], strict=True)),
                f"tool framebuffer RGB mismatch at ({x}, {row}): expected {expected}, got {actual}")
        rows.append({"pixel": [x, row], "primitive": primitive, "margin": margin,
                     "expected": expected, "actual": actual})
    return {
        "schema": "modern-fp-tool-reference.v1", "passed": True, "item": ITEM, "room": room,
        "native_sha256": sha256(report_bytes), "fixture_sha256": sha256(fixture_bytes),
        "png_sha256": sha256(png.read_bytes()), "asset_sha256": fixture["asset_sha256"],
        "expected_gain": gain, "cpu_gain": audit["item_light_intensity"],
        "field": audit["light_sample"], "program": audit["primitives"][0]["program"],
        "texture": audit["primitives"][0]["texture"], "probes": rows,
        "scope": "Three raster probes from the reported pose. Independent pose and full occlusion remain open.",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = verify_capture(args.report, args.fixture)
    except (ValueError, KeyError, TypeError, IndexError, OSError, ZeroDivisionError) as exc:
        result = {"schema": "modern-fp-tool-reference.v1", "passed": False, "error": str(exc)}
    args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
