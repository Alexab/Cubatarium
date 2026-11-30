"""Reconstruct the shipped rigid walker source pose and torso optical probes."""

import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path
import struct

from engine_creature_torso_material_reference import sample_atlas
from engine_fp_arm_material_reference import exact_fields, verify_color_readback, verify_identity
from engine_fp_tool_depth_readback_state import verify_state
from engine_fp_held_block_reference import INDICES, POSITIONS
from engine_legacy_fp_reference import decode_png_rgba, finite, int_in, require, sha256
from engine_legacy_held_carrier_occlusion import three_spread
from engine_legacy_held_carrier_reference import creature_gain_from_pair, verify_easing
from engine_legacy_loose_reference import RGB_TOLERANCE, reference_rgba, sky_light_scale
from engine_modern_fp_tool_occlusion import (
    DEPTH_TOLERANCE, EXTENT, FP_MVP_TOLERANCE, clip_triangle, mat_close, product, raster, read_pinned, rotate, scale, translate,
)
from engine_modern_fp_tool_reference import PROBE_MARGIN, PROBE_SEPARATION, close, numbers, transform, vector_close
from engine_skinned_rat_reference import JOIN, SAVED_INITIAL_WORLD, camera_matrices, exact_room_sources, float32, own_field_cell


ROOT = Path(__file__).resolve().parents[1]
WALKER = Path("models/creatures/rigid_demo_walker")
SPECIES = WALKER.name
DEFINITION_SHA = "bd1ecae572ada2aa5f9acfdf744ce4ae68d71f94326d1d9e1f10b2743e39951b"
MODEL_SHA = "2f6d3e7f780ac3d474b475c6e7c38fa008b55dcad660c0e230e4e3dc4b5dc2b8"
TEXTURE_SHA = {
    "body": "5aa5c06d4bb6884d031b6056b25e777d0dc7790806d5ebd23a67598280600d42",
    "ear": "78346fe081e26bd828e15f7b32adca0cf5ffe3c0a78b07dfed08beabad15b33a",
    "face": "0720f6c90b8fc11cc150c84f14608c983072c4976c8506bb1f73baa89666be0f",
    "leg": "51942a6d7c30fff4a3a01dd2e66f8a4669bfbb7aa7394723049edefb4dae6734",
    "muzzle": "8ade06cd151c2323b8da4f35155c4748d45cba1b7d068028918bf10758706057",
    "tail": "a9396b74bca0fd59853c03ee2baf6aa70b1d1c3a28cdcc8d55588797c82ff2c2",
}
PARTS = ("torso", "head", "head_1", "head_2", "snout", "tail", "leg_fl", "leg_fr", "leg_bl", "leg_br")
MATERIALS = ("body", "face", "ear", "ear", "muzzle", "tail", "leg", "leg", "leg", "leg")
BOX, RIGID_HEAD = 0, 3
FRONT_FACE, CULL_BACK = 0x0901, 0x0405
ZERO = (0., 0., 0.)
REQUEST = {"ids": [SPECIES], "subject": "creature", "light": "interior-lit", "width": 1600, "height": 900,
           "scale": 1, "interaction": "", "perspective": "first", "mode": "creative", "body": "male",
           "hand": "right", "pin_actor": False, "require_rigid_parts_material": True}
SCHEMA = "rigid-walker-reference.v1"
ARCHETYPE = "terrestrial_quadruped"
BEFORE_DEPTH = "rigid-walker.before.depth-f32"
AFTER_DEPTH = "rigid-walker.after.depth-f32"
RGBA_FILE = "rigid-walker.after.rgba8"
SHADERS = {"vshader.glsl": "13a3bf316f000e0f3fb863656f08dd88ac4e96b7e8ddb95d5ffceeab37401dd9",
           "fshader_creature.glsl": "42d6e0a0974aac7d34842d2a42caa705931eb60c005c6495c2fe98bbab0c179d"}


@dataclass(frozen=True)
class Part:
    name: str
    material: str
    center: tuple
    size: tuple
    limb: str
    pivot: tuple | None

    @property
    def mesh(self):
        return RIGID_HEAD if self.material in ("face", "muzzle") else BOX


@dataclass(frozen=True)
class WalkerSource:
    definition: dict
    parts: tuple
    atlases: dict


def load_source(definition, model, textures):
    definition = json.loads(definition)
    visual = definition["visual"]
    require(definition["id"] == SPECIES and definition["catalog"]["spawnable"] is True
            and definition["catalog"]["natural_spawnable"] is False
            and definition["locomotion_archetype"] == "terrestrial_quadruped"
            and (visual["backend"], visual["texture_layout"], visual["rigid_model"], visual["default_texture"])
            == ("rigid_voxels", "rigid_crop", "rigid_model.json", "body"),
            "wrong ordinary spawnable rigid walker prototype")
    authored = json.loads(model)["parts"]
    require(tuple(p["id"] for p in authored) == PARTS and tuple(p["texture"] for p in authored) == MATERIALS,
            "wrong original rigid walker authored part/material order")

    def vector(p, key):
        return tuple(float32(v) for v in numbers(p[key], 3, f"rigid part {key}"))

    parts = tuple(Part(p["id"], p["texture"], vector(p, "offset"), vector(p, "size"), p.get("limb", ""),
                       vector(p, "pivot") if "pivot" in p else None) for p in authored)
    require(all(min(p.size) > 0 and ((p.limb == "leg" and p.pivot is not None) if p.name.startswith("leg_")
                                    else (not p.limb and p.pivot is None)) for p in parts),
            "wrong original rigid walker explicit-pivot parts")
    require(set(textures) == set(TEXTURE_SHA), "wrong six rigid walker material inputs")
    atlases = {name: decode_png_rgba(data) for name, data in textures.items()}
    require(all(atlas[:2] == (32, 32) and atlas[2][3::4] == bytes([255]) * 1024 for atlas in atlases.values()),
            "fixed rigid walker source atlases must be fully opaque 32x32")
    return WalkerSource(definition, parts, atlases)


def read_source_assets(root=ROOT):
    base = root / WALKER
    return load_source(read_pinned(base / "creature.json", DEFINITION_SHA), read_pinned(base / "rigid_model.json", MODEL_SHA),
                       {name: read_pinned(base / f"textures/{name}.png", digest) for name, digest in TEXTURE_SHA.items()})


def fixture_sources(fixture_path):
    raw, folder = fixture_path.read_bytes(), fixture_path.parent
    fixture = json.loads(raw)
    require(exact_fields(fixture, {"schema": "rigid-walker-reference-fixture.v1", "room": "interior-lit"}),
            "wrong pinned rigid walker fixture")
    request = json.loads(read_pinned(folder / fixture["request"], fixture["request_sha256"]))
    require(set(request) == set(REQUEST) and exact_fields(request, REQUEST), "wrong fixed ordinary rigid walker request")

    def pinned(path, declared, actual, rel, expected):
        source_path = ROOT / WALKER / rel
        runtime = ROOT / "bin" / WALKER / rel
        require(expected == declared and (folder / actual).resolve() == runtime.resolve(),
                f"wrong effective authored walker source {rel}")
        read_pinned(source_path, expected)
        read_pinned(runtime, expected)
        return read_pinned(folder / path, expected)

    model_data = []
    for key, rel, sha in (("walker_definition", "creature.json", DEFINITION_SHA),
                          ("walker_model", "rigid_model.json", MODEL_SHA)):
        model_data.append(pinned(fixture[key], fixture[f"{key}_sha256"], fixture[f"runtime_{key}"], rel, sha))
    textures = fixture["textures"]
    require(set(textures) == set(TEXTURE_SHA), "wrong six pinned walker textures")
    data = {name: pinned(textures[name]["path"], textures[name]["sha256"], textures[name]["runtime_path"],
                         f"textures/{name}.png", digest) for name, digest in TEXTURE_SHA.items()}
    exact_room_sources(fixture, folder)
    archived_users = read_pinned(folder / fixture["source_users"], fixture["source_users_sha256"])
    require(archived_users == read_pinned(SAVED_INITIAL_WORLD, fixture["source_users_sha256"]),
            "staged walker room must start from the pinned ordinary user save")
    return fixture, sha256(raw), request, load_source(*model_data, data)


def part_uv(mesh):
    require(mesh in (BOX, RIGID_HEAD), "unsupported ordinary rigid walker source mesh")
    full, plain = (0., 1.), (float32(.02), float32(.18))
    bounds = (full,) * 6 if mesh == BOX else (full,) + (plain,) * 5
    return tuple(uv for lo, hi in bounds for uv in ((lo, hi), (hi, hi), (lo, lo), (hi, lo)))


def mesh_hashes(mesh):
    def fnv(data):
        h = 14695981039346656037
        for byte in data:
            h = ((h ^ byte) * 1099511628211) & (2**64 - 1)
        return h

    return [fnv(b"".join(struct.pack("<5f", *pos, *uv) for pos, uv in zip(POSITIONS, part_uv(mesh), strict=True))),
            fnv(struct.pack("<36I", *INDICES))]


def source_animation(source):
    values = source.definition["visual"]["animation"]
    return {"walk_speed": float32(source.definition["locomotion"]["walk_speed"]),
            **{key: float32(values.get(key, default)) for key, default in
               (("leg_swing_deg", 25.), ("body_bob_blocks", .025), ("tail_swing_deg", 12.),
                ("run_speed_multiplier", 1.3), ("fly_body_pitch_deg", 10.))}}


def part_poses(source, facts):
    require(isinstance(facts["state"], str), "missing rigid walker locomotion state")
    state = facts["state"].lower()
    require(state in {"idle", "walk", "run", "jump", "fall", "crouch", "fly", "glide", "hover",
                      "swim", "tread", "slither", "coil", "action"}, "unknown rigid walker locomotion state")
    raw = numbers(tuple(facts[key] for key in ("anim_phase", "horizontal_speed", "stance_blend", "body_pitch", "look_at_weight")),
                  5, "raw terrestrial quadruped presenter inputs")
    p, speed, stance, pitch, look = map(float32, raw)
    require(speed >= 0 and 0 <= stance <= 1 and 0 <= look <= 1 and type(facts["on_ground"]) is bool,
            "invalid rigid walker locomotion ranges")
    c = source_animation(source)
    walk = c["walk_speed"]
    swing = 0. if speed < float32(.05) else min(float32(1.5), max(float32(.35), float32(speed / walk)))
    if state == "run" and speed > float32(walk * float32(1.2)):
        swing = float32(swing * c["run_speed_multiplier"])
    pi = float32(3.14159265)
    poses = {}
    if state in ("walk", "run"):
        sinp = float32(math.sin(p))
        leg = float32(float32(sinp * c["leg_swing_deg"]) * swing)
        poses.update({key: (ZERO, (sign * leg, 0., 0.)) for key, sign in
                      (("leg_fl", 1), ("leg_br", 1), ("leg_fr", -1), ("leg_bl", -1))})
        torso_phase = float32(float32(p * 2.) + float32(float32(.18) * pi))
        torso_y = float32(float32(float32(math.sin(torso_phase)) * c["body_bob_blocks"]) * swing)
        tail_p = float32(p + float32(pi * .5))
        poses["torso"] = ((0., torso_y, 0.), ZERO)
        poses["tail"] = (ZERO, (float32(float32(math.sin(tail_p)) * c["tail_swing_deg"]), 0., 0.))
    elif state in ("fly", "jump", "fall"):
        poses["torso"] = (ZERO, ({"fly": c["fly_body_pitch_deg"], "jump": -10., "fall": 10.}[state], 0., 0.))
    elif state != "crouch":
        tail = float32(math.sin(float32(p * float32(.4))))
        poses["tail"] = (ZERO, (float32(float32(tail * c["tail_swing_deg"]) * float32(.35)), 0., 0.))
        # The presenter uses ear_l/ear_r, whereas this asset has head_1/head_2.
    if look > 0:
        head = ZERO, (float32(pitch * .25), 0., 0.)
        poses.update(head=head, snout=head)
    elif state in ("walk", "run"):
        bob = float32(float32(float32(math.sin(float32(p * 2.))) * c["body_bob_blocks"]) * swing)
        head = (0., bob, float32(.04)), (float32(float32(float32(math.sin(p)) * 4.) * swing), 0., 0.)
        poses.update(head=head, snout=head)
    return poses, stance if state == "crouch" else 0.


def source_models(source, facts, feet, yaw, eye_height, view_eye_height, motor_stance):
    frames, presenter_crouch = part_poses(source, facts)
    require(all(finite(n) for n in (yaw, eye_height, view_eye_height, motor_stance)) and 0 <= motor_stance <= 1,
            "invalid independent rigid walker root and stance inputs")
    stance = presenter_crouch if presenter_crouch > 0 else float32(motor_stance)
    drop = float32(stance * float32(float32(eye_height) - float32(view_eye_height))) if stance > 0 else 0.
    yaw = float32(float32(yaw) + float32(source.definition["visual"]["model_yaw_offset_deg"]))
    root = product(translate(*numbers(feet, 3, "raw rigid walker feet")), rotate("y", yaw))
    result = []
    for p in source.parts:
        delta, euler = frames.get(p.name, (ZERO, ZERO))
        base = p.center if p.pivot else (p.center[0], float32(p.center[1] - drop), p.center[2])
        position = tuple(float32(a + b) for a, b in zip(p.pivot or base, delta, strict=True))
        matrices = [root, translate(*position), *(rotate(axis, degrees) for axis, degrees in zip("xyz", euler, strict=True))]
        if p.pivot:
            matrices.append(translate(*(float32(a - b) for a, b in zip(p.center, p.pivot, strict=True))))
        result.append(product(*matrices, scale(*p.size)))
    return tuple(result), frames, presenter_crouch, drop, yaw


def raster_part(mvp, mesh):
    points = tuple((*transform(mvp, (*p, 1), 4), *uv, 0.) for p, uv in zip(POSITIONS, part_uv(mesh), strict=True))
    hits = {}
    for first in range(0, len(INDICES), 3):
        for tri in clip_triangle(tuple(points[i] for i in INDICES[first:first + 3])):
            require(all(row[3] > 0 for row in tri), "rigid walker clipped primitive lies on the camera plane")
            a, b, c = ((row[0] / row[3], row[1] / row[3]) for row in tri)
            cross = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
            if cross > 0:  # Ordinary GL_CCW / GL_BACK world textured parts.
                raster(tri, (0, 1, 2), *EXTENT, first // 3, hits)
    return hits


def select_torso(source, mvps):
    parts = [raster_part(mvp, p.mesh) for p, mvp in zip(source.parts, mvps, strict=True)]
    torso, *others = parts
    visible, samples = {}, {}
    for pixel, hit in torso.items():
        closest = min((part[pixel].depth for part in others if pixel in part), default=1.)
        if hit.margin < PROBE_MARGIN or hit.depth + DEPTH_TOLERANCE >= closest:
            continue
        sample = sample_atlas(hit, *source.atlases["body"])
        if sample is not None:
            visible[pixel] = hit
            samples[pixel] = sample
    counts = {"part_raster": {p.name: len(pixels) for p, pixels in zip(source.parts, parts, strict=True)},
              "strict_visible_torso_candidates": len(visible)}
    try:
        selected = three_spread(visible)
    except ValueError as error:
        raise ValueError(f"ordinary rigid walker source geometry lacks three torso probes: {counts}") from error
    return [(pixel, visible[pixel], *samples[pixel]) for pixel in selected], counts


def source_only(source, fixture_sha=None):
    saved_users = SAVED_INITIAL_WORLD.read_bytes()
    eye = json.loads(saved_users)["Username"]["position"]
    human_def = (ROOT / "models/creatures/human/creature.json").read_bytes()
    eye_height = json.loads(human_def)["eye_height"]
    feet = (eye[0], float32(eye[1] - float32(eye_height)), eye[2])
    base = tuple(math.floor(v + .5) - (i == 1) for i, v in enumerate(feet))
    walker_feet = (base[0], base[1] + .501, base[2] + 1.7)
    center = (walker_feet[0], walker_feet[1] + source.definition["bounds"]["rest"][1] * .5, walker_feet[2])
    look = tuple(a - b for a, b in zip(center, eye, strict=True))
    view, projection = camera_matrices(eye, look, (0, 1, 0), 90., .1, 512.)
    cases = []
    for state, phase, yaw, speed, look_weight, pitch in (("idle", .0, 0., 0., 0., 0.), ("walk", .62, 90., 1.4, 0., 0.),
                                                        ("run", 1.1, 180., 2.6, .25, -18.), ("fall", .9, 33., .3, 0., 0.)):
        facts = {"state": state, "anim_phase": phase, "horizontal_speed": speed, "look_at_weight": look_weight,
                 "body_pitch": pitch, "stance_blend": 0., "on_ground": state != "fall"}
        matrices, _, _, _, _ = source_models(source, facts, walker_feet, yaw, source.definition["eye_height"],
                                              source.definition["eye_height"], 0.)
        selected, counts = select_torso(source, [product(projection, view, m) for m in matrices])
        cases.append({"facts": facts, "source_yaw": yaw, "source_candidate_counts": counts,
                      "probes": [{"pixel_gl": px, "source_triangle": hit.primitive, "margin": hit.margin,
                                  "depth": hit.depth, "texel_xy": texel, "source_rgba": rgba}
                                 for px, hit, texel, rgba in selected]})
    return {"schema": "rigid-walker-source-feasibility.v1", "passed": True, "native_status": "UNTESTED",
            "fixture_sha256": fixture_sha, "walker_definition_sha256": DEFINITION_SHA, "walker_model_sha256": MODEL_SHA,
            "source_texture_hashes": TEXTURE_SHA, "original_saved_users_sha256": sha256(saved_users),
            "original_human_definition_sha256": sha256(human_def), "room_base": base, "nominal_feet": walker_feet,
            "source_meshes": {"box": mesh_hashes(BOX), "rigid_head": mesh_hashes(RIGID_HEAD)},
            "thresholds": {"margin": PROBE_MARGIN, "pixel_separation": PROBE_SEPARATION, "depth": DEPTH_TOLERANCE},
            "source_part_count": len(source.parts), "cases": cases}


def verify_pose(source, pose, camera):
    require(exact_fields(pose, {"creature_id": SPECIES, "definition_id": SPECIES, "backend": "rigid_voxels",
                               "texture_layout": "rigid_crop", "pose_archetype": ARCHETYPE, "presenter_ran": True,
                               "external_motion": False}), "rigid walker requires the ordinary authored presenter/backend")
    facts = pose["facts"]
    require(exact_fields(facts, {"archetype": ARCHETYPE, "mode": 0, "in_fluid": False})
            and finite(pose["delta"]) and pose["delta"] >= 0,
            "wrong raw ordinary quadruped facts or delta")
    animation = source_animation(source)
    for raw, key in (("walk_speed", "walk_speed"), ("leg_swing", "leg_swing_deg"), ("tail_swing", "tail_swing_deg"),
                     ("body_bob", "body_bob_blocks"), ("run_speed_multiplier", "run_speed_multiplier"),
                     ("fly_body_pitch", "fly_body_pitch_deg")):
        close(pose["config"][raw], animation[key], f"authored rigid walker {raw}")
    eye_height = source.definition["eye_height"]
    close(pose["eye_height"], eye_height, "authored rigid walker eye height")
    close(pose["def_yaw_offset"], source.definition["visual"]["model_yaw_offset_deg"], "authored rigid walker yaw offset")
    models, frames, presenter_crouch, drop, yaw = source_models(source, facts, pose["feet_position"], pose["actor_yaw"],
                                                               eye_height, pose["view_eye_height"], pose["stance_blend"])
    close(pose["body_yaw"], yaw, "rigid walker source body yaw")
    close(pose["presenter_crouch"], presenter_crouch, "rigid walker source presenter crouch")
    close(pose["crouch_drop"], drop, "rigid walker source upper drop")
    position, front, up = (numbers(camera[key], 3, f"rigid walker camera {key}") for key in ("position", "front", "world_up"))
    vector_close(up, (0, 1, 0), "rigid walker source world-up vector")
    for key, expected in (("fov_deg", 90.), ("near_plane", .1), ("far_plane", 512.), ("aspect_ratio", EXTENT[0] / EXTENT[1])):
        close(camera[key], expected, f"rigid walker ordinary perspective {key}")
    view, projection = camera_matrices(position, front, up, 90., .1, 512.)
    vp = product(projection, view)
    error = max(mat_close(camera["view"], view, "source rigid walker camera view"),
                mat_close(camera["projection"], projection, "source rigid walker camera projection"),
                mat_close(pose["view_projection"], vp, "submitted rigid walker camera VP"))
    return models, tuple(product(vp, m) for m in models), frames, error


def verify_light(light, pose, base):
    origin = light["body_origin"]
    size = numbers(pose["bounds_size"], 3, "actual rigid walker bounds")
    vector_close(origin, numbers(pose["feet_position"], 3, "actual rigid walker feet"), "rigid walker field and body origin")
    vector_close(light["body_size"], size, "rigid walker field and current bounds")
    center, solid, cell, sky, block = own_field_cell(origin, size, base)
    vector_close(light["body_center"], center, "source rigid walker field lookup center")
    packed = sky | (block << 4)
    require(exact_fields(light, {"sample_requests": 1, "rounded_cell_solid": solid, "cell": list(cell), "physical": True,
                                 "ready": True, "state": 2, "packed": packed})
            and all(type(v) is int for v in light["cell"])
            and all(int_in(light[key], 1, 2**64 - 1) for key in ("field_incarnation", "field_revision")),
            "current walker-own physical sample differs from the independently authored room field")
    pair = verify_easing(light, (sky / 15., block / 15.))
    environment = light["environment"]
    require(environment["distance_fog"] is False, "fixed directly observed rigid walker room requires disabled distance fog")
    field = {"cell": cell, "sky": sky, "block_light": block, "packed": packed,
             "incarnation": light["field_incarnation"], "revision": light["field_revision"], "eased": pair,
             "gain": creature_gain_from_pair(pair, environment), "rounded_cell_solid": solid}
    return pair, environment, field


def verify_cube_gpu(gpu, kind):
    require(exact_fields(gpu, {"supported": True, "readback": True, "buffer_state_restored": True, "mode": 4,
                               "index_type": 0x1405, "sampler_unit": 0, "vertex_buffer_bytes": 480,
                               "index_buffer_bytes": 144, "draw_framebuffer": 0, "viewport": [0, 0, *EXTENT]})
            and all(int_in(gpu[k], 1, 2**32 - 1) for k in ("vao", "ebo", "expected_program")),
            "actual rigid walker part lacks its bound 36-index ordinary GL issue")
    hashes = mesh_hashes(kind)
    require(exact_fields(gpu, {"cpu_hashes": hashes, "gpu_hashes": hashes})
            and all(type(x) is int for k in ("cpu_hashes", "gpu_hashes") for x in gpu[k]),
            "actual rigid walker part position/UV or index bytes differ from its authored mesh")
    attributes = gpu["attributes"]
    require(len(attributes) == 2, "missing rigid walker cube VAO attributes")
    buffer = attributes[0]["buffer"]
    require(int_in(buffer, 1, 2**32 - 1), "missing actual rigid walker cube VBO")
    for attr, size, offset in zip(attributes, (3, 2), (0, 12), strict=True):
        require(exact_fields(attr, {"buffer": buffer, "size": size, "type": 0x1406, "stride": 20, "offset": offset,
                                    "enabled": True, "normalized": False, "integer": False}),
                "actual rigid walker cube VAO storage/layout differs")
    require(int_in(gpu["before_array_buffer"], 0, 2**32 - 1)
            and exact_fields(gpu, {"after_array_buffer": gpu["before_array_buffer"]})
            and all(exact_fields(gpu["errors"][key], {"codes": [], "truncated": False})
                    for key in ("prior", "snapshot", "transfer", "restore")),
            "rigid walker actual cube readback or array buffer restoration differs")
    require(exact_fields(gpu, {"depth_test": True, "depth_write": True, "depth_func": 0x0201, "cull": True,
                               "cull_face_mode": CULL_BACK, "front_face": FRONT_FACE})
            and type(gpu["blend"]) is bool and gpu["color_write"] == [True] * 4
            and all(type(v) is bool for v in gpu["color_write"])
            and (not gpu["blend"] or exact_fields(gpu, {"blend_src_rgb": 0x0302, "blend_dst_rgb": 0x0303,
                                                       "blend_src_alpha": 0x0302, "blend_dst_alpha": 0x0303,
                                                       "blend_equation_rgb": 0x8006, "blend_equation_alpha": 0x8006})),
            "actual rigid walker part does not use the authored CCW/back and opaque D24/color state")
    return hashes


def verify_material(row, mvp, pair, environment):
    issue, texture, gpu = row["issue"], row["texture_profile"], row["gpu"]
    handle = issue["texture"]
    require(int_in(handle, 1, 2**32 - 1)
            and exact_fields(issue, {"submitted_texture": handle, "program": gpu["expected_program"],
                                      "uniforms_present": True, "issues": 1, "index_count": 36}),
            "actual rigid walker texture/program does not join its queued part")
    require(exact_fields(texture, {"width": 32, "height": 32, "color_bits": [8, 8, 8, 8],
                                   "red_type": 0x8C17, "min_filter": 0x2600, "mag_filter": 0x2600,
                                   "wrap_s": 0x812F, "wrap_t": 0x812F, "base_level": 0, "sampler_binding": 0,
                                   "active_unit": 0, "framebuffer_srgb": False, "observed": True})
            and type(texture["internal_format"]) is int and texture["internal_format"] in (0x1908, 0x8058)
            and int_in(texture["max_level"], 0, 2**31 - 1),
            "actual rigid walker atlas is not normalized RGBA8 nearest/clamp level zero")
    for key, value in {"lit_enabled": 1, "fog_factor": 0, "fog_enabled": 0,
                       "env_min_ambient": environment["min_ambient"], "env_day_factor": environment["day_night_factor"],
                       "env_night_factor": environment["moon_night_factor"], "env_sky_light_scale": sky_light_scale(environment)}.items():
        close(issue[key], value, f"actual rigid walker shader {key}")
    vector_close(row["stamped_light"], pair, "rigid walker queued part light stamp")
    vector_close(issue["light"], pair, "actual rigid walker shader light differs from independent easing")
    vector_close(issue["tint"], (1, 1, 1, 1), "ordinary walker part uses the unflashed source tint")
    vector_close(issue["fog_color"], (.7, .8, 1.), "disabled rigid walker fog must retain shader default")
    close(row["stamped_fog"], 0., "no-distance-fog rigid walker stamp")
    close(row["applied_hit_flash"], 0., "ordinary rigid walker hit flash")
    return handle, max(mat_close(issue[k], mvp, f"rigid walker {k}") for k in ("submitted_mvp", "bound_mvp"))


def verify_parts(audit, source, pose, pair, environment):
    models, mvps, frames, matrix_error = pose
    rows = audit["parts"]
    first, end = audit["actor_range"]
    flush_first = audit["flush_first"]
    require(int_in(first, 0, 2**31 - 1) and int_in(end, first + 10, first + 10)
            and int_in(flush_first, 0, 2**31 - 1) and len(rows) == len(source.parts) == 10,
            "selected rigid walker must admit one contiguous ten-part source range")
    texture_handles, mesh_owners, programs = {}, {}, set()
    for i, (row, part, model, mvp) in enumerate(zip(rows, source.parts, models, mvps, strict=True)):
        key = f"{SPECIES}/{part.material}"
        require(exact_fields(row, {"id": part.name, "source_index": i, "queue_index": first + i, "mesh_kind": part.mesh,
                                    "primary_texture_key": key, "base_texture_key": key, "texture_key": key,
                                    "has_part_pose": part.name in frames}),
                "rigid walker authored part/key/mesh does not join its original queue index")
        offset, euler = frames.get(part.name, (ZERO, ZERO))
        vector_close(row["pose_offset"], offset, "observed rigid walker part offset differs from raw presenter inputs")
        vector_close(row["pose_euler"], euler, "observed rigid walker part Euler differs from raw presenter inputs")
        matrix_error = max(matrix_error, mat_close(row["model"], model, f"rigid walker source model for {part.name}"))
        verify_cube_gpu(row["gpu"], part.mesh)
        handle, error = verify_material(row, mvp, pair, environment)
        matrix_error = max(matrix_error, error)
        require(texture_handles.setdefault(key, handle) == handle, "one rigid walker authored material has multiple live handlers")
        gpu = row["gpu"]
        owner = (gpu["vao"], gpu["attributes"][0]["buffer"], gpu["ebo"])
        require(mesh_owners.setdefault(part.mesh, owner) == owner, "rigid walker shared mesh owner changes within one frame")
        programs.add(row["issue"]["program"])
    require(len(set(texture_handles.values())) == len(texture_handles) == 6 and len(programs) == 1,
            "rigid walker six real material bindings or single world program differ")
    require(mesh_owners[BOX] != mesh_owners[RIGID_HEAD], "ordinary Box and RigidHead must have distinct live GL storage")
    # All these requests share the same kind. The actual queue sorts by
    # texture handle and retains authored admission order within a tie.
    for order, row in enumerate(sorted(rows, key=lambda row: row["issue"]["texture"])):
        require(exact_fields(row, {"flush_index": flush_first + order, "issue_order": order}),
                "rigid walker stable texture-order flush or issue order differs")
    return texture_handles, programs.pop(), matrix_error


def validate_depth(row, audit, stage, file):
    width, height = EXTENT
    verify_identity(row, audit, JOIN, "rigid walker depth stage")
    require(exact_fields(row, {"stage": stage, "file": file, "format": "f32-le-bottom-up", "float_bytes": 4,
                               "bytes": width * height * 4, "payload_capacity": width * height,
                               "viewport": [0, 0, width, height], "framebuffer": 0, "read_framebuffer": 0,
                               "depth_bits": 24, "component_type": 0x8C17, "samples": 0, "sample_buffers": 0,
                               "depth_test": True, "depth_write": True, "depth_func": 0x0201, "face_cull": True,
                               "cull_face_mode": CULL_BACK, "front_face": FRONT_FACE, "scissor": False, "stencil": False,
                               "depth_clamp": False, "polygon_offset": False, "context_core": True, "polygon_mode": 0x1B02,
                               "body_issues": 10 if stage == "after" else 0})
            and int_in(row["context_profile_mask"], 1, 2**31 - 1) and row["context_profile_mask"] & 1
            and row["depth_range"] == [0, 1] and row["clear_depth"] == 1,
            "rigid walker depth stage lacks its exact zero-to-ten single-sample D24 profile")
    require(all(exact_fields(row[k], {"codes": [], "truncated": False}) for k in ("prior_errors", "query_errors")),
            "rigid walker depth has incomplete or erroneous GL profile queries")
    transfer = row["readback_state"]
    require(exact_fields(transfer["before"], {"read_framebuffer": 0}), "rigid walker depth read framebuffer differs")
    verify_state(transfer, transfer["before"], [])


def load_observations(audit, folder, source, handles):
    stages = audit["stages"]
    require(len(stages) == 2, "rigid walker requires both actor-bracket depth stages")
    depth = []
    for row, (stage, file) in zip(stages, (("before", BEFORE_DEPTH), ("after", AFTER_DEPTH)), strict=True):
        validate_depth(row, audit, stage, file)
        data = (folder / file).read_bytes()
        require(len(data) == row["bytes"], "rigid walker depth payload extent differs")
        depth.append(data)
    width, height = EXTENT
    rgba = audit["rgba"]
    verify_identity(rgba, audit, JOIN, "rigid walker framebuffer color transfer")
    require(exact_fields(rgba, {"file": RGBA_FILE, "format": "rgba8-bottom-up", "width": width, "height": height,
                               "bytes": width * height * 4, "viewport": [0, 0, width, height], "framebuffer": 0,
                               "read_framebuffer": 0})
            and exact_fields(rgba["readback"]["before"], {"read_framebuffer": 0}),
            "wrong actual rigid walker pre-GUI framebuffer extent")
    verify_color_readback(rgba["readback"])
    color = (folder / RGBA_FILE).read_bytes()
    require(len(color) == rgba["bytes"], "rigid walker framebuffer bytes differ from the declared extent")
    readbacks = audit["texture_readbacks"]
    require(len(readbacks) == len(handles) == 6, "rigid walker must read all six actual bound textures")
    texture_hashes = {}
    for i, ((key, handle), row) in enumerate(zip(handles.items(), readbacks, strict=True)):
        verify_identity(row, audit, JOIN, "rigid walker full texture transfer")
        file = f"rigid-walker.texture-{i}.rgba8"
        require(exact_fields(row, {"file": file, "key": key, "texture": handle, "format": "rgba8", "width": 32,
                                   "height": 32, "bytes": 4096, "level": 0}),
                "rigid walker texture transfer does not join an actual authored binding")
        verify_color_readback(row["readback"])
        data = (folder / file).read_bytes()
        require(data == source.atlases[key.split("/")[-1]][2],
                f"actual bound rigid walker texture bytes differ from authored {key}")
        texture_hashes[file] = sha256(data)
    return depth, color, texture_hashes


def verify_pixel(pixel, depth, rgba, expected_depth, expected_color):
    x, y = pixel
    at = (y * EXTENT[0] + x) * 4
    before, after = (struct.unpack_from("<f", data, at)[0] for data in depth)
    require(expected_depth + DEPTH_TOLERANCE < before <= 1 and 0 <= after <= 1
            and abs(after - expected_depth) <= DEPTH_TOLERANCE,
            f"preselected rigid walker torso pixel {pixel} lacks unobstructed D24 before/after proof")
    actual = list(rgba[at:at + 4])
    require(len(actual) == 4 and actual[3] == expected_color[3] == 255
            and max(abs(a - b) for a, b in zip(actual[:3], expected_color[:3], strict=True)) <= RGB_TOLERANCE,
            f"visible rigid walker torso RGBA differs at pixel {pixel}: expected {expected_color}, got {actual}")
    return {"before": before, "after": after, "expected_torso": expected_depth}, actual


def verify_capture(report_path, fixture_path):
    raw = report_path.read_bytes()
    report = json.loads(raw)
    fixture, fixture_sha, request, source = fixture_sources(fixture_path)
    for name, digest in SHADERS.items():
        read_pinned(ROOT / "shaders" / name, digest)
        read_pinned(ROOT / "bin/shaders" / name, digest)
    require(report["passed"] is True and report["request"] == request and len(report["frames"]) == 1,
            "wrong native ordinary rigid walker report")
    frame, = report["frames"]
    audit = frame["rigid_walker"]
    require(exact_fields(frame, {"id": SPECIES, "subject": "creature", "stage": "static",
                                 "file": f"{SPECIES}.png", "creature_present": True})
            and all(int_in(audit[key], 1, 2**64 - 1) for key in JOIN)
            and int_in(frame["creature_id"], audit["actor_id"], audit["actor_id"])
            and int_in(audit["controlled_actor_id"], 1, 2**64 - 1) and audit["controlled_actor_id"] != audit["actor_id"],
            "wrong ordinary world rigid walker capture identity")
    verify_identity(frame, audit, JOIN[1:], "rigid walker outer frame")
    require(exact_fields(audit, {"local_light": True, "queue_keys_qualified": True, "pose_updates": 1,
                                 "admissions": 10, "stamps": 10, "issues": 10, "refusal": None})
            and int_in(audit["cache_frame"], 1, 2**64 - 1),
            "ordinary rigid walker lacks exactly one pose and ten queued/stamped/issued source parts")
    initial = audit["initial_actor_positions"]
    require(initial == report["initial_positions"], "rigid walker initial actor position receipt is stale")
    base = [math.floor(v + .5) - (i == 1) for i, v in enumerate(numbers(initial["body_origin"], 3, "initial actor body origin"))]
    require(exact_fields(audit, {"room_base": base}) and all(type(v) is int for v in audit["room_base"]),
            "native room origin differs from independently rounded initial actor origin")
    pose = verify_pose(source, audit["pose"], audit["camera"])
    pair, environment, field = verify_light(audit["light"], audit["pose"], base)
    close(audit["hit_flash"], 0., "ordinary selected rigid walker hit flash")
    handles, program, matrix_error = verify_parts(audit, source, pose, pair, environment)
    selected, counts = select_torso(source, pose[1])
    expectations = [reference_rgba(texel, field["gain"]) for _, _, _, texel in selected]

    # Camera and source facts determine the complete torso probe set and
    # expected source colors before opening any of the measured payloads.
    depth, rgba, textures = load_observations(audit, report_path.parent, source, handles)
    probes = []
    for (pixel, hit, at, authored), expected in zip(selected, expectations, strict=True):
        proof, observed = verify_pixel(pixel, depth, rgba, hit.depth, expected)
        probes.append({"pixel_gl": pixel, "source_triangle": hit.primitive, "margin": hit.margin, "texel_xy": at,
                       "source_rgba": authored, "expected_rgba": expected, "observed_rgba": observed, "depth": proof})
    return {"schema": SCHEMA, "passed": True, "identity": {key: audit[key] for key in JOIN}, "room_base": base,
            "field": field, "source_pose": {"state": audit["pose"]["facts"]["state"],
                                            "anim_phase": audit["pose"]["facts"]["anim_phase"], "body_yaw": audit["pose"]["body_yaw"],
                                            "upper_drop": audit["pose"]["crouch_drop"]},
            "actual_issue": {"world_program": program, "part_count": 10, "total_indices": 360, "material_handles": handles,
                             "mesh_hashes": {"box": mesh_hashes(BOX), "rigid_head": mesh_hashes(RIGID_HEAD)}},
            "source_candidate_counts": counts, "maximum_matrix_error": matrix_error, "probes": probes,
            "thresholds": {"matrix": FP_MVP_TOLERANCE, "depth": DEPTH_TOLERANCE, "rgb": RGB_TOLERANCE,
                           "margin": PROBE_MARGIN, "separation_pixels": PROBE_SEPARATION},
            "inputs": {"report_sha256": sha256(raw), "fixture_sha256": fixture_sha, "room_source_proof_sha256": fixture["room_source_proof_sha256"],
                       "depth_sha256": [sha256(x) for x in depth], "rgba_sha256": sha256(rgba), "texture_sha256": textures,
                       "definition_sha256": DEFINITION_SHA, "model_sha256": MODEL_SHA,
                       "source_texture_sha256": TEXTURE_SHA, "shader_sha256": SHADERS}}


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
            _, digest, _, source = fixture_sources(args.fixture)
            result = source_only(source, digest)
        else:
            result = verify_capture(args.report, args.fixture)
    except (KeyError, TypeError, ValueError, OSError, OverflowError, IndexError) as error:
        result = {"schema": "rigid-walker-source-feasibility.v1" if args.source_only else SCHEMA,
                  "passed": False, "failure": str(error)}
    with args.output.open("x", encoding="utf-8", newline="\n") as handle:
        json.dump(result, handle, indent=2)
        handle.write("\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
