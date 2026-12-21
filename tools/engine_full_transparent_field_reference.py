"""Verify the fixed dry cave's Full-light transparent layers from authored data."""

import argparse
from collections import Counter, defaultdict, deque
from dataclasses import dataclass
import hashlib
import json
import math
from pathlib import Path

from engine_legacy_fp_reference import decode_png_rgba, finite, int_in, require
from engine_legacy_held_carrier_reference import creature_gain_from_pair
from engine_modern_fp_tool_reference import cross, dot, transform


SCENE = "fixed-transparency-negative-cave"
CASE = "transparent_layers"
RESULT_SCHEMA = "engine-full-transparent-field-reference.v1"
WITNESS_SCHEMA = "full-transparent-field.v1"
WITNESS_MARKER = "[FullTransparentField] "
DRAW_MARKER = "[FullTransparentFieldDraw] "
MATERIAL_MARKER = "[RgbReferenceMaterial] "
CAMERA = (18., -36.88, 51.)
RAY = (-.6, -.8, 0.)
CAMERA_TOLERANCE = .025
RAY_TOLERANCE = .005
GEOMETRY_TOLERANCE = .01
WINDOW_TOLERANCE = .01
DEPTH_TOLERANCE = .00002
OPAQUE_GUARD_BIAS = .001  # blocks along the camera axis
RGB_TOLERANCE = 2.
PASS_DRAW_CAP = 32
MINIMUM_FRAMES = 3
FLOOR = 560
LAYER = 376
SHELL_ALPHA = .42
PALETTE = {"floor": (180, 96, 48, 255), "clear": (0, 0, 0, 0),
           "near": (232, 24, 96, 64), "far": (16, 144, 240, 128)}
LAYER_FACES = ("clear", "far", "clear", "clear", "near", "clear")
VIEWPORT = [0, 0, 1280, 720]
PIXEL = [640, 360]
# These values are pinned by the saved clear regional no-fog fixture and
# the source environment .12 default, before any framebuffer is opened.
ENVIRONMENT = {"min_ambient": .12, "day_night_factor": 1., "moon_night_factor": 0.,
               "weather_sky_attenuation": 1., "precipitation_intensity": 0.}
ENVIRONMENT_TOLERANCE = .001
STRAIGHT_ALPHA_BLEND = {"blend_src_rgb": 0x0302, "blend_dst_rgb": 0x0303,
                        "blend_src_alpha": 0x0302, "blend_dst_alpha": 0x0303,
                        "blend_equation_rgb": 0x8006, "blend_equation_alpha": 0x8006}
CARDINAL = ((1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, -1, 0), (0, 0, 1), (0, 0, -1))
# Full flood propagates each nonzero level by at least one unit per edge.
MAXIMUM_POSITIVE_LIGHT_STEPS = 14


@dataclass(frozen=True)
class Surface:
    block_id: int
    material: str
    cell: tuple
    face: int
    source_texture: str

    @property
    def sample_cell(self):
        axis = 0 if self.face == 1 else 1
        return tuple(v + (i == axis) for i, v in enumerate(self.cell))


SURFACES = {
    "near": Surface(LAYER, "glowstone", (17, -39, 51), 4, "near"),
    "far": Surface(LAYER, "glowstone", (13, -43, 51), 1, "far"),
    "opaque": Surface(FLOOR, "stone", (13, -44, 51), 4, "floor"),
    "hidden": Surface(LAYER, "glowstone", (12, -45, 51), 4, "near"),
}


def fingerprint(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def source_document(root, row):
    path = root / row["path"]
    require(path.is_file() and path.stat().st_size == row["size_bytes"]
            and fingerprint(path) == row["sha256"], f"source bytes changed: {path.name}")
    return path


def integer_vector(value, width):
    return isinstance(value, list) and len(value) == width and all(type(item) is int for item in value)


def vector(value, width, description):
    require(isinstance(value, (tuple, list)) and len(value) == width and all(map(finite, value)), description)
    return value


def classify(values, expected):
    return all(type(values[key]) is type(value) and values[key] == value for key, value in expected.items())


def saved_sections(paths):
    occupancy, sections = {}, set()
    for path in paths:
        frame = json.loads(path.read_bytes())
        coord = tuple(frame[name] for name in ("cx", "cy", "cz"))
        require(all(type(n) is int for n in coord) and coord not in sections
                and path.name == "_".join(map(str, coord)) + ".json"
                and frame["format_version"] == 4, "invalid or duplicate authored cave section")
        sections.add(coord)
        for row in frame["voxels"]:
            local = tuple(row[name] for name in ("lx", "ly", "lz"))
            require(all(int_in(n, 0, 15) for n in local), "authored cave voxel outside its section")
            cell = tuple(16 * origin + offset for origin, offset in zip(coord, local, strict=True))
            require(cell not in occupancy and isinstance(row["type"], str), "invalid authored cave voxel")
            occupancy[cell] = row["type"]

    def at(cell):
        if tuple(n // 16 for n in cell) not in sections:
            raise ValueError(f"unknown authored cave cell {cell}")
        return occupancy.get(cell, "air")

    return at


def prove_dark_cell(at, sample, roof_y):
    """Prove no possible level 1+ source reaches a known fixed sample."""
    queue = deque([(sample, 0)])
    seen = {sample}
    closed_columns = set()
    while queue:
        cell, steps = queue.popleft()
        x, y, z = cell
        block = at(cell)
        require(block in ("air", "glowstone", "stone"), f"unregistered voxel light properties at {cell}: {block}")
        if block == "stone":
            # Both admitted material definitions have zero emission. A
            # blocked path can carry neither flood light nor a local source.
            continue
        require(y < roof_y, f"authored transmissive cell can reach sky at {cell}")
        if (x, z) not in closed_columns:
            require(at((x, roof_y, z)) == "stone", f"missing authored opaque roof at {(x, roof_y, z)}")
            closed_columns.add((x, z))
        if steps == MAXIMUM_POSITIVE_LIGHT_STEPS:
            continue
        for delta in CARDINAL:
            neighbor = tuple(a + b for a, b in zip(cell, delta, strict=True))
            if neighbor not in seen:
                seen.add(neighbor)
                queue.append((neighbor, steps + 1))
    return {"sample_cell": sample, "packed": 0, "sky": 0, "block": 0,
            "known_cells": len(seen), "roof_columns": len(closed_columns)}


def source_palette(pack_root):
    for stem, rgba in PALETTE.items():
        width, height, encoded = decode_png_rgba((pack_root / f"textures/blocks/transparency_{stem}.png").read_bytes())
        require(width == height == 16 and encoded == bytes(rgba) * (width * height),
                f"wrong constant authored transparency tile {stem}")
    for kind, identifier, stems in (("stone", FLOOR, ("floor",) * 6), ("glowstone", LAYER, LAYER_FACES)):
        definition = json.loads((pack_root / f"blocks/{kind}.json").read_bytes())
        require(definition["id"] == identifier and definition["name"] == kind
                and definition["lighting"]["emission"] == 0 and "animation" not in definition
                and classify(definition["render"], {"style": "cube", "transparent": kind == "glowstone",
                                                     "texture_variation": 0, "double_sided": False})
                and definition["textures"] == [f"transparency_{stem}" for stem in stems],
                f"unexpected authored material/light properties of {kind}")
    overrides = json.loads((pack_root / "texture_overrides.json").read_bytes())
    faces = ("front", "right", "back", "left", "top", "bottom")
    expected = {name: [{"stem": f"transparency_{stem}", "faces": [face]}
                       for face, stem in zip(faces, stems, strict=True)]
                for name, stems in (("stone", ("floor",) * 6), ("glowstone", LAYER_FACES))}
    require(overrides == expected, "wrong authored per-face transparency overrides")
    return expected


def source_over(destination, foreground, alpha):
    return tuple((1 - alpha) * old + alpha * src for old, src in zip(destination, foreground, strict=True))


def color_reference(field_proof):
    # Same continuous GLSL light equation as the independent creature-light
    # reducer. It operates in normalized linear bytes here; no AO term,
    # material variation, weather, fluid modulation, sRGB encoding or fog.
    light = {role: creature_gain_from_pair((row["sky"] / 15., row["block"] / 15.), ENVIRONMENT)
             for role, row in field_proof.items()}
    colors = {role: tuple(value * light[role] for value in PALETTE[surface.source_texture][:3])
              for role, surface in SURFACES.items()}
    alpha = {role: PALETTE[surface.source_texture][3] / 255. for role, surface in SURFACES.items()}
    require(alpha["near"] < SHELL_ALPHA <= alpha["far"], "authored transparent shell contributors changed")
    before = colors["opaque"]
    after_far = source_over(before, colors["far"], alpha["far"])
    final = source_over(after_far, colors["near"], alpha["near"])
    return {"light_multiplier": light, "lit_source_rgb": colors, "source_alpha": alpha,
            "color_draw_order": ["far", "near"], "opaque_rgb": before, "after_far_rgb": after_far, "final_rgb": final}


def prove_ray(at):
    cell = [math.floor(value + .5) for value in CAMERA]
    require(at(tuple(cell)) == "air" and at((18, -39, 51)) == "stone", "authored dry cave camera/support changed")
    crossings = []
    steps = [(CAMERA[axis] - (cell[axis] - .5)) / abs(RAY[axis]) for axis in (0, 1)]
    for _ in range(24):  # the original fixed authored ray ends at the fourth crossing
        axis = 0 if steps[0] < steps[1] else 1
        distance = steps[axis]
        steps[axis] += 1. / abs(RAY[axis])
        cell[axis] -= 1
        where = tuple(cell)
        block = at(where)
        if block != "air" and (block != "stone" or not any(row["material"] == "stone" for row in crossings)):
            crossings.append({"cell": where, "material": block, "face": 1 if axis == 0 else 4,
                              "distance": distance})
        if where == SURFACES["hidden"].cell:
            break
    require([(row["cell"], row["material"], row["face"]) for row in crossings]
            == [(surface.cell, surface.material, surface.face) for surface in SURFACES.values()],
            "authored fixed ray no longer sees two layers over stone with one hidden layer")
    return crossings


def close(actual, expected, epsilon, message):
    require(finite(actual) and abs(actual - expected) <= epsilon, message)


def same_vector(actual, expected, epsilon, message):
    for a, b in zip(vector(actual, len(expected), message), expected, strict=True):
        close(a, b, epsilon, message)


def subtract(a, b):
    return tuple(x - y for x, y in zip(a, b, strict=True))


def ray_triangle(origin, direction, vertices):
    a, b, c = vertices
    ab, ac = subtract(b, a), subtract(c, a)
    h = cross(direction, ac)
    determinant = dot(ab, h)
    require(determinant != 0., "selected indexed triangle is parallel to the probe")
    travel = subtract(origin, a)
    v = dot(travel, h) / determinant
    q = cross(travel, ab)
    w = dot(direction, q) / determinant
    distance = dot(ac, q) / determinant
    weights = (1. - v - w, v, w)
    return distance, weights


def project_window(position, mvp, viewport):
    x, y, z, w = transform(mvp, (*position, 1.), 4)
    require(w > 0. and abs(z) < w, "fixed transparency sample is outside the projection depth")
    vx, vy, width, height = viewport
    return vx + (x / w + 1.) * width / 2., vy + (y / w + 1.) * height / 2., (z / w + 1.) / 2.


def verify_pixel_geometry(row):
    viewport = row["viewport"]
    pixel = row["pixel"]
    require(integer_vector(viewport, 4) and viewport[2] > 0 and viewport[3] > 0
            and integer_vector(pixel, 2) and viewport[0] <= pixel[0] < viewport[0] + viewport[2]
            and viewport[1] <= pixel[1] < viewport[1] + viewport[3],
            "invalid Full transparency viewport or probe pixel")
    require(viewport == VIEWPORT and pixel == PIXEL, "Full transparency sample is outside the single fixed viewport/center")
    camera = vector(row["camera"], 3, "invalid fixed transparency camera")
    ray = row["ray"]
    origin = vector(ray["origin"], 3, "invalid fixed transparency ray origin")
    direction = vector(ray["direction"], 3, "invalid fixed transparency ray direction")
    require(math.dist(camera, CAMERA) <= CAMERA_TOLERANCE and math.dist(origin, camera) <= GEOMETRY_TOLERANCE
            and math.dist(direction, RAY) <= RAY_TOLERANCE,
            "Full transparency pose does not join the authored fixed ray")
    require(finite(ray["near_distance"]) and ray["near_distance"] > 0, "invalid fixed transparency near plane")
    projection = vector(row["view_projection"], 16, "invalid exact window projection")
    return origin, direction, ray["near_distance"], projection


def verify_triangle(hit, draw, row, pixel_geometry):
    surface = SURFACES[hit["role"]]
    require(integer_vector(hit["cell"], 3) and tuple(hit["cell"]) == surface.cell
            and int_in(hit["face"], surface.face, surface.face) and draw["block_id"] == surface.block_id
            and tuple(draw["chunk"]) == tuple(value // 16 for value in surface.cell)
            and integer_vector(hit["sample_cell"], 3) and tuple(hit["sample_cell"]) == surface.sample_cell,
            "actual CPU indexed draw addresses another authored surface or light cell")
    tri = hit["triangle"]
    index_offset = tri["offset"]
    require(int_in(index_offset, 0, draw["index_count"] - 3) and index_offset % 3 == 0
            and integer_vector(tri["indices"], 3) and len(set(tri["indices"])) == 3 and min(tri["indices"]) >= 0
            and len(tri["positions"]) == len(tri["uvs"]) == 3, "invalid actual source indexed triangle")
    vertices = [vector(value, 3, "invalid CPU triangle vertex") for value in tri["positions"]]
    for uv in tri["uvs"]:
        vector(uv, 2, "invalid CPU triangle UV")
    origin, direction, near_distance, vp = pixel_geometry
    distance, weights = ray_triangle(origin, direction, vertices)
    require(distance >= near_distance and min(weights) >= 0., "fixed source ray missed the actual indexed triangle")
    same_vector(tri["barycentric"], weights, GEOMETRY_TOLERANCE, "actual triangle barycentric join differs")
    close(hit["ray_distance"], distance, GEOMETRY_TOLERANCE, "actual triangle ray-distance join differs")
    point = tuple(a + b * distance for a, b in zip(origin, direction, strict=True))
    same_vector(hit["surface"], point, GEOMETRY_TOLERANCE, "actual source triangle surface position differs")
    axis = 0 if surface.face == 1 else 1
    close(point[axis], surface.cell[axis] + .5, GEOMETRY_TOLERANCE, "actual triangle on another source face plane")
    require(all(surface.cell[i] - .5 < v < surface.cell[i] + .5
                for i, v in enumerate(point) if i != axis), "actual source hit is outside the fixed voxel face")
    snapped = [math.floor(value + .5) for value in point]
    snapped[axis] = math.floor(point[axis] + 1.)
    require(tuple(snapped) == surface.sample_cell, "independent shader nearest-integer surface address differs")
    x, y, depth = project_window(point, vp, row["viewport"])
    same_vector((x, y), [coordinate + .5 for coordinate in row["pixel"]],
                WINDOW_TOLERANCE, "actual CPU triangle does not reproject to the fixed pixel")
    close(hit["projected_depth"], depth, DEPTH_TOLERANCE, "actual CPU triangle projected depth differs")
    return depth


def rgba(value):
    return isinstance(value, list) and len(value) == 4 and all(int_in(channel, 0, 255) for channel in value)


def verify_atlas(material, texture, block_id, pack):
    face_names = ("floor",) * 6 if block_id == FLOOR else LAYER_FACES
    expected = [list(PALETTE[name]) for name in face_names]
    require(material["schema"] == "rgb-reference-material.v1" and material["valid"] is True
            and material["material_id"] == block_id and material["name"] == ("stone" if block_id == FLOOR else "glowstone")
            and material["opaque_cube"] is (block_id == FLOOR)
            and material["linear_texture"] is True and material["framebuffer_srgb"] is False
            and material["emission"] == material["variation"] == material["gl_error"] == 0
            and material["frames"] == 1 and material["texture_id"] == texture["id"]
            and material["stems"] == [f"{pack}/transparency_{name}" for name in face_names]
            and material["face_rgba_min"] == material["face_rgba_max"] == expected,
            "actual same-paint atlas does not contain the authored ordered per-face RGBA")
    require(texture["observed"] is True and texture["framebuffer_srgb"] is False
            and texture["internal_format"] in (0x1908, 0x8058)
            and int_in(texture["id"], 1, 2**32 - 1)
            and texture["width"] == material["width"] == 6 * 16 and texture["height"] == material["height"] == 16
            and classify(texture, {"active_unit": 0, "base_level": 0, "sampler_binding": 0,
                                   "min_filter": 0x2600, "mag_filter": 0x2600,
                                   "wrap_s": 0x2901, "wrap_t": 0x2901}),
            "actual textured draw is outside the fixed linear-byte level-zero atlas binding")


def verify_field(field, expected, world_epoch, program):
    require(classify(field, {"current": True, "render_ready": True, "state": 2, "ready": True,
                             "bound_valid": True, "bound_captured": True, "bound_cpu_equal": True}),
            "actual bound sample is not a current Computed physical field")
    revision_pairs = (("field_incarnation", "bound_field_incarnation"), ("field_revision", "bound_field_revision"),
                      ("geometry_incarnation", "live_geometry_incarnation"), ("geometry_content", "live_geometry_content"))
    require(all(int_in(field[now], 0 if now == "geometry_content" else 1, 2**64 - 1)
                and int_in(field[bound], field[now], field[now]) for now, bound in revision_pairs)
            and int_in(field["bound_world_epoch"], world_epoch, world_epoch)
            and int_in(field["bound_program"], program, program),
            "actual bound field/geometry owner is stale or from a different world/program")
    require(all(int_in(field[name], 1, 2**32 - 1) for name in ("atlas_texture", "table_texture"))
            and field["atlas_texture"] != field["table_texture"]
            and integer_vector(field["issued_words"], 4)
            and all(int_in(word, 0, 2**32 - 1) for word in field["issued_words"])
            and field["issued_words"] == field["bound_words"],
            "actual sampled field table/atlas handle differs from the issued handles")
    require(int_in(field["packed"], expected["packed"], expected["packed"])
            and int_in(field["bound_packed"], expected["packed"], expected["packed"]),
            "actual provider and bound bytes differ from the independently authored physical field")


def verify_environment(row):
    env = row["environment"]
    for key in ("min_ambient", "day_night_factor", "weather_sky_attenuation", "precipitation_intensity"):
        close(env[key], ENVIRONMENT[key], ENVIRONMENT_TOLERANCE, f"actual cave environment {key} differs")
    close(env["surface_wetness"], 0., ENVIRONMENT_TOLERANCE, "actual fixed cave environment is wet")
    require(finite(env["moon_night_factor"]) and 0 <= env["moon_night_factor"] <= 1., "invalid moon-night input")


def verify_opaque_composition(state, fluid_alpha):
    require(state["depth_func"] in (0x0201, 0x0203)
            and type(state["blend"]) is bool
            and (not state["blend"] or classify(state, STRAIGHT_ALPHA_BLEND)),
            "actual opaque background does not use the ordinary opaque depth/color state")
    # The authored floor atlas is checked independently at alpha 255.
    # WindowManager's straight-alpha blend therefore replaces the destination
    # just like an unblended draw when the shader multiplier is exactly one.
    close(fluid_alpha, 1., 0., "actual opaque background does not have a unit shader alpha multiplier")


def eye_depth(depth, projection):
    """Independently invert the lens at a window depth in [0, 1]."""
    a, b, c, d = projection
    ndc = 2. * depth - 1.
    require(0. <= depth <= 1. and (a - ndc * c) != 0., "invalid opaque-depth projection")
    return (b - ndc * d) / (a - ndc * c)


def verify_depth_guard(uniforms, viewport, color_pass):
    # GeometryEngine disables sampling for both the opaque draw and the
    # colorless shell prepass. Their unused sampler parameters can persist.
    close(uniforms["uOpaqueDepthGuard"], float(color_pass), 0.,
          "actual opaque-depth guard enable differs from its actual pass")
    if color_pass:
        require(int_in(uniforms["uOpaqueDepthMap"], 5, 5), "wrong source sampler for transparent opaque-depth guard")
        same_vector(uniforms["uOpaqueDepthScreenSize"], viewport[2:], 0., "wrong opaque-depth guard viewport")
        close(uniforms["uOpaqueDepthBias"], OPAQUE_GUARD_BIAS, 1e-9, "actual opaque-depth guard bias differs")
        lens = vector(uniforms.get("uOpaqueDepthProjection"), 4, "missing opaque-depth projection")
        require(eye_depth(0., lens) < eye_depth(1., lens), "non-monotone opaque-depth projection")


def verify_pass_state(draw, row):
    state, uniforms = draw["gl"], draw["uniforms"]
    pass_index = draw["pass_index"]
    mode = int(pass_index == 0)
    require(int_in(draw["mode"], mode, mode) and int_in(uniforms["uGreedyShaderMode"], mode, mode)
            and draw["submit_path"] == "cpu_staging_direct"
            and draw["backend_store"] == "cpu_staging" and type(draw["pooled"]) is bool
            and int_in(draw["vbo_byte_offset"], 0, 2**63 - 1)
            and int_in(draw["position_attribute_byte_offset"], draw["vbo_byte_offset"], draw["vbo_byte_offset"])
            and int_in(draw["ebo_byte_offset"], 0, 2**63 - 1) and draw["ebo_byte_offset"] % 4 == 0
            and integer_vector(draw["chunk"], 3)
            and int_in(draw["index_count"], 3, 2**31 - 1) and draw["index_count"] % 3 == 0
            and int_in(draw["batch_index"], 0, 2**32 - 1) and int_in(draw["draw_batch_order"], 0, 2**32 - 1)
            and int_in(state["program"], 1, 2**32 - 1) and int_in(state["vao"], 1, 2**32 - 1)
            and int_in(state["framebuffer"], 0, 0)
            and all(int_in(state[name], 1, 2**32 - 1) and state[name] == draw[f"expected_{name}"]
                    for name in ("vbo", "ebo")),
            "actual Full transparency submission is not the expected CPU direct indexed draw")
    require(classify(uniforms, {"texture0": 0, "uUseSurfaceSectionLight": 1, "uUseSurfaceSectionLightDrawTable": 0,
                                "uSectionLightAtlas": 7, "uSectionLightBindings": 8,
                                "uAnimFrame": 0, "uAnimFrameCount": 1})
            and int_in(uniforms["uAlphaCutout"], 0, 1), "actual GLSL field or block texture sampler is wrong")
    same_vector(uniforms["mvp_matrix"], row["view_projection"], GEOMETRY_TOLERANCE,
                "actual GL draw projection differs from the probe paint")
    same_vector(uniforms["uCameraPos"], row["camera"], GEOMETRY_TOLERANCE, "actual GL draw camera differs")
    env = row["environment"]
    expected = {"uEnvMinAmbient": .12, "uEnvDayFactor": 1., "uEnvNightFactor": env["moon_night_factor"],
                "uEnvSkyLightScale": 1., "uEnvPrecipIntensity": 0., "uEnvWetness": 0.,
                "uEnvLightDebugMode": 0., "uTextureVariation": 0., "uFluidAlpha": 1.,
                "uFogEnabled": 0., "uAirFogEnabled": 0., "uUnderwaterFogEnabled": 0.,
                "uDebugTransparentFragmentMarker": 0., "uDebugFluidFragmentMarker": 0.,
                "uShellAlphaThreshold": SHELL_ALPHA if pass_index >= 0 else 0.}
    for name, value in expected.items():
        close(uniforms[name], value, ENVIRONMENT_TOLERANCE, f"actual draw uniform {name} differs from the source fixture")
    color_mask = state["color_mask"]
    require(isinstance(color_mask, list) and len(color_mask) == 4 and all(type(value) is bool for value in color_mask)
            and color_mask == [pass_index != 0] * 4 and state["depth_test"] is True
            and state["depth_write"] is (pass_index < 1), "actual draw color or depth writes are wrong for the pass")
    verify_depth_guard(uniforms, row["viewport"], pass_index > 0)
    if pass_index > 0:
        # The fixed scene uses a perspective camera. Recover the lens from
        # the actual view-projection and the camera's world-space origin.
        vp = row["view_projection"]
        z = vp[2:12:4]
        expected_lens = [-math.sqrt(dot(z, z)), vp[14] + dot(z, row["camera"]), -1., 0.]
        same_vector(uniforms["uOpaqueDepthProjection"], expected_lens, 1e-5,
                    "opaque-depth projection differs from the fixed camera")
    if pass_index == -1:
        verify_opaque_composition(state, uniforms["uFluidAlpha"])
        return
    require(classify(state, {"stencil_test": True, "stencil_ref": 1, "stencil_mask": 255,
                             "stencil_write_mask": 255, "stencil_fail": 0x1E00, "stencil_depth_fail": 0x1E00,
                             "stencil_depth_pass": 0x1E01 if pass_index == 0 else 0x1E00,
                             "stencil_func": 0x0207 if pass_index == 0 else 0x0202,
                             "depth_func": (0x0201, 0x0204, 0x0203)[pass_index],
                             "blend": True, "cull": False, **STRAIGHT_ALPHA_BLEND}),
            "actual transparent shell/depth/stencil/straight-alpha state differs")


def color_contributors(groups, alphas, depths, opaque_depth, projection):
    require(set(groups[-1]) == {"opaque"}
            and all(set(groups[index]) == {"near", "far", "hidden"} for index in (0, 1, 2)),
            "actual pass witnesses do not cover exactly the fixed opaque and three transparent hits")
    candidates = [role for role in groups[0] if alphas[role] >= SHELL_ALPHA and depths[role] < opaque_depth]
    require(candidates == ["far"], "wrong source layer establishes the actual depth/stencil shell")
    shell = depths["far"]
    guard_limit = eye_depth(opaque_depth, projection) + OPAQUE_GUARD_BIAS
    linear = {role: eye_depth(depth, projection) for role, depth in depths.items()}
    behind = [role for role in groups[1] if depths[role] > shell and linear[role] <= guard_limit]
    surface = [role for role in groups[2] if depths[role] <= shell and linear[role] <= guard_limit]
    require(not behind and surface == ["far", "near"] and linear["hidden"] > guard_limit,
            "actual draw order/depth does not yield the authored far-then-near blend with hidden opaque rejection")
    return surface


def verify_paint(row, materials, pack, field_proof, expected):
    require(row["status"] == "READY" and row["reason"] is None and row["draw_rows_overflow"] is False
            and row["lighting_mode"] == "full" and int_in(row["transparent_pass_count"], 3, 3),
            "paint does not declare the ordinary Full three-pass shell")
    require(rgba(row["opaque_rgba"]) and rgba(row["final_rgba"])
            and int_in(row["final_stencil"], 1, 1), "paint lacks ordinary final shell stencil and same-pixel RGBA")
    geometry = verify_pixel_geometry(row)
    verify_environment(row)
    groups = defaultdict(list)
    depths, draw_proof = {}, []
    previous_pass = -1
    for number, draw in enumerate(row["draws"]):
        which_pass = draw["pass_index"]
        require(int_in(draw["order"], number, number) and int_in(which_pass, previous_pass, 2)
                and int_in(draw["block_id"], 1, 2**16 - 1) and draw["block_id"] in (FLOOR, LAYER)
                and (draw["block_id"] == FLOOR) is (which_pass == -1)
                and isinstance(draw["hits"], list) and bool(draw["hits"]),
                "actual draw ordering or source material scope differs")
        previous_pass = which_pass
        verify_pass_state(draw, row)
        verify_atlas(materials[draw["block_id"]], draw["texture"], draw["block_id"], pack)
        for hit in draw["hits"]:
            role = hit["role"]
            require(role in SURFACES and role not in groups[which_pass], "duplicate or unknown indexed hit in one pass")
            depth = verify_triangle(hit, draw, row, geometry)
            if role in depths:
                close(depth, depths[role], DEPTH_TOLERANCE, "same source hit changed projected depth between passes")
            else:
                depths[role] = depth
            verify_field(hit["field"], field_proof[role], row["world_epoch"], draw["gl"]["program"])
            groups[which_pass].append(role)
            draw_proof.append({"role": role, "pass": which_pass, "draw_order": number, "distance_depth": depth,
                               "texture": draw["texture"]["id"], "sample_cell": hit["sample_cell"],
                               "packed": hit["field"]["packed"], "revision": hit["field"]["field_revision"]})
    require(set(depths) == set(SURFACES), "missing one of the four authored CPU hit identities")
    close(row["opaque_depth"], depths["opaque"], DEPTH_TOLERANCE,
          "actual pre-transparent D24 does not match the independently projected background")
    projection = next(draw["uniforms"]["uOpaqueDepthProjection"] for draw in row["draws"]
                      if draw["pass_index"] > 0)
    contributors = color_contributors(groups, expected["source_alpha"], depths, row["opaque_depth"], projection)
    for name, prediction in (("opaque", expected["opaque_rgb"]), ("final", expected["final_rgb"])):
        same_vector(row[f"{name}_rgba"][:3], prediction, RGB_TOLERANCE,
                    f"native {name} RGB differs from the independent Full-field reference")
    return {"world_epoch": row["world_epoch"], "frame_epoch": row["frame_epoch"], "probe_id": row["probe_id"],
            "pixel": row["pixel"], "observed_opaque_rgba": row["opaque_rgba"], "observed_final_rgba": row["final_rgba"],
            "observed_opaque_depth": row["opaque_depth"], "color_draw_order": contributors, "draws": draw_proof}


def packet_key(row):
    key = tuple(row[name] for name in ("world_epoch", "frame_epoch", "probe_id"))
    require(all(int_in(value, 0 if index < 2 else 1, 2**64 - 1) for index, value in enumerate(key)),
            "invalid paint lineage")
    return key


def material_key(row):
    require(int_in(row["frame_epoch"], 0, 2**64 - 1)
            and int_in(row["material_id"], 1, 2**16 - 1), "invalid actual material lineage")
    return row["frame_epoch"], row["material_id"]


def native_rows(logs, world):
    external, materials, frames = defaultdict(list), {}, {}
    for path in logs:
        with path.open(encoding="utf-8", errors="replace") as stream:
            for line in stream:
                if DRAW_MARKER in line:
                    payload = json.loads(line.split(DRAW_MARKER, 1)[1])
                    require(payload["schema"] == "full-transparent-field-draw.v1", "invalid external draw schema")
                    external[packet_key(payload)].append(payload["draw"])
                elif WITNESS_MARKER in line:
                    row = json.loads(line.split(WITNESS_MARKER, 1)[1])
                    require(row["schema"] == WITNESS_SCHEMA and Path(row["world_folder"]).resolve() == world,
                            "native transparency row names a different staged world or schema")
                    key = packet_key(row)
                    require(key not in frames, "duplicate same-pixel transparency paint receipt")
                    frames[key] = row
                elif MATERIAL_MARKER in line:
                    row = json.loads(line.split(MATERIAL_MARKER, 1)[1])
                    if Path(row["world_folder"]).resolve() != world or row["material_id"] not in (FLOOR, LAYER):
                        continue
                    key = material_key(row)
                    require(key not in materials, "duplicate same-paint atlas witness")
                    materials[key] = row
    require(set(external) <= set(frames), "orphan external transparency draw rows")
    for identity, row in frames.items():
        require(type(row["draws_external"]) is bool and isinstance(row["draws"], list),
                "invalid actual transparency draw list")
        extra = external.get(identity, [])
        require((row["draws_external"] and not row["draws"] and extra)
                or (not row["draws_external"] and not extra), "incomplete or duplicate external transparency draw rows")
        if row["draws_external"]:
            row["draws"] = extra
        count = len(row["draws"])
        require(int_in(row["draw_count"], count, count) and count <= PASS_DRAW_CAP
                and all(int_in(draw["order"], index, index) for index, draw in enumerate(row["draws"])),
                "actual draw count/order does not match the bounded producer")
    return list(frames.values()), materials


def load_fixture(prereg_path):
    root = Path(__file__).resolve().parents[1]
    prereg = json.loads(prereg_path.read_bytes())
    require(prereg["schema"] == "s5.04.full-transparent-staging-prereg.v1"
            and prereg["status"] == "PREREGISTERED_NOT_RUN", "wrong sealed Full transparency preregistration")
    manifest = json.loads(source_document(root, prereg["manifest"]).read_bytes())
    require(manifest["schema"] == "s5.04.full-transparent-staging-manifest.v1"
            and manifest["protected_inputs_unchanged"] is True, "wrong fixed cave staged source manifest")
    request = json.loads(source_document(root, prereg["request"]).read_bytes())
    require(classify(request, {"scene": SCENE, "case": CASE, "lighting": "full", "mesher": "cpu_greedy",
                               "store": "cpu_staging", "async_meshing": False, "gpu_packed_meshing": False,
                               "distance_fog": False, "enable_fluids": False, "strict_no_relocation": True,
                               "normal_shutdown": True, "fly": False, "hold_forward": False})
            and request["viewport"] == VIEWPORT[2:] and request["center_pixel_gl"] == PIXEL
            and tuple(request["authored_camera"]) == CAMERA and tuple(request["authored_direction"]) == RAY,
            "staged Full fixture changed the approved fixed ray/backend/profile")
    config = json.loads(source_document(root, prereg["config_requested"]).read_bytes())
    require(classify(config["render"], {"lighting_mode": "full", "greedy_meshing": True, "async_meshing": False,
                                        "gpu_packed_meshing": False, "distance_fog": False})
            and config["physics"]["enable_fluids"] is False
            and config["environment"]["lighting"]["min_ambient"] == .12, "wrong effective staged Full config")
    proof = json.loads(source_document(root, prereg["source_light_proof"]).read_bytes())
    require(proof["schema"] == "full-transparent-authored-zero-light-proof.v1"
            and proof["status"] == "SOURCE_PROVEN_NATIVE_UNTESTED"
            and proof["environment_expected"] == request["environment_expected"]
            and proof["environment_expected"] == {"day_factor": 1, "sky_light_scale": 1, "min_ambient": .12,
                                                   "precipitation": 0, "wet": 0, "distance_fog": False,
                                                   "time_of_day": .25, "variation": 0},
            "wrong authored zero-light/environment profile")
    staged_world = Path(manifest["staged_world"]).resolve()
    runtime_world = Path(manifest["runtime_world"]).resolve()
    pack_root = Path(manifest["staged_pack"]).resolve()
    pack = pack_root.name
    require(runtime_world.name == staged_world.name == request["world_name"]
            and runtime_world.parent.name == "worlds" and pack == request["secondary_pack"]
            and Path(manifest["runtime_pack"]).name == pack, "staged world/source overlay identities differ")
    material_inputs = [source_document(root, ref).resolve() for ref in proof["material_files"]]
    require(set(material_inputs) == {pack_root / "blocks/stone.json", pack_root / "blocks/glowstone.json"},
            "authored material proof uses different pack definitions")
    source_palette(pack_root)
    section_paths = [source_document(root, ref).resolve() for ref in proof["authored_section_files"]]
    require(all(path.parent == staged_world / "chunks" for path in section_paths), "source light proof mixes worlds")
    at = saved_sections(section_paths)
    crossings = prove_ray(at)
    fields = {role: prove_dark_cell(at, surface.sample_cell, -30) for role, surface in SURFACES.items()}
    for sample in proof["source_cells"]:
        role = "opaque" if sample["name"] == "floor" else sample["name"]
        require(tuple(sample["cell"]) == fields[role]["sample_cell"]
                and all(sample[f"expected_{key}"] == fields[role][key] for key in ("sky", "block", "packed")),
                "independent bounded source proof disagrees with the preregistered light address")
    require(len(proof["source_cells"]) == 4 and set(row["name"] for row in proof["source_cells"])
            == {"near", "far", "floor", "hidden"}, "incomplete preregistered authored sample roles")
    return {"world": runtime_world, "pack": pack, "crossings": crossings, "fields": fields,
            "expected": color_reference(fields), "prereg_sha256": fingerprint(prereg_path)}


def evaluate(prereg, logs):
    source = load_fixture(prereg)
    rows, materials = native_rows(logs, source["world"])
    paints, unqualified, ready = [], [], []
    for row in rows:
        if row["status"] == "READY":
            ready.append(row)
        else:
            require(row["status"] == "REFUSED" and isinstance(row["reason"], str) and row["reason"],
                    "unrecognized transparency paint qualification")
            unqualified.append(row)
    require(len(ready) <= MINIMUM_FRAMES and len({item["frame_epoch"] for item in ready}) == len(ready),
            "repeated or excess distinct READY paints for the one fixture attempt")
    require(len({item["world_epoch"] for item in rows}) <= 1, "transparent evidence mixes world epochs")
    missing = []
    for index, row in enumerate(ready, 1):
        require(int_in(row["ready_frames"], index, index)
                and int_in(row["world_epoch"], 1, 2**64 - 1) and int_in(row["frame_epoch"], 1, 2**64 - 1),
                "invalid distinct READY frame sequence")
        try:
            atlas = {block_id: materials[(row["frame_epoch"], block_id)] for block_id in (FLOOR, LAYER)}
        except KeyError:
            missing.append(row["frame_epoch"])
            continue
        try:
            paints.append(verify_paint(row, atlas, source["pack"], source["fields"], source["expected"]))
        except (KeyError, TypeError, ValueError, OverflowError) as error:
            return {"schema": RESULT_SCHEMA, "status": "FAIL", "reason": str(error),
                    "frame_epoch": row["frame_epoch"], "probe_id": row["probe_id"], "prior_accepted_frames": paints,
                    "expected": source["expected"], "prereg_sha256": source["prereg_sha256"]}
    accepted = len(paints) == MINIMUM_FRAMES
    refusals = Counter(row["reason"] for row in unqualified)
    first = unqualified[0] if unqualified else None
    return {"schema": RESULT_SCHEMA, "status": "PASS" if accepted else "UNTESTED",
            "reason": "three same-paint Full physical field and optical joins" if accepted
            else "missing three same-paint Full physical field and atlas witnesses",
            "same_pose_ready": len(ready), "accepted_frames": paints, "missing_atlas_frames": missing,
            "refusals": dict(refusals), "first_refusal": {key: first[key] for key in ("frame_epoch", "probe_id", "reason")}
            if first else None, "source_crossings": source["crossings"], "source_field": source["fields"],
            "expected": source["expected"], "prereg_sha256": source["prereg_sha256"],
            "thresholds": {"rgb": RGB_TOLERANCE, "depth": DEPTH_TOLERANCE, "pixel": WINDOW_TOLERANCE,
                           "camera": CAMERA_TOLERANCE, "ray": RAY_TOLERANCE},
            "scope": "one fixed dry authored Full CPU direct transparency ray with two visible color contributions"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prereg", required=True, type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--log", action="append", type=Path)
    mode.add_argument("--source-only", action="store_true")
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        if args.source_only:
            result = load_fixture(args.prereg)
            result.update(schema=RESULT_SCHEMA, status="SOURCE_PROVEN_NATIVE_UNTESTED", world=str(result["world"]))
        else:
            result = evaluate(args.prereg, args.log)
    except FileNotFoundError as error:
        result = {"schema": RESULT_SCHEMA, "status": "UNTESTED", "reason": str(error)}
    except (KeyError, TypeError, ValueError, OSError, OverflowError) as error:
        result = {"schema": RESULT_SCHEMA, "status": "FAIL", "reason": str(error)}
    with args.output.open("x", encoding="utf-8", newline="\n") as output:
        json.dump(result, output, indent=2)
        output.write("\n")
    return 0 if result["status"] in ("PASS", "SOURCE_PROVEN_NATIVE_UNTESTED") else 1


if __name__ == "__main__":
    raise SystemExit(main())
