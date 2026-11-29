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
MESH_DRAIN_PREPARATION_MARKER = b" [MeshDrainPreparation] "
SYNC_MESH_MARKER = b" [SynchronousGreedyWorkingStorage] "
SYNC_MESH_PUBLISHED = b" [SynchronousGreedyWorkingPublished] "
GPU_BATCH_READBACK_MARKER = b" [GpuBatchReadbackStorage] "
TERRAIN_IO_MARKER = b" [TerrainIoWorkingStorage] "
TERRAIN_IO_CONSUMED = b" [TerrainIoWorkingConsumed] "
TERRAIN_FLAG_MARKER = b" [TerrainIoFlagWorkingStorage] "
TERRAIN_FLAG_CONSUMED = b" [TerrainIoFlagWorkingConsumed] "
TERRAIN_RETURNED_MARKER = b" [TerrainIoReturnedStorage] "
TERRAIN_METADATA_MARKER = b" [TerrainIoMetadataWorkingStorage] "
TERRAIN_METADATA_CONSUMED = b" [TerrainIoMetadataWorkingConsumed] "
TERRAIN_INDEX_MARKER = b" [TerrainIoIndexStorage] "
TERRAIN_IO_KINDS = ("read", "write", "flags")
TERRAIN_METADATA_KINDS = ("receipts", "cleanup")
TERRAIN_SAVE_DELIVERY_KINDS = ("write", *TERRAIN_METADATA_KINDS)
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


def synchronous_greedy_identity(row):
    coord = row.get("coord")
    cache = natural(row, "cache")
    sample = natural(row, "sample")
    epoch = natural(row, "world_epoch")
    generation = natural(row, "capture_generation")
    revision = natural(row, "source_revision")
    if (not min(cache, sample, epoch, generation) or sample > 16 or not isinstance(coord, list) or
            len(coord) != 3 or any(type(axis) is not int for axis in coord)):
        raise ValueError("invalid synchronous greedy mesh identity")
    return cache, sample, epoch, generation, revision, *coord


def verify_synchronous_greedy_samples(rows, publications):
    samples = []
    seen = set()
    for row in rows:
        identity = synchronous_greedy_identity(row)
        key = identity[:2]
        physical = row.get("physical")
        prior = row.get("same_slice_prior")
        stock = row.get("stock_cpu")
        if (row.get("schema") != "synchronous-greedy-working-storage.v1" or key in seen or
                any(type(flag) is not bool for flag in (physical, prior, stock)) or
                (identity[1] - 1) // 4 != 2 * physical + prior):
            raise ValueError("invalid or duplicate synchronous greedy storage sample")
        seen.add(key)
        quads = natural(row, "quads")
        batches = natural(row, "batches")
        quad_bytes = natural(row, "quad_bytes")
        candidate = natural(row, "candidate_bytes")
        prior_bytes = natural(row, "prior_cpu_bytes")
        prior_count = natural(row, "prior_publications")
        shell = natural(row, "candidate_shell_bytes")
        bound = natural(row, "stock_geometry_upper_bytes")
        geometry = quad_bytes + natural(row, "grouping_bytes") + candidate
        if (not natural(row, "snapshot_stack_bytes") or not candidate or quads < batches or
                bool(quads) != bool(batches) or quad_bytes < quads or
                (prior and not (prior_bytes and prior_count)) or
                bool(shell) != physical or bool(bound) != stock or (stock and geometry > bound) or
                natural(row, "joined_requested_bytes") != geometry + shell + prior_bytes):
            raise ValueError("synchronous greedy mesh backing does not compose")
        published = publications.get(identity, 0)
        if published and published <= prior_count:
            raise ValueError("synchronous greedy mesh publication did not advance")
        samples.append({**row, "published_same_rebuild": bool(published)})
    accepted = [row for row in samples if row["physical"] and row["stock_cpu"] and row["published_same_rebuild"]]
    if {row["same_slice_prior"] for row in accepted} != {False, True}:
        raise ValueError("no published stock synchronous greedy rebuild with an existing same-slice CPU mesh")
    return samples


def verify_gpu_delivery_storage(row):
    delivery = row["delivery"]
    shell = natural(delivery, "result_shell_bytes")
    index = natural(delivery, "active_index")
    local = natural(delivery, "local_count")
    capacity = natural(delivery, "local_capacity")
    parked = natural(delivery, "parked_count")
    ready = natural(delivery, "ready_count")
    ready_capacity = natural(delivery, "ready_capacity")
    inactive = natural(delivery, "inactive_count")
    local_slots = natural(delivery, "local_slots_bytes")
    ring_slots = natural(delivery, "ring_slots_bytes")
    prefix = natural(delivery, "prefix_backing_bytes")
    suffix = natural(delivery, "suffix_backing_bytes")
    ready_backing = natural(delivery, "ready_backing_bytes")
    inactive_backing = natural(delivery, "inactive_backing_bytes")
    parked_backing = natural(delivery, "parked_bytes")

    def slot_request(count):
        payload = count * shell
        # This observation is emitted only for the pinned MSVC x64 allocator.
        return payload + (39 if payload >= 4096 else 0)

    if (not 0 <= index < local <= capacity <= 32 or not shell or
            shell + row["snapshot_bytes"] > row["result_owners_bytes"] or
            ready + inactive > ready_capacity or natural(delivery, "ready_credits") != ready or
            local_slots != slot_request(capacity) or ring_slots != slot_request(ready_capacity) or
            bool(prefix) != bool(index) or bool(suffix) != (index + 1 < local) or
            bool(ready_backing) != bool(ready) or bool(inactive_backing) != bool(inactive) or
            (parked and not parked_backing) or
            natural(delivery, "joined_upper_bytes") != row["joined_upper_bytes"] + local_slots - shell +
            prefix + suffix + parked_backing + ring_slots + ready_backing + inactive_backing):
        raise ValueError("GPU batch delivery storage does not compose")


def verify_gpu_batch_readback_samples(rows, *, require_delivery=False):
    slots = set()
    owners = set()
    prior_draws = set()
    for row in rows:
        cache = natural(row, "cache")
        job = natural(row, "job_id")
        epoch = natural(row, "world_epoch")
        generation = natural(row, "capture_generation")
        natural(row, "source_revision")
        coord = row.get("coord")
        prior = row.get("prior_draw")
        sample = natural(row, "sample")
        slot = (cache, prior, sample)
        owner = (cache, epoch, generation, job)
        if (row.get("schema") != "gpu-batch-readback-storage.v1" or
                not min(cache, job, epoch, generation) or not isinstance(coord, list) or
                len(coord) != 3 or any(type(axis) is not int for axis in coord) or
                type(prior) is not bool or not 1 <= sample <= 4 or slot in slots or owner in owners):
            raise ValueError("invalid or duplicate GPU batch readback identity")
        slots.add(slot)
        owners.add(owner)
        prior_draws.add(prior)
        rectangles = natural(row, "rectangles")
        materials = natural(row, "materials")
        snapshot = natural(row, "snapshot_bytes")
        result = natural(row, "result_owners_bytes")
        previous = natural(row, "prior_cpu_bytes")
        delivered = natural(row, "delivered_bytes")
        readback = natural(row, "readback_upper_bytes")
        if (not 1 <= materials <= min(1023, rectangles) or not 1 <= rectangles <= 16384 or
                not 0 < snapshot < result or (prior and not previous) or
                not 0 < delivered <= readback or readback < 320 * rectangles or
                natural(row, "joined_upper_bytes") != readback + result + previous):
            raise ValueError("GPU batch readback storage does not compose")
        if "delivery" in row:
            verify_gpu_delivery_storage(row)
        elif require_delivery:
            raise ValueError("GPU batch readback lacks its local and worker delivery owners")
    if prior_draws != {False, True}:
        raise ValueError("GPU batch readback lacks an initial result or retained CPU geometry")
    return rows


def verify_mesh_drain_preparation_samples(rows):
    samples = []
    identities = set()
    preparation_fields = {
        "take", "stale", "staged", "result_shell_bytes", "terminal_event_bytes",
        "retry_entries_before", "retry_buckets_before", "retry_buckets_after",
        "ring_slots", "ring_ready", "ring_inactive", "ring_slot_bytes",
        "ring_ready_backing_bytes", "ring_inactive_backing_bytes", "job_table_bytes",
        "retry_table_bytes", "mesh_task_bytes", "mesh_task_allocator_bytes",
    }
    retained_fields = {
        "published_cpu_bytes", "awaiting_cpu_bytes", "returned_cpu_bytes",
        "synchronous_delivery_cpu_bytes", "packed_delivery_cpu_bytes",
        "gpu_pending_cpu_bytes", "capture_cache_entries", "capture_cache_bytes",
    }
    size_max = (1 << 64) - 1
    for row in rows:
        if not isinstance(row, dict) or row.get("schema") != "mesh-drain-preparation.v1":
            raise ValueError("invalid mesh drain preparation schema")
        cache = natural(row, "cache")
        world = natural(row, "world_epoch")
        frame = natural(row, "frame_epoch")
        sample = natural(row, "sample")
        first_job = natural(row, "first_job")
        last_job = natural(row, "last_job")
        identity = (cache, world, sample)
        if (not cache or not world or not 1 <= sample <= 8 or not first_job or not last_job or
                max(cache, world, frame, first_job, last_job) > size_max or identity in identities):
            raise ValueError("invalid or duplicate mesh drain preparation identity")
        identities.add(identity)
        prep = row.get("preparation")
        retained = row.get("retained_mesh")
        if (not isinstance(prep, dict) or prep.keys() != preparation_fields or
                not isinstance(retained, dict) or retained.keys() != retained_fields):
            raise ValueError("missing or unexpected mesh drain preparation owner fields")
        if any(natural(group, key) > size_max for group in (prep, retained) for key in group):
            raise ValueError("mesh drain preparation field exceeds its native width")
        take, stale, staged = (prep[key] for key in ("take", "stale", "staged"))
        shell = prep["result_shell_bytes"]
        event_bytes = prep["terminal_event_bytes"]
        if (shell != 6064 or event_bytes != 16 or
                not 0 <= staged <= stale <= take <= 32 or not take or
                (first_job == last_job) != (take == 1)):
            raise ValueError("invalid mesh drain preparation batch or pinned allocation layout")

        ring_slots = prep["ring_slots"]
        ready = prep["ring_ready"]
        inactive = prep["ring_inactive"]
        ready_backing = prep["ring_ready_backing_bytes"]
        inactive_backing = prep["ring_inactive_backing_bytes"]
        if (take > ready or ready + inactive > ring_slots or
                prep["ring_slot_bytes"] != ring_slots * shell + 39 or
                ready_backing < ready * 176 or inactive_backing < inactive * 176 or
                bool(ready_backing) != bool(ready) or bool(inactive_backing) != bool(inactive)):
            raise ValueError("mesh drain preparation backing does not match the pre-move ring")
        entries = prep["retry_entries_before"]
        old_buckets = prep["retry_buckets_before"]
        new_buckets = prep["retry_buckets_after"]
        if (old_buckets < 8 or old_buckets & (old_buckets - 1) or entries > old_buckets or
                prep["retry_table_bytes"] != 40 * (entries + 1) + 16 * old_buckets):
            raise ValueError("mesh drain preparation does not match the original retry table")
        requested_entries = entries + staged
        expected_buckets = (old_buckets if requested_entries <= old_buckets
                            else 1 << (requested_entries - 1).bit_length())
        if new_buckets != expected_buckets:
            raise ValueError("mesh drain preparation does not match the receiving reserve")
        if (retained["returned_cpu_bytes"] or retained["capture_cache_entries"] > 512 or
                (retained["capture_cache_entries"] and not retained["capture_cache_bytes"]) or
                (prep["mesh_task_bytes"] and not prep["mesh_task_allocator_bytes"])):
            raise ValueError("mesh drain preparation does not match retained main-thread owners")

        # MSVC Release: slot alignment, initial hash backing, vector growth,
        # and the donor and receiver arrays overlap at their respective peaks.
        result_array = take * (shell + 176) + 39
        event_capacity = event_peak = 0
        for event_count in range(1, stale + 1):
            if event_count > event_capacity:
                grown = max(event_count, event_capacity + event_capacity // 2)
                event_peak = max(event_peak, (event_capacity + grown) * event_bytes)
                event_capacity = grown
        donor = 40 * (staged + 1) + 128 + (1024 if staged > 8 else 0) if staged else 0
        receiver_growth = 16 * new_buckets if new_buckets > old_buckets else 0
        preparation_upper = result_array + event_peak + donor + receiver_growth
        retained_bytes = sum(prep[key] for key in (
            "ring_slot_bytes", "ring_ready_backing_bytes", "ring_inactive_backing_bytes",
            "job_table_bytes", "retry_table_bytes", "mesh_task_bytes", "mesh_task_allocator_bytes",
        )) + sum(retained[key] for key in retained_fields - {"capture_cache_entries"})
        joined = retained_bytes + preparation_upper
        if joined > size_max:
            raise ValueError("mesh drain preparation owner join exceeds its native width")
        samples.append(dict(row, retained_named_bytes=retained_bytes,
                            preparation_upper_bytes=preparation_upper, joined_upper_bytes=joined))
    if not samples:
        raise ValueError("no mesh drain preparation samples")
    return samples


def terrain_io_identity(row):
    owner = natural(row, "io_owner")
    key = natural(row, "key")
    kind = row.get("kind")
    coord = row.get("coord")
    if (not owner or not key or kind not in (*TERRAIN_IO_KINDS, *TERRAIN_METADATA_KINDS, "index") or
            not isinstance(coord, list) or len(coord) != 3 or any(type(axis) is not int for axis in coord)):
        raise ValueError("invalid terrain I/O worker identity")
    return owner, kind, key, *coord


def io_count_array(row, key, width):
    counts = row.get(key)
    if (not isinstance(counts, list) or len(counts) != width or
            any(type(value) is not int or value < 0 for value in counts)):
        raise ValueError("invalid retained terrain I/O counts")
    return counts


def verify_terrain_io_worker_union(row):
    for key, width in (("queued", 6), ("ready", 3)):
        io_count_array(row, key, width)
    retained = natural(row, "retained_requested_bytes")
    retained_shared = natural(row, "retained_shared_bytes")
    worker = natural(row, "worker_requested_bytes")
    worker_shared = natural(row, "worker_shared_bytes")
    worker_local = natural(row, "worker_local_bytes")
    overlap = natural(row, "shared_overlap_bytes")
    aliases = natural(row, "shared_aliases")
    credits = natural(row, "credit_aliases")
    if (not aliases or credits > aliases or not overlap or
            overlap > min(worker_shared, retained_shared) or retained_shared > retained or
            worker != worker_shared + worker_local +
            natural(row, "worker_callable_bytes") + natural(row, "worker_capture_bytes") or
            natural(row, "joined_requested_bytes") != retained + worker - overlap):
        raise ValueError("terrain I/O backing and shared identities do not compose")
    return worker_local


def verify_terrain_io_working_samples(rows, consumed, *, flags=False, metadata=False):
    samples = []
    identities = set()
    observer_counts = {}
    kinds = {"flags"} if flags else {"read", "write"}
    schema = "terrain-io-flag-working-storage.v1" if flags else "terrain-io-working-storage.v1"
    if metadata:
        kinds = set(TERRAIN_METADATA_KINDS)
        schema = "terrain-io-metadata-working-storage.v1"
    for row in rows:
        identity = terrain_io_identity(row)
        owner_kind = identity[:2]
        observer_counts[owner_kind] = observer_counts.get(owner_kind, 0) + 1
        if (row.get("schema") != schema or row["kind"] not in kinds or identity in identities or
                observer_counts[owner_kind] > 6 or not natural(row, "active_workers")):
            raise ValueError("invalid or duplicate terrain I/O observation")
        identities.add(identity)
        worker_local = verify_terrain_io_worker_union(row)
        input_bytes = natural(row, "input_bytes")
        decoded_bytes = natural(row, "decoded_bytes")
        encoded_bytes = natural(row, "encoded_bytes")
        path_bytes = natural(row, "path_bytes")
        if row["kind"] == "read":
            payload_matches = (input_bytes and decoded_bytes and not (encoded_bytes or path_bytes) and
                               worker_local == input_bytes + decoded_bytes)
        elif row["kind"] == "write":
            payload_matches = (encoded_bytes and path_bytes and not (input_bytes or decoded_bytes) and
                               worker_local >= encoded_bytes + path_bytes)
        elif row["kind"] == "flags":
            columns = natural(row, "flag_column_count")
            scratch = natural(row, "codec_scratch_bytes")
            payload_matches = (columns and scratch and path_bytes and not (input_bytes or decoded_bytes or encoded_bytes)
                               and natural(row, "codec_stack_buffer_bytes") == 32
                               and natural(row, "worker_capture_bytes") >= 8 * columns
                               and worker_local >= path_bytes + scratch)
        else:
            scratch = natural(row, "codec_scratch_bytes")
            output = natural(row, "codec_output_bytes")
            receipts = natural(row, "receipt_count")
            slice_count = row.get("cleanup_slice_count")
            operation = row.get("operation")
            payload_matches = (scratch and worker_local >= scratch + output and
                               not (input_bytes or decoded_bytes or encoded_bytes or path_bytes)
                               and type(slice_count) is int)
            if row["kind"] == "receipts":
                payload_matches = payload_matches and output and operation == "column_light_receipts" and slice_count == 0
            else:
                payload_matches = (payload_matches and not (output or receipts) and
                                   ((operation == "slice_range" and slice_count > 0) or
                                    (operation == "full_column" and slice_count == -1)))
        if not payload_matches:
            raise ValueError("terrain I/O worker is missing its live terrain payload")
        samples.append({**row, "consumed_same_result": identity in consumed})
    accepted = [sample for sample in samples if sample["consumed_same_result"]]
    if {sample["kind"] for sample in accepted} != kinds:
        if metadata:
            raise ValueError("no consumed terrain receipts and cleanup delivery")
        raise ValueError("no consumed terrain light-flag writer" if flags else
                         "no consumed terrain I/O read and write overlap")
    if "write" in kinds and not any(sample["kind"] == "write" and sample["credit_aliases"] for sample in accepted):
        raise ValueError("no consumed terrain writer shared a credit with retained I/O")
    return samples


def returned_terrain_io_keys(row):
    owner = natural(row, "io_owner")
    values = row.get("transferred")
    if not isinstance(values, list) or not values or any(not isinstance(value, dict) for value in values):
        raise ValueError("invalid transferred terrain I/O identities")
    keys = [terrain_io_identity({**value, "io_owner": owner}) for value in values]
    kind = row.get("kind")
    delivery_kinds = TERRAIN_SAVE_DELIVERY_KINDS if kind == "write" else (kind,)
    if (kind not in TERRAIN_IO_KINDS or len(keys) != len(set(keys)) or
            any(key[1] not in delivery_kinds for key in keys)):
        raise ValueError("invalid transferred terrain I/O identities")
    return keys


def verify_terrain_io_returned_samples(rows, consumed):
    samples = []
    cohorts = {}
    accepted_kinds = set()
    shared_write = False
    for row in rows:
        keys = returned_terrain_io_keys(row)
        kind = row["kind"]
        owner_and_kind = (row["io_owner"], kind)
        sequence = natural(row, "cohort")
        if (row.get("schema") != "terrain-io-returned-storage.v1" or
                sequence != cohorts.get(owner_and_kind, 0) + 1 or sequence > 6):
            raise ValueError("invalid or duplicate terrain I/O returned cohort")
        cohorts[owner_and_kind] = sequence
        returned = io_count_array(row, "returned", 3)
        slots = io_count_array(row, "returned_slots_bytes", 3)
        io_count_array(row, "ready", 3)
        natural(row, "active_workers")
        if len(keys) > returned[TERRAIN_IO_KINDS.index(kind)] or any(count > nbytes for count, nbytes in zip(returned, slots)):
            raise ValueError("transferred terrain results require live caller slots")
        retained = natural(row, "retained_requested_bytes")
        retained_shared = natural(row, "retained_shared_bytes")
        combined_shared = natural(row, "combined_shared_bytes")
        shared_aliases = natural(row, "returned_shared_aliases_in_retained")
        credit_aliases = natural(row, "returned_credit_aliases")
        cross_credit_aliases = natural(row, "returned_credit_aliases_in_retained")
        backing = natural(row, "returned_backing_bytes")
        if (retained_shared > min(combined_shared, retained) or cross_credit_aliases > min(shared_aliases, credit_aliases)
                or credit_aliases > sum(returned) or
                natural(row, "joined_requested_bytes") != retained + combined_shared - retained_shared + sum(slots) + backing):
            raise ValueError("terrain I/O returned backing and shared identities do not compose")
        samples.append({**row, "accepted_transfers": sum(key in consumed for key in keys)})
        if any(key in consumed and key[1] == kind for key in keys):
            accepted_kinds.add(kind)
            shared_write |= kind == "write" and credit_aliases > 0
    if accepted_kinds != set(TERRAIN_IO_KINDS):
        raise ValueError("no consumed terrain I/O read, write and flags delivery")
    if not shared_write:
        raise ValueError("no consumed terrain I/O write delivery shared a credit")
    return samples


def verify_terrain_index_samples(rows, owners):
    sequences = {}
    for row in rows:
        owner, kind, key, x, y, z = terrain_io_identity(row)
        if (row.get("schema") != "terrain-io-index-storage.v1" or kind != "index" or owner not in owners
                or (x, y, z) != (0, 0, 0) or key != sequences.get(owner, 0) + 1 or key > 6
                or not natural(row, "active_workers") or not natural(row, "storage_owner")):
            raise ValueError("invalid published terrain index identity")
        sequences[owner] = key
        if verify_terrain_io_worker_union(row) != 0:
            raise ValueError("historical terrain index iterator charged to live worker")
        heap = natural(row, "historical_directory_heap_bytes")
        stack = natural(row, "historical_directory_stack_bytes")
        peak = row.get("directory_peak_recorded")
        if type(peak) is not bool or peak != bool(heap) or peak != bool(stack):
            raise ValueError("inconsistent historical terrain index iterator storage")
        if (not 0 < natural(row, "index_initialized_folders") <= natural(row, "index_folders") or
                not 0 < natural(row, "index_slice_requested_bytes") <= natural(row, "index_requested_bytes") or
                not 0 < natural(row, "selected_columns") <= min(natural(row, "index_columns"),
                                                                natural(row, "selected_slices")) or
                natural(row, "selected_slices") > natural(row, "index_slices")):
            raise ValueError("terrain index checkpoint lacks the selected populated folder")
    if not rows:
        raise ValueError("no published terrain index worker checkpoint")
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
    inactive_mesh_backing = 0
    if "completed_mesh_inactive_backing_bytes" in retained or "completed_mesh_inactive_slots" in retained:
        inactive_mesh_backing = natural(retained, "completed_mesh_inactive_backing_bytes")
        inactive_slots = natural(retained, "completed_mesh_inactive_slots")
        if (mesh_count + inactive_slots > natural(retained, "completed_mesh_slot_capacity") or
                bool(inactive_mesh_backing) != bool(inactive_slots)):
            raise ValueError("inactive mesh ring backing has no matching constructed slot")
    generation_backing = natural(retained, "generation_ready_buffer_heap_bytes")
    if (bool(mesh_backing) != bool(mesh_count) or
            (generation_count == 0 and generation_backing != 0)):
        raise ValueError("retained payload bytes have no matching owner")
    if (natural(retained, "completed_mesh_slot_heap_bytes_in_streaming") !=
            natural(counters, "mesh_completed_slots_bytes")):
        raise ValueError("completed mesh slots differ from the existing census")
    prior_total = natural(published, "named_with_publication_bytes")
    expected = prior_total + inactive_mesh_backing + sum(natural(retained, key) for key in (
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
           require_generation_work=False, require_relight_work=False, require_mesh_snapshots=False,
           require_terrain_io_work=False, require_terrain_io_returned=False,
           require_terrain_io_background=False, require_synchronous_greedy_work=False,
           require_gpu_batch_readback=False, require_gpu_batch_delivery=False,
           require_mesh_drain_preparation=False):
    require_gpu_batch_readback = require_gpu_batch_readback or require_gpu_batch_delivery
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
    if require_synchronous_greedy_work and (
            route.get("synchronous_meshing") is not True or
            components.get("synchronous_meshing", {}).get("status") != "PASS" or
            route.get("diagnostic_environment", {}).get("CUBATARIUM_FORCE_CPU") != "1"):
        raise ValueError("run did not confirm the stock synchronous meshing mode")
    if require_gpu_batch_readback and (
            route.get("synchronous_meshing") is not False or
            route.get("unpacked_meshing_requested") is not True or
            route.get("diagnostic_environment", {}).get("CUBATARIUM_FORCE_CPU") == "1"):
        raise ValueError("run did not request the asynchronous nonpacked GPU batch route")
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
    mesh_drain_preparation = []
    synchronous_greedy = []
    synchronous_seen = set()
    synchronous_published = {}
    gpu_readback = []
    terrain_io_rows = []
    terrain_flag_rows = []
    terrain_metadata_rows = []
    terrain_index_rows = []
    terrain_returned_rows = []
    terrain_io_seen = set()
    terrain_io_consumed = set()
    terrain_io_delivered = set()
    terrain_io_delivered_and_consumed = set()
    collect_caller = require_terrain_io_returned or require_terrain_io_background
    collect_terrain_io = require_terrain_io_work or collect_caller
    worker_markers = {TERRAIN_IO_MARKER: terrain_io_rows}
    consumed_markers = (TERRAIN_IO_CONSUMED,)
    if collect_caller:
        worker_markers[TERRAIN_FLAG_MARKER] = terrain_flag_rows
        worker_markers[TERRAIN_METADATA_MARKER] = terrain_metadata_rows
        consumed_markers += (TERRAIN_FLAG_CONSUMED, TERRAIN_METADATA_CONSUMED)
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
                if require_mesh_drain_preparation and MESH_DRAIN_PREPARATION_MARKER in line:
                    mesh_drain_preparation.append(json.loads(line.split(MESH_DRAIN_PREPARATION_MARKER, 1)[1]))
                if require_synchronous_greedy_work:
                    if SYNC_MESH_MARKER in line:
                        row = json.loads(line.split(SYNC_MESH_MARKER, 1)[1])
                        synchronous_greedy.append(row)
                        synchronous_seen.add(synchronous_greedy_identity(row))
                    elif SYNC_MESH_PUBLISHED in line:
                        row = json.loads(line.split(SYNC_MESH_PUBLISHED, 1)[1])
                        identity = synchronous_greedy_identity(row)
                        if identity not in synchronous_seen or identity in synchronous_published:
                            raise ValueError("synchronous greedy publication lacks its exact preceding observation")
                        synchronous_published[identity] = natural(row, "publications")
                if require_gpu_batch_readback and GPU_BATCH_READBACK_MARKER in line:
                    gpu_readback.append(json.loads(line.split(GPU_BATCH_READBACK_MARKER, 1)[1]))
                if collect_terrain_io:
                    if (worker_marker := next((marker for marker in worker_markers if marker in line), None)):
                        row = json.loads(line.split(worker_marker, 1)[1])
                        worker_markers[worker_marker].append(row)
                        terrain_io_seen.add(terrain_io_identity(row))
                    elif require_terrain_io_background and TERRAIN_INDEX_MARKER in line:
                        terrain_index_rows.append(json.loads(line.split(TERRAIN_INDEX_MARKER, 1)[1]))
                    elif collect_caller and TERRAIN_RETURNED_MARKER in line:
                        row = json.loads(line.split(TERRAIN_RETURNED_MARKER, 1)[1])
                        transferred = set(returned_terrain_io_keys(row))
                        if not transferred <= terrain_io_seen or transferred & terrain_io_consumed:
                            raise ValueError("terrain I/O delivery is outside its working and consumed checkpoints")
                        terrain_io_delivered.update(transferred)
                        terrain_returned_rows.append(row)
                    elif (consumer_marker := next((marker for marker in consumed_markers if marker in line), None)):
                        identity = terrain_io_identity(json.loads(line.split(consumer_marker, 1)[1]))
                        if identity in terrain_io_seen:
                            terrain_io_consumed.add(identity)
                        if identity in terrain_io_delivered:
                            terrain_io_delivered_and_consumed.add(identity)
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
    if collect_terrain_io:
        result["terrain_io_working_storage"] = verify_terrain_io_working_samples(terrain_io_rows, terrain_io_consumed)
    if collect_caller:
        result["terrain_io_returned_storage"] = verify_terrain_io_returned_samples(
            terrain_returned_rows, terrain_io_delivered_and_consumed)
        result["terrain_io_flag_working_storage"] = verify_terrain_io_working_samples(
            terrain_flag_rows, terrain_io_consumed, flags=True)
    if require_terrain_io_background:
        metadata = verify_terrain_io_working_samples(
            terrain_metadata_rows, terrain_io_delivered_and_consumed, metadata=True)
        owners = {row["io_owner"] for row in metadata if row["consumed_same_result"]}
        result["terrain_io_metadata_working_storage"] = metadata
        result["terrain_io_index_storage"] = verify_terrain_index_samples(terrain_index_rows, owners)
    if require_synchronous_greedy_work:
        result["synchronous_greedy_working_storage"] = verify_synchronous_greedy_samples(
            synchronous_greedy, synchronous_published)
    if require_gpu_batch_readback:
        result["gpu_batch_readback_storage"] = verify_gpu_batch_readback_samples(
            gpu_readback, require_delivery=require_gpu_batch_delivery)
    if require_mesh_drain_preparation:
        result["mesh_drain_preparation"] = {
            "scope": "Named pre-move mesh owners and preparation storage; excludes independent "
                     "worker scratch, shared light and catalogs, and driver storage",
            "samples": verify_mesh_drain_preparation_samples(mesh_drain_preparation),
        }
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
    parser.add_argument("--require-terrain-io-work", action="store_true")
    parser.add_argument("--require-terrain-io-returned", action="store_true")
    parser.add_argument("--require-terrain-io-background", action="store_true")
    parser.add_argument("--require-synchronous-greedy-work", action="store_true")
    parser.add_argument("--require-gpu-batch-readback", action="store_true")
    parser.add_argument("--require-gpu-batch-delivery", action="store_true")
    parser.add_argument("--require-mesh-drain-preparation", action="store_true")
    arguments = parser.parse_args()
    try:
        result = replay(arguments.run, arguments.provenance, require_stock_mesh=arguments.require_stock_mesh,
                        require_generation_buffers=arguments.require_generation_buffers,
                        require_generation_work=arguments.require_generation_work,
                        require_relight_work=arguments.require_relight_work,
                        require_mesh_snapshots=arguments.require_mesh_snapshots,
                        require_terrain_io_work=arguments.require_terrain_io_work,
                        require_terrain_io_returned=arguments.require_terrain_io_returned,
                        require_terrain_io_background=arguments.require_terrain_io_background,
                        require_synchronous_greedy_work=arguments.require_synchronous_greedy_work,
                        require_gpu_batch_readback=arguments.require_gpu_batch_readback,
                        require_gpu_batch_delivery=arguments.require_gpu_batch_delivery,
                        require_mesh_drain_preparation=arguments.require_mesh_drain_preparation)
    except (KeyError, TypeError, ValueError, OSError) as error:
        parser.exit(1, f"{error}\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
