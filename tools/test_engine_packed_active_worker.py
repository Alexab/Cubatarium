import copy
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from engine_packed_active_worker import verify_document, verify_file
from test_engine_packed_host_phases import phases as packed_phases


def sample():
    allocations = [
        {"kind": "batches", "id": 70001, "capacity": 1, "element_bytes": 72, "bytes": 72},
        {"kind": "vertices", "id": 70002, "capacity": 100, "element_bytes": 40, "bytes": 4000},
        {"kind": "indices", "id": 70003, "capacity": 200, "element_bytes": 4, "bytes": 800},
    ]
    held = {"worker": 31, "job": 201, "coord": [1, 0, 0], "world_epoch": 4, "capture_generation": 2,
            "source_revision": 3, "submit_epoch": 0, "snapshot_id": 72000, "snapshot_bytes": 38000,
            "task_bytes": 38680, "task_allocations": 1, "source_upper": 38345857,
            "geometry_bytes": 5048, "cross_owner": 73000, "cross_bytes": 176, "cross_entries": 0,
            "allocations": allocations, "catalog": 71000, "geometry_catalog": 71000,
            "world_geometry": 71001, "render_light_present": False, "result_credit_present": False,
            "retry_owner": 71002, "third_party_task_bytes": 0, "hold_ns": 100,
            "allocation_epoch": 7, "live_bytes": 5048, "attempts": 20, "blocks": 5,
            "work_slots": 1, "snapshot_reservation_bytes": 38000}
    receipts = packed_phases()
    for receipt in receipts:
        receipt["worker"].update(in_flight=1, task_bytes=38680)
    phases = [
        {"begin_ns": 110, "end_ns": 120, "allocation_epoch": 7, "start_live": 5048, "stop_live": 5048,
         "peak_live": 5048, "start_attempts": 20, "stop_attempts": 21,
         "start_refusals": 0, "stop_refusals": 1, "receipt": receipts[0]},
        {"begin_ns": 130, "end_ns": 140, "allocation_epoch": 7, "start_live": 5048, "stop_live": 6200,
         "peak_live": 6968, "start_attempts": 21, "stop_attempts": 24,
         "start_refusals": 1, "stop_refusals": 1, "receipt": receipts[1]},
    ]
    retired = {"release_ns": 150, "allocation_epoch": 7, "job": 201, "coord": [1, 0, 0],
               "world_epoch": 4, "capture_generation": 2, "source_revision": 3,
               "completion_count": 1, "completion_credit_id": 74000, "completion_credit_bytes": 10936,
               "completion_allocations": copy.deepcopy(allocations), "task_bytes": 0, "task_allocations": 0,
               "in_flight": 0, "completed": 0, "result_bytes": 0, "snapshot_bytes": 0,
               "gpu_bytes": 0, "work_slots": 0, "baseline_result_bytes": 0, "baseline_snapshot_bytes": 0,
               "baseline_gpu_bytes": 0, "baseline_work_slots": 0, "live_bytes": 0, "live_blocks": 0}
    return {"schema": "packed-active-worker-overlap.v1", "packed_coord": [0, 0, 0],
            "held": held, "phases": phases, "retired": retired}


class PackedActiveWorkerTest(unittest.TestCase):
    def test_live_geometry_and_same_epoch_differential_are_counted_once(self):
        result = verify_document(sample())
        self.assertEqual(result["status"], "PASS_SCOPED_ONE_HELD_STOCK_WORKER")
        self.assertEqual([phase["render_measured_differential_bytes"] for phase in result["phases"]], [0, 1920])
        phase = result["phases"][-1]
        existing = phase["existing_cache_and_worker_backing_bytes"] + 72483
        self.assertEqual(phase["same_epoch_named_live_phase_subtotal_bytes"], existing + 5048 + 1920)
        self.assertEqual(phase["same_phase_named_requested_source_upper_bytes"], existing + 38345857 + 73758)
        self.assertFalse(result["historical_worker_peak_added"])
        self.assertFalse(result["inline_snapshot_counted_again_as_heap"])
        self.assertFalse(result["reservation_bytes_counted_as_heap"])
        self.assertFalse(result["whole_runtime_memory_complete"])

    def test_missing_zero_or_pre_geometry_receipt_rejected(self):
        data = sample()
        data["held"] = None
        with self.assertRaisesRegex(ValueError, "missing current held-worker"):
            verify_document(data)
        for key in ("geometry_bytes", "live_bytes", "blocks"):
            data = sample()
            data["held"][key] = 0
            with self.subTest(key=key), self.assertRaises(ValueError):
                verify_document(data)

    def test_same_cache_world_worker_and_distinct_job_capture_scope(self):
        for key in ("cache", "context", "pipeline", "world_epoch", "frame", "readback_storage", "staging_storage"):
            data = sample()
            data["phases"][1]["receipt"][key] += 1
            with self.subTest(key=key), self.assertRaises(ValueError):
                verify_document(data)
        for key in ("job",):
            data = sample()
            value = data["phases"][0]["receipt"][key]
            data["held"][key] = data["retired"][key] = value
            with self.subTest(distinct=key), self.assertRaisesRegex(ValueError, "distinct work"):
                verify_document(data)
        data = sample()
        data["packed_coord"] = data["held"]["coord"]
        with self.assertRaisesRegex(ValueError, "coordinates are not distinct"):
            verify_document(data)

    def test_shared_policy_generation_with_distinct_capture_coordinates_is_valid(self):
        data = sample()
        generation = data["phases"][0]["receipt"]["capture_generation"]
        data["held"]["capture_generation"] = data["retired"]["capture_generation"] = generation
        self.assertNotEqual(data["packed_coord"], data["held"]["coord"])
        self.assertEqual(verify_document(data)["status"], "PASS_SCOPED_ONE_HELD_STOCK_WORKER")

    def test_expired_hold_or_changed_allocation_epoch_is_rejected(self):
        for target, key, value in (("retired", "release_ns", 139), ("held", "hold_ns", 111),
                                    ("retired", "allocation_epoch", 8)):
            data = sample()
            data[target][key] = value
            with self.subTest(target=target, key=key), self.assertRaises(ValueError):
                verify_document(data)
        data = sample()
        data["phases"][0]["allocation_epoch"] = 8
        with self.assertRaisesRegex(ValueError, "another allocation epoch"):
            verify_document(data)

    def test_precredit_cannot_also_be_completed_or_falsely_idle(self):
        data = sample()
        data["held"]["result_credit_present"] = True
        with self.assertRaisesRegex(ValueError, "pre-credit"):
            verify_document(data)
        for key, value in (("in_flight", 0), ("completed", 1), ("ready", 24), ("id", 32)):
            data = sample()
            data["phases"][0]["receipt"]["worker"][key] = value
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, "active worker"):
                verify_document(data)

    def test_duplicate_geometry_and_task_shared_aliases_rejected(self):
        for identity in (70001, 72000, 71000, 20000):
            data = sample()
            data["held"]["allocations"][1]["id"] = identity
            with self.subTest(identity=identity), self.assertRaises(ValueError):
                verify_document(data)

    def test_capacity_and_missing_child_bytes_do_not_match_live_epoch(self):
        for mutation in ("capacity", "cross", "epoch_live", "blocks"):
            data = sample()
            if mutation == "capacity":
                data["held"]["allocations"][1]["capacity"] += 1
            elif mutation == "cross":
                data["held"]["cross_bytes"] = 0
            elif mutation == "epoch_live":
                data["held"]["live_bytes"] += 40
            else:
                data["held"]["blocks"] -= 1
            with self.subTest(mutation=mutation), self.assertRaises(ValueError):
                verify_document(data)

    def test_current_task_snapshot_is_already_in_existing_worker_census(self):
        for target, key, value in (("held", "third_party_task_bytes", 16),
                                    ("held", "task_allocations", 2), ("held", "snapshot_bytes", 40000)):
            data = sample()
            data[target][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                verify_document(data)
        data = sample()
        data["phases"][0]["receipt"]["worker"]["task_bytes"] += 1
        with self.assertRaisesRegex(ValueError, "task census"):
            verify_document(data)

    def test_render_delta_cannot_use_a_historical_worker_peak_or_reset_live_baseline(self):
        for target, key, value in (("phase", "start_live", 0), ("phase", "start_live", 5088),
                                    ("phase", "peak_live", 6969),
                                    ("temporary", "observed_peak", 38345857)):
            data = sample()
            phase = data["phases"][1]
            (phase if target == "phase" else phase["receipt"]["temporary"])[key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                verify_document(data)
        data = sample()
        data["phases"][1]["start_attempts"] = data["phases"][0]["stop_attempts"] - 1
        with self.assertRaisesRegex(ValueError, "counter decrease"):
            verify_document(data)

    def test_retired_transient_attempts_outside_finish_windows_do_not_change_live_baseline(self):
        data = sample()
        data["phases"][0]["start_attempts"] += 7
        data["phases"][0]["stop_attempts"] += 7
        data["phases"][1]["start_attempts"] += 11
        data["phases"][1]["stop_attempts"] += 11
        result = verify_document(data)
        self.assertEqual(result["released_outside_window_attempt_gaps"],
                         {"before_first_finish": 7, "between_finishes": 4})
        self.assertEqual([phase["render_measured_differential_bytes"] for phase in result["phases"]], [0, 1920])

    def test_refusal_between_finish_windows_is_not_a_retired_transient_attempt(self):
        data = sample()
        data["phases"][1]["start_refusals"] += 1
        data["phases"][1]["stop_refusals"] += 1
        with self.assertRaisesRegex(ValueError, "interposed refusal"):
            verify_document(data)

    def test_refusal_retry_ticket_and_exact_packet_transfer_are_preserved(self):
        data = sample()
        data["phases"][1]["receipt"]["ticket"]["staging_generation"] += 1
        with self.assertRaisesRegex(ValueError, "seeded staging"):
            verify_document(data)
        data = sample()
        data["phases"][1]["receipt"]["range"]["transfer"]["delivery_after"]["result_credit_id"] += 10
        with self.assertRaisesRegex(ValueError, "child allocation identity"):
            verify_document(data)

    def test_completion_keeps_the_exact_geometry_and_independent_credit_layout(self):
        for mutation in ("geometry", "count", "credit"):
            data = sample()
            if mutation == "geometry":
                data["retired"]["completion_allocations"][1]["id"] += 1
            elif mutation == "count":
                data["retired"]["completion_count"] = 2
            else:
                data["retired"]["completion_credit_bytes"] += 1
            with self.subTest(mutation=mutation), self.assertRaises(ValueError):
                verify_document(data)

    def test_release_retires_tasks_named_allocations_and_original_reservations(self):
        for key in ("task_bytes", "task_allocations", "in_flight", "completed", "live_bytes",
                    "live_blocks", "result_bytes", "snapshot_bytes", "gpu_bytes", "work_slots"):
            data = sample()
            data["retired"][key] = 1
            with self.subTest(key=key), self.assertRaises(ValueError):
                verify_document(data)

    def test_strict_single_source_jsonl_identity_and_malformed_body(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / "active.jsonl"
            raw = (json.dumps(sample(), separators=(",", ":")) + "\n").encode()
            path.write_bytes(raw)
            result = verify_file(path)
            self.assertEqual(result["input"]["sha256"], hashlib.sha256(raw).hexdigest())
            path.write_bytes(raw + raw)
            with self.assertRaises(json.JSONDecodeError):
                verify_file(path)
            path.write_bytes(raw[:-2] + b'\xff}\n')
            with self.assertRaises(UnicodeDecodeError):
                verify_file(path)


if __name__ == "__main__":
    unittest.main()
