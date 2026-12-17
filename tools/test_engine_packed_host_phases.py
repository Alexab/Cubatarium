import copy
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from engine_packed_host_phases import (
    PHASE_UPPERS, allocation, named_phase_upper, read_rows, unique_allocations,
    vector_requested, verify_inputs, verify_samples,
)


class PackedHostSourceTermsTest(unittest.TestCase):
    def test_named_source_alternatives_preserve_the_preregistered_subtotals(self):
        self.assertEqual(named_phase_upper("kick", "ring_full", 8), 88867)
        self.assertEqual(named_phase_upper("kick", "ready", 7), 359281)
        self.assertEqual(named_phase_upper("rle", "ready", 8), 162625)
        self.assertEqual(named_phase_upper("histogram", "ready", 8), 121697)

    def test_capacity_request_uses_the_existing_release_allocation_model(self):
        self.assertEqual(vector_requested(1024, 2), 2048)
        self.assertEqual(vector_requested(255, 16), 4080)
        self.assertEqual(vector_requested(256, 16), 4135)
        self.assertEqual(allocation(1234, 1024, 2, 2048, "palette"), (1234, 2048))
        for values in ((1234, 1024, 2, 2049), (0, 1024, 2, 2048), (1234, 0, 2, 0)):
            with self.subTest(values=values), self.assertRaisesRegex(ValueError, "capacity/address"):
                allocation(*values, "palette")

    def test_duplicate_backing_and_impossible_leases_are_rejected(self):
        with self.assertRaisesRegex(ValueError, "duplicate live allocation"):
            unique_allocations([(100, 2048), (100, 2048)])
        for operation, outcome, leases in (("kick", "ready", 8), ("rle", "ready", 0),
                                           ("rle", "ring_full", 8), ("kick", "ready", 9),
                                           ("kick", "ready", True)):
            with self.subTest(operation=operation, outcome=outcome, leases=leases):
                with self.assertRaises(ValueError):
                    named_phase_upper(operation, outcome, leases)


def palette(index, *, candidate=False, seeded=True):
    return {"id": 20000 if candidate else 1000 + 64 * index, "bytes": 2048,
            "capacity": 1024, "element_bytes": 2, "index": index, "generation": 4 if candidate else index + 1,
            "in_baseline": candidate, "baseline_term": "gpu_pending" if candidate else "outside",
            "seed_staging_index": 19 if candidate and seeded else -1 if candidate else index,
            "seed_staging_generation": 7 if candidate and seeded else 0 if candidate else index + 1}


def sample(operation="rle", *, job=101, kick=False):
    palettes = [palette(7, candidate=True, seeded=not kick)]
    if kick:
        palettes = [palette(index) for index in range(7)] + palettes
    return {"schema": "packed-host-phase.v1", "sequence": 1, "pipeline": 11, "context": 12,
            "readback_storage": 13, "staging_allocator": 14, "staging_storage": 15,
            "cache": 16, "world_epoch": 4, "frame": 22, "job": job, "capture_generation": 7,
            "sample_stack_bytes": 4096, "pipeline_sample_bytes": 128, "palette_sample_bytes": 40,
            "observer_tls_bytes": 16, "recorder_stack_bytes": 65536,
            "operation": operation, "outcome": "allocation_deferred", "scratch_bytes": 72483,
            "leases_before": len(palettes), "leases_after": len(palettes), "palettes": palettes,
            "baseline": {"published": 7944, "awaiting": 6359, "returned": 0, "synchronous_delivery": 0,
                         "packed_delivery": 39128, "gpu_pending": 80096, "capture_cache": 38879},
            "worker": {"id": 31, "in_flight": 0, "completed": 0, "slots": 500,
                       "ready": 0, "inactive": 96, "task_bytes": 0, "task_allocator": 24,
                       "job_bytes": 128, "retry_bytes": 128},
            "local_packet": {"present": False, "bytes": 0, "in_baseline": False,
                             "cross_owner": 0, "cross_bytes": 0, "result_credit": 0,
                             "gpu_credit": 0, "credit_bytes": 0},
            "temporary": {"upper": PHASE_UPPERS[operation], "measured": True,
                          "observed_peak": 0, "refusals": 1, "max_request": 512},
            "ticket": {"staging_index": 19, "staging_generation": 7, "readback_index": 7,
                       "readback_generation": 4, "palette_id": 20000, "palette_bytes": 2048,
                       "palette_capacity": 1024},
            "range": {"id": 0, "bytes": 0, "capacity": 0, "element_bytes": 16,
                      "in_baseline": False, "delivery_id": 0, "delivery_bytes": 0,
                      "delivery_baseline_term": "packed_delivery", "delivery_baseline_bytes": 0,
                      "delivery_palette_id": 0, "delivery_palette_bytes": 0,
                      "published_id": 900, "published_bytes": 512, "transfer": None}}


def transfer_receipt():
    # Actual retained source profile: a pending packet and a pre-existing empty
    # destination map. Widths/IDs remain separate; no constant48 delta is used.
    pending = {"bytes": 2272, "cross_entries": 0, "cross_bytes": 176,
               "palette_id": 20000, "palette_bytes": 2048, "palette_capacity": 1024,
               "result_credit_id": 60001, "result_credit_bytes": 24,
               "gpu_credit_id": 60002, "gpu_credit_bytes": 24}
    empty = {**pending, "bytes": 176, "palette_id": 0, "palette_bytes": 0, "palette_capacity": 0,
             "result_credit_id": 0, "result_credit_bytes": 0, "gpu_credit_id": 0, "gpu_credit_bytes": 0}
    return {"delivery_owner": 40000, "pending_count_before": 1, "pending_count_after": 0,
            "queue_bytes_before": 77824, "queue_bytes_after": 77824, "gpu_pending_after": 77824,
            "delivery_range_bytes_before": 0, "pending_before": pending,
            "delivery_before": empty, "delivery_after": copy.deepcopy(pending)}


def phases(operation="rle", *, job=101, kick=False, ring_full=False):
    refused = sample(operation, job=job, kick=kick)
    ready = copy.deepcopy(refused)
    ready.update(sequence=2, outcome="ready", leases_after=ready["leases_before"] - 1)
    ready["temporary"].update(refusals=0, observed_peak=None if kick else 1920,
                              measured=not kick, max_request=0 if kick else 1152)
    ready["range"].update(id=50000, bytes=1152, capacity=72, delivery_id=50000, delivery_bytes=1152,
                          delivery_baseline_bytes=42376, delivery_palette_id=20000, delivery_palette_bytes=2048,
                          transfer=transfer_receipt())
    result = [refused, ready]
    if kick:
        admitted = copy.deepcopy(refused)
        admitted.update(sequence=1, operation="kick", outcome="ready", leases_before=7, leases_after=8)
        admitted["palettes"] = admitted["palettes"][:7]
        admitted["baseline"]["gpu_pending"] = 77824
        admitted["local_packet"].update(present=True, bytes=224, cross_owner=30000,
                                        cross_bytes=176, result_credit=60001, gpu_credit=60002, credit_bytes=48)
        admitted["temporary"].update(upper=272462, measured=True, observed_peak=10000,
                                     refusals=0, max_request=8192)
        refused["sequence"], ready["sequence"] = 2, 3
        result.insert(0, admitted)
    if ring_full:
        denied = copy.deepcopy(refused)
        denied.update(sequence=3, operation="kick", outcome="ring_full")
        denied["temporary"].update(upper=0, measured=True, observed_peak=0, refusals=0, max_request=0)
        denied["ticket"].update(staging_index=20, staging_generation=8, readback_index=-1,
                                 readback_generation=0, palette_id=0, palette_bytes=0, palette_capacity=0)
        ready["sequence"] = 4
        result.insert(-1, denied)
    return result


class PackedHostCompositionTest(unittest.TestCase):
    def test_complete_named_profile_and_idle_worker_backing(self):
        rows = phases() + phases("histogram", job=102) + phases(job=103, kick=True, ring_full=True)
        result = verify_samples(rows)
        self.assertEqual(result["job_groups"], 3)
        self.assertEqual(result["source_named_per_pipeline_max_bytes"], 359281)
        self.assertFalse(result["source_max_is_process_or_world_cap"])
        self.assertFalse(result["active_workers_composed"])
        self.assertEqual(result["unmeasured_successful_retries"], 1)
        for row in result["samples"]:
            self.assertEqual(row["same_phase_joined_requested_upper_bytes"],
                             sum(row["baseline"].values()) + 876 + 72483
                             + row["unrepresented_leased_palette_bytes"]
                             + row["local_packet"]["bytes"] + row["temporary"]["upper"])
            self.assertEqual(row["finished_range_additional_retained_charge_bytes"], 0)

    def test_existing_palette_is_not_added_again_and_external_seven_are(self):
        initial = verify_samples(phases(), require_coverage=False)["samples"][0]
        self.assertEqual(initial["unrepresented_leased_palette_bytes"], 0)
        kick = verify_samples(phases(kick=True), require_coverage=False)["samples"][0]
        self.assertEqual(kick["unrepresented_leased_palette_bytes"], 7 * 2048)
        self.assertEqual(kick["unrepresented_local_packet_bytes"], 224)

    def test_duplicate_palette_address_or_slot_and_wrong_capacity_are_rejected(self):
        for key, value in (("id", 1000), ("index", 0), ("capacity", 1023)):
            rows = phases(kick=True)
            rows[0]["palettes"][1][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                verify_samples(rows, require_coverage=False)

    def test_credited_palette_requires_its_existing_owner_bytes(self):
        rows = phases()
        rows[0]["baseline"]["gpu_pending"] = 2047
        with self.assertRaisesRegex(ValueError, "credited palette"):
            verify_samples(rows, require_coverage=False)

    def test_wrong_job_context_frame_and_storage_generations_are_rejected(self):
        for key in ("job", "pipeline", "cache", "context", "frame", "world_epoch", "capture_generation",
                    "readback_storage", "staging_allocator", "staging_storage"):
            rows = phases()
            rows[-1][key] += 1
            with self.subTest(key=key), self.assertRaises(ValueError):
                verify_samples(rows, require_coverage=False)
        for key in ("staging_index", "staging_generation", "readback_generation", "palette_id"):
            rows = phases()
            rows[-1]["ticket"][key] += 1
            with self.subTest(ticket_key=key), self.assertRaises(ValueError):
                verify_samples(rows, require_coverage=False)

    def test_both_temporaries_wrong_upper_and_ninth_preparation_are_rejected(self):
        for changes in ({"kick_upper": 272462}, {"upper": 272462 + 73758},
                        {"observed_peak": 73759}, {"measured": False, "observed_peak": 0}):
            rows = phases()
            rows[0]["temporary"].update(changes)
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                verify_samples(rows, require_coverage=False)
        rows = phases(kick=True, ring_full=True)
        rows[-2]["temporary"]["observed_peak"] = 1
        with self.assertRaises(ValueError):
            verify_samples(rows, require_coverage=False)

    def test_local_pass_a_children_cannot_be_omitted_or_counted_in_baseline(self):
        for changes in ({"bytes": 48}, {"in_baseline": True}, {"gpu_credit": 60001}):
            rows = phases(kick=True)
            rows[0]["local_packet"].update(changes)
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                verify_samples(rows, require_coverage=False)
        rows = phases(kick=True)
        rows[0]["local_packet"] = sample()["local_packet"]
        with self.assertRaisesRegex(ValueError, "omitted the moved local"):
            verify_samples(rows, require_coverage=False)

    def test_range_move_does_not_permit_double_charge_or_new_identity(self):
        for changes in ({"in_baseline": True}, {"delivery_bytes": 2304},
                        {"delivery_baseline_bytes": 43528}, {"delivery_id": 50001},
                        {"id": 900, "delivery_id": 900}):
            rows = phases()
            rows[-1]["range"].update(changes)
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                verify_samples(rows, require_coverage=False)

    def test_actual_pending_packet_transfer_reconstructs_both_owner_terms(self):
        rows = phases()
        proof = verify_samples(rows, require_coverage=False)["samples"][-1]["range_transfer_composition"]
        self.assertEqual(proof["pending_source_before_bytes"], 80096)
        self.assertEqual(proof["pending_source_after_bytes"], 77824)
        self.assertEqual(proof["moved_packet_bytes"], 2272)
        self.assertEqual(proof["replaced_delivery_packet_bytes"], 176)
        self.assertEqual(proof["delivery_after_bytes"], 42376)
        self.assertEqual(proof["new_range_bytes_counted_once"], 1152)
        # Erasing the sole source packet can retire deque backing; its actual
        # post-erase container contribution is checked rather than held equal.
        rows[-1]["range"]["transfer"].update(queue_bytes_after=77000, gpu_pending_after=77000)
        self.assertEqual(verify_samples(rows, require_coverage=False)["samples"][-1]
                         ["range_transfer_composition"]["pending_source_after_bytes"], 77000)

    def test_transfer_child_identity_omissions_duplicates_and_container_mismatch_reject(self):
        mutations = [
            ("pending_before", "cross_bytes", 0), ("delivery_after", "cross_bytes", 352),
            ("pending_before", "palette_bytes", 0), ("delivery_after", "palette_id", 20001),
            ("pending_before", "result_credit_bytes", 0), ("delivery_after", "gpu_credit_bytes", 48),
            ("delivery_after", "result_credit_id", 60003), ("delivery_before", "bytes", 0),
            (None, "queue_bytes_before", 77825), (None, "gpu_pending_after", 77823),
            (None, "pending_count_after", 1), (None, "delivery_range_bytes_before", 1152),
        ]
        for packet, key, value in mutations:
            rows = phases()
            transfer = rows[-1]["range"]["transfer"]
            (transfer[packet] if packet else transfer)[key] = value
            with self.subTest(packet=packet, key=key), self.assertRaises(ValueError):
                verify_samples(rows, require_coverage=False)

    def test_only_idle_worker_profile_is_accepted_but_retained_bytes_are_counted(self):
        for key in ("in_flight", "completed"):
            rows = phases()
            rows[0]["worker"][key] = 1
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, "idle worker"):
                verify_samples(rows, require_coverage=False)
        base = verify_samples(phases(), require_coverage=False)["samples"][0]
        rows = phases()
        rows[0]["worker"]["task_bytes"] = 17
        changed = verify_samples(rows, require_coverage=False)["samples"][0]
        self.assertEqual(changed["same_phase_joined_requested_upper_bytes"],
                         base["same_phase_joined_requested_upper_bytes"] + 17)

    def test_observer_stack_is_recorded_separately_from_requested_heap(self):
        base = verify_samples(phases(), require_coverage=False)
        rows = phases()
        rows[0]["recorder_stack_bytes"] *= 2
        changed = verify_samples(rows, require_coverage=False)
        self.assertEqual(base["samples"][0]["same_phase_joined_requested_upper_bytes"],
                         changed["samples"][0]["same_phase_joined_requested_upper_bytes"])
        self.assertFalse(changed["observer_storage_counted_as_requested_heap"])

    def test_unmeasured_success_is_not_invented_from_an_old_peak(self):
        rows = phases(kick=True)
        result = verify_samples(rows, require_coverage=False)
        self.assertIsNone(result["samples"][-1]["temporary"]["observed_peak"])
        rows = phases()
        rows[-1]["temporary"].update(measured=False, observed_peak=None, max_request=0)
        with self.assertRaisesRegex(ValueError, "no actual successful measurement"):
            verify_samples(rows, require_coverage=False)

    def test_raw_driver_lines_and_duplicate_json_field_control(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / "driver.log"
            row = sample()
            path.write_text('driver output\n2: '+json.dumps(row, separators=(",", ":"))+'\n', encoding="utf-8")
            self.assertEqual(read_rows(path), [row])
            path.write_text('{"job":1,"job":2}', encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "duplicate JSON field"):
                read_rows(path)

    def test_localized_cp1251_log_header_does_not_decode_as_phase_json(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / "localized-driver.log"
            row = sample()
            header = "Завершение проверки CTest\n".encode("cp1251")
            body = json.dumps(row, separators=(",", ":")).encode("utf-8")
            path.write_bytes(header + b"2: " + body + b"\n")
            self.assertEqual(read_rows(path), [row])

    def test_phase_json_body_and_pure_json_encoding_remain_strict(self):
        with TemporaryDirectory() as directory:
            path = Path(directory) / "malformed-driver.log"
            body = json.dumps(sample(), separators=(",", ":")).encode("utf-8")
            for corrupted in (body.replace(b'"operation":"rle"', b'"operation":"rle\xff"'),
                              body.replace(b'"leases_before":1', b'"leases_before":')):
                with self.subTest(corrupted=corrupted):
                    path.write_bytes("Заголовок\n".encode("cp1251") + body + b"\n2: " + corrupted)
                    with self.assertRaises((UnicodeDecodeError, json.JSONDecodeError)):
                        read_rows(path)
            path.write_bytes(b'{"samples":["\xff"]}')
            with self.assertRaises(UnicodeDecodeError):
                read_rows(path)

    def test_separate_complete_traces_namespace_identical_process_local_ids(self):
        with TemporaryDirectory() as directory:
            ordinary, histogram = Path(directory) / "ordinary.jsonl", Path(directory) / "histogram.jsonl"
            ordinary.write_text("\n".join(json.dumps(row, separators=(",", ":"))
                                          for row in phases(kick=True, ring_full=True)) + "\n", encoding="utf-8")
            # The second process reuses every scalar ID, including job101 and
            # sequence1/2. Only the actual source path/hash identifies its trace.
            histogram.write_text("\n".join(json.dumps(row, separators=(",", ":"))
                                           for row in phases("histogram")) + "\n", encoding="utf-8")
            result = verify_inputs([ordinary, histogram])
            self.assertEqual(result["input_trace_count"], 2)
            self.assertEqual(result["job_groups"], 2)
            self.assertEqual({row["job"] for row in result["samples"]}, {101})
            self.assertEqual(len({(row["source_trace"]["path"], row["source_trace"]["sha256"])
                                  for row in result["samples"]}), 2)
            maxima = [profile["observed_joined_source_upper_max_bytes"] for profile in result["input_profiles"]]
            self.assertEqual(result["observed_joined_source_upper_max_bytes"], max(maxima))
            self.assertNotEqual(result["observed_joined_source_upper_max_bytes"], sum(maxima))
            self.assertFalse(result["cross_trace_memory_sums_claimed"])

    def test_kick_and_finish_from_separate_traces_cannot_supply_each_others_identity(self):
        with TemporaryDirectory() as directory:
            kick_file, finish_file = Path(directory) / "kick.json", Path(directory) / "finish.json"
            rows = phases(kick=True)
            # Flattening creates a coherent-looking job, precisely the unsafe
            # inference being tested. Neither file contains its full job proof.
            self.assertEqual(verify_samples(rows, require_coverage=False)["job_groups"], 1)
            kick_file.write_text(json.dumps(rows[:1]), encoding="utf-8")
            finish_file.write_text(json.dumps(rows[1:]), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "exact refused and restored Finish"):
                verify_inputs([kick_file, finish_file])

    def test_missing_required_phase_coverage_is_not_a_complete_profile(self):
        with self.assertRaisesRegex(ValueError, "coverage is incomplete"):
            verify_samples(phases())
        with self.assertRaisesRegex(ValueError, "no packed host"):
            verify_samples([])


if __name__ == "__main__":
    unittest.main()
