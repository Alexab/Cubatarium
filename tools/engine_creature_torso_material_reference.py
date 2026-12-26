"""Verify one ordinary actor torso's authored UV, sampled field and raster."""

import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path
import struct
import zlib

from engine_legacy_fp_reference import decode_png_rgba, finite, int_in, require, sha256
from engine_legacy_held_carrier_occlusion import (
    DEPTH_FILE as HELD_DEPTH_FILE, Hit as DepthHit, check_world_depth, three_spread, verify_depth_profile,
)
from engine_legacy_held_carrier_reference import (
    certified_target, creature_gain_from_pair, require_frame_id, same_vector, verify_easing,
)
from engine_legacy_loose_reference import RGB_TOLERANCE, close, reference_rgba, sky_light_scale, vector
from engine_modern_fp_tool_occlusion import (
    ARM_GEOMETRY, ARM_SHA, DEPTH_TOLERANCE, EXTENT, mat_close, product, raster, transform, translate,
)
from engine_modern_fp_tool_reference import PROBE_MARGIN, PROBE_SEPARATION, source_accessor


ATLAS_SHA = "f9a5f5ac913848f162c6b28386b5ccb4bd9ebfc9b15ce18fa55fab256d5b0f9d"
GEOMETRY_FILE = "appearance/male_short.geo.json"
ATLAS_KEY = "human/appearance_male_chestnut"
APPEARANCE = "male/short/chestnut"
TEXEL_BOUNDARY_MARGIN = .125
DEPTH_FILE = "natural-worn-body.depth-f32"
IDENTITY = ("actor_id", "armor_instance", "world_epoch", "streaming_frame_epoch", "capture_sequence")
REQUEST = {"ids": ["leather_head"], "light": "interior-lit", "width": 1600, "height": 900,
           "scale": 1, "interaction": "", "perspective": "front", "mode": "creative", "body": "male",
           "subject": "item", "hand": "right", "pin_actor": False, "require_natural_worn": True}
HELMET_HASHES = {
    "model.gltf": "42c509c0f2a5ceefbe79f16c6e859cf1f6928e62ad83e2b8305ce9d221787bc4",
    "model.bin": "9d24821ba7466d321fe49d13331716c30761c8b39a0110f059c15fd07f4d0a17",
    "wear.json": "1c4a3a8f81945e581316b520c44989b9a7c403b4f798febf8d5bf69caf955f5f",
    "textures/diffuse.png": "170b3abba4f498f1e9c560c95de9bd6f690ad5864d4ba0d906a98c856d8b9c5e",
}
OUTLINE_HALF = .505
OUTLINE_POINTS = tuple(
    tuple(component * OUTLINE_HALF for component in point)
    for point in ((-1, -1, 1), (1, -1, 1), (-1, 1, 1), (1, 1, 1),
                  (-1, -1, -1), (1, -1, -1), (-1, 1, -1), (1, 1, -1))
)
OUTLINE_INDICES = (0, 1, 1, 3, 3, 2, 2, 0, 4, 5, 5, 7, 7, 6, 6, 4, 0, 4, 1, 5, 2, 6, 3, 7)

# Independent canonical 24-position cube in BoneSkeletonCubeMeshBuilder's
# six authored face directions. Repeated corners have distinct face UVs.
CUBE_FACES = (
    ((-.5, -.5, .5), (.5, -.5, .5), (-.5, .5, .5), (.5, .5, .5)),
    ((.5, -.5, .5), (.5, -.5, -.5), (.5, .5, .5), (.5, .5, -.5)),
    ((.5, -.5, -.5), (-.5, -.5, -.5), (.5, .5, -.5), (-.5, .5, -.5)),
    ((-.5, -.5, -.5), (-.5, -.5, .5), (-.5, .5, -.5), (-.5, .5, .5)),
    ((-.5, .5, .5), (.5, .5, .5), (-.5, .5, -.5), (.5, .5, -.5)),
    ((-.5, -.5, -.5), (.5, -.5, -.5), (-.5, -.5, .5), (.5, -.5, .5)),
)
UV_CORNERS = (
    ("bl", "br", "tl", "tr"), ("bl", "br", "tl", "tr"), ("br", "bl", "tr", "tl"),
    ("tr", "br", "tl", "bl"), ("bl", "br", "tl", "tr"), ("bl", "br", "tr", "tl"),
)


def authored_torso(raw):
    geometry = raw[ARM_GEOMETRY]
    size = (geometry["texturewidth"], geometry["textureheight"])
    require(size == (256, 256), "unsupported torso source atlas dimensions")
    bodies = [b for b in geometry["bones"] if b["name"] == "body"]
    require(len(bodies) == 1 and len(bodies[0]["cubes"]) == 1 and not bodies[0].get("mirror", False),
            "expected exactly the non-mirrored authored body cube")
    cube = bodies[0]["cubes"][0]
    require(set(cube) == {"origin", "size", "uv"} and cube["origin"] == [-4, 12, -2]
            and cube["size"] == [8, 12, 4] and cube["uv"] == [1, 34],
            "selected torso source cube or Box UV changed")
    w, h, d = cube["size"]
    u, v = cube["uv"]
    rectangles = ((u+d+w+d, v+d, u+d+w+d+w, v+d+h),
                  (u+d+w, v+d, u+d+w+d, v+d+h),
                  (u+d, v+d, u+d+w, v+d+h),
                  (u, v+d, u+d, v+d+h),
                  (u+d, v, u+d+w, v+d),
                  (u+d+w, v, u+d+w+w, v+d))
    uv = []
    for (left, top, right, bottom), face in zip(rectangles, UV_CORNERS, strict=True):
        ul, ur = (left+.5)/size[0], (right-.5)/size[0]
        vt, vb = (top+.5)/size[1], (bottom-.5)/size[1]
        corners = {"bl": (ul, vb), "br": (ur, vb), "tl": (ul, vt), "tr": (ur, vt)}
        uv.extend(corners[key] for key in face)
    positions = [vertex for face in CUBE_FACES for vertex in face]
    indices = [4*face + corner for face in range(6) for corner in (0, 1, 2, 2, 1, 3)]
    return positions, uv, indices


def sample_atlas(hit, width, height, rgba):
    u, v, _ = hit.perspective(4)
    texel = (u * width, v * height)
    if not all(finite(q) and TEXEL_BOUNDARY_MARGIN <= q % 1 <= 1 - TEXEL_BOUNDARY_MARGIN for q in texel):
        return None
    x, y_top = (min(axis - 1, max(0, math.floor(q))) for q, axis in zip(texel, (width, height), strict=True))
    i = (y_top * width + x) * 4
    color = tuple(rgba[i:i+4])
    return ((x, y_top), color) if color[3] == 255 else None


def project(positions, indices, mvp, width, height, label, hits, uvs=None):
    if uvs is None:
        points = [transform(mvp, (*p, 1), 4) for p in positions]
    else:
        points = [(*transform(mvp, (*p, 1), 4), *uv, 0) for p, uv in zip(positions, uvs, strict=True)]
    raster(points, indices, width, height, label, hits)


def select_torso(target, foreground, atlas, lines=()):
    width, height, rgba = atlas
    eligible, texels = {}, {}
    for pixel, hit in target.items():
        other = foreground.get(pixel)
        if hit.margin < PROBE_MARGIN or hit.depth + DEPTH_TOLERANCE >= (other.depth if other else 1):
            continue
        if any(segment.covers(pixel) for segment in lines):
            continue
        if (sample := sample_atlas(hit, width, height, rgba)) is None:
            continue
        eligible[pixel] = hit
        texels[pixel] = sample
    try:
        probes = three_spread(eligible)
    except ValueError as error:
        raise ValueError(f"insufficient independently visible opaque torso probes: {len(eligible)}; {error}") from error
    return [(p, eligible[p], *texels[p]) for p in probes], len(eligible)


def clip_outline(a, b, width, height):
    first, last = 0., 1.
    for axis in range(3):
        for sign in (-1, 1):
            fa, fb = a[3] + sign*a[axis], b[3] + sign*b[axis]
            if fa < 0 and fb < 0:
                return None
            if fa < 0:
                first = max(first, fa/(fa-fb))
            elif fb < 0:
                last = min(last, fa/(fa-fb))
    if last <= first:
        return None
    endpoints = []
    for t in (first, last):
        x, y, z, w = (p + t*(q-p) for p, q in zip(a, b, strict=True))
        require(w > 0, "unsupported camera-plane outline edge")
        endpoints.append(((x/w + 1)*width/2, (y/w + 1)*height/2, (z/w + 1)/2))
    return endpoints


@dataclass(frozen=True)
class OutlineSegment:
    order: int
    index: int
    start: tuple
    end: tuple
    width: float

    def interpolate(self, pixel):
        x, y = pixel
        a, b, z = self.start
        dx, dy = self.end[0]-a, self.end[1]-b
        length_squared = dx*dx + dy*dy
        t = max(0, min(1, ((x+.5-a)*dx + (y+.5-b)*dy)/length_squared)) if length_squared else 0
        return math.hypot(x+.5-a-t*dx, y+.5-b-t*dy), t, z + t*(self.end[2]-z)

    def covers(self, pixel):
        # One extra pixel includes wide-line raster rounding and endpoints.
        radius = self.width/2 + 1.
        return (all(min(a, b)-radius <= p+.5 <= max(a, b)+radius
                    for p, a, b in zip(pixel, self.start[:2], self.end[:2], strict=True))
                and self.interpolate(pixel)[0] <= radius)


def qualify_outline(report, joint, camera):
    witness = joint["selection_outline"]
    require_frame_id(joint, witness, IDENTITY, "same-frame selection outline pass")
    require(int_in(witness["passes"], 1, 1) and witness["break_target"] is True
            and type(witness["place_target"]) is bool, "selection pass lacks actual fixture torch target")
    kinds = [True, False] if witness["place_target"] else [True]
    require(witness.get("break_in_reach") is True
            and type(witness.get("holding_block")) is bool
            and type(witness.get("has_place_cell")) is bool
            and witness["place_target"] == (witness["holding_block"] and witness["has_place_cell"])
            and witness.get("halo_draws") == 2 + int(witness["place_target"]),
            "selection geometry disagrees with player reach or held block")
    require(int_in(witness["issue_count"], len(kinds), len(kinds)) and len(witness["issues"]) == len(kinds)
            and int_in(witness["source_vertex_array"], 1, 2**32 - 1)
            and int_in(witness["source_element_buffer"], 1, 2**32 - 1),
            "selection pass does not attest the complete ordered GL line range")
    require(witness["indices"] == list(OUTLINE_INDICES) and len(witness["positions"]) == len(OUTLINE_POINTS),
            "selection line topology differs from authored outline buffer")
    for actual, canonical in zip(witness["positions"], OUTLINE_POINTS, strict=True):
        same_vector(actual, canonical, "actual selection outline position differs from authored buffer")
    origin = vector(report["initial_positions"]["body_origin"], 3, "invalid room base actor position")
    base = [math.floor(c+.5) for c in origin]
    torch = [base[0], base[1]+1, base[2]+2]
    segments = []
    program = witness["issues"][0]["program"]
    for order, (draw, breaks) in enumerate(zip(witness["issues"], kinds, strict=True)):
        require(int_in(draw["order"], order, order) and int_in(draw["issues"], 1, 1)
                and draw["break_target"] is breaks and draw["before_body"] is True
                and int_in(draw["program"], 1, 2**32 - 1) and draw["program"] == program
                and int_in(draw["vertex_array"], witness["source_vertex_array"], witness["source_vertex_array"])
                and int_in(draw["element_buffer"], witness["source_element_buffer"], witness["source_element_buffer"])
                and int_in(draw["draw_mode"], 1, 1) and int_in(draw["index_count"], len(OUTLINE_INDICES), len(OUTLINE_INDICES))
                and draw["uniforms_present"] is True and draw["depth_test"] is True and draw["depth_write"] is True
                and draw["depth_func"] in (0x0201, 0x0203) and draw["line_width"] == 2,
                "actual selection line issue/state is unsupported")
        cell = draw["cell"]
        require(len(cell) == 3 and all(int_in(c, -(2**31), 2**31-1) for c in cell)
                and int_in(draw["block"], 0, 2**32-1), "incomplete selection cell identity")
        if breaks:
            require(cell == torch and draw["block"] == 570, "actual break outline does not target the source fixture torch")
        same_vector(draw["low"], [c-OUTLINE_HALF for c in cell], "wrong selection line source AABB low")
        same_vector(draw["high"], [c+OUTLINE_HALF for c in cell], "wrong selection line source AABB high")
        color = (0, 0, 0, .6) if breaks else (.45, .8, .45, .6)
        same_vector(draw["submitted_color"], color, "wrong submitted selection line color")
        same_vector(draw["bound_color"], color, "wrong bound selection line color")
        mvp = product(camera, translate(*cell))
        mat_close(draw["submitted_mvp"], mvp, "selection line submitted MVP")
        mat_close(draw["bound_mvp"], mvp, "selection line bound MVP")
        points = [transform(mvp, (*point, 1), 4) for point in OUTLINE_POINTS]
        for index in range(0, len(OUTLINE_INDICES), 2):
            a, b = (points[j] for j in OUTLINE_INDICES[index:index+2])
            if projected := clip_outline(a, b, *EXTENT):
                segments.append(OutlineSegment(order, index//2, *projected, 2.))
    return segments


def outline_control(target, foreground, lines):
    choices = []
    for line in lines:
        # An interior, horizontal, sufficiently long selector edge gives
        # a stable major-axis depth interpolation for both wide GL rows.
        if line.order != 0 or abs(line.start[1]-line.end[1]) > 1/32 or abs(line.start[0]-line.end[0]) < PROBE_SEPARATION:
            continue
        for pixel, torso in target.items():
            if torso.margin < PROBE_MARGIN or not line.covers(pixel):
                continue
            distance, t, depth = line.interpolate(pixel)
            margin = min(t, 1-t)
            other = foreground.get(pixel)
            if (distance >= line.width/2 - .125 or margin < PROBE_MARGIN
                    or depth + DEPTH_TOLERANCE >= min(torso.depth, other.depth if other else 1)
                    or any(other_line.covers(pixel) and other_line.interpolate(pixel)[2] <= depth + DEPTH_TOLERANCE
                           for other_line in lines if other_line is not line)):
                continue
            choices.append((distance, -margin, -torso.margin, line.index, pixel, depth, torso.depth))
    require(choices, "no independently predicted nearer selection-line D24 control")
    _, neg_margin, _, index, pixel, depth, hidden = min(choices)
    return {"pixel_gl": pixel, "outline_order": 0, "segment_index": index, "margin": -neg_margin,
            "expected_depth": depth, "hidden_torso_depth": hidden}


def verify_outline_depth(payload, control):
    x, y = control["pixel_gl"]
    actual, = struct.unpack_from("<f", payload, 4*(y*EXTENT[0] + x))
    expected = control["expected_depth"]
    require(0 <= actual <= 1 and abs(actual-expected) <= DEPTH_TOLERANCE,
            f"source selection-line D24 depth differs at {(x, y)}: expected {expected}, observed {actual}")
    return {**control, "observed_depth": actual}


def quantized_opaque_color(rgba, pair, environment):
    return reference_rgba(rgba, creature_gain_from_pair(pair, environment))


def source_file(path, pinned_sha):
    data = path.read_bytes()
    require(sha256(data) == pinned_sha, f"unqualified source bytes: {path.name}")
    return data


def helm_source(fixture, folder):
    require(fixture["worn_asset_sha256"] == HELMET_HASHES, "fixed headpiece source identity changed")
    root = (folder / fixture["worn_asset_root"]).resolve()
    sources = {name: source_file(root / name, digest) for name, digest in HELMET_HASHES.items()}
    model = json.loads(sources["model.gltf"])
    data = sources["model.bin"]
    first, child = model["nodes"]
    require(first == {"name": "leather_head", "children": [1]} and child["name"] == "helmet"
            and child["mesh"] == 0 and set(child) == {"name", "mesh", "translation"}
            and model["scenes"] == [{"nodes": [0]}] and model.get("scene", 0) == 0
            and model["buffers"] == [{"uri": "model.bin", "byteLength": len(data)}]
            and not any(model.get(name) for name in ("skins", "animations", "extensionsRequired"))
            and len(model["meshes"]) == 1, "unexpected authored helmet geometry scope")
    translation = translate(*vector(child["translation"], 3, "invalid base helmet node translation"))
    parts = []
    for primitive in model["meshes"][0]["primitives"]:
        require(primitive.get("mode", 4) == 4, "helmet does not use indexed triangles")
        positions = source_accessor(model, data, primitive["attributes"]["POSITION"], "VEC3", 5126, struct.Struct("<fff"))
        indices = [i for (i,) in source_accessor(model, data, primitive["indices"], "SCALAR", 5125, struct.Struct("<I"))]
        require(indices and len(indices) % 3 == 0 and max(indices) < len(positions)
                and all(all(map(finite, point)) for point in positions), "invalid original helmet triangle source")
        parts.append((positions, indices, primitive["material"]))
    require([len(indices) for _, indices, _ in parts] == [240, 168], "expected both original headpiece primitives")
    return parts, translation


def verify_texture(profile):
    require(profile["observed"] is True and profile["framebuffer_srgb"] is False
            and profile["internal_format"] in (0x1908, 0x8058)
            and all(int_in(profile[key], 256, 256) for key in ("width", "height"))
            and all(int_in(profile[key], 8, 8) for key in ("red_bits", "green_bits", "blue_bits", "alpha_bits"))
            and int_in(profile["red_type"], 0x8C17, 0x8C17)
            and all(int_in(profile[key], 0x2600, 0x2600) for key in ("min_filter", "mag_filter"))
            and all(int_in(profile[key], 0x812F, 0x812F) for key in ("wrap_s", "wrap_t"))
            and all(int_in(profile[key], 0, 0) for key in ("base_level", "active_unit", "sampler_binding"))
            and int_in(profile["max_level"], 0, 2**31 - 1),
            "actual torso atlas/sampler is not the normalized RGBA8 nearest level-zero profile")


def verify_material(draw, pair, environment):
    require(environment["distance_fog"] is False, "fixed torso scene must have distance fog disabled")
    expected = {"uniform_lit_enabled": 1, "uniform_fog_factor": 0, "uniform_fog_enabled": 0,
                "uniform_env_min_ambient": environment["min_ambient"],
                "uniform_env_day_factor": environment["day_night_factor"],
                "uniform_env_night_factor": environment["moon_night_factor"],
                "uniform_env_sky_light_scale": sky_light_scale(environment)}
    for name, value in expected.items():
        close(draw[name], value, f"actual torso shader {name} differs from independent input")
    same_vector(draw["uniform_sky_block"], pair, "actual torso shader uses the wrong independently eased light")
    same_vector(draw["uniform_tint"], (1, 1, 1, 1), "actual torso shader is outside the unflashed opaque torso profile")
    vector(draw["uniform_fog_color"], 3, "invalid disabled torso fog color")


def qualified_body(joint, torso):
    a0, a1 = joint["actor_range"]
    w0, w1 = joint["worn_range"]
    require(all(type(i) is int for i in (a0, a1, w0, w1)) and 0 <= a0 < w0 < w1 == a1
            and w1 - w0 == 1 and joint["body_range"] == [a0, w0] and len(joint["body"]) == w0 - a0,
            "selected ordinary actor body and worn request ranges are incomplete")
    target = None
    rest = []
    for index, row in enumerate(joint["body"], a0):
        require_frame_id(joint, row, IDENTITY, "actual body source")
        require(row["kind"] == "skeletal_mesh" and int_in(row["queue_index"], index, index)
                and int_in(row["mesh_hash"], 1, 2**64 - 1) and int_in(row["issues"], 1, 1)
                and int_in(row["program"], 1, 2**32 - 1) and int_in(row["texture"], 1, 2**32 - 1)
                and int_in(row["submitted_texture"], row["texture"], row["texture"])
                and row["uniforms_present"] is True and row["depth_test"] is True and row["depth_write"] is True
                and row["depth_func"] in (0x0201, 0x0203) and row["face_cull"] is False,
                "actual body prefix has an incomplete or unsupported rigid issue")
        vertices, indices = row["positions"], row["indices"]
        require(isinstance(vertices, list) and len(vertices) >= 3 and isinstance(indices, list)
                and len(indices) > 0 and len(indices) % 3 == 0 and int_in(row["index_count"], len(indices), len(indices))
                and all(int_in(i, 0, len(vertices) - 1) for i in indices),
                "bad actual body source topology")
        for point in vertices:
            vector(point, 3, "invalid rigid body source vertex")
        upstream = vector(row["submitted_mvp"], 16, "invalid rigid body source MVP")
        mat_close(row["bound_mvp"], upstream, "actual body shader bound MVP")
        if index == torso["queue_index"]:
            target = row
        else:
            rest.append((vertices, indices, upstream, index))
    require(target is not None, "the attested body source cube is outside the issued prefix")
    return target, rest


def qualify_helmet(joint, fixture, parts, source_node, camera, folder):
    worn = joint["worn"]
    path = (folder / fixture["worn_runtime_model_path"]).resolve()
    source_file(path, HELMET_HASHES["model.gltf"])
    require(Path(worn["model_path"]).resolve() == path and worn["item_id"] == "leather_head"
            and int_in(worn["armor_slot"], 0, 0) and int_in(worn["admissions"], 1, 1)
            and int_in(worn["flushes"], 1, 1) and int_in(worn["draw_count"], 2, 2)
            and int_in(worn["queue_index"], joint["worn_range"][0], joint["worn_range"][0])
            and worn["own_sample_position_present"] is False and len(worn["primitives"]) == 2,
            "actual natural helmet requires one worn request and both authored draw issues")
    mat_close(worn["view_projection"], camera, "same captured camera for helmet")
    model = vector(worn["request_model"], 16, "invalid submitted helmet model")
    mat_close(worn["request_mvp"], product(camera, model), "submitted helmet MVP")
    node_model = product(model, source_node)
    mvp = product(camera, node_model)
    for idx, ((_, indices, material), draw) in enumerate(zip(parts, worn["primitives"], strict=True)):
        require(int_in(draw["node"], 1, 1) and int_in(draw["primitive"], idx, idx)
                and int_in(draw["material"], material, material) and int_in(draw["index_count"], len(indices), len(indices))
                and draw["uniforms_present"] is True and int_in(draw["program"], 1, 2**32 - 1)
                and int_in(draw["texture"], 1, 2**32 - 1),
                "actual issued helmet scope differs from its pinned source occluder")
        mat_close(draw["model"], node_model, "actual helmet model uniform")
        mat_close(draw["mvp"], mvp, "actual helmet MVP uniform")
    return [(positions, indices, mvp, joint["worn_range"][0]) for positions, indices, _ in parts]


def qualify_torso(joint, fixture, folder, camera, pair):
    require(fixture["torso_geometry_sha256"] == ARM_SHA and fixture["torso_atlas_sha256"] == ATLAS_SHA,
            "predeclared stock torso geometry/atlas identity changed")
    runtime_geometry = (folder / fixture["torso_runtime_geometry_path"]).resolve()
    runtime_atlas = (folder / fixture["torso_runtime_texture_path"]).resolve()
    raw_source = source_file(folder / fixture["torso_geometry"], ARM_SHA)
    raw_atlas = source_file(folder / fixture["torso_atlas"], ATLAS_SHA)
    source_file(runtime_geometry, ARM_SHA)
    source_file(runtime_atlas, ATLAS_SHA)
    torso = joint["torso"]
    require(torso["bone"] == "body" and int_in(torso["cube"], 0, 0)
            and torso["geometry_id"] == ARM_GEOMETRY and torso["appearance_key"] == APPEARANCE
            and torso["effective_skin"] == "" and torso["texture_key"] == ATLAS_KEY
            and Path(torso["geometry_file"]).resolve() == runtime_geometry
            and runtime_geometry.as_posix().endswith("/" + GEOMETRY_FILE)
            and Path(torso["texture_path"]).resolve() == runtime_atlas,
            "actual ordinary body cube does not use its fixed stock geometry and atlas")
    target, other = qualified_body(joint, torso)
    positions, uvs, indices = authored_torso(json.loads(raw_source))
    require(len(target["positions"]) == len(positions) and target["indices"] == indices
            and len(torso["uvs"]) == len(uvs), "actual torso cube topology differs from authored source")
    for observed, authored in zip(target["positions"], positions, strict=True):
        same_vector(observed, authored, "actual torso cube position differs from authored face source")
    for observed, authored in zip(torso["uvs"], uvs, strict=True):
        same_vector(observed, authored, "actual torso cube UV differs from authored Box UV")
    mvp = product(camera, vector(torso["body_world"], 16, "invalid submitted torso world matrix"))
    mat_close(target["submitted_mvp"], mvp, "torso submitted camera and body matrix")
    draw = torso["material"]
    require(all(draw[key] == target[key] for key in ("program", "texture", "mesh_hash", "index_count",
                                                     "issues", "submitted_texture", "uniforms_present"))
            and int_in(torso["resolved_texture_id"], target["texture"], target["texture"]),
            "actual torso issue program or texture differs from the selected body prefix/atlas")
    mat_close(draw["bound_mvp"], mvp, "actual torso shader MVP")
    mat_close(draw["submitted_mvp"], mvp, "same torso submitted MVP across issue reads")
    verify_material(draw, pair, joint["environment"])
    verify_texture(torso["texture_profile"])
    atlas = decode_png_rgba(raw_atlas)
    require(atlas[:2] == (256, 256), "unexpected canonical torso atlas extent")
    return (positions, indices, mvp, torso["queue_index"], uvs), other, atlas


def verify_capture(report_path, fixture_path):
    raw, raw_fixture = report_path.read_bytes(), fixture_path.read_bytes()
    report, fixture = json.loads(raw), json.loads(raw_fixture)
    require(fixture["schema"] == "s5.04.natural-worn-body-native-fixture.v1",
            "wrong fixed natural actor fixture")
    require(report["passed"] is True and report["request"] == REQUEST and len(report["frames"]) == 1,
            "outside the fixed natural actor and head armor render profile")
    frame, = report["frames"]
    joint = frame["natural_worn_body"]
    require_frame_id(frame, joint, (*IDENTITY, "creature_generation"), "same-frame ordinary torso")
    require(frame["armor_id"] == "leather_head" and int_in(frame["armor_slot"], 0, 0)
            and frame["id"] == "leather_head" and frame["stage"] == "static" and frame["subject"] == "item"
            and frame["active_item"] == "" and frame["matching_body"] is False
            and int_in(frame["carry_hands"], 0, 0) and int_in(frame["physical_bodies"], 0, 0)
            and int_in(joint["sample_requests"], 1, 1),
            "actual actor frame must have only one equipped helmet and one natural sample")
    cell, channels, field = certified_target(frame, joint)
    pair = verify_easing(joint["presentation"], field)
    camera = product(vector(frame["camera_projection"], 16, "invalid captured camera projection"),
                     vector(frame["camera_view"], 16, "invalid captured camera view"))
    base = fixture_path.parent
    target, rest, atlas = qualify_torso(joint, fixture, base, camera, pair)
    parts, node = helm_source(fixture, base)
    foreground = rest + qualify_helmet(joint, fixture, parts, node, camera, base)
    lines = qualify_outline(report, joint, camera)
    w, h = EXTENT
    torso_hits, foreground_hits = {}, {}
    positions, indices, mvp, index, uvs = target
    project(positions, indices, mvp, w, h, index, torso_hits, uvs)
    for positions, indices, mvp, label in foreground:
        project(positions, indices, mvp, w, h, label, foreground_hits)
    line_control = outline_control(torso_hits, foreground_hits, lines)
    selected, candidates = select_torso(torso_hits, foreground_hits, atlas, lines)
    require(line_control["pixel_gl"] not in [pixel for pixel, _, _, _ in selected],
            "selection-line depth control overlaps a source-visible torso probe")
    colors = [quantized_opaque_color(source, pair, joint["environment"]) for _, _, _, source in selected]

    # Actual depth and color are intentionally first accessed after the
    # positions and expected colors are fixed by source geometry and UVs.
    require(frame["file"] == "leather_head.png", "wrong same-frame actor PNG")
    depth = joint["depth"]
    require_frame_id(joint, depth, IDENTITY, "same-frame torso depth")
    require(depth["file"] == DEPTH_FILE, "wrong pre-GUI torso depth artifact")
    verify_depth_profile({**depth, "file": HELD_DEPTH_FILE, "item_instance": depth["armor_instance"]},
                         {**joint, "item_instance": joint["armor_instance"]}, w, h)
    payload = (report_path.parent / DEPTH_FILE).read_bytes()
    require(len(payload) == depth["bytes"], "truncated same-frame torso depth")
    depths = [check_world_depth(payload, w, pixel, DepthHit(hit.depth, hit.margin, index))
              for pixel, hit, _, _ in selected]
    line_result = verify_outline_depth(payload, line_control)
    png = (report_path.parent / frame["file"]).read_bytes()
    width, height, pixels = decode_png_rgba(png)
    require((width, height) == EXTENT, "wrong same-frame torso framebuffer extent")
    probes = []
    for (pixel, _, texel, source), z, expected in zip(selected, depths, colors, strict=True):
        x, y = pixel
        offset = 4 * ((h - 1 - y) * w + x)
        observed = list(pixels[offset:offset+4])
        require(observed[3] == expected[3] == 255 and
                all(abs(a - b) <= RGB_TOLERANCE for a, b in zip(expected[:3], observed[:3], strict=True)),
                f"source torso RGB differs at {pixel} with atlas texel {texel}: expected {expected}, observed {observed}")
        probes.append({**z, "texel_xy_from_top": texel, "atlas_rgba": source,
                       "expected_rgba": expected, "observed_rgba": observed})
    return {"passed": True, "inputs": {"report_sha256": sha256(raw), "fixture_sha256": sha256(raw_fixture),
                                      "geometry_sha256": ARM_SHA, "atlas_sha256": ATLAS_SHA,
                                      "helmet_source_hashes": HELMET_HASHES,
                                      "depth_sha256": sha256(payload), "png_sha256": sha256(png)},
            "identity": {key: joint[key] for key in (*IDENTITY, "creature_generation")},
            "torso_queue_index": index, "torso_texture_profile": joint["torso"]["texture_profile"],
            "field": {"cell": cell, "channels": channels, "incarnation": joint["sample"]["field_incarnation"],
                      "revision": joint["sample"]["field_revision"], "eased": pair,
                      "encoded_gain": creature_gain_from_pair(pair, joint["environment"])},
            "source_candidates": candidates, "probes": probes, "selection_line_control": line_result,
            "projected_selection_segments": len(lines),
            "thresholds": {"barycentric_margin": PROBE_MARGIN, "pixel_separation": PROBE_SEPARATION,
                           "texel_boundary_fraction": TEXEL_BOUNDARY_MARGIN, "depth": DEPTH_TOLERANCE, "rgb": RGB_TOLERANCE},
            "scope": "one ordinary male BoneSkeleton body/0 atlas and authored selection outline; pose is submitted source input; helmet RGB is separate"}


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
    result["schema"] = "ordinary-creature-torso-material-reference.v2"
    with args.output.open("x", encoding="utf-8") as output:
        output.write(json.dumps(result, indent=2) + "\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
