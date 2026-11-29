"""Verify a retained-memory census from an identified native Release run."""

import argparse
import hashlib
import json
from pathlib import Path


PHASES = {
    "cooperative_loaded",
    "streaming_handoff",
    "first_world_paint",
    "streaming_active_save",
    "streaming_motion",
}
MARKER = b" [WorldMemoryPhase] "


def read_json(path):
    return json.loads(path.read_bytes())


def artifact(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        while block := stream.read(1024 * 1024):
            digest.update(block)
    return {"path": path.as_posix(), "sha256": digest.hexdigest()}


def natural(values, key):
    value = values.get(key)
    if type(value) is not int or value < 0:
        raise ValueError(f"invalid counter {key}")
    return value


def streaming_counters(row):
    values = {}
    for token in row["streaming_census"].split():
        key, _, value = token.partition("=")
        if key in values:
            raise ValueError(f"duplicate streaming counter {key}")
        if value.isascii() and value.isdecimal():
            values[key] = int(value)
    return values


def verify_stock_cpu_mesh(row, counters):
    if not isinstance(row, dict) or row.get("supported") is not True:
        raise ValueError("stock CPU mesh working-storage source was not collected or supported")
    pool = natural(row, "mesh_worker_count")
    slots = natural(row, "shared_work_slot_limit")
    workers = natural(row, "running_stock_worker_limit")
    per_worker = natural(row, "per_running_worker_requested_upper_bytes")
    if (slots != natural(counters, "pipeline_work_slot_limit") or workers != min(pool, slots) or
            per_worker == 0 or natural(row, "world_requested_upper_bytes") != workers * per_worker):
        raise ValueError("inconsistent stock CPU mesh working-storage bound")
    return row


def verify_generation_buffers(row, ready_backing, retained_total):
    if not isinstance(row, dict) or row.get("supported") is not True:
        raise ValueError("generation buffer owners were not collected or supported")
    present = row.get("scheduler_present")
    live = natural(row, "live_budget_buffer_heap_bytes")
    ready = natural(row, "ready_in_budget_buffer_heap_bytes")
    outside = natural(row, "outside_ready_budget_buffer_heap_bytes")
    if (type(present) is not bool or (not present and (live or ready_backing)) or
            ready > min(live, ready_backing) or outside != live - ready or
            natural(row, "named_with_generation_work_bytes") != retained_total + outside):
        raise ValueError("inconsistent generation buffer ownership or duplicate backing")
    return row


def verify_phase(row, pid, *, require_stock_mesh=False, require_generation_buffers=False):
    if (row.get("schema") != "world-memory-phase.v1" or row.get("process_id") != pid or
            row.get("phase") not in PHASES or natural(row, "world_epoch") == 0):
        raise ValueError("foreign or incomplete memory phase")
    retained = row.get("retained_payloads")
    if not isinstance(retained, dict):
        raise ValueError("retained payload owners were not collected")
    published = row["mesh_publications"]
    if any(term.get("supported") is not True for term in (row["named_source"], published, retained)):
        raise ValueError("unsupported source layout in memory phase")
    counters = streaming_counters(row)
    capture_count = natural(retained, "capture_cache_entries")
    mesh_count = natural(retained, "completed_mesh_results")
    generation_count = natural(retained, "generation_ready_results")
    if (capture_count > 512 or natural(retained, "capture_cache_credits") > capture_count or
            mesh_count > natural(retained, "completed_mesh_slot_capacity") or
            natural(retained, "completed_mesh_credits") != mesh_count or
            generation_count > min(8, natural(retained, "generation_completed_slot_capacity"))):
        raise ValueError("retained payload counts exceed the producer envelope")
    mesh_backing = natural(retained, "completed_mesh_backing_bytes")
    generation_backing = natural(retained, "generation_ready_buffer_heap_bytes")
    if (bool(mesh_backing) != bool(mesh_count) or
            (generation_count == 0 and generation_backing != 0)):
        raise ValueError("retained payload bytes have no matching owner")
    if (natural(retained, "completed_mesh_slot_heap_bytes_in_streaming") !=
            natural(counters, "mesh_completed_slots_bytes")):
        raise ValueError("completed mesh slots differ from the existing census")
    prior_total = natural(published, "named_with_publication_bytes")
    expected = prior_total + sum(natural(retained, key) for key in (
        "capture_cache_heap_bytes", "completed_mesh_backing_bytes",
        "generation_slot_heap_bytes", "generation_ready_buffer_heap_bytes",
    ))
    if natural(retained, "named_with_retained_payloads_bytes") != expected:
        raise ValueError("retained subtotal includes a duplicate or missing contribution")
    if natural(counters, "pipeline_credit_sample_valid") != 1:
        raise ValueError("pipeline admission observation was invalid")
    sample = {
        "phase": row["phase"],
        "frame_epoch": natural(row, "frame_epoch"),
        "world_epoch": row["world_epoch"],
        "retained_payloads": retained,
        "prior_named_publication_bytes": prior_total,
        "relight_capture_count": natural(counters, "relight_capture_count"),
        "relight_capture_bytes": natural(counters, "relight_capture_bytes"),
        "relight_completed_count": natural(counters, "relight_completed_count"),
        "relight_completed_backing_bytes": natural(counters, "relight_completed_backing_bytes"),
        "pipeline_reserved_bytes": natural(counters, "pipeline_credit_bytes"),
        "generation_reserved_bytes": natural(counters, "generation_reserved_bytes"),
        "active_io_workers": natural(row["io"], "active_workers"),
    }
    key = "stock_cpu_mesh_working_storage"
    if require_stock_mesh or key in row:
        sample[key] = verify_stock_cpu_mesh(row.get(key), counters)
    key = "generation_buffer_owners"
    if require_generation_buffers or key in row:
        sample[key] = verify_generation_buffers(row.get(key), generation_backing, expected)
    return sample


def replay(run, provenance_path, *, require_stock_mesh=False, require_generation_buffers=False):
    route = read_json(run / "route.json")
    provenance = read_json(provenance_path)
    verdict = read_json(run / "smoke-verdict.json")
    flight = read_json(run / "flight_sim_report.json")
    components = verdict["components"]
    decisive = ("runtime", "build_provenance", "startup", "normal_shutdown", "route", "inspection", "route_path")
    if (route["world_source"] != "World_261" or route.get("startup_only") is not False or
            route["git_sha"] != provenance["git_sha"] or route["exe_sha256"] != provenance["exe_sha256"] or
            any(components[name]["status"] != "PASS" for name in decisive) or
            natural(flight, "diagnostic_relocations_after_start") != 0):
        raise ValueError("run did not qualify for retained-memory verification")
    pid = natural(flight["windows_memory_checkpoint_after_loop"], "process_id")
    logs = sorted((run / "logs").glob(f"*.log.INFO.*.{pid}"))
    if pid == 0 or not logs:
        raise ValueError("phase log is not from the process that produced the native receipt")
    samples = []
    for info in logs:
        with info.open("rb") as stream:
            samples.extend(
                verify_phase(json.loads(line.split(MARKER, 1)[1]), pid,
                             require_stock_mesh=require_stock_mesh,
                             require_generation_buffers=require_generation_buffers)
                for line in stream if MARKER in line
            )
    if {sample["phase"] for sample in samples} != PHASES:
        raise ValueError("startup, active save and motion phases are required")
    keys = [(sample["world_epoch"], sample["phase"], sample["frame_epoch"]) for sample in samples]
    if len(keys) != len(set(keys)):
        raise ValueError("duplicate memory phase on the same world frame")
    if require_stock_mesh:
        stock = [sample["stock_cpu_mesh_working_storage"] for sample in samples]
        if (len({row["per_running_worker_requested_upper_bytes"] for row in stock}) != 1 or
                not any(row["running_stock_worker_limit"] for row in stock)):
            raise ValueError("stock CPU mesh working-storage source or worker pool is inconsistent")
    if require_generation_buffers and not any(
            sample["generation_buffer_owners"]["scheduler_present"] for sample in samples):
        raise ValueError("generation scheduler was absent at every phase")
    return {
        "schema": "engine-retained-streaming-memory.v1",
        "status": "PASS",
        "scope": "Named retained payload owners at sampled native phase checkpoints",
        "whole_runtime_memory_complete": False,
        "git_sha": route["git_sha"],
        "exe_sha256": route["exe_sha256"],
        "world_source_sha256": route["source_world_sha256"],
        "process_id": pid,
        "capture_cache_live_observed": any(s["retained_payloads"]["capture_cache_entries"] for s in samples),
        "mesh_completed_live_observed": any(s["retained_payloads"]["completed_mesh_results"] for s in samples),
        "generation_ready_live_observed": any(s["retained_payloads"]["generation_ready_results"] for s in samples),
        "relight_capture_live_observed": any(s["relight_capture_count"] for s in samples),
        "samples": samples,
        "logs": [artifact(info) for info in logs],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("provenance", type=Path)
    parser.add_argument("--require-stock-mesh", action="store_true")
    parser.add_argument("--require-generation-buffers", action="store_true")
    arguments = parser.parse_args()
    try:
        result = replay(arguments.run, arguments.provenance, require_stock_mesh=arguments.require_stock_mesh,
                        require_generation_buffers=arguments.require_generation_buffers)
    except (KeyError, TypeError, ValueError, OSError) as error:
        parser.exit(1, f"{error}\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
