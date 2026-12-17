"""Source-derived material and depth reference for the saved loose raw_meat visit."""

import argparse
from dataclasses import dataclass
import itertools
import json
import math
from pathlib import Path
import struct

from engine_legacy_fp_reference import decode_png_rgba, field_gain, int_in, require, sha256
from engine_fp_arm_material_reference import verify_color_readback
from engine_fp_tool_depth_readback_state import verify_state
from engine_modern_fp_tool_occlusion import DEPTH_TOLERANCE, product, scale, translate
from engine_modern_fp_tool_reference import clamp, dot, numbers, source_accessor, srgb_decode, srgb_encode, transform, unit
from engine_modern_item_field_observation import expected_fog
from engine_natural_worn_reference import linear_texel
from engine_natural_worn_mip_interval import compare_mips, pyramid
from engine_skinned_rat_reference import camera_matrices, float32


ROOT = Path(__file__).resolve().parents[1]
REPLAY = ROOT / "build/desktop-msvc/s5-modern-pending-replay"
PREPARED = REPLAY / "source-scope-7a6bba0-r2"
SOURCE = PREPARED / "isolated-runtime/models/items/raw_meat"
MODEL_HASHES = {
    "model.gltf": "0a881185ee4ddaf2122f9d4cabb7187e04c9befe91b6cfd44b0e559fd7a26039",
    "model.bin": "04bc70eedfc1e026ec716b5e7e82e2afcb3abee0254d3c9ed1c36f0a351afea8",
    "textures/diffuse.png": "cd36d86be14b61d3f02ad52a617557cf4950b27131d1645c74abe3bc6ae6d7f4",
}
DEFINITION = ROOT / "bin/content/items/raw_meat.json"
DEFINITION_SHA = "348320322ef8068b53dc8e4003dbcb7e4cb60c8b4b110f4dbaec0d0b35c8719c"
SHADERS = {
    "item_surface.vert": "9fcd0a6657f34552fa98797ab7da9e1c323f195148c6583a8bff07841ff2b9c5",
    "item_surface.frag": "599880f34ca01bd4d52caaad89239a41bb3ee3eeaac5283304fd56a6ecc02d19",
}
INSPECTION = REPLAY / "native-current/captures/inspection_0027.png.json"
INSPECTION_SHA = "7332913cd53d93c97101c7a399ee9a044aa9fb938c1ea0f802edafef60686072"
CONFIG = PREPARED / "isolated-runtime/config.json"
CONFIG_SHA = "438dfcd0b3e16a9b4038518085f7807b0e448bcb65d1d83c0baf5ae3d441fbda"
RECONSTRUCTION_SHA = "c00b91cf6cc3bdce4a95d5cff6d68966d4778e67a9d073181dc806e06e0c2701"
SIZE = (.24, .10, .16)
EXTENT = (1280, 720)
INSTANCE = 117625122491269154
CELL = (-326, -60, 51)
SECTION = (-21, -4, 3)
RGB_ERROR = 2
# A 1/16px grid is desktop GL's minimum raster precision. Require one
# additional grid unit to leave room for source-to-binary32 projection error.
PIXEL_GUARD = .125
UNIT_ROUNDOFF = 2**-24
GAMMA_DOT4 = 7 * UNIT_ROUNDOFF / (1 - 7 * UNIT_ROUNDOFF)
# Reserve one D24 unit for fixed-point conversion and one binary32 ULP
# for the depth calculation/readback in this normalized range.
DEPTH_STORE_ERROR = 1 / (2**24 - 1) + 2**-24
BOUND_VERTEX_DEPTH_ERROR = 4 * UNIT_ROUNDOFF


@dataclass(frozen=True)
class Primitive:
    positions: tuple
    normals: tuple
    uvs: tuple
    indices: tuple
    color: tuple
    metallic: float
    roughness: float
    emissive: tuple


@dataclass(frozen=True)
class Source:
    primitives: tuple
    center: tuple
    bounds: tuple
    mips: tuple


@dataclass(frozen=True)
class ScreenVertex:
    xy: tuple
    depth: float
    inv_w: float
    uv: tuple
    position: tuple
    normal: tuple
    depth_error: float


@dataclass(frozen=True)
class Fragment:
    primitive: int
    triangle: int
    vertices: tuple
    depth: float
    near: float
    far: float
    interior: bool


def pinned(path, digest):
    data = path.read_bytes()
    require(sha256(data) == digest, f"source bytes differ for {path.name}")
    return data


def load_source():
    blobs = {name: pinned(SOURCE / name, digest) for name, digest in MODEL_HASHES.items()}
    for name, digest in SHADERS.items():
        pinned(ROOT / "shaders" / name, digest)
    item = json.loads(pinned(DEFINITION, DEFINITION_SHA))
    require(item["id"] == "raw_meat" and item["model"] == "models/items/raw_meat/model.gltf"
            and tuple(item["physical"]["size"]) == SIZE
            and item["visual"]["presentations"]["ground_scale"] == 1, "source item definition mismatch")
    reconstruction = json.loads(pinned(PREPARED / "reconstruction.json", RECONSTRUCTION_SHA))
    scene = reconstruction["scene"]
    body, = (row for row in reconstruction["body_records"] if row["instance"] == INSTANCE)
    require(scene["name"] == "open-sky-plane" and scene["lighting_fixture"]["sky_level"] == 15
            and scene["plane_bounds"]["floor"] == -60.5 and body["item"] == "raw_meat"
            and body["id"] == 18 and body["motion"] == "resting"
            and body["position"] == [-326., -60.439999999254944, 51.]
            and body["carrier"] == body["creature"] == 0 and body["flying"] is False,
            "reconstructed body or independently authored floor/skylight differs")
    model = json.loads(blobs["model.gltf"])
    require(model["nodes"] == [{"name": "raw_meat", "mesh": 0}]
            and model["scenes"][0]["nodes"] == [0]
            and model["extras"]["visual_bindings"] == []
            and "ground_euler_deg" not in model["extras"]["presentation"],
            "unsupported source item node or grounded presentation")
    texture, = model["textures"]
    require(model["images"][texture["source"]]["uri"] == "textures/diffuse.png",
            "source item albedo mismatch")
    data = blobs["model.bin"]
    primitives = []
    for index, part in enumerate(model["meshes"][0]["primitives"]):
        require(part["material"] == index and part["mode"] == 4, "source item indexed order mismatch")
        material = model["materials"][index]
        pbr = material["pbrMetallicRoughness"]
        require(material.get("alphaMode", "OPAQUE") == "OPAQUE"
                and pbr["baseColorTexture"] == {"index": 0}, "unsupported source albedo material")
        attr = part["attributes"]
        positions = tuple(source_accessor(model, data, attr["POSITION"], "VEC3", 5126, struct.Struct("<3f")))
        normals = tuple(source_accessor(model, data, attr["NORMAL"], "VEC3", 5126, struct.Struct("<3f")))
        uvs = tuple(source_accessor(model, data, attr["TEXCOORD_0"], "VEC2", 5126, struct.Struct("<2f")))
        indices = tuple(row[0] for row in source_accessor(
            model, data, part["indices"], "SCALAR", 5125, struct.Struct("<I")))
        require(len(positions) == len(normals) == len(uvs)
                and all(0 <= i < len(positions) for i in indices), "source item attribute/index mismatch")
        primitives.append(Primitive(positions, normals, uvs, indices,
                                    tuple(pbr.get("baseColorFactor", [1, 1, 1, 1])),
                                    pbr["metallicFactor"], pbr["roughnessFactor"],
                                    tuple(material["emissiveFactor"])))
    require([len(part.indices) for part in primitives] == [60, 84, 60], "source item draw count mismatch")
    points = [point for part in primitives for point in part.positions]
    low, high = tuple(map(min, zip(*points))), tuple(map(max, zip(*points)))
    center = ((low[0] + high[0]) * .5, low[1] + SIZE[1] * .5, (low[2] + high[2]) * .5)
    atlas = decode_png_rgba(blobs["textures/diffuse.png"])
    require(atlas[:2] == (256, 256), "unexpected source item albedo extent")
    return Source(tuple(primitives), center, (low, high), tuple(pyramid(atlas)))


def model_matrix(source, position, age):
    # The archived GroundScale and GroundEuler are exactly 1 and identity.
    angle = float32(float32(age) * float32(.4))
    c, s = float32(math.cos(angle)), float32(math.sin(angle))
    spin = (c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1)
    model = product(translate(*position), spin, scale(1, 1, 1),
                    translate(*(-float32(axis) for axis in source.center)))
    return tuple(map(float32, model))


def project(source, model, view, projection):
    mvp = product(projection, view, model)
    mesh = []
    for part in source.primitives:
        vertices = []
        for pos, uv, normal in zip(part.positions, part.uvs, part.normals, strict=True):
            homogeneous = (*pos, 1)
            x, y, z, w = transform(mvp, homogeneous, 4)
            require(w > 0 and -w < z < w, "source item crosses camera clipping")
            ez, ew = (GAMMA_DOT4 * sum(abs(mvp[4 * i + row] * value)
                                     for i, value in enumerate(homogeneous)) for row in (2, 3))
            require(w > ew and z > ez, "source item has nonpositive scoped clip Z/W")
            error = .5 * max(z / w - (z - ez) / (w + ew), (z + ez) / (w - ew) - z / w)
            vertices.append(ScreenVertex((.5 * (1 + x / w) * EXTENT[0], .5 * (1 + y / w) * EXTENT[1]),
                                         .5 * (1 + z / w), 1 / w, uv, transform(model, (*pos, 1), 3),
                                         transform(model, (*normal, 0), 3),
                                         error + BOUND_VERTEX_DEPTH_ERROR + DEPTH_STORE_ERROR))
        mesh.append(vertices)
    return mesh, mvp


def weights(vertices, xy):
    (ax, ay), (bx, by), (cx, cy) = (v.xy for v in vertices)
    px, py = xy
    denominator = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
    if abs(denominator) < 1e-10:
        return None
    a = ((by - cy) * (px - cx) + (cx - bx) * (py - cy)) / denominator
    b = ((cy - ay) * (px - cx) + (ax - cx) * (py - cy)) / denominator
    return a, b, 1 - a - b


def depth_at(vertices, barycentric):
    return sum(vertex.depth * w for vertex, w in zip(vertices, barycentric, strict=True))


def perspective(fragment, xy, attribute):
    ratios = [w * vertex.inv_w for vertex, w in zip(fragment.vertices, weights(fragment.vertices, xy), strict=True)]
    total = sum(ratios)
    require(total > 0, "unbounded source perspective interpolation")
    return tuple(sum(value * w for value, w in zip(values, ratios, strict=True)) / total
                 for values in zip(*(getattr(vertex, attribute) for vertex in fragment.vertices)))


def raster(source, mesh):
    covered = {}
    for part_id, (part, projected) in enumerate(zip(source.primitives, mesh, strict=True)):
        for offset in range(0, len(part.indices), 3):
            vertices = tuple(projected[i] for i in part.indices[offset:offset+3])
            xs, ys = zip(*(v.xy for v in vertices))
            for y in range(max(0, math.floor(min(ys))), min(EXTENT[1], math.ceil(max(ys)))):
                for x in range(max(0, math.floor(min(xs))), min(EXTENT[0], math.ceil(max(xs)))):
                    center = weights(vertices, (x + .5, y + .5))
                    if center is None:
                        continue
                    corners = [weights(vertices, (x + .5 + dx, y + .5 + dy))
                               for dx, dy in itertools.product((-PIXEL_GUARD, PIXEL_GUARD), repeat=2)]
                    # Leave possible edge competitors in the depth set. They
                    # may disqualify a point even if their center misses.
                    if any(max(w[i] for w in corners) < 0 for i in range(3)):
                        continue
                    depths = [depth_at(vertices, w) for w in corners]
                    covered.setdefault((x, y), []).append(
                        Fragment(part_id, offset // 3, vertices, depth_at(vertices, center),
                                 min(depths), max(depths), min(map(min, corners)) > 0))
    return covered


def lod_endpoints(fragment, pixel, last):
    x, y = (axis & ~1 for axis in pixel)
    # The default implicit derivatives may use helper invocations outside a
    # primitive. Extrapolate the same perspective plane within this 2x2 quad.
    uv = [perspective(fragment, (x + dx + .5, y + dy + .5), "uv")
          for dx, dy in ((0, 0), (1, 0), (0, 1), (1, 1))]
    def difference(a, b):
        return tuple((uv[b][i] - uv[a][i]) * 256 for i in range(2))
    horizontal = (difference(0, 1), difference(2, 3))
    vertical = (difference(0, 2), difference(1, 3))
    low = min(max(abs(value) for value in (*dx, *dy))
              for dx, dy in itertools.product(horizontal, vertical))
    high = max(math.sqrt(2) * max(sum(map(abs, dx)), sum(map(abs, dy)))
               for dx, dy in itertools.product(horizontal, vertical))
    low, high = (clamp(math.log2(rho), 0, last) if rho > 0 else 0 for rho in (low, high))
    return (low, *range(math.ceil(low), math.floor(high) + 1), high)


def trilinear(mips, uv, lod, upper):
    lower_level, upper_level = math.floor(lod), math.ceil(lod)
    low = linear_texel((*mips[lower_level][:2], mips[lower_level][3 if upper else 2]), uv)
    if lower_level == upper_level:
        return low
    high = linear_texel((*mips[upper_level][:2], mips[upper_level][3 if upper else 2]), uv)
    return tuple(a + (b - a) * (lod - lower_level) for a, b in zip(low, high, strict=True))


def shader_rgb(texel, position, normal, material, render, gain, fog):
    n, l = unit(normal), unit(render["light_direction"])
    eye = unit(tuple(a - b for a, b in zip(render["camera"], position, strict=True)))
    half = unit(tuple(a + b for a, b in zip(eye, l, strict=True)))
    diffuse = max(dot(n, l), 0)
    rough = clamp(material.roughness, .1, 1)
    highlight = max(dot(n, half), 0) ** (64 + (8 - 64) * rough)
    ambient = clamp(render["ambient"], 0, 1)
    rgb = []
    for i in range(3):
        albedo = texel[i] * material.color[i]
        specular = (.035 * (1 - material.metallic) + albedo * .16 * material.metallic) * highlight * (1 - .65 * rough)
        lit = (albedo * (ambient + (1 - ambient) * diffuse) + specular) * gain + material.emissive[i]
        result = lit * (1 - fog) + srgb_decode(render["fog_color"][i]) * fog
        rgb.append(round(255 * clamp(srgb_encode(result), 0, 1)))
    return tuple(rgb)


def pixel_interval(source, fragment, pixel, render, gain, fog):
    xy = tuple(axis + .5 for axis in pixel)
    uv, position, normal = (perspective(fragment, xy, attr) for attr in ("uv", "position", "normal"))
    lod = lod_endpoints(fragment, pixel, len(source.mips)-1)
    vals = [shader_rgb(trilinear(source.mips, uv, level, hi), position, normal,
                       source.primitives[fragment.primitive], render, gain, fog)
            for level, hi in itertools.product(lod, (False, True))]
    return (tuple(map(min, zip(*vals))), tuple(map(max, zip(*vals)))), (lod[0], lod[-1])


def candidate_pixels(source, mesh, render, gain, fog, *, all_interiors=False):
    pixels = raster(source, mesh)
    counts = {"potential_item_pixels": len(pixels), "unique_interior_depth": 0, "qualified_rgb_interval": 0}
    result = {}
    for xy, stack in sorted(pixels.items()):
        front = min(stack, key=lambda fragment: fragment.depth)
        if not front.interior or any(other is not front and front.far >= other.near for other in stack):
            continue
        counts["unique_interior_depth"] += 1
        (low, high), lod = pixel_interval(source, front, xy, render, gain, fog)
        (wrong_low, wrong_high), _ = pixel_interval(source, front, xy, render, 0, fog)
        strict = all(hi - lo <= 2 * RGB_ERROR for lo, hi in zip(low, high, strict=True))
        counts["qualified_rgb_interval"] += strict
        if not strict and not all_interiors:
            continue
        result[xy] = {
            "pixel": xy, "primitive": front.primitive, "triangle": front.triangle, "expected_depth": front.depth,
            "depth_interval": (front.near, front.far), "min_rgb": low, "max_rgb": high,
            "lod_interval": lod, "strict_all_endpoints_possible": strict,
            "depth_arithmetic_budget": max(v.depth_error for v in front.vertices),
            "zero_gain_min_rgb": wrong_low, "zero_gain_max_rgb": wrong_high,
            "zero_gain_source_intervals_disjoint": any(
                a - RGB_ERROR > b + RGB_ERROR or c - RGB_ERROR > d + RGB_ERROR
                for a, b, c, d in zip(low, wrong_high, wrong_low, high, strict=True)),
        }
    return result, counts


def floor_depth(pixel, eye, view, projection):
    """Analytic projected open-sky-plane floor depth, including the guard square."""
    depths = []
    for dx, dy in itertools.product((-PIXEL_GUARD, PIXEL_GUARD), repeat=2):
        x, y = (2 * (axis + .5 + offset) / dim - 1
                for axis, offset, dim in zip(pixel, (dx, dy), EXTENT, strict=True))
        ray_y = -view[6] + view[4] * x / projection[0] + view[5] * y / projection[5]
        distance = (-60.5 - eye[1]) / ray_y
        require(distance > 0, "source look-at ray misses the authored floor")
        depths.append(.5 * (1 - projection[10] + projection[14] / distance))
    return min(depths), max(depths)


def material_depth_eligible(probe, floor):
    # Independent lower separation from the authored plane. The recorded
    # prefix still has to clear this complete source interval at runtime.
    return floor[0] - probe["depth_interval"][1] > 2 * probe["depth_arithmetic_budget"]


def archived_inspection_camera():
    receipt = json.loads(pinned(INSPECTION, INSPECTION_SHA))
    require(receipt["capture_id"] == 27 and (receipt["width"], receipt["height"]) == EXTENT,
            "authored inspection capture identity differs")
    yaw, pitch = map(math.radians, (receipt["yaw"], receipt["pitch"]))
    front = (math.cos(yaw) * math.cos(pitch), math.sin(pitch), math.sin(yaw) * math.cos(pitch))
    return receipt["position"], front


def source_preflight(source, legacy_model=False):
    """Fixed archived inspection metadata and analytic ordinary spin, no image payloads."""
    eye, front = archived_inspection_camera()
    view, projection = camera_matrices(eye, front, (0, 1, 0), 90, .1, 512, EXTENT)
    position = tuple(map(float32, (-326, -60.439999999254944, 51)))
    if legacy_model:
        # The first read-only comparison reused an earlier observed *input*
        # profile. Its environment/fog facts are not live acceptance inputs.
        archived = json.loads(pinned(REPLAY / "native-current/captures/modern_item_current.png.item.json",
                                     "345e8fa83ffa81ca97afc43a9ac4d8c6189f1dcc859de89938cafe11e2a2f425"))
        ages = (0., 1.9635, 3.927, 5.89, 7.85, 9.817, 11.78, 13.744)
        render = archived["render_inputs"] | {"camera": eye}
        gain = archived["presentation"]["cpu_gain"]
    else:
        ages = [i / 512 * math.tau / .4 for i in range(512)]
        render = {"camera": eye, "ambient": .65, "light_direction": (-.4, .8, .6), "fog_color": (0, 0, 0)}
        config = json.loads(pinned(CONFIG, CONFIG_SHA))
        require(config["render"]["distance_fog_horizontal"] is True
                and math.dist(position[::2], eye[::2]) < 16,
                "authored dry inspection is not inside the horizontal no-fog radius")
        gain = field_gain(15, 0, {"day_night_factor": 1., "moon_night_factor": .22,
                                  "weather_sky_attenuation": .972,
                                  "precipitation_intensity": 0., "min_ambient": .12})
    rows = []
    for age in ages:
        model = model_matrix(source, position, age)
        mesh, _ = project(source, model, view, projection)
        fog = expected_fog(model[12:15], render) if legacy_model else 0.
        candidates, counts = candidate_pixels(source, mesh, render, gain, fog, all_interiors=True)
        for xy, probe in candidates.items():
            floor = floor_depth(xy, eye, view, projection)
            probe["floor_depth_interval"] = floor
            probe["positive_floor_gap_lower"] = floor[0] - probe["depth_interval"][1]
            probe["prior_fp_point_tolerance_separates_floor"] = (
                probe["positive_floor_gap_lower"] > DEPTH_TOLERANCE)
            probe["source_depth_separates_floor"] = material_depth_eligible(probe, floor)
        rows.append({"age_synthetic_analytical_only": age, "counts": counts, "candidates": list(candidates.values())})
    report = {
        "schema": "modern-pending-material-source-preflight.v1",
        "status": "GEOMETRY_AND_SHADER_SOURCE_ONLY_NATIVE_UNTESTED",
        "profile": "first-eight-source-evaluation" if legacy_model else "one-source-period-depth-and-mip-evaluation",
        "camera": {"inspection_receipt_sha256": INSPECTION_SHA, "position": eye, "front": front,
                   "extent": EXTENT, "fov_deg": 90, "near_plane": .1, "far_plane": 512},
        "fixed_inputs": {"instance": INSTANCE, "cell": CELL, "model_sha256": MODEL_HASHES,
                         "definition_sha256": DEFINITION_SHA, "shader_sha256": SHADERS,
                         "body_position": position, "age_runtime": "not archived",
                         "ground_scale": 1, "physical_size": SIZE, "camera_fog": 0.},
        "criteria": {"center_guard_px": PIXEL_GUARD, "rgb_error_codes": RGB_ERROR,
                     "mip_scope": "2x2 helper UV gradients and outward linear-light box source family",
                     "depth": "double projection interval before implementation/storage rounding; no D24 payload read",
                     "tested_ages_are_sampled": True, "inputs_selected_from_payloads": False},
        "minimum_maximum_counts": {name: [min(row["counts"][name] for row in rows),
                                            max(row["counts"][name] for row in rows)]
                                  for name in rows[0]["counts"]},
        "strict_rgb_eligible_age_count": sum(row["counts"]["qualified_rgb_interval"] > 0 for row in rows),
        "strict_rgb_plus_old_fp_depth_eligible_age_count": sum(
            any(p["strict_all_endpoints_possible"] and p["prior_fp_point_tolerance_separates_floor"]
                for p in row["candidates"]) for row in rows),
        "source_interval_plus_depth_eligible_age_count": sum(
            any(p["source_depth_separates_floor"] and p["zero_gain_source_intervals_disjoint"]
                for p in row["candidates"]) for row in rows),
        "age_rows": rows,
    }
    if legacy_model:
        report.pop("source_interval_plus_depth_eligible_age_count")
        for row in rows:
            for probe in row["candidates"]:
                for name in ("depth_arithmetic_budget", "zero_gain_min_rgb", "zero_gain_max_rgb",
                             "zero_gain_source_intervals_disjoint", "source_depth_separates_floor"):
                    del probe[name]
    return report


def near_numbers(actual, expected, limit, label):
    actual = numbers(actual, len(expected), label)
    require(max(abs(a - b) for a, b in zip(actual, expected, strict=True)) <= limit, f"{label} mismatch")
    return actual


def exact_fields(row, expected, label):
    require(all(type(row[key]) is type(value) and row[key] == value
                for key, value in expected.items()), f"{label} mismatch")


def source_geometry(source):
    vertices, indices, ranges = bytearray(), bytearray(), []
    for part in source.primitives:
        base = len(vertices) // 32
        ranges.append((len(indices), len(part.indices)))
        for pos, uv, normal in zip(part.positions, part.uvs, part.normals, strict=True):
            vertices.extend(struct.pack("<8f", *pos, *uv, *normal))
        indices.extend(struct.pack(f"<{len(part.indices)}I", *(base + i for i in part.indices)))
    return vertices, indices, ranges


def fnv64(payload):
    value = 14695981039346656037
    for byte in payload:
        value = ((value ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return value


def verify_projected_binding(matrix, source, projected):
    # Independently computed vertices remain the projection source. This check
    # reserves part of the screen guard and the named depth portion for the
    # discrepancy between the CPU reconstruction and the bound matrix.
    bound = numbers(matrix, 16, "actual primitive MVP")
    worst_xy = worst_depth = 0.
    for part, vertices in zip(source.primitives, projected, strict=True):
        for pos, vertex in zip(part.positions, vertices, strict=True):
            x, y, z, w = transform(bound, (*pos, 1), 4)
            require(w > 0, "actual item MVP places a source vertex behind the camera")
            screen = ((1 + x / w) * EXTENT[0] * .5, (1 + y / w) * EXTENT[1] * .5)
            worst_xy = max(worst_xy, *(abs(a - b) for a, b in zip(screen, vertex.xy, strict=True)))
            worst_depth = max(worst_depth, abs((1 + z / w) * .5 - vertex.depth))
    require(worst_xy <= PIXEL_GUARD / 4 and worst_depth <= BOUND_VERTEX_DEPTH_ERROR,
            "actual bound item projection exceeds source clip error budget")
    return worst_xy, worst_depth


def fps_camera_view(eye, front):
    """Reconstruct the regular first-person glm::lookAt input and float32 path."""
    def dot_f32(a, b):
        x, y, z = (float32(x * y) for x, y in zip(a, b, strict=True))
        return float32(float32(x + y) + z)

    def cross_f32(a, b):
        return tuple(float32(float32(a[i] * b[j]) - float32(a[j] * b[i]))
                     for i, j in ((1, 2), (2, 0), (0, 1)))

    def length_f32(axis):
        length = float32(math.sqrt(dot_f32(axis, axis)))
        require(length > 1e-6, "degenerate ordinary first-person camera basis")
        return length

    def divide_unit(axis):
        length = length_f32(axis)
        return tuple(float32(component / length) for component in axis)

    def glm_unit(axis):
        inverse = float32(1 / length_f32(axis))
        return tuple(float32(component * inverse) for component in axis)

    # CameraBasisLogic.h derives a horizontal right from yaw. Its direction
    # is also determined by the horizontal projection of the captured Front.
    right = divide_unit((-front[2], 0., front[0]))
    camera_up = divide_unit(cross_f32(right, front))
    # The controller returns an already rounded vec3 target. At the historical
    # far coordinates, subtracting eye from target does not recover Front.
    target = tuple(float32(a + b) for a, b in zip(eye, front, strict=True))
    forward = glm_unit(tuple(float32(a - b) for a, b in zip(target, eye, strict=True)))
    side = glm_unit(cross_f32(forward, camera_up))
    up = cross_f32(side, forward)
    return (tuple(value for axis in range(3) for value in (side[axis], up[axis], -forward[axis], 0.))
            + (-dot_f32(side, eye), -dot_f32(up, eye), dot_f32(forward, eye), 1.))


def source_frame(frame, source, phase):
    exact_fields(frame, {"schema": "modern-pending-material-frame.v1", "phase": phase,
                         "item_instance": INSTANCE, "framebuffer_srgb": False, "admissions": 1,
                         "matching_requests": 1, "passed_capture_contract": True},
                 "same ordinary physical item and phase")
    for key in ("world_epoch", "streaming_frame_epoch", "body_id", "rendered_frame_sequence"):
        require(int_in(frame[key], 1, 2**63 - 1), f"invalid selected frame {key}")
    require(Path(frame["asset_path"]).resolve() == ROOT / "bin/models/items/raw_meat/model.gltf",
            "actual item model path differs from the original pinned asset")
    raw = frame["body"]
    exact_fields(raw, {"on_support": True, "flying": False, "carried": False}, "resting loose source item")
    pos = numbers(raw["position"], 3, "current raw body position")
    near_numbers(pos, (-326, -60.439999999254944, 51), 16 * UNIT_ROUNDOFF * 64, "original saved resting body")
    near_numbers(raw["physical_size"], SIZE, UNIT_ROUNDOFF, "unmodified item physical size")
    near_numbers([raw["ground_scale"]], [1.], 0, "unmodified item ground scale")
    numbers(raw["velocity"], 3, "raw resting body velocity")
    age, = numbers([raw["age"]], 1, "ordinary item age")
    require(age >= 0, "negative ordinary item age")
    model = model_matrix(source, pos, age)

    camera = frame["camera"]
    require(camera["viewport"] == [0, 0, *EXTENT], "wrong original camera viewport")
    eye = numbers(camera["position"], 3, "raw camera render position")
    front = numbers(camera["front"], 3, "raw camera front")
    up = near_numbers(camera["world_up"], (0., 1., 0.), UNIT_ROUNDOFF, "raw camera world-up")
    near_numbers([camera[key] for key in ("fov_deg", "near_plane", "far_plane", "aspect_ratio")],
                 [90., .1, 512., EXTENT[0] / EXTENT[1]], 2 * UNIT_ROUNDOFF, "fixed ordinary camera lens")
    require(abs(dot(front, front) - 1) < 16 * UNIT_ROUNDOFF and front[1] < 0,
            "invalid downward inspection camera basis")
    view = fps_camera_view(eye, front)
    _, projection = camera_matrices(eye, front, up, camera["fov_deg"],
                                    camera["near_plane"], camera["far_plane"], EXTENT)
    # The f32 lookAt origin dot products may cancel larger world coordinates.
    camera_precision = 16 * UNIT_ROUNDOFF * max(abs(value) for value in eye)
    near_numbers(camera["view"], view, camera_precision, "actual camera view")
    near_numbers(camera["projection"], projection, 4 * UNIT_ROUNDOFF, "actual camera projection")
    projected, _ = project(source, model, view, projection)

    light = frame["own_sample"]
    exact_fields(light, {"cell": list(CELL), "physical": True, "ready": phase == "current",
                         "state": 2 if phase == "current" else 1,
                         "packed": 15 if phase == "current" else None,
                         "rounded_cell_solid": False}, "actual typed physical own cell")
    require([math.floor(axis + .5) for axis in model[12:15]] == list(CELL)
            and int_in(light["field_incarnation"], 1, 2**63 - 1)
            and int_in(light["field_revision"], 1 if phase == "current" else 0, 2**63 - 1),
            "own field does not join the source item cell and resident incarnation")
    near_numbers(light["sample_position"], model[12:15], camera_precision, "same source sample origin")
    presentation = frame["presentation"]
    exact_fields(presentation, {"source": "current_own_sample" if phase == "current"
                               else "provisional_queue_light"}, "current or provisional light authority")
    near_numbers(presentation["sky_block"], (1., 0.), UNIT_ROUNDOFF, "source presentation sky/block")
    gain = field_gain(15, 0, frame["environment"])
    near_numbers([presentation["cpu_gain"]], (gain,), 16 * UNIT_ROUNDOFF, "source CPU field gain")
    render = frame["render_inputs"]
    near_numbers(render["camera"], eye, camera_precision, "ordinary item render camera")
    near_numbers(render["light_direction"], (-.4, .8, .6), UNIT_ROUNDOFF, "source item light direction")
    near_numbers([render["ambient"]], (.65,), UNIT_ROUNDOFF, "source item ambient")
    require(render["fog_enabled"] is True and render["fog_horizontal"] is True and render["fog_start"] >= 16
            and math.dist(eye[::2], model[12:15:2]) < 16,
            "authored horizontal inspection has a different source fog profile")
    fog = expected_fog(model[12:15], render)
    require(fog == 0, "authored inspect target is outside zero-fog radius")

    draws = [issue["uniforms"] for issue in frame["actual_draws"]]
    require(len(draws) == len(source.primitives), "missing actual indexed item submissions")
    binding_errors = []
    for i, (draw, part) in enumerate(zip(draws, source.primitives, strict=True)):
        exact_fields(draw, {"primitive": i, "node": 0, "material": i, "index_count": len(part.indices),
                            "uniforms_present": True, "uInspectionMode": 0, "uAlbedo": 0,
                            "active_texture_unit": 0}, "actual ordinary item primitive/material binding")
        require(int_in(draw["program"], 1, 2**32 - 1) and int_in(draw["texture"], 1, 2**32 - 1),
                "missing actual indexed item program/texture")
        near_numbers(draw["uModel"], model, camera_precision, "actual source item model")
        binding_errors.append(verify_projected_binding(draw["uMvp"], source, projected))
        for key, expected in (("uCamera", eye), ("uLightDirection", (-.4, .8, .6)),
                              ("uFogColor", render["fog_color"]), ("uEmissive", part.emissive),
                              ("uColor", part.color), ("uMetallic", part.metallic), ("uRoughness", part.roughness),
                              ("uAmbient", .65), ("uLightIntensity", gain), ("uFog", fog)):
            vector = isinstance(expected, (tuple, list))
            near_numbers(draw[key] if vector else [draw[key]], expected if vector else [expected],
                         16 * UNIT_ROUNDOFF, f"actual {key}")
    require(len({draw["program"] for draw in draws}) == len({draw["texture"] for draw in draws}) == 1,
            "ordinary indexed item used mixed material program or texture objects")

    # Freeze the pixel and expectations before opening any depth/color/mip file.
    material = {"camera": eye, "light_direction": (-.4, .8, .6), "ambient": .65,
                "fog_color": (0., 0., 0.)}
    candidates, counts = candidate_pixels(source, projected, material, gain, fog, all_interiors=True)
    eligible = []
    for pixel, probe in candidates.items():
        floor = floor_depth(pixel, eye, view, projection)
        if probe["zero_gain_source_intervals_disjoint"] and material_depth_eligible(probe, floor):
            eligible.append(probe)
    require(eligible, f"unchanged ordinary source inspection lacks an eligible material pixel: {counts}")
    # Pick one strongest source-controlled winner. The remaining ordinary
    # primitives remain required for ownership and occlusion observations.
    selected = min(eligible, key=lambda row: (max(hi - lo for lo, hi in zip(row["min_rgb"], row["max_rgb"], strict=True)),
                                               row["pixel"]))
    return {"probe": selected, "source_counts": counts, "source_eligible": len(eligible),
            "source_fog": fog, "source_gain": gain, "source_body_model": model, "max_vertex_errors": binding_errors}


def verify_payload_depth_and_color(probe, before, after, rgba):
    exact_size = math.prod(EXTENT) * 4
    require(all(len(data) == exact_size for data in (before, after, rgba)),
            "truncated or unexpected default framebuffer payload")
    x, y = probe["pixel"]
    at = 4 * (y * EXTENT[0] + x)
    incoming, outgoing = (struct.unpack_from("<f", data, at)[0] for data in (before, after))
    measured = list(rgba[at:at+4])
    lo, hi = probe["depth_interval"]
    budget = probe["depth_arithmetic_budget"]
    require(hi + budget < incoming <= 1. and lo - budget <= outgoing <= hi + budget,
            f"fixed material pixel {probe['pixel']} has wrong indexed depth or foreground coverage")
    require(measured[3] == 255 and all(lo - RGB_ERROR <= channel <= hi + RGB_ERROR
            for channel, lo, hi in zip(measured[:3], probe["min_rgb"], probe["max_rgb"], strict=True)),
            f"fixed material pixel {probe['pixel']} falls outside source RGB interval")
    return {"observed_rgba": measured, "prefix_depth": incoming, "post_depth": outgoing,
            "expected": probe}


def verify_gl(state):
    exact_fields(state, {"draw_framebuffer": 0, "read_framebuffer": 0, "viewport": [0, 0, *EXTENT],
                         "read_buffer": 0x0405, "draw_buffer0": 0x0405, "color_component_type": 0x8C17,
                         "depth_test": True, "depth_write": True, "depth_func": 0x0201,
                         "depth_bits": 24, "depth_component_type": 0x8C17,
                         "depth_range": [0., 1.], "clear_depth": 1., "face_cull": False, "polygon_mode": 0x1B02,
                         "stencil": False, "scissor": False, "depth_clamp": False, "polygon_offset": False,
                         "rasterizer_discard": False, "framebuffer_srgb": False, "sample_buffers": 0, "samples": 0,
                         "sample_alpha_to_coverage": False, "sample_coverage": False},
                 "ordinary item framebuffer/GL profile")
    require(state["color_bits"] in ([8, 8, 8, 0], [8, 8, 8, 8])
            and all(type(bits) is int for bits in state["color_bits"])
            and state["color_encoding"] in (0x2601, 0x8C40),
            "actual default framebuffer lacks normalized RGB8 with known color encoding")
    require(state["color_mask"] == [True] * 4 and all(type(v) is bool for v in state["color_mask"])
            and type(state["dither"]) is bool and type(state["blend"]) is bool,
            "actual color write/dither/blend state is incomplete")
    require(int_in(state["gl_subpixel_bits"], 4, 32)
            and type(state["context_profile_mask"]) is int and state["context_profile_mask"] & 1,
            "unsupported source raster subpixel grid or desktop profile")
    if state["blend"]:
        exact_fields(state, {"blend_equation_rgb": 0x8006, "blend_equation_alpha": 0x8006,
                             "blend_src_rgb": 0x0302, "blend_src_alpha": 0x0302,
                             "blend_dst_rgb": 0x0303, "blend_dst_alpha": 0x0303},
                     "ordinary opaque alpha-one material blend")


def payload(folder, row, filename, byte_count):
    exact_fields(row, {"file": filename, "bytes": byte_count}, "fixed owned readback file and size")
    raw = (folder / filename).read_bytes()
    require(len(raw) == byte_count, f"wrong {filename} payload size")
    return raw


def depth_transfer(readback):
    keys = {"read_framebuffer", "pixel_pack_buffer", "pack_alignment", "pack_row_length",
            "pack_skip_rows", "pack_skip_pixels", "pack_swap_bytes"}
    before = readback["before"]
    require(set(before) == keys and before["read_framebuffer"] == 0
            and int_in(before["pixel_pack_buffer"], 0, 2**32 - 1)
            and before["pack_alignment"] in (1, 2, 4, 8) and before["pack_swap_bytes"] in (0, 1)
            and all(int_in(before[k], 0, 2**31 - 1)
                    for k in ("pack_row_length", "pack_skip_rows", "pack_skip_pixels")),
            "wrong D24 target/PBO/PACK snapshot")
    verify_state(readback, before, [])


def verify_geometry(source, frame):
    vertices, indices, ranges = source_geometry(source)
    geometry = frame["gpu_geometry"]
    expected_hashes = {"vertex_bytes": len(vertices), "index_bytes": len(indices),
                       "source_vertex_fnv1a64": fnv64(vertices), "gpu_vertex_fnv1a64": fnv64(vertices),
                       "source_index_fnv1a64": fnv64(indices), "gpu_index_fnv1a64": fnv64(indices),
                       "membership": True}
    exact_fields(geometry, expected_hashes, "actual combined indexed source byte membership")
    vao, vbo, ebo = (geometry[key] for key in ("vao", "vbo", "ebo"))
    require(all(int_in(value, 1, 2**32 - 1) for value in (vao, vbo, ebo)) and vbo != ebo,
            "missing ordinary indexed asset VAO/VBO/EBO")
    exact_fields(geometry, {"vao_before": vao, "vao_after": vao,
                            "copy_read_binding_after": geometry["copy_read_binding_before"],
                            "array_binding_after": geometry["array_binding_before"]},
                 "actual GL source byte readback state restoration")
    attrs = geometry["attributes"]
    require(len(attrs) == 3, "source vertex attribute count differs")
    for loc, (attr, offset, width) in enumerate(zip(attrs, (0, 12, 20), (3, 2, 3), strict=True)):
        exact_fields(attr, {"index": loc, "offset": offset, "width": width, "enabled": True,
                            "type": 0x1406, "stride": 32, "normalized": False, "integer": False,
                            "buffer": vbo, "divisor": 0}, "actual source position/UV/normal attributes")
    for i, (issue, (offset, count)) in enumerate(zip(frame["actual_draws"], ranges, strict=True)):
        exact_fields(issue, {"primitive": i, "ordinal": i, "source_node": 0, "source_material": i,
                             "index_count": count, "index_offset_bytes": offset},
                     "actual ordered indexed issue range")
        before, after = issue["before_state"], issue["after_state"]
        require(before == after, "actual GL profile changed during an indexed item issue")
        verify_gl(before)
        exact_fields(before, {"program": issue["uniforms"]["program"], "vertex_array": vao},
                     "actual material program/VAO issued identity")
    return expected_hashes


def verify_texture_metadata(source, frame):
    texture = frame["texture"]
    bound = frame["actual_draws"][0]["uniforms"]["texture"]
    exact_fields(texture, {"texture": bound, "submitted_texture": bound, "sampler": 0, "active_texture_unit": 0,
                           "width": 256, "height": 256, "internal_format": 0x8C43,
                           "min_filter": 0x2703, "mag_filter": 0x2601, "wrap_s": 0x812F, "wrap_t": 0x812F,
                           "base_level": 0, "total_bytes": 349524, "min_lod": -1000., "max_lod": 1000.,
                           "lod_bias": 0.}, "actual item sRGB8 mipmapped texture")
    require(int_in(texture["max_level"], 8, 2**31 - 1), "actual item max mip excludes authored image levels")
    require(len(texture["levels"]) == len(source.mips), "missing actual item source mip readbacks")
    return texture


def phase_payloads(source, folder, frame, expected):
    prefix = f"modern_pending.{frame['phase']}"
    width, height = EXTENT
    byte_count = width * height * 4
    stages = frame["depth_stages"]
    require(len(stages) == 2 and stages[0]["state"] == frame["actual_draws"][0]["before_state"]
            and stages[1]["state"] == frame["actual_draws"][-1]["after_state"],
            "actual D24 bracket does not enclose all three original ordinary issues")
    depths = []
    for row, stage in zip(stages, ("before", "after"), strict=True):
        exact_fields(row, {"stage": stage, "format": "f32-le-bottom-up", "width": width, "height": height},
                     "actual default framebuffer D24 transfer dimensions")
        depth_transfer(row["readback"])
        depths.append(payload(folder, row, f"{prefix}.{stage}.depth-f32", byte_count))
    rgba = frame["rgba"]
    exact_fields(rgba, {"format": "rgba8-bottom-up", "width": width, "height": height},
                 "actual default framebuffer RGBA transfer dimensions")
    verify_color_readback(rgba["readback"])
    exact_fields(rgba["readback"]["before"], {"read_framebuffer": 0, "read_buffer": 0x0405},
                 "actual pre-GUI RGBA GL_BACK target")

    # The measured mip bytes are an independent texture check. They never
    # choose the pixel, source LOD or expected RGB interval.
    texture = verify_texture_metadata(source, frame)
    mips = []
    for level, (row, (width, height, _, _)) in enumerate(zip(texture["levels"], source.mips, strict=True)):
        exact_fields(row, {"level": level, "width": width, "height": height, "format": "rgba8",
                           "internal_format": 0x8C43},
                     "actual authored mip level extent")
        verify_color_readback(row["readback"])
        exact_fields(row["readback"]["before"], {"unit0_texture": texture["texture"]},
                     "actual mip readback uses the same item issue texture")
        mips.append(payload(folder, row, f"{prefix}.texture.level{level}.rgba8", width * height * 4))
    membership = compare_mips(source.mips, b"".join(mips))
    require(all(row["below"] == row["above"] == 0 for row in membership),
            "actual item mip bytes fall outside the independent source box intervals")
    color = payload(folder, rgba, f"{prefix}.after.rgba8", byte_count)
    observed = verify_payload_depth_and_color(expected["probe"], *depths, color)
    return {**observed, "source_plan": expected, "source_mips": membership,
            "measured_payload_sha256": {
                "before_depth": sha256(depths[0]), "after_depth": sha256(depths[1]),
                "color": sha256(color),
                "mips": [sha256(data) for data in mips],
            }}


def verify_observation(summary_path, source):
    raw = summary_path.read_bytes()
    summary = json.loads(raw)
    exact_fields(summary, {"schema": "modern-pending-material-summary.v1", "item_instance": INSTANCE,
                           "cell": list(CELL), "pending_captured": True, "current_captured": True,
                           "failure": None}, "complete scoped ordinary material pair")
    pending, current = (summary[phase] for phase in ("pending", "current"))
    require(all(current[key] == pending[key] for key in ("body_id", "world_epoch", "item_instance", "camera"))
            and current["own_sample"]["field_incarnation"] == pending["own_sample"]["field_incarnation"]
            and current["own_sample"]["field_revision"] >= pending["own_sample"]["field_revision"]
            and current["rendered_frame_sequence"] > pending["rendered_frame_sequence"]
            and current["streaming_frame_epoch"] > pending["streaming_frame_epoch"],
            "different world/body/field/inspection camera or out-of-order item phase pair")
    for phase, frame in (("pending", pending), ("current", current)):
        exact_fields(frame["visit"], {"inspection_capture_id": 27,
                                      "rendered_frame_sequence": frame["rendered_frame_sequence"]},
                     "same authored inspection anchor and actual render sequence")
    plans = {}
    geometry = {}
    for phase, frame in (("pending", pending), ("current", current)):
        plans[phase] = source_frame(frame, source, phase)
        geometry[phase] = verify_geometry(source, frame)
        verify_texture_metadata(source, frame)
    rows = {phase: phase_payloads(source, summary_path.parent, frame, plans[phase])
            for phase, frame in (("pending", pending), ("current", current))}
    return {"schema": "modern-pending-material-reference.v1", "status": "PASS",
            "scope": "Original saved item, actual ordinary indexed bindings and independently bounded "
                     "current/provisional source materials with same-camera D24/RGBA. "
                     "Causal certificate lifecycle requires its separate producer receipt.",
            "item_instance": INSTANCE, "cell": CELL, "source_summary_sha256": sha256(raw),
            "source_model_sha256": MODEL_HASHES, "source_shader_sha256": SHADERS, "geometry": geometry,
            "phases": rows}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--summary", type=Path, help="controlled native material summary JSON")
    mode.add_argument("--source-only", choices=("first-eight", "one-period"))
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        source = load_source()
        report = (source_preflight(source, args.source_only == "first-eight") if args.source_only
                  else verify_observation(args.summary, source))
        code = 0
    except (OSError, ValueError, KeyError, TypeError, IndexError) as error:
        report = {"schema": "modern-pending-material-reference.v1", "status": "FAIL", "reason": str(error)}
        code = 1
    with args.output.open("x", encoding="utf-8", newline="\n") as output:
        json.dump(report, output, indent=2)
        output.write("\n")
    return code


if __name__ == "__main__":
    raise SystemExit(main())
