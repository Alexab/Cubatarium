"""Verify the historical S6.05 core freeze; this is not full-matrix acceptance.

The generated manifest reproduces its pinned historical revision, including
its historical ecology disposition. Current ecology and S6 package status
remain governed by the current requirement evidence and execution plan.
"""

import argparse
from hashlib import sha256
import inspect
import json
import math
from pathlib import Path
import subprocess

from engine_smoke_run import run, world_fingerprint
from engine_verdict_contract import CORE_COMPONENTS, required_for_options


ROOT = Path(__file__).resolve().parents[1]
BASE = "1fc1ed900db2e49977a8df43ed762f93d6ae735b"
BUILD = "build/desktop-msvc"
DOCS = "docs/streaming"
MATRIX = "tools/engine_smoke_matrix_v1.json"
PACKAGE = f"{DOCS}/ENGINE_REMEDIATION_WORK_PACKAGES_2026_11_20.json"
CHECKLIST = f"{DOCS}/ENGINE_REMEDIATION_FINISH_CHECKLIST_2026_11_20.json"
CONTRACT = f"{DOCS}/ENGINE_REMEDIATION_EXECUTION_CONTRACT_2026_11_20.md"
INDEX = f"{DOCS}/ENGINE_REQUIREMENT_EVIDENCE_INDEX_2026_11_20.json"
DEFECTS = f"{DOCS}/ENGINE_REMEDIATION_DEFECT_QUEUE_2026_11_20.json"
MANIFEST = f"{DOCS}/S6_05_MATRIX_FREEZE_2026_11_29.json"
ECOLOGY = "worldgen-ecology-coral-range-fixture-mismatch"
CORE_SAVE = "World_261"
CORE_SAVE_SHA = "820e89c6c84294655a4f38b0abdc009439799e81edbe8d629c2c11fbfe3fee75"
CORE_CONFIG = f"{BUILD}/s4-terrain-io-background-storage/frontier/config.original.json"
CORE_CONFIG_SHA = "b6cfe0701bcf00c2433cc0aaad85951fbe588abd24949fe59761d0369962fd93"
CORE_ROLES = {
    "startup": ["cold"],
    "frontier": ["frontier"],
    "roundtrip": ["return", "reload"],
    "rgb-air-packed": ["dry"],
    "rgb-air-sync": ["dry"],
    "wet-cave": ["wet"],
    "read-fault": ["dry", "return", "reload", "read_fault"],
}
CANDIDATES = {
    "air-pocket-load": ("s2-air-pocket-rd4-20261120-native", ["air_pocket"],
                        ["air-pocket-load-evidence.json", "config.air-pocket.json"]),
    "source-edit-return": ("engine-edited-air-source-return-owned-20261120-native", ["source_edit", "return"],
                           ["world-actions-evidence.json", "air-round-trip-evidence.json", "source-addition-camera-diagnostic.json"]),
    "source-edit-cold-reload": ("engine-edited-air-source-cold-owned-20261120-native", ["cold", "reload", "source_edit"],
                                ["world-actions-evidence.json", "cold-air-residency.log", "source-addition-camera-diagnostic.json"]),
    "source-removal-return": ("engine-air-source-removal-20261120-native", ["source_removal", "return"],
                              ["world-actions-evidence.json", "air-round-trip-evidence.json", "source-acceptance.json", "source-camera-reference.json"]),
    "source-removal-cold-reload": ("engine-air-source-removal-cold-restored-20261120-native", ["cold", "reload", "source_removal"],
                                   ["world-actions-evidence.json", "cold-air-residency.log", "source-acceptance.json", "source-camera-reference.json"]),
}
MANDATORY_FAMILIES = {"cold", "frontier", "return", "reload", "dry", "wet", "air_pocket", "source_edit", "source_removal"}
BASE_RECEIPTS = [
    "route.json", "bot-route.json", "config.original.json", "flight_sim_report.json",
    "evidence-report.json", "legacy-gates.json", "smoke-verdict.json", "runner.log",
    "diagnostic_bot.jsonl", "logs/perf_*.jsonl", "logs/*.log.INFO.*",
]
TARGETED_RECEIPTS = {
    "round_trip": ["round-trip-evidence.json", "round-trip-residency.log"],
    "fixture_scene": ["fixture.json", "fixture-depth-reference.json"],
    "observe_bound_light": ["fixture-floor-light-reference.json", "fixture-floor-rgb-reference.json",
                            "fixture-air-light-service.json", "fixture-camera-light-reference.json"],
    "synchronous_meshing": ["movement_diagnostics.json"],
    "probe_disk_read_failure": ["read-failure-fixture.json", "disk-read-failure-evidence.json"],
}
BLOCKERS = {
    "full_membership": "Approved finite combinations of seed, save, backend and route beyond the seven core rows are absent.",
    "backend_selection": "The core matrix binds desktop config requests. Approved additional platforms, lighting/meshing/draw modes and actual backend witnesses per row are unspecified.",
    "additional_seeds_saves": "An approved second or later seed/save set, source fingerprints and corresponding acceptance routes are unspecified.",
    "supplemental_rows": "Promote selected air-pocket, source edit, removal and cold reload candidates only with approved combinations, retained authoring inputs and required component verdicts.",
    "aggregate_gate": "Current engine_smoke_run marks performance UNTESTED with no_approved_performance_baseline and startup_only marks route, inspection and visual UNTESTED. Keep existing verdict behavior and the separate S6.06 protocol.",
    "ecology": "Resolve the existing authored coral range and oracle disagreement before accepting the full ecology regression.",
}


def hash_bytes(raw):
    return sha256(raw).hexdigest()


def load(path):
    raw = path.read_bytes()
    return json.loads(raw), hash_bytes(raw)


def git_bytes(path):
    return subprocess.check_output(["git", "show", f"{BASE}:{path}"], cwd=ROOT)


def selected(value, keys):
    return {key: value[key] for key in keys}


def saved_profile(runtime, world):
    location = runtime / "worlds" / world
    metadata, metadata_sha = load(location / "world_data.json")
    users, users_sha = load(location / "users.json")
    return dict(name=world, seed=metadata["world_seed"], world_data_sha256=metadata_sha,
                users_sha256=users_sha,
                saved_pose=selected(users["Username"], ("position", "yaw", "pitch")))


def backend_profile(config, synchronous, unpacked):
    render = config["render"]
    return dict(platform="Windows desktop OpenGL", build="Release", lighting=render["lighting_mode"],
                async_meshing=render["async_meshing"] and not synchronous,
                gpu_packed_meshing=render["gpu_packed_meshing"] and not unpacked,
                actual_backend=None)


def core_row(case, save, config):
    name, options = case["id"], case["options"]
    params = inspect.signature(run).parameters
    if not set(options) <= set(params) or {"world", "artifacts"} & options.keys():
        raise ValueError(f"{name} cannot be passed unchanged to the core orchestrator")
    startup = options.get("startup_only", False)
    round_trip = options.get("round_trip", False)
    synchronous = options.get("synchronous_meshing", False)
    unpacked = options.get("unpacked_meshing", False)
    fixture = options.get("fixture_scene")
    yaw, pitch = (options.get(axis, params[axis].default) for axis in ("yaw", "pitch"))
    start = save["saved_pose"]["position"]
    if fixture == "dry-rgb-air-border":
        start = [22.0, -46.88, 51.0]
    if fixture == "wet-negative-cave":
        start = [22.0, -41.88, 51.0]
    if fixture not in {None, "dry-rgb-air-border", "wet-negative-cave"}:
        raise ValueError(f"unrecorded core fixture recipe: {fixture}")
    required = set(CORE_COMPONENTS) | set(required_for_options(
        read_failure=options.get("probe_disk_read_failure", False), synchronous_meshing=synchronous))
    if not startup:
        required.add("route_path")
    receipts = [*BASE_RECEIPTS, *(["ordered-route-path-evidence.json"] if not startup else [])]
    for option, names in TARGETED_RECEIPTS.items():
        if options.get(option):
            receipts.extend(names)
    if not math.isfinite(options["process_timeout"]) or options["process_timeout"] <= 0:
        raise ValueError(f"missing or invalid wall deadline: {name}")
    distance = options["minimum_chunks"] * 16 + 48
    angle = math.radians(yaw)
    waypoints = [] if startup else [[0, 6, 0], [distance * math.cos(angle), 6, distance * math.sin(angle)]]
    if round_trip:
        waypoints.append(waypoints[0])
    return dict(id=name, covers=CORE_ROLES[name], seed=save["seed"], save=save["name"],
                save_sha256=save["save_sha256"], backend=backend_profile(config, synchronous, unpacked),
                run_options=options, route=dict(style="startup_observation" if startup else
                    "round_trip" if round_trip else "frontier", fixture=fixture,
                    saved_or_prepared_eye=start, requested_yaw=yaw, requested_pitch=pitch,
                    waypoints_relative_to_start=waypoints,
                    strict_no_relocation=True, bot_route_artifact="bot-route.json"),
                timeout_wall_seconds=options["process_timeout"],
                expected_verdict=dict(status="PASS", source="existing matrix index and smoke verdict contract",
                                      required_components=sorted(required), observed=None),
                receipt_prefix=name, required_artifacts=receipts)


def historical_row(primary, name, spec):
    archive_name, roles, extra = spec
    archive = primary / BUILD / archive_name
    inputs = set(BASE_RECEIPTS[:9]) | set(extra)
    hashes = {key: hash_bytes((archive / key).read_bytes()) for key in sorted(inputs)}
    route, _ = load(archive / "route.json")
    bot, _ = load(archive / "bot-route.json")
    config, _ = load(archive / "config.original.json")
    verdict, _ = load(archive / "smoke-verdict.json")
    save = saved_profile(primary / "bin", route["world_source"])
    command = route["command"]
    timeout = float(command[command.index("--process-timeout") + 1])
    report, _ = load(archive / "flight_sim_report.json")
    perf = Path(report["perf_jsonl"]).resolve()
    if ("--strict-no-relocation" not in command or not report.get("strict_no_relocation") or
            report.get("diagnostic_relocations_after_start") != 0 or not math.isfinite(timeout) or timeout <= 0 or
            perf.parent != (archive / "logs").resolve() or not perf.is_file() or
            route.get("world_seed") not in (None, save["seed"])):
        raise ValueError(f"retained route evidence is incompatible: {name}")
    if route.get("bot_route_sha256") not in (None, hashes["bot-route.json"]):
        raise ValueError(f"retained bot route failed identity check: {name}")
    fixture = route.get("fixture_scene")
    if fixture:
        hashes["fixture.json"] = hash_bytes((archive / "fixture.json").read_bytes())
    evidence_status = {}
    for document in extra:
        if document.endswith(".json") and not document.startswith("config."):
            evidence, _ = load(archive / document)
            evidence_status[document] = {"status": evidence["status"]}
            if "reason" in evidence:
                evidence_status[document]["reason"] = evidence["reason"]
    return dict(id=name, covers=roles, archive=f"{BUILD}/{archive_name}", native_build=route["git_sha"],
                source_seed=save["seed"], source_save=save["name"],
                archived_source_world_sha256=route["source_world_sha256"],
                current_source_metadata_sha256=save["world_data_sha256"],
                backend=backend_profile(config, route["synchronous_meshing"], route.get("unpacked_meshing_requested", False)),
                route=dict(mode=bot["purpose"], fixture=(fixture or {}).get("name"),
                           relative=bot["relative"], waypoints=bot["waypoints"],
                           world_actions=bot.get("world_actions"),
                           prepared_eye=(fixture or {}).get("starting_eye"),
                           retained_save_pose=save["saved_pose"],
                           requested_yaw=route["yaw"], requested_pitch=route["pitch"],
                           render_distance=route["render_distance_override"],
                           fly_seconds=route["fly_seconds"], idle_seconds=route["idle_seconds"],
                           stop_seconds=route["stop_seconds"], minimum_chunks=route["minimum_chunks"]),
                timeout_wall_seconds=timeout, approved_expected_verdict=None,
                historical_verdict=dict(status=verdict["status"], components={
                    key: part["status"] for key, part in verdict["components"].items()
                }), historical_targeted_verdicts=evidence_status,
                archived_raw_trace=perf.relative_to(archive).as_posix(), artifacts_sha256=hashes)


def generate(primary):
    runbook = "tools/manual_flight_world164_product_174657.json"
    paths = (MATRIX, PACKAGE, CHECKLIST, CONTRACT, INDEX, DEFECTS, "tools/engine_smoke_run.py",
             "tools/engine_smoke_matrix.py", "tools/engine_verdict_contract.py", "tools/engine_smoke_fixtures.py",
             runbook)
    sources = {key: git_bytes(key) for key in paths}
    index = json.loads(sources[INDEX])
    matrix_reference, = (item for item in index["entries"] if item["id"] == "S0.05")
    package, = (item for stage in json.loads(sources[PACKAGE])["packages"]
                for item in stage["steps"] if item["id"] == "S6.05")
    checklist, = (item for item in json.loads(sources[CHECKLIST])["work_sequence"] if item["package"] == "S6.05")
    if (package["status"] != "OPEN" or matrix_reference["status"] != "COMPLETE" or
            not any(item["path"] == MATRIX for item in matrix_reference["evidence"])):
        raise ValueError("the approved S0.05 matrix or S6.05 source policy changed")
    matrix, _ = load(ROOT / MATRIX)
    if (matrix != json.loads(sources[MATRIX]) or [case["id"] for case in matrix["cases"]] != list(CORE_ROLES) or
            matrix_reference["command"][matrix_reference["command"].index("--world") + 1] != CORE_SAVE):
        raise ValueError("core case order, case membership or pinned save differs from S0.05")
    runtime = primary / "bin"
    save = saved_profile(runtime, CORE_SAVE)
    if world_fingerprint(runtime / "worlds" / CORE_SAVE) != CORE_SAVE_SHA:
        raise ValueError("World_261 differs from the retained core save fingerprint")
    save["save_sha256"] = CORE_SAVE_SHA
    config, config_sha = load(primary / CORE_CONFIG)
    if config_sha != CORE_CONFIG_SHA:
        raise ValueError(f"retained core configuration differs from its recorded SHA-256: {CORE_CONFIG}")
    approved = [core_row(case, save, config) for case in matrix["cases"]]
    candidates = [historical_row(primary, name, spec) for name, spec in CANDIDATES.items()]
    names = [row["id"] for row in approved + candidates]
    if len(set(names)) != len(names):
        raise ValueError("duplicate matrix or candidate IDs")
    combination_keys = [(row["seed"], row["save_sha256"], json.dumps(row["backend"], sort_keys=True),
                         json.dumps(row["run_options"], sort_keys=True)) for row in approved]
    if len(set(combination_keys)) != len(combination_keys):
        raise ValueError("duplicated approved seed, save, backend and route options")
    coverage = {field: dict(approved=[r["id"] for r in approved if field in r["covers"]],
                            candidates=[r["id"] for r in candidates if field in r["covers"]])
                for field in sorted(MANDATORY_FAMILIES)}
    if any(not item["approved"] and not item["candidates"] for item in coverage.values()):
        raise ValueError("one of the nine mandatory S6.05 route families has no source binding")
    defect, = (item for item in json.loads(sources[DEFECTS])["defects"] if item["id"] == ECOLOGY)
    if defect["status"] != "OPEN_EXISTING_FIXTURE_MISMATCH":
        raise ValueError("the existing ecology scope changed")
    alternate = saved_profile(runtime, "World_164")
    route = json.loads(sources[runbook])
    if route["world"] != alternate["name"] or alternate["seed"] == save["seed"]:
        raise ValueError("the retained alternate route and save no longer provide a distinct known seed")
    alternate.update(existing_runbook=runbook, approved_for_s6_05=False,
                     runbook_start_focus=route["settle"]["focus_chunk"],
                     current_saved_focus=[math.floor((alternate["saved_pose"]["position"][axis] + .5) / 16)
                                          for axis in (0, 2)],
                     runbook_flight_options=route["flight_sim_defaults"])
    return dict(schema="engine-s6-05-matrix-freeze.v1", base_revision=BASE,
                freeze_status="CORE_FROZEN_FULL_MEMBERSHIP_UNSPECIFIED",
                authorities={path: hash_bytes(raw) for path, raw in sources.items()},
                s6_05_checklist=checklist["steps"], core_scope=matrix["scope"], core_command=matrix_reference["command"],
                core_matrix_index_sha256=hash_bytes(json.dumps(matrix, sort_keys=True).encode()),
                core_saved_profile=save, core_runtime_config_sha256=config_sha,
                core_runtime_config_archive=CORE_CONFIG,
                matrix_receipts=["matrix.json", "index.json"], release_provenance=f"{BUILD}/release-provenance.json",
                approved_core_rows=approved, historical_route_candidates=candidates, coverage=coverage,
                alternate_save_candidate=alternate,
                ecology=dict(id=defect["id"], status=defect["status"], observed=defect["observed"],
                    historical_artifact=defect["evidence"], historical_artifact_sha256=hash_bytes(
                        (primary / defect["evidence"]).read_bytes()),
                    release_target="worldgen_vegetation_placement_integration_test", timeout_wall_seconds=None),
                unresolved_dependencies=BLOCKERS)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--primary-evidence", type=Path, default=ROOT)
    parser.add_argument("--manifest", type=Path, default=ROOT / MANIFEST,
                        help="historical frozen manifest to compare; read only")
    parser.add_argument("--verify", action="store_true", help="compare with the tracked freeze manifest")
    args = parser.parse_args()
    result = generate(args.primary_evidence.resolve())
    if args.verify:
        expected, digest = load(args.manifest.resolve())
        if result != expected:
            raise ValueError("the frozen matrix, route bindings or source fingerprints changed")
        print(json.dumps(dict(status="PASS_HISTORICAL_CORE_FREEZE",
                              full_s6_05="OPEN",
                              historical_ecology_is_not_current_issue_status=True, approved_rows=len(result["approved_core_rows"]),
                              archived_candidates=len(result["historical_route_candidates"]),
                              contract_families=len(result["coverage"]), manifest_sha256=digest,
                              full_freeze=result["freeze_status"])))
    else:
        print(json.dumps(result, ensure_ascii=True, indent=2))


if __name__ == "__main__":
    main()
