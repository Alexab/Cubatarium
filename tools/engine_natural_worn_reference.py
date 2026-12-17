"""Verify one ordinarily equipped leather helmet in the shared native room."""

import argparse
import json
import math
import struct
from dataclasses import dataclass
from pathlib import Path

from engine_legacy_fp_reference import decode_png_rgba, int_in, require, sha256
from engine_fp_tool_depth_readback_state import verify_errors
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
from engine_natural_worn_mip_interval import compare_mips, observed_transitions, pyramid


ITEM = "leather_head"
EXTENT = (1600, 900)
DEPTH_FILE = "natural-worn-body.depth-f32"
MIP_FILE = "natural-worn-atlas-mips.rgba8"
SCHEMA = "s5.04.natural-worn-body-native-fixture.v1"
EXACT_CONTRACT = "exact-v1"
INTERVAL_CONTRACT = "source-box-interval-v2"
VERDICT_SCHEMAS = {EXACT_CONTRACT: "natural-worn-reference.v1",
                   INTERVAL_CONTRACT: "natural-worn-reference.v2"}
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


def implicit_lod(pixel, row, texture_extent, last_level):
    x, y = pixel
    triangle = row.triangle
    x, y = x & ~1, y & ~1
    weights = tuple(weights_at(triangle, a, b) for a, b in ((x, y), (x + 1, y), (x, y + 1), (x + 1, y + 1)))
    if min(map(min, weights)) < 0:
        return None
    uv = tuple(varying(triangle, w, 4) for w in weights)
    gradients = [tuple((uv[b][i] - uv[a][i]) * texture_extent[i] for i in range(2))
                 for a, b in ((0, 1), (2, 3), (0, 2), (1, 3))]
    # Desktop texture minification section 8.14 permits an approximation of
    # rho. Keep its admissible component bounds as well as the ideal pair.
    dx = gradients[pixel[1] & 1]
    dy = gradients[2 + (pixel[0] & 1)]
    ideal = max(math.hypot(*dx), math.hypot(*dy))
    lower = max(abs(v) for v in (*dx, *dy))
    upper = math.sqrt(2) * max(sum(map(abs, dx)), sum(map(abs, dy)))
    return tuple(clamp(math.log2(rho), 0, last_level) if rho > 0 else 0
                 for rho in (ideal, lower, upper))


def srgba8_mip_chain(atlas):
    """The source-only repeated 2x2 linear-light box model for the fixed POT atlas."""
    levels = [atlas]
    decode = tuple(srgb_decode(i / 255.) for i in range(256))
    while levels[-1][:2] != (1, 1):
        width, height, pixels = levels[-1]
        require(width == height and width % 2 == 0, "unsupported authored mip extent")
        half = width // 2
        data = bytearray(half * half * 4)
        for y in range(half):
            for x in range(half):
                top = 4 * (2 * y * width + 2 * x)
                indices = (top, top + 4, top + width * 4, top + width * 4 + 4)
                offset = 4 * (y * half + x)
                for c in range(3):
                    linear = sum(decode[pixels[i + c]] for i in indices) * .25
                    data[offset + c] = math.floor(clamp(srgb_encode(linear)) * 255 + .5)
                data[offset + 3] = (sum(pixels[i + 3] for i in indices) + 2) // 4
        levels.append((half, half, bytes(data)))
    return levels


def linear_taps(extent, uv):
    width, height = extent
    x, y = (u * size - .5 for u, size in zip(uv, (width, height), strict=True))
    lo_x, lo_y = math.floor(x), math.floor(y)
    u, v = x - lo_x, y - lo_y
    for dx, dy, weight in ((0, 0, (1 - u) * (1 - v)), (1, 0, u * (1 - v)),
                           (0, 1, (1 - u) * v), (1, 1, u * v)):
        index = 4 * (clamp(lo_y + dy, 0, height - 1) * width + clamp(lo_x + dx, 0, width - 1))
        if weight > 0:
            yield index, weight


def linear_texel(atlas, uv):
    result = [0., 0., 0.]
    pixels = atlas[2]
    for index, weight in linear_taps(atlas[:2], uv):
        for i in range(3):
            result[i] += weight * srgb_decode(pixels[index + i] / 255.)
    return result


def trilinear_texel(chain, uv, lod):
    first, last = math.floor(lod), math.ceil(lod)
    lower = linear_texel(chain[first], uv)
    if first == last:
        return lower
    upper = linear_texel(chain[last], uv)
    return [a + (b - a) * (lod - first) for a, b in zip(lower, upper, strict=True)]


def source_rgba(row, chain, lod, material, camera, gain):
    rgb = trilinear_texel(chain, varying(row.triangle, row.weights, 4), lod)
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


def source_rgb_interval(row, bounds, lod_range, material, camera, gain):
    """Enclose the existing shader equation over source-derived RGB mip bytes."""
    _, lod_low, lod_high = lod_range
    lod_endpoints = (lod_low, lod_high, *range(math.ceil(lod_low), math.floor(lod_high) + 1))
    # Clamp-to-edge bilinear and trilinear interpolation use nonnegative
    # weights. With the admitted opaque material and fixed lighting, each
    # final channel increases monotonically with the input linear texel.
    lower = [(width, height, low) for width, height, low, _ in bounds]
    upper = [(width, height, high) for width, height, _, high in bounds]
    floor = [source_rgba(row, lower, lod, material, camera, gain) for lod in lod_endpoints]
    ceil = [source_rgba(row, upper, lod, material, camera, gain) for lod in lod_endpoints]
    return [min(values) for values in zip(*floor)], [max(values) for values in zip(*ceil)]


def rgb_interval_within_limit(observed, lower, upper):
    return (observed[3] == lower[3] == upper[3] == 255 and
            all(hi - RGB_TOLERANCE <= value <= lo + RGB_TOLERANCE
                for value, lo, hi in zip(observed[:3], lower[:3], upper[:3], strict=True)))


def source_selection(audit, geometry, model, mvp, chain, camera, gain):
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
    visible, blocked, expected = {}, {}, {}
    source_visible = inside_quads = 0
    for pixel, item in nearest_worn.items():
        if item.margin < PROBE_MARGIN:
            continue
        foreground = nearest(body_geometry, pixel)
        if item.depth + DEPTH_TOLERANCE < (foreground.depth if foreground else 1):
            source_visible += 1
            footprint = implicit_lod(pixel, item, chain[0][:2], len(chain) - 1)
            if footprint is None:
                continue
            inside_quads += 1
            ideal, lower, upper = footprint
            material = geometry[item.primitive][-1]
            rgb = source_rgba(item, chain, ideal, material, camera, gain)
            # Trilinear channel extrema lie at the LOD interval endpoints or
            # an integer level. Admissibility uses only the authored texture.
            boundaries = (lower, upper, *range(math.ceil(lower), math.floor(upper) + 1))
            endpoint_colors = [source_rgba(item, chain, lod, material, camera, gain) for lod in boundaries]
            if any(abs(a - b) > RGB_TOLERANCE for row in endpoint_colors for a, b in zip(rgb, row, strict=True)):
                continue
            visible[pixel] = item
            expected[pixel] = footprint, rgb
        elif foreground and foreground.margin >= PROBE_MARGIN and foreground.depth + DEPTH_TOLERANCE < item.depth:
            blocked[pixel] = (foreground, item)
    counts = {"visible_geometry": source_visible, "interior_quad": inside_quads, "lod_stable": len(visible),
              "lod_stable_minified": sum(lod[0] > 0 for lod, _ in expected.values()), "body_foreground": len(blocked)}
    try:
        selected = three_spread(visible)
    except ValueError as error:
        raise ValueError(f"worn source cannot qualify three visible texture probes: {counts}") from error
    require(blocked, f"worn source lacks a distinct earlier actor foreground control: {counts}")
    pixel = max(blocked, key=lambda p: min(x.margin for x in blocked[p]))
    return [(p, visible[p], *expected[p]) for p in selected], (pixel, *blocked[pixel]), counts


def verify_atlas_readback(audit, folder, chain, selected, *, source_bounds=None):
    worn = audit["worn"]
    record = worn["atlas_readback"]
    require_frame_id(audit, record, IDS, "same-frame actual worn atlas")
    bound = worn["primitives"][0]["texture"]
    require(int_in(record["texture"], bound, bound),
            "actual worn atlas readback has a different texture identity")
    require(record["schema"] == "natural-worn-atlas-readback.v1" and record["accepted"] is True
            and record["state_restored"] is True and record["file"] == MIP_FILE
            and record["format"] == "concatenated-rgba8-texrow-zero-first"
            and int_in(record["levels_read"], 10, 10) and int_in(record["bytes"], 1398100, 1398100),
            "incomplete actual worn atlas capture")
    expected_state = {"active_texture", "texture_2d", "pixel_pack_buffer", "pack_alignment",
                      "pack_row_length", "pack_skip_rows", "pack_skip_pixels", "pack_swap_bytes",
                      "pack_image_height", "pack_skip_images", "pack_lsb_first"}
    before, after = record["before"], record["after"]
    require(set(before) == expected_state == set(after) and before == after
            and all(type(v) is int and v >= 0 for v in (*before.values(), *after.values()))
            and before["pack_alignment"] in (1, 2, 4, 8)
            and all(before[k] in (0, 1) for k in ("pack_swap_bytes", "pack_lsb_first")),
            "actual texture, PBO or PACK state did not restore exactly")
    groups = record["errors"]
    require(set(groups) == {"prior", "snapshot", "setup", "profile", "restore", "post_snapshot"},
            "incomplete atlas GL error groups")
    for label, errors in groups.items():
        verify_errors(errors, [], f"atlas {label}")
    lod = record["lod"]
    require(lod == {"min": -1000, "max": 1000, "bias": 0, "base_level": 0,
                    "max_level": worn["texture_profile"]["max_level"], "anisotropy": 1, "srgb_decode": 0x8A49}
            and int_in(lod["max_level"], 9, 2**31 - 1), "unsupported actual worn texture LOD parameters")
    payload = (folder / MIP_FILE).read_bytes()
    require(len(payload) == record["bytes"], "truncated actual worn atlas payload")
    offset, comparison, measured = 0, [], []
    for level, (metadata, (width, height, predicted)) in enumerate(zip(record["levels"], chain, strict=True)):
        size = len(predicted)
        require(all(int_in(metadata[k], v, v) for k, v in
                    {"level": level, "width": width, "height": height, "bytes": size,
                     "offset": offset, "internal_format": 0x8C43}.items()),
                "actual worn atlas mip level, format or contiguous offset differs")
        verify_errors(metadata["errors"], [], f"atlas level {level}")
        actual = payload[offset:offset + size]
        differences = [abs(a - b) for a, b in zip(predicted, actual, strict=True)]
        comparison.append({"level": level, "size": [width, height], "source_box_sha256": sha256(predicted),
                           "observed_sha256": sha256(actual), "different_bytes": sum(d != 0 for d in differences),
                           "max_byte_delta": max(differences)})
        measured.append(actual)
        offset += size
    require(offset == len(payload) and measured[0] == chain[0][2],
            "worn atlas level zero differs from pinned texture")
    footprints = []
    for pixel, row, (_, lower, upper), _ in selected:
        uv = varying(row.triangle, row.weights, 4)
        needed = [(level, index) for level in range(math.floor(lower), math.ceil(upper) + 1)
                  for index in sorted({index for index, _ in linear_taps(chain[level][:2], uv)})]
        changed = [{"level": level, "byte_offset": index, "source_rgb": list(chain[level][2][index:index + 3]),
                    "observed_rgb": list(measured[level][index:index + 3])}
                   for level, index in needed if chain[level][2][index:index + 3] != measured[level][index:index + 3]]
        footprints.append({"pixel_gl": pixel, "texels": len(needed), "different_texels": changed})
    same_footprints = bool(footprints) and not any(row["different_texels"] for row in footprints)
    result = {"encoded_rgba_sha256": sha256(payload), "filter_model": "repeated 2x2 linear-light box",
              "all_levels_exact": not any(row["different_bytes"] for row in comparison),
              "selected_rgb_footprints_exact": same_footprints,
              "scope_status": ("PASS_SELECTED_SOURCE_FOOTPRINTS" if same_footprints else
                               "OPEN_DRIVER_MIP_VARIATION" if footprints else "UNTESTED_NO_QUALIFIED_SOURCE_PROBES"),
              "levels": comparison, "selected_footprints": footprints}
    if source_bounds is not None:
        outer = compare_mips(source_bounds, payload)
        transitions = observed_transitions(source_bounds, measured)
        passed = not any(row["below"] or row["above"] for row in (*outer, *transitions))
        result["source_box_interval"] = {"passed": passed, "source_interval_all_levels": outer,
                                         "actual_parent_child_consistency": transitions,
                                         "scope": "conditional 2x2 box with outward UNORM8 quantization"}
    return result


def verify_capture(report_path, fixture_path, *, contract=EXACT_CONTRACT):
    schema = VERDICT_SCHEMAS[contract]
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
    chain = srgba8_mip_chain(atlas)
    source_bounds = pyramid(atlas) if contract == INTERVAL_CONTRACT else None
    folder = report_path.parent
    try:
        selected, (control, front, hidden), counts = source_selection(audit, geometry, model, mvp, chain, camera, gain)
    except ValueError as error:
        return {"schema": schema, "passed": False, "failure": str(error), "field": field, "gain": gain,
                "atlas": verify_atlas_readback(audit, folder, chain, [], source_bounds=source_bounds)}
    ranges = [source_rgb_interval(row, source_bounds, lod, geometry[row.primitive][-1], camera, gain)
              for _, row, lod, _ in selected] if source_bounds is not None else [None] * len(selected)
    mip_proof = verify_atlas_readback(audit, folder, chain, selected, source_bounds=source_bounds)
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
    for (pixel, row, (ideal, lower, upper), rgb), rgb_range in zip(selected, ranges, strict=True):
        diagnostic = check_world_depth(payload, width, pixel, row)
        x, y = pixel
        offset = 4 * ((height - 1 - y) * width + x)
        observed = list(pixels[offset:offset + 4])
        rgb_pass = observed[3] == 255 and all(abs(a - b) <= RGB_TOLERANCE
                                             for a, b in zip(rgb[:3], observed[:3], strict=True))
        result = {**diagnostic, "primitive": row.primitive, "expected_rgba": rgb, "observed_rgba": observed,
                  "rgb_pass": rgb_pass, "source_lod": ideal, "source_lod_interval": [lower, upper]}
        if rgb_range is not None:
            low_rgb, high_rgb = rgb_range
            require(all(lo <= value <= hi for lo, value, hi in zip(low_rgb, rgb, high_rgb, strict=True)),
                    "nominal source RGB falls outside its source interval")
            result.update(nominal_rgb_pass=rgb_pass, expected_rgba_interval={"lower": low_rgb, "upper": high_rgb},
                          rgb_pass=rgb_pass and rgb_interval_within_limit(observed, low_rgb, high_rgb))
        probes.append(result)
    rgb_pass = all(probe["rgb_pass"] for probe in probes)
    if source_bounds is not None:
        mip_pass = mip_proof["source_box_interval"]["passed"]
        mip_failure = "actual worn mip chain falls outside the preregistered source box interval family"
        rgb_failure = "worn RGB does not match every admissible source endpoint within two codes"
        scope = "one actual leather_head instance under the source-derived mip interval and original RGB limit"
    else:
        mip_pass = mip_proof["selected_rgb_footprints_exact"]
        mip_failure = "selected driver mip footprint differs from the independent source model"
        rgb_failure = "worn source RGB differs"
        scope = "one actual leather_head modern authored-wear instance, with exact selected mip footprints and source RGB"
    passed = rgb_pass and mip_pass
    return {"schema": schema, "passed": passed, "field": field, "gain": gain,
            "failure": None if passed else (rgb_failure if not rgb_pass else mip_failure),
            "atlas": mip_proof,
            "identity": {k: frame[k] for k in IDS}, "accepted_source_candidates": counts, "probes": probes,
            "foreground_control": control_row, "depth_sha256": sha256(payload), "png_sha256": sha256(png),
            "scope": scope}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--contract", choices=tuple(VERDICT_SCHEMAS), default=EXACT_CONTRACT)
    args = parser.parse_args()
    try:
        result = verify_capture(args.report, args.fixture, contract=args.contract)
    except (ValueError, IndexError, KeyError, TypeError, OSError, struct.error) as error:
        result = {"schema": VERDICT_SCHEMAS[args.contract], "passed": False, "failure": str(error)}
    with args.output.open("x", encoding="utf-8") as output:
        json.dump(result, output, indent=2)
        output.write("\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
