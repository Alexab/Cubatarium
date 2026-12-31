"""Verify only C08/T02a's declared physical-output prerequisite."""
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))
from engine_build_provenance import source_snapshot, validate_record


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def main():
    base = ROOT / "build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c08-t02a-r1"
    contract_path = ROOT / "docs/streaming/S4_02_M06_K02_CREATOR_C08_T02A_DECLARED_OUTPUT_CONTRACT_2026_12_12.json"
    contract = read(contract_path)
    registration = read(base / "registration.json")
    source = source_snapshot(ROOT)
    assert source == registration["source"]
    execution = read(base / "execution.json")
    assert execution["status"] == "PASS_FROZEN_RELEASE_DECLARED_OUTPUT_COMPONENT"
    assert execution["source_sha256"] == source["sha256"] and execution["source_frozen"]
    refs = []

    def reference(path):
        data = path.read_bytes()
        refs.append({"path": str(path), "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()})

    preimages = {}
    for ref in contract["preimages"]:
        path = Path(ref["path"])
        assert path.stat().st_size == ref["bytes"] and hashlib.sha256(path.read_bytes()).hexdigest() == ref["sha256"]
        # Original relative names follow the unique preimages directory.
        name = path.as_posix().split("/preimages/", 1)[1]
        preimages[name] = path.read_text(encoding="utf-8-sig")
        reference(path)

    scheduler_path = "src/World/Chunks/ChunkLoadScheduler.h"
    scheduler = (ROOT / scheduler_path).read_text(encoding="utf-8-sig")
    start = scheduler.index("    // Future writes from already retained physical results")
    end = scheduler.index("    // IsPending only accepts keys", start)
    assert scheduler[:start] + scheduler[end:] == preimages[scheduler_path]
    worker_path = "src/World/Core/CooperativeTerrainWorkerSource.h"
    worker_source = (ROOT / worker_path).read_text(encoding="utf-8-sig")
    start = worker_source.index("  // Unlike the current-output observation above")
    end = worker_source.index("};", start)
    assert worker_source[:start] + worker_source[end:] == preimages[worker_path]
    # Exact projections prove that existing data fields, old methods and
    # admission/retirement behavior were not edited by this increment.
    for name in preimages:
        reference(ROOT / name)

    worker = read(base / "worker.json")
    handoff = read(base / "handoff.json")
    assert worker["status"] == "PASS_SCOPED_N12_II_K04_WORKER_OUTPUT_SOURCE"
    assert handoff["status"] == "PASS_FOCUSED_K05_REQUIRES_AFFECTED_CONSUMERS_AND_COMMITTED_WITNESS"
    w, h = worker["declared_future_output_checks"], handoff["declared_future_output_checks"]
    assert worker["boundary_checks"] == [True, True, True]
    assert worker["active_preparing"] > 0 and worker["active_pending"] > 0
    assert worker["active_upper"] == worker["active_known"]
    assert worker["active_source_query_count"] == 8 and worker["active_source_query_requests"] == 0
    assert w["passive_query_allocations"] == 0
    assert all(w[key] for key in ["completed_eight", "actual_preparing_rejected", "same_captured_completion", "unknown_copy_rejected_data_retained", "explicit_empty_move_copy_zero", "late_empty_write_rejected", "installed_predecessor_retained", "missing_overflow_expired_rejected"])
    assert h["actual_scheduler_columns"] > 0 and h["snapshot_rejection_controls"] == 6
    assert h["queries"] == 8 and h["query_allocations"] == 0 and h["actual_commit_retirement"]
    assert not w["whole_terrain_bound_qualified"] and not h["whole_terrain_bound_qualified"]
    for name in ["worker", "handoff", "desktop"]:
        assert read(base / (name + ".outcome.json"))["exit_code"] == 0
        for suffix in [".outcome.json", ".stdout", ".stderr"]:
            reference(base / (name + suffix))
    validate_record(read(base / "release-provenance.json"), source, base / "tested-Cubatarium.exe")
    unit = base / "tested-world_owned_storage_test.exe"
    assert hashlib.sha256(unit.read_bytes()).hexdigest() == execution["unit_exe_sha256"]
    for path in [contract_path, base / "registration.json", base / "execution.json", base / "worker.json", base / "handoff.json", base / "execute.py", base / "release-provenance.json", unit, base / "tested-Cubatarium.exe", Path(__file__)]:
        reference(path)
    result = {
        "status": "PASS_C08_T02A_DECLARED_PHYSICAL_OUTPUT_PREREQUISITE_ONLY",
        "source_sha256": source["sha256"], "cases_complete": [f"F{i:02}" for i in range(1, 9)],
        "source_method_only_projections": True, "new_fixed_fields": 0,
        "original_worker_and_handoff_routes_pass": True, "canonical_release_provenance_valid": True,
        "refs": refs, "T02_complete": False, "C08_complete": False, "K02_complete": False,
        "M06_complete": False, "full_S0_S6_complete": False,
        "remaining": "Checked terrain predecessor plus all actual admitted input domains, unscheduled grid model/prewrite binding, five-source join and full C08 acceptance remain OPEN."
    }
    with (base / "verification.json").open("x", encoding="utf-8", newline="\n") as output:
        json.dump(result, output, ensure_ascii=False, indent=2)
        output.write("\n")
    print(json.dumps({"status": result["status"], "refs": len(refs), "T02_complete": False}))


if __name__ == "__main__":
    main()
