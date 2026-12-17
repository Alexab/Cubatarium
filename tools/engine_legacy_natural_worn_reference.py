"""Verify the fixed ordinary equipped legacy leather helmet Release capture."""

import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path
import struct

from engine_creature_torso_material_reference import project, qualify_outline
from engine_legacy_fp_reference import clamp, decode_png_rgba, int_in, read_accessor, require, sha256
from engine_legacy_held_carrier_occlusion import (
    DEPTH_FILE as HELD_DEPTH_FILE, Hit, body_source_triangles, check_world_depth, nearest,
    three_spread, verify_depth_profile,
)
from engine_legacy_held_carrier_reference import (
    EXTENT, REQUEST as HELD_REQUEST, certified_target, creature_gain_from_pair, require_frame_id, verify_easing,
)
from engine_legacy_loose_reference import RGB_TOLERANCE, close, sky_light_scale, vector
from engine_modern_fp_tool_occlusion import DEPTH_TOLERANCE, mat_close, product, scale, translate
from engine_modern_fp_tool_reference import PROBE_MARGIN, PROBE_SEPARATION, vector_close


ITEM = "qa_legacy_leather_head"
MODEL = "models/items/leather_head/_itemgen_reference/model.gltf"
CUSTOM_WEAR = f"models/items/{ITEM}/wear.json"
SCHEMA = "s5.04.legacy-natural-worn-native-fixture.v1"
RESULT_SCHEMA = "s5.04.legacy-natural-worn-reference.v1"
REQUEST = {key: value for key, value in HELD_REQUEST.items() if key != "require_legacy_held_carrier"}
REQUEST.update(ids=[ITEM], require_natural_legacy_worn=True)
ASSET_HASHES = {
    "model.gltf": "543bcd08e6ac23cc9abea623945256dbe37db705e5151650fcf6cdae0fcbfb43",
    "model.bin": "243436908e46a64eb44698b4e484a84f2a2979de220d0adc6e3ba1cddfa9325b",
    "wear.json": "1c4a3a8f81945e581316b520c44989b9a7c403b4f798febf8d5bf69caf955f5f",
    "textures/diffuse.png": "e20bc891524477430943e7b826e6a84963bd49fa59a0da72175be25f277fdddc",
}
DEFINITION_HASH = "085342e98e4d95c13002622962923c710a0dde50c33e205428dfb18a418e64ae"
ASSET_STEMS = ("head", "edge", "accent", "binding")
ATTACHMENT_BONES = ("hat", "head")
SOURCE_PROBES = ((808, 424), (778, 400), (820, 402))
SOURCE_PRIMITIVES = (0, 1, 1)
SOURCE_FOREGROUND = (816, 434)
DEPTH_FILE = "natural-legacy-worn-body.depth-f32"
IDS = ("actor_id", "armor_instance", "world_epoch", "streaming_frame_epoch", "capture_sequence")
MASK64 = 2**64 - 1
DEFAULT_NO_FOG_COLOR = (.7, .8, 1.)


@dataclass(frozen=True)
class Primitive:
    positions: tuple
    uv: tuple
    indices: tuple
    texture_stem: str
    mesh_hash: int


def source_bytes(path, expected):
    data = path.read_bytes()
    require(sha256(data) == expected, f"unqualified authored source: {path.name}")
    return data


def mesh_hash(positions, uvs, indices):
    """MSVC x64 rigid mesh key from source float32 positions and UVs."""
    digest = 0
    for position, uv in zip(positions, uvs, strict=True):
        for value in (*position, *uv):
            # std::hash<float> canonicalizes signed zero before hashing bytes.
            scalar = 14695981039346656037
            for byte in struct.pack("<f", value if value else 0.):
                scalar = ((scalar ^ byte) * 1099511628211) & MASK64
            digest = (digest * 31 + scalar) & MASK64
    for index in indices:
        digest = (digest * 31 + index) & MASK64
    return digest


def source_asset(fixture, folder):
    require(fixture["schema"] == SCHEMA and fixture["asset_sha256"] == ASSET_HASHES
            and fixture["original_definition_sha256"] == DEFINITION_HASH,
            "unregistered genuine legacy armor fixture")
    definition = json.loads(source_bytes(folder / fixture["original_definition"], DEFINITION_HASH))
    qa = json.loads(source_bytes(folder / fixture["qa_definition"], fixture["qa_definition_sha256"]))
    expected = {**definition, "id": ITEM, "model": MODEL}
    require(json.dumps(qa, sort_keys=True) == json.dumps(expected, sort_keys=True)
            and definition["armor"]["slots"] == ["head"],
            "QA definition changes more than genuine head armor ID and archive model")

    root = folder / fixture["asset_root"]
    raw = {name: source_bytes(root / name, digest) for name, digest in ASSET_HASHES.items()}
    runtime_model = (folder / fixture["runtime_model_path"]).resolve()
    runtime_atlas = (folder / fixture["runtime_texture_path"]).resolve()
    require(runtime_model.as_posix().endswith("/" + MODEL)
            and runtime_atlas == runtime_model.parent / "textures/diffuse.png",
            "runtime asset does not resolve to the genuine legacy archive")
    for path, name in ((runtime_model, "model.gltf"), (runtime_model.parent / "model.bin", "model.bin"),
                       (runtime_atlas, "textures/diffuse.png")):
        source_bytes(path, ASSET_HASHES[name])
    runtime_resources = runtime_model.parents[4]
    require(not (runtime_resources / CUSTOM_WEAR).exists(),
            "QA ID unexpectedly has a runtime authored wear override")

    model = json.loads(raw["model.gltf"])
    data = raw["model.bin"]
    require(model["asset"]["version"] == "2.0" and model["nodes"] == [{"mesh": 0, "name": "leather_head"}]
            and model["scenes"] == [{"nodes": [0]}] and model.get("scene", 0) == 0
            and model["extras"] == {"authoring_source": "cubatarium-recipe"}
            and model["buffers"] == [{"uri": "model.bin", "byteLength": len(data)}]
            and model["textures"] == [{"source": 0}] and model["images"] == [{"uri": "textures/diffuse.png"}]
            and not any(key in model for key in ("skins", "animations", "extensionsRequired")),
            "unsupported genuine archived legacy source topology")
    mesh, = model["meshes"]
    primitives = []
    for index, (source, material, stem) in enumerate(zip(mesh["primitives"], model["materials"],
                                                          ASSET_STEMS, strict=True)):
        require(source.get("mode", 4) == 4 and source["material"] == index and material["name"] == stem
                and material["pbrMetallicRoughness"]["baseColorTexture"] == {"index": 0}
                and set(source["attributes"]) == {"POSITION", "TEXCOORD_0"},
                "legacy helmet primitive does not use the archived position/UV layout")
        positions = read_accessor(model, data, source["attributes"]["POSITION"], "VEC3", 5126,
                                  struct.Struct("<fff"), 34962)
        uv = read_accessor(model, data, source["attributes"]["TEXCOORD_0"], "VEC2", 5126,
                           struct.Struct("<ff"), 34962)
        indices = tuple(i for (i,) in read_accessor(model, data, source["indices"], "SCALAR", 5123,
                                                   struct.Struct("<H"), 34963))
        require(len(positions) == len(uv) == 24 and len(indices) == 36 and max(indices) < len(positions),
                "invalid archived helmet vertex or index count")
        primitives.append(Primitive(positions, uv, indices, stem, mesh_hash(positions, uv, indices)))
    atlas = decode_png_rgba(raw["textures/diffuse.png"])
    require(atlas[:2] == (64, 64), "unexpected archived normalized RGBA atlas size")
    return tuple(primitives), atlas, runtime_model, runtime_atlas


def default_fit(primitives):
    coordinates = zip(*(point for part in primitives for point in part.positions), strict=True)
    axes = [(min(values), max(values)) for values in coordinates]
    low, high = (tuple(values) for values in zip(*axes, strict=True))
    longest = max(b - a for a, b in axes)
    require(longest > 1e-5, "degenerate legacy default fit")
    uniform = .55 / longest
    center = ((a + b) * .5 for a, b in axes)
    fit = product(scale(uniform, uniform, uniform), translate(*(-value for value in center)))
    return fit, low, high


def sample_linear(atlas, uv):
    """Sample the original encoded PNG rows with level-zero GL_LINEAR."""
    width, height, data = atlas
    x, y = (clamp(value) * extent - .5 for value, extent in zip(uv, (width, height), strict=True))
    ix, iy = math.floor(x), math.floor(y)
    dx, dy = x - ix, y - iy
    taps = []
    for ox, wx in ((0, 1 - dx), (1, dx)):
        for oy, wy in ((0, 1 - dy), (1, dy)):
            tx, ty = min(width - 1, max(0, ix + ox)), min(height - 1, max(0, iy + oy))
            start = 4 * (ty * width + tx)
            taps.append({"xy": (tx, ty), "weight": wx * wy, "rgba": tuple(data[start:start + 4])})
    rgba = tuple(sum(tap["weight"] * tap["rgba"][channel] for tap in taps) for channel in range(4))
    return rgba, taps


def source_rgba(rgba, gain):
    # The qualified actual creature shader state is white tint, no fog and
    # no framebuffer sRGB conversion. Preserve fractional encoded samples.
    return [*(math.floor(clamp(value * gain / 255) * 255 + .5) for value in rgba[:3]), 255]


def verify_rgba(pixel, expected, actual):
    require(actual[3] == 255 and all(abs(wanted - observed) <= RGB_TOLERANCE
                                   for wanted, observed in zip(expected[:3], actual[:3], strict=True)),
            f"source linear-filtered legacy wearable RGBA differs at {pixel}: expected {expected}, actual {actual}")


def source_selection(report, audit, primitives, atlas, camera, attachment_mvps):
    width, height = EXTENT
    # Each attachment has four actual issues using the same texture and
    # material. The fixed pose must have exactly coincident source transforms
    # so the tied duplicate can never change interpolated material or RGB.
    require(len(attachment_mvps) == 2 and attachment_mvps[0] == attachment_mvps[1],
            "source attachment MVPs differ at the fixed coincident hat/head pose")
    hits = {}
    for attachment, mvp in enumerate(attachment_mvps):
        for index, part in enumerate(primitives):
            project(part.positions, part.indices, mvp, width, height,
                    attachment * len(primitives) + index, hits, part.uv)
    body = {**audit, "item_instance": audit["armor_instance"], "held_range": audit["worn_range"],
            "body": [{**row, "item_instance": row["armor_instance"]} for row in audit["body"]]}
    # Join each rigid body's true armor instance before the shared helper.
    for row in audit["body"]:
        require_frame_id(audit, row, IDS, "legacy natural worn rigid prefix")
    body_triangles = body_source_triangles(body, body, width, height)
    lines = qualify_outline(report, audit, camera)
    visible, samples, blocked = {}, {}, {}
    strict = source_visible = outline_excluded = nonopaque = 0
    for pixel, hit in hits.items():
        if hit.margin < PROBE_MARGIN:
            continue
        strict += 1
        front = nearest(body_triangles, pixel)
        if hit.depth + DEPTH_TOLERANCE < (front.depth if front else 1):
            source_visible += 1
            if any(line.covers(pixel) for line in lines):
                outline_excluded += 1
                continue
            u, v, _ = hit.perspective(4)
            rgba, taps = sample_linear(atlas, (u, v))
            if any(tap["rgba"][3] != 255 for tap in taps):
                nonopaque += 1
                continue
            visible[pixel] = hit
            samples[pixel] = {"uv": (u, v), "source_linear_rgba": rgba, "taps": taps}
        elif (front and front.margin >= PROBE_MARGIN and front.depth + DEPTH_TOLERANCE < hit.depth
              and not any(line.covers(pixel) for line in lines)):
            blocked[pixel] = (front, hit)
    selected = three_spread(visible)
    require(tuple(selected) == SOURCE_PROBES
            and tuple(visible[p].primitive for p in selected) == SOURCE_PRIMITIVES,
            "fixed legacy worn source-only probes differ from the preregistered centers")
    require(blocked, "no independent rigid body foreground over the archived helmet")
    control = max(blocked, key=lambda p: min(hit.margin for hit in blocked[p]))
    require(control == SOURCE_FOREGROUND, "fixed legacy worn source-only body foreground differs")
    counts = {"nearest_helmet_pixels": len(hits), "strict_margin_pixels": strict,
              "source_visible": source_visible, "outline_excluded": outline_excluded,
              "nonopaque_linear_footprints": nonopaque, "qualified_opaque_visible": len(visible),
              "independent_body_foreground": len(blocked)}
    return [(p, visible[p], samples[p]) for p in selected], (control, *blocked[control]), counts


def verify_texture(profile):
    require(profile["observed"] is True and profile["framebuffer_srgb"] is False
            and int_in(profile["width"], 64, 64) and int_in(profile["height"], 64, 64)
            and profile["internal_format"] in (0x1908, 0x8058)
            and all(int_in(profile[name], 8, 8) for name in ("red_bits", "green_bits", "blue_bits", "alpha_bits"))
            and int_in(profile["red_type"], 0x8C17, 0x8C17)
            and all(int_in(profile[name], 0x2601, 0x2601) for name in ("min_filter", "mag_filter"))
            and all(int_in(profile[name], 0x812F, 0x812F) for name in ("wrap_s", "wrap_t"))
            and all(int_in(profile[name], 0, 0) for name in ("base_level", "sampler_binding", "active_unit"))
            and int_in(profile["max_level"], 0, 2**31 - 1),
            "actual legacy texture is outside normalized RGBA8, level-zero linear/clamp sampling")


def qualify_fit(audit, primitives, camera, model_path):
    worn = audit["legacy_worn"]
    first, last = audit["actor_range"]
    start, end = audit["worn_range"]
    require(all(type(value) is int for value in (first, last, start, end)) and 0 <= first < start < end == last
            and end - start == 8 and int_in(worn["admissions"], 1, 1)
            and int_in(worn["attachment_count"], 2, 2) and int_in(worn["stamps"], 8, 8)
            and int_in(worn["draw_count"], 8, 8) and worn["default_wear"] is True
            and worn["queue_keys_qualified"] is True and Path(worn["model_path"]).resolve() == model_path,
            "ordinary equipped legacy range must have both default bones and all eight owned issues")
    mat_close(worn["view_projection"], camera, "fixed legacy wearable upstream view projection")
    fit, low, high = default_fit(primitives)
    vector_close(worn["source_low"], low, "legacy wearable authored lower bounds")
    vector_close(worn["source_high"], high, "legacy wearable authored upper bounds")
    mat_close(worn["fit"], fit, "ordinary legacy fit is the uniform .55 archived AABB fit")
    identity = tuple(scale(1., 1., 1.))
    mat_close(worn["wear_local"], identity, "ordinary default head wearable adjustment")
    attachments = worn["attachments"]
    require(len(attachments) == len(ATTACHMENT_BONES), "incomplete ordinary hat/head attachment pose")
    mvps = []
    for row, bone in zip(attachments, ATTACHMENT_BONES, strict=True):
        require(row["bone"] == bone, "ordinary default hat/head attachment order changed")
        world = vector(row["world"], 16, f"invalid submitted {bone} bone world pose")
        model = product(world, fit)
        mat_close(row["model"], model, f"{bone} submitted default wearable model")
        mvps.append(product(camera, model))
    return mvps


def qualify_draws(audit, parts, mvps, eased):
    worn = audit["legacy_worn"]
    rows = worn["primitives"]
    require(len(rows) == 8, "expected eight actual indexed issues for four archived source primitives on two bones")
    env = audit["environment"]
    require(env["distance_fog"] is False, "fixed legacy wearable scene requires disabled distance fog")
    vector(env["fog_color"], 3, "invalid recorded environment fog color")
    uniforms = {"uniform_lit_enabled": 1, "uniform_fog_factor": 0, "uniform_fog_enabled": 0,
                "uniform_env_min_ambient": env["min_ambient"], "uniform_env_day_factor": env["day_night_factor"],
                "uniform_env_night_factor": env["moon_night_factor"],
                "uniform_env_sky_light_scale": sky_light_scale(env), "stamped_fog": 0}
    program, texture = rows[0]["program"], rows[0]["texture"]
    require(int_in(program, 1, 2**32 - 1) and int_in(texture, 1, 2**32 - 1),
            "actual legacy creature shader or encoded atlas is absent")
    proof = []
    for index, draw in enumerate(rows):
        attachment, primitive = divmod(index, len(parts))
        part, mvp = parts[primitive], mvps[attachment]
        queue_index = audit["worn_range"][0] + index
        require_frame_id(audit, draw, IDS, "actual legacy wearable issue")
        require(int_in(draw["queue_index"], queue_index, queue_index)
                and int_in(draw["attachment"], attachment, attachment)
                and int_in(draw["source_primitive"], primitive, primitive)
                and int_in(draw["mesh_hash"], part.mesh_hash, part.mesh_hash)
                and int_in(draw["index_count"], len(part.indices), len(part.indices))
                and draw["texture_stem"] == part.texture_stem and draw["aliased_owner"] is True
                and draw["file_texture"] is True and int_in(draw["texture"], texture, texture)
                and int_in(draw["submitted_texture"], texture, texture) and int_in(draw["program"], program, program)
                and int_in(draw["issues"], 1, 1) and draw["uniforms_present"] is True
                and draw["depth_test"] is True and draw["depth_write"] is True
                and draw["depth_func"] in (0x0201, 0x0203) and draw["face_cull"] is False,
                "wrong actual legacy wearable indexed source, owner, sampler, state or queue identity")
        require(draw["indices"] == list(part.indices)
                and len(draw["positions"]) == len(part.positions) and len(draw["uvs"]) == len(part.uv),
                "actual legacy wearable source buffers differ from the archive")
        for actual, expected in zip(draw["positions"], part.positions, strict=True):
            vector_close(actual, expected, "actual legacy wearable vertex positions")
        for actual, expected in zip(draw["uvs"], part.uv, strict=True):
            vector_close(actual, expected, "actual legacy wearable vertex UV")
        mat_close(draw["submitted_mvp"], mvp, "actual legacy wearable source-pose MVP")
        mat_close(draw["bound_mvp"], mvp, "actual legacy wearable bound MVP")
        vector_close(draw["stamped_sky_block"], eased, "legacy wearable inherited carrier light stamp")
        vector_close(draw["uniform_sky_block"], eased, "actual legacy wearable bound carrier light")
        vector_close(draw["uniform_tint"], (1, 1, 1, 1), "unflashed legacy wearable opaque tint")
        # With DistanceFog disabled the draw pass retains the ShaderManager
        # initialization color; the separate underwater color is unused.
        vector_close(draw["uniform_fog_color"], DEFAULT_NO_FOG_COLOR, "actual legacy wearable default fog color")
        for name, expected in uniforms.items():
            close(draw[name], expected, f"actual legacy wearable {name}")
        verify_texture(draw["texture_profile"])
        proof.append({"queue_index": queue_index, "attachment": ATTACHMENT_BONES[attachment],
                      "source_primitive": primitive, "mesh_hash": part.mesh_hash, "index_count": len(part.indices),
                      "program": program, "texture": texture, "texture_stem": part.texture_stem})
    return proof


def verify_frame(report):
    require(report["passed"] is True and report["request"] == REQUEST and len(report["frames"]) == 1,
            "outside the fixed ordinary legacy equipped capture")
    frame, = report["frames"]
    audit = frame["natural_legacy_worn"]
    require_frame_id(frame, audit, (*IDS, "creature_generation"), "ordinary equipped legacy capture")
    require(frame["id"] == frame["armor_id"] == ITEM and int_in(frame["armor_slot"], 0, 0)
            and frame["stage"] == "static" and frame["subject"] == "item" and frame["active_item"] == ""
            and frame["matching_body"] is False and int_in(frame["carry_hands"], 0, 0)
            and int_in(frame["physical_bodies"], 0, 0) and int_in(audit["sample_requests"], 1, 1),
            "fixed ordinary legacy wearer does not have one naturally fitted head armor and one carrier sample")
    return frame, audit


def verify_capture(report_path, fixture_path):
    report_bytes, fixture_bytes = report_path.read_bytes(), fixture_path.read_bytes()
    report, fixture = json.loads(report_bytes), json.loads(fixture_bytes)
    frame, audit = verify_frame(report)
    parts, atlas, model_path, atlas_path = source_asset(fixture, fixture_path.parent)
    cell, channels, target = certified_target(frame, audit)
    eased = verify_easing(audit["presentation"], target)
    camera = product(vector(frame["camera_projection"], 16, "fixed camera projection"),
                     vector(frame["camera_view"], 16, "fixed camera view"))
    mvps = qualify_fit(audit, parts, camera, model_path)
    draws = qualify_draws(audit, parts, mvps, eased)
    probes, (foreground, front, hidden), counts = source_selection(report, audit, parts, atlas, camera, mvps)
    gain = creature_gain_from_pair(eased, audit["environment"])
    expected = [source_rgba(sample["source_linear_rgba"], gain) for _, _, sample in probes]

    # The chosen source triangles, coordinates, texels and expectations are
    # now fixed. Archived captured values never select or replace a probe.
    width, height = EXTENT
    depth = audit["depth"]
    require_frame_id(audit, depth, IDS, "same-frame legacy wearable depth")
    require(depth["file"] == DEPTH_FILE, "wrong same-frame legacy wearable depth artifact")
    verify_depth_profile({**depth, "file": HELD_DEPTH_FILE, "item_instance": depth["armor_instance"]},
                         {**audit, "item_instance": audit["armor_instance"]}, width, height)
    payload = (report_path.parent / DEPTH_FILE).read_bytes()
    require(len(payload) == depth["bytes"], "truncated same-frame legacy wearable world depth")
    control = check_world_depth(payload, width, foreground, front)
    require(hidden.depth - control["observed_depth"] > DEPTH_TOLERANCE,
            "independent rigid body foreground is not separated from the legacy helmet depth")
    require(frame["file"] == ITEM + ".png", "wrong same-frame legacy wearable PNG")
    png = (report_path.parent / frame["file"]).read_bytes()
    w, h, pixels = decode_png_rgba(png)
    require((w, h) == EXTENT, "wrong same-frame legacy wearable PNG extent")
    start = audit["worn_range"][0]
    results = []
    for (pixel, hit, sample), expected_rgba in zip(probes, expected, strict=True):
        depth_join = check_world_depth(payload, width, pixel, Hit(hit.depth, hit.margin, start + hit.primitive))
        x, y = pixel
        offset = 4 * ((height - 1 - y) * width + x)
        actual = list(pixels[offset:offset + 4])
        verify_rgba(pixel, expected_rgba, actual)
        # The identical head/hat draws have the same source primitive and
        # interpolants, so D24 proves the surface without picking an instance.
        del depth_join["queue_index"]
        results.append({**depth_join, **sample, "source_primitive": hit.primitive,
                        "equivalent_queue_indices": [start + hit.primitive, start + hit.primitive + len(parts)],
                        "expected_rgba": expected_rgba, "observed_rgba": actual})
    return {"schema": RESULT_SCHEMA, "passed": True,
            "identity": {name: audit[name] for name in (*IDS, "creature_generation")},
            "field": {"cell": cell, "channels": channels, "target": target, "eased": eased, "encoded_gain": gain,
                      "incarnation": audit["sample"]["field_incarnation"], "revision": audit["sample"]["field_revision"]},
            "actual_issues": draws, "source_counts": counts, "probes": results,
            "foreground": {**control, "hidden_source_depth": hidden.depth},
            "inputs": {"report_sha256": sha256(report_bytes), "fixture_sha256": sha256(fixture_bytes),
                       "png_sha256": sha256(png), "depth_sha256": sha256(payload), "asset_sha256": ASSET_HASHES,
                       "runtime_model": model_path.as_posix(), "runtime_atlas": atlas_path.as_posix()},
            "thresholds": {"margin": PROBE_MARGIN, "separation_px": PROBE_SEPARATION,
                           "depth": DEPTH_TOLERANCE, "RGB": RGB_TOLERANCE},
            "coverage": {"source_primitives": 4, "attachment_issues": 8,
                         "direct_RGB_source_primitives": [0, 1], "direct_RGB_unobserved_primitives": [2, 3]},
            "scope": "one ordinary legacy leather helmet with a current carrier field and a fixed equipped frame"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", required=True, type=Path)
    parser.add_argument("--fixture", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        result = verify_capture(args.report, args.fixture)
    except (KeyError, TypeError, ValueError, OSError) as error:
        result = {"schema": RESULT_SCHEMA, "passed": False, "failure": str(error)}
    with args.output.open("x", encoding="utf-8", newline="\n") as handle:
        json.dump(result, handle, indent=2)
        handle.write("\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
