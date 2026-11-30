"""Validate one running old mesh catalog A with the same storage's current B.

Typed primitive shapes derive named payload backing and the existing conservative
requested-source upper separately. No process heap or weak-control retirement is
inferred from payload expiry.
"""

import argparse
import hashlib
import json
from pathlib import Path

from engine_packed_host_phases import add, natural, no_duplicate_keys, require


ABI = {"catalog_bytes": 128, "storage_bytes": 24, "by_id_value_bytes": 304,
       "by_id_node_bytes": 320, "name_value_bytes": 40, "name_node_bytes": 56,
       "dig_value_bytes": 40, "dig_node_bytes": 56, "bucket_entry_bytes": 16,
       "types_element_bytes": 32, "text_element_bytes": 1}
OWNER_FIELDS = set("""builder definitions job submit_epoch source_revision coord snapshot_id world_geometry
worker_thread publisher_thread previous_catalog result_catalog geometry_catalog current_catalog
same_shared_owner render_light_present result_credit_present hold_ns publish_ns inspect_ns cancel_ns
release_ns idle_ns""".split())
SHAPE_FIELDS = set("""catalog block_id by_id name_to_id dig_groups types_size types_capacity definition_name
display_name name_key definition_name_value name_key_value display_fill_byte display_uniform""".split())
ROW_FIELDS = set("""catalogs storage_wrappers catalog_handles shared_owners object_bytes vector_bytes
map_value_bytes text_bytes diagnostic_bytes known_bytes unordered_extra_bytes named_payload_backing_bytes
unordered_model_supported overflow strings vector_allocations tables lists tree_tables alignment_upper_bytes
control_upper_bytes requested_source_upper_bytes source_upper_supported source_upper_overflow""".split())
RESERVATION_FIELDS = set("""work_slots snapshot_bytes result_bytes gpu_bytes task_bytes task_allocations tracked_jobs completed""".split())
RETIREMENT_FIELDS = set("""old_live_while_held old_live_after_cancel old_expired_after_idle current_alive
weak_visitor_alive late_completed late_epoch_discard_delta late_discard_delta retry_debt""".split())


def exact(value, fields, label):
    require(isinstance(value, dict) and value.keys() == fields, "missing exact " + label)


def numbers(value, excluded=()):
    for key, amount in value.items():
        if key not in excluded:
            natural(amount, key)


def table(value, entries, value_width, node_width):
    exact(value, {"entries", "buckets"}, "typed catalog table shape")
    numbers(value)
    require(value["entries"] == entries and value["buckets"] == 8, "authored catalog table entries/buckets changed")
    # Existing CatalogStorageCensus stores values in known_bytes, and the
    # node links, one sentinel and two pointer cells/bucket as extra bytes.
    return entries * value_width, add(entries * (node_width-value_width), node_width, 8*16)


def text(value, length, *, external):
    exact(value, {"size", "capacity", "external"}, "typed catalog text shape")
    natural(value["size"], "text size"); natural(value["capacity"], "text capacity")
    require(value["size"] == length and value["capacity"] >= length and value["external"] is external,
            "authored text length/storage changed")
    if not external:
        require(value["capacity"] == 15, "unsupported pinned string small-buffer capacity")
    return value["capacity"]+1 if external else 0


def catalog_shape(shape, identity, fill):
    exact(shape, SHAPE_FIELDS, "typed catalog source shape")
    numbers(shape, {"by_id", "name_to_id", "dig_groups", "definition_name", "display_name", "name_key",
                    "definition_name_value", "name_key_value", "display_uniform"})
    require(shape["catalog"] == identity and shape["block_id"] == 8
            and shape["definition_name_value"] == shape["name_key_value"] == "stone"
            and shape["display_fill_byte"] == fill and shape["display_uniform"] is True
            and shape["types_size"] == shape["types_capacity"] == 0,
            "source catalog identity/version or authored one-stone payload changed")
    by_id, by_extra = table(shape["by_id"], 1, ABI["by_id_value_bytes"], ABI["by_id_node_bytes"])
    name_id, name_extra = table(shape["name_to_id"], 1, ABI["name_value_bytes"], ABI["name_node_bytes"])
    dig, dig_extra = table(shape["dig_groups"], 0, ABI["dig_value_bytes"], ABI["dig_node_bytes"])
    texts = add(text(shape["definition_name"], 5, external=False),
                text(shape["display_name"], 4096, external=True), text(shape["name_key"], 5, external=False))
    return {"object_bytes": ABI["catalog_bytes"], "vector_bytes": 0, "map_value_bytes": add(by_id, name_id, dig),
            "text_bytes": texts, "diagnostic_bytes": 0, "unordered_extra_bytes": add(by_extra, name_extra, dig_extra),
            "strings": 3, "vector_allocations": 0, "tables": 3, "lists": 0, "tree_tables": 0}


def expected_row(shapes, wrappers):
    keys = ("object_bytes", "vector_bytes", "map_value_bytes", "text_bytes", "diagnostic_bytes", "unordered_extra_bytes",
            "strings", "vector_allocations", "tables", "lists", "tree_tables")
    row = {key: add(*(shape[key] for shape in shapes)) for key in keys}
    row["object_bytes"] = add(row["object_bytes"], wrappers * ABI["storage_bytes"])
    row.update(catalogs=len(shapes), storage_wrappers=wrappers, shared_owners=len(shapes)+wrappers,
               unordered_model_supported=True, overflow=False, source_upper_supported=True, source_upper_overflow=False)
    row["known_bytes"] = add(*(row[k] for k in ("object_bytes", "vector_bytes", "map_value_bytes", "text_bytes", "diagnostic_bytes")))
    row["named_payload_backing_bytes"] = add(row["known_bytes"], row["unordered_extra_bytes"])
    row["alignment_upper_bytes"] = add(*(row[k] for k in ("strings", "vector_allocations", "tables", "lists", "tree_tables"))) * 39
    row["control_upper_bytes"] = row["shared_owners"] * 64
    row["requested_source_upper_bytes"] = add(row["named_payload_backing_bytes"], row["alignment_upper_bytes"], row["control_upper_bytes"])
    return row


def validate_row(row, expected, label):
    exact(row, ROW_FIELDS, label + " supported census")
    flags = {"unordered_model_supported", "overflow", "source_upper_supported", "source_upper_overflow"}
    numbers(row, flags)
    require(row["unordered_model_supported"] is True and row["source_upper_supported"] is True
            and row["overflow"] is False and row["source_upper_overflow"] is False,
            label + " has unsupported or overflowing named-source layout")
    for key, amount in expected.items():
        require(row[key] == amount, f"{label} independent {key} mismatch")
    return row


def verify_document(document):
    exact(document, {"schema", "status", "layout", "owner", "rows", "reservations", "retirement"}, "running catalog join witness")
    require(document["schema"] == "catalog-running-mesh-owner-join.v1" and document["status"] == "PASS", "invalid running catalog join schema/status")
    owner, layout = document["owner"], document["layout"]
    exact(owner, OWNER_FIELDS, "running owner identity/phase")
    numbers(owner, {"coord", "same_shared_owner", "render_light_present", "result_credit_present"})
    for key in OWNER_FIELDS - {"coord", "same_shared_owner", "render_light_present", "result_credit_present"}:
        natural(owner[key], key, positive=True)
    require(isinstance(owner["coord"], list) and len(owner["coord"]) == 3
            and all(type(x) is int and -(1 << 31) <= x < (1 << 31) for x in owner["coord"]), "invalid running capture coordinate")
    require(0 < owner["worker_thread"] < (1 << 32) and 0 < owner["publisher_thread"] < (1 << 32)
            and owner["worker_thread"] != owner["publisher_thread"], "catalog census is not on the actual distinct owning worker")
    require(owner["previous_catalog"] == owner["result_catalog"] == owner["geometry_catalog"]
            and owner["previous_catalog"] != owner["current_catalog"] and owner["same_shared_owner"] is True
            and owner["render_light_present"] is False and owner["result_credit_present"] is False,
            "running A/current B catalogs, alias owner or no-light pre-credit contract changed")
    identity_roots = {owner[k] for k in ("builder", "definitions", "snapshot_id", "world_geometry", "previous_catalog", "current_catalog")}
    require(len(identity_roots) == 6, "typed catalog/storage/capture roots alias unrelated objects")
    times = [owner[k] for k in ("hold_ns", "publish_ns", "inspect_ns", "cancel_ns", "release_ns", "idle_ns")]
    require(all(a < b for a, b in zip(times, times[1:])), "stale or expired running-owner publication/census/cancellation phase")
    exact(layout, ABI.keys() | {"previous", "current"}, "pinned catalog layout and primitive shapes")
    require(all(type(layout[k]) is int and layout[k] == v for k, v in ABI.items()), "unsupported pinned catalog ABI widths")
    a = catalog_shape(layout["previous"], owner["previous_catalog"], 117)
    b = catalog_shape(layout["current"], owner["current_catalog"], 118)
    rows = document["rows"]
    exact(rows, {"previous_only", "current_only", "union", "aliases", "omitted", "final_current"}, "actual catalog union/control rows")
    old = validate_row(rows["previous_only"], expected_row([a], 0), "previous-only")
    current = validate_row(rows["current_only"], expected_row([b], 1), "current-only")
    union = validate_row(rows["union"], expected_row([a, b], 1), "union")
    aliases = validate_row(rows["aliases"], expected_row([a, b], 1), "aliases")
    omitted = validate_row(rows["omitted"], expected_row([b], 1), "omitted")
    final = validate_row(rows["final_current"], expected_row([b], 1), "final-current")
    require(old["catalog_handles"] == 1 and union["catalog_handles"] == 2
            and aliases["catalog_handles"] == 3
            and current["catalog_handles"] == omitted["catalog_handles"] == final["catalog_handles"] == 0,
            "actual typed running-result catalog edges are missing or leak into current-only rows")
    require(omitted == current == final, "omission/final census did not return exactly the same current-only binding")
    for key in ("named_payload_backing_bytes", "requested_source_upper_bytes", "known_bytes", "unordered_extra_bytes"):
        require(union[key] - current[key] == old[key], "old running catalog omission delta is not its one independent contribution")
    reservations = document["reservations"]
    exact(reservations, {"before", "held", "cancelled_while_held", "after"}, "current task/admission phases")
    for value in reservations.values():
        exact(value, RESERVATION_FIELDS, "task/admission owner census"); numbers(value)
    before, held, cancelled, after = (reservations[k] for k in ("before", "held", "cancelled_while_held", "after"))
    require(before["task_bytes"] == before["task_allocations"] == before["tracked_jobs"] == before["completed"] == 0,
            "unsupported foreign task owners contaminate the selected builder")
    require(held["work_slots"] == before["work_slots"]+1
            and held["snapshot_bytes"] == before["snapshot_bytes"]+38400
            and held["result_bytes"] == before["result_bytes"] and held["gpu_bytes"] == before["gpu_bytes"]
            and held["task_allocations"] == 1 and held["task_bytes"] >= 38400
            and held["tracked_jobs"] == 1 and held["completed"] == 0,
            "one running callable/capture is not held before result credit")
    require(all(cancelled[k] == held[k] for k in RESERVATION_FIELDS - {"tracked_jobs"})
            and cancelled["tracked_jobs"] == 0, "cancellation released the still-running callable or retained its tracked job")
    require(after == before, "running cancellation did not restore the original task/admission census")
    retirement = document["retirement"]
    exact(retirement, RETIREMENT_FIELDS, "actual weak lifetime/late-cancel retirement")
    flags = {"old_live_while_held", "old_live_after_cancel", "old_expired_after_idle", "current_alive", "weak_visitor_alive"}
    require(all(retirement[k] is True for k in flags), "payload weak expiry/current lifetime or weak-only visitor proof failed")
    numbers(retirement, flags)
    require(retirement["late_completed"] == retirement["retry_debt"] == 0
            and retirement["late_epoch_discard_delta"] == retirement["late_discard_delta"] == 1,
            "late canceled owner completed, recreated retry debt or failed exact epoch retirement")
    return {"schema": "running-mesh-catalog-join-validation.v1", "status": "PASS_SCOPED_RUNNING_MESH_A_CURRENT_B_CATALOG_JOIN",
        "builder": owner["builder"], "definitions": owner["definitions"], "job": owner["job"], "coord": owner["coord"],
        "old_catalog": owner["previous_catalog"], "current_catalog": owner["current_catalog"],
        "old_named_payload_backing_bytes": old["named_payload_backing_bytes"],
        "current_named_payload_with_wrapper_bytes": current["named_payload_backing_bytes"],
        "union_named_payload_with_wrapper_bytes": union["named_payload_backing_bytes"],
        "old_requested_source_upper_bytes": old["requested_source_upper_bytes"],
        "current_requested_source_upper_with_wrapper_bytes": current["requested_source_upper_bytes"],
        "union_requested_source_upper_with_wrapper_bytes": union["requested_source_upper_bytes"],
        "storage_wrapper_counted_once": True, "catalog_aliases_deduplicated": True, "omission_exact_old_delta": True,
        "final_current_equals_original_current_only": True, "weak_visitors_alive_after_old_payload_expiry": True,
        "exact_task_and_admission_restore": True, "named_payload_is_measured_heap": False,
        "requested_source_upper_is_process_cap": False, "weak_control_or_coallocation_freed_claimed": False,
        "source_upper_equation": "known+unordered_extra+39*(strings+vector_allocations+tables+lists+tree_tables)+64*shared_owners",
        "foreign_worker_traversal_claimed": False, "historical_peak_added": False, "full_S0_S6_complete": False,
        "open": ["other running/queued/caller roots and cross-world topology", "mixed old-field/material running roots",
                 "C06/E11 whole shared-pointee domain", "E12 coallocations/controls/driver/process memory", "original native/performance/visual/full S0-S6 matrices"]}


def verify_file(path):
    path = Path(path).resolve(); raw = path.read_bytes()
    result = verify_document(json.loads(raw, object_pairs_hook=no_duplicate_keys))
    require(path.read_bytes() == raw, "running catalog witness changed during validation")
    return {**result, "input": {"path": path.as_posix(), "sha256": hashlib.sha256(raw).hexdigest()}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path); parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = verify_file(args.input)
    except (KeyError, TypeError, ValueError, OSError) as error:
        parser.exit(1, str(error)+"\n")
    args.output.write_text(json.dumps(result, indent=2, allow_nan=False)+"\n", encoding="utf-8")


if __name__ == "__main__":
    main()
