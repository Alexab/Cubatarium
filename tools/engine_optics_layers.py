"""Authored native fixture preparation for the fixed transparency ray."""
from __future__ import annotations

import hashlib
import json
import math
from pathlib import Path

from engine_rgb_reference import constant_png
from engine_smoke_fixtures import prepare_negative_cave
from engine_wet_rgb_reference import CASES, DIRECTION, FLOOR_RGB, predict
from flight_sim_fixed_day import fixed_day_payload


SCENE = "fixed-transparency-negative-cave"
CASE = "transparent_layers"
YAW = 180.0
PITCH = math.degrees(math.asin(DIRECTION[1]))
SCHEMA = "engine-transparency-fixture.v1"
PRIMARY = "cubatarium_worldgen_cc0"
FACES = ("front", "right", "back", "left", "top", "bottom")
FLOOR_ID, LAYER_ID = 560, 376
# Separate the foreground and far layers into distinct native sort batches.
CELLS = ((17, -39, 51), (13, -43, 51), (12, -45, 51))
SUPPORT = (18, -39, 51)
HIDDEN_FACE_AIR = (12, -44, 51)
FRAME_COORDS = ((0, -3, 3), (1, -3, 3))
PROFILE_KEYS = ("backend_lighting_mode", "backend_mesher", "backend_store")



def _json(path: Path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def _sha(path: Path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def regional_clear_day(payload: bytes) -> dict:
    metadata = json.loads(fixed_day_payload(payload, .25))
    environment = metadata["environment"]
    environment.pop("celestial", None)
    environment.pop("celestial_bodies", None)
    # Manual clear weather attenuates the sky after startup. Regional weather
    # honors the zero-cloud override and a zero precipitation fraction.
    environment["weather_auto"].update(auto_enabled=True, auto_change=True,
                                       auto_manual_override=False, dry_fraction=1.0,
                                       precip_fraction=0.0)
    return metadata


def _palette():
    near, _, far = CASES[CASE].layers
    return dict(floor=(*FLOOR_RGB, 255), clear=(0, 0, 0, 0), near=near.rgba, far=far.rgba)


def _face_stems(pack: str):
    return {
        "stone": [pack + "/transparency_floor"] * 6,
        "glowstone": [pack + "/transparency_" + face
                      for face in ("clear", "far", "clear", "clear", "near", "clear")],
    }


def _frame_path(world, coord):
    return world / "chunks" / ("_".join(map(str, coord)) + ".json")


def saved_voxels(frames):
    values = {}
    for chunk, frame in frames.items():
        if tuple(frame[key] for key in ("cx", "cy", "cz")) != chunk:
            raise ValueError("optical fixture section identity changed")
        origin = tuple(16 * n for n in chunk)
        for item in frame["voxels"]:
            local = [item[key] for key in ("lx", "ly", "lz")]
            if not all(type(n) is int and 0 <= n < 16 for n in local):
                raise ValueError("optical fixture contains a malformed voxel coordinate")
            coord = tuple(a + b for a, b in zip(origin, local))
            if coord in values:
                raise ValueError("optical fixture contains overlapping voxel writes")
            values[coord] = item["type"]
    return values


def _prove_ray(frames):
    """Traverse the saved grid along the authored ray, independently of drawing."""
    values = saved_voxels(frames)
    case = CASES[CASE]
    if any(values.get(coord) != "glowstone" for coord in CELLS):
        raise ValueError("saved transparent fixture cells do not match")
    if values.get(SUPPORT) != "stone" or case.eye_y != SUPPORT[1] + .5 + 1.62:
        raise ValueError("saved camera has no authored standing support")
    if HIDDEN_FACE_AIR in values:
        raise ValueError("the hidden layer's upward face must border air")
    x, y, z = (math.floor(n + .5) for n in case.camera)
    steps = [((case.camera[i] - (cell - .5)) / abs(DIRECTION[i]))
             for i, cell in enumerate((x, y))]
    crossings = []
    opaque_seen = False
    for _ in range(24):
        axis = 0 if steps[0] < steps[1] else 1
        distance = steps[axis]
        steps[axis] += 1 / abs(DIRECTION[axis])
        x -= axis == 0
        y -= axis == 1
        if (x // 16, y // 16, z // 16) not in frames:
            break
        block = values.get((x, y, z))
        if block is not None and (block != "stone" or not opaque_seen):
            crossings.append(dict(cell=[x, y, z], block=block,
                                  face=1 if axis == 0 else 4, distance=distance))
        opaque_seen |= block == "stone"
        if (x, y, z) == CELLS[2]:
            break
    expected = [(CELLS[0], "glowstone", 4), (CELLS[1], "glowstone", 1),
                ((13, -44, 51), "stone", 4), (CELLS[2], "glowstone", 4)]
    if [(tuple(hit["cell"]), hit["block"], hit["face"]) for hit in crossings] != expected:
        raise ValueError("saved run has unexpected transparent or opaque ray crossings")
    if not math.isclose(crossings[2]["distance"], predict(case)["distance"], abs_tol=1e-6):
        raise ValueError("authored opaque floor moved")
    return crossings


def prepare(world: Path, minimum_chunks: int) -> dict:
    """Build the fixture only in the existing runner's isolated world copy."""
    world = world.resolve()
    if world.parent.name != "worlds" or not world.name.startswith("EngineSmoke_"):
        raise ValueError("transparency requires an isolated EngineSmoke_ world")
    scene = prepare_negative_cave(world, minimum_chunks)
    paths = {coord: _frame_path(world, coord) for coord in FRAME_COORDS}
    frames = {coord: json.loads(path.read_text(encoding="utf-8")) for coord, path in paths.items()}
    occupancy = saved_voxels(frames)
    if ([occupancy.get(cell) for cell in (*CELLS, SUPPORT, HIDDEN_FACE_AIR)] !=
            [None, None, "stone", None, "stone"]):
        raise ValueError("dry cave base geometry changed under the fixture")
    replaced = {tuple(n % 16 for n in cell) for cell in (CELLS[2], HIDDEN_FACE_AIR)}
    far_frame = frames[FRAME_COORDS[0]]
    far_frame["voxels"] = [item for item in far_frame["voxels"]
                           if (item["lx"], item["ly"], item["lz"]) not in replaced]
    added = dict.fromkeys(CELLS, "glowstone")
    added[SUPPORT] = "stone"
    for (x, y, z), material in added.items():
        frames[x // 16, y // 16, z // 16]["voxels"].append(
            dict(lx=x % 16, ly=y % 16, lz=z % 16, type=material))
    crossings = _prove_ray(frames)
    for coord, path in paths.items():
        _json(path, frames[coord])

    packs = world.parent.parent / "resource_packs"
    pack = "EngineSmoke_transparency_" + world.name.removeprefix("EngineSmoke_")
    overlay = packs / pack
    (overlay / "blocks").mkdir(parents=True, exist_ok=False)
    (overlay / "textures/blocks").mkdir(parents=True)
    _json(overlay / "pack.json", dict(id=pack, name="Fixed transparency reference", version=1,
          pack_format=1, resolution=16, worldgen_role="secondary", merge_mode="override", priority=50))
    stems = _face_stems(pack)
    for name, color in _palette().items():
        (overlay / "textures/blocks" / ("transparency_" + name + ".png")).write_bytes(constant_png(color))
    overrides = {}
    source_hashes = {}
    for name, block_id in (("stone", FLOOR_ID), ("glowstone", LAYER_ID)):
        source = packs / PRIMARY / "blocks" / (name + ".json")
        definition = json.loads(source.read_text(encoding="utf-8"))
        if definition.get("name") != name or definition.get("id") != block_id:
            raise ValueError("unexpected primary pack material identity")
        source_hashes[str(source)] = _sha(source)
        definition.setdefault("render", {}).update(style="cube", transparent=name == "glowstone",
                                                   texture_variation=0, double_sided=False)
        definition.setdefault("lighting", {})["emission"] = 0
        definition.pop("animation", None)
        definition["textures"] = [stem.rsplit("/", 1)[1] for stem in stems[name]]
        _json(overlay / "blocks" / (name + ".json"), definition)
        overrides[name] = [dict(stem=stem, faces=[face])
                           for face, stem in zip(FACES, definition["textures"])]
    _json(overlay / "texture_overrides.json", overrides)

    metadata_path = world / "world_data.json"
    metadata = regional_clear_day(metadata_path.read_bytes())
    selection = metadata["resource_packs"]
    if selection.get("primary") != [PRIMARY] or selection.get("secondary", []):
        raise ValueError("transparency fixture requires only the original primary pack")
    selection["secondary"] = [pack]
    metadata["procedural"]["fill_water"] = False
    _json(metadata_path, metadata)
    users_path = world / "users.json"
    users = json.loads(users_path.read_text(encoding="utf-8"))
    user = users["Username"]
    user.update(position=CASES[CASE].camera, yaw=YAW, pitch=PITCH)
    _json(users_path, users)
    creatures_path = world / "creatures.json"
    if creatures_path.is_file():
        creatures = json.loads(creatures_path.read_text(encoding="utf-8"))
        for creature in creatures.get("creatures", []):
            if creature.get("id") == user.get("player_creature_id"):
                creature["body_origin"] = [SUPPORT[0], SUPPORT[1] + .5, SUPPORT[2]]
        _json(creatures_path, creatures)
    scene.update(name=SCENE, starting_eye=list(CASES[CASE].camera), route_yaw=YAW,
                 transparency_reference=dict(schema=SCHEMA, pack=pack, world_path=str(world),
                     frame_sha256={path.name: _sha(path) for path in paths.values()},
                     ray_crossings=crossings,
                     pack_sha256={p.relative_to(overlay).as_posix(): _sha(p)
                                  for p in overlay.rglob("*") if p.is_file()},
                     primary_material_sha256=source_hashes))
    return scene


def config_payload(payload: bytes, *, distance_fog: bool = False) -> bytes:
    config = json.loads(payload)
    render = config["render"]
    if render.get("lighting_mode") != "full":
        raise ValueError("fixed optics requires Full lighting")
    render["distance_fog"] = distance_fog
    config.setdefault("physics", {})["enable_fluids"] = False
    return (json.dumps(config, indent=2) + "\n").encode("utf-8")
