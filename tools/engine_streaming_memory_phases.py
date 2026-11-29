"""Verify a retained-memory census from an identified native Release run."""

import argparse
import hashlib
import json
from pathlib import Path
import re


PHASES = {
    "cooperative_loaded",
    "streaming_handoff",
    "first_world_paint",
    "streaming_active_save",
    "streaming_motion",
}
MARKER = b" [WorldMemoryPhase] "
GENERATION_MARKER = b" [GenerationWorkingStorage] "
RELIGHT_MARKER = b" [RelightWorkingStorage] "
MESH_TASK_MARKER = b" [MeshTaskSnapshotStorage] "
RELIGHT_APPLY = re.compile(rb" \[RelightAudit\] apply job=(\d+) [^\r\n]*? submit_epoch=(\d+)\b")
GENERATION_COMMIT = re.compile(
    rb" \[WorldColumnSource\] source=procedural outcome=committed "
    rb"coord=\((-?\d+),0,(-?\d+)\) request_id=(\d+) demand_id=\d+ priority=-?\d+ token=(\d+)\b"
)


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


def verify_mesh_snapshot_owners(row, retained, work_slot_limit, generation_total):
    if not isinstance(row, dict) or row.get("supported") is not True:
        raise ValueError("mesh snapshot owners were not collected or supported")
    width = natural(row, "snapshot_bytes")
    tasks = natural(row, "task_count")
    task_bytes = natural(row, "task_requested_bytes")
    allocator = natural(row, "task_allocator_requested_bytes")
    ready = natural(row, "ready_gpu_snapshots")
    ready_bytes = natural(row, "ready_gpu_snapshots_bytes_in_completed")
    pending = natural(row, "gpu_pending_snapshots")
    queue = natural(row, "gpu_pending_queue_requested_bytes")
    host = natural(row, "gpu_pending_host_requested_bytes")
    if (not width or tasks > work_slot_limit or bool(tasks) != bool(task_bytes) or
            (tasks and (not allocator or task_bytes < tasks * width or task_bytes % tasks))):
        raise ValueError("mesh task storage differs from its live admission slots")
    if (ready > retained["completed_mesh_results"] or ready_bytes != ready * width or
            ready_bytes > retained["completed_mesh_backing_bytes"]):
        raise ValueError("ready GPU snapshots differ from existing completed backing")
    if queue < pending * width or host < queue or (not pending and host != queue):
        raise ValueError("pending GPU snapshots differ from their host backing")
    if natural(row, "named_with_mesh_snapshot_owners_bytes") != generation_total + task_bytes + allocator + host:
        raise ValueError("mesh snapshot subtotal includes a duplicate or missing contribution")
    return row


def verify_mesh_task_storage_samples(rows):
    keys = set()
    for row in rows:
        frame = natural(row, "frame_epoch")
        epoch = natural(row, "capture_world_epoch")
        width = natural(row, "snapshot_bytes")
        task_count = natural(row, "task_count")
        task_bytes = natural(row, "task_requested_bytes")
        slot_limit = natural(row, "work_slot_limit")
        cache_count = natural(row, "capture_cache_entries")
        cache_credits = natural(row, "capture_cache_credits")
        cache_bytes = natural(row, "capture_cache_requested_bytes")
        if (row.get("schema") != "mesh-task-snapshot-storage.v1" or (epoch, frame) in keys or
                not min(frame, epoch, width, task_count, cache_count) or task_count > slot_limit or
                task_bytes < task_count * width or task_bytes % task_count or
                cache_count > 512 or cache_credits > cache_count or cache_bytes < cache_count * width):
            raise ValueError("invalid simultaneous mesh task and capture-cache storage")
        keys.add((epoch, frame))
    return rows


def verify_worker_buffer_union(sample):
    output = natural(sample, "output_requested_bytes")
    live = natural(sample, "live_budget_requested_bytes")
    ready = natural(sample, "ready_count")
    all_ready_backing = natural(sample, "ready_requested_bytes")
    same_budget = natural(sample, "ready_in_budget_requested_bytes")
    union_bytes = natural(sample, "buffer_union_requested_bytes")
    if (not output or ready > min(8, natural(sample, "ready_capacity")) or
            (not ready and all_ready_backing) or same_budget > all_ready_backing or
            output + same_budget > live or union_bytes != live + all_ready_backing - same_budget):
        raise ValueError("generation worker buffer partition is inconsistent")
    return union_bytes


def verify_generation_working_storage(row, committed):
    coord = row.get("coord")
    token = natural(row, "token")
    request = natural(row, "request_id")
    if (row.get("schema") != "generation-working-storage.v1" or not isinstance(coord, list) or
            len(coord) != 3 or any(type(axis) is not int for axis in coord) or coord[1] != 0 or
            not token or not request):
        raise ValueError("invalid generation working-storage identity")
    terrain = row["terrain"]
    buffer_union = verify_worker_buffer_union(terrain)
    verify_worker_buffer_union(row["before_ready"])
    expected_case = "ready_overlap" if terrain["ready_in_budget_requested_bytes"] else "single"
    if row.get("case") != expected_case:
        raise ValueError("generation worker overlap case differs from the owner snapshot")
    scratch = row["scratch"]
    resident = natural(scratch, "resident_chunks")
    recycled = natural(scratch, "recycled_chunks")
    chunk_width = natural(scratch, "geometry_chunk_width")
    metadata = natural(scratch, "metadata_requested_bytes")
    field_bytes = natural(scratch, "field_requested_bytes")
    fields = natural(scratch, "light_fields")
    if (not min(resident, chunk_width, metadata, field_bytes, fields) or
            type(scratch.get("cache_profile_supported")) is not bool):
        raise ValueError("generation scratch manager lacks owned backing")
    for key in ("density_cache_backing_bytes", "coarse_cache_backing_bytes"):
        natural(scratch, key)
    manager_bytes = (resident + recycled) * chunk_width + metadata + field_bytes
    return {
        **row,
        "committed_same_request": (request, token, *coord) in committed,
        "scratch_manager_requested_bytes": manager_bytes,
        "named_worker_and_buffer_union_requested_bytes": manager_bytes + buffer_union,
    }


def verify_generation_working_samples(rows, committed):
    samples = [verify_generation_working_storage(row, committed) for row in rows]
    keys = {(row["request_id"], row["token"], *row["coord"]) for row in samples}
    if len(keys) != len(samples):
        raise ValueError("duplicate generation worker checkpoint for one request")
    if not any(row["case"] == "ready_overlap" and row["committed_same_request"] for row in samples):
        raise ValueError("no committed generation worker sample overlapped ready backing")
    return samples


def verify_relight_working_samples(rows, applied):
    result = []
    identities = set()
    for row in rows:
        identity = (natural(row, "job_id"), natural(row, "epoch"))
        if row.get("schema") != "relight-working-storage.v1" or not all(identity) or identity in identities:
            raise ValueError("invalid or duplicate relight worker identity")
        identities.add(identity)
        captures = natural(row, "captures")
        capture = natural(row, "capture_requested_bytes")
        own_capture = natural(row, "own_capture_requested_bytes")
        output_count = natural(row, "working_output_count")
        output = natural(row, "working_output_requested_bytes")
        ready = natural(row, "ready_count")
        ready_backing = natural(row, "ready_backing_requested_bytes")
        slots = natural(row, "ready_slot_requested_bytes")
        combined = natural(row, "combined_requested_bytes")
        if (not min(captures, own_capture, output_count, output, ready, ready_backing, slots) or
                captures > 8 or ready > 128 or capture < own_capture or
                (captures == 1 and capture != own_capture) or
                combined != capture + output + ready_backing + slots):
            raise ValueError("relight working storage does not match its simultaneous owners")
        result.append({**row, "applied_same_job": identity in applied})
    if not any(row["applied_same_job"] for row in result):
        raise ValueError("no applied relight worker sample overlapped ready storage")
    return result


def verify_phase(row, pid, *, require_stock_mesh=False, require_generation_buffers=False,
                 require_mesh_snapshots=False):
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
    if require_generation_buffers or key in row or require_mesh_snapshots or "mesh_snapshot_owners" in row:
        sample[key] = verify_generation_buffers(row.get(key), generation_backing, expected)
    key = "mesh_snapshot_owners"
    if require_mesh_snapshots or key in row:
        generation = sample["generation_buffer_owners"]
        sample[key] = verify_mesh_snapshot_owners(row.get(key), retained,
                                                  natural(counters, "pipeline_work_slot_limit"),
                                                  generation["named_with_generation_work_bytes"])
    return sample


def replay(run, provenance_path, *, require_stock_mesh=False, require_generation_buffers=False,
           require_generation_work=False, require_relight_work=False, require_mesh_snapshots=False):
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
    worker_rows = []
    committed = set()
    relight_rows = []
    relight_seen = set()
    relight_applied = set()
    mesh_tasks = []
    for info in logs:
        with info.open("rb") as stream:
            for line in stream:
                if MARKER in line:
                    samples.append(verify_phase(json.loads(line.split(MARKER, 1)[1]), pid,
                                                require_stock_mesh=require_stock_mesh,
                                                require_generation_buffers=require_generation_buffers,
                                                require_mesh_snapshots=require_mesh_snapshots))
                if require_mesh_snapshots and MESH_TASK_MARKER in line:
                    mesh_tasks.append(json.loads(line.split(MESH_TASK_MARKER, 1)[1]))
                if require_generation_work:
                    if GENERATION_MARKER in line:
                        worker_rows.append(json.loads(line.split(GENERATION_MARKER, 1)[1]))
                    elif b"source=procedural outcome=committed" in line:
                        if match := GENERATION_COMMIT.search(line):
                            x, z, request, token = map(int, match.groups())
                            committed.add((request, token, x, 0, z))
                if require_relight_work:
                    if RELIGHT_MARKER in line:
                        row = json.loads(line.split(RELIGHT_MARKER, 1)[1])
                        relight_rows.append(row)
                        relight_seen.add((natural(row, "job_id"), natural(row, "epoch")))
                    elif b" [RelightAudit] apply job=" in line and (match := RELIGHT_APPLY.search(line)):
                        identity = tuple(map(int, match.groups()))
                        if identity in relight_seen:
                            relight_applied.add(identity)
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
    result = {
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
    if require_generation_work:
        result["generation_working_storage"] = verify_generation_working_samples(worker_rows, committed)
    if require_relight_work:
        result["relight_working_storage"] = verify_relight_working_samples(relight_rows, relight_applied)
    if require_mesh_snapshots:
        rows = [sample["mesh_snapshot_owners"] for sample in samples]
        admissions = verify_mesh_task_storage_samples(mesh_tasks)
        widths = {row["task_requested_bytes"] // row["task_count"]
                  for row in rows + admissions if row["task_count"]}
        if len({row["snapshot_bytes"] for row in rows + admissions}) != 1 or len(widths) > 1:
            raise ValueError("mesh snapshot allocation widths changed within one run")
        overlaps = [sample for sample in samples if sample["mesh_snapshot_owners"]["task_count"] and
                    sample["retained_payloads"]["capture_cache_entries"]]
        if not overlaps and not admissions:
            raise ValueError("no mesh task storage was observed alongside the capture cache")
        result["mesh_snapshot_observation"] = {
            "task_cache_overlap_phases": len(overlaps),
            "task_cache_admission_samples": admissions,
            "task_allocation_bytes": next(iter(widths)),
            "ready_gpu_snapshot_observed": any(row["ready_gpu_snapshots"] for row in rows),
            "pending_gpu_snapshot_observed": any(row["gpu_pending_snapshots"] for row in rows),
        }
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("provenance", type=Path)
    parser.add_argument("--require-stock-mesh", action="store_true")
    parser.add_argument("--require-generation-buffers", action="store_true")
    parser.add_argument("--require-generation-work", action="store_true")
    parser.add_argument("--require-relight-work", action="store_true")
    parser.add_argument("--require-mesh-snapshots", action="store_true")
    arguments = parser.parse_args()
    try:
        result = replay(arguments.run, arguments.provenance, require_stock_mesh=arguments.require_stock_mesh,
                        require_generation_buffers=arguments.require_generation_buffers,
                        require_generation_work=arguments.require_generation_work,
                        require_relight_work=arguments.require_relight_work,
                        require_mesh_snapshots=arguments.require_mesh_snapshots)
    except (KeyError, TypeError, ValueError, OSError) as error:
        parser.exit(1, f"{error}\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
