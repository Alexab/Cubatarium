"""Verify one ordinarily equipped leather helmet in the shared native room."""

import argparse
import json
import math
import struct
from dataclasses import dataclass
from pathlib import Path

from engine_legacy_fp_reference import decode_png_rgba, int_in, require, sha256
from engine_legacy_held_carrier_occlusion import (
    DEPTH_FILE as HELD_DEPTH_FILE,
    Hit, body_source_triangles, check_world_depth, nearest, three_spread, verify_depth_profile,
)
from engine_legacy_held_carrier_reference import (
    REQUEST as HELD_REQUEST, certified_target, creature_gain_from_pair, require_frame_id, verify_easing,
)
from engine_modern_fp_tool_occlusion import DEPTH_TOLERANCE, euler, mat_close, product, scale, translate
from engine_modern_fp_tool_reference import (
    PROBE_MARGIN, RGB_TOLERANCE, clamp, close, dot, normal_columns, numbers,
    source_accessor, srgb_decode, srgb_encode, transform, unit, vector_close,
)


ITEM = "leather_head"
EXTENT = (1600, 900)
DEPTH_FILE = "natural-worn-body.depth-f32"
SCHEMA = "s5.04.natural-worn-body-native-fixture.v1"
REQUEST = {k: v for k, v in HELD_REQUEST.items() if k != "require_legacy_held_carrier"}
REQUEST.update(ids=[ITEM], require_natural_worn=True)
IDS = ("actor_id", "armor_instance", "world_epoch", "streaming_frame_epoch", "capture_sequence")
SOURCE_HASHES = {
    "model.gltf": "42c509c0f2a5ceefbe79f16c6e859cf1f6928e62ad83e2b8305ce9d221787bc4",
    "model.bin": "9d24821ba7466d321fe49d13331716c30761c8b39a0110f059c15fd07f4d0a17",
    "wear.json": "1c4a3a8f81945e581316b520c44989b9a7c403b4f798febf8d5bf69caf955f5f",
    "textures/diffuse.png": "170b3abba4f498f1e9c560c95de9bd6f690ad5864d4ba0d906a98c856d8b9c5e",
}
DEFINITION_HASH = "085342e98e4d95c13002622962923c710a0dde50c33e205428dfb18a418e64ae"


def source_asset(fixture, folder):
    require(fixture["schema"] == SCHEMA and fixture["worn_asset_sha256"] == SOURCE_HASHES,
            "unregistered genuine worn source")
    definition = (folder / fixture["worn_definition"]).read_bytes()
    require(sha256(definition) == fixture["worn_definition_sha256"] == DEFINITION_HASH,
            "genuine head armor definition changed")
    decoded = json.loads(definition)
    require(decoded["id"] == ITEM and decoded["armor"]["slots"] == ["head"],
            "source item does not own inventory head slot")
    root = folder / fixture["worn_asset_root"]
    raw = {name: (root / name).read_bytes() for name in SOURCE_HASHES}
    require(all(sha256(data) == SOURCE_HASHES[name] for name, data in raw.items()),
            "genuine worn glTF, authored fit, bin or atlas changed")
    model, wear = json.loads(raw["model.gltf"]), json.loads(raw["wear.json"])
    section, = model["extras"]["wear_sections"]
    require(section["slot"] == 0 and section["region"] == "slot" and section["bones"] == ["hat"]
            and section["node"] == "helmet" and wear["model"] == "model.gltf",
            "unsupported genuine authored wear section")
    node = model["nodes"][1]
    require(node["name"] == "helmet" and set(node) == {"name", "mesh", "translation"},
            "unsupported genuine authored node")
    geometry = []
    for primitive, expected in zip(model["meshes"][node["mesh"]]["primitives"], (240, 168), strict=True):
        attributes = primitive["attributes"]
        xyz, normals, uv = (
            source_accessor(model, raw["model.bin"], attributes[key], kind, 5126, struct.Struct(record))
            for key, kind, record in (("POSITION", "VEC3", "<fff"), ("NORMAL", "VEC3", "<fff"),
                                      ("TEXCOORD_0", "VEC2", "<ff"))
        )
        index = primitive["indices"]
        component = model["accessors"][index]["componentType"]
        indices = tuple(value for (value,) in source_accessor(
            model, raw["model.bin"], index, "SCALAR", component, struct.Struct({5123: "<H", 5125: "<I"}[component])))
        require(len(indices) == expected and max(indices) < len(xyz) == len(normals) == len(uv),
                "invalid genuine indexed primitive")
        material = model["materials"][primitive["material"]]
        pbr = material["pbrMetallicRoughness"]
        geometry.append((xyz, normals, uv, indices, {
            "id": primitive["material"], "color": pbr.get("baseColorFactor", [1, 1, 1, 1]),
            "metallic": pbr["metallicFactor"], "roughness": pbr["roughnessFactor"],
            "emissive": material["emissiveFactor"],
        }))
    return geometry, section, wear, node["translation"], decode_png_rgba(raw["textures/diffuse.png"])


def reconstruct_model(worn, section, adjust):
    low = numbers(worn["hat_low"], 3, "hat rest lower extent")
    high = numbers(worn["hat_high"], 3, "hat rest upper extent")
    require(all(a < b for a, b in zip(low, high, strict=True)), "degenerate authored hat attachment")
    extent = tuple(max(b - a, .04) for a, b in zip(low, high, strict=True))
    center = ((low[0] + high[0]) * .5, high[1] - extent[1] * .12, (low[2] + high[2]) * .5)
    size = (extent[0] + .1, extent[1] * .65, extent[2] + .1)
    authored_center = tuple((a + b) * .5 for a, b in zip(section["low"], section["high"], strict=True))
    ratio = tuple(s / max(b - a, .0001)
                  for s, a, b in zip(size, section["low"], section["high"], strict=True))
    hat = numbers(worn["hat_world"], 16, "upstream hat attachment")
    wear = product(translate(*adjust["offset"]), euler(adjust["euler_deg"]), scale(*([adjust["scale"]] * 3)))
    fit = product(translate(*center), euler(section["euler_deg"]), scale(*ratio),
                  translate(*(-v for v in authored_center)))
    return product(hat, wear, fit)


def qualified_worn(frame, audit, fixture, geometry, section, wear, node):
    worn = audit["worn"]
    first, last = audit["worn_range"]
    require(int_in(first, audit["actor_range"][0] + 1, last - 1) and last == first + 1
            and last == audit["actor_range"][1] and int_in(worn["queue_index"], first, first)
            and worn["item_id"] == ITEM and int_in(worn["armor_slot"], 0, 0)
            and int_in(worn["admissions"], 1, 1) and int_in(worn["flushes"], 1, 1)
            and int_in(worn["draw_count"], 2, 2) and worn["own_sample_position_present"] is False,
            "head armor slot lacks one unambiguous carrier-stamped request")
    require(Path(worn["model_path"]).resolve() == Path(fixture["worn_runtime_model_path"]).resolve(),
            "actual worn model path differs from genuine approved source")
    cell, channels, target = certified_target(frame, audit)
    eased = verify_easing(audit["presentation"], target)
    vector_close(worn["stamped_sky_block"], eased, "worn range's natural light stamp")
    require(audit["environment"]["distance_fog"] is False and worn["stamped_fog"] == 0,
            "the fixed no-fog worn profile changed")
    gain = creature_gain_from_pair(eased, audit["environment"]) ** 2.2
    vp = product(numbers(frame["camera_projection"], 16, "camera projection"),
                 numbers(frame["camera_view"], 16, "camera view"))
    mat_close(worn["view_projection"], vp, "actual upstream view projection")
    authored = reconstruct_model(worn, section, wear)
    mat_close(worn["request_model"], authored, "authored head attachment")
    mat_close(worn["request_mvp"], product(vp, authored), "actual submitted head asset MVP")
    model = product(authored, translate(*node))
    mvp = product(vp, model)
    camera = numbers(frame["render_camera_position"], 3, "resolved third-person camera")
    draws = worn["primitives"]
    require(len(draws) == 2, "both actual helmet materials must have issued")
    for index, (draw, (_, _, _, indices, material)) in enumerate(zip(draws, geometry, strict=True)):
        require(int_in(draw["primitive"], index, index) and int_in(draw["node"], 1, 1)
                and int_in(draw["material"], material["id"], material["id"])
                and int_in(draw["index_count"], len(indices), len(indices))
                and int_in(draw["program"], 1, 2**32 - 1) and draw["program"] == draws[0]["program"]
                and int_in(draw["texture"], 1, 2**32 - 1) and draw["texture"] == draws[0]["texture"]
                and draw["uniforms_present"] is True and int_in(draw["inspection_mode"], 0, 0)
                and int_in(draw["albedo_unit"], 0, 0) and int_in(draw["active_texture_unit"], 0, 0),
                "missing genuine actual helmet draw or shader binding")
        mat_close(draw["model"], model, "actual bound item uModel")
        mat_close(draw["mvp"], mvp, "actual bound item uMvp")
        vector_close(draw["color"], material["color"], "actual material color")
        vector_close(draw["emissive"], material["emissive"], "actual material emissive")
        vector_close(draw["camera"], camera, "actual render camera")
        vector_close(draw["light_direction"], (-.4, .8, .6), "actual world item direction")
        for actual, expected in ((draw["uniform_gain"], gain), (draw["ambient"], .65),
                                 (draw["metallic"], material["metallic"]), (draw["roughness"], material["roughness"]),
                                 (draw["fog"], 0)):
            close(actual, expected, "actual bound modern item material/profile")
    texture = worn["texture_profile"]
    expected = {"width": 512, "height": 512, "internal_format": 0x8C43, "red_bits": 8,
                "green_bits": 8, "blue_bits": 8, "alpha_bits": 8, "red_type": 0x8C17,
                "min_filter": 0x2703, "mag_filter": 0x2601, "wrap_s": 0x812F, "wrap_t": 0x812F,
                "base_level": 0, "sampler_binding": 0, "active_unit": 0}
    require(texture["observed"] is True and texture["framebuffer_srgb"] is False
            and all(int_in(texture[key], value, value) for key, value in expected.items()),
            "unsupported actual item sRGB sampler or framebuffer")
    return model, mvp, camera, gain, {"cell": cell, "channels": channels, "target": target, "eased": eased}


@dataclass(frozen=True)
class Fragment(Hit):
    primitive: int
    triangle: tuple
    weights: tuple


def weights_at(triangle, x, y):
    a, b, c = triangle
    bx, by, cx, cy = b[0] - a[0], b[1] - a[1], c[0] - a[0], c[1] - a[1]
    area = bx * cy - by * cx
    dx, dy = x + .5 - a[0], y + .5 - a[1]
    v, w = (dx * cy - dy * cx) / area, (bx * dy - by * dx) / area
    return 1 - v - w, v, w


def varying(triangle, weights, offset):
    perspective = [t[3] * w for t, w in zip(triangle, weights, strict=True)]
    return tuple(sum(t[offset][i] * w for t, w in zip(triangle, perspective, strict=True)) / sum(perspective)
                 for i in range(len(triangle[0][offset])))


def raster_worn(geometry, model, mvp, extent, queue_index):
    width, height = extent
    inverse_transpose = normal_columns(model)
    found = {}
    for primitive, (xyz, normals, uv, indices, _) in enumerate(geometry):
        screen = []
        for p, n, coord in zip(xyz, normals, uv, strict=True):
            x, y, z, w = transform(mvp, (*p, 1), 4)
            require(w > 0 and abs(z) < w, "worn source needs unsupported clipping")
            normal = tuple(sum(inverse_transpose[i][r] * n[i] for i in range(3)) for r in range(3))
            screen.append(((x / w + 1) * width / 2, (y / w + 1) * height / 2, z / w, 1 / w,
                           coord, transform(model, (*p, 1), 3), normal))
        for start in range(0, len(indices), 3):
            triangle = tuple(screen[i] for i in indices[start:start + 3])
            a, b, c = triangle
            area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
            if abs(area) < 1e-8:
                continue
            left, bottom = (max(0, math.floor(min(v[i] for v in triangle))) for i in (0, 1))
            right, top = (min(limit, math.ceil(max(v[i] for v in triangle)))
                          for i, limit in enumerate(extent))
            for y in range(bottom + bottom % 2, top, 2):
                for x in range(left + left % 2, right, 2):
                    weights = weights_at(triangle, x, y)
                    margin = min(weights)
                    if margin < 0:
                        continue
                    depth = .5 * (1 + sum(v[2] * w for v, w in zip(triangle, weights, strict=True)))
                    old = found.get((x, y))
                    if old is None or depth < old.depth:
                        found[x, y] = Fragment(depth, margin, queue_index, primitive, triangle, weights)
    return found


def level_zero_magnifies(pixel, row, texture_extent):
    x, y = pixel
    triangle = row.triangle
    weights = tuple(weights_at(triangle, a, b) for a, b in ((x, y), (x + 1, y), (x, y + 1), (x + 1, y + 1)))
    if min(map(min, weights)) < 0:
        return False
    uv = tuple(varying(triangle, w, 4) for w in weights)
    gradients = [math.hypot(*((uv[b][i] - uv[a][i]) * texture_extent[i] for i in range(2)))
                 for a, b in ((0, 1), (2, 3), (0, 2), (1, 3))]
    return max(gradients) < .5


def linear_texel(atlas, uv):
    width, height, pixels = atlas
    x, y = (u * size - .5 for u, size in zip(uv, (width, height), strict=True))
    lo_x, lo_y = math.floor(x), math.floor(y)
    u, v = x - lo_x, y - lo_y
    result = [0., 0., 0.]
    for dx, dy, weight in ((0, 0, (1 - u) * (1 - v)), (1, 0, u * (1 - v)),
                           (0, 1, (1 - u) * v), (1, 1, u * v)):
        index = 4 * (clamp(lo_y + dy, 0, height - 1) * width + clamp(lo_x + dx, 0, width - 1))
        for i in range(3):
            result[i] += weight * srgb_decode(pixels[index + i] / 255.)
    return result


def source_rgba(row, atlas, material, camera, gain):
    rgb = linear_texel(atlas, varying(row.triangle, row.weights, 4))
    pos = varying(row.triangle, row.weights, 5)
    normal = unit(varying(row.triangle, row.weights, 6))
    light = unit((-.4, .8, .6))
    view = unit(tuple(c - p for c, p in zip(camera, pos, strict=True)))
    half = unit(tuple(a + b for a, b in zip(light, view, strict=True)))
    diffuse = max(dot(normal, light), 0.)
    rough = material["roughness"]
    highlight = max(dot(normal, half), 0.) ** (64. * (1 - rough) + 8. * rough)
    output = []
    for i, texel in enumerate(rgb):
        albedo = texel * material["color"][i]
        metallic = material["metallic"]
        specular = ((1 - metallic) * .035 + metallic * albedo * .16) * highlight * (1 - rough * .65)
        output.append(round(255 * clamp(srgb_encode((albedo * (.65 + .35 * diffuse) + specular) * gain
                                                  + material["emissive"][i]))))
    return [*output, 255]


def source_selection(audit, geometry, model, mvp, atlas):
    # Validate the native armor instance before adapting to the earlier rigid
    # actor helper's item-instance field. No captured pixel selects a probe.
    body = audit["body"]
    for row in body:
        require_frame_id(audit, row, IDS, "same actor rigid prefix")
    actor = {**audit, "item_instance": audit["armor_instance"],
             "body": [{**r, "item_instance": r["armor_instance"]} for r in body],
             "held_range": audit["worn_range"]}
    body_geometry = body_source_triangles(actor, actor, *EXTENT)
    nearest_worn = raster_worn(geometry, model, mvp, EXTENT, audit["worn_range"][0])
    visible, blocked = {}, {}
    supported = 0
    for pixel, item in nearest_worn.items():
        if item.margin < PROBE_MARGIN:
            continue
        foreground = nearest(body_geometry, pixel)
        if item.depth + DEPTH_TOLERANCE < (foreground.depth if foreground else 1):
            supported += 1
            if level_zero_magnifies(pixel, item, atlas[:2]):
                visible[pixel] = item
        elif foreground and foreground.margin >= PROBE_MARGIN and foreground.depth + DEPTH_TOLERANCE < item.depth:
            blocked[pixel] = (foreground, item)
    counts = {"visible_geometry": supported, "level_zero_magnification": len(visible), "body_foreground": len(blocked)}
    try:
        selected = three_spread(visible)
    except ValueError as error:
        raise ValueError(f"worn source cannot qualify three visible texture probes: {counts}") from error
    require(blocked, f"worn source lacks a distinct earlier actor foreground control: {counts}")
    pixel = max(blocked, key=lambda p: min(x.margin for x in blocked[p]))
    return [(p, visible[p]) for p in selected], (pixel, *blocked[pixel]), counts


def verify_capture(report_path, fixture_path):
    report = json.loads(report_path.read_text(encoding="utf-8-sig"))
    fixture = json.loads(fixture_path.read_text(encoding="utf-8-sig"))
    geometry, section, wear, node, atlas = source_asset(fixture, fixture_path.parent)
    require(report["passed"] is True and report["request"] == REQUEST and len(report["frames"]) == 1,
            "outside the fixed naturally equipped worn profile")
    frame, = report["frames"]
    audit = frame["natural_worn_body"]
    require_frame_id(frame, audit, (*IDS, "creature_generation"), "same-frame worn and torso")
    require(frame["armor_id"] == ITEM and int_in(frame["armor_slot"], 0, 0)
            and frame["id"] == ITEM and frame["stage"] == "static"
            and frame["active_item"] == "" and frame["matching_body"] is False
            and int_in(frame["carry_hands"], 0, 0) and int_in(frame["physical_bodies"], 0, 0)
            and int_in(audit["sample_requests"], 1, 1),
            "actual carrier lacks its pure head armor and one natural sample")
    model, mvp, camera, gain, field = qualified_worn(frame, audit, fixture, geometry, section, wear, node)
    selected, (control, front, hidden), counts = source_selection(audit, geometry, model, mvp, atlas)
    expected = [source_rgba(row, atlas, geometry[row.primitive][-1], camera, gain) for _, row in selected]

    folder = report_path.parent
    depth = audit["depth"]
    require_frame_id(audit, depth, IDS, "actual pre-GUI world depth")
    require(depth["file"] == DEPTH_FILE, "wrong pre-GUI depth artifact")
    verify_depth_profile({**depth, "file": HELD_DEPTH_FILE, "item_instance": depth["armor_instance"]},
                         {**audit, "item_instance": audit["armor_instance"]}, *EXTENT)
    payload = (folder / DEPTH_FILE).read_bytes()
    require(len(payload) == depth["bytes"], "truncated same-frame world depth")
    control_row = check_world_depth(payload, EXTENT[0], control, front)
    require(hidden.depth - control_row["observed_depth"] > DEPTH_TOLERANCE,
            "foreground control cannot separate actor and hidden worn fragment")
    require(frame["file"] == ITEM + ".png", "wrong same-frame worn PNG")
    png = (folder / frame["file"]).read_bytes()
    width, height, pixels = decode_png_rgba(png)
    require((width, height) == EXTENT, "wrong same-frame worn extent")
    probes = []
    for (pixel, row), rgb in zip(selected, expected, strict=True):
        diagnostic = check_world_depth(payload, width, pixel, row)
        x, y = pixel
        offset = 4 * ((height - 1 - y) * width + x)
        observed = list(pixels[offset:offset + 4])
        require(observed[3] == 255 and all(abs(a - b) <= RGB_TOLERANCE for a, b in zip(rgb[:3], observed[:3], strict=True)),
                f"worn source RGB differs at {pixel}: expected {rgb}, observed {observed}")
        probes.append({**diagnostic, "primitive": row.primitive, "expected_rgba": rgb, "observed_rgba": observed})
    return {"schema": "natural-worn-reference.v1", "passed": True, "field": field, "gain": gain,
            "identity": {k: frame[k] for k in IDS}, "accepted_source_candidates": counts, "probes": probes,
            "foreground_control": control_row, "depth_sha256": sha256(payload), "png_sha256": sha256(png),
            "scope": "one actual leather_head modern authored-wear instance, with independently qualified source RGB"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = verify_capture(args.report, args.fixture)
    except (ValueError, IndexError, KeyError, TypeError, OSError, struct.error) as error:
        result = {"schema": "natural-worn-reference.v1", "passed": False, "failure": str(error)}
    with args.output.open("x", encoding="utf-8") as output:
        json.dump(result, output, indent=2)
        output.write("\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
