"""Isolated flooded-cave captures for fixed wet and air-pocket RGB controls."""
from dataclasses import dataclass
import json
import math
from pathlib import Path

from engine_air_pocket import BOX as POCKET_BOX, START as POCKET_START
from engine_air_pocket import prepare as prepare_pocket
from engine_build_provenance import file_hash
from engine_rgb_reference import constant_png
from engine_smoke_fixtures import prepare_negative_cave
from engine_optics_layers import (
    FACES, PRIMARY, YAW,
    config_payload as base_config_payload,
    regional_clear_day, saved_voxels,
)
from engine_wet_rgb_reference import (
    CASES, FLOOR_RGB, HANDOFF_CASE, STONE_ID, WATER_END, WATER_RGB, WATER_START,
    predict,
)


SCENE = "fixed-wet-near-negative-cave"
CASE = "wet_near"
HANDOFF_SCENE = "fixed-wet-handoff-negative-cave"
POCKET_SCENE = "fixed-air-pocket-rgb-negative-cave"
WATER_ID = 575
FLOOR_RGBA = [*FLOOR_RGB, 255]
WATER_RENDER = dict(fog_start=WATER_START, fog_end=WATER_END,
                    fog_color=[channel / 255 for channel in WATER_RGB])


@dataclass(frozen=True)
class WetCaveFixture:
    scene: str
    case: str
    slug: str
    scope: str
    floor: tuple[int, int, int]
    support: tuple[int, int, int] | None = None

    @property
    def label(self):
        return self.slug.replace("_", "-")

    @property
    def pitch(self):
        return math.degrees(math.asin(CASES[self.case].direction[1]))


NEAR = WetCaveFixture(SCENE, CASE, "wet_near",
                      "Near submerged opaque floor, per-column fog and normal-color framebuffer",
                      (21, -44, 51))
HANDOFF = WetCaveFixture(HANDOFF_SCENE, HANDOFF_CASE, "wet_handoff",
                         "Submerged opaque floor with active native atmospheric handoff",
                         (4, -61, 51), (22, -44, 51))
POCKET = WetCaveFixture(POCKET_SCENE, "air_pocket", "air_pocket_rgb",
                        "Dry eye and opaque RGB inside the retained wet-surrounded air pocket",
                        (21, -44, 51))
FAR = WetCaveFixture("fixed-wet-far-negative-cave", "wet_far", "wet_far",
                     "Original eight-block submerged ray", (17, -44, 51))
PROFILES = {profile.scene: profile for profile in (NEAR, HANDOFF, POCKET, FAR)}


def _write_json(path, data):
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


def _pack_name(world, profile):
    return "EngineSmoke_" + profile.slug + "_" + world.name.removeprefix("EngineSmoke_")


def config_payload(payload: bytes, *, handoff=False) -> bytes:
    config = json.loads(base_config_payload(payload, distance_fog=True))
    config["render"].update(distance_fog_horizontal=False, distance_fog_start_ratio=.5,
                            distance_fog_density=1.0, fog_pull_in_enabled=False)
    if handoff:
        start, end = CASES[HANDOFF_CASE].air_range
        # A 4-chunk render ring spans 64 blocks. Keep the shown radial
        # profile fixed by configuring its end margin and start ratio.
        config["render_distance_chunks"] = 4
        config["render"].update(distance_fog_start_ratio=start / end,
                                distance_fog_end_margin_blocks=64 - int(end),
                                altitude_adaptive_fog=False, adaptive_render_distance=False)
    return (json.dumps(config, indent=2) + "\n").encode("utf-8")


def _verify_span(world, profile):
    case = CASES[profile.case]
    x0, floor_y, z = profile.floor
    eye_x = int(case.eye_x)
    ceiling_y = math.floor(case.water_top_y + 1)
    coords = ((cx, cy, z // 16) for cx in range(x0 // 16, eye_x // 16 + 1)
              for cy in range(floor_y // 16, ceiling_y // 16 + 1))
    paths = {coord: world / "chunks" / ("_".join(map(str, coord)) + ".json") for coord in coords}
    frames = {coord: json.loads(path.read_text(encoding="utf-8")) for coord, path in paths.items()}
    cells = saved_voxels(frames)
    if case.pocket:
        (left, right), (bottom, top), (front, back) = POCKET_BOX
        for x in range(left - 1, right + 2):
            for y in range(bottom, top + 2):
                for z_pos in range(front - 1, back + 2):
                    inside = left <= x <= right and y <= top and front <= z_pos <= back
                    if cells.get((x, y, z_pos)) != (None if inside else "water"):
                        raise ValueError("air pocket or its saved wet shell changed")
        # The native bot queries these two wet cells around the preserved eye.
        for position in ((22, -37, 51), (26, -42, 51)):
            if cells.get(position) != "water":
                raise ValueError("side or overhead native water witness is absent")
    for x in range(x0, eye_x + 1):
        for y in range(floor_y, ceiling_y + 1):
            expected = "stone" if y in (floor_y, ceiling_y) or (x, y, z) == profile.support else "water"
            if case.pocket and POCKET_BOX[1][0] <= y <= POCKET_BOX[1][1]:
                expected = None
            if cells.get((x, y, z)) != expected:
                raise ValueError("fixed ray requires the authored submerged span")
    floor_crossing_x = case.eye_x + case.direction[0] * predict(case)["distance"]
    if math.floor(floor_crossing_x + .5) != x0:
        raise ValueError("fixed ray reaches a different floor cell")
    if profile.support:
        x, y, _ = profile.support
        t = (y + .5 - case.eye_y) / case.direction[1]
        if case.eye_x + t * case.direction[0] >= x - .5:
            raise ValueError("standing support occludes the handoff ray")
    return {path.name: file_hash(path) for path in paths.values()}


def prepare(world: Path, minimum_chunks: int, *, handoff=False, air_pocket=False, far=False) -> dict:
    world = world.resolve()
    if sum((handoff, air_pocket, far)) > 1:
        raise ValueError("choose one authored wet path")
    profile = POCKET if air_pocket else HANDOFF if handoff else FAR if far else NEAR
    case = CASES[profile.case]
    scene = (prepare_pocket(world, minimum_chunks) if air_pocket else
             prepare_negative_cave(world, minimum_chunks, flooded=True, wide=handoff))
    if profile.support:
        x, y, z = profile.support
        path = world / "chunks" / f"{x // 16}_{y // 16}_{z // 16}.json"
        frame = json.loads(path.read_text(encoding="utf-8"))
        matches = [v for v in frame["voxels"] if (v["lx"], v["ly"], v["lz"]) == (x%16, y%16, z%16)]
        if len(matches) != 1 or matches[0]["type"] != "water":
            raise ValueError("standing support must replace a single saved wet cell")
        matches[0]["type"] = "stone"
        _write_json(path, frame)
        scene["starting_eye"] = list(case.camera)
    if far:
        scene["starting_eye"] = list(case.camera)
    if math.dist(scene["starting_eye"], case.camera) > .025:
        raise ValueError("flooded cave eye differs from the authored ray")
    frame_hashes = _verify_span(world, profile)
    pack = _pack_name(world, profile)
    texture = profile.slug + "_floor"
    packs = world.parent.parent / "resource_packs"
    overlay = packs / pack
    (overlay / "blocks").mkdir(parents=True)
    (overlay / "textures/blocks").mkdir(parents=True)
    title = {FAR.scene: "Original wet far reference", SCENE: "Fixed near underwater reference", HANDOFF_SCENE: "Fixed submerged fog handoff reference",
             POCKET_SCENE: "Fixed air-pocket RGB reference"}
    _write_json(overlay / "pack.json", dict(id=pack, name=title[profile.scene],
                 version=1, pack_format=1, resolution=16, worldgen_role="secondary",
                 merge_mode="override", priority=50))
    source_hashes = {}
    for name, identifier in (("stone", STONE_ID), ("water", WATER_ID)):
        path = packs / PRIMARY / "blocks" / (name + ".json")
        block = json.loads(path.read_text(encoding="utf-8"))
        if block.get("name") != name or block.get("id") != identifier:
            raise ValueError("unexpected primary stone or water identity")
        source_hashes[path.name] = file_hash(path)
        render = block.setdefault("render", {})
        if name == "water":
            if block.get("physics", {}).get("preset") != "water" or render.get("style") != "fluid":
                raise ValueError("expected the native water physics and rendering preset")
            render.update(WATER_RENDER)
        else:
            render.update(style="cube", transparent=False, texture_variation=0)
            block.setdefault("lighting", {})["emission"] = 0
            block.pop("animation", None)
            block["textures"] = [texture] * 6
        _write_json(overlay / "blocks" / path.name, block)
    _write_json(overlay / "texture_overrides.json", {"stone": [dict(stem=texture, faces=list(FACES))]})
    (overlay / "textures/blocks" / (texture + ".png")).write_bytes(constant_png(FLOOR_RGBA))

    metadata_path = world / "world_data.json"
    metadata = regional_clear_day(metadata_path.read_bytes())
    selection = metadata["resource_packs"]
    if selection.get("primary") != [PRIMARY] or selection.get("secondary", []):
        raise ValueError("wet reference requires only the original primary pack")
    selection["secondary"] = [pack]
    metadata["procedural"]["fill_water"] = False
    _write_json(metadata_path, metadata)
    users_path = world / "users.json"
    users = json.loads(users_path.read_text(encoding="utf-8"))
    user = users["Username"]
    user.update(yaw=YAW, pitch=profile.pitch)
    if profile.support or far:
        user["position"] = scene["starting_eye"]
        creatures_path = world / "creatures.json"
        if creatures_path.is_file():
            creatures = json.loads(creatures_path.read_text(encoding="utf-8"))
            for creature in creatures.get("creatures", []):
                if creature.get("id") == user.get("player_creature_id"):
                    x, y, z = case.camera
                    creature["body_origin"] = [x, y-1.62, z]
            _write_json(creatures_path, creatures)
    _write_json(users_path, users)

    scene.update(name=profile.scene, route_yaw=YAW)
    scene[profile.slug + "_reference"] = dict(
        schema=f"engine-{profile.label}-fixture.v1", world_path=str(world), pack=pack,
        frame_sha256=frame_hashes, source_material_sha256=source_hashes,
        files_sha256={p.relative_to(overlay).as_posix(): file_hash(p)
                      for p in overlay.rglob("*") if p.is_file()})
    return scene
