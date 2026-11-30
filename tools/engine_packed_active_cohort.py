"""Validate two actual held stock owners across the same ordinary Finish windows.

The original idle and one-worker validators stay immutable. This profile reads
the real two-in-flight census; no synthetic idle/single-worker row is created.
"""

import argparse
import hashlib
import json
from pathlib import Path

from engine_packed_active_worker import (
    EMPTY_CROSS_REQUESTED, RESULT_SHELL_BYTES, WORKER_SOURCE_UPPER,
    coord, geometry_allocations,
)
from engine_packed_host_phases import (
    BASELINE_TERMS, PHASE_UPPERS, SCRATCH_BYTES, TEMPORARY_FIELDS, TICKET_FIELDS,
    TOP_FIELDS, WORKER_FIELDS, add, allocation, natural, no_duplicate_keys, require,
    unique_allocations, verify_range_transfer,
)


COHORT_SIZE = 2
COHORT_SOURCE_UPPER = COHORT_SIZE * WORKER_SOURCE_UPPER
HOLD_FIELDS = set("""owner_thread worker job coord world_epoch capture_generation source_revision
submit_epoch snapshot_id snapshot_bytes task_bytes task_allocations source_upper geometry_bytes
cross_owner cross_bytes cross_entries allocations catalog geometry_catalog world_geometry
render_light_present result_credit_present retry_owner hold_ns allocation_epoch""".split())
SETTLED_FIELDS = set("""time_ns allocation_epoch live_bytes attempts blocks task_bytes task_allocations
third_party_task_bytes third_party_task_allocations work_slots snapshot_reservation_bytes
result_reservation_bytes gpu_reservation_bytes pre_cohort_work_slots pre_cohort_snapshot_bytes
pre_cohort_result_bytes pre_cohort_gpu_bytes shared_catalog shared_world_geometry render_thread""".split())
HANDOFF_FIELDS = set("""job coord world_epoch capture_generation source_revision completion_credit_id
completion_credit_bytes completion_allocations""".split())
RETIRED_FIELDS = set("""release_ns allocation_epoch completion_count completed_before_drain handoffs
task_bytes task_allocations in_flight completed result_bytes snapshot_bytes gpu_bytes work_slots
baseline_result_bytes baseline_snapshot_bytes baseline_gpu_bytes baseline_work_slots live_bytes live_blocks""".split())


def numeric_fields(values, excluded=()):
    for key, value in values.items():
        if key not in excluded:
            natural(value, key)


def actual_thread(value, label):
    natural(value, label, positive=True)
    require(value < (1 << 32), f"{label} is not an actual Windows OS thread ID")


def validate_hold(held):
    require(isinstance(held, dict) and held.keys() == HOLD_FIELDS, "missing exact current owner-thread hold")
    numeric_fields(held, {"coord", "allocations", "render_light_present", "result_credit_present"})
    for key in ("worker", "job", "world_epoch", "capture_generation", "snapshot_id", "snapshot_bytes",
                "task_bytes", "cross_owner", "catalog", "geometry_catalog", "world_geometry",
                "retry_owner", "hold_ns", "allocation_epoch"):
        natural(held[key], key, positive=True)
    actual_thread(held["owner_thread"], "held owner thread")
    coord(held["coord"], "held worker")
    require(held["source_upper"] == WORKER_SOURCE_UPPER and held["task_allocations"] == 1
            and held["task_bytes"] >= held["snapshot_bytes"],
            "owner lacks its source-sized task increment and inline snapshot")
    require(held["catalog"] == held["geometry_catalog"] and held["render_light_present"] is False
            and held["result_credit_present"] is False, "owner is not the pinned post-geometry/pre-credit profile")
    owned, vectors = geometry_allocations(held["allocations"])
    require(held["cross_entries"] == 0 and held["cross_bytes"] == EMPTY_CROSS_REQUESTED
            and held["geometry_bytes"] == add(vectors, held["cross_bytes"])
            and 0 < held["geometry_bytes"] <= WORKER_SOURCE_UPPER,
            "held owner has zero, omitted, duplicated, or unsupported geometry")
    return owned


def disjoint_payload_intervals(intervals, label):
    ordered = sorted(intervals)
    require(all(first[1] <= second[0] for first, second in zip(ordered, ordered[1:])), label)


def validate_settled(holds, settled, packed_coord):
    require(isinstance(holds, list) and len(holds) == COHORT_SIZE, "missing the exact two held owners")
    owned = [pair for held in holds for pair in validate_hold(held)]
    unique_allocations(owned)
    require(isinstance(settled, dict) and settled.keys() == SETTLED_FIELDS, "missing both-held settled census")
    numeric_fields(settled)
    for key in ("time_ns", "allocation_epoch", "live_bytes", "attempts", "blocks", "task_bytes",
                "shared_catalog", "shared_world_geometry"):
        natural(settled[key], key, positive=True)
    actual_thread(settled["render_thread"], "render thread")
    for key in ("owner_thread", "job", "snapshot_id", "retry_owner", "cross_owner"):
        require(len({held[key] for held in holds}) == COHORT_SIZE, f"duplicate held {key} identity")
    require(settled["render_thread"] not in {h["owner_thread"] for h in holds},
            "CPU owner aliases the actual render thread")
    require(len({tuple(h["coord"]) for h in holds}) == COHORT_SIZE
            and tuple(coord(packed_coord, "packed")) not in {tuple(h["coord"]) for h in holds},
            "CPU/GPU cohort coordinates are not distinct")
    require(len({h["worker"] for h in holds}) == len({h["world_epoch"] for h in holds}) == 1,
            "held jobs are not in the same builder/world")
    require(all(h["allocation_epoch"] == settled["allocation_epoch"] and h["hold_ns"] <= settled["time_ns"]
                for h in holds), "missing, expired, or different owner hold/allocation epoch")
    require(all(h["catalog"] == settled["shared_catalog"] and h["world_geometry"] == settled["shared_world_geometry"]
                for h in holds) and settled["shared_catalog"] != settled["shared_world_geometry"],
            "shared catalog/world aliases do not identify their two distinct common roots")
    geometry = add(*(h["geometry_bytes"] for h in holds))
    require(settled["live_bytes"] == geometry and settled["blocks"] == len(owned) + 2 * COHORT_SIZE
            and settled["attempts"] >= settled["blocks"], "settled epoch does not equal the live geometry union")
    require(settled["third_party_task_bytes"] == settled["third_party_task_allocations"] == 0
            and settled["task_bytes"] == add(*(h["task_bytes"] for h in holds))
            and settled["task_allocations"] == sum(h["task_allocations"] for h in holds) == COHORT_SIZE,
            "PMR task root is missing, duplicated, or mixed with another task owner")
    require(settled["work_slots"] == settled["pre_cohort_work_slots"] + COHORT_SIZE
            and settled["snapshot_reservation_bytes"] == add(settled["pre_cohort_snapshot_bytes"],
                                                            *(h["snapshot_bytes"] for h in holds))
            and settled["result_reservation_bytes"] == settled["pre_cohort_result_bytes"]
            and settled["gpu_reservation_bytes"] == settled["pre_cohort_gpu_bytes"],
            "held pre-credit tasks do not match the original admission/reservation owners")
    aliases = {h[k] for h in holds for k in ("worker", "snapshot_id", "cross_owner", "catalog",
                                            "geometry_catalog", "world_geometry", "retry_owner")}
    require(not {identity for identity, _ in owned} & aliases, "geometry aliases a task/capture/shared owner")
    snapshots = [(h["snapshot_id"], add(h["snapshot_id"], h["snapshot_bytes"])) for h in holds]
    disjoint_payload_intervals(snapshots, "two inline snapshots overlap the same task storage")
    buffers = [(a["id"], add(a["id"], a["capacity"] * a["element_bytes"]))
               for h in holds for a in h["allocations"]]
    disjoint_payload_intervals(buffers + snapshots, "geometry overlaps another geometry or inline capture payload")
    return owned, geometry


def validate_phase(phase, holds, settled, outcome):
    require(isinstance(phase, dict), "missing actual cohort Finish window")
    numeric_fields(phase, {"receipt"})
    require(settled["time_ns"] <= phase["begin_ns"] <= phase["end_ns"]
            and phase["allocation_epoch"] == settled["allocation_epoch"],
            "Finish precedes both holds or uses another allocation epoch")
    require(phase["start_live"] == settled["live_bytes"]
            and phase["peak_live"] >= max(phase["start_live"], phase["stop_live"])
            and phase["stop_attempts"] >= phase["start_attempts"]
            and phase["stop_refusals"] >= phase["start_refusals"],
            "Finish live/differential census lost the exact settled geometry union")
    row = phase["receipt"]
    require(isinstance(row, dict) and row.keys() == TOP_FIELDS and row["schema"] == "packed-host-phase.v1"
            and row["operation"] == "rle" and row["outcome"] == outcome,
            "cohort requires the existing ordinary refused/ready Finish protocol")
    for key in ("pipeline", "cache", "context", "world_epoch", "job", "capture_generation", "readback_storage",
                "staging_allocator", "staging_storage", "sequence"):
        natural(row[key], key, positive=True)
    for key in ("frame", "scratch_bytes", "leases_before", "leases_after"):
        natural(row[key], key)
    require(row["world_epoch"] == holds[0]["world_epoch"] and row["job"] not in {h["job"] for h in holds},
            "GPU and held CPU jobs do not have distinct identities in the same world")
    # Policy generations can be equal across all three captures. Coordinates,
    # actual job/source identities and owner epochs carry their scoped joins.
    require(row["scratch_bytes"] == SCRATCH_BYTES and row["leases_before"] == 1
            and row["leases_after"] == (1 if outcome == "allocation_deferred" else 0),
            "cohort changed the packed scratch or its one existing readback lease")
    base, worker = row["baseline"], row["worker"]
    require(isinstance(base, dict) and base.keys() == BASELINE_TERMS
            and isinstance(worker, dict) and worker.keys() == WORKER_FIELDS, "missing existing cache/worker owners")
    numeric_fields(base); numeric_fields(worker)
    require(worker["id"] == holds[0]["worker"] and worker["in_flight"] == COHORT_SIZE
            and worker["completed"] == worker["ready"] == 0
            and worker["task_bytes"] == settled["task_bytes"],
            "actual two-worker PMR census is missing, falsely single/idle, or completed")
    local = row["local_packet"]
    require(local["present"] is False and local["in_baseline"] is False
            and all(local[k] == 0 for k in ("bytes", "cross_owner", "cross_bytes", "result_credit", "gpu_credit", "credit_bytes")),
            "ordinary cohort Finish acquired an unrelated local Kick owner")
    ticket, palettes = row["ticket"], row["palettes"]
    require(isinstance(ticket, dict) and ticket.keys() == TICKET_FIELDS
            and isinstance(palettes, list) and len(palettes) == 1, "missing exact GPU ticket/palette")
    numeric_fields(ticket)
    palette = palettes[0]
    for key in ("id", "capacity", "bytes", "element_bytes", "index", "generation", "seed_staging_index", "seed_staging_generation"):
        natural(palette[key], key)
    allocation(ticket["palette_id"], ticket["palette_capacity"], 2, ticket["palette_bytes"], "GPU palette")
    require(ticket["palette_capacity"] == palette["capacity"] == 1024
            and ticket["palette_bytes"] == palette["bytes"] == 2048 and palette["element_bytes"] == 2
            and ticket["palette_id"] == palette["id"] and palette["in_baseline"] is True
            and palette["baseline_term"] == "gpu_pending" and base["gpu_pending"] >= palette["bytes"]
            and ticket["readback_index"] == palette["index"] < 8
            and ticket["readback_generation"] == palette["generation"] > 0
            and ticket["staging_index"] == palette["seed_staging_index"]
            and ticket["staging_generation"] == palette["seed_staging_generation"] > 0,
            "GPU palette/staging/readback owner changed or was double charged")
    temporary = row["temporary"]
    require(isinstance(temporary, dict) and temporary.keys() == TEMPORARY_FIELDS,
            "missing exclusive ordinary Finish temporary")
    numeric_fields(temporary, {"measured"})
    delta = phase["peak_live"] - phase["start_live"]
    require(temporary["measured"] is True and temporary["upper"] == PHASE_UPPERS["rle"]
            and temporary["observed_peak"] == delta <= PHASE_UPPERS["rle"]
            and temporary["refusals"] == phase["stop_refusals"] - phase["start_refusals"]
            == (1 if outcome == "allocation_deferred" else 0),
            "Finish differential is not measured in the same live cohort epoch")
    ranges = row["range"]
    numeric_fields(ranges, {"in_baseline", "delivery_baseline_term", "transfer"})
    require(ranges["element_bytes"] == 16 and ranges["in_baseline"] is False
            and 0 < ranges["published_bytes"] <= base["published"] and ranges["published_id"] > 0,
            "published/new range owner backing is missing or duplicated")
    allocation(ranges["id"], ranges["capacity"], 16, ranges["bytes"], "GPU range")
    transfer = None
    excluded = {ticket["palette_id"], ranges["published_id"], ranges["id"]} - {0}
    if outcome == "allocation_deferred":
        require(ranges["id"] == ranges["bytes"] == ranges["capacity"] == ranges["delivery_id"] == 0
                and ranges["transfer"] is None and phase["stop_live"] == settled["live_bytes"]
                and delta == 0 and temporary["max_request"] == 512
                and phase["stop_attempts"] - phase["start_attempts"] == 1,
                "first allocation refusal did not preserve both live owners")
    else:
        require(ranges["id"] and ranges["bytes"] <= 44247
                and ranges["delivery_id"] == ranges["id"] and ranges["delivery_bytes"] == ranges["bytes"]
                and ranges["delivery_palette_id"] == ticket["palette_id"] and ranges["delivery_palette_bytes"] == ticket["palette_bytes"]
                and phase["stop_live"] == add(settled["live_bytes"], ranges["bytes"])
                and phase["stop_attempts"] > phase["start_attempts"] and delta >= ranges["bytes"],
                "ready Finish changed the live cohort or exact retained range")
        transfer = verify_range_transfer(row)
        excluded.add(ranges["transfer"]["delivery_owner"])
        for name in ("pending_before", "delivery_before", "delivery_after"):
            excluded.update(ranges["transfer"][name][k] for k in ("palette_id", "result_credit_id", "gpu_credit_id")
                            if ranges["transfer"][name][k])
    base_bytes = add(*base.values())
    worker_bytes = add(*(worker[k] for k in WORKER_FIELDS - {"id", "in_flight", "completed"}))
    return row, add(base_bytes, worker_bytes), delta, transfer, excluded


def verify_document(document):
    require(isinstance(document, dict) and document.keys() == {"schema", "packed_coord", "holds", "settled", "phases", "retired"}
            and document["schema"] == "packed-active-cohort.v1", "invalid two-held-worker cohort schema")
    holds, settled, phases, retired = (document[k] for k in ("holds", "settled", "phases", "retired"))
    owned, geometry = validate_settled(holds, settled, document["packed_coord"])
    require(isinstance(phases, list) and len(phases) == 2, "missing both actual cohort Finish windows")
    require(isinstance(retired, dict) and retired.keys() == RETIRED_FIELDS, "missing exact cohort retirement")
    numeric_fields(retired, {"handoffs"})
    require(retired["allocation_epoch"] == settled["allocation_epoch"] and retired["release_ns"] > phases[-1]["end_ns"],
            "cohort hold expired or changed epoch before both Finish windows")
    results, previous, excluded = [], None, set()
    for phase, outcome in zip(phases, ("allocation_deferred", "ready"), strict=True):
        row, existing, delta, transfer, aliases = validate_phase(phase, holds, settled, outcome)
        if previous:
            require(all(row[k] == previous[k] for k in ("cache", "context", "pipeline", "world_epoch", "frame", "job",
                    "capture_generation", "readback_storage", "staging_allocator", "staging_storage"))
                    and row["ticket"] == previous["ticket"] and row["sequence"] > previous["sequence"]
                    and row["range"]["published_id"] == previous["range"]["published_id"],
                    "GPU refusal/retry changed cache/context/job or exact ticket owner")
        previous = row; excluded.update(aliases)
        baseline = add(existing, SCRATCH_BYTES)
        results.append({"outcome": outcome, "existing_cache_and_worker_backing_bytes": existing,
            "cohort_geometry_added_once_bytes": geometry, "render_measured_differential_bytes": delta,
            "same_epoch_named_live_subtotal_bytes": add(baseline, geometry, delta),
            "same_phase_named_requested_source_upper_bytes": add(baseline, COHORT_SOURCE_UPPER, PHASE_UPPERS["rle"]),
            "range_transfer_composition": transfer})
    first, second = phases
    require(first["start_attempts"] >= settled["attempts"] and first["start_refusals"] == 0
            and second["begin_ns"] >= first["end_ns"]
            and second["start_attempts"] >= first["stop_attempts"]
            and second["start_refusals"] == first["stop_refusals"],
            "cohort allocation counter decreased or an outside-window refusal intervened")
    require(not {identity for identity, _ in owned} & excluded,
            "cohort geometry is already charged by a packed baseline/credit owner")
    handoffs = retired["handoffs"]
    require(retired["completion_count"] == retired["completed_before_drain"] == COHORT_SIZE
            and isinstance(handoffs, list) and len(handoffs) == COHORT_SIZE,
            "both actual completed CPU owners are not present before handoff")
    held_by_job = {h["job"]: h for h in holds}; seen_jobs, credits = set(), []
    for handoff in handoffs:
        require(isinstance(handoff, dict) and handoff.keys() == HANDOFF_FIELDS, "missing exact CPU completion handoff")
        numeric_fields(handoff, {"coord", "completion_allocations"})
        job = handoff["job"]
        require(job in held_by_job and job not in seen_jobs, "duplicate or unrelated completed CPU job")
        seen_jobs.add(job); held = held_by_job[job]
        require(coord(handoff["coord"], "completion") == held["coord"]
                and all(handoff[k] == held[k] for k in ("world_epoch", "capture_generation", "source_revision"))
                and handoff["completion_allocations"] == held["allocations"],
                "completion changed the exact held job/capture or geometry allocations")
        expected_credit = RESULT_SHELL_BYTES + sum(a["capacity"] * a["element_bytes"] for a in held["allocations"])
        require(handoff["completion_credit_id"] > 0 and handoff["completion_credit_bytes"] == expected_credit,
                "completion reservation differs from the independent stock result layout")
        credits.append((handoff["completion_credit_id"], 24))
    unique_allocations(credits + owned)
    require(retired["task_bytes"] == retired["task_allocations"] == retired["in_flight"] == retired["completed"]
            == retired["live_bytes"] == retired["live_blocks"] == 0, "cohort tasks or same-epoch geometry did not retire")
    for name in ("result_bytes", "snapshot_bytes", "gpu_bytes", "work_slots"):
        require(retired[name] == retired["baseline_" + name], "original cohort admission/reservation baseline was not restored")
    return {"schema": "packed-active-cohort-validation.v1", "status": "PASS_SCOPED_TWO_HELD_STOCK_WORKERS",
        "whole_runtime_memory_complete": False, "full_S0_S6_complete": False, "source_is_process_cap": False,
        "cohort_size": COHORT_SIZE, "worker_jobs": sorted(held_by_job), "owning_os_threads": [h["owner_thread"] for h in holds],
        "render_os_thread": settled["render_thread"], "builder": holds[0]["worker"], "cache": previous["cache"],
        "allocation_epoch": settled["allocation_epoch"], "geometry_union_bytes": geometry,
        "cohort_geometry_source_upper_bytes": COHORT_SOURCE_UPPER,
        "task_root_counted_once_bytes": settled["task_bytes"], "inline_snapshots_counted_again": False,
        "shared_alias_union": {"catalog": settled["shared_catalog"], "world_geometry": settled["shared_world_geometry"]},
        "shared_pointee_backing_added_bytes": 0, "shared_pointee_composition_complete": False,
        "measurement_scope": "Both held owners during two Finish windows; not whole ProcessPendingGpuMeshes/process high-water",
        "released_outside_window_attempt_gaps": {"before_first_finish": first["start_attempts"] - settled["attempts"],
                                                "between_finishes": second["start_attempts"] - first["stop_attempts"]},
        "historical_worker_peak_added": False, "phases": results,
        "maximum_same_epoch_named_live_subtotal_bytes": max(p["same_epoch_named_live_subtotal_bytes"] for p in results),
        "maximum_named_requested_source_upper_bytes": max(p["same_phase_named_requested_source_upper_bytes"] for p in results),
        "exact_both_completion_and_retirement": True,
        "open": ["in-algorithm worker temporary high-water", "other geometry/backends/GLES/baked and arbitrary multiplicity",
                 "context/allocator/shared-root C06/E11/E12 process composition", "full S0-S6 matrix and S4.02"]}


def verify_file(path):
    path = Path(path).resolve(); data = path.read_bytes()
    result = verify_document(json.loads(data, object_pairs_hook=no_duplicate_keys))
    require(path.read_bytes() == data, "cohort witness changed while validating")
    return {**result, "input": {"path": path.as_posix(), "sha256": hashlib.sha256(data).hexdigest()}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path); parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = verify_file(args.input)
    except (KeyError, TypeError, ValueError, OSError) as error:
        parser.exit(1, str(error) + "\n")
    args.output.write_text(json.dumps(result, indent=2, allow_nan=False) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
