"""Verify the ordinary world-lit first-person held stone block."""

import argparse
import json
import math
from pathlib import Path
import struct

from engine_creature_torso_material_reference import TEXEL_BOUNDARY_MARGIN, project
from engine_fp_arm_material_reference import (
    IDENTITY, SHADER_HASHES, exact_fields, hit_depth, verify_color_readback, verify_identity,
)
from engine_fp_tool_depth_readback_state import verify_state
from engine_legacy_fp_reference import decode_png_rgba, field_gain, finite, int_in, reference_rgba, require, sha256
from engine_legacy_held_carrier_occlusion import three_spread
from engine_modern_fp_tool_occlusion import (
    ARM_GEOMETRY, ARM_REL, ARM_SHA, CUBE_INDICES, CUBE_POSITIONS, DEPTH_TOLERANCE, EXTENT,
    FP_MVP_TOLERANCE, arm_source, check_depth, depth_stages, mat_close, product, read_pinned,
    rotate, scale, translate, view_projection,
)
from engine_modern_fp_tool_reference import (
    PROBE_MARGIN, PROBE_SEPARATION, RGB_TOLERANCE, ROOM_EYE_CELL, ROOM_LEVELS, close, numbers,
)


ROOT = Path(__file__).resolve().parents[1]
SCHEMA = "fp-held-block-reference.v1"
FIXTURE_SCHEMA = "fp-held-block-reference-fixture.v1"
ROOM = "interior-lit"
STONE = "stone"
STONE_TEXTURE = "mt_stone"
PACK_REL = Path("resource_packs/cubatarium_worldgen_cc0")
DEFINITION_REL = PACK_REL / "blocks/stone.json"
TEXTURE_REL = PACK_REL / "textures/blocks/mt_stone.png"
DEFINITION_SHA = "c2edb572f187a9b36572e95ebacfc87553f227bd9c057bc5596d3255d69a0f85"
TEXTURE_SHA = "a1716ac91b9e0f2abe3140e75f9a463a98c5a11a6732f63caa461be4874869c8"
RGBA_FILE = "fp-block.pre-gui.rgba8"
ATLAS_FILE = "fp-block.atlas-level0.rgba8"
REQUEST = {"subject": "block", "ids": [STONE], "perspective": "first", "hand": "right",
           "light": ROOM, "width": 1600, "height": 900, "scale": 1, "mode": "creative",
           "body": "male", "interaction": "", "pin_actor": False, "require_fp_held_block_material": True}
THRESHOLDS = {"rgb": RGB_TOLERANCE, "depth": DEPTH_TOLERANCE, "matrix": FP_MVP_TOLERANCE,
              "margin": PROBE_MARGIN, "separation_pixels": PROBE_SEPARATION,
              "texel_boundary": TEXEL_BOUNDARY_MARGIN}


def f32(value):
    return struct.unpack("<f", struct.pack("<f", value))[0]


# Face order and winding from InitCubeMesh. Each face spans one atlas tile.
POSITIONS = tuple(tuple(axis * .5 for axis in vertex) for vertex in (
    (-1, -1, 1), (1, -1, 1), (-1, 1, 1), (1, 1, 1),
    (1, -1, 1), (1, -1, -1), (1, 1, 1), (1, 1, -1),
    (1, -1, -1), (-1, -1, -1), (1, 1, -1), (-1, 1, -1),
    (-1, -1, -1), (-1, -1, 1), (-1, 1, -1), (-1, 1, 1),
    (-1, 1, 1), (1, 1, 1), (-1, 1, -1), (1, 1, -1),
    (-1, -1, -1), (1, -1, -1), (-1, -1, 1), (1, -1, 1),
))
INDICES = tuple(first + index for first in range(0, 24, 4) for index in (0, 1, 2, 2, 1, 3))
U_EDGES = tuple(f32(f32(1 / 6) * i) for i in range(6)) + (1.,)
UVS = tuple((U_EDGES[face + u], v) for face in range(6)
            for u, v in ((0, float(face < 4)), (1, float(face < 4)),
                         (0, float(face >= 4)), (1, float(face >= 4))))


def mesh_hash():
    data = b"".join(struct.pack("<5f", *position, *uv) for position, uv in zip(POSITIONS, UVS, strict=True))
    data += struct.pack("<36I", *INDICES)
    word = 14695981039346656037
    for byte in data:
        word = ((word ^ byte) * 1099511628211) & (2**64 - 1)
    return word


def stone_atlas(definition, image):
    require(definition.get("name") == STONE and int_in(definition.get("id"), 560, 560)
            and definition.get("textures") == [STONE_TEXTURE] * 6,
            "stone definition differs from the fixed six-face source")
    width, height, decoded = decode_png_rgba(image)
    require((width, height) == (16, 16), "wrong effective stone tile extent")
    row_bytes = width * 4
    return width * 6, height, b"".join(decoded[y:y + row_bytes] * 6 for y in range(0, len(decoded), row_bytes))


def source_pose(raw_arm, motion):
    require(all(motion[k] is False for k in ("use_held", "offhand_active", "authored_bow"))
            and motion["has_animation"] is False and finite(motion["dig"]) and motion["dig"] < 0
            and all(finite(motion[k]) and motion[k] == 0
                    for k in ("carry_hands", "use_phase", "bow_charge", "bow_weight", "throw_charge")),
            "unsupported non-idle held-block pose")
    wx, wy = numbers(motion["wield_offset"], 2, "raw wield motion")
    require(abs(wx - .12) <= .035 / 2 + FP_MVP_TOLERANCE
            and abs(wy + .08) <= .05 / 2 + FP_MVP_TOLERANCE,
            "wield offset exceeds the ordinary first-person source limits")
    phase, = numbers((motion["bob_phase"],), 1, "raw walk bob phase")
    bx, by = .008 * math.sin(phase), .006 * math.sin(2 * phase)
    require(all(abs(a - b) <= FP_MVP_TOLERANCE
                for a, b in zip(numbers(motion["bob"], 2, "applied bob"), (bx, by), strict=True)),
            "applied bob disagrees with its source phase")
    vp = view_projection(*EXTENT)
    arms = []
    for hand, sign in (("right", 1), ("left", -1)):
        socket, cubes = arm_source(raw_arm, hand)
        # The two left-arm reflections cancel in the rasterized cube transform.
        root = product(translate(sign * (.40 + wx + bx), -.78 + wy + by, -.30),
                       rotate("x", 88), rotate("y", sign * 6))
        if hand == "right":
            right_socket, right_root = socket, product(vp, root)
        arms.extend((hand, name, ordinal, product(vp, root, local)) for name, ordinal, local in cubes)
    block = product(right_root, translate(*right_socket), rotate("x", -18), rotate("y", 28), scale(.22, .22, .22))
    return arms, right_socket, right_root, block


def sample_stone(hit, atlas):
    width, height, rgba = atlas
    u, v, _ = hit.perspective(4)
    texel = (u * width, v * height)
    if not all(finite(q) and TEXEL_BOUNDARY_MARGIN <= q % 1 <= 1 - TEXEL_BOUNDARY_MARGIN for q in texel):
        return None
    x, y = (math.floor(q) % extent for q, extent in zip(texel, (width, height), strict=True))
    offset = 4 * (y * width + x)
    color = tuple(rgba[offset:offset + 4])
    return ((x, y), color) if color[3] == 255 else None


def select_probes(arms, block, atlas):
    right, left, stone = {}, {}, {}
    for hand, _, _, mvp in arms:
        project(CUBE_POSITIONS, CUBE_INDICES, mvp, *EXTENT, -1, right if hand == "right" else left)
    for face in range(6):
        project(POSITIONS, INDICES[face * 6:(face + 1) * 6], block, *EXTENT, face, stone, UVS)
    visible, texels = {}, {}
    for pixel, hit in stone.items():
        if hit.margin < PROBE_MARGIN or hit.depth + DEPTH_TOLERANCE >= min(hit_depth(right, pixel), hit_depth(left, pixel)):
            continue
        sample = sample_stone(hit, atlas)
        if sample is not None:
            visible[pixel] = hit
            texels[pixel] = sample
    counts = {"right_arm_raster": len(right), "left_arm_raster": len(left), "stone_raster": len(stone),
              "visible_opaque_candidates": len(visible)}
    try:
        selected = three_spread(visible)
    except ValueError as exc:
        raise ValueError(f"fixed held-block geometry cannot support three separated probes: {counts}") from exc
    return [(pixel, visible[pixel], hit_depth(right, pixel), *texels[pixel]) for pixel in selected], counts


def fixture_sources(fixture, folder):
    require(fixture["schema"] == FIXTURE_SCHEMA and fixture["room"] == ROOM,
            "unregistered held stone fixture")
    request = json.loads(read_pinned(folder / fixture["request"], fixture["request_sha256"]))
    require(exact_fields(request, REQUEST), "wrong staged fixed held-stone capture request")
    for flag in ("require_modern_fp_tool", "require_fp_tool_occlusion", "require_fp_arm_material"):
        require(request.get(flag, False) is False, "staged held stone must use its independent evidence path")
    sources = (("stone_definition", DEFINITION_REL, DEFINITION_SHA),
               ("stone_texture", TEXTURE_REL, TEXTURE_SHA), ("arm_geometry", ARM_REL, ARM_SHA))
    source_bytes = {}
    for key, suffix, digest in sources:
        runtime = (folder / fixture[f"runtime_{key}"]).resolve()
        require(fixture[f"{key}_sha256"] == digest and runtime == (ROOT / "bin" / suffix).resolve(),
                f"wrong pinned effective {key} source")
        source_bytes[key] = read_pinned(folder / fixture[key], digest)
        read_pinned(runtime, digest)
    atlas = stone_atlas(json.loads(source_bytes["stone_definition"]), source_bytes["stone_texture"])
    staged_atlas = read_pinned(folder / fixture["source_atlas_rgba"], fixture["source_atlas_rgba_sha256"])
    require(staged_atlas == atlas[2], "staged atlas differs from independent UTextureCube row/face packing")
    return request, json.loads(source_bytes["arm_geometry"]), atlas


def qualify_frame(report, request):
    require(report["passed"] is True and report["request"] == request and len(report["frames"]) == 1,
            "native report differs from the fixed held-stone request")
    frame, = report["frames"]
    audit = frame["fp_held_block"]
    require(exact_fields(frame, {"id": STONE, "active_item": STONE, "subject": "block", "file": "stone.png",
                                 "stage": "static", "carry_hands": 0}) and int_in(frame["active_count"], 1, 2**31 - 1)
            and exact_fields(audit, {"id": STONE, "hand": "right"}), "wrong active held stone inventory entry")
    require(all(int_in(audit[key], 1, 2**64 - 1) for key in ("capture_sequence", "world_epoch", "actor_id"))
            and all(int_in(audit[key], 0, 2**64 - 1) for key in ("streaming_frame_epoch", "item_instance"))
            and exact_fields(frame, {key: audit[key] for key in IDENTITY if key not in ("actor_id", "item_instance")})
            and int_in(frame["active_item_instance"], audit["item_instance"], audit["item_instance"])
            and int_in(audit["audit_sequence"], audit["capture_sequence"], audit["capture_sequence"])
            and frame["positions"] == audit["positions"], "stale block frame, actor position, or inventory instance")
    occlusion = audit["occlusion"]
    arm_path = (Path(occlusion["arm_directory"]) / occlusion["arm_file"]).resolve()
    require(exact_fields(occlusion, {"species": "human", "backend": "bone_skeleton", "has_arm_source": True,
                                     "appearance": "male/short/chestnut", "geometry": ARM_GEOMETRY})
            and arm_path == (ROOT / "bin" / ARM_REL).resolve(), "wrong effective authored arm geometry")
    return frame, audit


def verify_field(frame, audit):
    light = audit["light_sample"]
    eye = numbers(audit["positions"]["eye_position"], 3, "physical actor eye")
    sky, block = ROOM_LEVELS[ROOM]
    packed = sky | (block << 4)
    require(exact_fields(light, {"physical": True, "ready": True, "state": 2, "sky": sky,
                                 "block_light": block, "packed": packed, "cell": ROOM_EYE_CELL})
            and all(type(axis) is int for axis in light["cell"])
            and light["cell"] == [math.floor(n + .5) for n in eye]
            and int_in(frame["eye_light_packed"], packed, packed)
            and all(int_in(light[key], 1, 2**64 - 1) for key in ("field_incarnation", "field_revision")),
            "held stone eye lacks the predeclared current physical field")
    gain = field_gain(sky, block, audit["environment"])
    close(audit["item_light_intensity"], gain, "CPU held stone eye-field gain")
    return gain


def verify_binder(row, program, texture, gain, extent):
    width, height = extent
    require(row["linked"] is True and int_in(row["program"], program, program)
            and int_in(row["texture"], texture, texture), "actual held stone program or catalog texture differs")
    require(numbers(row["source_uv"], 48, "held stone source UV") == tuple(n for uv in UVS for n in uv)
            and len(row["source_indices"]) == len(INDICES)
            and all(int_in(actual, source, source) for actual, source in zip(row["source_indices"], INDICES, strict=True)),
            "held stone source UV/index order differs")
    require(exact_fields(row, {"primitive_mode": 4, "index_type": 0x1405,
                               "position_enabled": True, "position_type": 0x1406,
                               "position_size": 3, "position_stride": 20, "position_offset": 0,
                               "position_normalized": False, "position_integer": False,
                               "uv_enabled": True, "uv_type": 0x1406, "uv_size": 2, "uv_stride": 20, "uv_offset": 12,
                               "uv_normalized": False, "uv_integer": False})
            and all(int_in(row[key], 1, 2**32 - 1) for key in ("vao", "position_buffer", "uv_buffer", "element_buffer"))
            and row["position_buffer"] == row["uv_buffer"], "actual held stone indexed float32 VAO layout differs")
    require(exact_fields(row, {"active_texture": 0x84C0, "sampler_binding": 0, "sampler_value": 0,
                               "anim_frame_location": -1, "anim_frame_count_location": -1,
                               "anim_frame_value": -1, "anim_frame_count_value": -1})
            and all(int_in(row[key], 0, 2**31 - 1) for key in ("light_location", "sampler_location")),
            "actual world-lit held stone program sampler or lighting uniforms differ")
    close(row["light_intensity"], gain, "actual held stone shader gain differs from the independent eye field")
    require(exact_fields(row, {"texture_width": width, "texture_height": height, "red_type": 0x8C17,
                               "min_filter": 0x2600, "mag_filter": 0x2600,
                               "wrap_s": 0x2901, "wrap_t": 0x2901, "base_level": 0, "color_bits": [8, 8, 8, 8]})
            and type(row["internal_format"]) is int and row["internal_format"] in (0x1908, 0x8058)
            and int_in(row["max_level"], 0, 2**31 - 1),
            "actual stone atlas must use normalized RGBA8 level zero with nearest/repeat")
    require(exact_fields(row, {"depth_test": True, "depth_write": True, "depth_func": 0x0201,
                               "cull": False, "blend": True, "framebuffer_srgb": False,
                               "blend_src_rgb": 0x0302, "blend_dst_rgb": 0x0303,
                               "blend_src_alpha": 0x0302, "blend_dst_alpha": 0x0303,
                               "blend_equation_rgb": 0x8006, "blend_equation_alpha": 0x8006})
            and row["color_write"] == [True] * 4 and all(type(value) is bool for value in row["color_write"]),
            "actual held stone depth/color state differs from the opaque source composition")


def verify_draw(audit, poses, gain, atlas_extent):
    arms, socket, root, block = poses
    material = audit["block_material"]
    verify_identity(material, audit, IDENTITY, "held stone issue")
    program, unlit, texture = (material[key] for key in ("expected_program", "unlit_program", "catalog_atlas"))
    require(exact_fields(material, {"id": STONE, "atlas_name": STONE, "requested": True, "issued": True,
                                    "overflow": False, "unsupported": False, "left": False,
                                    "world_requested": True, "world_program_ready": True})
            and all(int_in(handle, 1, 2**32 - 1) for handle in (program, unlit, texture)) and program != unlit
            and int_in(material["mvp_location"], 0, 2**31 - 1),
            "one ordinary right-hand held stone draw with distinct world program is required")
    close(material["requested_intensity"], gain, "ordinary held block program request gain")
    require(numbers(material["source_positions"], 72, "held stone positions")
            == tuple(n for point in POSITIONS for n in point)
            and int_in(material["source_mesh_hash"], mesh_hash(), mesh_hash()),
            "held stone source positions or interleaved/index FNV differs")
    verify_binder(material["binder"], program, texture, gain, atlas_extent)
    for actual, expected in zip(numbers(material["socket"], 3, "bound stone socket"), socket, strict=True):
        close(actual, expected, "authored right hand socket")
    errors = [mat_close(material[key], expected, f"held stone {key}")
              for key, expected in (("root_mvp", root), ("bound_mvp", block))]
    observed_arms = audit["occlusion"]["arms"]
    require(len(observed_arms) == len(arms) == 6, "six authored arm occluder issues are required")
    arm_texture = observed_arms[0]["texture"]
    require(int_in(arm_texture, 1, 2**32 - 1) and arm_texture != texture, "arm occluder texture identity differs")
    for observed, (hand, bone, ordinal, mvp) in zip(observed_arms, arms, strict=True):
        require(exact_fields(observed, {"hand": hand, "bone": bone, "cube": ordinal,
                                       "indices": len(CUBE_INDICES), "program": program, "texture": arm_texture})
                and int_in(observed["mesh_hash"], 1, 2**64 - 1)
                and int_in(observed["mvp_location"], 0, 2**31 - 1), "wrong actual authored arm occluder issue")
        errors.append(mat_close(observed["bound_mvp"], mvp, f"{hand} {bone}[{ordinal}] occluder MVP"))
    return material, max(errors)


def validate_readbacks(material, identity, atlas_extent):
    width, height = EXTENT
    rgba = material["rgba"]
    atlas = material["atlas_readback"]
    for row, filename, size, format_ in ((rgba, RGBA_FILE, EXTENT, "rgba8-bottom-up"),
                                         (atlas, ATLAS_FILE, atlas_extent, "rgba8")):
        w, h = size
        verify_identity(row, identity, IDENTITY, filename)
        require(exact_fields(row, {"file": filename, "format": format_, "width": w, "height": h, "bytes": w * h * 4}),
                f"wrong exact {filename} payload receipt")
        verify_color_readback(row["readback"])
    require(exact_fields(rgba, {"viewport": [0, 0, width, height], "framebuffer": 0, "read_framebuffer": 0})
            and rgba["readback"]["before"]["read_framebuffer"] == 0
            and exact_fields(atlas, {"texture": material["catalog_atlas"], "level": 0}),
            "held-stone pre-GUI framebuffer or uploaded level-zero catalog atlas identity differs")
    return rgba, atlas


def verify_pixel(pixel, expected, actual):
    require(len(actual) == len(expected) == 4 and actual[3] == expected[3] == 255
            and all(abs(a - b) <= RGB_TOLERANCE for a, b in zip(actual[:3], expected[:3], strict=True)),
            f"visible world-lit stone RGBA differs at bottom-left pixel {pixel}: expected {expected}, got {actual}")


def verify_capture(report_path, fixture_path):
    report_raw, fixture_raw = report_path.read_bytes(), fixture_path.read_bytes()
    request, raw_arm, source_atlas = fixture_sources(json.loads(fixture_raw), fixture_path.parent)
    frame, audit = qualify_frame(json.loads(report_raw), request)
    for name, digest in SHADER_HASHES.items():
        read_pinned(ROOT / "shaders" / name, digest)
        read_pinned(ROOT / "bin/shaders" / name, digest)
    gain = verify_field(frame, audit)
    poses = source_pose(raw_arm, audit["occlusion"]["motion"])
    arms, _, _, block = poses
    material, matrix_error = verify_draw(audit, poses, gain, source_atlas[:2])
    selected, counts = select_probes(arms, block, source_atlas)
    expected_colors = [reference_rgba(color, gain) for _, _, _, _, color in selected]

    # The probe coordinates, order, visibility, texels and RGBA expectations
    # are fixed before any opened capture payload can influence a decision.
    rgba_receipt, atlas_receipt = validate_readbacks(material, audit, source_atlas[:2])
    for stage in audit["occlusion"]["stages"]:
        state = stage["readback_state"]
        require(exact_fields(state["before"], {"read_framebuffer": 0}), "depth stage read framebuffer differs")
        verify_state(state, state["before"], [])
    folder = report_path.parent
    stages = depth_stages(audit, folder, *EXTENT)
    actual_atlas = (folder / ATLAS_FILE).read_bytes()
    require(len(actual_atlas) == atlas_receipt["bytes"] and actual_atlas == source_atlas[2],
            "actual bound stone level-zero RGBA differs from the pinned authored tiles")
    raw_color = (folder / RGBA_FILE).read_bytes()
    require(len(raw_color) == rgba_receipt["bytes"], "truncated pre-GUI FP stone framebuffer")
    probes = []
    for (pixel, hit, right_depth, texel, source), expected in zip(selected, expected_colors, strict=True):
        depth = check_depth(pixel, EXTENT[0], stages, right_depth, hit.depth)
        x, y = pixel
        offset = 4 * (y * EXTENT[0] + x)
        actual = list(raw_color[offset:offset + 4])
        verify_pixel(pixel, expected, actual)
        probes.append({"pixel_gl": pixel, "face": hit.primitive, "margin": hit.margin, "texel_xy": texel,
                       "authored_rgba": source, "expected_rgba": expected, "observed_rgba": actual, "staged_depth": depth})
    light = audit["light_sample"]
    binder = material["binder"]
    return {"schema": SCHEMA, "passed": True, "identity": {key: audit[key] for key in IDENTITY},
            "profile": "ordinary right-hand world-lit stone560, fixed unpinned interior-lit frame",
            "field": {"cell": light["cell"], "packed": light["packed"], "field_incarnation": light["field_incarnation"],
                      "field_revision": light["field_revision"], "independent_gain": gain},
            "ordinary_issue": {"program": binder["program"], "texture": binder["texture"], "vao": binder["vao"],
                               "vbo": binder["position_buffer"], "ebo": binder["element_buffer"],
                               "cpu_geometry_index_fnv1a64": mesh_hash(), "index_count": len(INDICES)},
            "source_candidate_counts": counts, "probes": probes, "maximum_pose_matrix_error": matrix_error,
            "thresholds": THRESHOLDS,
            "inputs": {"report_sha256": sha256(report_raw), "fixture_sha256": sha256(fixture_raw),
                       "pre_gui_rgba_sha256": sha256(raw_color), "level0_stone_rgba_sha256": sha256(actual_atlas),
                       "depth_sha256": [sha256(data) for data in stages], "arm_source_sha256": ARM_SHA,
                       "stone_definition_sha256": DEFINITION_SHA, "stone_texture_sha256": TEXTURE_SHA,
                       "shader_sha256": SHADER_HASHES}}


def source_only(fixture_path):
    fixture_raw = fixture_path.read_bytes()
    _, raw_arm, atlas = fixture_sources(json.loads(fixture_raw), fixture_path.parent)
    cases = []
    for phase in (0, math.pi / 2, math.pi, 3 * math.pi / 2):
        motion = dict(use_held=False, offhand_active=False, authored_bow=False, has_animation=False,
                      carry_hands=0, use_phase=0, bow_charge=0, bow_weight=0, throw_charge=0, dig=-1,
                      wield_offset=(.12, -.08), bob_phase=phase, bob=(.008 * math.sin(phase), .006 * math.sin(2 * phase)))
        arms, _, _, block = source_pose(raw_arm, motion)
        selected, counts = select_probes(arms, block, atlas)
        cases.append({"idle_bob_phase": phase, "source_candidate_counts": counts,
                      "probes": [{"pixel_gl": pixel, "face": hit.primitive, "margin": hit.margin,
                                  "texel_xy": texel, "authored_rgba": rgba, "right_depth": right_depth,
                                  "block_depth": hit.depth} for pixel, hit, right_depth, texel, rgba in selected]})
    return {"schema": "fp-held-block-source-feasibility.v1", "passed": True, "native_status": "UNTESTED",
            "fixture_sha256": sha256(fixture_raw), "arm_source_sha256": ARM_SHA,
            "stone_definition_sha256": DEFINITION_SHA, "stone_texture_sha256": TEXTURE_SHA,
            "source_atlas_sha256": sha256(atlas[2]), "source_atlas_extent": atlas[:2],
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
        result = {"schema": "fp-held-block-source-feasibility.v1" if args.source_only else SCHEMA,
                  "passed": False, "failure": str(error)}
    with args.output.open("x", encoding="utf-8", newline="\n") as handle:
        json.dump(result, handle, indent=2)
        handle.write("\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
