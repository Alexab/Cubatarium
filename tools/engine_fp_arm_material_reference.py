"""Verify the ordinary world-lit FP arm in the fixed right-wood-pickaxe room."""

import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path
import struct

from engine_creature_torso_material_reference import CUBE_FACES, UV_CORNERS, project, sample_atlas
from engine_fp_tool_depth_readback_state import verify_state
from engine_legacy_fp_reference import decode_png_rgba, int_in, reference_rgba, require, sha256
from engine_legacy_held_carrier_occlusion import three_spread
from engine_modern_fp_tool_occlusion import (
    ARM_GEOMETRY, ARM_REL, ARM_SHA, DEPTH_TOLERANCE, EXTENT, FP_MVP_TOLERANCE,
    TOOL_DEF_SHA, check_depth, depth_stages, load, read_pinned,
    reference_depth, source_pose, verify_pose,
)
from engine_modern_fp_tool_reference import (
    ITEM, PROBE_MARGIN, PROBE_SEPARATION, RGB_TOLERANCE, TEXEL, authored_asset, close, numbers,
    verify_draws, verify_field,
)


ROOT = Path(__file__).resolve().parents[1]
SCHEMA = "fp-arm-material-reference.v1"
ATLAS_REL = Path("models/creatures/human/textures/appearance_male_chestnut.png")
ATLAS_SHA = "f9a5f5ac913848f162c6b28386b5ccb4bd9ebfc9b15ce18fa55fab256d5b0f9d"
SHADER_HASHES = {
    "vshader.glsl": "13a3bf316f000e0f3fb863656f08dd88ac4e96b7e8ddb95d5ffceeab37401dd9",
    "fshader_fp_legacy_item.glsl": "0b10ae37bda5439d7e69c7a61c102e5137f09454939648162a3ece72489b9733",
}
SKIN_KEY = "human/appearance_male_chestnut"
ROOM = "interior-lit"
RGBA_FILE = "fp-arm.pre-gui.rgba8"
ATLAS_FILE = "fp-arm.skin-level0.rgba8"
IDENTITY = ("capture_sequence", "streaming_frame_epoch", "world_epoch", "actor_id", "item_instance")
FACES = tuple(vertex for face in CUBE_FACES for vertex in face)
INDICES = tuple(4 * face + index for face in range(6) for index in (0, 1, 2, 2, 1, 3))


@dataclass(frozen=True)
class SourceCube:
    hand: str
    bone: str
    ordinal: int
    mvp: tuple
    uvs: tuple

    @property
    def hash(self):
        """Existing FpArmDrawAudit's FNV of actual float32 position/UV vertices."""
        word = 14695981039346656037
        for position, uv in zip(FACES, self.uvs, strict=True):
            for byte in struct.pack("<5f", *position, *uv):
                word = ((word ^ byte) * 1099511628211) & (2**64 - 1)
        return word


def box_uv(cube, extent, mirrored):
    """Independent authored Box UV unfold with the source half-texel inset."""
    require(set(cube) == {"origin", "size", "uv"}
            and all(int_in(n, 1, 256) for n in cube["size"])
            and all(int_in(n, 0, 255) for n in cube["uv"]), "unsupported source arm Box UV")
    width, height = extent
    w, h, d = cube["size"]
    u, v = cube["uv"]
    faces = ((u + d + w + d, v + d, u + d + w + d + w, v + d + h),
             (u + d + w, v + d, u + d + w + d, v + d + h),
             (u + d, v + d, u + d + w, v + d + h),
             (u, v + d, u + d, v + d + h),
             (u + d, v, u + d + w, v + d),
             (u + d + w, v, u + d + w + w, v + d))
    uvs = []
    for face, ((left, top, right, bottom), corners) in enumerate(zip(faces, UV_CORNERS, strict=True)):
        require(0 <= left < right <= width and 0 <= top < bottom <= height, "source arm UV outside skin atlas")
        ul, ur = (left + .5) / width, (right - .5) / width
        vt, vb = (top + .5) / height, (bottom - .5) / height
        if mirrored and face in (1, 3):
            ul, ur = ur, ul
        points = {"bl": (ul, vb), "br": (ur, vb), "tl": (ul, vt), "tr": (ur, vt)}
        uvs.extend(points[corner] for corner in corners)
    return tuple(uvs)


def source_cubes(raw_arm, poses, atlas):
    model = raw_arm[ARM_GEOMETRY]
    require(atlas[:2] == (model["texturewidth"], model["textureheight"]) == (256, 256),
            "fixed source arm atlas extent differs from authored Box UV")
    bones = {bone["name"]: bone for bone in model["bones"]}
    return [SourceCube(hand, bone, ordinal, tuple(mvp),
                       box_uv(bones[bone]["cubes"][ordinal], atlas[:2], bones[bone].get("mirror", False)))
            for hand, bone, ordinal, mvp in poses[0]]


def hit_depth(hits, pixel):
    hit = hits.get(pixel)
    return hit.depth if hit else 1.


def select_probes(cubes, geometry, poses, atlas):
    width, height = EXTENT
    depth_only_right, tool, left = reference_depth(width, height, geometry, poses)
    right = {}
    for index, cube in enumerate(cubes):
        if cube.hand == "right":
            project(FACES, INDICES, cube.mvp, width, height, index, right, cube.uvs)
    visible, texels = {}, {}
    for pixel, hit in right.items():
        if hit.margin < PROBE_MARGIN or hit.depth + DEPTH_TOLERANCE >= min(hit_depth(tool, pixel), hit_depth(left, pixel)):
            continue
        sample = sample_atlas(hit, *atlas)
        if sample is not None:
            visible[pixel] = hit
            texels[pixel] = sample
    selected = three_spread(visible)
    hidden = [pixel for pixel in depth_only_right.keys() & tool.keys()
              if min(depth_only_right[pixel].margin, tool[pixel].margin) >= PROBE_MARGIN
              and depth_only_right[pixel].depth + DEPTH_TOLERANCE < min(tool[pixel].depth, hit_depth(left, pixel))]
    require(hidden, "fixed arm pose lacks the independent foreground tool-depth control")
    control = max(hidden, key=lambda pixel: (min(depth_only_right[pixel].margin, tool[pixel].margin), pixel))
    counts = {"right_arm_raster": len(right), "visible_opaque_candidates": len(visible),
              "foreground_arm_candidates": len(hidden)}
    return ([(pixel, visible[pixel], *texels[pixel]) for pixel in selected],
            (control, depth_only_right[control], tool[control]), counts)


def fixture_inputs(report, fixture, folder):
    width, height = EXTENT
    request = report["request"]
    require(fixture["schema"] == "modern-fp-tool-reference-fixture.v1" and fixture["item"] == ITEM
            and fixture["extent"] == [width, height] and fixture["expected_texel"] == list(TEXEL),
            "unregistered preregistered arm/tool fixture")
    require(report["passed"] is True and request["pin_actor"] is False and request["light"] == ROOM
            and request["require_modern_fp_tool"] is True and request["require_fp_tool_occlusion"] is True
            and request["require_fp_arm_material"] is True and request["ids"] == [ITEM]
            and request["interaction"] == "" and request["perspective"] == "first"
            and request["hand"] == "right" and request["subject"] == "item"
            and [request["width"], request["height"]] == [width, height] and len(report["frames"]) == 1,
            "unexpected fixed world-lit arm capture request")
    frame, = report["frames"]
    audit = frame["modern_fp_tool"]
    require(frame["id"] == frame["active_item"] == audit["id"] == ITEM and audit["hand"] == "right"
            and frame["stage"] == "static" and frame["carry_hands"] == 0,
            "ordinary right arm does not join the fixed active item")
    tool_path = (folder / fixture["asset_root"]).resolve()
    require(Path(audit["model_path"]).resolve() == tool_path / "model.gltf", "wrong fixed occluding tool model")
    tool = authored_asset(tool_path, fixture["asset_sha256"])
    material = audit["occlusion"]
    arm_path = (Path(material["arm_directory"]) / material["arm_file"]).resolve()
    require(material["species"] == "human" and material["backend"] == "bone_skeleton"
            and material["has_arm_source"] is True and material["appearance"] == "male/short/chestnut"
            and material["geometry"] == ARM_GEOMETRY
            and arm_path == (folder / fixture["runtime_arm_geometry"]).resolve()
            and arm_path == (ROOT / "bin" / ARM_REL).resolve(), "wrong effective authored arm skeleton/appearance")
    require(fixture["arm_geometry_sha256"] == ARM_SHA and fixture["arm_atlas_sha256"] == ATLAS_SHA,
            "unregistered arm geometry or texture source SHA")
    raw_arm = json.loads(read_pinned(arm_path, ARM_SHA))
    read_pinned(folder / fixture["arm_geometry"], ARM_SHA)
    atlas = decode_png_rgba(read_pinned(folder / fixture["arm_atlas"], ATLAS_SHA))
    runtime_atlas = (folder / fixture["runtime_arm_atlas"]).resolve()
    require(runtime_atlas == (ROOT / "bin" / ATLAS_REL).resolve(), "wrong resolved runtime arm texture")
    read_pinned(runtime_atlas, ATLAS_SHA)
    definition = json.loads(read_pinned(ROOT / "content/items/wood_pickaxe.json", TOOL_DEF_SHA))
    poses = source_pose(raw_arm, definition, load(tool_path / "model.gltf"), tool, material["motion"], width, height)
    cubes = source_cubes(raw_arm, poses, atlas)
    return frame, audit, atlas, runtime_atlas, tool, poses, cubes


def exact_fields(row, expected):
    return all(type(row[key]) is type(value) and row[key] == value for key, value in expected.items())


def gl_name(value):
    return int_in(value, 1, 2**32 - 1)


def verify_identity(row, expected, keys, subject):
    require(all(int_in(row[key], expected[key], expected[key]) for key in keys), f"{subject} frame/actor identity differs")


def verify_arm_issue(row, index, posed, cube, program, texture, gain):
    require(int_in(row["arm_issue_index"], index, index) and cube.hand == "right"
            and int_in(row["program"], program, program) and posed["program"] == program
            and int_in(row["texture"], texture, texture) and posed["texture"] == texture
            and row["linked"] is True,
            "actual arm material does not join the authored right-arm indexed issue/program/skin")
    require(numbers(row["source_uv"], 48, "raw arm UVs") == tuple(uv for point in cube.uvs for uv in point)
            and len(row["source_indices"]) == len(INDICES)
            and all(int_in(v, index, index) for v, index in zip(row["source_indices"], INDICES, strict=True)),
            "actual arm mesh UV/index order differs from the independent authored cube")
    require(exact_fields(row, {"primitive_mode": 4, "index_type": 0x1405,
                               "position_enabled": True, "position_type": 0x1406,
                               "position_size": 3, "position_stride": 20, "position_offset": 0,
                               "position_normalized": False, "position_integer": False,
                               "uv_enabled": True, "uv_type": 0x1406, "uv_size": 2, "uv_stride": 20, "uv_offset": 12,
                               "uv_normalized": False, "uv_integer": False})
            and all(gl_name(row[key]) for key in ("vao", "position_buffer", "uv_buffer", "element_buffer"))
            and row["position_buffer"] == row["uv_buffer"],
            "actual arm indexed VAO does not supply the source float32 position/UV layout")
    require(exact_fields(row, {"active_texture": 0x84C0, "sampler_binding": 0, "sampler_value": 0,
                               "anim_frame_location": -1, "anim_frame_count_location": -1,
                               "anim_frame_value": -1, "anim_frame_count_value": -1})
            and all(int_in(row[key], 0, 2**31 - 1) for key in ("light_location", "sampler_location")),
            "actual FP arm shader uniforms do not identify the world-lit level-zero program")
    close(row["light_intensity"], gain, "actual FP arm light differs from the independent current eye field")
    require(exact_fields(row, {"texture_width": 256, "texture_height": 256, "red_type": 0x8C17,
                               "min_filter": 0x2600, "mag_filter": 0x2600, "wrap_s": 0x812F, "wrap_t": 0x812F,
                               "base_level": 0})
            and row["internal_format"] in (0x1908, 0x8058)
            and row["color_bits"] == [8, 8, 8, 8] and int_in(row["max_level"], 0, 2**31 - 1),
            "bound arm skin is not the normalized RGBA8 level-zero nearest/clamp atlas")
    require(exact_fields(row, {"depth_test": True, "depth_write": True, "depth_func": 0x0201,
                               "cull": False, "blend": True, "framebuffer_srgb": False,
                               "blend_src_rgb": 0x0302, "blend_dst_rgb": 0x0303,
                               "blend_src_alpha": 0x0302, "blend_dst_alpha": 0x0303,
                               "blend_equation_rgb": 0x8006, "blend_equation_alpha": 0x8006})
            and row["color_write"] == [True] * 4
            and all(type(value) is bool for value in row["color_write"]),
            "actual world-lit arm lacks the source opaque depth/color composition")
    return {"arm_issue_index": index, "bone": cube.bone, "cube": cube.ordinal, "mesh_hash": cube.hash,
            "program": program, "texture": texture, "light_intensity": row["light_intensity"],
            "vao": row["vao"], "vbo": row["position_buffer"], "ebo": row["element_buffer"]}


def verify_arm_material(frame, audit, cubes, runtime_atlas, gain):
    occlusion = audit["occlusion"]
    material = occlusion["arm_material"]
    identity = {"capture_sequence": frame["capture_sequence"], "streaming_frame_epoch": frame["streaming_frame_epoch"],
                "world_epoch": frame["world_epoch"], "actor_id": audit["actor_id"], "item_instance": audit["item_instance"]}
    verify_identity(material, identity, IDENTITY, "actual FP arm material")
    program, unlit, texture = (material[key] for key in ("expected_program", "unlit_program", "skin_texture"))
    require(material["light_world_arms"] is True and material["world_program_ready"] is True
            and all(map(gl_name, (program, unlit, texture))) and program != unlit
            and material["skin_texture_key"] == SKIN_KEY
            and Path(material["skin_source_candidate_path"]).resolve() == runtime_atlas,
            "actual ordinary FP arm does not request the dedicated world-lit program and authored skin")
    close(material["requested_intensity"], gain, "requested FP arm intensity differs from the independent eye field")
    observed = occlusion["arms"]
    require(len(observed) == len(cubes) == 6, "expected all six issued authored arm cube poses")
    for row, cube in zip(observed, cubes, strict=True):
        require(int_in(row["mesh_hash"], cube.hash, cube.hash),
                "actual posed arm mesh differs from the authored position/UV source")
        require(int_in(row["program"], program, program) and int_in(row["texture"], texture, texture),
                "one of the six posed arm issues does not bind the expected world program and skin")
    issues = material["issues"]
    require(len(issues) == 3
            and exact_fields(material, {"issue_count": 3, "overflow": False, "unsupported": False}),
            "expected exactly three actual right-arm material issues without omitted or unsupported draws")
    qualified = [verify_arm_issue(row, index, observed[index], cubes[index], program, texture, gain)
                 for index, row in enumerate(issues)]
    return material, qualified, identity


def verify_color_readback(receipt):
    before = receipt["before"]
    require(receipt["target_matches"] is True and receipt["texture_extent_matches"] is True
            and set(before) == {"read_framebuffer", "read_buffer", "pixel_pack_buffer",
                            "pack_alignment", "pack_row_length", "pack_skip_rows", "pack_skip_pixels",
                            "pack_swap_bytes", "active_texture", "unit0_texture"}
            and all(int_in(value, 0, 2**32 - 1) for value in before.values())
            and before["pack_alignment"] in (1, 2, 4, 8) and before["pack_swap_bytes"] in (0, 1),
            "incomplete actual FP arm color/atlas readback state")
    verify_state(receipt, before, [])


def validate_readbacks(material, identity):
    width, height = EXTENT
    rgba = material["rgba"]
    atlas = material["atlas_readback"]
    for receipt, filename, size, format_ in ((rgba, RGBA_FILE, EXTENT, "rgba8-bottom-up"),
                                              (atlas, ATLAS_FILE, (256, 256), "rgba8")):
        w, h = size
        verify_identity(receipt, identity, IDENTITY, f"{filename} readback")
        require(receipt["file"] == filename and receipt["format"] == format_
                and exact_fields(receipt, {"width": w, "height": h, "bytes": w * h * 4}),
                f"wrong exact FP arm {filename} payload")
        verify_color_readback(receipt["readback"])
    require(rgba["viewport"] == [0, 0, width, height]
            and exact_fields(rgba, {"framebuffer": 0, "read_framebuffer": 0})
            and rgba["readback"]["before"]["read_framebuffer"] == 0
            and int_in(atlas["texture"], material["skin_texture"], material["skin_texture"])
            and int_in(atlas["level"], 0, 0),
            "RGBA pre-GUI framebuffer or authored level-zero atlas does not join the admitted arm")
    return rgba, atlas


def verify_pixel(pixel, expected, actual):
    require(actual[3] == expected[3] == 255
            and all(abs(a - b) <= RGB_TOLERANCE for a, b in zip(actual[:3], expected[:3], strict=True)),
            f"visible world-lit arm RGBA differs at bottom-left pixel {pixel}: expected {expected}, got {actual}")


def verify_capture(report_path, fixture_path):
    report_raw, fixture_raw = report_path.read_bytes(), fixture_path.read_bytes()
    report, fixture = json.loads(report_raw), json.loads(fixture_raw)
    frame, audit, atlas, runtime_atlas, tool, poses, cubes = fixture_inputs(report, fixture, fixture_path.parent)
    for name, digest in SHADER_HASHES.items():
        read_pinned(ROOT / "shaders" / name, digest)
        read_pinned(ROOT / "bin/shaders" / name, digest)
    gain = verify_field(frame, audit, ROOM)
    # Verify the tool issues only as occluder input. Its optical reference
    # remains separate from the arm proof.
    verify_draws(audit, tool, gain)
    matrix_error = verify_pose(audit, poses)
    material, qualified_issues, identity = verify_arm_material(frame, audit, cubes, runtime_atlas, gain)
    selected, (hidden, front, occluded_tool), counts = select_probes(cubes, tool, poses, atlas)
    expectations = [reference_rgba(texel, gain) for _, _, _, texel in selected]

    # The physical input and every probe/expectation are already fixed.
    # The uploaded atlas and framebuffer payloads only validate this result.
    width, height = EXTENT
    color_receipt, atlas_receipt = validate_readbacks(material, identity)
    stages = depth_stages(audit, report_path.parent, width, height)
    occlusion_depth = check_depth(hidden, width, stages, front.depth, front.depth)
    require(occluded_tool.depth > occlusion_depth["actual"][1] + DEPTH_TOLERANCE,
            "measured pre-GUI depth does not keep the independently predicted arm in front of the tool")
    raw_atlas = (report_path.parent / ATLAS_FILE).read_bytes()
    require(len(raw_atlas) == atlas_receipt["bytes"] and raw_atlas == atlas[2],
            "actual sampled skin level-zero RGBA differs from the pinned authored PNG")
    raw_color = (report_path.parent / RGBA_FILE).read_bytes()
    require(len(raw_color) == color_receipt["bytes"], "truncated pre-GUI FP arm framebuffer")
    probes = []
    for (pixel, hit, texel, source), expected in zip(selected, expectations, strict=True):
        proof = check_depth(pixel, width, stages, hit.depth, hit.depth)
        x, y = pixel
        offset = 4 * (y * width + x)
        actual = list(raw_color[offset:offset + 4])
        verify_pixel(pixel, expected, actual)
        cube = cubes[hit.primitive]
        probes.append({"pixel_gl": pixel, "bone": cube.bone, "cube": cube.ordinal, "margin": hit.margin,
                       "texel_xy_from_top": texel, "authored_rgba": source, "expected_rgba": expected,
                       "observed_rgba": actual, "staged_depth": proof})
    return {"schema": SCHEMA, "passed": True, "identity": identity,
            "profile": "world-lit ordinary right FP arm in the fixed interior-lit idle wood_pickaxe frame",
            "field": {"eye_cell": audit["light_sample"]["cell"], "packed": audit["light_sample"]["packed"],
                      "field_incarnation": audit["light_sample"]["field_incarnation"],
                      "field_revision": audit["light_sample"]["field_revision"], "independent_intensity": gain},
            "actual_arm_pose_binding": {"issues": len(cubes), "program": material["expected_program"],
                                        "skin_texture": material["skin_texture"]},
            "actual_right_arm_issues": qualified_issues, "source_candidate_counts": counts, "probes": probes,
            "foreground_arm_control": {"pixel_gl": hidden, "tool_depth": occluded_tool.depth, "staged_depth": occlusion_depth},
            "maximum_pose_matrix_error": matrix_error,
            "thresholds": {"rgb": RGB_TOLERANCE, "depth": DEPTH_TOLERANCE, "matrix": FP_MVP_TOLERANCE,
                           "margin": PROBE_MARGIN, "separation_pixels": PROBE_SEPARATION},
            "inputs": {"report_sha256": sha256(report_raw), "fixture_sha256": sha256(fixture_raw),
                       "pre_gui_rgba_sha256": sha256(raw_color), "level0_skin_rgba_sha256": sha256(raw_atlas),
                       "depth_sha256": [sha256(data) for data in stages], "arm_source_sha256": ARM_SHA,
                       "skin_source_sha256": ATLAS_SHA, "shader_sha256": SHADER_HASHES},
            "scope": "direct right-arm RGBA with both arm/tool depth stages; studio and fallback are separate cases"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = verify_capture(args.report, args.fixture)
    except (KeyError, TypeError, ValueError, OSError, OverflowError) as error:
        result = {"schema": SCHEMA, "passed": False, "failure": str(error)}
    with args.output.open("x", encoding="utf-8", newline="\n") as handle:
        json.dump(result, handle, indent=2)
        handle.write("\n")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
