"""Check one native legacy first-person item capture against its staged assets."""

import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import zlib


PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
ASSET_FILES = ("model.gltf", "model.bin", "textures/diffuse.png")
PROBE_SEPARATION_PX = 24


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def paeth(left, above, upper_left):
    predicted = left + above - upper_left
    distances = (abs(predicted - left), abs(predicted - above), abs(predicted - upper_left))
    return (left, above, upper_left)[distances.index(min(distances))]


def read_png_rgba(path):
    """Return width, height, and top-to-bottom RGBA bytes from a plain RGBA8 PNG."""
    return decode_png_rgba(Path(path).read_bytes())


def decode_png_rgba(data):
    require(data.startswith(PNG_SIGNATURE), "missing PNG signature")
    width = height = 0
    idat = []
    end = len(PNG_SIGNATURE)
    while end < len(data):
        require(len(data) - end >= 12, "truncated PNG chunk")
        length, kind = struct.unpack_from(">I4s", data, end)
        start = end + 8
        end = start + length + 4
        require(end <= len(data), "truncated PNG payload")
        payload = data[start:end - 4]
        require(zlib.crc32(payload, zlib.crc32(kind)) ==
                struct.unpack_from(">I", data, end - 4)[0], "PNG checksum mismatch")
        if not width:
            require(kind == b"IHDR" and length == 13, "invalid PNG header")
            width, height, depth, color, compression, filters, interlace = struct.unpack(
                ">IIBBBBB", payload)
            require(width > 0 and height > 0 and (depth, color, compression, filters, interlace)
                    == (8, 6, 0, 0, 0), "expected noninterlaced RGBA8 PNG")
        elif kind == b"IDAT":
            idat.append(payload)
        elif kind == b"IEND":
            require(length == 0 and end == len(data) and idat, "invalid PNG end")
            break
        else:
            require(kind[0] & 32, f"unsupported PNG critical chunk {kind!r}")
    else:
        raise ValueError("missing PNG end")

    stride = width * 4
    size = (stride + 1) * height
    inflater = zlib.decompressobj()
    raw = inflater.decompress(b"".join(idat), size + 1)
    require(inflater.eof and not inflater.unused_data and len(raw) == size,
            "PNG image data size mismatch")
    rgba = bytearray(stride * height)
    for y in range(height):
        encoded = y * (stride + 1)
        target = y * stride
        filter_type = raw[encoded]
        require(filter_type <= 4, f"unknown PNG row filter {filter_type}")
        rgba[target:target + stride] = raw[encoded + 1:encoded + 1 + stride]
        if not filter_type:
            continue
        for x in range(stride):
            left = rgba[target + x - 4] if x >= 4 else 0
            above = rgba[target + x - stride] if y else 0
            if filter_type == 1:
                predictor = left
            elif filter_type == 2:
                predictor = above
            elif filter_type == 3:
                predictor = (left + above) // 2
            else:
                upper_left = rgba[target + x - stride - 4] if y and x >= 4 else 0
                predictor = paeth(left, above, upper_left)
            rgba[target + x] = (rgba[target + x] + predictor) & 255
    return width, height, bytes(rgba)


def int_in(value, low, high):
    return type(value) is int and low <= value <= high


def finite(value):
    return type(value) in (int, float) and math.isfinite(value)


def clamp(value, low=0.0, high=1.0):
    return min(high, max(low, value))


def field_gain(sky_level, block_level, environment):
    # Independent scalar evaluation of the published scene light curve.
    day = environment["day_night_factor"]
    moon = environment["moon_night_factor"]
    attenuation = environment["weather_sky_attenuation"]
    precipitation = environment["precipitation_intensity"]
    min_ambient = environment["min_ambient"]
    require(all(map(finite, (day, moon, attenuation, precipitation, min_ambient))),
            "nonfinite lighting input")
    if precipitation > 0.05:
        attenuation *= 1.0 - 0.12 * clamp(precipitation)
    day_sky = clamp(day * clamp(attenuation, 0.82, 1.0))
    night_sky = clamp(moon * (1.0 - day_sky))
    ambient = min_ambient * ((0.18 + 0.32 * night_sky) * (1.0 - day_sky)
                             + (0.42 + 0.38 * day_sky) * day_sky)
    sky_fraction = clamp((sky_level / 15.0) * (0.18 + 0.82 * day_sky))
    sky = ambient + (1.0 - ambient) * sky_fraction
    floor = clamp(min_ambient * 0.04, 0.005, 0.1)
    block = floor + (0.9 - 0.55 * day_sky - floor) * block_level / 15.0
    return clamp(max(sky, block)) ** 2.2


def reference_rgba(texel, gain):
    def channel(encoded):
        srgb = encoded / 255.0
        linear = srgb / 12.92 if srgb < 0.04045 else ((srgb + 0.055) / 1.055) ** 2.4
        lit = linear * gain
        display = 12.92 * lit if lit < 0.0031308 else 1.055 * lit ** (1.0 / 2.4) - 0.055
        return math.floor(clamp(display) * 255.0 + 0.5)

    return [*(channel(ch) for ch in texel[:3]), texel[3]]


def read_accessor(model, data, index, count_type, component, record, target):
    require(int_in(index, 0, len(model["accessors"]) - 1), "invalid accessor index")
    accessor = model["accessors"][index]
    view_id = accessor["bufferView"]
    require(int_in(view_id, 0, len(model["bufferViews"]) - 1), "invalid buffer view index")
    view = model["bufferViews"][view_id]
    require(accessor["type"] == count_type and accessor["componentType"] == component
            and "sparse" not in accessor and accessor.get("normalized", False) is False,
            "unsupported accessor representation")
    require(view["buffer"] == 0 and view["target"] == target and "byteStride" not in view,
            "unsupported buffer view")
    start = view.get("byteOffset", 0)
    offset = accessor.get("byteOffset", 0)
    count, length = accessor["count"], view["byteLength"]
    require(int_in(start, 0, len(data)) and int_in(length, 1, len(data) - start)
            and int_in(offset, 0, length) and int_in(count, 1, length // record.size)
            and offset + count * record.size <= length, "accessor outside binary buffer view")
    first = start + offset
    return tuple(record.iter_unpack(data[first:first + count * record.size]))


def read_legacy_geometry(model, data):
    require(model["asset"]["version"] == "2.0" and model.get("scene", 0) == 0
            and len(model["scenes"]) == 1 and model["scenes"][0]["nodes"] == [0]
            and len(model["nodes"]) == 1 and len(model["meshes"]) == 1,
            "expected one legacy scene, node, and mesh")
    node = model["nodes"][0]
    require(node["mesh"] == 0 and set(node) <= {"name", "mesh"},
            "expected one identity mesh node")
    require("design_version" not in model.get("extras", {})
            and not any(model.get(key) for key in ("skins", "animations", "extensionsUsed",
                                                   "extensionsRequired")),
            "expected legacy static model")
    require(model["buffers"] == [{"uri": "model.bin", "byteLength": len(data)}]
            and model["images"] == [{"uri": "textures/diffuse.png"}],
            "unexpected legacy asset buffers or texture")
    primitives = model["meshes"][0]["primitives"]
    require(len(primitives) == 3, "legacy asset must have three indexed primitives")
    result = []
    for primitive in primitives:
        require(primitive.get("mode", 4) == 4 and
                set(primitive["attributes"]) == {"POSITION", "TEXCOORD_0"} and
                set(primitive) <= {"attributes", "indices", "mode", "material"},
                "unsupported triangle primitive")
        vertices = read_accessor(model, data, primitive["attributes"]["POSITION"],
                                 "VEC3", 5126, struct.Struct("<fff"), 34962)
        indices = tuple(value for (value,) in read_accessor(
            model, data, primitive["indices"], "SCALAR", 5123, struct.Struct("<H"), 34963))
        require(all(finite(coordinate) for vertex in vertices for coordinate in vertex)
                and len(indices) % 3 == 0 and max(indices) < len(vertices),
                "invalid legacy triangle geometry")
        result.append((vertices, indices))
    return result


def projected_triangles(geometry, draws, width, height):
    triangles = []
    for (vertices, indices), draw in zip(geometry, draws, strict=True):
        mvp = draw["mvp"]
        require(len(mvp) == 16 and all(map(finite, mvp)), "invalid column-major MVP")
        points = []
        for vertex in vertices:
            clip = tuple(sum(mvp[4 * col + row] * coord
                             for col, coord in enumerate((*vertex, 1.0))) for row in range(4))
            require(all(map(finite, clip)) and clip[3] > 0.0 and abs(clip[2]) < clip[3],
                    "unsupported near or far clipped legacy vertex")
            x, y, z = (value / clip[3] for value in clip[:3])
            points.append(((x + 1.0) * width / 2.0, (y + 1.0) * height / 2.0, z))
        for first in range(0, len(indices), 3):
            a, b, c = (points[index] for index in indices[first:first + 3])
            area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
            if abs(area) > 1e-6:
                triangles.append((a, b, c, area))
    require(triangles, "no projected legacy triangles")
    return triangles


def select_probe_pixels(triangles, width, height):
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
                eligible.append((x, y, nearest_margin))
    require(eligible, "no strict interior pixel centers on the legacy item")
    probes = [max(eligible, key=lambda pixel: pixel[2])[:2]]
    while len(probes) < 3:
        def distance_squared(pixel):
            return min((pixel[0] - x) ** 2 + (pixel[1] - y) ** 2 for x, y in probes)

        candidate = max(eligible, key=distance_squared)
        require(distance_squared(candidate) >= PROBE_SEPARATION_PX ** 2,
                "legacy item has fewer than three spread interior probes")
        probes.append(candidate[:2])
    return probes


def verify_capture(report_path, fixture_path):
    report_bytes = report_path.read_bytes()
    fixture_bytes = fixture_path.read_bytes()
    report = json.loads(report_bytes)
    fixture = json.loads(fixture_bytes)
    asset_root = (fixture_path.parent / fixture["asset_root"]).resolve()
    assets = {name: (asset_root / name).read_bytes() for name in ASSET_FILES}
    asset_hashes = {name: sha256(data) for name, data in assets.items()}
    require(fixture["asset_sha256"] == asset_hashes, "staged asset SHA-256 mismatch")
    atlas_width, atlas_height, atlas = decode_png_rgba(assets[ASSET_FILES[2]])
    texel = fixture["expected_texel"]
    require(texel == [192, 128, 64, 255] and (atlas_width, atlas_height) == (2, 2)
            and atlas == bytes(texel) * 4, "staged atlas does not match the fixed reference texel")
    geometry = read_legacy_geometry(json.loads(assets[ASSET_FILES[0]]), assets[ASSET_FILES[1]])

    request = report["request"]
    require(report["passed"] is True and request["pin_actor"] is False
            and request["require_legacy_fp"] is True and request["perspective"] == "first"
            and request["subject"] == "item" and request["interaction"] == ""
            and len(report["frames"]) == 1, "native report is not a passing unpinned legacy capture")
    frame, = report["frames"]
    audit = frame["legacy_fp"]
    item_id = fixture.get("item_id", "raw_meat")
    require(request["ids"] == [item_id] and frame["id"] == frame["active_item"] == item_id
            and request["hand"] in ("left", "right"), "legacy inventory identity mismatch")
    require(int_in(frame["capture_sequence"], 1, 2**64 - 1)
            and type(audit["audit_sequence"]) is int
            and audit["audit_sequence"] == frame["capture_sequence"]
            and audit["world_lighting"] is True, "missing actual same-frame world legacy audit")

    light = audit["light_sample"]
    eye = audit["positions"]["eye_position"]
    packed = light["packed"]
    require(light["ready"] is True and light["physical"] is True and int_in(light["state"], 2, 2)
            and int_in(light["field_incarnation"], 1, 2**64 - 1)
            and int_in(light["field_revision"], 1, 2**64 - 1) and int_in(packed, 0, 255),
            "eye sample is not certified computed physical light")
    require(len(eye) == 3 and all(map(finite, eye))
            and light["cell"] == [math.floor(value + 0.5) for value in eye],
            "eye does not address the sampled cell")
    sky, block = packed & 15, packed >> 4
    require(int_in(light["sky"], sky, sky) and int_in(light["block_light"], block, block),
            "packed light channels mismatch")
    gain = field_gain(sky, block, audit["environment"])
    require(finite(audit["item_light_intensity"])
            and math.isclose(audit["item_light_intensity"], gain, rel_tol=0.0, abs_tol=2e-6),
            "CPU gain disagrees with independently evaluated field inputs")

    expected_hashes = fixture["expected_mesh_hashes"]
    require(len(expected_hashes) == 3 and len(set(expected_hashes)) == 3
            and all(int_in(value, 1, 2**64 - 1) for value in expected_hashes),
            "expected three distinct predeclared mesh hashes")
    draws = [draw for draw in audit["primitives"] if draw["id"] == item_id
             and draw["left"] is (request["hand"] == "left")]
    require([draw["mesh_hash"] for draw in draws] == expected_hashes,
            "native legacy primitive identity or order mismatch")
    for draw, (_, indices) in zip(draws, geometry, strict=True):
        require(int_in(draw["index_count"], len(indices), len(indices)) and draw["world_lighting"] is True
                and int_in(draw["program"], 1, 2**32 - 1)
                and int_in(draw["texture"], 1, 2**32 - 1)
                and int_in(draw["uniform_location"], 0, 2**31 - 1),
                "native legacy draw has invalid program, texture, or index evidence")
        uniform = draw["uniform_light_intensity"]
        require(finite(uniform) and math.isclose(uniform, gain, rel_tol=0.0, abs_tol=2e-6),
                "actual legacy shader uniform disagrees with field gain")

    width, height = request["width"], request["height"]
    require(type(width) is int and type(height) is int and width > 0 and height > 0,
            "invalid native framebuffer extent")
    require(audit.get("framebuffer_srgb") is False, "unproven native framebuffer encoding")
    probes = select_probe_pixels(projected_triangles(geometry, draws, width, height), width, height)

    expected = reference_rgba(texel, gain)
    png_path = report_path.parent / frame["file"]
    require(png_path.resolve().parent == report_path.parent.resolve()
            and png_path.suffix == ".png", "expected capture PNG next to the report")
    png_bytes = png_path.read_bytes()
    png_width, png_height, rgba = decode_png_rgba(png_bytes)
    require((png_width, png_height) == (width, height), "capture PNG extent mismatch")
    pixels = []
    for x, y_gl in probes:
        y_png = height - 1 - y_gl
        offset = (y_png * width + x) * 4
        actual = list(rgba[offset:offset + 4])
        pixels.append({"pixel_gl": [x, y_gl], "pixel_png": [x, y_png], "actual_rgba": actual,
                       "match": all(abs(a - e) <= 2 for a, e in zip(actual, expected, strict=True))})
    return {
        "schema": "native-legacy-fp-reference.v1",
        "passed": all(pixel["match"] for pixel in pixels),
        "scope": "one actual legacy first-person item capture and certified eye light sample",
        "open": ["independent pose, scene depth and occlusion checks", "other item consumers and backends"],
        "inputs": {"report_sha256": sha256(report_bytes), "fixture_sha256": sha256(fixture_bytes),
                   "capture_png_sha256": sha256(png_bytes), "asset_sha256": asset_hashes},
        "capture_sequence": frame["capture_sequence"],
        "item_id": item_id,
        "hand": request["hand"],
        "light_sample": light,
        "environment": audit["environment"],
        "field_gain": gain,
        "cpu_gain": audit["item_light_intensity"],
        "shader_uniforms": [draw["uniform_light_intensity"] for draw in draws],
        "mesh_hashes": expected_hashes,
        "reference_texel": texel,
        "expected_rgba": expected,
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
        result = {"schema": "native-legacy-fp-reference.v1", "passed": False, "error": str(error)}
    args.output.write_text(json.dumps(result, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
