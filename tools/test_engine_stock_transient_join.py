import copy
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from engine_stock_transient_join import BOUNDARY, verify_document, verify_file
from engine_packed_host_phases import vector_requested
from test_engine_packed_active_worker import sample as one_worker_sample


def sample():
    source = one_worker_sample()
    held = source["held"]
    for a, identity, capacity in zip(held["allocations"], (1000000, 2000000, 5000000), (1, 49152, 73728), strict=True):
        a.update(id=identity, capacity=capacity, bytes=vector_requested(capacity, a["element_bytes"]))
    held.update(snapshot_id=7000000, cross_owner=8000000, catalog=9000000, geometry_catalog=9000000,
                world_geometry=9000100, retry_owner=9000200, geometry_bytes=2261318, live_bytes=2704045,
                blocks=9, attempts=30, capture_generation=7)
    transient = {"boundary": BOUNDARY,
                 "quads": {"id": 6000000, "size": 12288, "capacity": 12288, "element_bytes": 36, "bytes": 442407},
                 "material_hash": {"id": 10000000, "entries": 1, "buckets": 8, "node_element_bytes": 96,
                                   "node_bytes": 192, "bucket_element_bytes": 16, "bucket_bytes": 128, "bytes": 320},
                 "cross_hash": {"id": 8000000, "entries": 0, "buckets": 8, "node_element_bytes": 48,
                                "node_bytes": 48, "bucket_element_bytes": 16, "bucket_bytes": 128, "bytes": 176},
                 "material_id": 65000, "material_entry": 11000000, "result_batch_size": 0,
                 "vertices_size": 49152, "indices_size": 73728}
    for index, phase in enumerate(source["phases"]):
        old_live = phase["start_live"]
        for key in ("start_live", "stop_live", "peak_live"):
            phase[key] += held["live_bytes"] - old_live
        phase["start_attempts"], phase["stop_attempts"] = ((32, 33), (35, 38))[index]
    retired = source["retired"]
    retired.update(capture_generation=7, completion_credit_id=12000000, completion_credit_bytes=2267128,
                   completion_allocations=copy.deepcopy(held["allocations"]))
    moved = {"time_ns": 160, "allocation_epoch": 7, "job": held["job"], "geometry_bytes": held["geometry_bytes"],
             "live_bytes": 2262470, "release_live_bytes": 2705197, "release_attempts": 40, "attempts": 40,
             "cross_owner": held["cross_owner"], "cross_bytes": 176, "cross_entries": 0,
             "allocations": copy.deepcopy(held["allocations"]), "result_credit_present": False,
             "task_bytes": held["task_bytes"], "task_allocations": 1}
    card = {"admission": 13000000, "mesh_workers": 1, "work_slot_limit_before": 8, "work_slot_limit_held": 8,
            "work_slot_limit_refusal": 8, "work_slot_limit_retry": 8, "work_slot_limit_after": 8,
            "running_stock": 1, "work_slots_before": 0, "work_slots_held": 1, "work_slots_after": 0,
            "per_worker_upper": 38345857}
    return {"schema": "packed-stock-transient.v1", "packed_coord": source["packed_coord"], "held": held,
            "transient": transient, "cardinality": card, "phases": source["phases"], "after_move": moved, "retired": retired}


class StockTransientJoinTest(unittest.TestCase):
    def test_named_boundary_current_owner_union_and_no_double_counts(self):
        result = verify_document(sample())
        self.assertEqual(result["status"], "PASS_SCOPED_NAMED_DENSE_STOCK_TRANSIENT_JOIN")
        self.assertEqual(result["held_live_source_bytes"], 2704045)
        self.assertEqual(result["quads_and_material_hash_bytes"], 442727)
        self.assertEqual(result["retained_shaped_bytes"], 2261318)
        phase = result["phases"][-1]
        base = phase["existing_named_cache_worker_scratch_bytes"]
        self.assertEqual(phase["same_epoch_named_live_subtotal_bytes"], base + 2704045 + 1920)
        self.assertEqual(phase["single_running_stock_source_alternative_bytes"], base + 38345857 + 73758)
        self.assertFalse(result["historical_4815312_peak_added"])
        self.assertFalse(result["cross_hash_counted_again"])
        self.assertFalse(result["inline_capture_counted_again"])
        self.assertFalse(result["unknown_full_algorithm_maximum_claimed"])
        self.assertFalse(result["individual_private_hash_node_addresses_observed"])
        self.assertFalse(result["source_is_process_cap"])

    def test_postgeometry_and_already_moved_substitutes_are_rejected(self):
        for target in ("boundary", "result_size", "live", "material_entry", "material_id"):
            d = sample()
            if target == "boundary": d["transient"]["boundary"] = "stock_postgeometry"
            elif target == "result_size": d["transient"]["result_batch_size"] = 1
            elif target == "live": d["held"]["live_bytes"] = d["held"]["geometry_bytes"]
            elif target == "material_entry": d["transient"]["material_entry"] = 0
            else: d["transient"]["material_id"] += 1
            with self.subTest(target=target), self.assertRaises(ValueError): verify_document(d)

    def test_authored_quads_and_vertex_index_sizes_are_independent(self):
        for key in ("vertices_size", "indices_size"):
            d = sample(); d["transient"][key] -= 1
            with self.subTest(key=key), self.assertRaises(ValueError): verify_document(d)
        for key in ("size", "element_bytes", "capacity", "bytes"):
            d = sample(); d["transient"]["quads"][key] -= 1
            with self.subTest(key=key), self.assertRaises(ValueError): verify_document(d)

    def test_large_vector_padding_is_derived_not_copied_from_geometry(self):
        d = sample(); d["held"]["allocations"][1]["bytes"] -= 39
        with self.assertRaisesRegex(ValueError, "capacity/address/requested"): verify_document(d)

    def test_hash_sentinel_nodes_and_buckets_are_each_required(self):
        for table in ("material_hash", "cross_hash"):
            for key in ("entries", "buckets", "node_element_bytes", "node_bytes", "bucket_element_bytes", "bucket_bytes", "bytes"):
                d = sample(); d["transient"][table][key] += 1
                with self.subTest(table=table, key=key), self.assertRaises(ValueError): verify_document(d)

    def test_cross_hash_alias_is_counted_once_and_cannot_be_missing(self):
        for target in ("owner", "bytes", "live_double", "retained_double"):
            d = sample()
            if target == "owner": d["transient"]["cross_hash"]["id"] += 1
            elif target == "bytes": d["held"]["cross_bytes"] = 0
            elif target == "live_double": d["held"]["live_bytes"] += 176
            else: d["held"]["geometry_bytes"] += 176
            with self.subTest(target=target), self.assertRaises(ValueError): verify_document(d)

    def test_current_live_and_block_census_cannot_omit_or_add_a_source_owner(self):
        for key in ("live_bytes", "geometry_bytes", "blocks"):
            d = sample(); d["held"][key] += 1
            with self.subTest(key=key), self.assertRaises(ValueError): verify_document(d)

    def test_duplicate_overlapping_geometry_and_task_shared_aliases_are_rejected(self):
        for target in ("duplicate", "overlap", "snapshot", "catalog", "map_parent", "map_entry", "packed"):
            d = sample()
            if target == "duplicate": identity = d["held"]["allocations"][0]["id"]
            elif target == "overlap": identity = d["transient"]["quads"]["id"] + 16
            elif target == "snapshot": identity = d["held"]["snapshot_id"]
            elif target == "catalog": identity = d["held"]["catalog"]
            elif target == "map_parent": identity = d["transient"]["material_hash"]["id"]
            elif target == "map_entry": identity = d["transient"]["material_entry"]
            else: identity = d["phases"][0]["receipt"]["ticket"]["palette_id"]
            d["held"]["allocations"][1]["id"] = identity
            with self.subTest(target=target), self.assertRaises(ValueError): verify_document(d)

    def test_typed_hash_parent_cannot_alias_shared_or_another_source_owner(self):
        for key in ("material_hash", "cross_hash"):
            d = sample(); d["transient"][key]["id"] = d["held"]["catalog"]
            with self.subTest(key=key), self.assertRaises(ValueError): verify_document(d)
        d = sample(); d["transient"]["material_entry"] = d["transient"]["quads"]["id"] + 16
        with self.assertRaisesRegex(ValueError, "inside an unrelated source"): verify_document(d)

    def test_task_root_capture_and_precredit_are_required_without_forged_idle(self):
        for target in ("task_count", "foreign_task", "task_bytes", "credit", "render_light", "idle", "completed"):
            d = sample()
            if target == "task_count": d["held"]["task_allocations"] = 2
            elif target == "foreign_task": d["held"]["third_party_task_bytes"] = 1
            elif target == "task_bytes": d["phases"][0]["receipt"]["worker"]["task_bytes"] += 1
            elif target == "credit": d["held"]["result_credit_present"] = True
            elif target == "render_light": d["held"]["render_light_present"] = True
            elif target == "idle": d["phases"][0]["receipt"]["worker"]["in_flight"] = 0
            else: d["phases"][0]["receipt"]["worker"]["completed"] = 1
            with self.subTest(target=target), self.assertRaises(ValueError): verify_document(d)

    def test_same_cache_context_world_frame_and_exact_ticket_required(self):
        for key in ("cache", "context", "world_epoch", "frame", "job", "staging_storage"):
            d = sample(); d["phases"][1]["receipt"][key] += 1
            with self.subTest(key=key), self.assertRaises(ValueError): verify_document(d)
        d = sample(); d["phases"][1]["receipt"]["ticket"]["readback_generation"] += 1
        with self.assertRaises(ValueError): verify_document(d)

    def test_shared_policy_generation_with_distinct_jobs_and_coordinates_is_valid(self):
        d = sample()
        self.assertEqual(d["held"]["capture_generation"], d["phases"][0]["receipt"]["capture_generation"])
        verify_document(d)
        for target in ("job", "coord", "policy_handoff"):
            d = sample()
            if target == "job": d["held"]["job"] = d["retired"]["job"] = d["phases"][0]["receipt"]["job"]
            elif target == "coord": d["packed_coord"] = d["held"]["coord"]
            else: d["retired"]["capture_generation"] += 1
            with self.subTest(target=target), self.assertRaises(ValueError): verify_document(d)

    def test_holds_and_allocation_epochs_span_both_finish_windows(self):
        for target in ("hold", "phase_epoch", "retire_epoch", "release", "move_epoch", "move_time"):
            d = sample()
            if target == "hold": d["held"]["hold_ns"] = 111
            elif target == "phase_epoch": d["phases"][1]["allocation_epoch"] += 1
            elif target == "retire_epoch": d["retired"]["allocation_epoch"] += 1
            elif target == "release": d["retired"]["release_ns"] = 140
            elif target == "move_epoch": d["after_move"]["allocation_epoch"] += 1
            else: d["after_move"]["time_ns"] = 149
            with self.subTest(target=target), self.assertRaises(ValueError): verify_document(d)

    def test_released_attempt_gaps_allowed_without_live_subtraction_or_reset(self):
        d = sample()
        for key in ("start_attempts", "stop_attempts"):
            d["phases"][0][key] += 1
            d["phases"][1][key] += 1
        self.assertEqual(verify_document(d)["released_outside_window_attempt_gaps"], {"before_first_finish": 3, "between_finishes": 2})
        for target in ("reset", "refusal", "live", "historical"):
            d = sample()
            if target == "reset": d["phases"][1]["start_attempts"] = 32
            elif target == "refusal": d["phases"][1]["start_refusals"] += 1; d["phases"][1]["stop_refusals"] += 1
            elif target == "live": d["phases"][1]["start_live"] += 1
            else: d["phases"][1]["receipt"]["temporary"]["observed_peak"] = 4815312
            with self.subTest(target=target), self.assertRaises(ValueError): verify_document(d)

    def test_source_upper_is_replacement_and_cardinality_is_qualified_single_builder(self):
        d = sample(); d["cardinality"]["mesh_workers"] = 16
        for key in list(d["cardinality"]):
            if key.startswith("work_slot_limit_"): d["cardinality"][key] = 4
        result = verify_document(d)
        card = result["parametric_single_builder"]
        self.assertEqual(card["maximum_running_stock_source_cardinality"], 4)
        self.assertEqual(card["compatible_current_work_slot_integer_upper"], 1)
        phase = result["phases"][-1]
        self.assertEqual(phase["stable_single_builder_parametric_source_alternative_bytes"], phase["existing_named_cache_worker_scratch_bytes"] + 4*38345857 + 73758)
        self.assertFalse(card["shared_roots_multiplied"])
        self.assertFalse(card["cross_world_caps_added"])

    def test_changed_or_false_worker_and_admission_cardinality_is_rejected(self):
        for key in ("mesh_workers", "admission", "per_worker_upper", "running_stock", "work_slot_limit_retry", "work_slots_held", "work_slots_before", "work_slots_after"):
            d = sample(); d["cardinality"][key] = 0 if key in ("mesh_workers", "admission", "per_worker_upper", "running_stock") else d["cardinality"][key]+1
            with self.subTest(key=key), self.assertRaises(ValueError): verify_document(d)
        d = sample(); d["cardinality"]["extra_world_cardinality"] = 8
        with self.assertRaises(ValueError): verify_document(d)

    def test_move_preserves_vectors_and_only_named_transients_retire(self):
        for target in ("allocation", "range", "transient", "credit", "task", "counter", "cross"):
            d = sample()
            if target == "allocation": d["after_move"]["allocations"][1]["id"] += 16
            elif target == "range": d["after_move"]["live_bytes"] -= 1152
            elif target == "transient": d["after_move"]["release_live_bytes"] += 1
            elif target == "credit": d["after_move"]["result_credit_present"] = True
            elif target == "task": d["after_move"]["task_bytes"] -= 1
            elif target == "counter": d["after_move"]["release_attempts"] = 37
            else: d["after_move"]["cross_owner"] += 1
            with self.subTest(target=target), self.assertRaises(ValueError): verify_document(d)

    def test_completion_and_credit_layout_and_retirement_are_exact(self):
        for target in ("allocation", "credit", "count", "live", "task", "budget", "snapshot"):
            d = sample()
            if target == "allocation": d["retired"]["completion_allocations"][1]["id"] += 1
            elif target == "credit": d["retired"]["completion_credit_bytes"] += 1
            elif target == "count": d["retired"]["completion_count"] = 0
            elif target == "live": d["retired"]["live_blocks"] = 1
            elif target == "task": d["retired"]["task_bytes"] = 1
            elif target == "budget": d["retired"]["result_bytes"] += 1
            else: d["held"]["snapshot_reservation_bytes"] += 1
            with self.subTest(target=target), self.assertRaises(ValueError): verify_document(d)

    def test_file_identity_strict_json_and_input_unchanged(self):
        with TemporaryDirectory() as directory:
            p = Path(directory)/"dense.jsonl"
            raw = (json.dumps(sample(), separators=(",", ":"))+"\n").encode()
            p.write_bytes(raw)
            self.assertEqual(verify_file(p)["input"]["sha256"], hashlib.sha256(raw).hexdigest())
            self.assertEqual(p.read_bytes(), raw)
            p.write_bytes(raw+raw)
            with self.assertRaises(json.JSONDecodeError): verify_file(p)
            p.write_bytes(b'{"schema":1,"schema":2}')
            with self.assertRaisesRegex(ValueError, "duplicate JSON field"): verify_file(p)


if __name__ == "__main__":
    unittest.main()
