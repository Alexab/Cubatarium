import copy
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from engine_packed_active_cohort import verify_document, verify_file
from test_engine_packed_active_worker import sample as one_worker_fixture


def sample():
    base = one_worker_fixture()
    holds = []
    for index in range(2):
        held = copy.deepcopy(base["held"])
        for key in ("live_bytes", "attempts", "blocks", "work_slots", "snapshot_reservation_bytes", "third_party_task_bytes"):
            held.pop(key)
        held.update(owner_thread=101+index, job=201+index, coord=[index+1, 0, 0],
                    capture_generation=7, snapshot_id=10000000+1000000*index,
                    cross_owner=34000000+1000*index, catalog=30000000, geometry_catalog=30000000,
                    world_geometry=31000000, retry_owner=32000000+1000000*index, hold_ns=100+5*index)
        for ordinal, allocation in enumerate(held["allocations"]):
            allocation["id"] = 1000000 * (1 + ordinal + 3*index)
        holds.append(held)
    settled = {"time_ns": 110, "allocation_epoch": 7, "live_bytes": 10096, "attempts": 40, "blocks": 10,
               "task_bytes": 77360, "task_allocations": 2, "third_party_task_bytes": 0,
               "third_party_task_allocations": 0, "work_slots": 2, "snapshot_reservation_bytes": 76000,
               "result_reservation_bytes": 4096, "gpu_reservation_bytes": 8192,
               "pre_cohort_work_slots": 0, "pre_cohort_snapshot_bytes": 0,
               "pre_cohort_result_bytes": 4096, "pre_cohort_gpu_bytes": 8192,
               "shared_catalog": 30000000, "shared_world_geometry": 31000000, "render_thread": 100}
    phases = copy.deepcopy(base["phases"])
    for phase in phases:
        phase["receipt"]["worker"].update(in_flight=2, task_bytes=77360)
        phase["start_live"] = 10096
        phase["stop_live"] += 5048
        phase["peak_live"] += 5048
        phase["start_attempts"] += 22
        phase["stop_attempts"] += 22
    phases[0]["begin_ns"] = 115
    retired = copy.deepcopy(base["retired"])
    for key in ("job", "coord", "world_epoch", "capture_generation", "source_revision",
                "completion_credit_id", "completion_credit_bytes", "completion_allocations"):
        retired.pop(key)
    retired.update(completion_count=2, completed_before_drain=2, handoffs=[
        {"job": held["job"], "coord": held["coord"], "world_epoch": held["world_epoch"],
         "capture_generation": held["capture_generation"], "source_revision": held["source_revision"],
         "completion_credit_id": 8000000+index*1000, "completion_credit_bytes": 10936,
         "completion_allocations": copy.deepcopy(held["allocations"])} for index, held in enumerate(holds)])
    return {"schema": "packed-active-cohort.v1", "packed_coord": [0, 0, 0],
            "holds": holds, "settled": settled, "phases": phases, "retired": retired}


class PackedActiveCohortTest(unittest.TestCase):
    def test_two_actual_owner_threads_and_current_union_replace_source_terms(self):
        result = verify_document(sample())
        self.assertEqual(result["status"], "PASS_SCOPED_TWO_HELD_STOCK_WORKERS")
        self.assertEqual(result["owning_os_threads"], [101, 102])
        self.assertEqual(result["geometry_union_bytes"], 10096)
        self.assertEqual(result["cohort_geometry_source_upper_bytes"], 76691714)
        self.assertEqual(result["task_root_counted_once_bytes"], 77360)
        phase = result["phases"][-1]
        existing = phase["existing_cache_and_worker_backing_bytes"] + 72483
        self.assertEqual(phase["same_epoch_named_live_subtotal_bytes"], existing + 10096 + 1920)
        self.assertEqual(phase["same_phase_named_requested_source_upper_bytes"], existing + 76691714 + 73758)
        self.assertFalse(result["historical_worker_peak_added"])
        self.assertFalse(result["inline_snapshots_counted_again"])
        self.assertFalse(result["shared_pointee_composition_complete"])
        self.assertFalse(result["whole_runtime_memory_complete"])

    def test_completion_order_is_independent_of_held_owner_order(self):
        data = sample()
        expected = verify_document(data)
        data["retired"]["handoffs"].reverse()
        self.assertEqual(verify_document(data), expected)

    def test_shared_policy_generation_is_not_a_unique_job_counter(self):
        data = sample()
        self.assertEqual({h["capture_generation"] for h in data["holds"]}, {7})
        self.assertEqual(data["phases"][0]["receipt"]["capture_generation"], 7)
        self.assertEqual(verify_document(data)["worker_jobs"], [201, 202])
        data["retired"]["handoffs"][1]["capture_generation"] += 1
        with self.assertRaisesRegex(ValueError, "exact held job/capture"):
            verify_document(data)

    def test_missing_duplicate_thread_job_coordinate_or_snapshot_rejected(self):
        data = sample(); data["holds"].pop()
        with self.assertRaisesRegex(ValueError, "exact two held owners"):
            verify_document(data)
        for key in ("owner_thread", "job", "coord", "snapshot_id", "retry_owner"):
            data = sample(); data["holds"][1][key] = data["holds"][0][key]
            with self.subTest(key=key), self.assertRaises(ValueError):
                verify_document(data)
        data = sample(); data["holds"][0]["owner_thread"] = data["settled"]["render_thread"]
        with self.assertRaisesRegex(ValueError, "render thread"):
            verify_document(data)

    def test_both_holds_must_span_the_same_epoch_and_finish_interval(self):
        for target in ("hold_epoch", "hold_time", "settled_time", "phase_epoch", "release", "retired_epoch"):
            data = sample()
            if target == "hold_epoch": data["holds"][1]["allocation_epoch"] += 1
            elif target == "hold_time": data["holds"][1]["hold_ns"] = 111
            elif target == "settled_time": data["settled"]["time_ns"] = 116
            elif target == "phase_epoch": data["phases"][1]["allocation_epoch"] += 1
            elif target == "release": data["retired"]["release_ns"] = 140
            else: data["retired"]["allocation_epoch"] += 1
            with self.subTest(target=target), self.assertRaises(ValueError):
                verify_document(data)

    def test_geometry_addresses_and_payload_intervals_cannot_overlap(self):
        for offset in (0, 16):
            data = sample()
            data["holds"][1]["allocations"][1]["id"] = data["holds"][0]["allocations"][1]["id"] + offset
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                verify_document(data)
        data = sample(); data["holds"][1]["snapshot_id"] = data["holds"][0]["snapshot_id"] + 8
        with self.assertRaisesRegex(ValueError, "inline snapshots overlap"):
            verify_document(data)

    def test_geometry_cannot_alias_shared_task_or_packed_baseline_owners(self):
        for target in ("catalog", "snapshot", "packed"):
            data = sample()
            identity = data["settled"]["shared_catalog"] if target == "catalog" else (
                data["holds"][0]["snapshot_id"] if target == "snapshot" else data["phases"][0]["receipt"]["ticket"]["palette_id"])
            data["holds"][1]["allocations"][1]["id"] = identity
            with self.subTest(target=target), self.assertRaises(ValueError):
                verify_document(data)

    def test_task_root_is_the_two_enqueue_increments_once(self):
        for target in ("root_bytes", "root_count", "held_count", "third_party", "extra_shared_charge"):
            data = sample()
            if target == "root_bytes": data["settled"]["task_bytes"] *= 2
            elif target == "root_count": data["settled"]["task_allocations"] = 4
            elif target == "held_count": data["holds"][1]["task_allocations"] = 2
            elif target == "third_party": data["settled"]["third_party_task_bytes"] = 16
            else: data["settled"]["extra_shared_backing_bytes"] = 4096
            with self.subTest(target=target), self.assertRaises(ValueError):
                verify_document(data)

    def test_zero_or_unaccounted_settled_geometry_is_not_a_live_cohort(self):
        for key in ("live_bytes", "blocks"):
            data = sample(); data["settled"][key] += 1
            with self.subTest(key=key), self.assertRaises(ValueError):
                verify_document(data)
        data = sample(); data["holds"][0]["geometry_bytes"] = 0
        with self.assertRaisesRegex(ValueError, "zero, omitted"):
            verify_document(data)

    def test_actual_two_inflight_census_cannot_be_projected_to_one_or_idle(self):
        for key, value in (("in_flight", 1), ("in_flight", 0), ("completed", 1), ("ready", 8), ("task_bytes", 38680)):
            data = sample(); data["phases"][0]["receipt"]["worker"][key] = value
            with self.subTest(key=key, value=value), self.assertRaisesRegex(ValueError, "actual two-worker"):
                verify_document(data)

    def test_released_transient_attempts_outside_windows_are_allowed(self):
        data = sample()
        for key in ("start_attempts", "stop_attempts"):
            data["phases"][0][key] += 5
            data["phases"][1][key] += 8
        result = verify_document(data)
        self.assertEqual(result["released_outside_window_attempt_gaps"], {"before_first_finish": 7, "between_finishes": 3})
        self.assertEqual([p["render_measured_differential_bytes"] for p in result["phases"]], [0, 1920])

    def test_counter_reset_refusal_gap_and_unknown_live_gap_rejected(self):
        for target in ("counter", "refusal", "live", "historical_peak"):
            data = sample(); phase = data["phases"][1]
            if target == "counter": phase["start_attempts"] = data["phases"][0]["stop_attempts"] - 1
            elif target == "refusal": phase["start_refusals"] += 1; phase["stop_refusals"] += 1
            elif target == "live": phase["start_live"] += 1
            else: phase["receipt"]["temporary"]["observed_peak"] = 76691714
            with self.subTest(target=target), self.assertRaises(ValueError):
                verify_document(data)

    def test_gpu_ticket_and_exact_packet_transfer_survive_both_windows(self):
        for target in ("ticket", "range_charge", "packet_credit"):
            data = sample(); receipt = data["phases"][1]["receipt"]
            if target == "ticket": receipt["ticket"]["staging_generation"] += 1
            elif target == "range_charge": receipt["range"]["in_baseline"] = True
            else: receipt["range"]["transfer"]["delivery_after"]["result_credit_id"] += 10
            with self.subTest(target=target), self.assertRaises(ValueError):
                verify_document(data)

    def test_handoff_identity_geometry_and_simultaneous_credit_owners_are_exact(self):
        for target in ("missing", "job", "geometry", "credit", "credit_alias", "before_drain"):
            data = sample(); handoffs = data["retired"]["handoffs"]
            if target == "missing": handoffs.pop()
            elif target == "job": handoffs[1]["job"] = handoffs[0]["job"]
            elif target == "geometry": handoffs[1]["completion_allocations"][1]["id"] += 1
            elif target == "credit": handoffs[1]["completion_credit_bytes"] += 1
            elif target == "credit_alias": handoffs[1]["completion_credit_id"] = handoffs[0]["completion_credit_id"]
            else: data["retired"]["completed_before_drain"] = 1
            with self.subTest(target=target), self.assertRaises(ValueError):
                verify_document(data)

    def test_both_task_and_geometry_owners_and_reservations_must_retire(self):
        for key in ("task_bytes", "task_allocations", "in_flight", "completed", "live_bytes", "live_blocks",
                    "result_bytes", "snapshot_bytes", "gpu_bytes", "work_slots"):
            data = sample(); data["retired"][key] = 1
            with self.subTest(key=key), self.assertRaises(ValueError):
                verify_document(data)

    def test_file_is_one_strict_identified_trace(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / "cohort.jsonl"
            raw = (json.dumps(sample(), separators=(",", ":")) + "\n").encode()
            path.write_bytes(raw)
            self.assertEqual(verify_file(path)["input"]["sha256"], hashlib.sha256(raw).hexdigest())
            path.write_bytes(raw + raw)
            with self.assertRaises(json.JSONDecodeError): verify_file(path)
            path.write_bytes(b'{"schema":1,"schema":2}')
            with self.assertRaisesRegex(ValueError, "duplicate JSON field"): verify_file(path)


if __name__ == "__main__":
    unittest.main()
