"""Verify the ordinary world-lit procedural first-person wood_pickaxe rod."""

import argparse
import json
import math
from pathlib import Path

from engine_creature_torso_material_reference import project
from engine_fp_arm_material_reference import (
    ATLAS_REL as ARM_TEXTURE_REL, ATLAS_SHA as ARM_TEXTURE_SHA, IDENTITY, SHADER_HASHES,
    exact_fields, hit_depth, source_cubes, verify_color_readback, verify_identity,
)
from engine_fp_held_block_reference import INDICES, POSITIONS, UVS, mesh_hash, source_pose as idle_arm_pose
from engine_fp_tool_depth_readback_state import verify_state
from engine_legacy_fp_reference import decode_png_rgba, int_in, reference_rgba, require, sha256
from engine_legacy_held_carrier_occlusion import three_spread
from engine_modern_fp_tool_occlusion import (
    ARM_GEOMETRY, ARM_REL, ARM_SHA, CUBE_POSITIONS, CUBE_INDICES, DEPTH_TOLERANCE, EXTENT,
    FP_MVP_TOLERANCE, TOOL_DEF_SHA, check_depth, depth_stages, mat_close, product, read_pinned, scale, translate,
)
from engine_modern_fp_tool_reference import PROBE_MARGIN, PROBE_SEPARATION, RGB_TOLERANCE, close, numbers, verify_field


ROOT = Path(__file__).resolve().parents[1]
SCHEMA = "fp-procedural-reference.v1"
FIXTURE_SCHEMA = "fp-procedural-reference-fixture.v1"
ROOM = "interior-lit"
ITEM = "wood_pickaxe"
ITEM_DEFINITION = Path("content/items/wood_pickaxe.json")
RGBA_FILE = "fp-procedural.pre-gui.rgba8"
TEXTURE_FILE = "fp-procedural.texture-level0.rgba8"
METAL = (180, 185, 195, 255)
SELECTOR = [185, 190, 200]
REQUEST = {"subject": "item", "ids": [ITEM], "perspective": "first", "hand": "right",
           "light": ROOM, "width": 1600, "height": 900, "scale": 1, "mode": "creative",
           "body": "male", "interaction": "", "pin_actor": False, "require_fp_procedural_material": True}
THRESHOLDS = {"rgb": RGB_TOLERANCE, "depth": DEPTH_TOLERANCE, "matrix": FP_MVP_TOLERANCE,
              "margin": PROBE_MARGIN, "separation_pixels": PROBE_SEPARATION}


def rod_transform(socket):
    # ToolParts fallback source. Map JSON Y to arm -Z and lean 28 degrees.
    c, s = math.cos(math.radians(28)), math.sin(math.radians(28))
    displacement = (0, .18 * s * .85, -.18 * c * .85)
    offset = tuple(a + b for a, b in zip(socket, displacement, strict=True))
    source_extents = (.07, .07 * c + .38 * s, .07 * s + .38 * c)
    return offset, tuple(max(.04, v * .85) for v in source_extents)


def source_pose(raw_arm, motion):
    # The absent GLTF never contributes a hand offset, turn or item scale.
    arms, socket, root, _ = idle_arm_pose(raw_arm, motion)
    offset, size = rod_transform(socket)
    return arms, socket, root, offset, size, product(root, translate(*offset), scale(*size))


def select_probes(arms, rod):
    right, left, target = {}, {}, {}
    for hand, _, _, mvp in arms:
        project(CUBE_POSITIONS, CUBE_INDICES, mvp, *EXTENT, -1, right if hand == "right" else left)
    for face in range(6):
        project(POSITIONS, INDICES[6 * face:6 * (face + 1)], rod, *EXTENT, face, target, UVS)
    # All UVs sample the same single opaque MetalTex texel. There is no
    # adjacent texel to exclude near a coordinate boundary.
    visible = {p: hit for p, hit in target.items() if hit.margin >= PROBE_MARGIN
               and hit.depth + DEPTH_TOLERANCE < min(hit_depth(right, p), hit_depth(left, p))}
    counts = {"right_arm_raster": len(right), "left_arm_raster": len(left), "rod_raster": len(target),
              "visible_opaque_candidates": len(visible)}
    try:
        selected = three_spread(visible)
    except ValueError as error:
        raise ValueError(f"fixed procedural rod cannot support three separated probes: {counts}") from error
    return [(p, visible[p], hit_depth(right, p)) for p in selected], counts


def check_item_sources(original, staged, missing_model):
    require(missing_model.is_absolute() and missing_model.suffix == ".gltf" and not missing_model.exists(),
            "procedural route requires one absent external .gltf")
    require(original["id"] == ITEM and original["model"] == "models/items/wood_pickaxe/model.gltf"
            and Path(staged["model"]) == missing_model
            and json.dumps(staged | {"model": original["model"]}, sort_keys=True) == json.dumps(original, sort_keys=True),
            "procedural staged definition must change only the original wood_pickaxe model")


def fixture_sources(fixture, folder):
    require(fixture["schema"] == FIXTURE_SCHEMA and fixture["room"] == ROOM,
            "unregistered procedural rod fixture")
    request = json.loads(read_pinned(folder / fixture["request"], fixture["request_sha256"]))
    require(exact_fields(request, REQUEST), "wrong staged fixed procedural capture request")
    for flag in ("require_modern_fp_tool", "require_fp_tool_occlusion", "require_fp_arm_material",
                 "require_fp_held_block_material"):
        require(request.get(flag, False) is False, "staged procedural route must use its independent evidence path")
    require(fixture["item_definition_sha256"] == TOOL_DEF_SHA, "wrong pinned original wood_pickaxe definition")
    original = json.loads(read_pinned(folder / fixture["item_definition"], TOOL_DEF_SHA))
    read_pinned(ROOT / ITEM_DEFINITION, TOOL_DEF_SHA)
    staged = json.loads(read_pinned(folder / fixture["staged_item_definition"], fixture["staged_item_definition_sha256"]))
    runtime = (folder / fixture["runtime_item_definition"]).resolve()
    require(runtime.is_relative_to(ROOT / "bin/resource_packs"), "procedural override definition lacks its world pack path")
    missing_model = Path(fixture["missing_model_path"])
    check_item_sources(original, staged, missing_model)
    for key, suffix, digest in (("arm_geometry", ARM_REL, ARM_SHA), ("arm_skin", ARM_TEXTURE_REL, ARM_TEXTURE_SHA)):
        live = (folder / fixture[f"runtime_{key}"]).resolve()
        require(fixture[f"{key}_sha256"] == digest and live == (ROOT / "bin" / suffix).resolve(),
                f"wrong pinned effective procedural {key}")
        read_pinned(live, digest)
    arm = json.loads(read_pinned(folder / fixture["arm_geometry"], ARM_SHA))
    arm_atlas = decode_png_rgba(read_pinned(folder / fixture["arm_skin"], ARM_TEXTURE_SHA))
    return request, arm, arm_atlas, missing_model


def qualify_frame(report, request):
    require(report["passed"] is True and report["request"] == request and len(report["frames"]) == 1,
            "native report differs from the fixed procedural request")
    frame, = report["frames"]
    audit = frame["fp_procedural"]
    require(exact_fields(frame, {"id": ITEM, "active_item": ITEM, "subject": "item", "file": f"{ITEM}.png",
                                 "stage": "static", "carry_hands": 0, "active_count": 1})
            and exact_fields(audit, {"id": ITEM, "hand": "right"})
            and int_in(audit["capture_sequence"], frame["capture_sequence"], frame["capture_sequence"]),
            "wrong actual active right-hand procedural inventory entry")
    occlusion = audit["occlusion"]
    arm_path = (Path(occlusion["arm_directory"]) / occlusion["arm_file"]).resolve()
    require(exact_fields(occlusion, {"species": "human", "backend": "bone_skeleton", "has_arm_source": True,
                                     "appearance": "male/short/chestnut", "geometry": ARM_GEOMETRY})
            and arm_path == (ROOT / "bin" / ARM_REL).resolve(), "wrong effective authored procedural arm geometry")
    return frame, audit


def verify_binder(row, program, texture, gain):
    require(exact_fields(row, {"program": program, "texture": texture, "linked": True}),
            "actual procedural rod program or metal texture differs")
    require(numbers(row["source_uv"], 48, "procedural source UV") == tuple(n for uv in UVS for n in uv)
            and len(row["source_indices"]) == len(INDICES)
            and all(int_in(a, b, b) for a, b in zip(row["source_indices"], INDICES, strict=True)),
            "procedural rod source UV/index order differs")
    require(exact_fields(row, {"primitive_mode": 4, "index_type": 0x1405,
                               "position_enabled": True, "position_type": 0x1406,
                               "position_size": 3, "position_stride": 20, "position_offset": 0,
                               "position_normalized": False, "position_integer": False,
                               "uv_enabled": True, "uv_type": 0x1406, "uv_size": 2, "uv_stride": 20, "uv_offset": 12,
                               "uv_normalized": False, "uv_integer": False})
            and all(int_in(row[k], 1, 2**32 - 1) for k in ("vao", "position_buffer", "uv_buffer", "element_buffer"))
            and row["position_buffer"] == row["uv_buffer"], "actual procedural indexed float32 VAO layout differs")
    require(exact_fields(row, {"active_texture": 0x84C0, "sampler_binding": 0, "sampler_value": 0,
                               "anim_frame_location": -1, "anim_frame_count_location": -1,
                               "anim_frame_value": -1, "anim_frame_count_value": -1})
            and all(int_in(row[k], 0, 2**31 - 1) for k in ("light_location", "sampler_location")),
            "actual procedural world shader uniforms or sampler differ")
    close(row["light_intensity"], gain, "actual procedural shader gain differs from independent eye field")
    require(exact_fields(row, {"texture_width": 1, "texture_height": 1, "red_type": 0x8C17,
                               "min_filter": 0x2600, "mag_filter": 0x2600,
                               "wrap_s": 0x2901, "wrap_t": 0x2901, "base_level": 0, "color_bits": [8, 8, 8, 8]})
            and type(row["internal_format"]) is int and row["internal_format"] in (0x1908, 0x8058)
            and int_in(row["max_level"], 0, 2**31 - 1),
            "actual procedural metal texture must use normalized RGBA8 level zero with nearest/repeat")
    require(exact_fields(row, {"depth_test": True, "depth_write": True, "depth_func": 0x0201,
                               "cull": False, "blend": True, "framebuffer_srgb": False,
                               "blend_src_rgb": 0x0302, "blend_dst_rgb": 0x0303,
                               "blend_src_alpha": 0x0302, "blend_dst_alpha": 0x0303,
                               "blend_equation_rgb": 0x8006, "blend_equation_alpha": 0x8006})
            and row["color_write"] == [True] * 4 and all(type(v) is bool for v in row["color_write"]),
            "actual procedural depth/color state differs from the opaque source composition")


def verify_draw(audit, pose, arm_cubes, missing_model, gain):
    arms, socket, root, offset, extent, rod = pose
    material = audit["procedural_material"]
    verify_identity(material, audit, IDENTITY, "procedural rod issue")
    require(exact_fields(material, {"id": ITEM, "requested": True, "issued": True, "overflow": False,
                                    "unsupported": False, "left": False, "world_requested": True,
                                    "world_program_ready": True, "texture_role": "metal_solid", "source_read": False,
                                    "fallback_rod": True, "parsed_part_count": 0, "part_count": 1, "issued_parts": 1})
            and Path(material["model_path"]) == missing_model,
            "one actual ordinary procedural fallback rod with absent source is required")
    require(len(material["part_rgb"]) == 3 and all(int_in(a, b, b) for a, b in zip(material["part_rgb"], SELECTOR, strict=True)),
            "procedural fallback source selector differs from the metal branch")
    program, unlit, texture = (material[k] for k in ("expected_program", "unlit_program", "metal_texture"))
    require(all(int_in(handle, 1, 2**32 - 1) for handle in (program, unlit, texture)) and program != unlit
            and int_in(material["mvp_location"], 0, 2**31 - 1), "procedural fallback requires a distinct linked world program")
    close(material["requested_intensity"], gain, "ordinary procedural program request gain")
    require(numbers(material["source_positions"], 72, "procedural source positions")
            == tuple(n for point in POSITIONS for n in point)
            and int_in(material["source_mesh_hash"], mesh_hash(), mesh_hash()),
            "procedural source positions or interleaved/index FNV differs")
    verify_binder(material["binder"], program, texture, gain)
    for key, expected in (("socket", socket), ("part_offset", offset), ("part_extent", extent)):
        for actual, value in zip(numbers(material[key], 3, key), expected, strict=True):
            close(actual, value, f"source procedural {key}")
    errors = [mat_close(material[key], expected, f"procedural {key}")
              for key, expected in (("root_mvp", root), ("bound_mvp", rod))]
    observed_arms = audit["occlusion"]["arms"]
    require(len(observed_arms) == len(arms) == len(arm_cubes) == 6, "six authored procedural arm occluder issues are required")
    arm_texture = observed_arms[0]["texture"]
    require(int_in(arm_texture, 1, 2**32 - 1) and arm_texture != texture, "procedural arm occluder texture identity differs")
    for actual, (hand, bone, ordinal, mvp), cube in zip(observed_arms, arms, arm_cubes, strict=True):
        require(exact_fields(actual, {"hand": hand, "bone": bone, "cube": ordinal, "indices": len(CUBE_INDICES),
                                      "program": program, "texture": arm_texture, "mesh_hash": cube.hash})
                and int_in(actual["mvp_location"], 0, 2**31 - 1), "wrong actual authored procedural arm occluder issue")
        errors.append(mat_close(actual["bound_mvp"], mvp, f"{hand} {bone}[{ordinal}] occluder MVP"))
    return material, max(errors)


def validate_readbacks(material, identity):
    width, height = EXTENT
    rgba, texture = material["rgba"], material["texture_readback"]
    for row, filename, extent, format_ in ((rgba, RGBA_FILE, EXTENT, "rgba8-bottom-up"),
                                           (texture, TEXTURE_FILE, (1, 1), "rgba8")):
        w, h = extent
        verify_identity(row, identity, IDENTITY, filename)
        require(exact_fields(row, {"file": filename, "format": format_, "width": w, "height": h, "bytes": w * h * 4}),
                f"wrong exact {filename} payload receipt")
        verify_color_readback(row["readback"])
    require(exact_fields(rgba, {"viewport": [0, 0, width, height], "framebuffer": 0, "read_framebuffer": 0})
            and rgba["readback"]["before"]["read_framebuffer"] == 0
            and exact_fields(texture, {"texture": material["metal_texture"], "level": 0}),
            "procedural pre-GUI framebuffer or uploaded level-zero metal texture identity differs")
    return rgba


def verify_pixel(pixel, actual, expected):
    require(len(actual) == len(expected) == 4 and actual[3] == expected[3] == 255
            and all(abs(a - b) <= RGB_TOLERANCE for a, b in zip(actual[:3], expected[:3], strict=True)),
            f"visible world-lit procedural RGBA differs at bottom-left pixel {pixel}: expected {expected}, got {actual}")


def verify_capture(report_path, fixture_path):
    report_raw, fixture_raw = report_path.read_bytes(), fixture_path.read_bytes()
    fixture = json.loads(fixture_raw)
    request, arm, arm_atlas, missing_model = fixture_sources(fixture, fixture_path.parent)
    frame, audit = qualify_frame(json.loads(report_raw), request)
    runtime_item = fixture_path.parent / fixture["runtime_item_definition"]
    if not runtime_item.exists():
        runtime_item = report_path.parent / "runtime-pack-after/items/wood_pickaxe.json"
    read_pinned(runtime_item, fixture["staged_item_definition_sha256"])
    for name, digest in SHADER_HASHES.items():
        read_pinned(ROOT / "shaders" / name, digest)
        read_pinned(ROOT / "bin/shaders" / name, digest)
    gain = verify_field(frame, audit, ROOM)
    require(int_in(frame["eye_light_packed"], 192, 192), "captured frame differs from the certified procedural eye field")
    poses = source_pose(arm, audit["occlusion"]["motion"])
    arms, _, _, _, _, rod = poses
    arm_cubes = source_cubes(arm, (arms, None, None), arm_atlas)
    material, max_matrix_error = verify_draw(audit, poses, arm_cubes, missing_model, gain)
    selected, counts = select_probes(arms, rod)
    expected = reference_rgba(METAL, gain)

    # Probe coordinates, ordering, source texel and expected gain are fixed
    # before opening any measured color, texture or depth payload.
    rgba_receipt = validate_readbacks(material, audit)
    for stage in audit["occlusion"]["stages"]:
        state = stage["readback_state"]
        require(exact_fields(state["before"], {"read_framebuffer": 0}), "procedural depth read framebuffer differs")
        verify_state(state, state["before"], [])
    folder = report_path.parent
    stages = depth_stages(audit, folder, *EXTENT)
    texture = (folder / TEXTURE_FILE).read_bytes()
    require(texture == bytes(METAL), "actual bound procedural metal RGBA differs from the SolidTex source")
    color = (folder / RGBA_FILE).read_bytes()
    require(len(color) == rgba_receipt["bytes"], "truncated pre-GUI procedural framebuffer")
    probes = []
    for pixel, hit, right_depth in selected:
        depth = check_depth(pixel, EXTENT[0], stages, right_depth, hit.depth)
        x, y = pixel
        at = 4 * (y * EXTENT[0] + x)
        actual = list(color[at:at + 4])
        verify_pixel(pixel, actual, expected)
        probes.append({"pixel_gl": pixel, "face": hit.primitive, "margin": hit.margin, "expected_rgba": expected,
                       "observed_rgba": actual, "staged_depth": depth})
    light, binder = audit["light_sample"], material["binder"]
    return {"schema": SCHEMA, "passed": True, "identity": {key: audit[key] for key in IDENTITY},
            "profile": "ordinary unpinned right-hand world-lit procedural wood_pickaxe rod",
            "field": {"cell": light["cell"], "packed": light["packed"], "field_incarnation": light["field_incarnation"],
                      "field_revision": light["field_revision"], "independent_gain": gain},
            "ordinary_issue": {"program": binder["program"], "texture": binder["texture"], "vao": binder["vao"],
                               "vbo": binder["position_buffer"], "ebo": binder["element_buffer"], "index_count": len(INDICES),
                               "cpu_geometry_index_fnv1a64": mesh_hash(), "authored_metal_rgba": METAL,
                               "part_selector_rgb": SELECTOR, "authored_offset": poses[3], "authored_extent": poses[4]},
            "source_candidate_counts": counts, "probes": probes, "maximum_pose_matrix_error": max_matrix_error,
            "thresholds": THRESHOLDS,
            "inputs": {"report_sha256": sha256(report_raw), "fixture_sha256": sha256(fixture_raw),
                       "pre_gui_rgba_sha256": sha256(color), "level0_metal_rgba_sha256": sha256(texture),
                       "depth_sha256": [sha256(data) for data in stages], "arm_source_sha256": ARM_SHA,
                       "arm_atlas_sha256": ARM_TEXTURE_SHA, "original_item_definition_sha256": TOOL_DEF_SHA,
                       "staged_item_definition_sha256": fixture["staged_item_definition_sha256"],
                       "shader_sha256": SHADER_HASHES}}


def source_only(fixture_path):
    fixture_raw = fixture_path.read_bytes()
    _, arm, _, missing_model = fixture_sources(json.loads(fixture_raw), fixture_path.parent)
    cases = []
    for phase in (0, math.pi / 2, math.pi, 3 * math.pi / 2):
        motion = dict(use_held=False, offhand_active=False, authored_bow=False, has_animation=False,
                      carry_hands=0, use_phase=0, bow_charge=0, bow_weight=0, throw_charge=0, dig=-1,
                      wield_offset=(.12, -.08), bob_phase=phase, bob=(.008 * math.sin(phase), .006 * math.sin(2 * phase)))
        arms, socket, _, offset, extent, rod = source_pose(arm, motion)
        selected, counts = select_probes(arms, rod)
        cases.append({"idle_bob_phase": phase, "source_candidate_counts": counts,
                      "probes": [{"pixel_gl": p, "face": hit.primitive, "margin": hit.margin,
                                  "right_depth": right_depth, "rod_depth": hit.depth} for p, hit, right_depth in selected]})
    return {"schema": "fp-procedural-source-feasibility.v1", "passed": True, "native_status": "UNTESTED",
            "fixture_sha256": sha256(fixture_raw), "original_item_definition_sha256": TOOL_DEF_SHA,
            "arm_source_sha256": ARM_SHA, "missing_model_path": str(missing_model),
            "source_metal_rgba": METAL, "source_part_selector_rgb": SELECTOR, "authored_right_socket": socket,
            "source_rod_offset": offset, "source_rod_extent": extent,
            "cpu_geometry_index_fnv1a64": mesh_hash(), "thresholds": THRESHOLDS, "cases": cases}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--report", type=Path)
    mode.add_argument("--source-only", action="store_true")
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = source_only(args.fixture) if args.source_only else verify_capture(args.report, args.fixture)
    except (KeyError, TypeError, ValueError, OSError, OverflowError) as error:
        result = {"schema": "fp-procedural-source-feasibility.v1" if args.source_only else SCHEMA,
                  "passed": False, "failure": str(error)}
    with args.output.open("x", encoding="utf-8", newline="\n") as handle:
        json.dump(result, handle, indent=2)
        handle.write("\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
