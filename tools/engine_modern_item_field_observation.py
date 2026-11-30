"""Verify bound modern loose item light and same-frame flight capture receipts."""

import argparse
import json
import math
from pathlib import Path
import struct

from engine_legacy_fp_reference import clamp, field_gain, finite, int_in, require, sha256
from engine_smoke_run import capture_receipt_matches, valid_png


TOLERANCE = 2e-6
PHASES = ("pending", "current")
ASSETS = ("model.gltf", "model.bin", "textures/diffuse.png")


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def numbers(values, size, label):
    require(isinstance(values, list) and len(values) == size and all(map(finite, values)),
            f"invalid {label}")
    return values


def cell(values, label):
    require(isinstance(values, list) and len(values) == 3
            and all(int_in(n, -(2**31), 2**31 - 1) for n in values), f"invalid {label}")
    return values


def near(actual, expected):
    return finite(actual) and math.isclose(actual, expected, abs_tol=TOLERANCE, rel_tol=0.0)


def same_values(actual, expected, label):
    actual = numbers(actual, len(expected), label)
    require(all(near(a, b) for a, b in zip(actual, expected, strict=True)), f"{label} mismatch")


def rounded_cell(position):
    return [math.floor(value + 0.5) for value in position]


def authored_materials(reconstruction):
    model_path = Path(reconstruction["staged_world"]).parent.parent / "models/items/raw_meat"
    checksums = reconstruction["model_runtime_asset_sha256"]
    require(set(checksums) == set(ASSETS)
            and checksums == reconstruction["model_historical_git_blob_sha256"],
            "prepared and archived model assets differ")
    model_bytes = (model_path / ASSETS[0]).read_bytes()
    require(sha256(model_bytes) == checksums[ASSETS[0]]
            and all(sha256((model_path / rel).read_bytes()) == checksums[rel] for rel in ASSETS[1:]),
            "prepared modern model asset SHA-256 mismatch")
    model = json.loads(model_bytes)
    require(model["asset"]["version"] == "2.0" and model["extras"]["design_version"] == 3
            and model["scenes"] == [{"nodes": [0]}] and model.get("scene", 0) == 0
            and len(model["nodes"]) == len(model["meshes"]) == 1,
            "expected the historical single-node modern item")
    require(model["nodes"][0]["mesh"] == 0 and model["images"] == [{"uri": ASSETS[2]}],
            "unexpected modern item node or atlas")
    primitives = model["meshes"][0]["primitives"]
    require(len(primitives) == 3, "expected the three historical modern primitives")
    materials = []
    for primitive in primitives:
        material_id = primitive["material"]
        accessor = model["accessors"][primitive["indices"]]
        require(primitive.get("mode", 4) == 4 and accessor["type"] == "SCALAR"
                and int_in(accessor["count"], 3, 2**31 - 1) and accessor["count"] % 3 == 0,
                "unsupported authored indexed primitive")
        material = model["materials"][material_id]
        pbr = material["pbrMetallicRoughness"]
        require(pbr["baseColorTexture"]["index"] == 0 and model["textures"][0]["source"] == 0
                and material.get("alphaMode", "OPAQUE") == "OPAQUE",
                "unexpected authored modern material configuration")
        materials.append({
            "id": material_id, "index_count": accessor["count"],
            "color": numbers(pbr.get("baseColorFactor", [1, 1, 1, 1]), 4, "authored base color"),
            "emissive": numbers(material.get("emissiveFactor", [0, 0, 0]), 3, "authored emission"),
            "metallic": pbr.get("metallicFactor", 1),
            "roughness": pbr.get("roughnessFactor", 1),
        })
    return materials


def expected_fog(sample_position, render):
    camera = numbers(render["camera"], 3, "render camera")
    values = (render["fog_start"], render["fog_end"], render["fog_density"])
    require(all(map(finite, values)) and type(render["fog_enabled"]) is bool
            and type(render["fog_horizontal"]) is bool, "invalid source fog inputs")
    if not render["fog_enabled"]:
        return 0.0
    start, end, density = values
    require(density > 0, "invalid active fog density")
    distance = (math.dist(sample_position[::2], camera[::2]) if render["fog_horizontal"]
                else math.dist(sample_position, camera))
    return clamp((distance - start) / max(end - start, 0.001)) ** density


def verify_frame(captures, phase, target_instance, target_cell, body, sky_level, materials):
    png = captures / f"modern_item_{phase}.png"
    sidecar = Path(str(png) + ".item.json")
    receipt_path = Path(str(png) + ".json")
    record = load(sidecar)
    require(record["schema"] == "modern-loose-item-field-frame.v1" and record["phase"] == phase
            and record["png"] == png.name and record["source"] == "GL_BACK",
            "modern field frame capture identity mismatch")
    # Deserialization reassigns runtime body IDs. The inventory instance is
    # the saved identity, and the runtime body ID must agree across a pair.
    require(int_in(record["body_id"], 1, 2**31 - 1) and int_in(record["item_instance"], 1, 2**64 - 1)
            and record["item_instance"] == target_instance,
            "modern body or inventory instance mismatch")
    require(record["on_support"] is True
            and rounded_cell(numbers(record["body_position"], 3, "actual body position"))
            == rounded_cell(body["position"]), "modern body left its authored resting cell")
    require(record["asset_path"].replace("\\", "/").split("/")[-4:] ==
            ["models", "items", "raw_meat", "model.gltf"], "actual issue selects another model")
    for key in ("world_epoch", "streaming_frame_epoch", "rendered_frame_sequence"):
        require(int_in(record[key], 1, 2**64 - 1), f"invalid {key}")
    sequence = record["rendered_frame_sequence"]
    require(int_in(record["receipt_frame_sequence"], sequence, sequence)
            and int_in(record["capture_id"], 0, 2**32 - 1),
            "rendered frame and readback request disagree")
    require(valid_png(png), "invalid completed capture PNG")
    pose = {"position": record["camera_position"], "yaw": record["yaw"], "pitch": record["pitch"]}
    capture_frame, index = capture_receipt_matches(png, pose, record["capture_id"], 0, -1)
    require(capture_frame == sequence and index == record["capture_id"],
            "completed readback does not join the observed render frame")
    receipt = load(receipt_path)
    # Both sides serialize the same native float pose. Compare its actual bits
    # after parsing to allow the encoder's shorter decimal representation.
    sidecar_pose = [*pose["position"], pose["yaw"], pose["pitch"]]
    receipt_pose = [*receipt["position"], receipt["yaw"], receipt["pitch"]]
    require(struct.pack("=5f", *sidecar_pose) == struct.pack("=5f", *receipt_pose),
            "encoder and material witness have different readback poses")

    light = record["own_sample"]
    require(light["physical"] is True
            and int_in(light["field_incarnation"], 1, 2**64 - 1)
            and int_in(light["field_revision"], 0, 2**64 - 1), "invalid own field identity")
    sample_position = numbers(record["sample_position"], 3, "modern sample position")
    rounded = rounded_cell(sample_position)
    require(type(light["rounded_cell_solid"]) is bool, "missing solid-cell correction fact")
    rounded[1] += light["rounded_cell_solid"]
    require(cell(light["cell"], "observed sample cell") == rounded == target_cell,
            "modern own sample does not join its canonical target cell")
    packed = light["packed"]
    if phase == "pending":
        require(int_in(light["state"], 1, 1) and light["ready"] is False and packed is None,
                "pending physical sample must have a null packed value")
        sky, block = 15, 0  # Default unstamped queue pair for an uncarried item.
        expected_source = "provisional_queue_light"
    else:
        require(int_in(light["state"], 2, 2) and light["ready"] is True
                and light["field_revision"] > 0 and int_in(packed, sky_level, sky_level),
                "current physical sample disagrees with the authored open sky field")
        sky, block = packed & 15, packed >> 4
        expected_source = "current_own_sample"

    presentation = record["presentation"]
    require(presentation["source"] == expected_source, "physical state and presentation source disagree")
    same_values(presentation["sky_block"], [sky / 15, block / 15], "presentation light pair")
    gain = field_gain(sky, block, record["environment"])
    require(near(presentation["cpu_gain"], gain), "CPU material gain disagrees with independent reference")
    render = record["render_inputs"]
    fog = expected_fog(sample_position, render)
    for key in ("camera", "light_direction", "fog_color"):
        numbers(render[key], 3, f"source {key}")
    require(finite(render["ambient"]) and type(record["framebuffer_srgb"]) is bool,
            "invalid render input or framebuffer encoding witness")

    draws = record["actual_draws"]
    require(len(draws) == len(materials), "missing modern issued primitives")
    programs, textures = set(), set()
    for index, (draw, material) in enumerate(zip(draws, materials, strict=True)):
        require(int_in(draw["primitive"], index, index) and int_in(draw["node"], 0, 0)
                and int_in(draw["material"], material["id"], material["id"])
                and int_in(draw["index_count"], material["index_count"], material["index_count"]),
                "actual draw primitive disagrees with its authored source")
        require(draw["uniforms_present"] is True and int_in(draw["program"], 1, 2**32 - 1)
                and int_in(draw["texture"], 1, 2**32 - 1) and int_in(draw["uInspectionMode"], 0, 0)
                and int_in(draw["uAlbedo"], 0, 0) and int_in(draw["active_texture_unit"], 0, 0),
                "invalid actual material binding")
        programs.add(draw["program"])
        textures.add(draw["texture"])
        numbers(draw["uModel"], 16, "actual model matrix")
        numbers(draw["uMvp"], 16, "actual MVP matrix")
        if index:
            same_values(draw["uModel"], draws[0]["uModel"], "same-node model matrix")
            same_values(draw["uMvp"], draws[0]["uMvp"], "same-node MVP matrix")
        same_values(draw["uCamera"], render["camera"], "actual render camera")
        same_values(draw["uLightDirection"], render["light_direction"], "actual light direction")
        same_values(draw["uFogColor"], render["fog_color"], "actual fog color")
        same_values(draw["uColor"], material["color"], "actual material color")
        same_values(draw["uEmissive"], material["emissive"], "actual material emission")
        require(near(draw["uMetallic"], material["metallic"])
                and near(draw["uRoughness"], material["roughness"])
                and near(draw["uAmbient"], render["ambient"]), "actual authored material inputs mismatch")
        require(near(draw["uLightIntensity"], gain), "actual shader gain disagrees with independent reference")
        require(near(draw["uFog"], fog), "actual shader fog disagrees with independent reference")
    require(len(programs) == len(textures) == 1, "one authored model drew with mixed programs or textures")
    return {
        "phase": phase, "body_id": record["body_id"], "saved_body_id": body["id"],
        "item_instance": target_instance,
        "world_epoch": record["world_epoch"], "streaming_frame_epoch": record["streaming_frame_epoch"],
        "rendered_frame_sequence": sequence, "capture_id": record["capture_id"], "own_sample": light,
        "presentation_source": expected_source, "expected_gain": gain, "expected_fog": fog,
        "shader_gains": [draw["uLightIntensity"] for draw in draws], "issued_primitives": len(draws),
        "artifact_sha256": {p.name: sha256(p.read_bytes()) for p in (png, sidecar, receipt_path)},
    }


def verify_observation(captures, request_path, reconstruction_path):
    summary_path = captures / "modern_item_field_summary.json"
    summary, request, reconstruction = map(load, (summary_path, request_path, reconstruction_path))
    instance = request["item_instance"]
    target = cell(request["cell"], "requested sample cell")
    require(summary["schema"] == "modern-loose-item-field-observation.v1"
            and int_in(instance, 1, 2**64 - 1) and int_in(summary["item_instance"], instance, instance)
            and cell(summary["cell"], "summary cell") == target, "invalid observation target")
    for suffix in ("prepared_world", "bot_route", "runtime_config"):
        require(reconstruction["exact_" + suffix] is True
                and reconstruction[suffix + "_sha256"] == reconstruction["archived_" + suffix + "_sha256"],
                f"historical {suffix} reconstruction does not match")
    require(reconstruction["scene_equals_archived_metadata"] is True, "historical fixture metadata changed")
    bodies = [r for r in reconstruction["body_records"] if r["instance"] == instance]
    require(len(bodies) == 1 and bodies[0]["item"] == "raw_meat" and bodies[0]["motion"] == "resting"
            and bodies[0]["flying"] is False and bodies[0]["carrier"] == bodies[0]["creature"] == 0,
            "target is not the authored uncarried modern body")
    body, = bodies
    numbers(body["position"], 3, "authored body position")
    sky = reconstruction["scene"]["lighting_fixture"]["sky_level"]
    require(int_in(sky, 15, 15), "expected the archived direct skylight reference")
    materials = authored_materials(reconstruction)

    rows = {}
    for phase in PHASES:
        png = captures / f"modern_item_{phase}.png"
        paths = [png, Path(str(png) + ".json"), Path(str(png) + ".item.json")]
        present = [path.is_file() for path in paths]
        queued = summary[phase + "_queued"]
        require(type(queued) is bool and summary[phase + "_files_present"] is queued
                and all(exists is queued for exists in present),
                f"incomplete or inconsistent {phase} capture")
        if queued:
            rows[phase] = verify_frame(captures, phase, instance, target, body, sky, materials)

    pair = {"status": "incomplete_observation"}
    status = next(iter(rows)).upper() + "_ONLY" if rows else "NO_OBSERVATIONS"
    if len(rows) == 2:
        pending, current = (rows[phase] for phase in PHASES)
        require(pending["rendered_frame_sequence"] != current["rendered_frame_sequence"]
                and pending["capture_id"] != current["capture_id"], "duplicate phase frame or readback")
        in_order = pending["rendered_frame_sequence"] < current["rendered_frame_sequence"]
        same_body = pending["world_epoch"] == current["world_epoch"] and pending["body_id"] == current["body_id"]
        earlier, later = (row["own_sample"] for row in (pending, current))
        same_field = same_body and earlier["field_incarnation"] == later["field_incarnation"]
        if in_order and same_field:
            require(earlier["field_revision"] <= later["field_revision"], "same-field revision regressed")
        status = "ORDERED_SAME_FIELD_OBSERVATIONS" if in_order and same_field else "NONTRANSITION"
        pair = {"status": status.lower(), "pending_precedes_current": in_order,
                "same_world_and_body": same_body, "same_field_incarnation": same_field}
    require(pair == summary["phase_pair"], "native phase pair summary disagrees with checked captures")
    return {
        "schema": "modern-item-field-observation-reference.v1", "passed": bool(rows), "status": status,
        "scope": "actual material bindings, own versus provisional field, and same-frame PNG identity",
        "open": ["raster RGB, visibility, depth, occlusion, relative pose and causal recovery",
                 "other consumers, backends, full S5.04 and S6"],
        "historical_pending_observed": "pending" in rows, "phase_pair": pair, "frames": rows,
        "input_sha256": {p.name: sha256(p.read_bytes()) for p in
                         (summary_path, request_path, reconstruction_path)},
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--captures", required=True, type=Path)
    parser.add_argument("--request", required=True, type=Path)
    parser.add_argument("--reconstruction", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        result = verify_observation(args.captures, args.request, args.reconstruction)
    except (OSError, ValueError, TypeError, KeyError, IndexError, OverflowError, struct.error) as error:
        result = {"schema": "modern-item-field-observation-reference.v1", "passed": False,
                  "status": "REJECTED", "error": str(error)}
    args.output.write_text(json.dumps(result, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
