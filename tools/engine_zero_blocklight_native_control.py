"""Run the baseline, post-fetch zero and restored dry-floor Release control."""

import argparse
import json
from pathlib import Path

from engine_build_provenance import file_hash
from engine_floor_light_reference import evaluate as evaluate_field
from engine_rgb_reference import evaluate as evaluate_rgb
from engine_s6_negative_archive import BUILD, primary_checkout
from engine_s6_shader_overlay import SHADER, digest, runtime_shader_overlay, write_json


ROOT = Path(__file__).resolve().parents[1]
WORLD = "World_261"
WORLD_SHA = "820e89c6c84294655a4f38b0abdc009439799e81edbe8d629c2c11fbfe3fee75"
SCENE = "dry-rgb-negative-cave"
PHASES = ("baseline", "zero", "restored")
HISTORICAL_ORDINARY_SHA = "488e2e1a7215c3255090c5cd57d0e9589afd988918e86978f317289b960f4a9a"
HISTORICAL_ZERO_SHA = "1fba0690d6e2329d35632822b9c7c8807df19b9cfba0c5236359cfb789ce774a"
PREVIOUS_ORDINARY_SHA = "b2cb8aefc4e5e9795122d0e77193db6d4ed2df12007799422cf8a94182578ea6"
PREVIOUS_ZERO_SHA = "b2b8335e85ff458d32b6c01760941003c0528e5ba4ec3a268e290e789062a089"
# 6b27bbdc1, Windows checkout. The bound fetch is still after all early
# discards and immediately before the sky contributions, lines 1015-1017.
ORDINARY_SHA = "ca810c1864ad14600edccb4ecd07c6b738f6203fc1b87c515364f4b51d94e9cd"
ZERO_SHA = "18ba3379c93ca3517b8b4747d3d8e7d08c5d6882eb1595e0616a9834d981e565"
AFTER_FETCH = b"    float daySky = clamp(uEnvDayFactor * uEnvSkyLightScale, 0.0, 1.0);"
BOUND_FETCH = b"block01 = float((physicalLight >> 4u) & 15u) / 15.0;"
HISTORICAL_WRITE = b"    block01 = 0.0; // CUBA_RGB_REFERENCE_ZERO_BLOCKLIGHT_CONTROL\n"
ZERO_WRITE = b"    block01 = 0.0; // CUBA_RGB_REFERENCE_ZERO_BLOCKLIGHT_CONTROL\r\n"
SHADER_RECEIPT = "zero-blocklight-shader.json"
VARIANT = "fshader_greedy.zero-blocklight.glsl"
TRACE_ENV = {"CUBA_SURFACE_LIGHT_DIAGNOSTICS": "1", "CUBA_TRACE_CHUNK": "1,-3,3",
             "CUBA_TRACE_CHUNK_LIGHT_PROOF": "0"}
RUN_OPTIONS = dict(fixture_scene=SCENE, render_distance=3, sprint=True, fly_seconds=300,
                   stop_seconds=20, idle_seconds=5, yaw=180, pitch=-25,
                   minimum_chunks=16, process_timeout=900, normal_shutdown=True)
FIELD = "fixture_floor_draw_source_light"
RGB = "fixture_floor_rgb"
LIVE_COMPONENTS = ("runtime", "startup", "route", "route_path", "inspection", "fixture", "fixture_opaque_depth",
                   "normal_shutdown", "build_provenance")


def zero_shader(ordinary, *, historical=False):
    if historical:
        return _validated_patch(ordinary, HISTORICAL_ORDINARY_SHA, HISTORICAL_ZERO_SHA, HISTORICAL_WRITE)
    return _validated_patch(ordinary, ORDINARY_SHA, ZERO_SHA, ZERO_WRITE)


def previous_shader(ordinary):
    """Replay the intermediate LF control without accepting it in a live run."""
    return _validated_patch(ordinary, PREVIOUS_ORDINARY_SHA, PREVIOUS_ZERO_SHA, HISTORICAL_WRITE)


def _validated_patch(ordinary, source_hash, variant_hash, insertion):
    if (ordinary.count(AFTER_FETCH) != 1 or ordinary.count(BOUND_FETCH) != 1 or
            ordinary.index(BOUND_FETCH) >= ordinary.index(AFTER_FETCH) or
            b"CUBA_RGB_REFERENCE_ZERO_BLOCKLIGHT_CONTROL" in ordinary):
        raise ValueError("the exact historical after-fetch shader site is unavailable")
    if digest(ordinary) != source_hash:
        raise ValueError("ordinary shader differs from the pinned zero-blocklight source SHA-256")
    zero = ordinary.replace(AFTER_FETCH, insertion + AFTER_FETCH, 1)
    if digest(zero) != variant_hash:
        raise ValueError("generated zero-blocklight shader differs from its pinned SHA-256")
    return zero


def shader_overlay(root, runtime, artifacts, phase, build_provenance):
    if phase not in PHASES:
        raise ValueError("expected a named zero-blocklight phase")
    if (build_provenance["status"] != "PASS" or
            build_provenance["record"]["source"]["files"].get(SHADER) != ORDINARY_SHA):
        raise ValueError("zero-blocklight control requires verified Release provenance for the ordinary shader")

    def select_shader(ordinary):
        zero = zero_shader(ordinary)
        return zero if phase == "zero" else ordinary

    return runtime_shader_overlay(root, runtime, artifacts, phase, select_shader, SHADER_RECEIPT, VARIANT)


def check_phase(phase, components, field, rgb):
    if any(components[k]["status"] != "PASS" for k in LIVE_COMPONENTS):
        raise ValueError(f"{phase} did not pass the scoped route and runtime conditions")
    if (components[FIELD] != field or field["status"] != "PASS" or field["faults"] != 0 or
            field["source_counts"]["bound_gpu"] != field["checked"] or field["positive_expected"] <= 0 or
            field["missing_bound_fields"] != 0 or field["missing_coverage"]):
        raise ValueError(f"{phase} did not retain the normal, GPU-bound physical field")
    if (components[RGB] != rgb or rgb["reason"] != "analytic_positive_floor_normal_rgb" or
            rgb["checked"] <= 0 or rgb["missing_coverage"]):
        raise ValueError(f"{phase} did not retain independent RGB coverage")
    if phase == "zero":
        if (rgb["status"] != "FAIL" or rgb["faults"] <= 0 or not rgb["examples"] or
                any(e["valid_material"] is not True or e["surface_ok"] is not True or
                    e["actual_rgba"] == e["predicted_rgba"] for e in rgb["examples"])):
            raise ValueError("zero-blocklight phase did not fail the independent color comparison")
    elif rgb["status"] != "PASS" or rgb["faults"] != 0:
        raise ValueError(f"{phase} did not pass the independent color comparison")
    if any(part["status"] == "FAIL" for name, part in components.items()
           if name != RGB or phase != "zero"):
        raise ValueError(f"{phase} failed an unrelated smoke component")


def read_json(path):
    return json.loads(path.read_bytes())


def verify_phase(archive, phase, provenance):
    route = read_json(archive / "route.json")
    report = read_json(archive / "flight_sim_report.json")
    scene = read_json(archive / "fixture.json")
    smoke = read_json(archive / "smoke-verdict.json")
    perf = Path(report["perf_jsonl"]).resolve(strict=True)
    logs = sorted((archive / "logs").glob("*.log.INFO.*"))
    command = route["command"]
    route_inputs = {k: v for k, v in RUN_OPTIONS.items() if k not in ("fixture_scene", "render_distance", "process_timeout")}
    if (route["world_source"] != WORLD or route["source_world_sha256"] != WORLD_SHA or
            route["build_provenance"] != provenance or route["zero_blocklight_phase"] != phase or
            route["render_distance_override"] != RUN_OPTIONS["render_distance"] or
            any(route[k] != v for k, v in route_inputs.items()) or
            any(route["diagnostic_environment"].get(k) != v for k, v in TRACE_ENV.items()) or
            route["diagnostic_environment"].get("CUBA_RGB_REFERENCE") != "1" or
            float(command[command.index("--process-timeout") + 1]) != RUN_OPTIONS["process_timeout"] or
            not {"--strict-no-relocation", "--sprint", "--normal-shutdown"} <= set(command) or
            report["strict_no_relocation"] is not True or report["diagnostic_relocations_after_start"] != 0 or
            report["exit_code"] != 0 or not perf.is_relative_to(archive.resolve() / "logs") or not logs):
        raise ValueError(f"{phase} lost the fixed route, provenance or native receipts")
    active = ZERO_SHA if phase == "zero" else ORDINARY_SHA
    shader_record = read_json(archive / SHADER_RECEIPT)
    if shader_record != dict(phase=phase, source=ORDINARY_SHA, installed=active, before_rollback=active,
                             restored=ORDINARY_SHA, tracked_after=ORDINARY_SHA):
        raise ValueError(f"{phase} shader installation or byte-exact restoration differs")
    if phase == "zero" and (file_hash(archive / "fshader_greedy.original.glsl") != ORDINARY_SHA or
                            file_hash(archive / VARIANT) != ZERO_SHA):
        raise ValueError("the retained zero-blocklight shader inputs differ")
    field = evaluate_field(scene, perf)
    rgb = evaluate_rgb(scene, perf, logs)
    if (field != read_json(archive / "fixture-floor-light-reference.json") or
            rgb != read_json(archive / "fixture-floor-rgb-reference.json")):
        raise ValueError(f"{phase} archived production reducer outputs did not replay")
    check_phase(phase, smoke["components"], field, rgb)
    pack = scene["rgb_fixture"]
    fixture_identity = dict(geometry={k: scene[k] for k in ("name", "starting_eye", "cave_bounds", "lighting_fixture")},
                            material_files={k: v for k, v in pack["files_sha256"].items() if k != "pack.json"},
                            source_materials=pack["source_material_sha256"],
                            config=route["config_sha256"], bot_route=route["bot_route_sha256"])
    return dict(shader=shader_record, field=field, rgb=rgb, overall_smoke=smoke["status"],
                raw_perf_sha256=file_hash(perf), fixture_identity=fixture_identity)


def native(out):
    from engine_build_provenance import inspect_build
    from engine_smoke_run import run, world_fingerprint

    runtime = ROOT / "bin"
    world_path = f"worlds/{WORLD}"
    files = ("Cubatarium.exe", "config.json", SHADER, f"{world_path}/world_data.json")
    for name in files:
        local = runtime / name
        primary = primary_checkout(ROOT) / "bin" / name
        if not local.resolve().is_relative_to(runtime) or (primary.exists() and local.samefile(primary)):
            raise ValueError("side runtime identity overlaps the primary checkout")
    provenance = inspect_build(ROOT, runtime / "Cubatarium.exe")
    if provenance["status"] != "PASS":
        raise ValueError("verified Release provenance is required")
    initial = {name: file_hash(runtime / name) for name in files}
    if initial[SHADER] != ORDINARY_SHA or world_fingerprint(runtime / world_path) != WORLD_SHA:
        raise ValueError("the isolated ordinary shader or source world differs from the frozen inputs")
    out.mkdir(parents=True, exist_ok=False)
    phases = {}
    verdict_path = out / "zero-blocklight-native-verdict.json"
    try:
        for phase in PHASES:
            print(f"Starting {phase} through flight_sim_run", flush=True)
            artifact = out / phase
            run(WORLD, artifact, **RUN_OPTIONS, zero_blocklight_phase=phase)
            phases[phase] = verify_phase(artifact, phase, provenance)
        if any(row["fixture_identity"] != phases["baseline"]["fixture_identity"] for row in phases.values()):
            raise ValueError("phase geometry, authored material, config or route differs")
    except BaseException as exc:
        write_json(verdict_path, dict(status="FAIL", completed_phases=list(phases), reason=str(exc)))
        raise
    finally:
        if (any(file_hash(runtime / name) != expected for name, expected in initial.items()) or
                world_fingerprint(runtime / world_path) != WORLD_SHA):
            write_json(verdict_path, dict(status="FAIL", reason="isolated inputs were not restored"))
            raise ValueError("isolated runtime or original world changed across the phases")
    write_json(verdict_path, dict(status="PASS", exe_sha256=initial["Cubatarium.exe"],
                                  provenance_sha256=provenance["record_sha256"],
                                  restored_runtime_sha256=initial, phases=phases))
    print("PASS on the live zero-blocklight control")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--preflight", action="store_true")
    action.add_argument("--artifacts", type=Path)
    args = parser.parse_args()
    zero_shader((ROOT / SHADER).read_bytes())
    if args.preflight:
        print(json.dumps(dict(status="PASS", live_status="UNTESTED", world=WORLD,
                              world_sha256=WORLD_SHA, phases=PHASES, options=RUN_OPTIONS,
                              ordinary_shader_sha256=ORDINARY_SHA, zero_shader_sha256=ZERO_SHA)))
        return
    out = args.artifacts.resolve()
    if (ROOT.parent.name != "build" or ROOT.name != "s6-03-negative-controls" or
            not out.is_relative_to(ROOT / BUILD)):
        raise ValueError("run the native control from the isolated S6.03 Release worktree")
    native(out)


if __name__ == "__main__":
    main()
