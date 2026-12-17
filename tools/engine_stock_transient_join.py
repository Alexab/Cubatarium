"""Validate the named dense stock pre-credit source boundary and packed Finish.

The accepted post-geometry oracles remain immutable. Only their actual-one-
worker Finish primitive is reused; this owner is independently admitted at the
earlier source boundary, while its quads and material hash are still live.
"""

import argparse
import hashlib
import json
from pathlib import Path

from engine_packed_active_worker import (
    EMPTY_CROSS_REQUESTED, RESULT_SHELL_BYTES, WORKER_SOURCE_UPPER,
    coord, geometry_allocations, validate_phase,
)
from engine_packed_active_cohort import disjoint_payload_intervals
from engine_packed_host_phases import (
    PHASE_UPPERS, SCRATCH_BYTES, add, allocation, natural, no_duplicate_keys,
    require, unique_allocations,
)


BOUNDARY = "stock_after_batch_reserve_before_material_move"
QUADS = 12288
MATERIAL_ID = 65000  # Authored gpu_packed_kick_fixture::kPreviousShell.
HOLD_FIELDS = set("""worker job coord world_epoch capture_generation source_revision submit_epoch
snapshot_id snapshot_bytes task_bytes task_allocations source_upper geometry_bytes cross_owner cross_bytes
cross_entries allocations catalog geometry_catalog world_geometry render_light_present result_credit_present
retry_owner third_party_task_bytes hold_ns allocation_epoch live_bytes attempts blocks work_slots
snapshot_reservation_bytes""".split())
TRANSIENT_FIELDS = set("""boundary quads material_hash cross_hash material_id material_entry result_batch_size
vertices_size indices_size""".split())
HASH_FIELDS = set("""id entries buckets node_element_bytes node_bytes bucket_element_bytes bucket_bytes bytes""".split())
CARDINALITY_FIELDS = set("""admission mesh_workers work_slot_limit_before work_slot_limit_held
work_slot_limit_refusal work_slot_limit_retry work_slot_limit_after running_stock work_slots_before
work_slots_held work_slots_after per_worker_upper""".split())
AFTER_FIELDS = set("""time_ns allocation_epoch job geometry_bytes live_bytes release_live_bytes
release_attempts attempts cross_owner cross_bytes cross_entries allocations result_credit_present
task_bytes task_allocations""".split())
RETIRED_FIELDS = set("""release_ns allocation_epoch job coord world_epoch capture_generation source_revision
completion_count completion_credit_id completion_credit_bytes completion_allocations task_bytes task_allocations
in_flight completed result_bytes snapshot_bytes gpu_bytes work_slots baseline_result_bytes
baseline_snapshot_bytes baseline_gpu_bytes baseline_work_slots live_bytes live_blocks""".split())


def numbers(value, excluded=()):
    for key, amount in value.items():
        if key not in excluded:
            natural(amount, key)


def hash_backing(value, entries, node_width, label):
    require(isinstance(value, dict) and value.keys() == HASH_FIELDS, f"missing exact {label} hash children")
    numbers(value)
    # Pinned Release MSVC: list sentinel plus one node per entry; eight
    # initial buckets, each containing two pointers. Typed parents identify
    # ownership. This receipt does not expose private individual node IDs.
    require(value["id"] > 0 and value["entries"] == entries and value["buckets"] == 8
            and value["node_element_bytes"] == node_width
            and value["node_bytes"] == (entries + 1) * node_width
            and value["bucket_element_bytes"] == 16 and value["bucket_bytes"] == 8 * 16
            and value["bytes"] == add(value["node_bytes"], value["bucket_bytes"]),
            f"{label} hash omitted or duplicated live sentinel/node/bucket backing")
    return entries + 2


def validate_source_owner(held, transient):
    require(isinstance(held, dict) and held.keys() == HOLD_FIELDS, "missing exact current dense held owner")
    numbers(held, {"coord", "allocations", "render_light_present", "result_credit_present"})
    for key in ("worker", "job", "world_epoch", "capture_generation", "snapshot_id", "snapshot_bytes",
                "task_bytes", "cross_owner", "catalog", "geometry_catalog", "world_geometry", "retry_owner",
                "hold_ns", "allocation_epoch", "live_bytes", "attempts", "blocks", "work_slots"):
        natural(held[key], key, positive=True)
    coord(held["coord"], "dense worker")
    require(held["source_upper"] == WORKER_SOURCE_UPPER and held["task_allocations"] == 1
            and held["third_party_task_bytes"] == 0 and held["task_bytes"] >= held["snapshot_bytes"],
            "dense owner lacks its one existing PMR task and inline capture")
    require(held["catalog"] == held["geometry_catalog"]
            and held["render_light_present"] is False and held["result_credit_present"] is False,
            "dense owner is not the pinned-catalog stock pre-credit path")
    require(isinstance(transient, dict) and transient.keys() == TRANSIENT_FIELDS
            and transient["boundary"] == BOUNDARY, "post-geometry substitute or wrong in-algorithm boundary")
    numbers(transient, {"boundary", "quads", "material_hash", "cross_hash"})
    require(transient["material_id"] == MATERIAL_ID and transient["material_entry"] > 0
            and transient["result_batch_size"] == 0
            and transient["vertices_size"] == 4 * QUADS and transient["indices_size"] == 6 * QUADS,
            "authored checkerboard material streams are missing or already moved")
    quads = transient["quads"]
    require(isinstance(quads, dict) and quads.keys() == {"id", "size", "capacity", "element_bytes", "bytes"},
            "missing exact live quad vector")
    numbers(quads)
    require(quads["size"] == QUADS and quads["element_bytes"] == 36 and quads["capacity"] >= QUADS,
            "authored checkerboard does not have its independent 12288 live quads")
    quad_allocation = allocation(quads["id"], quads["capacity"], 36, quads["bytes"], "live quads")
    map_blocks = hash_backing(transient["material_hash"], 1, 96, "material")
    cross_blocks = hash_backing(transient["cross_hash"], 0, 48, "cross")
    require(transient["cross_hash"]["id"] == held["cross_owner"]
            and transient["cross_hash"]["bytes"] == held["cross_bytes"] == EMPTY_CROSS_REQUESTED
            and held["cross_entries"] == 0, "cross hash is not the one existing retained-shaped alias")
    owned, vectors = geometry_allocations(held["allocations"])
    batches, vertices, indices = held["allocations"]
    require(batches["capacity"] == 1 and vertices["capacity"] >= 4 * QUADS and indices["capacity"] >= 6 * QUADS,
            "result reserve/material vector capacities do not represent the authored boundary")
    require(held["geometry_bytes"] == add(vectors, held["cross_bytes"]),
            "retained-shaped vector/cross union omitted or duplicated a child")
    transient_bytes = add(quads["bytes"], transient["material_hash"]["bytes"])
    require(held["live_bytes"] == add(held["geometry_bytes"], transient_bytes) <= WORKER_SOURCE_UPPER
            and held["blocks"] == len(owned) + 1 + map_blocks + cross_blocks
            and held["attempts"] >= held["blocks"],
            "current epoch is not the exact simultaneous dense source owner union")
    all_vectors = owned + [quad_allocation]
    unique_allocations(all_vectors)
    aliases = {held[k] for k in ("worker", "snapshot_id", "cross_owner", "catalog", "world_geometry", "retry_owner")}
    material_parent = transient["material_hash"]["id"]
    require(material_parent not in aliases and transient["material_entry"] not in aliases | {material_parent}
            and not {identity for identity, _ in all_vectors} & (aliases | {material_parent, transient["material_entry"]}),
            "dense vectors/hash parents alias an existing task/shared/other source owner")
    intervals = [(a["id"], add(a["id"], a["capacity"] * a["element_bytes"]))
                 for a in held["allocations"] + [quads]]
    intervals.append((held["snapshot_id"], add(held["snapshot_id"], held["snapshot_bytes"])))
    disjoint_payload_intervals(intervals, "dense vector payloads overlap each other or their inline task capture")
    parent_points = (aliases - {held["snapshot_id"]}) | {material_parent, transient["material_entry"]}
    require(not any(start <= parent < stop for parent in parent_points for start, stop in intervals),
            "typed material/shared/task owner falls inside an unrelated source vector/capture payload")
    return all_vectors, transient_bytes


def validate_cardinality(card, held, retired):
    require(isinstance(card, dict) and card.keys() == CARDINALITY_FIELDS, "missing stable actual single-builder cardinality")
    numbers(card)
    require(card["admission"] > 0 and card["mesh_workers"] > 0 and card["running_stock"] == 1
            and card["per_worker_upper"] == WORKER_SOURCE_UPPER, "invalid actual worker/admission source profile")
    limits = [card[k] for k in CARDINALITY_FIELDS if k.startswith("work_slot_limit_")]
    require(len(set(limits)) == 1 and limits[0] > 0, "work-slot policy changed across the compatible source/Finish epochs")
    require(card["work_slots_held"] == held["work_slots"] == card["work_slots_before"] + 1
            and card["work_slots_after"] == card["work_slots_before"] == retired["baseline_work_slots"]
            and card["work_slots_held"] <= limits[0], "actual dense stock task lacks exactly one shared admission lease")
    return min(card["mesh_workers"], limits[0]), min(card["mesh_workers"], limits[0], card["work_slots_held"])


def verify_document(document):
    require(isinstance(document, dict) and document.keys() == {"schema", "packed_coord", "held", "transient",
            "cardinality", "phases", "after_move", "retired"} and document["schema"] == "packed-stock-transient.v1",
            "invalid named dense transient join schema")
    held, transient, phases, moved, retired = (document[k] for k in ("held", "transient", "phases", "after_move", "retired"))
    owned, transient_bytes = validate_source_owner(held, transient)
    require(coord(document["packed_coord"], "packed job") != held["coord"], "CPU/GPU coordinates are not distinct")
    require(isinstance(phases, list) and len(phases) == 2, "missing both actual dense Finish windows")
    require(isinstance(retired, dict) and retired.keys() == RETIRED_FIELDS, "missing exact dense retirement")
    numbers(retired, {"coord", "completion_allocations"})
    for key in ("job", "world_epoch", "capture_generation", "source_revision", "allocation_epoch"):
        require(retired[key] == held[key], "dense completion/release changed the held job/capture/epoch")
    require(coord(retired["coord"], "completion") == held["coord"] and retired["release_ns"] > phases[-1]["end_ns"],
            "dense source hold expired before both Finish windows")
    nmax, current_bound = validate_cardinality(document["cardinality"], held, retired)
    previous, excluded, results = None, set(), []
    for phase, outcome, expected_delta in zip(phases, ("allocation_deferred", "ready"), (0, 1920), strict=True):
        require(isinstance(phase, dict) and phase.keys() == set("""begin_ns end_ns allocation_epoch start_live
                stop_live peak_live start_attempts stop_attempts start_refusals stop_refusals receipt""".split()),
                "missing exact current dense Finish allocation census")
        # Uses the real one-in-flight row and true current transient live
        # baseline. It does not invoke the post-geometry held admission.
        row, base, worker, delta, transfer, aliases = validate_phase(phase, held, outcome, document["packed_coord"])
        require(delta == expected_delta, "selected ordinary Finish changed its independent 0/1920 differential")
        if previous:
            require(all(row[k] == previous[k] for k in ("cache", "context", "pipeline", "world_epoch", "frame", "job",
                    "capture_generation", "readback_storage", "staging_allocator", "staging_storage"))
                    and row["ticket"] == previous["ticket"] and row["sequence"] > previous["sequence"]
                    and row["range"]["published_id"] == previous["range"]["published_id"],
                    "refusal/retry changed current cache/context/job or exact ticket ownership")
        previous = row; excluded.update(aliases)
        existing = add(base, worker, SCRATCH_BYTES)
        results.append({"outcome": outcome, "existing_named_cache_worker_scratch_bytes": existing,
            "live_dense_source_owner_bytes_added_once": held["live_bytes"], "render_differential_bytes": delta,
            "same_epoch_named_live_subtotal_bytes": add(existing, held["live_bytes"], delta),
            "single_running_stock_source_alternative_bytes": add(existing, WORKER_SOURCE_UPPER, PHASE_UPPERS["rle"]),
            "stable_single_builder_parametric_source_alternative_bytes": add(existing, nmax * WORKER_SOURCE_UPPER, PHASE_UPPERS["rle"]),
            "range_transfer_composition": transfer})
    first, second = phases
    require(first["start_attempts"] >= held["attempts"] and first["start_refusals"] == 0
            and second["begin_ns"] >= first["end_ns"]
            and second["start_attempts"] >= first["stop_attempts"]
            and second["start_refusals"] == first["stop_refusals"],
            "allocation counter reset or an outside-window refusal intervened")
    require(not ({identity for identity, _ in owned} | {transient["material_hash"]["id"], transient["material_entry"], held["cross_owner"]}) & excluded,
            "dense geometry/source owner already occurs in packed baseline/credit ownership")
    require(isinstance(moved, dict) and moved.keys() == AFTER_FIELDS, "missing exact after-move/pre-credit census")
    numbers(moved, {"allocations", "result_credit_present"})
    retained_range = second["receipt"]["range"]["bytes"]
    require(moved["allocation_epoch"] == held["allocation_epoch"] and moved["job"] == held["job"]
            and moved["time_ns"] > retired["release_ns"]
            and moved["release_attempts"] >= second["stop_attempts"] and moved["attempts"] >= moved["release_attempts"],
            "after-move observation changed current owner/epoch or preceded its release")
    require(moved["allocations"] == held["allocations"]
            and all(moved[k] == held[k] for k in ("geometry_bytes", "cross_owner", "cross_bytes", "cross_entries", "task_bytes", "task_allocations"))
            and moved["result_credit_present"] is False,
            "real material-to-result move copied/changed retained vectors, cross, task or acquired credit early")
    require(moved["release_live_bytes"] == add(held["live_bytes"], retained_range)
            and moved["live_bytes"] == add(held["geometry_bytes"], retained_range)
            and moved["release_live_bytes"] - moved["live_bytes"] == transient_bytes,
            "quads/material hash did not retire exactly around the known retained range")
    require(retired["completion_count"] == 1 and retired["completion_allocations"] == held["allocations"],
            "completion did not preserve the exact moved allocation identities")
    credit = RESULT_SHELL_BYTES + sum(a["capacity"] * a["element_bytes"] for a in held["allocations"])
    require(retired["completion_credit_id"] > 0 and retired["completion_credit_bytes"] == credit
            and retired["completion_credit_id"] not in {identity for identity, _ in owned},
            "dense completion credit differs from independent stock layout or aliases live geometry")
    require(retired["task_bytes"] == retired["task_allocations"] == retired["in_flight"] == retired["completed"]
            == retired["live_bytes"] == retired["live_blocks"] == 0, "dense task/cache/result/allocation owners did not retire")
    for name in ("result_bytes", "snapshot_bytes", "gpu_bytes", "work_slots"):
        require(retired[name] == retired["baseline_" + name], "dense original admission/reservation baseline was not restored")
    require(held["snapshot_reservation_bytes"] == add(retired["baseline_snapshot_bytes"], held["snapshot_bytes"]),
            "inline capture does not have its one current snapshot reservation")
    return {"schema": "stock-transient-join-validation.v1", "status": "PASS_SCOPED_NAMED_DENSE_STOCK_TRANSIENT_JOIN",
        "boundary": BOUNDARY, "worker_job": held["job"], "gpu_job": previous["job"], "cache": previous["cache"],
        "allocation_epoch": held["allocation_epoch"], "held_live_source_bytes": held["live_bytes"],
        "retained_shaped_bytes": held["geometry_bytes"], "quads_and_material_hash_bytes": transient_bytes,
        "cross_hash_counted_again": False, "inline_capture_counted_again": False, "source_replaces_measured_terms": True,
        "per_running_stock_source_upper_bytes": WORKER_SOURCE_UPPER,
        "parametric_single_builder": {"actual_mesh_workers": document["cardinality"]["mesh_workers"],
            "stable_shared_work_slot_limit": document["cardinality"]["work_slot_limit_held"],
            "maximum_running_stock_source_cardinality": nmax, "compatible_current_work_slot_integer_upper": current_bound,
            "measured_running_stock_jobs": 1, "shared_roots_multiplied": False, "cross_world_caps_added": False},
        "released_outside_window_attempt_gaps": {"before_first_finish": first["start_attempts"] - held["attempts"],
            "between_finishes": second["start_attempts"] - first["stop_attempts"]},
        "phases": results, "exact_move_handoff_and_retirement": True,
        "maximum_named_live_subtotal_bytes": max(p["same_epoch_named_live_subtotal_bytes"] for p in results),
        "maximum_single_stock_source_alternative_bytes": max(p["single_running_stock_source_alternative_bytes"] for p in results),
        "historical_4815312_peak_added": False, "unknown_full_algorithm_maximum_claimed": False,
        "individual_private_hash_node_addresses_observed": False, "source_is_process_cap": False,
        "whole_runtime_memory_complete": False, "full_S0_S6_complete": False,
        "measurement_scope": "One named in-algorithm coexistence boundary through two exact Finish windows; hash requested backing uses typed parent ownership and independent pinned node/bucket formula.",
        "open": ["full algorithm maximum/STL old-new replacement instant", "other geometries/backends/arbitrary worlds",
                 "shared pointee/C06/E11/E12 and process composition", "original native/performance/visual/full S0-S6 matrices and S4.02"]}


def verify_file(path):
    path = Path(path).resolve(); raw = path.read_bytes()
    result = verify_document(json.loads(raw, object_pairs_hook=no_duplicate_keys))
    require(path.read_bytes() == raw, "dense witness changed during strict validation")
    return {**result, "input": {"path": path.as_posix(), "sha256": hashlib.sha256(raw).hexdigest()}}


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
