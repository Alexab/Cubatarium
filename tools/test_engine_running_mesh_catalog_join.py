import copy
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from engine_running_mesh_catalog_join import verify_document, verify_file


def shape(identity, fill):
    return {"catalog": identity, "block_id": 8, "by_id": {"entries": 1, "buckets": 8},
            "name_to_id": {"entries": 1, "buckets": 8}, "dig_groups": {"entries": 0, "buckets": 8},
            "types_size": 0, "types_capacity": 0, "definition_name": {"size": 5, "capacity": 15, "external": False},
            "display_name": {"size": 4096, "capacity": 4096, "external": True},
            "name_key": {"size": 5, "capacity": 15, "external": False}, "definition_name_value": "stone",
            "name_key_value": "stone", "display_fill_byte": fill, "display_uniform": True}


def row(catalogs, wrappers, handles):
    # Fixed authored independent unit reference, not the verifier's function.
    known = 4569*catalogs+24*wrappers
    extra = 848*catalogs
    return {"catalogs": catalogs, "storage_wrappers": wrappers, "catalog_handles": handles,
            "shared_owners": catalogs+wrappers, "object_bytes": 128*catalogs+24*wrappers,
            "vector_bytes": 0, "map_value_bytes": 344*catalogs, "text_bytes": 4097*catalogs,
            "diagnostic_bytes": 0, "known_bytes": known, "unordered_extra_bytes": extra,
            "named_payload_backing_bytes": known+extra, "unordered_model_supported": True, "overflow": False,
            "strings": 3*catalogs, "vector_allocations": 0, "tables": 3*catalogs, "lists": 0, "tree_tables": 0,
            "alignment_upper_bytes": 234*catalogs, "control_upper_bytes": 64*(catalogs+wrappers),
            "requested_source_upper_bytes": known+extra+234*catalogs+64*(catalogs+wrappers),
            "source_upper_supported": True, "source_upper_overflow": False}


def sample():
    before = {"work_slots": 0, "snapshot_bytes": 0, "result_bytes": 0, "gpu_bytes": 0,
              "task_bytes": 0, "task_allocations": 0, "tracked_jobs": 0, "completed": 0}
    held = {**before, "work_slots": 1, "snapshot_bytes": 38400, "task_bytes": 38680, "task_allocations": 1, "tracked_jobs": 1}
    return {"schema": "catalog-running-mesh-owner-join.v1", "status": "PASS",
            "layout": {"catalog_bytes": 128, "storage_bytes": 24, "by_id_value_bytes": 304, "by_id_node_bytes": 320,
                       "name_value_bytes": 40, "name_node_bytes": 56, "dig_value_bytes": 40, "dig_node_bytes": 56,
                       "bucket_entry_bytes": 16, "types_element_bytes": 32, "text_element_bytes": 1,
                       "previous": shape(5000, 117), "current": shape(6000, 118)},
            "owner": {"builder": 1000, "definitions": 2000, "job": 3, "submit_epoch": 1, "source_revision": 1,
                      "coord": [0, 0, 0], "snapshot_id": 3000, "world_geometry": 4000, "worker_thread": 11,
                      "publisher_thread": 12, "previous_catalog": 5000, "result_catalog": 5000, "geometry_catalog": 5000,
                      "current_catalog": 6000, "same_shared_owner": True, "render_light_present": False,
                      "result_credit_present": False, "hold_ns": 100, "publish_ns": 110, "inspect_ns": 120,
                      "cancel_ns": 130, "release_ns": 140, "idle_ns": 150},
            "rows": {"previous_only": row(1, 0, 1), "current_only": row(1, 1, 0), "union": row(2, 1, 2),
                     "aliases": row(2, 1, 3), "omitted": row(1, 1, 0), "final_current": row(1, 1, 0)},
            "reservations": {"before": before, "held": held, "cancelled_while_held": {**held, "tracked_jobs": 0}, "after": copy.deepcopy(before)},
            "retirement": {"old_live_while_held": True, "old_live_after_cancel": True, "old_expired_after_idle": True,
                           "current_alive": True, "weak_visitor_alive": True, "late_completed": 0,
                           "late_epoch_discard_delta": 1, "late_discard_delta": 1, "retry_debt": 0}}


class RunningMeshCatalogJoinTest(unittest.TestCase):
    def test_independent_payload_and_source_upper_equations_and_scope(self):
        result = verify_document(sample())
        self.assertEqual(result["old_named_payload_backing_bytes"], 5417)
        self.assertEqual(result["current_named_payload_with_wrapper_bytes"], 5441)
        self.assertEqual(result["union_named_payload_with_wrapper_bytes"], 10858)
        self.assertEqual(result["old_requested_source_upper_bytes"], 5715)
        self.assertEqual(result["current_requested_source_upper_with_wrapper_bytes"], 5803)
        self.assertEqual(result["union_requested_source_upper_with_wrapper_bytes"], 11518)
        self.assertTrue(result["storage_wrapper_counted_once"])
        self.assertTrue(result["weak_visitors_alive_after_old_payload_expiry"])
        for key in ("named_payload_is_measured_heap", "requested_source_upper_is_process_cap",
                    "weak_control_or_coallocation_freed_claimed", "foreign_worker_traversal_claimed", "historical_peak_added", "full_S0_S6_complete"):
            self.assertFalse(result[key], key)

    def test_actual_text_capacity_changes_bytes_without_using_reported_totals_as_expected(self):
        d = sample(); d["layout"]["previous"]["display_name"]["capacity"] += 16
        with self.assertRaisesRegex(ValueError, "independent text_bytes"): verify_document(d)
        for name in ("previous_only", "union", "aliases"):
            for key in ("text_bytes", "known_bytes", "named_payload_backing_bytes", "requested_source_upper_bytes"):
                d["rows"][name][key] += 16
        self.assertEqual(verify_document(d)["old_named_payload_backing_bytes"], 5433)

    def test_missing_or_unsupported_abi_and_source_profile_rejected(self):
        for key in ("catalog_bytes", "storage_bytes", "by_id_value_bytes", "by_id_node_bytes", "name_node_bytes", "dig_node_bytes", "bucket_entry_bytes", "types_element_bytes"):
            d = sample(); d["layout"][key] += 1
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, "ABI widths"): verify_document(d)
        for key, value in (("unordered_model_supported", False), ("overflow", True), ("source_upper_supported", False), ("source_upper_overflow", True)):
            d = sample(); d["rows"]["union"][key] = value
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, "unsupported or overflowing"): verify_document(d)

    def test_authored_previous_and_current_version_and_names_are_pinned(self):
        for key, value in (("catalog", 6000), ("block_id", 9), ("display_fill_byte", 118),
                           ("display_uniform", False), ("definition_name_value", "other"), ("name_key_value", "other"),
                           ("types_size", 1), ("types_capacity", 1)):
            d = sample(); d["layout"]["previous"][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError): verify_document(d)

    def test_table_nodes_buckets_and_nested_empty_dig_group_are_required(self):
        for table in ("by_id", "name_to_id", "dig_groups"):
            for key in ("entries", "buckets"):
                d = sample(); d["layout"]["previous"][table][key] += 1
                with self.subTest(table=table, key=key), self.assertRaises(ValueError): verify_document(d)

    def test_external_text_and_small_buffer_layout_cannot_be_relabelled(self):
        for target in ("size", "external", "small_capacity", "short_capacity"):
            d = sample()
            if target == "size": d["layout"]["previous"]["display_name"]["size"] = 4095
            elif target == "external": d["layout"]["previous"]["display_name"]["external"] = False
            elif target == "small_capacity": d["layout"]["previous"]["name_key"]["capacity"] = 31
            else: d["layout"]["previous"]["display_name"]["capacity"] = 4095
            with self.subTest(target=target), self.assertRaises(ValueError): verify_document(d)

    def test_missing_or_double_charged_row_terms_rejected(self):
        for key in ("object_bytes", "vector_bytes", "map_value_bytes", "text_bytes", "diagnostic_bytes", "known_bytes", "unordered_extra_bytes", "named_payload_backing_bytes", "alignment_upper_bytes", "control_upper_bytes", "requested_source_upper_bytes", "strings", "tables", "shared_owners", "storage_wrappers"):
            d = sample(); d["rows"]["union"][key] += 1
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, "independent"): verify_document(d)

    def test_aliases_have_more_actual_edges_but_same_payload_and_wrapper_once(self):
        d = sample(); self.assertEqual(d["rows"]["union"]["catalog_handles"], 2)
        self.assertEqual(d["rows"]["aliases"]["catalog_handles"], 3)
        verify_document(d)
        for target in ("payload", "wrapper", "edge"):
            d = sample()
            if target == "payload": d["rows"]["aliases"]["named_payload_backing_bytes"] *= 2
            elif target == "wrapper": d["rows"]["aliases"]["storage_wrappers"] = 2
            else: d["rows"]["aliases"]["catalog_handles"] = 2
            with self.subTest(target=target), self.assertRaises(ValueError): verify_document(d)

    def test_omitted_A_cannot_pass_two_catalog_binding_and_final_is_current_only(self):
        d = sample(); d["rows"]["union"] = copy.deepcopy(d["rows"]["current_only"])
        with self.assertRaises(ValueError): verify_document(d)
        for row_name in ("omitted", "final_current"):
            d = sample(); d["rows"][row_name] = copy.deepcopy(d["rows"]["union"])
            with self.subTest(row=row_name), self.assertRaises(ValueError): verify_document(d)

    def test_same_raw_pointer_without_same_shared_owner_is_not_alias_proof(self):
        for key, value in (("same_shared_owner", False), ("result_catalog", 6000), ("geometry_catalog", 6000),
                           ("current_catalog", 5000), ("render_light_present", True), ("result_credit_present", True)):
            d = sample(); d["owner"][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError): verify_document(d)

    def test_actual_owner_thread_is_separate_and_roots_are_typed_distinct(self):
        for key, value in (("worker_thread", 12), ("worker_thread", 0), ("publisher_thread", 1 << 32),
                           ("definitions", 5000), ("job", 0), ("snapshot_id", 4000)):
            d = sample(); d["owner"][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError): verify_document(d)

    def test_census_requires_stable_publication_and_hold_until_cancelled_release(self):
        for key, value in (("publish_ns", 100), ("inspect_ns", 110), ("cancel_ns", 120), ("release_ns", 129), ("idle_ns", 140)):
            d = sample(); d["owner"][key] = value
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, "stale or expired"): verify_document(d)

    def test_one_task_and_inline_snapshot_before_credit_then_cancel_still_holds(self):
        for target, key, value in (("before", "task_bytes", 32), ("held", "work_slots", 2),
                                   ("held", "snapshot_bytes", 0), ("held", "result_bytes", 1), ("held", "task_allocations", 2),
                                   ("held", "tracked_jobs", 0), ("held", "completed", 1),
                                   ("cancelled_while_held", "task_bytes", 0), ("cancelled_while_held", "tracked_jobs", 1)):
            d = sample(); d["reservations"][target][key] = value
            with self.subTest(target=target, key=key), self.assertRaises(ValueError): verify_document(d)

    def test_admission_and_task_restore_is_exact_even_with_other_global_baseline(self):
        d = sample()
        for target in d["reservations"].values():
            target["work_slots"] += 3; target["snapshot_bytes"] += 100; target["result_bytes"] += 200; target["gpu_bytes"] += 300
        verify_document(d)
        for key in d["reservations"]["after"]:
            bad = copy.deepcopy(d); bad["reservations"]["after"][key] += 1
            with self.subTest(key=key), self.assertRaises(ValueError): verify_document(bad)

    def test_old_payload_expires_while_weak_visitor_and_current_B_remain(self):
        for key in ("old_live_while_held", "old_live_after_cancel", "old_expired_after_idle", "current_alive", "weak_visitor_alive"):
            d = sample(); d["retirement"][key] = False
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, "weak expiry"): verify_document(d)

    def test_no_late_result_or_retry_and_exact_epoch_discard(self):
        for key, value in (("late_completed", 1), ("retry_debt", 1), ("late_epoch_discard_delta", 0), ("late_discard_delta", 2)):
            d = sample(); d["retirement"][key] = value
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, "late canceled"): verify_document(d)

    def test_strict_schema_numeric_types_and_overflow_fail_closed(self):
        for target in ("extra_owner", "missing_row", "bool_number", "huge_capacity"):
            d = sample()
            if target == "extra_owner": d["owner"]["strong_mirror"] = 123
            elif target == "missing_row": d["rows"].pop("aliases")
            elif target == "bool_number": d["rows"]["union"]["known_bytes"] = True
            else: d["layout"]["previous"]["display_name"]["capacity"] = (1 << 64)-1
            with self.subTest(target=target), self.assertRaises(ValueError): verify_document(d)

    def test_file_hash_duplicate_json_and_preserved_input(self):
        with TemporaryDirectory() as directory:
            p = Path(directory)/"join.json"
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
