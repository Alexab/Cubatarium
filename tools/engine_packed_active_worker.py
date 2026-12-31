"""Validate one held post-geometry CPU job overlapping ordinary packed Finish.

The immutable idle oracle supplies capacity and packet-transfer primitives;
its idle-only admission is never bypassed or given a forged zero-worker row.
"""

import argparse
import hashlib
import json
from pathlib import Path

from engine_packed_host_phases import (
    BASELINE_TERMS, PHASE_UPPERS, SCRATCH_BYTES, TEMPORARY_FIELDS, TICKET_FIELDS,
    TOP_FIELDS, WORKER_FIELDS,
    add, allocation, natural, no_duplicate_keys, require, unique_allocations,
    verify_range_transfer,
)


WORKER_SOURCE_UPPER = 38345857
GEOMETRY_WIDTHS = {"batches": 72, "vertices": 40, "indices": 4}
EMPTY_CROSS_REQUESTED = 176
RESULT_SHELL_BYTES = 6064


def coord(value, label):
    require(isinstance(value, list) and len(value) == 3
            and all(type(axis) is int and -(1 << 31) <= axis < (1 << 31) for axis in value),
            f"invalid {label} coordinate")
    return value


def geometry_allocations(values):
    require(isinstance(values, list) and [a["kind"] for a in values] == list(GEOMETRY_WIDTHS),
            "missing ordered post-geometry owned allocations")
    owned = []
    for value in values:
        require(value.keys() == {"kind", "id", "capacity", "element_bytes", "bytes"}
                and value["element_bytes"] == GEOMETRY_WIDTHS[value["kind"]]
                and value["capacity"] > 0, "unsupported stock geometry allocation profile")
        owned.append(allocation(value["id"], value["capacity"], value["element_bytes"],
                                value["bytes"], "held geometry"))
    return owned, unique_allocations(owned)


def validate_held(held):
    require(isinstance(held, dict), "missing current held-worker receipt")
    for key in ("worker", "job", "world_epoch", "capture_generation", "snapshot_id", "snapshot_bytes",
                "task_bytes", "task_allocations", "cross_owner", "catalog", "geometry_catalog",
                "world_geometry", "retry_owner", "hold_ns", "allocation_epoch", "live_bytes",
                "attempts", "blocks", "work_slots", "snapshot_reservation_bytes", "source_upper", "geometry_bytes"):
        natural(held[key], "held " + key, positive=True)
    for key in ("source_revision", "submit_epoch", "cross_entries", "cross_bytes", "third_party_task_bytes"):
        natural(held[key], "held " + key)
    coord(held["coord"], "held worker")
    require(held["source_upper"] == WORKER_SOURCE_UPPER, "worker source upper differs from accepted stock model")
    require(held["task_allocations"] == 1 and held["third_party_task_bytes"] == 0
            and held["task_bytes"] >= held["snapshot_bytes"],
            "held snapshot/callable lacks its one current preallocated task owner")
    require(held["catalog"] == held["geometry_catalog"]
            and held["render_light_present"] is False and held["result_credit_present"] is False,
            "held worker is not the selected pinned-catalog post-geometry/pre-credit profile")
    owned, vector_bytes = geometry_allocations(held["allocations"])
    require(held["cross_entries"] == 0 and held["cross_bytes"] == EMPTY_CROSS_REQUESTED,
            "held cross backing differs from the selected empty-map source profile")
    require(held["geometry_bytes"] == add(vector_bytes, held["cross_bytes"])
            and 0 < held["geometry_bytes"] <= WORKER_SOURCE_UPPER,
            "held worker has zero, omitted, duplicated, or unsupported geometry backing")
    require(held["live_bytes"] == held["geometry_bytes"] and held["blocks"] == len(owned) + 2
            and held["attempts"] >= held["blocks"],
            "held allocation epoch does not independently identify the live geometry")
    aliases = {held[k] for k in ("worker", "snapshot_id", "cross_owner", "catalog",
                                "geometry_catalog", "world_geometry", "retry_owner")}
    require(not {identity for identity, _ in owned} & aliases,
            "geometry allocation aliases an existing task/capture/shared owner")
    return owned


def validate_phase(phase, held, outcome, packed_coord):
    require(isinstance(phase, dict), "missing active render phase")
    counters = ("begin_ns", "end_ns", "allocation_epoch", "start_live", "stop_live", "peak_live",
                "start_attempts", "stop_attempts", "start_refusals", "stop_refusals")
    for key in counters:
        natural(phase[key], "phase " + key, positive=key in {"begin_ns", "end_ns", "allocation_epoch"})
    require(held["hold_ns"] <= phase["begin_ns"] <= phase["end_ns"]
            and phase["allocation_epoch"] == held["allocation_epoch"],
            "Finish predates the live hold or uses another allocation epoch")
    require(phase["start_live"] == held["live_bytes"]
            and phase["peak_live"] >= max(phase["start_live"], phase["stop_live"])
            and phase["stop_attempts"] >= phase["start_attempts"]
            and phase["stop_refusals"] >= phase["start_refusals"],
            "render differential is not based on the current unchanged held geometry")
    row = phase["receipt"]
    require(isinstance(row, dict) and row.keys() == TOP_FIELDS
            and row["schema"] == "packed-host-phase.v1" and row["operation"] == "rle"
            and row["outcome"] == outcome, "active profile requires its ordinary refused/ready Finish pair")
    for key in ("pipeline", "cache", "context", "world_epoch", "job", "capture_generation", "readback_storage",
                "staging_allocator", "staging_storage", "sequence"):
        natural(row[key], "packed " + key, positive=True)
    natural(row["frame"], "packed frame")
    # Capture generation denotes the shared capture policy, not a unique job.
    gpu_capture = (row["world_epoch"], *packed_coord, row["capture_generation"])
    cpu_capture = (held["world_epoch"], *held["coord"], held["capture_generation"])
    require(row["world_epoch"] == held["world_epoch"] and row["job"] != held["job"]
            and gpu_capture != cpu_capture,
            "CPU and GPU jobs/captures do not belong to distinct work in one current world")
    for key in ("scratch_bytes", "leases_before", "leases_after"):
        natural(row[key], "packed " + key)
    require(row["scratch_bytes"] == SCRATCH_BYTES and row["leases_before"] == 1
            and row["leases_after"] == (1 if outcome == "allocation_deferred" else 0),
            "ordinary overlap changed retained scratch or its single leased ticket")
    baseline, worker = row["baseline"], row["worker"]
    require(isinstance(baseline, dict) and baseline.keys() == BASELINE_TERMS
            and isinstance(worker, dict) and worker.keys() == WORKER_FIELDS,
            "missing current cache/task owner backing")
    base_bytes = add(*(natural(v, "baseline " + k) for k, v in baseline.items()))
    for key, value in worker.items():
        natural(value, "worker " + key, positive=key == "id")
    require(worker["id"] == held["worker"] and worker["in_flight"] == 1
            and worker["completed"] == worker["ready"] == 0
            and worker["task_bytes"] == held["task_bytes"],
            "active worker is missing, falsely idle, completed, or in a different cache task census")
    worker_bytes = add(*(worker[k] for k in WORKER_FIELDS - {"id", "in_flight", "completed"}))
    local = row["local_packet"]
    require(local["present"] is False and local["in_baseline"] is False
            and all(local[k] == 0 for k in ("bytes", "cross_owner", "cross_bytes", "result_credit",
                                          "gpu_credit", "credit_bytes")),
            "ordinary Pass B unexpectedly adds a local Pass A owner")
    ticket, palettes = row["ticket"], row["palettes"]
    require(isinstance(ticket, dict) and ticket.keys() == TICKET_FIELDS, "incomplete exact GPU ticket")
    for key, value in ticket.items():
        natural(value, "GPU ticket " + key)
    require(isinstance(palettes, list) and len(palettes) == 1, "missing actual GPU palette owner")
    palette = palettes[0]
    for key in ("id", "capacity", "element_bytes", "bytes", "index", "generation",
                "seed_staging_index", "seed_staging_generation"):
        natural(palette[key], "GPU palette " + key)
    allocation(ticket["palette_id"], ticket["palette_capacity"], 2, ticket["palette_bytes"], "GPU ticket palette")
    require(ticket["palette_capacity"] == palette["capacity"] == 1024
            and ticket["palette_bytes"] == palette["bytes"] == 2048 and palette["element_bytes"] == 2
            and ticket["palette_id"] == palette["id"] and palette["in_baseline"] is True
            and palette["baseline_term"] == "gpu_pending" and baseline["gpu_pending"] >= palette["bytes"],
            "palette is missing, duplicated, or charged outside its existing pending owner")
    for key in ("staging_index", "readback_index"):
        require(type(ticket[key]) is int and ticket[key] >= 0, "invalid GPU slot index")
    require(ticket["readback_index"] < 8, "GPU readback index exceeds the existing ring")
    for key in ("staging_generation", "readback_generation"):
        natural(ticket[key], "ticket " + key, positive=True)
    require(ticket["readback_index"] == palette["index"]
            and ticket["readback_generation"] == palette["generation"]
            and ticket["staging_index"] == palette["seed_staging_index"]
            and ticket["staging_generation"] == palette["seed_staging_generation"],
            "GPU ticket lost its independently seeded staging/readback generation")
    temporary = row["temporary"]
    require(isinstance(temporary, dict) and temporary.keys() == TEMPORARY_FIELDS,
            "missing exclusive ordinary Finish temporary")
    for key in ("upper", "observed_peak", "refusals", "max_request"):
        natural(temporary[key], "temporary " + key)
    delta = phase["peak_live"] - phase["start_live"]
    refusals = phase["stop_refusals"] - phase["start_refusals"]
    require(temporary["upper"] == PHASE_UPPERS["rle"] and temporary["measured"] is True
            and temporary["observed_peak"] == delta <= PHASE_UPPERS["rle"]
            and temporary["refusals"] == refusals == (1 if outcome == "allocation_deferred" else 0),
            "render phase did not measure its differential in the held allocation epoch")
    natural(temporary["max_request"], "render maximum request", positive=True)
    ranges = row["range"]
    for key in ("id", "bytes", "capacity", "element_bytes", "delivery_id", "delivery_bytes",
                "delivery_baseline_bytes", "delivery_palette_id", "delivery_palette_bytes",
                "published_id", "published_bytes"):
        natural(ranges[key], "range " + key)
    require(ranges["element_bytes"] == 16 and ranges["in_baseline"] is False,
            "new range backing is charged twice to a retained owner")
    natural(ranges["published_id"], "previous GPU range address", positive=True)
    require(0 < ranges["published_bytes"] <= baseline["published"], "prior committed GPU range is unrepresented")
    allocation(ranges["id"], ranges["capacity"], 16, ranges["bytes"], "new GPU range")
    transfer = None
    if outcome == "allocation_deferred":
        require(ranges["id"] == ranges["bytes"] == ranges["capacity"] == ranges["delivery_id"] == 0
                and ranges["transfer"] is None and phase["stop_live"] == held["live_bytes"]
                and delta == 0 and temporary["max_request"] == 512
                and phase["stop_attempts"] - phase["start_attempts"] == 1,
                "selected first-allocation refusal did not retain the live worker/ticket baseline")
    else:
        require(ranges["id"] and ranges["bytes"] <= 44247
                and ranges["delivery_id"] == ranges["id"] and ranges["delivery_bytes"] == ranges["bytes"]
                and ranges["delivery_palette_id"] == ticket["palette_id"]
                and ranges["delivery_palette_bytes"] == ticket["palette_bytes"]
                and phase["stop_live"] == add(held["live_bytes"], ranges["bytes"])
                and phase["stop_attempts"] > phase["start_attempts"]
                and delta >= ranges["bytes"], "ready range lost exact backing or changed held geometry")
        transfer = verify_range_transfer(row)
    disjoint = {ticket["palette_id"], ranges["published_id"], ranges["id"]} - {0}
    if transfer:
        receipt = ranges["transfer"]
        disjoint.add(receipt["delivery_owner"])
        for key in ("pending_before", "delivery_before", "delivery_after"):
            disjoint.update(receipt[key][name] for name in ("palette_id", "result_credit_id", "gpu_credit_id")
                            if receipt[key][name])
    return row, base_bytes, worker_bytes, delta, transfer, disjoint


def verify_document(document):
    require(isinstance(document, dict) and document.keys() == {"schema", "packed_coord", "held", "phases", "retired"}
            and document["schema"] == "packed-active-worker-overlap.v1", "invalid active-worker overlap schema")
    held, phases, retired = document["held"], document["phases"], document["retired"]
    owned = validate_held(held)
    require(coord(document["packed_coord"], "packed job") != held["coord"], "CPU/GPU coordinates are not distinct")
    require(isinstance(phases, list) and len(phases) == 2, "missing both actual held-worker Finish observations")
    require(isinstance(retired, dict), "missing actual worker release/retirement receipt")
    for key, value in retired.items():
        if key not in {"coord", "completion_allocations"}:
            natural(value, "retired " + key)
    for key in ("job", "world_epoch", "capture_generation", "source_revision", "allocation_epoch"):
        require(retired[key] == held[key], "worker completion/release belongs to a different held job or epoch")
    require(coord(retired["coord"], "completed job") == held["coord"]
            and retired["release_ns"] > phases[-1]["end_ns"], "worker hold expired before both Finish phases")
    results, common_row, disjoint = [], None, set()
    for phase, outcome in zip(phases, ("allocation_deferred", "ready"), strict=True):
        row, base, worker, delta, transfer, excluded = validate_phase(phase, held, outcome, document["packed_coord"])
        if common_row:
            require(all(row[key] == common_row[key] for key in ("cache", "context", "pipeline", "world_epoch", "frame",
                    "job", "capture_generation", "readback_storage", "staging_allocator", "staging_storage"))
                    and row["ticket"] == common_row["ticket"]
                    and row["sequence"] > common_row["sequence"]
                    and row["range"]["published_id"] == common_row["range"]["published_id"],
                    "refusal/retry changed GPU cache/context/job/capture or ticket ownership")
        common_row = row
        disjoint.update(excluded)
        existing = add(base, worker, SCRATCH_BYTES)
        results.append({"outcome": outcome, "existing_cache_and_worker_backing_bytes": add(base, worker),
            "held_geometry_added_once_bytes": held["geometry_bytes"], "render_measured_differential_bytes": delta,
            "same_epoch_named_live_phase_subtotal_bytes": add(existing, held["geometry_bytes"], delta),
            "same_phase_named_requested_source_upper_bytes": add(existing, WORKER_SOURCE_UPPER, PHASE_UPPERS["rle"]),
            "range_transfer_composition": transfer})
    first, second = phases
    # Counters span the allocation epoch. Temporary inspection/outer-call
    # allocations can have retired before a measured Finish window begins.
    # Keep their attempts monotonic, while requiring the exact unchanged live
    # geometry baseline, same epoch, gate interval and no intervening refusal.
    require(first["start_attempts"] >= held["attempts"] and first["start_refusals"] == 0
            and second["begin_ns"] >= first["end_ns"]
            and second["start_attempts"] >= first["stop_attempts"]
            and second["start_refusals"] == first["stop_refusals"],
            "allocation counter decrease or interposed refusal separates the held render phases")
    require(not {identity for identity, _ in owned} & disjoint,
            "held geometry allocation is already counted by the packed baseline or credits")
    require(retired["completion_count"] == 1 and retired["completion_credit_id"]
            and retired["completion_allocations"] == held["allocations"],
            "worker release did not transfer the exact live geometry once to completion")
    expected_credit = RESULT_SHELL_BYTES + sum(a["capacity"] * a["element_bytes"] for a in held["allocations"])
    require(retired["completion_credit_bytes"] == expected_credit,
            "completion reservation differs from the independent stock result layout")
    require(retired["completion_credit_id"] not in {identity for identity, _ in owned},
            "result credit aliases its simultaneously live geometry")
    require(retired["task_bytes"] == retired["task_allocations"] == retired["in_flight"] == retired["completed"] == 0
            and retired["live_bytes"] == retired["live_blocks"] == 0,
            "worker/task or same-epoch named allocations did not retire")
    for current, baseline in (("result_bytes", "baseline_result_bytes"), ("snapshot_bytes", "baseline_snapshot_bytes"),
                              ("gpu_bytes", "baseline_gpu_bytes"), ("work_slots", "baseline_work_slots")):
        require(retired[current] == retired[baseline], "worker release changed original admission/credit baselines")
    require(held["work_slots"] == retired["baseline_work_slots"] + 1
            and held["snapshot_reservation_bytes"] == add(retired["baseline_snapshot_bytes"], held["snapshot_bytes"]),
            "held task is not the actual outstanding work/snapshot lease")
    return {"schema": "packed-active-worker-validation.v1", "status": "PASS_SCOPED_ONE_HELD_STOCK_WORKER",
        "whole_runtime_memory_complete": False, "full_S0_S6_complete": False,
        "source_is_process_cap": False, "geometry_source_upper_bytes": WORKER_SOURCE_UPPER,
        "worker_job": held["job"], "gpu_job": common_row["job"], "cache": common_row["cache"],
        "allocation_epoch": held["allocation_epoch"], "geometry_bytes": held["geometry_bytes"],
        "measurement_scope": "The two Finish windows; not the whole ProcessPendingGpuMeshes call or process peak",
        "released_outside_window_attempt_gaps": {
            "before_first_finish": first["start_attempts"] - held["attempts"],
            "between_finishes": second["start_attempts"] - first["stop_attempts"]},
        "inline_snapshot_counted_again_as_heap": False, "reservation_bytes_counted_as_heap": False,
        "historical_worker_peak_added": False, "phases": results,
        "maximum_same_epoch_named_live_subtotal_bytes": max(r["same_epoch_named_live_phase_subtotal_bytes"] for r in results),
        "maximum_named_requested_source_upper_bytes": max(r["same_phase_named_requested_source_upper_bytes"] for r in results),
        "exact_geometry_completion_and_retirement": True,
        "open": ["multiple active workers and in-algorithm high-water", "other geometries/backends/remaining baked/GLES",
                 "pipeline/context/allocator roots and C06/E11/E12 whole-process composition", "full S0-S6 matrix and S4.02"]}


def verify_file(path):
    path = Path(path).resolve()
    data = path.read_bytes()
    document = json.loads(data, object_pairs_hook=no_duplicate_keys)
    result = verify_document(document)
    require(path.read_bytes() == data, "active-worker trace changed while validating")
    return {**result, "input": {"path": path.as_posix(), "sha256": hashlib.sha256(data).hexdigest()}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = verify_file(args.input)
    except (KeyError, TypeError, ValueError, OSError) as error:
        parser.exit(1, str(error) + "\n")
    args.output.write_text(json.dumps(result, indent=2, allow_nan=False) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
