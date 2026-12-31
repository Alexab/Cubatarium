"""Validate named packed-host heap terms at compatible pipeline phase boundaries.

This is a per-pipeline source/requested-backing composition. It is neither a
process-memory cap nor a replacement for the retained-memory baseline replay.
"""

import argparse
import hashlib
import json
from pathlib import Path


SIZE_MAX = (1 << 64) - 1
SCRATCH_BYTES = 72483
PALETTE_BYTES = 2048
LEASE_LIMIT = 8
PHASE_UPPERS = {"kick": 272462, "rle": 73758, "histogram": 32830}
RANGE_RETAINED_UPPERS = {"rle": 44247, "histogram": 19687}
BASELINE_TERMS = {
    "published", "awaiting", "returned", "synchronous_delivery",
    "packed_delivery", "gpu_pending", "capture_cache",
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def natural(value, label, *, positive=False):
    require(type(value) is int and int(positive) <= value <= SIZE_MAX,
            f"invalid unsigned {label}")
    return value


def add(*values):
    result = sum(values)
    require(0 <= result <= SIZE_MAX, "requested-byte composition overflows native size")
    return result


def vector_requested(capacity, element_bytes):
    """Pinned Release MSVC x64 vector request, including its large-block padding."""
    natural(capacity, "vector capacity")
    natural(element_bytes, "element width", positive=True)
    payload = capacity * element_bytes
    return add(payload, 39 if payload >= 4096 else 0)


def named_phase_upper(operation, outcome, leases_before):
    natural(leases_before, "leases before")
    require(leases_before <= LEASE_LIMIT, "more than eight readback leases")
    require(operation in PHASE_UPPERS, "unknown packed operation")
    require(outcome in {"ready", "ring_full", "allocation_deferred"}, "unknown packed outcome")
    if outcome == "ring_full":
        require(operation == "kick" and leases_before == LEASE_LIMIT,
                "ring-full denial is not a full-ring Kick")
        additional = 0
    else:
        require(leases_before < LEASE_LIMIT if operation == "kick" else leases_before > 0,
                "selected operation has no admissible lease state")
        additional = PHASE_UPPERS[operation]
    return add(SCRATCH_BYTES, leases_before * PALETTE_BYTES, additional)


def allocation(identity, capacity, element_bytes, requested, label):
    natural(identity, f"{label} address")
    natural(requested, f"{label} requested bytes")
    require(requested == vector_requested(capacity, element_bytes)
            and bool(identity) == bool(capacity),
            f"{label} capacity/address/requested backing disagree")
    return identity, requested


def unique_allocations(allocations):
    seen = set()
    for identity, requested in allocations:
        if identity:
            require(identity not in seen, "duplicate live allocation identity")
            seen.add(identity)
    return add(*(requested for _, requested in allocations))


TOP_FIELDS = set("""schema sequence pipeline context readback_storage staging_allocator
staging_storage cache world_epoch frame job capture_generation sample_stack_bytes
pipeline_sample_bytes palette_sample_bytes observer_tls_bytes recorder_stack_bytes
operation outcome scratch_bytes leases_before leases_after palettes baseline worker
local_packet temporary ticket range""".split())
WORKER_FIELDS = set("""id in_flight completed slots ready inactive task_bytes
task_allocator job_bytes retry_bytes""".split())
TEMPORARY_FIELDS = {"upper", "measured", "observed_peak", "refusals", "max_request"}
TICKET_FIELDS = set("""staging_index staging_generation readback_index readback_generation
palette_id palette_bytes palette_capacity""".split())


def integer_index(value, label, *, absent=False, limit=None):
    require(type(value) is int and (-1 if absent else 0) <= value <= SIZE_MAX
            and (limit is None or value < limit), f"invalid {label}")
    return value


PACKET_FIELDS = set("""bytes cross_entries cross_bytes palette_id palette_bytes palette_capacity
result_credit_id result_credit_bytes gpu_credit_id gpu_credit_bytes""".split())
TRANSFER_FIELDS = set("""delivery_owner pending_count_before pending_count_after queue_bytes_before
queue_bytes_after gpu_pending_after delivery_range_bytes_before pending_before delivery_before
delivery_after""".split())


def verify_packet(packet):
    require(isinstance(packet, dict) and packet.keys() == PACKET_FIELDS,
            "pending packet child census is incomplete")
    for key, value in packet.items():
        natural(value, f"packet {key}")
    owned = [allocation(packet["palette_id"], packet["palette_capacity"], 2,
                        packet["palette_bytes"], "packet palette")]
    for prefix in ("result_credit", "gpu_credit"):
        identity, size = packet[prefix + "_id"], packet[prefix + "_bytes"]
        require(size == (24 if identity else 0), "packet credit identity and source allocation width disagree")
        owned.append((identity, size))
    require((packet["cross_entries"] == 0 or packet["cross_bytes"] > 0)
            and packet["bytes"] == add(packet["cross_bytes"], packet["palette_bytes"],
                                       packet["result_credit_bytes"], packet["gpu_credit_bytes"]),
            "pending packet omitted or duplicated cross/palette/credit children")
    unique_allocations(owned)
    return owned


def verify_range_transfer(row):
    ranges, ticket, baseline = row["range"], row["ticket"], row["baseline"]
    transfer = ranges["transfer"]
    require(isinstance(transfer, dict) and transfer.keys() == TRANSFER_FIELDS,
            "ready range lacks its actual source-to-delivery packet census")
    for key in TRANSFER_FIELDS - {"pending_before", "delivery_before", "delivery_after"}:
        natural(transfer[key], f"transfer {key}", positive=key == "delivery_owner")
    pending, before, after = (transfer[key] for key in ("pending_before", "delivery_before", "delivery_after"))
    pending_owners = verify_packet(pending)
    before_owners = verify_packet(before)
    verify_packet(after)
    require(pending == after, "pending-to-delivery move changed or omitted a child allocation identity")
    require(pending["palette_id"] == ticket["palette_id"]
            and pending["palette_bytes"] == ticket["palette_bytes"]
            and pending["palette_capacity"] == ticket["palette_capacity"]
            and pending["result_credit_id"] and pending["gpu_credit_id"],
            "moved packet does not own the exact ticket palette and both admission guards")
    source_palette = next(p for p in row["palettes"] if p["id"] == ticket["palette_id"])
    require(source_palette["in_baseline"] and source_palette["baseline_term"] == "gpu_pending",
            "moved palette is not charged to the actual pending source owner")
    require(transfer["pending_count_before"] == 1 and transfer["pending_count_after"] == 0
            and baseline["gpu_pending"] == add(transfer["queue_bytes_before"], pending["bytes"])
            and transfer["gpu_pending_after"] == transfer["queue_bytes_after"]
            and transfer["queue_bytes_after"] <= transfer["queue_bytes_before"],
            "pending source container/child substitution does not compose")
    replaced = add(before["bytes"], transfer["delivery_range_bytes_before"])
    require(baseline["packed_delivery"] >= replaced,
            "previous delivery packet/range is absent from its owner baseline")
    expected_delivery = add(baseline["packed_delivery"] - replaced, after["bytes"], ranges["bytes"])
    require(ranges["delivery_baseline_bytes"] == expected_delivery,
            "delivery packet/range substitution duplicates or omits retained backing")
    unique_allocations(pending_owners + before_owners +
                       [(transfer["delivery_owner"], 0), (ranges["id"], ranges["bytes"])])
    return {"pending_source_before_bytes": baseline["gpu_pending"],
            "pending_source_after_bytes": transfer["gpu_pending_after"],
            "moved_packet_bytes": pending["bytes"], "replaced_delivery_packet_bytes": before["bytes"],
            "replaced_delivery_range_bytes": transfer["delivery_range_bytes_before"],
            "delivery_before_bytes": baseline["packed_delivery"],
            "delivery_after_bytes": expected_delivery,
            "new_range_bytes_counted_once": ranges["bytes"]}


def verify_row(row):
    require(isinstance(row, dict) and row.keys() == TOP_FIELDS
            and row["schema"] == "packed-host-phase.v1", "invalid packed host phase schema")
    for key in ("pipeline", "context", "readback_storage", "staging_allocator", "staging_storage",
                "cache", "world_epoch", "job", "capture_generation", "sequence"):
        natural(row[key], key, positive=True)
    natural(row["frame"], "frame")
    for key in ("sample_stack_bytes", "pipeline_sample_bytes", "palette_sample_bytes",
                "observer_tls_bytes", "recorder_stack_bytes"):
        natural(row[key], key, positive=True)
    require(row["observer_tls_bytes"] == 16, "observer TLS differs from the pinned x64 profile")
    require(row["scratch_bytes"] == SCRATCH_BYTES, "retained scratch source profile differs")
    operation, outcome = row["operation"], row["outcome"]
    named_upper = named_phase_upper(operation, outcome, row["leases_before"])
    after = natural(row["leases_after"], "leases after")
    expected_after = row["leases_before"]
    if outcome == "ready":
        expected_after += 1 if operation == "kick" else -1
    require(after == expected_after and after <= LEASE_LIMIT, "readback lease transition disagrees")

    baseline = row["baseline"]
    require(isinstance(baseline, dict) and baseline.keys() == BASELINE_TERMS,
            "missing existing cache owner terms")
    baseline_bytes = add(*(natural(value, key) for key, value in baseline.items()))
    worker = row["worker"]
    require(isinstance(worker, dict) and worker.keys() == WORKER_FIELDS, "missing current worker census")
    for key, value in worker.items():
        natural(value, f"worker {key}", positive=key == "id")
    require(worker["in_flight"] == worker["completed"] == worker["ready"] == 0,
            "controlled packed phase requires the explicitly idle worker profile")
    worker_bytes = add(*(worker[key] for key in WORKER_FIELDS - {"id", "in_flight", "completed"}))

    palettes = row["palettes"]
    require(isinstance(palettes, list) and len(palettes) == row["leases_before"],
            "palette census differs from leased readback slots")
    allocations, indexes, credited = [], set(), {term: 0 for term in BASELINE_TERMS}
    missing_palettes = 0
    for palette in palettes:
        require(palette["capacity"] == 1024 and palette["element_bytes"] == 2
                and palette["bytes"] == PALETTE_BYTES, "palette capacity differs from source profile")
        allocations.append(allocation(palette["id"], palette["capacity"], palette["element_bytes"],
                                      palette["bytes"], "palette"))
        index = integer_index(palette["index"], "palette readback index", limit=LEASE_LIMIT)
        require(index not in indexes, "duplicate readback slot in palette census")
        indexes.add(index)
        natural(palette["generation"], "palette readback generation", positive=True)
        integer_index(palette["seed_staging_index"], "seed staging index", absent=True)
        natural(palette["seed_staging_generation"], "seed staging generation")
        require((palette["seed_staging_index"] == -1) == (palette["seed_staging_generation"] == 0),
                "incomplete seeded staging generation")
        require(type(palette["in_baseline"]) is bool, "unproven palette baseline ownership")
        term = palette["baseline_term"]
        if palette["in_baseline"]:
            require(term in {"gpu_pending", "packed_delivery"}, "palette has no existing owner term")
            credited[term] += palette["bytes"]
        else:
            require(term == "outside", "outside palette is also credited to a cache owner")
            missing_palettes += palette["bytes"]
    require(all(credited[term] <= baseline[term] for term in BASELINE_TERMS),
            "credited palette backing exceeds its existing cache owner term")

    local = row["local_packet"]
    require(type(local["present"]) is bool and local["in_baseline"] is False,
            "local Pass A packet cannot disappear into the post-move cache census")
    for key in ("bytes", "cross_owner", "cross_bytes", "result_credit", "gpu_credit", "credit_bytes"):
        natural(local[key], f"local {key}")
    if local["present"]:
        require(operation == "kick" and outcome == "ready" and local["cross_owner"]
                and local["result_credit"] and local["gpu_credit"],
                "local Pass A packet lacks its actual child owners")
        require(local["credit_bytes"] == 48
                and local["bytes"] == add(local["cross_bytes"], local["credit_bytes"]),
                "local Pass A packet omitted or duplicated child backing")
        allocations.extend([(local["cross_owner"], local["cross_bytes"]),
                            (local["result_credit"], 24), (local["gpu_credit"], 24)])
    else:
        require(all(local[key] == 0 for key in ("bytes", "cross_owner", "cross_bytes", "result_credit",
                                               "gpu_credit", "credit_bytes")),
                "absent local packet still declares child backing")
    require((operation == "kick" and outcome == "ready") == local["present"],
            "admitted Kick omitted the moved local Pass A owner")

    temporary = row["temporary"]
    require(isinstance(temporary, dict) and temporary.keys() == TEMPORARY_FIELDS,
            "phase must select one temporary, not both Kick and Finish storage")
    upper = 0 if outcome == "ring_full" else PHASE_UPPERS[operation]
    require(natural(temporary["upper"], "temporary upper") == upper
            and type(temporary["measured"]) is bool,
            "selected phase temporary differs from its source upper")
    refusals = natural(temporary["refusals"], "allocation refusals")
    request = natural(temporary["max_request"], "largest allocation request")
    if temporary["measured"]:
        peak = natural(temporary["observed_peak"], "observed peak")
        require(peak <= upper and request <= upper, "observed phase exceeds its named source upper")
    else:
        require(operation != "kick" and outcome == "ready" and temporary["observed_peak"] is None
                and request == 0, "unmeasured phase was represented as an actual peak")
    require((refusals == 1 and request > 0) if outcome == "allocation_deferred" else refusals == 0,
            "allocation-refusal outcome lacks its exact observation")
    if outcome == "ring_full":
        require(temporary["measured"] and temporary["observed_peak"] == request == 0,
                "ninth Kick performed private preparation")
    if operation == "kick" and outcome == "ready":
        require(temporary["measured"] and temporary["observed_peak"] >= PALETTE_BYTES,
                "admitted Kick observation omitted its fresh palette allocation")

    ticket = row["ticket"]
    require(isinstance(ticket, dict) and ticket.keys() == TICKET_FIELDS, "invalid exact ticket schema")
    for key in TICKET_FIELDS - {"staging_index", "readback_index"}:
        natural(ticket[key], f"ticket {key}")
    integer_index(ticket["staging_index"], "ticket staging index")
    natural(ticket["staging_generation"], "ticket staging generation", positive=True)
    if outcome == "ring_full":
        require(ticket["readback_index"] == -1 and ticket["readback_generation"] == 0
                and ticket["palette_id"] == ticket["palette_bytes"] == ticket["palette_capacity"] == 0,
                "denied ninth Kick acquired a ticket palette or readback generation")
    else:
        integer_index(ticket["readback_index"], "ticket readback index", limit=LEASE_LIMIT)
        natural(ticket["readback_generation"], "ticket readback generation", positive=True)
        require(ticket["palette_capacity"] == 1024 and ticket["palette_bytes"] == PALETTE_BYTES,
                "ticket palette capacity differs from source")
        allocation(ticket["palette_id"], ticket["palette_capacity"], 2, ticket["palette_bytes"], "ticket palette")
        if operation == "kick":
            require(ticket["readback_index"] not in indexes, "admitted Kick overwrote a leased generation")
            allocations.append((ticket["palette_id"], ticket["palette_bytes"]))
        else:
            matching = [palette for palette in palettes if palette["index"] == ticket["readback_index"]]
            require(len(matching) == 1 and all(matching[0][key] == ticket[target] for key, target in (
                ("id", "palette_id"), ("bytes", "palette_bytes"), ("capacity", "palette_capacity"),
                ("generation", "readback_generation"))), "Finish ticket does not match its exact leased palette")

    ranges = row["range"]
    for key in ("id", "bytes", "capacity", "element_bytes", "delivery_id", "delivery_bytes",
                "delivery_baseline_bytes", "delivery_palette_id", "delivery_palette_bytes",
                "published_id", "published_bytes"):
        natural(ranges[key], f"range {key}")
    require(ranges["element_bytes"] == 16 and ranges["in_baseline"] is False,
            "new Finish range backing is already charged in the before-phase baseline")
    natural(ranges["published_id"], "previous published range address", positive=True)
    old_bytes = natural(ranges["published_bytes"], "previous published range bytes", positive=True)
    require(old_bytes <= baseline["published"], "previous committed range is absent from published backing")
    allocations.append((ranges["published_id"], old_bytes))
    new_allocation = allocation(ranges["id"], ranges["capacity"], ranges["element_bytes"],
                                ranges["bytes"], "Finish range")
    transfer_composition = None
    if operation != "kick" and outcome == "ready":
        require(ranges["id"] and ranges["bytes"] <= RANGE_RETAINED_UPPERS[operation]
                and ranges["delivery_id"] == ranges["id"]
                and ranges["delivery_bytes"] == ranges["bytes"]
                and ranges["delivery_baseline_term"] == "packed_delivery"
                and ranges["delivery_palette_id"] == ticket["palette_id"]
                and ranges["delivery_palette_bytes"] == ticket["palette_bytes"],
                "range transfer duplicates, loses, or changes retained delivery backing")
        transfer_composition = verify_range_transfer(row)
        if temporary["measured"]:
            require(temporary["observed_peak"] >= ranges["bytes"],
                    "successful Finish measurement omitted its fresh retained range")
        allocations.append(new_allocation)
    else:
        require(all(ranges[key] == 0 for key in ("id", "bytes", "capacity", "delivery_id", "delivery_bytes",
                                               "delivery_baseline_bytes", "delivery_palette_id", "delivery_palette_bytes")),
                "non-ready Finish or Kick retained an unaccounted output range")
        require(ranges["transfer"] is None, "non-ready operation declared a packet ownership transfer")
    unique_allocations(allocations)
    joined_upper = add(baseline_bytes, worker_bytes, SCRATCH_BYTES, missing_palettes, local["bytes"], upper)
    return {**row, "existing_cache_bytes": baseline_bytes, "idle_worker_backing_bytes": worker_bytes,
            "unrepresented_leased_palette_bytes": missing_palettes,
            "unrepresented_local_packet_bytes": local["bytes"],
            "named_pipeline_phase_upper_bytes": named_upper,
            "same_phase_joined_requested_upper_bytes": joined_upper,
            "range_transfer_composition": transfer_composition,
            "finished_range_additional_retained_charge_bytes": 0}


def check_profile_coverage(samples):
    require({row["operation"] for row in samples} == set(PHASE_UPPERS)
            and any(row["outcome"] == "ring_full" for row in samples)
            and any(row["local_packet"]["present"] for row in samples)
            and any(row["leases_before"] == 7 and row["operation"] == "kick"
                    and row["outcome"] == "ready" for row in samples),
            "controlled Kick/ordinary/histogram/full-ring coverage is incomplete")


def verify_samples(rows, *, require_coverage=True):
    require(isinstance(rows, list) and rows, "no packed host phase observations")
    samples, groups = [], {}
    for row in rows:
        sample = verify_row(row)
        samples.append(sample)
        groups.setdefault((row["pipeline"], row["cache"], row["job"]), []).append(sample)
    for group in groups.values():
        first = group[0]
        immutable = ("context", "readback_storage", "staging_allocator", "staging_storage",
                     "world_epoch", "frame", "capture_generation")
        require(all(all(row[key] == first[key] for key in immutable) for row in group),
                "job phase joined different context, cache, or storage generation")
        require(all(a["sequence"] < b["sequence"] and a["frame"] <= b["frame"]
                    for a, b in zip(group, group[1:])), "duplicate or reversed phase/frame sequence")
        finishes = [row for row in group if row["operation"] != "kick"]
        refused = [row for row in finishes if row["outcome"] == "allocation_deferred"]
        ready = [row for row in finishes if row["outcome"] == "ready"]
        require(len(refused) == len(ready) == 1 and refused[0]["sequence"] < ready[0]["sequence"],
                "job lacks its exact refused and restored Finish phases")
        require(all(row["operation"] == finishes[0]["operation"] for row in finishes),
                "job claimed both ordinary and histogram Finish temporaries")
        ticket = refused[0]["ticket"]
        require(all(row["worker"]["id"] == first["worker"]["id"]
                    and (row["range"]["published_id"], row["range"]["published_bytes"]) ==
                    (first["range"]["published_id"], first["range"]["published_bytes"])
                    for row in group), "phase changed its existing worker or committed range owner")
        require(ready[0]["ticket"] == ticket, "Finish retry changed its staging/readback generation or palette")
        kicks = [row for row in group if row["operation"] == "kick" and row["outcome"] == "ready"]
        require(len(kicks) <= 1, "job has duplicate admitted Kick preparations")
        if kicks:
            require(kicks[0]["sequence"] < refused[0]["sequence"] and kicks[0]["ticket"] == ticket,
                    "Kick and Finish do not share the exact job ticket generation")
        else:
            palette = next(p for p in refused[0]["palettes"] if p["id"] == ticket["palette_id"])
            require((palette["seed_staging_index"], palette["seed_staging_generation"]) ==
                    (ticket["staging_index"], ticket["staging_generation"]),
                    "pre-existing Finish ticket lacks its independently seeded staging key")
        require(all(row["temporary"]["measured"] for row in refused)
                and (bool(kicks) or ready[0]["temporary"]["measured"]),
                "initial Finish has no actual successful measurement")
        for denied in (row for row in group if row["outcome"] == "ring_full"):
            require((denied["ticket"]["staging_index"], denied["ticket"]["staging_generation"]) !=
                    (ticket["staging_index"], ticket["staging_generation"]),
                    "ninth caller reused the retained candidate staging key")
    if require_coverage:
        check_profile_coverage(samples)
    return {"schema": "packed-host-phase-composition.v1", "status": "PASS_SCOPED_IDLE_WORKER",
            "scope": "same-cache/context job phases, named packed host backing and an explicitly idle worker",
            "whole_runtime_memory_complete": False, "active_workers_composed": False,
            "C06_E12_complete": False, "full_S0_S6_complete": False,
            "source_named_per_pipeline_max_bytes": 359281,
            "source_max_is_process_or_world_cap": False,
            "observed_joined_source_upper_max_bytes": max(s["same_phase_joined_requested_upper_bytes"] for s in samples),
            "actual_observed_heap_peaks": [s["temporary"]["observed_peak"] for s in samples
                                           if s["temporary"]["measured"]],
            "unmeasured_successful_retries": sum(not s["temporary"]["measured"] for s in samples),
            "observer_storage_counted_as_requested_heap": False,
            "open": ["active CPU worker composition and overlap",
                     "pipeline object/context/allocator roots outside the selected named terms",
                     "C06 shared ownership and E12 driver/process evidence",
                     "other backends and the full S0-S6 matrix"],
            "job_groups": len(groups), "samples": samples}


def no_duplicate_keys(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, f"duplicate JSON field {key}")
        result[key] = value
    return result


def read_rows(path):
    data = path.read_bytes()
    try:
        parsed = json.loads(data, object_pairs_hook=no_duplicate_keys)
    except (json.JSONDecodeError, UnicodeDecodeError):
        marker = b'{"schema":"packed-host-phase.v1"'
        records = [line[line.index(marker):] for line in data.splitlines() if marker in line]
        if not records:
            raise  # A malformed pure JSON input is not an empty driver log.
        # Localized CTest headers may use a different code page. Only the
        # source writer's candidate JSON records require strict UTF-8 here.
        return [json.loads(record.decode("utf-8"), object_pairs_hook=no_duplicate_keys)
                for record in records]
    return parsed if isinstance(parsed, list) else parsed.get("samples", [parsed])


def verify_inputs(paths):
    """Validate complete jobs within each file, then union coverage and maxima.

    Context, pointer, sequence, and job numbers are process-local. The source
    path plus its content digest namespaces a trace; no cross-file ticket or
    refused/ready join is permitted even when every scalar identity collides.
    """
    require(paths, "no packed host phase input traces")
    profiles, sources, seen = [], [], set()
    samples = []
    for supplied in paths:
        path = Path(supplied).resolve()
        source = {"path": path.as_posix(), "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
        identity = (source["path"], source["sha256"])
        require(identity not in seen, "duplicate packed host input trace")
        seen.add(identity)
        # Disabling aggregate coverage does not relax any row, job, generation,
        # refusal, restore, owner, or same-phase requirement within this file.
        profile = verify_samples(read_rows(path), require_coverage=False)
        require(hashlib.sha256(path.read_bytes()).hexdigest() == source["sha256"],
                "packed host input changed while validating its trace")
        sources.append(source)
        profiles.append(profile)
        samples.extend({**row, "source_trace": source} for row in profile["samples"])
    check_profile_coverage(samples)
    return {**profiles[0],
            "schema": "packed-host-phase-input-composition.v1",
            "scope": "independently validated source traces; coverage union and per-phase maxima only",
            "identity_namespace": "resolved source filepath plus SHA-256; no cross-file scalar identity joins",
            "inputs": sources, "input_trace_count": len(profiles),
            "input_profiles": [
                {"source_trace": source, "status": profile["status"],
                 "job_groups": profile["job_groups"], "sample_count": len(profile["samples"]),
                 "operations": sorted({row["operation"] for row in profile["samples"]}),
                 "observed_joined_source_upper_max_bytes": profile["observed_joined_source_upper_max_bytes"]}
                for source, profile in zip(sources, profiles, strict=True)],
            "job_groups": sum(profile["job_groups"] for profile in profiles),
            "observed_joined_source_upper_max_bytes":
                max(profile["observed_joined_source_upper_max_bytes"] for profile in profiles),
            "actual_observed_heap_peaks": [peak for profile in profiles
                                           for peak in profile["actual_observed_heap_peaks"]],
            "unmeasured_successful_retries": sum(profile["unmeasured_successful_retries"] for profile in profiles),
            "cross_trace_memory_sums_claimed": False, "samples": samples}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("inputs", type=Path, nargs="+")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = verify_inputs(args.inputs)
    except (KeyError, TypeError, ValueError, OSError) as error:
        parser.exit(1, f"{error}\n")
    args.output.write_text(json.dumps(result, indent=2, allow_nan=False) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
