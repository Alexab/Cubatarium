"""Focused controls for the retained-payload census join."""

import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from engine_streaming_memory_phases import (
    GENERATION_COMMIT,
    MARKER,
    MESH_DRAIN_PREPARATION_MARKER,
    PHASES,
    RELIGHT_APPLY,
    replay,
    synchronous_greedy_identity,
    terrain_io_identity,
    verify_generation_working_samples,
    verify_gpu_batch_readback_samples,
    verify_mesh_drain_preparation_samples,
    verify_mesh_task_storage_samples,
    verify_phase,
    verify_relight_working_samples,
    verify_synchronous_greedy_samples,
    verify_terrain_io_returned_samples,
    verify_terrain_io_working_samples,
    verify_terrain_index_samples,
)


def phase():
    return {
        "schema": "world-memory-phase.v1",
        "phase": "streaming_motion",
        "process_id": 17,
        "frame_epoch": 128,
        "world_epoch": 1,
        "named_source": {"supported": True},
        "mesh_publications": {"supported": True, "named_with_publication_bytes": 1000},
        "io": {"active_workers": 1},
        "streaming_census": (
            "mesh_completed_slots_bytes=160 pipeline_credit_sample_valid=1 "
            "relight_capture_count=1 relight_capture_bytes=307 "
            "relight_completed_count=0 relight_completed_backing_bytes=0 "
            "pipeline_credit_bytes=100000 generation_reserved_bytes=32768 pipeline_work_slot_limit=8"
        ),
        "retained_payloads": {
            "supported": True,
            "capture_cache_entries": 3,
            "capture_cache_credits": 2,
            "capture_cache_heap_bytes": 200,
            "completed_mesh_results": 1,
            "completed_mesh_slot_capacity": 2,
            "completed_mesh_credits": 1,
            "completed_mesh_slot_heap_bytes_in_streaming": 160,
            "completed_mesh_backing_bytes": 130,
            "generation_ready_results": 1,
            "generation_completed_slot_capacity": 8,
            "generation_slot_heap_bytes": 256,
            "generation_ready_buffer_heap_bytes": 134,
            "named_with_retained_payloads_bytes": 1720,
        },
    }


class RetainedMemoryPhaseTest(unittest.TestCase):
    def stock_cpu_mesh_phase(self):
        row = phase()
        row["stock_cpu_mesh_working_storage"] = {
            "supported": True,
            "mesh_worker_count": 9,
            "shared_work_slot_limit": 8,
            "running_stock_worker_limit": 8,
            "per_running_worker_requested_upper_bytes": 10000,
            "world_requested_upper_bytes": 80000,
        }
        return row

    def generation_buffer_phase(self):
        row = phase()
        row["generation_buffer_owners"] = {
            "supported": True,
            "scheduler_present": True,
            "live_budget_buffer_heap_bytes": 400,
            "ready_in_budget_buffer_heap_bytes": 120,
            "outside_ready_budget_buffer_heap_bytes": 280,
            "named_with_generation_work_bytes": 2000,
        }
        return row

    def test_joins_real_backing_with_reused_slots_and_separate_reservations(self):
        result = verify_phase(phase(), 17)
        self.assertEqual(result["retained_payloads"]["named_with_retained_payloads_bytes"], 1720)
        self.assertEqual(result["relight_capture_bytes"], 307)
        self.assertEqual(result["pipeline_reserved_bytes"], 100000)

    def test_historical_phase_without_backing_is_incomplete(self):
        row = phase()
        del row["retained_payloads"]
        with self.assertRaisesRegex(ValueError, "owners were not collected"):
            verify_phase(row, 17)

    def test_counting_mesh_slots_again_is_rejected(self):
        row = phase()
        row["retained_payloads"]["named_with_retained_payloads_bytes"] += 160
        with self.assertRaisesRegex(ValueError, "duplicate or missing"):
            verify_phase(row, 17)

    def test_inactive_constructed_slots_contribute_their_nested_backing_once(self):
        row = phase()
        retained = row["retained_payloads"]
        retained.update(completed_mesh_inactive_slots=1, completed_mesh_inactive_backing_bytes=176)
        with self.assertRaisesRegex(ValueError, "duplicate or missing"):
            verify_phase(row, 17)
        retained["named_with_retained_payloads_bytes"] += 176
        self.assertEqual(verify_phase(row, 17)["retained_payloads"]["named_with_retained_payloads_bytes"], 1896)
        retained["completed_mesh_inactive_slots"] = 2
        with self.assertRaisesRegex(ValueError, "inactive mesh ring backing"):
            verify_phase(row, 17)

    def test_payload_and_credits_require_matching_owners(self):
        for key, value in (("generation_ready_results", 0), ("completed_mesh_credits", 0)):
            with self.subTest(key=key):
                row = phase()
                row["retained_payloads"][key] = value
                with self.assertRaisesRegex(ValueError, "owner|envelope"):
                    verify_phase(row, 17)

    def test_foreign_process_and_incompatible_stl_are_rejected(self):
        with self.assertRaisesRegex(ValueError, "foreign"):
            verify_phase(phase(), 18)
        row = phase()
        row["retained_payloads"]["supported"] = False
        with self.assertRaisesRegex(ValueError, "unsupported"):
            verify_phase(row, 17)

    def test_stock_worker_bound_remains_separate_from_retained_bytes(self):
        row = self.stock_cpu_mesh_phase()
        result = verify_phase(row, 17, require_stock_mesh=True)
        self.assertEqual(result["stock_cpu_mesh_working_storage"]["world_requested_upper_bytes"], 80000)
        self.assertEqual(result["retained_payloads"]["named_with_retained_payloads_bytes"], 1720)

    def test_stock_mesh_requirement_rejects_a_historical_phase(self):
        with self.assertRaisesRegex(ValueError, "was not collected"):
            verify_phase(phase(), 17, require_stock_mesh=True)

    def test_stock_mesh_rejects_mismatched_slot_capacity_and_worker_bound(self):
        for key, value in (("shared_work_slot_limit", 7), ("running_stock_worker_limit", 9),
                           ("world_requested_upper_bytes", 90000), ("supported", False)):
            with self.subTest(key=key):
                row = self.stock_cpu_mesh_phase()
                row["stock_cpu_mesh_working_storage"][key] = value
                with self.assertRaisesRegex(ValueError, "stock CPU mesh working-storage"):
                    verify_phase(row, 17)

    def test_generation_join_leaves_foreign_ready_backing_in_the_retained_total(self):
        row = self.generation_buffer_phase()
        result = verify_phase(row, 17, require_generation_buffers=True)
        self.assertEqual(result["generation_buffer_owners"]["named_with_generation_work_bytes"], 2000)
        self.assertEqual(result["retained_payloads"]["generation_ready_buffer_heap_bytes"], 134)

    def test_generation_requirement_rejects_old_phase_without_live_allocations(self):
        with self.assertRaisesRegex(ValueError, "generation buffer owners were not collected"):
            verify_phase(phase(), 17, require_generation_buffers=True)

    def test_generation_join_rejects_duplicate_backing_and_unstable_partition(self):
        for key, value in (("named_with_generation_work_bytes", 2120),
                           ("ready_in_budget_buffer_heap_bytes", 400),
                           ("live_budget_buffer_heap_bytes", 100),
                           ("outside_ready_budget_buffer_heap_bytes", 0),
                           ("scheduler_present", False)):
            with self.subTest(key=key):
                row = self.generation_buffer_phase()
                row["generation_buffer_owners"][key] = value
                with self.assertRaisesRegex(ValueError, "inconsistent generation buffer ownership"):
                    verify_phase(row, 17)

    def mesh_snapshot_phase(self):
        row = self.generation_buffer_phase()
        row["mesh_snapshot_owners"] = {
            "supported": True,
            "snapshot_bytes": 80,
            "task_count": 2,
            "task_requested_bytes": 200,
            "task_allocator_requested_bytes": 60,
            "ready_gpu_snapshots": 1,
            "ready_gpu_snapshots_bytes_in_completed": 80,
            "gpu_pending_snapshots": 1,
            "gpu_pending_queue_requested_bytes": 95,
            "gpu_pending_host_requested_bytes": 120,
            "named_with_mesh_snapshot_owners_bytes": 2380,
        }
        return row

    def test_mesh_snapshot_join_counts_completed_copies_once(self):
        result = verify_phase(self.mesh_snapshot_phase(), 17, require_mesh_snapshots=True)
        self.assertEqual(result["mesh_snapshot_owners"]["named_with_mesh_snapshot_owners_bytes"], 2380)

    def test_mesh_snapshot_requirement_rejects_historical_phase(self):
        historical = self.generation_buffer_phase()
        self.assertNotIn("mesh_snapshot_owners", verify_phase(historical, 17))
        with self.assertRaisesRegex(ValueError, "mesh snapshot owners were not collected"):
            verify_phase(historical, 17, require_mesh_snapshots=True)

    def test_mesh_snapshot_join_rejects_mismatched_owners(self):
        cases = (
            ("task_count", 9, "live admission slots"),
            ("task_requested_bytes", 201, "live admission slots"),
            ("ready_gpu_snapshots_bytes_in_completed", 0, "completed backing"),
            ("gpu_pending_queue_requested_bytes", 79, "host backing"),
            ("gpu_pending_snapshots", 0, "host backing"),
            ("named_with_mesh_snapshot_owners_bytes", 2460, "duplicate or missing"),
        )
        for counter, value, message in cases:
            with self.subTest(counter=counter):
                row = self.mesh_snapshot_phase()
                row["mesh_snapshot_owners"][counter] = value
                with self.assertRaisesRegex(ValueError, message):
                    verify_phase(row, 17)


class MeshTaskStorageSampleTest(unittest.TestCase):
    def sample(self):
        return {
            "schema": "mesh-task-snapshot-storage.v1",
            "frame_epoch": 415,
            "capture_world_epoch": 2,
            "snapshot_bytes": 80,
            "work_slot_limit": 8,
            "task_count": 2,
            "task_requested_bytes": 200,
            "capture_cache_entries": 3,
            "capture_cache_credits": 2,
            "capture_cache_requested_bytes": 270,
        }

    def test_owns_distinct_task_and_cache_backing_at_admission(self):
        row = self.sample()
        self.assertEqual(verify_mesh_task_storage_samples([row]), [row])

    def test_cannot_substitute_reservations_for_real_backing(self):
        for key, value in (("task_count", 9), ("task_requested_bytes", 0),
                           ("capture_cache_requested_bytes", 0), ("capture_cache_credits", 4)):
            with self.subTest(counter=key):
                row = self.sample()
                row[key] = value
                with self.assertRaisesRegex(ValueError, "invalid simultaneous mesh task"):
                    verify_mesh_task_storage_samples([row])

    def test_rejects_duplicate_admission_frame(self):
        row = self.sample()
        with self.assertRaisesRegex(ValueError, "invalid simultaneous mesh task"):
            verify_mesh_task_storage_samples([row, row])


class SynchronousGreedyStorageTest(unittest.TestCase):
    def samples(self):
        fresh = {
            "schema": "synchronous-greedy-working-storage.v1", "cache": 21, "sample": 9,
            "coord": [2, -3, 4], "world_epoch": 5, "capture_generation": 2, "source_revision": 17,
            "physical": True, "same_slice_prior": False, "stock_cpu": True, "prior_publications": 0,
            "stock_geometry_upper_bytes": 900, "snapshot_stack_bytes": 38000,
            "quads": 5, "batches": 2, "quad_bytes": 200, "grouping_bytes": 30,
            "candidate_bytes": 400, "candidate_shell_bytes": 80, "prior_cpu_bytes": 0,
            "joined_requested_bytes": 710,
        }
        replacement = {**fresh, "sample": 13, "source_revision": 18, "same_slice_prior": True,
                       "prior_publications": 1, "prior_cpu_bytes": 300, "joined_requested_bytes": 1010}
        return [fresh, replacement], {synchronous_greedy_identity(fresh): 1,
                                      synchronous_greedy_identity(replacement): 2}

    def test_matches_same_slice_cpu_replacement_after_its_working_sample(self):
        rows, publications = self.samples()
        result = verify_synchronous_greedy_samples(rows, publications)
        self.assertEqual([row["published_same_rebuild"] for row in result], [True, True])
        self.assertEqual(result[1]["joined_requested_bytes"], 1010)

    def test_rejects_stack_double_charge_and_incomplete_heap(self):
        for key, value in (("joined_requested_bytes", 39010), ("candidate_shell_bytes", 0),
                           ("stock_geometry_upper_bytes", 600), ("prior_cpu_bytes", 0)):
            with self.subTest(counter=key):
                rows, publications = self.samples()
                rows[1][key] = value
                with self.assertRaisesRegex(ValueError, "backing does not compose"):
                    verify_synchronous_greedy_samples(rows, publications)

    def test_foreign_generation_or_unchanged_count_cannot_confirm_publication(self):
        rows, publications = self.samples()
        previous = synchronous_greedy_identity(rows[1])
        publications[previous] = 1
        with self.assertRaisesRegex(ValueError, "publication did not advance"):
            verify_synchronous_greedy_samples(rows, publications)
        del publications[previous]
        publications[synchronous_greedy_identity({**rows[1], "capture_generation": 1})] = 2
        with self.assertRaisesRegex(ValueError, "no published stock synchronous greedy rebuild"):
            verify_synchronous_greedy_samples(rows, publications)

    def test_rejects_replayed_sample_sequence(self):
        rows, publications = self.samples()
        with self.assertRaisesRegex(ValueError, "duplicate synchronous greedy storage sample"):
            verify_synchronous_greedy_samples([*rows, rows[1]], publications)


class GpuBatchReadbackStorageTest(unittest.TestCase):
    def samples(self):
        fresh = {
            "schema": "gpu-batch-readback-storage.v1", "cache": 12, "job_id": 17,
            "coord": [2, -3, 4], "world_epoch": 3, "capture_generation": 2, "source_revision": 11,
            "prior_draw": False, "sample": 1, "prior_cpu_bytes": 0, "snapshot_bytes": 38000,
            "result_owners_bytes": 44000, "rectangles": 40, "materials": 3, "delivered_bytes": 8000,
            "readback_upper_bytes": 28000, "joined_upper_bytes": 72000,
        }
        replacement = {**fresh, "prior_draw": True, "prior_cpu_bytes": 6400, "job_id": 18,
                       "source_revision": 12, "joined_upper_bytes": 78400}
        return [fresh, replacement]

    def test_requires_both_result_owner_classes(self):
        rows = self.samples()
        self.assertEqual(verify_gpu_batch_readback_samples(rows), rows)
        with self.assertRaisesRegex(ValueError, "lacks an initial result"):
            verify_gpu_batch_readback_samples(rows[:1])

    def test_refuses_duplicate_slot_and_owner(self):
        rows = self.samples()
        with self.assertRaisesRegex(ValueError, "duplicate GPU batch"):
            verify_gpu_batch_readback_samples([*rows, {**rows[1], "sample": 2}])
        with self.assertRaisesRegex(ValueError, "duplicate GPU batch"):
            verify_gpu_batch_readback_samples([*rows, {**rows[1], "job_id": 19}])

    def test_refuses_double_snapshot_charge_and_invalid_readback_extents(self):
        for key, value in (("joined_upper_bytes", 116400), ("rectangles", 16385),
                           ("readback_upper_bytes", 8000), ("prior_cpu_bytes", 0),
                           ("materials", 41), ("result_owners_bytes", 38000)):
            with self.subTest(counter=key):
                rows = self.samples()
                rows[1][key] = value
                with self.assertRaisesRegex(ValueError, "readback storage does not compose"):
                    verify_gpu_batch_readback_samples(rows)

    def delivery_samples(self):
        rows = self.samples()
        for row in rows:
            shell = 6000
            row["delivery"] = {
                "active_index": 1, "local_count": 3, "local_capacity": 4, "result_shell_bytes": shell,
                "local_slots_bytes": 24039, "prefix_backing_bytes": 224, "suffix_backing_bytes": 38240,
                "parked_count": 0, "parked_bytes": 0, "ready_count": 2, "ready_capacity": 8,
                "ready_credits": 2, "inactive_count": 6, "ring_slots_bytes": 48039,
                "ready_backing_bytes": 85120, "inactive_backing_bytes": 1056,
                "joined_upper_bytes": row["joined_upper_bytes"] + 24039 - shell + 224 + 38240 +
                48039 + 85120 + 1056,
            }
        return rows

    def test_requires_caller_and_worker_delivery_backing_when_requested(self):
        rows = self.delivery_samples()
        self.assertEqual(verify_gpu_batch_readback_samples(rows, require_delivery=True), rows)
        del rows[1]["delivery"]
        with self.assertRaisesRegex(ValueError, "lacks its local and worker"):
            verify_gpu_batch_readback_samples(rows, require_delivery=True)

    def test_rejects_duplicate_active_shell_and_missing_inactive_backing(self):
        for key, delta in (("joined_upper_bytes", 6000), ("inactive_backing_bytes", -1056),
                           ("prefix_backing_bytes", -224), ("ready_credits", -1),
                           ("local_slots_bytes", -39)):
            with self.subTest(counter=key):
                rows = self.delivery_samples()
                rows[1]["delivery"][key] += delta
                with self.assertRaisesRegex(ValueError, "delivery storage does not compose"):
                    verify_gpu_batch_readback_samples(rows, require_delivery=True)


class MeshDrainPreparationTest(unittest.TestCase):
    def sample(self):
        return {
            "schema": "mesh-drain-preparation.v1",
            "cache": 10, "world_epoch": 4, "frame_epoch": 0,
            "sample": 1, "first_job": 100, "last_job": 98,
            "preparation": {
                "take": 2, "stale": 0, "staged": 0,
                "result_shell_bytes": 6064, "terminal_event_bytes": 16,
                "retry_entries_before": 0, "retry_buckets_before": 8, "retry_buckets_after": 8,
                "ring_slots": 48, "ring_ready": 2, "ring_inactive": 46,
                "ring_slot_bytes": 291111, "ring_ready_backing_bytes": 109208,
                "ring_inactive_backing_bytes": 8096, "job_table_bytes": 1216,
                "retry_table_bytes": 168, "mesh_task_bytes": 0, "mesh_task_allocator_bytes": 264,
            },
            "retained_mesh": {
                "published_cpu_bytes": 0, "awaiting_cpu_bytes": 0, "returned_cpu_bytes": 0,
                "synchronous_delivery_cpu_bytes": 0, "packed_delivery_cpu_bytes": 0,
                "gpu_pending_cpu_bytes": 0, "capture_cache_entries": 386,
                "capture_cache_bytes": 15014132,
            },
        }

    def test_current_results_join_live_ring_and_captures_once(self):
        row = verify_mesh_drain_preparation_samples([self.sample()])[0]
        self.assertEqual(row["frame_epoch"], 0)
        self.assertEqual(row["preparation_upper_bytes"], 12519)
        self.assertEqual(row["retained_named_bytes"], 15424195)
        self.assertEqual(row["joined_upper_bytes"], 15436714)

    def test_full_stale_batch_accounts_for_both_retry_growths(self):
        row = self.sample()
        row["preparation"].update(
            take=32, stale=32, staged=32, retry_entries_before=512, retry_buckets_before=512,
            retry_buckets_after=1024, retry_table_bytes=28712, ring_ready=32, ring_inactive=16,
            ring_ready_backing_bytes=32 * 176, ring_inactive_backing_bytes=16 * 176,
            mesh_task_bytes=38680,
        )
        result = verify_mesh_drain_preparation_samples([row])[0]
        self.assertEqual(result["preparation_upper_bytes"], 219695)
        self.assertEqual(result["retained_named_bytes"], 15382563)
        self.assertEqual(result["joined_upper_bytes"], 15602258)

    def test_partial_stale_batch_without_receiving_growth(self):
        row = self.sample()
        row["preparation"].update(stale=1, staged=1)
        self.assertEqual(verify_mesh_drain_preparation_samples([row])[0]["preparation_upper_bytes"], 12743)

    def test_missing_or_malformed_owner_fields_are_rejected(self):
        row = self.sample()
        del row["retained_mesh"]["capture_cache_bytes"]
        with self.assertRaisesRegex(ValueError, "owner fields"):
            verify_mesh_drain_preparation_samples([row])
        row = self.sample()
        row["preparation"]["ring_ready"] = True
        with self.assertRaisesRegex(ValueError, "invalid counter"):
            verify_mesh_drain_preparation_samples([row])
        row = self.sample()
        row["preparation"]["result_credit_amount"] = 32
        with self.assertRaisesRegex(ValueError, "owner fields"):
            verify_mesh_drain_preparation_samples([row])

    def test_post_move_and_disconnected_owner_joins_are_rejected(self):
        for group, changes, expected in (
            ("preparation", {"ring_ready": 1}, "pre-move ring"),
            ("preparation", {"ring_inactive": 47}, "pre-move ring"),
            ("preparation", {"ring_slot_bytes": 291072}, "pre-move ring"),
            ("preparation", {"ring_inactive_backing_bytes": 0}, "pre-move ring"),
            ("preparation", {"retry_table_bytes": 208}, "original retry table"),
            ("preparation", {"retry_buckets_after": 16}, "receiving reserve"),
            ("preparation", {"stale": 1, "staged": 2}, "batch"),
            ("preparation", {"result_shell_bytes": 6063}, "pinned allocation layout"),
            ("retained_mesh", {"returned_cpu_bytes": 12519}, "main-thread owners"),
            ("retained_mesh", {"capture_cache_entries": 513}, "main-thread owners"),
        ):
            with self.subTest(changes=changes):
                row = self.sample()
                row[group].update(changes)
                with self.assertRaisesRegex(ValueError, expected):
                    verify_mesh_drain_preparation_samples([row])

    def test_bad_identities_and_empty_observations_are_rejected(self):
        row = self.sample()
        with self.assertRaisesRegex(ValueError, "duplicate"):
            verify_mesh_drain_preparation_samples([row, dict(row, frame_epoch=1)])
        with self.assertRaisesRegex(ValueError, "batch"):
            verify_mesh_drain_preparation_samples([dict(row, last_job=row["first_job"])])
        with self.assertRaisesRegex(ValueError, "identity"):
            verify_mesh_drain_preparation_samples([dict(row, sample=9)])
        row["preparation"]["take"] = 1
        single = verify_mesh_drain_preparation_samples([dict(row, last_job=row["first_job"])])[0]
        self.assertEqual(single["preparation_upper_bytes"], 6279)
        with self.assertRaisesRegex(ValueError, "no mesh drain preparation"):
            verify_mesh_drain_preparation_samples([])

    def test_replay_opt_in_uses_the_qualified_route_and_exact_process_log(self):
        with TemporaryDirectory() as work:
            run = Path(work)
            logs = run / "logs"
            logs.mkdir()
            provenance = run / "provenance.json"
            file_rows = {
                "provenance.json": {"git_sha": "source", "exe_sha256": "binary"},
                "route.json": {"git_sha": "source", "exe_sha256": "binary", "world_source": "World_261",
                               "source_world_sha256": "world", "startup_only": False},
                "flight_sim_report.json": {"diagnostic_relocations_after_start": 0,
                                           "windows_memory_checkpoint_after_loop": {"process_id": 17}},
                "smoke-verdict.json": {"components": {name: {"status": "PASS"} for name in (
                    "runtime", "build_provenance", "startup", "normal_shutdown", "route", "inspection", "route_path",
                )}},
            }
            for name, payload in file_rows.items():
                (run / name).write_text(json.dumps(payload), encoding="utf-8")
            phase_rows = b"".join(MARKER + json.dumps(dict(phase(), phase=name)).encode() + b"\n"
                                  for name in PHASES)
            log = logs / "Cubatarium.log.INFO.fixture.17"
            log.write_bytes(phase_rows)
            sample_entry = MESH_DRAIN_PREPARATION_MARKER + json.dumps(self.sample()).encode() + b"\n"
            (logs / "Cubatarium.log.INFO.fixture.18").write_bytes(sample_entry)
            self.assertNotIn("mesh_drain_preparation", replay(run, provenance))
            with self.assertRaisesRegex(ValueError, "no mesh drain preparation"):
                replay(run, provenance, require_mesh_drain_preparation=True)
            log.write_bytes(phase_rows + sample_entry)
            result = replay(run, provenance, require_mesh_drain_preparation=True)
            self.assertEqual(result["mesh_drain_preparation"]["samples"][0]["preparation_upper_bytes"], 12519)
            file_rows["smoke-verdict.json"]["components"]["route_path"]["status"] = "UNTESTED"
            (run / "smoke-verdict.json").write_text(json.dumps(file_rows["smoke-verdict.json"]), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "did not qualify"):
                replay(run, provenance, require_mesh_drain_preparation=True)


class TerrainIoWorkingStorageTest(unittest.TestCase):
    def samples(self):
        read = {
            "schema": "terrain-io-working-storage.v1", "io_owner": 11, "kind": "read",
            "key": 17, "coord": [-2, 1, 4], "active_workers": 2, "queued": [11, 0, 0, 0, 0, 0],
            "ready": [3, 0, 0], "retained_requested_bytes": 403, "retained_shared_bytes": 80,
            "worker_callable_bytes": 24, "worker_capture_bytes": 30, "worker_local_bytes": 200,
            "worker_shared_bytes": 70, "worker_requested_bytes": 324, "shared_overlap_bytes": 55,
            "shared_aliases": 1, "credit_aliases": 0, "joined_requested_bytes": 672,
            "input_bytes": 75, "decoded_bytes": 125, "encoded_bytes": 0, "path_bytes": 0,
        }
        write = {**read, "kind": "write", "coord": [1, 3, 7], "credit_aliases": 1,
                 "input_bytes": 0, "decoded_bytes": 0, "encoded_bytes": 75, "path_bytes": 60}
        return [read, write]

    def test_joins_live_read_and_write_then_matches_consumer_identity(self):
        rows = self.samples()
        consumed = {terrain_io_identity(row) for row in rows}
        report = verify_terrain_io_working_samples(rows, consumed)
        self.assertTrue(all(row["consumed_same_result"] for row in report))
        self.assertEqual(report[1]["joined_requested_bytes"], 672)

    def test_rejects_predecessor_or_foreign_owner_as_consumer(self):
        read, write = self.samples()
        for key, value in (("io_owner", 12), ("key", 18), ("coord", [1, 4, 7])):
            with self.subTest(identity=key):
                consumed = {terrain_io_identity(read), terrain_io_identity({**write, key: value})}
                with self.assertRaisesRegex(ValueError, "no consumed terrain I/O read and write"):
                    verify_terrain_io_working_samples([read, write], consumed)

    def test_rejects_duplicate_backing_or_absent_working_payload(self):
        for key, value, message in (("joined_requested_bytes", 727, "do not compose"),
                                    ("shared_overlap_bytes", 90, "do not compose"),
                                    ("input_bytes", 0, "missing its live terrain payload"),
                                    ("ready", [3, 0], "invalid retained terrain I/O counts")):
            with self.subTest(counter=key):
                read, write = self.samples()
                read[key] = value
                with self.assertRaisesRegex(ValueError, message):
                    verify_terrain_io_working_samples([read, write], {terrain_io_identity(read),
                                                                   terrain_io_identity(write)})

    def test_rejects_unproved_writer_credit_alias_and_repeated_sample(self):
        read, write = self.samples()
        write["credit_aliases"] = 0
        consumed = {terrain_io_identity(read), terrain_io_identity(write)}
        with self.assertRaisesRegex(ValueError, "writer shared a credit"):
            verify_terrain_io_working_samples([read, write], consumed)
        with self.assertRaisesRegex(ValueError, "duplicate terrain I/O observation"):
            verify_terrain_io_working_samples([read, write, read], consumed)

    def test_flag_worker_rows_require_live_streaming_scratch_and_later_consumption(self):
        read, _ = self.samples()
        flags = {**read, "schema": "terrain-io-flag-working-storage.v1", "kind": "flags", "coord": [0, 0, 0],
                 "input_bytes": 0, "decoded_bytes": 0, "path_bytes": 60, "flag_column_count": 2,
                 "codec_scratch_bytes": 140, "codec_stack_buffer_bytes": 32}
        identity = terrain_io_identity(flags)
        result, = verify_terrain_io_working_samples([flags], {identity}, flags=True)
        self.assertTrue(result["consumed_same_result"])
        for key, value in (("flag_column_count", 0), ("codec_scratch_bytes", 0), ("codec_stack_buffer_bytes", 0)):
            with self.subTest(counter=key):
                with self.assertRaisesRegex(ValueError, "missing its live terrain payload"):
                    verify_terrain_io_working_samples([{**flags, key: value}], {identity}, flags=True)
        with self.assertRaisesRegex(ValueError, "no consumed terrain light-flag writer"):
            verify_terrain_io_working_samples([flags], set(), flags=True)

    def test_receipt_and_cleanup_require_distinct_codec_payloads(self):
        read, _ = self.samples()
        receipts = {**read, "schema": "terrain-io-metadata-working-storage.v1", "kind": "receipts",
                    "input_bytes": 0, "decoded_bytes": 0, "receipt_count": 4, "cleanup_slice_count": 0,
                    "codec_scratch_bytes": 29, "codec_output_bytes": 150, "operation": "column_light_receipts"}
        cleanup = {**receipts, "kind": "cleanup", "receipt_count": 0, "cleanup_slice_count": 3,
                   "codec_output_bytes": 0, "operation": "slice_range"}
        consumed = {terrain_io_identity(row) for row in (receipts, cleanup)}
        self.assertTrue(all(row["consumed_same_result"] for row in
                            verify_terrain_io_working_samples([receipts, cleanup], consumed, metadata=True)))
        for bad in ({**cleanup, "codec_output_bytes": 1}, {**cleanup, "operation": "full_column"}):
            with self.assertRaisesRegex(ValueError, "missing its live terrain payload"):
                verify_terrain_io_working_samples([receipts, bad], consumed, metadata=True)
        with self.assertRaisesRegex(ValueError, "no consumed terrain receipts and cleanup delivery"):
            verify_terrain_io_working_samples([receipts, cleanup], {terrain_io_identity(receipts)}, metadata=True)

    def index(self):
        read, _ = self.samples()
        return {**read, "schema": "terrain-io-index-storage.v1", "kind": "index", "key": 1, "coord": [0, 0, 0],
                "input_bytes": 0, "decoded_bytes": 0, "worker_local_bytes": 0, "worker_requested_bytes": 124,
                "joined_requested_bytes": 472, "storage_owner": 41, "index_requested_bytes": 210,
                "index_slice_requested_bytes": 65, "index_folders": 2, "index_initialized_folders": 2,
                "index_columns": 10, "index_slices": 27, "selected_columns": 6, "selected_slices": 16,
                "directory_peak_recorded": True, "historical_directory_heap_bytes": 64,
                "historical_directory_stack_bytes": 80}

    def test_retired_iterator_is_separate_from_initialized_index_and_worker(self):
        index = self.index()
        self.assertEqual(verify_terrain_index_samples([index], {11}), [index])
        charged = {**index, "worker_local_bytes": 64, "worker_requested_bytes": 188, "joined_requested_bytes": 536}
        with self.assertRaisesRegex(ValueError, "historical terrain index iterator charged"):
            verify_terrain_index_samples([charged], {11})

    def test_index_must_cover_the_selected_folder_in_this_owner(self):
        with self.assertRaisesRegex(ValueError, "invalid published terrain index identity"):
            verify_terrain_index_samples([self.index()], {12})
        for key, value, reason in (("selected_slices", 30, "selected populated folder"),
                                   ("selected_columns", 0, "selected populated folder"),
                                   ("directory_peak_recorded", False, "historical terrain index iterator")):
            with self.subTest(counter=key):
                with self.assertRaisesRegex(ValueError, reason):
                    verify_terrain_index_samples([{**self.index(), key: value}], {11})


class TerrainIoReturnedStorageTest(unittest.TestCase):
    def row(self, kind, key, returned, slots, credit_aliases=0):
        coord = [0, 0, 1] if kind != "flags" else [0, 0, 0]
        return {
            "schema": "terrain-io-returned-storage.v1", "io_owner": 11, "kind": kind,
            "cohort": 1, "active_workers": 2, "ready": [3, 0, 0], "returned": returned,
            "returned_slots_bytes": slots, "returned_backing_bytes": 125,
            "retained_requested_bytes": 400, "retained_shared_bytes": 70, "combined_shared_bytes": 80,
            "returned_shared_aliases_in_retained": 1, "returned_credit_aliases": credit_aliases,
            "returned_credit_aliases_in_retained": credit_aliases,
            "joined_requested_bytes": 535 + sum(slots),
            "transferred": [{"kind": kind, "key": key, "coord": coord}],
        }

    def samples(self):
        rows = [self.row("read", 17, [1, 0, 0], [80, 0, 0]),
                self.row("write", 18, [0, 2, 0], [80, 80, 0], credit_aliases=1),
                self.row("flags", 19, [0, 0, 1], [0, 0, 40])]
        consumed = {terrain_io_identity({**row["transferred"][0], "io_owner": row["io_owner"]}) for row in rows}
        return rows, consumed

    def test_joins_original_returned_data_and_empty_live_slots(self):
        rows, consumed = self.samples()
        result = verify_terrain_io_returned_samples(rows, consumed)
        self.assertEqual([s["accepted_transfers"] for s in result], [1, 1, 1])
        self.assertEqual(result[1]["joined_requested_bytes"], 695)
        self.assertEqual(result[1]["returned"][0], 0)
        self.assertEqual(result[1]["returned_slots_bytes"][0], 80)

    def test_rejects_double_counted_bytes_and_impossible_ownership(self):
        for key, value in (("joined_requested_bytes", 765), ("returned_credit_aliases_in_retained", 2),
                           ("combined_shared_bytes", 60), ("returned_slots_bytes", [80, 0, 0])):
            with self.subTest(counter=key):
                rows, consumed = self.samples()
                rows[1][key] = value
                with self.assertRaisesRegex(ValueError, "do not compose|live caller slots"):
                    verify_terrain_io_returned_samples(rows, consumed)

    def test_rejects_repeat_and_foreign_returned_result(self):
        rows, consumed = self.samples()
        with self.assertRaisesRegex(ValueError, "duplicate terrain I/O returned cohort"):
            verify_terrain_io_returned_samples([*rows, rows[1]], consumed)
        rows[1]["transferred"][0]["key"] += 1
        with self.assertRaisesRegex(ValueError, "no consumed terrain I/O read, write and flags delivery"):
            verify_terrain_io_returned_samples(rows, consumed)

    def test_mixed_save_cohort_preserves_the_kind_of_each_result(self):
        rows, consumed = self.samples()
        write = rows[1]
        receipts = {**write["transferred"][0], "kind": "receipts"}
        write["transferred"].append(receipts)
        receipt_identity = terrain_io_identity({**receipts, "io_owner": write["io_owner"]})
        self.assertEqual(verify_terrain_io_returned_samples(rows, consumed | {receipt_identity})[1]["accepted_transfers"], 2)
        consumed.remove(terrain_io_identity({**write["transferred"][0], "io_owner": write["io_owner"]}))
        with self.assertRaisesRegex(ValueError, "no consumed terrain I/O read, write and flags delivery"):
            verify_terrain_io_returned_samples(rows, consumed | {receipt_identity})


class GenerationWorkingStorageTest(unittest.TestCase):
    def test_source_commit_has_priority_between_demand_and_token(self):
        line = (b"I20261129 ... [WorldColumnSource] source=procedural outcome=committed "
                b"coord=(-2,0,3) request_id=30 demand_id=29 priority=-20 token=31 queue_ms=3.0")
        self.assertEqual(GENERATION_COMMIT.search(line).groups(), (b"-2", b"3", b"30", b"31"))
        self.assertIsNone(GENERATION_COMMIT.search(line.replace(b"committed", b"worker_finished")))

    def sample(self):
        return {
            "schema": "generation-working-storage.v1",
            "request_id": 30, "token": 31, "coord": [-2, 0, 3], "case": "ready_overlap",
            "terrain": {"output_requested_bytes": 20, "live_budget_requested_bytes": 127,
                        "ready_count": 2, "ready_capacity": 8, "ready_requested_bytes": 120,
                        "ready_in_budget_requested_bytes": 80, "buffer_union_requested_bytes": 167},
            "before_ready": {"output_requested_bytes": 21, "live_budget_requested_bytes": 86,
                             "ready_count": 1, "ready_capacity": 8, "ready_requested_bytes": 65,
                             "ready_in_budget_requested_bytes": 65, "buffer_union_requested_bytes": 86},
            "scratch": {"resident_chunks": 2, "recycled_chunks": 1, "geometry_chunk_width": 100,
                        "light_fields": 2, "metadata_requested_bytes": 200, "field_requested_bytes": 40,
                        "cache_profile_supported": True, "density_cache_backing_bytes": 300,
                        "coarse_cache_backing_bytes": 99},
        }

    def test_matches_terrain_scratch_to_disjoint_live_and_foreign_ready_backing(self):
        result, = verify_generation_working_samples([self.sample()], {(30, 31, -2, 0, 3)})
        self.assertTrue(result["committed_same_request"])
        self.assertEqual(result["scratch_manager_requested_bytes"], 540)
        self.assertEqual(result["named_worker_and_buffer_union_requested_bytes"], 707)

    def test_previous_archive_or_different_request_token_cannot_attest_overlap(self):
        cases = [([], set()), ([self.sample()], {(30, 32, -2, 0, 3)}),
                 ([self.sample()], {(30, 31, 2, 0, 3)})]
        for rows, commits in cases:
            with self.subTest(rows=rows, commits=commits):
                with self.assertRaisesRegex(ValueError, "no committed generation worker sample"):
                    verify_generation_working_samples(rows, commits)

    def test_duplicate_ready_charge_and_missing_working_output_are_rejected(self):
        for key, counter, value in (("terrain", "buffer_union_requested_bytes", 247),
                                    ("terrain", "live_budget_requested_bytes", 80),
                                    ("before_ready", "output_requested_bytes", 0)):
            with self.subTest(key=key, counter=counter):
                row = self.sample()
                row[key][counter] = value
                with self.assertRaisesRegex(ValueError, "worker buffer partition is inconsistent"):
                    verify_generation_working_samples([row], {(30, 31, -2, 0, 3)})

    def test_one_worker_checkpoint_per_request(self):
        row = self.sample()
        with self.assertRaisesRegex(ValueError, "duplicate generation worker checkpoint"):
            verify_generation_working_samples([row, row], {(30, 31, -2, 0, 3)})


class RelightWorkingStorageTest(unittest.TestCase):
    def sample(self):
        return {
            "schema": "relight-working-storage.v1", "job_id": 123, "epoch": 6,
            "captures": 2, "capture_requested_bytes": 150, "own_capture_requested_bytes": 75,
            "working_output_count": 1, "working_output_requested_bytes": 22,
            "ready_count": 1, "ready_backing_requested_bytes": 23,
            "ready_slot_requested_bytes": 60, "combined_requested_bytes": 255,
        }

    def test_current_application_matches_job_and_submit_epoch(self):
        line = b"I20261129 ... [RelightAudit] apply job=123 source_count=1 chunks=2 changed=1 submit_epoch=6\r\n"
        identity = tuple(map(int, RELIGHT_APPLY.search(line).groups()))
        row, = verify_relight_working_samples([self.sample()], {identity})
        self.assertTrue(row["applied_same_job"])
        self.assertIsNone(RELIGHT_APPLY.search(line.replace(b"apply", b"retry")))

    def test_stale_epoch_and_missing_worker_records_cannot_attest_overlap(self):
        for rows, applications in (([], {(123, 6)}), ([self.sample()], {(123, 5)})):
            with self.subTest(rows=rows, applications=applications):
                with self.assertRaisesRegex(ValueError, "no applied relight worker sample"):
                    verify_relight_working_samples(rows, applications)

    def test_double_charged_capture_and_absent_ready_backing_are_rejected(self):
        for key, value in (("combined_requested_bytes", 330), ("captures", 1),
                           ("ready_count", 0), ("own_capture_requested_bytes", 151)):
            with self.subTest(counter=key):
                row = self.sample()
                row[key] = value
                with self.assertRaisesRegex(ValueError, "does not match its simultaneous owners"):
                    verify_relight_working_samples([row], {(123, 6)})

    def test_duplicate_job_record_rejected(self):
        row = self.sample()
        with self.assertRaisesRegex(ValueError, "duplicate relight worker identity"):
            verify_relight_working_samples([row, row], {(123, 6)})


if __name__ == "__main__":
    unittest.main()
