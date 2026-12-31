"""Offline S6 candidate validation. Never launches native code or grants runtime PASS."""

import argparse
from hashlib import sha256
import json
import math
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
HISTORICAL = ROOT / "docs/streaming/S6_05_MATRIX_FREEZE_2026_11_29.json"
DEFAULT = ROOT / "docs/streaming/S6_COMPLETE_MATRIX_CANDIDATE_2026_12_11.json"
SEAL = ROOT / "docs/streaming/S6_MATRIX_M_SAVE_SEAL_PROGRESS_2026_12_03.json"
PERFORMANCE = ROOT / "docs/streaming/S6_PERFORMANCE_PRELAUNCH_DECISION_2026_12_11.json"
CONTROLS = {
    "negative-hidden-face", "negative-zero-blocklight", "negative-stale-removal",
    "negative-air-without-field", "negative-wrong-binding", "negative-corrupt-reference",
}
FAMILIES = {
    "startup", "frontier", "return_eviction_reload", "dry_cave", "wet_cave",
    "air_pocket", "source_edit", "source_removal", "read_recovery",
    "multiple_seed_save", "backend_parity", "effects", "full_image_ON_OFF",
    "six_controls", "ecology", "qhd2k", "long_performance",
}
DISPOSITIONS = {"REUSE", "REVALIDATE_AFFECTED", "EXECUTE_MISSING", "INCOMPLETE"}
BINDING_HASHES = (
    "source_snapshot_sha256", "release_provenance_sha256", "effective_config_sha256",
    "save_snapshot_sha256", "reference_manifest_sha256",
)


def verify_save_inputs(candidate, matrix_bytes, decision, fingerprint):
    """Recheck only sealed source worlds. Prepared routes and final copies need their own checks."""
    pin = decision["matrix_candidate"]
    if (pin["sha256"] != sha256(matrix_bytes).hexdigest() or pin["bytes"] != len(matrix_bytes)
            or candidate != json.loads(matrix_bytes)):
        raise ValueError("V12 matrix binding")
    raw = SEAL.read_bytes()
    seal = json.loads(raw)
    if seal["status"] != "PASS_SEALED_SOURCE_INPUTS_ONLY" or set(candidate["saves"]) != {"W261", "W164"}:
        raise ValueError("source membership")
    result = {}
    for key, entry in candidate["saves"].items():
        original = seal["worlds"][key]
        pose = original["natural_saved_pose"]
        expected = original["fingerprint_copied"]
        path = Path(original["sealed_source_path"])
        if (entry["seal_receipt"] != {"path": SEAL.relative_to(ROOT).as_posix(),
                                      "bytes": len(raw), "sha256": sha256(raw).hexdigest()}
                or entry["id"] != key or entry["world"] != original["world"]
                or entry["seed"] != original["seed"] or entry["sealed_source_path"] != str(path)
                or entry["pose"] != (pose["position"] if key == "W261" else pose)
                or entry["exact_final_snapshot_sha256"] != expected or original["fingerprint_before"] != expected):
            raise ValueError(f"seal identity:{key}")
        if fingerprint(path) != expected:
            raise ValueError(f"source content:{key}")
        result[key] = dict(seed=entry["seed"], sha256=expected, natural_pose=pose, cases=[])
    rows = {r["id"]: r for r in candidate["rows"]}
    for row in candidate["rows"]:
        source = result[row["save_profile"]]
        if row["seed"] != source["seed"]:
            raise ValueError(f"case seed:{row['id']}")
        source["cases"].append(row["id"])
    profiles = decision["long_profiles"]
    if len(profiles) != 2 or {p["save_profile"] for p in profiles} != set(result):
        raise ValueError("long profile membership")
    for profile in profiles:
        key = profile["save_profile"]
        case = "long-matched-" + key.lower()
        row = rows[case]
        if (profile["case_id"] != case or row["save_profile"] != key
                or profile["source_snapshot_sha256"] != result[key]["sha256"]
                or profile["seed"] != result[key]["seed"] or profile["phases"] != row["phases"]
                or row["pose"] != candidate["saves"][key]["pose"]):
            raise ValueError(f"long profile identity:{key}")
    return {"status": "PASS_SEALED_INPUTS_ONLY", "sources": result, "route_start_verified": False}


def assess(candidate, historical):
    errors, blockers = [], []

    def need(condition, reason):
        if not condition:
            errors.append(reason)

    need(candidate.get("schema") == "s6.execution-matrix-candidate.v3", "schema")
    rows = candidate.get("rows", [])
    need(isinstance(rows, list) and bool(rows), "rows")
    if not isinstance(rows, list) or not all(isinstance(r, dict) for r in rows):
        rows = []
        errors.append("row_shape")
    ids = [r.get("id") for r in rows]
    need(all(isinstance(i, str) and i for i in ids), "case_id_shape")
    valid_ids = [i for i in ids if isinstance(i, str)]
    need(len(set(valid_ids)) == len(ids), "duplicate_case_id")
    by_id = {r["id"]: r for r in rows if isinstance(r.get("id"), str)}

    for group, field in (("approved_core_rows", "preserved_historical_row"),
                         ("historical_route_candidates", "preserved_historical_candidate")):
        for original in historical[group]:
            row = by_id.get(original["id"], {})
            need(row.get(field) == original, f"historical_payload:{original['id']}")

    profiles = candidate.get("backend_profiles", {})
    saves = candidate.get("saves", {})
    functional, performance = [], []
    for row in rows:
        case = row.get("id", "<missing>")
        phases = row.get("phases", [])
        need(isinstance(phases, list) and bool(phases) and all(isinstance(p, str) for p in phases),
             f"phases:{case}")
        if not isinstance(phases, list):
            phases = []
        need(row.get("save_profile") in saves, f"save:{case}")
        save = saves.get(row.get("save_profile"), {})
        need(type(row.get("seed")) is int and row["seed"] == save.get("seed"), f"seed:{case}")
        need(row.get("backend_profile") in profiles, f"backend:{case}")
        if row.get("route", {}).get("kind") == "CPU_functional_integration_test":
            need(profiles.get(row.get("backend_profile"), {}).get("execution_kind") == "cpu_functional",
                 f"cpu_functional_backend:{case}")
        need(bool(row.get("requirement_refs")), f"requirements:{case}")
        need(bool(row.get("required_artifacts")), f"artifacts:{case}")
        need(bool(row.get("expected_components")), f"gates:{case}")
        if case.startswith("optics-"):
            need(phases == ["observer-ON", "observer-OFF"], f"optics_phases:{case}")
        if case in CONTROLS:
            need(phases == ["healthy", "one-fault", "exact-restored"], f"control_phases:{case}")
        if case.startswith("long-matched-"):
            performance.append(row)
            need(phases == ["matched-baseline", "candidate"], f"performance_phases:{case}")
        else:
            functional.append(row)
            timeout = row.get("functional_timeout_seconds")
            need(isinstance(timeout, (int, float)) and not isinstance(timeout, bool)
                 and math.isfinite(timeout) and timeout > 0,
                 f"functional_timeout:{case}")
        binding = row.get("execution_binding")
        bound = isinstance(binding, dict)
        if bound:
            bound = (isinstance(binding.get("argv"), list) and bool(binding["argv"])
                     and all(isinstance(a, str) and a for a in binding["argv"])
                     and bool(binding.get("working_directory"))
                     and all(isinstance(binding.get(k), str)
                             and re.fullmatch(r"[0-9a-f]{64}", binding[k]) for k in BINDING_HASHES))
        ready = row.get("execution_ready")
        if bound:
            need(binding["save_snapshot_sha256"] == save.get("exact_final_snapshot_sha256"),
                 f"save_binding:{case}")
        need(type(ready) is bool, f"ready_flag:{case}")
        if ready:
            need(bound and not row.get("blocking_fields"), f"unbound_ready:{case}")
        else:
            blockers.append({"case_id": case, "fields": row.get("blocking_fields", [])})

    coverage = candidate.get("coverage_map", {})
    need(isinstance(coverage, dict) and FAMILIES <= set(coverage), "coverage_families")

    def walk(value, path):
        if isinstance(value, dict):
            for key, child in value.items():
                walk(child, f"{path}/{key}")
        elif isinstance(value, list):
            need(bool(value), f"empty_coverage:{path}")
            for case in value:
                need(isinstance(case, str) and case in by_id, f"coverage_target:{path}:{case}")
        else:
            errors.append(f"coverage_shape:{path}")

    walk(coverage, "coverage")
    parity = coverage.get("backend_parity", {})
    need(set(parity) >= {"desktop-gpu-full-mdi", "desktop-cpu-full-direct", "gles-full"},
         "parity_profiles")
    for backend, members in parity.items():
        for case in members:
            if case in by_id:
                need(by_id[case].get("backend_profile") == backend, f"backend_claim:{case}:{backend}")
    need(set(coverage.get("six_controls", [])) == CONTROLS, "six_controls")
    need(CONTROLS <= set(by_id), "control_membership")
    need(len(coverage.get("qhd2k", [])) >= 2, "qhd_membership")
    need(len(coverage.get("long_performance", [])) >= 2, "long_profiles")
    need(candidate.get("total_case_ids") == len(rows), "total_case_ids")
    need(candidate.get("functional_case_count") == len(functional), "functional_case_count")
    need(candidate.get("performance_profile_case_count") == len(performance), "performance_case_count")
    need(candidate.get("functional_phase_slots") == sum(len(r.get("phases", [])) for r in functional),
         "functional_phase_slots")

    dispositions = candidate.get("execution_dispositions", [])
    need(len(dispositions) == len(rows), "disposition_count")
    need({d.get("case_id") for d in dispositions} == set(by_id), "disposition_membership")
    for disposition in dispositions:
        case, decision = disposition.get("case_id"), disposition.get("decision")
        need(decision in DISPOSITIONS, f"disposition:{case}")
        if decision == "REUSE":
            evidence = disposition.get("evidence", {})
            need(isinstance(evidence, dict) and all(evidence.get(k) for k in
                 ("path", "sha256", "requirement_refs", "source_dependency_closure", "profile", "gates",
                  "negative_controls")), f"reuse_proof:{case}")
            blockers.append({"case_id": case, "reason": "reuse_requires_independent_dependency_and_artifact_verification"})
    approval = candidate.get("membership_approval")
    if approval:
        payload = {key: candidate.get(key) for key in ("saves", "backend_profiles", "rows", "coverage_map")}
        digest = sha256(json.dumps(payload, sort_keys=True, separators=(",", ":")).encode()).hexdigest()
        need(isinstance(approval, dict) and approval.get("status") == "APPROVED"
             and bool(approval.get("approved_by")) and bool(approval.get("approved_at_utc"))
             and approval.get("membership_payload_sha256") == digest, "membership_approval_binding")
    else:
        blockers.append({"contract": "C_MATRIX", "reason": "membership_not_approved"})
    return {
        "schema": "s6.execution-contract-assessment.v1",
        "structure_verdict": "FAIL" if errors else "PASS",
        "execution_verdict": "FAIL_CONTRACT" if errors else "INCOMPLETE" if blockers else "READY_FOR_EXECUTION",
        "case_count": len(rows),
        "functional_phase_slots": sum(len(r.get("phases", [])) for r in functional),
        "errors": errors, "blockers": blockers,
        "runtime_executed": False, "S6_complete": False,
        "reuse_accepted_by_this_tool": False,
        "scope": "Offline candidate assessment; structural PASS and prelaunch readiness are not native/visual/performance acceptance.",
    }


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path, default=DEFAULT)
    parser.add_argument("--structure-only", action="store_true")
    parser.add_argument("--verify-save-inputs", action="store_true")
    args = parser.parse_args(argv)
    try:
        matrix_bytes = args.manifest.read_bytes()
        candidate = json.loads(matrix_bytes)
        raw = HISTORICAL.read_bytes()
        result = assess(candidate, json.loads(raw))
        if args.verify_save_inputs:
            from engine_smoke_run import world_fingerprint
            result["save_inputs"] = verify_save_inputs(
                candidate, matrix_bytes, json.loads(PERFORMANCE.read_bytes()), world_fingerprint)
        if candidate.get("historical_freeze", {}).get("sha256") != sha256(raw).hexdigest():
            result["errors"].append("historical_freeze_hash")
            result["structure_verdict"] = "FAIL"
            result["execution_verdict"] = "FAIL_CONTRACT"
    except (OSError, ValueError, TypeError, KeyError, AttributeError) as error:
        result = {"structure_verdict": "FAIL", "execution_verdict": "FAIL_CONTRACT",
                  "errors": [str(error)], "runtime_executed": False, "S6_complete": False}
    print(json.dumps(result, indent=2))
    if result["structure_verdict"] == "FAIL":
        return 1
    return 0 if args.structure_only or result["execution_verdict"] == "READY_FOR_EXECUTION" else 2


if __name__ == "__main__":
    raise SystemExit(main())
