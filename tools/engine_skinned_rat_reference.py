"""Reconstruct the ordinary skinned rat pose and optical reference from authored inputs."""

import argparse
from bisect import bisect_right
from dataclasses import dataclass
import json
import math
from pathlib import Path
import struct

from engine_creature_torso_material_reference import TEXEL_BOUNDARY_MARGIN
from engine_fp_arm_material_reference import exact_fields, verify_color_readback, verify_identity
from engine_fp_tool_depth_readback_state import verify_state
from engine_legacy_fp_reference import decode_png_rgba, finite, int_in, require, sha256
from engine_legacy_held_carrier_occlusion import three_spread
from engine_legacy_held_carrier_reference import creature_gain_from_pair, verify_easing
from engine_legacy_loose_reference import RGB_TOLERANCE, reference_rgba, sky_light_scale
from engine_modern_fp_tool_occlusion import (
    DEPTH_TOLERANCE, EXTENT, FP_MVP_TOLERANCE, mat_close, product, raster, read_pinned, rotate, scale, translate,
)
from engine_modern_fp_tool_reference import (
    PROBE_MARGIN, PROBE_SEPARATION, close, cross, dot, numbers, source_accessor, transform, unit, vector_close,
)


ROOT = Path(__file__).resolve().parents[1]
RAT = Path("models/creatures/rat")
ASSETS = {
    "rat_definition": ("creature.json", "ddf2026fcdfa5e77ff0b51e2ad7af70262d11743a72a87e01469f9828492d9f1"),
    "rat_gltf": ("model.gltf", "e7000906c235448f2d543e6d29d982af1da4fa614109dd49fa870817a65f73b7"),
    "rat_bin": ("model.bin", "4f03c30ad696771fdd643a6acb8dc13fa83629a2cbbdde265cff4a4149a6295c"),
    "rat_texture": ("textures/body.png", "e53f7470d8c4663e2937cd4582caefd5e6159db8000892e04f1af7a575c047f6"),
}
FADE_EPSILON = 1e-3
IDENTITY = translate(0, 0, 0)
SAVED_INITIAL_WORLD = ROOT / "bin/worlds/ItemVisualPerfQA/users.json"
REQUEST = {"ids": ["rat"], "subject": "creature", "light": "interior-lit", "width": 1600, "height": 900,
           "scale": 1, "interaction": "", "perspective": "first", "mode": "creative", "body": "male",
           "hand": "right", "pin_actor": False, "require_skinned_rat_material": True}
ROOM_BLOCKS = {"stone_definition": ("stone", "c2edb572f187a9b36572e95ebacfc87553f227bd9c057bc5596d3255d69a0f85"),
               "torch_definition": ("torch", "74fdbc54ea1401d96f78bfe5834206df43096df9613412f7bce916ab6e6a5a51")}
TORCH_CELL = (0, 2, 2)
EMISSION = 14
SCHEMA = "skinned-rat-reference.v1"
JOIN = ("actor_id", "world_epoch", "streaming_frame_epoch", "capture_sequence", "creature_generation")
BEFORE_DEPTH = "skinned-rat.before.depth-f32"
AFTER_DEPTH = "skinned-rat.after.depth-f32"
RGBA_FILE = "skinned-rat.after.rgba8"
ATLAS_FILE = "skinned-rat.texture-level0.rgba8"
SHADERS = {"vshader_creature_skinned.glsl": "db13e1cc1302ebdf9409bbe6a8e2d4e9dcd28c9f11586a51283d912361ecb0c4",
           "fshader_creature_skinned.glsl": "7ce84ae039cbf2a6089ffaacd28506199432f72ef4e7b8bb5f888e0c71d9930e"}


@dataclass(frozen=True)
class RatSource:
    definition: dict
    positions: tuple
    uv: tuple
    joints: tuple
    weights: tuple
    indices: tuple
    rest: tuple
    parents: tuple
    inverse_binds: tuple
    clips: dict
    atlas: tuple

    @property
    def bind_min_y(self):
        return min(row[1] for row in self.positions)


def load_rat(sources):
    definition, gltf = (json.loads(sources[key]) for key in ("rat_definition", "rat_gltf"))
    binary = sources["rat_bin"]
    require(definition["id"] == "rat" and definition["visual"]["backend"] == "gltf_skeleton"
            and definition["visual"]["gltf"] == {"model": "model.gltf", "textures": ["body"],
                                                 "model_scale": .6, "model_yaw_offset_deg": 180}
            and gltf["asset"]["version"] == "2.0" and gltf["buffers"] == [{"uri": "model.bin", "byteLength": len(binary)}],
            "wrong authored skinned rat definition or glTF source buffer")
    mesh, = gltf["meshes"]
    primitive, = mesh["primitives"]
    material, = gltf["materials"]
    require(primitive.get("mode", 4) == 4 and primitive["material"] == 0 and material["name"] == "body"
            and material["alphaMode"] == "MASK" and material["alphaCutoff"] == .05
            and material["pbrMetallicRoughness"]["baseColorFactor"] == [1] * 4
            and material["pbrMetallicRoughness"]["baseColorTexture"] == {"index": 0}
            and gltf["textures"] == [{"source": 0, "sampler": 0}]
            and gltf["images"] == [{"uri": "textures/body.png"}]
            and gltf["samplers"] == [{"magFilter": 0x2600, "minFilter": 0x2600, "wrapS": 0x812F, "wrapT": 0x812F}],
            "wrong authored rat material, atlas or nearest/clamp sampler")

    def read(index, kind, component, spec):
        return source_accessor(gltf, binary, index, kind, component, struct.Struct(spec))

    attributes = primitive["attributes"]
    positions = read(attributes["POSITION"], "VEC3", 5126, "<3f")
    uv = read(attributes["TEXCOORD_0"], "VEC2", 5126, "<2f")
    joints = read(attributes["JOINTS_0"], "VEC4", 5121, "<4B")
    weights = read(attributes["WEIGHTS_0"], "VEC4", 5126, "<4f")
    indices = tuple(v for v, in read(primitive["indices"], "SCALAR", 5123, "<H"))
    require(len(positions) == len(uv) == len(joints) == len(weights) == 480 and len(indices) == 720
            and all(0 <= i < len(positions) for i in indices)
            and all(0 <= v < 17 for row in joints for v in row)
            and all(abs(sum(row) - 1) < 2**-23 and all(0 <= w <= 1 for w in row) for row in weights),
            "wrong source rat vertex, index or skin influence domain")
    skin, = gltf["skins"]
    require(skin["joints"] == list(range(17)), "wrong source rat joint order")
    inverse_binds = read(skin["inverseBindMatrices"], "MAT4", 5126, "<16f")
    nodes = gltf["nodes"]
    require(len(inverse_binds) == 17 and len(nodes) == 18 and nodes[17] == {"name": "mesh", "mesh": 0, "skin": 0},
            "wrong rat inverse-bind or mesh-node layout")
    parents = [-1] * 17
    rest = []
    for i, node in enumerate(nodes[:17]):
        require("matrix" not in node, "unsupported non-TRS source rat joint")
        rest.append((numbers(node["translation"], 3, "joint rest translation"),
                     numbers(node["rotation"], 4, "joint rest quaternion"),
                     numbers(node["scale"], 3, "joint rest scale")))
        for child in node.get("children", ()):
            require(int_in(child, i + 1, 16) and parents[child] == -1, "wrong source rat hierarchy ordering")
            parents[child] = i
    require(parents[0] == -1 and min(parents[1:]) >= 0, "wrong single-rooted rat skin hierarchy")
    clips = {}
    for clip in gltf["animations"]:
        tracks = {}
        for channel in clip["channels"]:
            sampler = clip["samplers"][channel["sampler"]]
            target = channel["target"]
            joint, path = target["node"], target["path"]
            require(int_in(joint, 0, 16) and path in ("translation", "rotation", "scale")
                    and sampler.get("interpolation", "LINEAR") == "LINEAR" and (joint, path) not in tracks,
                    "unsupported source rat channel/index/interpolation")
            times = tuple(t for t, in read(sampler["input"], "SCALAR", 5126, "<f"))
            outputs = read(sampler["output"], "VEC4" if path == "rotation" else "VEC3", 5126,
                           "<4f" if path == "rotation" else "<3f")
            require(len(times) == len(outputs) > 0 and times[0] >= 0 and all(a < b for a, b in zip(times, times[1:])),
                    "wrong source rat clip key count/order")
            tracks[(joint, path)] = (times, outputs)
        require(clip["name"] not in clips, "duplicate source rat clip")
        clips[clip["name"]] = tracks
    require(set(clips) == {"idle", "walk", "run", "punch"}, "wrong source rat clip identities")
    atlas = decode_png_rgba(sources["rat_texture"])
    require(atlas[:2] == (64, 64) and set(atlas[2][3::4]) == {0, 255}, "rat source atlas lacks the opaque/masked profile")
    return RatSource(definition, positions, uv, joints, weights, indices, tuple(rest), tuple(parents), inverse_binds,
                     clips, atlas)


def read_source_assets(root=ROOT):
    return load_rat({key: read_pinned(root / RAT / name, digest) for key, (name, digest) in ASSETS.items()})


def room_block(cell):
    x, y, z = cell
    require(-5 <= x <= 5 and 0 <= y <= 5 and -4 <= z <= 10, "rat cell is outside the authored room")
    if x in (-5, 5) or y in (0, 5) or z in (-4, 10):
        return 560
    return 570 if cell == TORCH_CELL else 0


def source_light_levels(cell):
    require(room_block(cell) != 560, "rat sample is not in the authored passable room")
    distance = sum(abs(a - b) for a, b in zip(cell, TORCH_CELL, strict=True))
    return 0, max(0, EMISSION - distance)


def exact_room_sources(fixture, folder):
    for key, (name, digest) in ROOM_BLOCKS.items():
        runtime = ROOT / f"bin/resource_packs/cubatarium_worldgen_cc0/blocks/{name}.json"
        require(fixture[f"{key}_sha256"] == digest and (folder / fixture[f"runtime_{key}"]).resolve() == runtime.resolve(),
                f"wrong pinned room {name} definition")
        read_pinned(runtime, digest)
    stone, torch = (json.loads(read_pinned(folder / fixture[key], digest)) for key, (_, digest) in ROOM_BLOCKS.items())
    require(stone["id"] == 560 and stone.get("lighting", {}).get("emission", 0) == 0
            and not stone["render"].get("transparent", False) and torch["id"] == 570
            and torch["lighting"]["emission"] == EMISSION and torch["render"]["style"] == "cross"
            and torch["render"]["transparent"] is True and torch["physics"]["movement"]["occupancy"] == 0,
            "source room material or torch emission differs")
    proof = json.loads(read_pinned(folder / fixture["room_source_proof"], fixture["room_source_proof_sha256"]))
    require(proof["schema"] == "skinned-rat-room-source-proof.v1" and proof["status"] == "SOURCE_ONLY_NOT_NATIVE",
            "wrong source-only rat room proof")
    voxel_file = proof["room_voxels"]
    field_file = proof["room_field_reference"]
    voxels = json.loads(read_pinned(folder / voxel_file["path"], voxel_file["sha256"]))["voxels"]
    cells = json.loads(read_pinned(folder / field_file["path"], field_file["sha256"]))["cells"]
    expected_voxels = {(x, y, z): room_block((x, y, z)) for x in range(-5, 6) for y in range(6) for z in range(-4, 11)}
    expected_field = {cell: source_light_levels(cell) for cell, block in expected_voxels.items() if block != 560}
    require(len(voxels) == len(expected_voxels) and {tuple(row["cell"]): row["block"] for row in voxels} == expected_voxels
            and len(cells) == len(expected_field)
            and {tuple(row["cell"]): (row["sky"], row["block"]) for row in cells} == expected_field
            and all(int_in(row["packed"], row["block"] << 4, row["block"] << 4) for row in cells),
            "staged room/field table differs from the authored shell and single torch")


def fixture_sources(fixture_path):
    fixture_raw = fixture_path.read_bytes()
    fixture, folder = json.loads(fixture_raw), fixture_path.parent
    require(exact_fields(fixture, {"schema": "skinned-rat-reference-fixture.v1", "room": "interior-lit"}),
            "wrong pinned native skinned-rat fixture")
    request = json.loads(read_pinned(folder / fixture["request"], fixture["request_sha256"]))
    require(set(request) == set(REQUEST) and exact_fields(request, REQUEST), "wrong fixed ordinary rat request")
    blobs = {}
    for key, (name, digest) in ASSETS.items():
        runtime = ROOT / "bin" / RAT / name
        require(fixture[f"{key}_sha256"] == digest and (folder / fixture[f"runtime_{key}"]).resolve() == runtime.resolve(),
                f"wrong pinned effective {key} input")
        read_pinned(ROOT / RAT / name, digest)
        read_pinned(runtime, digest)
        blobs[key] = read_pinned(folder / fixture[key], digest)
    exact_room_sources(fixture, folder)
    archived_users = read_pinned(folder / fixture["source_users"], fixture["source_users_sha256"])
    require(read_pinned(SAVED_INITIAL_WORLD, fixture["source_users_sha256"]) == archived_users,
            "staged rat room must start from the pinned ordinary user save")
    return fixture, sha256(fixture_raw), request, load_rat(blobs)


def blend(a, b, t):
    return tuple((1 - t) * u + t * v for u, v in zip(a, b, strict=True))


def slerp(a, b, t):
    cosine = dot(a, b)
    if cosine < 0:
        b, cosine = tuple(-n for n in b), -cosine
    if cosine >= 1 - 2**-23:
        return blend(a, b, t)
    angle = math.acos(cosine)
    return tuple((math.sin((1 - t) * angle) * u + math.sin(t * angle) * v) / math.sin(angle)
                 for u, v in zip(a, b, strict=True))


def quaternion_matrix(q):
    x, y, z, w = q
    return (1 - 2*(y*y + z*z), 2*(x*y + w*z), 2*(x*z - w*y), 0,
            2*(x*y - w*z), 1 - 2*(x*x + z*z), 2*(y*z + w*x), 0,
            2*(x*z + w*y), 2*(y*z - w*x), 1 - 2*(x*x + y*y), 0, 0, 0, 0, 1)


def clip_duration(tracks):
    return max(times[-1] for times, _ in tracks.values())


def sample_track(track, time, mix):
    times, values = track
    index = bisect_right(times, time)
    lo, hi = max(0, index - 1), min(index, len(times) - 1)
    if lo == hi:
        return values[lo]
    return mix(values[lo], values[hi], (time - times[lo]) / (times[hi] - times[lo]))


def sample_node(rest, tracks, joint, time):
    return tuple(sample_track(tracks[(joint, path)], time, mix) if (joint, path) in tracks else value
                 for path, value, mix in zip(("translation", "rotation", "scale"), rest, (blend, slerp, blend), strict=True))


def source_palette(source, clip, time, fade_clip="", fade_time=0., fade_weight=0.):
    require(clip in source.clips and finite(time) and 0 <= time <= clip_duration(source.clips[clip])
            and finite(fade_weight) and 0 <= fade_weight <= 1,
            "invalid rat clip clock or fade weight")
    require((not fade_clip and fade_weight == 0)
            or (fade_clip in source.clips and finite(fade_time) and 0 <= fade_time <= clip_duration(source.clips[fade_clip])),
            "invalid frozen leaving rat clip time")
    global_matrices = []
    for joint, (rest, parent) in enumerate(zip(source.rest, source.parents, strict=True)):
        t, q, s = sample_node(rest, source.clips[clip], joint, time)
        if fade_weight > FADE_EPSILON:
            ft, fq, fs = sample_node(rest, source.clips[fade_clip], joint, fade_time)
            t, q, s = blend(t, ft, fade_weight), slerp(q, fq, fade_weight), blend(s, fs, fade_weight)
        local = product(translate(*t), quaternion_matrix(q), scale(*s))
        global_matrices.append(local if parent < 0 else product(global_matrices[parent], local))
    return tuple(product(g, inverse) for g, inverse in zip(global_matrices, source.inverse_binds, strict=True))


def skin_vertices(source, palette):
    result = []
    for source_pos, joints, weights in zip(source.positions, source.joints, source.weights, strict=True):
        influences = [transform(palette[joint], (*source_pos, 1), 4) for joint in joints]
        result.append(tuple(sum(w * p[i] for w, p in zip(weights, influences, strict=True)) for i in range(4)))
    return tuple(result)


def source_geometry_hashes(source):
    streams = (
        b"".join(struct.pack("<5f", *p, *uv) for p, uv in zip(source.positions, source.uv, strict=True)),
        b"".join(bytes(j) for j in source.joints),
        b"".join(struct.pack("<4f", *w) for w in source.weights),
        struct.pack(f"<{len(source.indices)}I", *source.indices),
    )
    result = []
    for stream in streams:
        word = 14695981039346656037
        for byte in stream:
            word = ((word ^ byte) * 1099511628211) & (2**64 - 1)
        result.append(word)
    return result


def camera_matrices(eye, facing, up, fov, near, far, extent=EXTENT):
    forward = unit(facing)
    side = unit(cross(forward, up))
    actual_up = cross(side, forward)
    view = (tuple(value for axis in range(3) for value in (side[axis], actual_up[axis], -forward[axis], 0))
            + (-dot(side, eye), -dot(actual_up, eye), dot(forward, eye), 1))
    width, height = extent
    f = 1 / math.tan(math.radians(fov) / 2)
    projection = (f*height/width, 0, 0, 0, 0, f, 0, 0, 0, 0, (far+near)/(near-far), -1,
                  0, 0, 2*near*far/(near-far), 0)
    return view, projection


def float32(value):
    return struct.unpack("<f", struct.pack("<f", value))[0]


def source_body_yaw(source, actor_yaw):
    # ComputeBodyYawDeg adds two C++ floats and stores the result as a float
    # before BuildCreatureRootMatrix converts it to radians.
    offset = source.definition["visual"]["gltf"]["model_yaw_offset_deg"]
    return float32(float32(actor_yaw) + float32(offset))


def body_matrix(source, feet, yaw, lift):
    visual = source.definition["visual"]["gltf"]
    size = visual["model_scale"]
    offset = visual.get("model_offset_y", 0.) - source.bind_min_y * size + lift
    return product(translate(feet[0], feet[1] + offset, feet[2]), rotate("y", source_body_yaw(source, yaw)),
                   scale(size, size, size))


def transition_lift(source, points, *, supported, fading, previous, dt):
    if not supported:
        return previous * math.exp(-20 * dt) if dt > 0 else previous
    if not fading:
        return 0.
    visual = source.definition["visual"]["gltf"]
    size = visual["model_scale"]
    base = visual.get("model_offset_y", 0.) - source.bind_min_y * size
    low = min(base + size * p[1] for p in points)
    return -low + .00001 if low < 0 else 0.


def expected_playback(source, state, clip, speed, grounded, in_fluid):
    animation = source.definition["visual"]["animation"]
    require(isinstance(state, str) and state.title() in animation["state_map"]
            and animation["state_map"][state.title()] == clip and clip in source.clips,
            "rat locomotion does not select the authored clip")
    state = state.lower()
    config = animation["clips"][clip]
    rate = config["speed"]
    if state in ("walk", "run", "slither", "swim"):
        travel = min(1.5, max(0., speed / source.definition["locomotion"]["walk_speed"]))
        rate *= 0. if travel < .04 else max(.22, travel)
    distance = config.get("ground_distance_per_cycle", 0.)
    if distance > 0 and grounded and not in_fluid and state in ("walk", "run", "slither"):
        rate = speed * clip_duration(source.clips[clip]) / distance
    return rate, config["loop"]


def reconstruct_pose(source, pose, camera):
    feet = numbers(pose["feet_position"], 3, "own rat feet")
    yaw, dt, previous, speed = (pose[key] for key in ("actor_yaw", "delta", "previous_transition_lift", "horizontal_speed"))
    require(finite(yaw) and all(finite(v) and v >= 0 for v in (dt, previous, speed))
            and int_in(pose["movement_mode"], 0, 1) and type(pose["on_ground"]) is bool
            and type(pose["in_fluid"]) is bool and pose["has_skin"] is True,
            "invalid ordinary rat pose inputs")
    state, clip = pose["locomotion_state"], pose["clip"]
    rate, loop = expected_playback(source, state, clip, speed, pose["on_ground"], pose["in_fluid"])
    close(pose["playback"], rate, "rat locomotion-derived playback rate")
    require(pose["loop"] is loop and (not loop or pose["clip_time"] < clip_duration(source.clips[clip])),
            "wrong rat clip loop or wrapped elapsed time")
    fade_clip, fade_time, fade_weight = (pose[key] for key in ("fade_clip", "fade_time", "fade_weight"))
    palette = source_palette(source, clip, pose["clip_time"], fade_clip, fade_time, fade_weight)
    points = skin_vertices(source, palette)
    supported = (pose["movement_mode"] == 0 and pose["on_ground"] and not pose["in_fluid"]
                 and state.lower() not in ("jump", "fall", "fly", "glide", "hover"))
    lift = transition_lift(source, points, supported=supported, fading=bool(fade_clip), previous=previous, dt=dt)
    visual = source.definition["visual"]["gltf"]
    body = body_matrix(source, feet, yaw, lift)
    for key, value in {"def_yaw_offset": visual["model_yaw_offset_deg"], "body_yaw": source_body_yaw(source, yaw),
                       "model_scale": visual["model_scale"], "def_offset_y": visual.get("model_offset_y", 0.),
                       "bind_min_y": source.bind_min_y, "transition_lift": lift,
                       "effective_feet_offset_y": body[13] - feet[1]}.items():
        close(pose[key], value, f"source rat {key}")
    errors = [mat_close(pose["root_anim"], IDENTITY, "skinned root animation"),
              mat_close(pose["body_world"], body, "independent rat world matrix")]
    position, front, up = (numbers(camera[key], 3, f"rat camera {key}") for key in ("position", "front", "world_up"))
    vector_close(up, (0, 1, 0), "rat source world-up vector")
    for key, value in {"fov_deg": 90., "near_plane": .1, "far_plane": 512.,
                       "aspect_ratio": EXTENT[0] / EXTENT[1]}.items():
        close(camera[key], value, f"rat stationary perspective lens {key}")
    view, projection = camera_matrices(position, front, up, 90, .1, 512)
    vp = product(projection, view)
    errors.extend((mat_close(camera["view"], view, "source rat camera view"),
                   mat_close(camera["projection"], projection, "source rat camera projection"),
                   mat_close(pose["view_projection"], vp, "submitted rat camera VP")))
    return palette, points, product(vp, body), max(errors)


def alpha_sample(hit, atlas):
    width, height, rgba = atlas
    u, v, _ = hit.perspective(4)
    texels = (u * width, v * height)
    x, y = (min(extent-1, max(0, math.floor(q))) for q, extent in zip(texels, (width, height), strict=True))
    index = 4 * (y * width + x)
    color = tuple(rgba[index:index+4])
    strict = all(TEXEL_BOUNDARY_MARGIN <= q % 1 <= 1 - TEXEL_BOUNDARY_MARGIN for q in texels)
    if color[3] < 255 and strict:
        return None
    if not strict:
        # A near-boundary fragment that can become opaque still blocks a
        # farther candidate. It cannot itself be selected as a probe.
        corners = [rgba[4*(j*width+i)+3]
                   for i in {min(width-1, max(0, math.floor(texels[0]+d))) for d in (-TEXEL_BOUNDARY_MARGIN,TEXEL_BOUNDARY_MARGIN)}
                   for j in {min(height-1, max(0, math.floor(texels[1]+d))) for d in (-TEXEL_BOUNDARY_MARGIN,TEXEL_BOUNDARY_MARGIN)}]
        if not any(corners):
            return None
    return (x, y), color, strict


def select_probes(source, points, mvp):
    width, height = EXTENT
    vertices = tuple((*transform(mvp, p, 4), *uv, 0) for p, uv in zip(points, source.uv, strict=True))
    nearest = {}
    for first in range(0, len(source.indices), 3):
        fragments = {}
        raster(vertices, source.indices[first:first+3], width, height, first//3, fragments)
        for pixel, hit in fragments.items():
            if pixel not in nearest or hit.depth < nearest[pixel][0].depth:
                sample = alpha_sample(hit, source.atlas)
                if sample is not None:
                    nearest[pixel] = (hit, sample)
    visible = {pixel: hit for pixel, (hit, (_, color, strict)) in nearest.items()
               if hit.margin >= PROBE_MARGIN and strict and color[3] == 255}
    counts = {"potential_opaque_raster": len(nearest), "strict_visible_candidates": len(visible)}
    try:
        selected = three_spread(visible)
    except ValueError as error:
        raise ValueError(f"ordinary rat pose cannot support three separated source probes: {counts}") from error
    return [(pixel, *nearest[pixel]) for pixel in selected], counts


def source_only(source, fixture_sha=None):
    saved_users = SAVED_INITIAL_WORLD.read_bytes()
    eye = json.loads(saved_users)["Username"]["position"]
    human_def = (ROOT / "models/creatures/human/creature.json").read_bytes()
    eye_height = json.loads(human_def)["eye_height"]

    feet = (eye[0], float32(eye[1] - float32(eye_height)), eye[2])
    base = tuple(math.floor(v + .5) - (i == 1) for i, v in enumerate(feet))
    rat_feet = (base[0], base[1] + .501, base[2] + 1.7)
    center = (rat_feet[0], rat_feet[1] + source.definition["bounds"]["rest"][1] * .5, rat_feet[2])
    facing = tuple(a - b for a, b in zip(center, eye, strict=True))
    view, projection = camera_matrices(eye, facing, (0, 1, 0), 90, .1, 512)
    cases = []
    for clip, time, yaw, fading, weight in (("idle", .22, 0, "", 0), ("walk", .031, 0, "", 0),
                                             ("walk", .031, 0, "idle", .35), ("idle", .22, 90, "", 0)):
        fade_time = .1 if fading else 0.
        palette = source_palette(source, clip, time, fading, fade_time, weight)
        points = skin_vertices(source, palette)
        lift = transition_lift(source, points, supported=True, fading=bool(fading), previous=0, dt=0)
        mvp = product(projection, view, body_matrix(source, rat_feet, yaw, lift))
        selected, counts = select_probes(source, points, mvp)
        cases.append({"clip": clip, "time": time, "yaw": yaw, "fade_clip": fading, "fade_time": fade_time,
                      "fade_weight": weight, "source_transition_lift": lift, "source_candidate_counts": counts,
                      "probes": [{"pixel_gl": pixel, "triangle": hit.primitive, "margin": hit.margin, "depth": hit.depth,
                                  "texel_xy": texel, "authored_rgba": rgba} for pixel, hit, (texel, rgba, _) in selected]})
    return {"schema": "skinned-rat-source-feasibility.v1", "passed": True, "native_status": "UNTESTED",
            "fixture_sha256": fixture_sha, "source_hashes": {key: digest for key, (_, digest) in ASSETS.items()},
            "original_saved_users_sha256": sha256(saved_users), "original_human_definition_sha256": sha256(human_def),
            "source_pose_camera": {"eye": eye, "initial_feet": feet, "room_base": base, "rat_spawn": rat_feet,
                                   "viewport": EXTENT, "fov_deg": 90, "near": .1, "far": 512},
            "source_geometry_hashes": source_geometry_hashes(source), "vertices": len(source.positions),
            "indices": len(source.indices), "joints": len(source.rest), "bind_min_y": source.bind_min_y,
            "clip_durations": {name: clip_duration(tracks) for name, tracks in source.clips.items()},
            "atlas_extent": source.atlas[:2], "opaque_texels": source.atlas[2][3::4].count(255),
            "thresholds": {"margin": PROBE_MARGIN, "separation_pixels": PROBE_SEPARATION,
                           "texel_boundary": TEXEL_BOUNDARY_MARGIN}, "cases": cases}


def own_field_cell(body_origin, body_size, base):
    origin = numbers(body_origin, 3, "rat body origin")
    size = numbers(body_size, 3, "rat body size")
    require(all(v > 0 for v in size), "rat body dimensions are not positive")
    center = (origin[0], origin[1] + .5 * size[1], origin[2])
    rounded = tuple(math.floor(v + .5) for v in center)
    local = tuple(a - b for a, b in zip(rounded, base, strict=True))
    solid = room_block(local) == 560
    cell = (rounded[0], rounded[1] + solid, rounded[2])
    sky, block = source_light_levels((local[0], local[1] + solid, local[2]))
    return center, solid, cell, sky, block


def verify_sample(sample, cell, sky, block):
    require(exact_fields(sample, {"cell": list(cell), "physical": True, "ready": True, "state": 2,
                                  "packed": sky | (block << 4)})
            and all(type(axis) is int for axis in sample["cell"])
            and all(int_in(sample[key], 1, 2**64 - 1) for key in ("field_incarnation", "field_revision")),
            "current rat-own physical sample differs from the independently authored room field")


def verify_light(light, pose, base):
    origin = light["body_origin"]
    vector_close(origin, numbers(pose["feet_position"], 3, "own rat feet"), "rat field and skinned pose origin")
    center, solid, cell, sky, block = own_field_cell(origin, light["body_size"], base)
    vector_close(light["body_center"], center, "source rat center for light lookup")
    require(exact_fields(light, {"sample_requests": 1, "rounded_cell_solid": solid}),
            "rat-own light sample count or solid-cell correction differs")
    verify_sample(light, cell, sky, block)
    pair = verify_easing(light, (sky / 15., block / 15.))
    environment = light["environment"]
    require(environment["distance_fog"] is False, "fixed directly observed rat room requires disabled distance fog")
    gain = creature_gain_from_pair(pair, environment)
    return pair, environment, {"cell": cell, "sky": sky, "block_light": block, "packed": sky | (block << 4),
                              "incarnation": light["field_incarnation"], "revision": light["field_revision"],
                              "eased": pair, "gain": gain, "rounded_cell_solid": solid}


def verify_gpu(gpu, palette_gpu, expected_hashes, expected_palette):
    require(exact_fields(gpu, {"supported": True, "readback": True, "buffer_state_restored": True,
                               "vertex_count": 480, "index_count": 720, "mode": 4, "index_type": 0x1405,
                               "sampler_unit": 0, "vertex_buffer_bytes": 19200, "index_buffer_bytes": 2880})
            and all(int_in(gpu[k], 1, 2**32 - 1) for k in ("vao", "ebo")),
            "actual skinned rat does not have one indexed triangle VBO/EBO readback")
    require(exact_fields(gpu, {"cpu_hashes": expected_hashes, "gpu_hashes": expected_hashes})
            and all(type(v) is int for key in ("cpu_hashes", "gpu_hashes") for v in gpu[key]),
            "CPU or actual GPU rat position/UV, joint, weight or index stream differs from the glTF source")
    attributes = gpu["attributes"]
    require(len(attributes) == 4, "missing actual rat vertex attribute layout")
    buffer = attributes[0]["buffer"]
    require(int_in(buffer, 1, 2**32 - 1), "missing actual rat packed vertex buffer")
    for i, (attr, size, offset) in enumerate(zip(attributes, (3, 2, 4, 4), (0, 12, 20, 24), strict=True)):
        require(exact_fields(attr, {"buffer": buffer, "size": size, "type": 0x1401 if i == 2 else 0x1406,
                                    "stride": 40, "offset": offset, "enabled": True, "normalized": False,
                                    "integer": i == 2}), "actual rat VAO does not match source skin attribute layout")
    before, after = gpu["before_bindings"], gpu["after_bindings"]
    require(len(before) == len(after) == 2 and before == after
            and all(int_in(v, 0, 2**32 - 1) for rows in (before, after) for v in rows)
            and all(exact_fields(gpu["errors"][key], {"codes": [], "truncated": False})
                    for key in ("prior", "snapshot", "transfer", "restore")),
            "actual rat buffer readback errors or state restoration differ")
    require(exact_fields(palette_gpu, {"binding_point": 0, "declared_bytes": 6144, "indexed_start": 0,
                                       "buffer_bytes": 6144, "cpu_count": 17, "read_count": 17})
            and type(palette_gpu["indexed_bytes"]) is int and palette_gpu["indexed_bytes"] in (0, 6144)
            and int_in(palette_gpu["buffer"], 1, 2**32 - 1) and int_in(palette_gpu["block_index"], 0, 2**32 - 2),
            "BonePalette source program block is not attached to the actual 6144B UBO with 17 live matrices")
    matrices = palette_gpu["matrices"]
    require(len(matrices) == len(expected_palette) == 17, "wrong actual rat UBO palette length")
    return max(mat_close(actual, expected, f"independently derived rat BonePalette matrix {i}")
               for i, (actual, expected) in enumerate(zip(matrices, expected_palette, strict=True)))


def verify_binder(issue, texture, gpu, mvp, pair, environment):
    gl_texture = issue["texture"]
    require(int_in(issue["program"], 1, 2**32 - 1) and int_in(gl_texture, 1, 2**32 - 1)
            and exact_fields(issue, {"submitted_texture": gl_texture, "program": gpu["expected_program"],
                                      "uniforms_present": True, "issues": 1, "index_count": 720}),
            "actual skinned rat shader, texture, or queue issue identity differs")
    require(exact_fields(texture, {"width": 64, "height": 64, "color_bits": [8, 8, 8, 8],
                                   "red_type": 0x8C17, "min_filter": 0x2600, "mag_filter": 0x2600,
                                   "wrap_s": 0x812F, "wrap_t": 0x812F, "base_level": 0, "sampler_binding": 0,
                                   "active_unit": 0, "framebuffer_srgb": False, "observed": True})
            and type(texture["internal_format"]) is int and texture["internal_format"] in (0x1908, 0x8058)
            and int_in(texture["max_level"], 0, 2**31 - 1),
            "actual rat body atlas is not normalized RGBA8 nearest/clamp level zero")
    require(exact_fields(gpu, {"depth_test": True, "depth_write": True, "depth_func": 0x0201, "cull": False})
            and type(gpu["blend"]) is bool and gpu["color_write"] == [True] * 4
            and all(type(v) is bool for v in gpu["color_write"])
            and (not gpu["blend"] or exact_fields(gpu, {"blend_src_rgb": 0x0302, "blend_dst_rgb": 0x0303,
                                                       "blend_src_alpha": 0x0302, "blend_dst_alpha": 0x0303,
                                                       "blend_equation_rgb": 0x8006, "blend_equation_alpha": 0x8006})),
            "actual rat draw does not use the required opaque D24/color state")
    for name, value in {"lit_enabled": 1, "fog_factor": 0, "fog_enabled": 0,
                        "env_min_ambient": environment["min_ambient"],
                        "env_day_factor": environment["day_night_factor"],
                        "env_night_factor": environment["moon_night_factor"],
                        "env_sky_light_scale": sky_light_scale(environment)}.items():
        close(issue[name], value, f"actual skinned rat shader {name}")
    vector_close(issue["light"], pair, "actual skinned rat shader light differs from independent easing")
    vector_close(issue["tint"], (1, 1, 1, 1), "ordinary rat issue is outside the unflashed tint profile")
    vector_close(issue["fog_color"], (.7, .8, 1.), "disabled skinned rat fog must retain the shader default")
    return max(mat_close(issue[k], mvp, f"same skinned rat {k}") for k in ("submitted_mvp", "bound_mvp"))


def validate_depth(row, audit, stage, filename):
    width, height = EXTENT
    verify_identity(row, audit, JOIN, "skinned rat depth stage")
    require(exact_fields(row, {"stage": stage, "file": filename, "format": "f32-le-bottom-up", "float_bytes": 4,
                               "bytes": width * height * 4, "payload_capacity": width * height,
                               "viewport": [0, 0, width, height], "framebuffer": 0,
                               "read_framebuffer": 0, "depth_bits": 24, "component_type": 0x8C17, "samples": 0,
                               "sample_buffers": 0, "depth_test": True, "depth_write": True, "face_cull": False,
                               "scissor": False, "stencil": False, "depth_clamp": False, "polygon_offset": False,
                               "depth_func": 0x0201, "context_core": True, "polygon_mode": 0x1B02,
                               "body_issues": int(stage == "after")})
            and int_in(row["context_profile_mask"], 1, 2**31 - 1) and row["context_profile_mask"] & 1
            and row["depth_range"] == [0, 1] and row["clear_depth"] == 1,
            "actual skinned rat stage must be default single-sample D24 with no raster override")
    require(all(exact_fields(row[key], {"codes": [], "truncated": False}) for key in ("prior_errors", "query_errors")),
            "skinned rat depth has incomplete or erroneous GL profile queries")
    transfer = row["readback_state"]
    require(exact_fields(transfer["before"], {"read_framebuffer": 0}), "skinned rat depth read framebuffer differs")
    verify_state(transfer, transfer["before"], [])


def load_observations(audit, folder):
    stages = audit["stages"]
    require(len(stages) == 2, "skinned rat requires before and after draw depth stages")
    depth = []
    for row, (stage, file) in zip(stages, (("before", BEFORE_DEPTH), ("after", AFTER_DEPTH)), strict=True):
        validate_depth(row, audit, stage, file)
        data = (folder / file).read_bytes()
        require(len(data) == row["bytes"], "skinned rat depth payload extent differs")
        depth.append(data)
    width, height = EXTENT
    rgba, texture = audit["rgba"], audit["texture_readback"]
    for row, file, extent, fmt in ((rgba, RGBA_FILE, EXTENT, "rgba8-bottom-up"), (texture, ATLAS_FILE, (64, 64), "rgba8")):
        verify_identity(row, audit, JOIN, "skinned rat color/atlas transfer")
        w, h = extent
        require(exact_fields(row, {"file": file, "format": fmt, "width": w, "height": h, "bytes": w * h * 4}),
                f"wrong exact observed rat {file} transfer extent")
        verify_color_readback(row["readback"])
    require(exact_fields(rgba, {"viewport": [0, 0, width, height], "framebuffer": 0, "read_framebuffer": 0})
            and exact_fields(texture, {"texture": audit["issue"]["texture"], "level": 0}),
            "skinned rat RGBA/atlas payload does not identify the actual draw backbuffer and level-zero texture")
    color, atlas = ((folder / file).read_bytes() for file in (RGBA_FILE, ATLAS_FILE))
    require(len(color) == rgba["bytes"] and len(atlas) == texture["bytes"], "skinned rat color/atlas payload extent differs")
    return depth, color, atlas


def verify_pixel(pixel, depth, rgba, predicted_depth, expected_rgba):
    x, y = pixel
    at = (y * EXTENT[0] + x) * 4
    before, after = (struct.unpack_from("<f", data, at)[0] for data in depth)
    require(predicted_depth + DEPTH_TOLERANCE < before <= 1 and 0 <= after <= 1
            and abs(after - predicted_depth) <= DEPTH_TOLERANCE,
            f"preselected rat pixel {pixel} lacks unobstructed D24 before/after proof")
    actual = list(rgba[at:at+4])
    require(len(actual) == 4 and actual[3] == expected_rgba[3] == 255
            and max(abs(a - b) for a, b in zip(actual[:3], expected_rgba[:3], strict=True)) <= RGB_TOLERANCE,
            f"visible skinned rat RGBA differs at bottom-left pixel {pixel}: expected {expected_rgba}, got {actual}")
    return {"before": before, "after": after, "expected_rat": predicted_depth}, actual


def verify_capture(report_path, fixture_path):
    report_raw = report_path.read_bytes()
    report = json.loads(report_raw)
    fixture, fixture_sha, request, source = fixture_sources(fixture_path)
    for name, digest in SHADERS.items():
        read_pinned(ROOT / "shaders" / name, digest)
        read_pinned(ROOT / "bin/shaders" / name, digest)
    require(report["passed"] is True and report["request"] == request and len(report["frames"]) == 1,
            "wrong native ordinary skinned rat report")
    frame, = report["frames"]
    audit = frame["skinned_rat"]
    require(exact_fields(frame, {"id": "rat", "subject": "creature", "stage": "static", "file": "rat.png", "creature_present": True})
            and all(int_in(audit[key], 1, 2**64 - 1) for key in JOIN)
            and int_in(frame["creature_id"], audit["actor_id"], audit["actor_id"]), "wrong ordinary live rat capture identity")
    verify_identity(frame, audit, JOIN[1:], "skinned rat outer frame")
    require(exact_fields(audit, {"local_light": True, "queue_key_qualified": True, "admissions": 1,
                                 "queued_matches": 1, "stamps": 1, "issues": 1})
            and int_in(audit["pose_updates"], 1, 2**31 - 1), "ordinary skinned rat did not join one queued/stamped issue")
    queue_index = audit["queue_index"]
    require(int_in(queue_index, 0, 2**31 - 1)
            and exact_fields(audit, {"actor_range": [queue_index, queue_index + 1]}), "unexpected ordinary skinned rat queue range")
    initial = audit["initial_actor_positions"]
    base = [math.floor(v + .5) - (i == 1) for i, v in enumerate(numbers(initial["body_origin"], 3, "initial actor body origin"))]
    require(exact_fields(audit, {"room_base": base}) and all(type(v) is int for v in audit["room_base"]),
            "native room origin differs from independently rounded initial actor origin")
    pose, light, camera = audit["pose"], audit["light"], audit["camera"]
    require(exact_fields(pose, {"species": "rat", "model_file": "model.gltf", "texture_stem": "body", "texture_key": "rat/body"})
            and (Path(pose["model_directory"]) / pose["model_file"]).resolve() == (ROOT / "bin" / RAT / "model.gltf").resolve(),
            "wrong effective rat model, species, or texture source identity")
    pair, environment, field = verify_light(light, pose, base)
    vector_close(audit["stamped_light"], pair, "same rat draw's light stamp")
    close(audit["stamped_fog"], 0., "same no-distance-fog rat stamp")
    palette, points, mvp, matrix_error = reconstruct_pose(source, pose, camera)
    gpu, palette_gpu, issue = (audit[key] for key in ("gpu", "palette_gpu", "issue"))
    hashes = source_geometry_hashes(source)
    palette_error = verify_gpu(gpu, palette_gpu, hashes, palette)
    close(audit["hit_flash"], 0., "ordinary rat source hit flash")
    matrix_error = max(matrix_error, verify_binder(issue, audit["texture_profile"], gpu, mvp, pair, environment))
    selected, counts = select_probes(source, points, mvp)
    expectations = [reference_rgba(rgba, field["gain"]) for _, _, (_, rgba, _) in selected]

    # Preselect all probes and expectations before any measured depth or
    # color file can influence them.
    depth, rgba, atlas = load_observations(audit, report_path.parent)
    require(atlas == source.atlas[2], "actual bound skinned rat atlas bytes differ from the authored image")
    probes = []
    for (pixel, hit, (texel, authored, _)), expected in zip(selected, expectations, strict=True):
        proof, observed = verify_pixel(pixel, depth, rgba, hit.depth, expected)
        probes.append({"pixel_gl": pixel, "source_triangle": hit.primitive, "margin": hit.margin, "texel_xy": texel,
                       "authored_rgba": authored, "expected_rgba": expected, "observed_rgba": observed, "depth": proof})
    return {"schema": SCHEMA, "passed": True, "identity": {key: audit[key] for key in JOIN}, "room_base": base, "field": field,
            "source_pose": {key: pose[key] for key in ("clip", "clip_time", "fade_clip", "fade_time", "fade_weight", "body_yaw", "transition_lift")},
            "actual_issue": {"program": issue["program"], "texture": issue["texture"], "vao": gpu["vao"],
                             "ebo": gpu["ebo"], "palette_ubo": palette_gpu["buffer"], "vertices": 480, "indices": 720,
                             "palette_live_joints": 17, "geometry_hashes": hashes},
            "source_candidate_counts": counts, "probes": probes,
            "maximum_matrix_error": matrix_error, "maximum_live_palette_error": palette_error,
            "thresholds": {"matrix": FP_MVP_TOLERANCE, "depth": DEPTH_TOLERANCE, "rgb": RGB_TOLERANCE,
                           "margin": PROBE_MARGIN, "separation_pixels": PROBE_SEPARATION, "texel_boundary": TEXEL_BOUNDARY_MARGIN},
            "inputs": {"report_sha256": sha256(report_raw), "fixture_sha256": fixture_sha, "room_source_proof_sha256": fixture["room_source_proof_sha256"],
                       "depth_sha256": [sha256(data) for data in depth], "rgba_sha256": sha256(rgba), "atlas_sha256": sha256(atlas),
                       "source_hashes": {key: digest for key, (_, digest) in ASSETS.items()}, "shader_sha256": SHADERS}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--source-only", action="store_true")
    mode.add_argument("--report", type=Path)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        if args.source_only:
            _, fixture_sha, _, source = fixture_sources(args.fixture)
            result = source_only(source, fixture_sha)
        else:
            result = verify_capture(args.report, args.fixture)
    except (KeyError, TypeError, ValueError, OSError, OverflowError, IndexError) as error:
        result = {"schema": "skinned-rat-source-feasibility.v1" if args.source_only else SCHEMA,
                  "passed": False, "failure": str(error)}
    with args.output.open("x", encoding="utf-8", newline="\n") as handle:
        json.dump(result, handle, indent=2)
        handle.write("\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
