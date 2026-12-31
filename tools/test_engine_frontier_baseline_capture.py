"""Offline controls only: the launcher below copies authored synthetic receipts."""

from datetime import datetime, timedelta, timezone
import json
from pathlib import Path
import shutil
import unittest

import test_engine_frontier_performance as fixtures
from engine_frontier_baseline_capture import (
    CONTEXT_ARTIFACT, CONTEXT_SCHEMA, RUN_ARTIFACT, capture, context_hash,
    file_hash, verify_capture,
)


class BaselineCaptureTest(unittest.TestCase):
    def setUp(self):
        self.fixture = fixtures.FrontierPerformanceTest()
        self.fixture.setUp()
        self.addCleanup(self.fixture.doCleanups)
        self.freeze = self.fixture.freeze
        self.archive = self.freeze.parent / "captured"
        self.context_path = self.freeze.parent / "context.json"
        self.calls = []
        self.context = dict(
            schema=CONTEXT_SCHEMA, matrix_freeze_sha256=file_hash(self.freeze),
            host=dict(host_id="declared test host", cpu="CPU", gpu="GPU", memory_bytes=1024,
                      storage_profile="declared volume", power_profile="declared mode"),
            cache_protocol="declared saved-world preparation", runtime_cache_mode="warm",
            warm_protocol="existing save", diagnostic_profile=dict(
                environment={"CUBA_FLIGHT_CAPTURE_DIR": "<archive capture directory>",
                             "CUBA_FLIGHT_CAPTURE_INTERVAL_SEC": "10"},
                frame_perf_enabled=True, host_resource_sampling_enabled=False,
                period_warmup_stamp=False, period_warmup_protocol=None, perf_schema="perf_jsonl.v2"))
        self.save_context()
        self.fixture.approval.unlink()  # No budget/approval is needed to observe a baseline.

    def save_context(self):
        fixtures.write(self.context_path, self.context)

    def launcher(self, world, archive, **options):
        self.calls.append((world, options))
        self.assertFalse(archive.exists())
        self.assertTrue(archive.with_name(archive.name + "-prelaunch.json").is_file())
        shutil.copytree(self.fixture.baseline, archive,
                        ignore=shutil.ignore_patterns(RUN_ARTIFACT))
        return {"status": "UNTESTED"}  # Aggregate performance/visual acceptance is untouched.

    def run_capture(self, change=None, ticks=(0, 1, 2)):
        base = datetime(2026, 11, 30, tzinfo=timezone.utc)
        times = iter(base + timedelta(seconds=n) for n in ticks)

        def launch(world, archive, **options):
            result = self.launcher(world, archive, **options)
            if change:
                change(archive)
            return result

        return capture(self.freeze, self.context_path, self.archive,
                       launch=launch, clock=lambda: next(times))

    def require_reason(self, verdict, reason, status="FAIL"):
        self.assertEqual((verdict["status"], verdict["reason"]), (status, reason))
        self.assertFalse(verdict["baseline_qualified"])
        self.assertEqual(verdict["matrix_performance_component"], "UNTESTED")

    def rewrite_record(self, change):
        record_path = self.archive / CONTEXT_ARTIFACT
        fixtures.mutate(record_path, change)
        digest = file_hash(record_path)
        fixtures.mutate(self.archive / RUN_ARTIFACT, lambda receipt: (
            receipt.update(prelaunch_context_sha256=digest),
            receipt["artifact_sha256"].update({CONTEXT_ARTIFACT: digest})))

    def test_qualifies_without_budget_and_preserves_original_verdict(self):
        verdict = self.run_capture()
        self.assertEqual(verdict["status"], "PASS")
        self.assertTrue(verdict["baseline_qualified"])
        self.assertEqual(verdict["candidate_comparison"], "OPEN")
        self.assertEqual(verdict["matrix_performance_component"], "UNTESTED")
        self.assertEqual(self.calls, [("World_261", dict(
            fly_seconds=300, stop_seconds=20, idle_seconds=5, yaw=180, pitch=-25,
            minimum_chunks=8, process_timeout=600, render_distance=4))])
        self.assertEqual((self.archive / "smoke-verdict.json").read_bytes(),
                         (self.fixture.baseline / "smoke-verdict.json").read_bytes())
        receipt = json.loads((self.archive / RUN_ARTIFACT).read_text(encoding="utf-8"))
        self.assertNotIn("approval_sha256", receipt)
        self.assertNotIn("approved_by", receipt)
        self.assertEqual(receipt["artifact_sha256"]["logs/perf_baseline.jsonl"],
                         file_hash(self.archive / "logs/perf_baseline.jsonl"))
        self.assertEqual(verify_capture(self.freeze, self.archive), verdict)

    def test_missing_host_fields_refuse_before_launcher(self):
        original = self.context["host"].copy()
        for field in original:
            with self.subTest(field=field):
                self.context["host"] = original.copy()
                self.context["host"].pop(field)
                self.save_context()
                verdict = self.run_capture()
                self.require_reason(verdict, "missing_host_identity:" + field, "UNTESTED")
        self.assertEqual(self.calls, [])

    def test_unknown_or_missing_cache_protocol_refuse_before_launcher(self):
        self.context["cache_protocol"] = " "
        self.save_context()
        self.require_reason(self.run_capture(), "missing_cache_protocol", "UNTESTED")
        self.context["cache_protocol"] = "declared"
        self.context["runtime_cache_mode"] = "unknown"
        self.save_context()
        self.require_reason(self.run_capture(), "undeclared_cache_mode", "UNTESTED")
        self.assertEqual(self.calls, [])

    def test_missing_warm_procedure_refuses_before_launcher(self):
        self.context["warm_protocol"] = None
        self.save_context()
        self.require_reason(self.run_capture(), "missing_warm_protocol", "UNTESTED")
        self.assertEqual(self.calls, [])

    def test_wrong_freeze_refuses_before_launcher(self):
        self.context["matrix_freeze_sha256"] = "0" * 64
        self.save_context()
        self.require_reason(self.run_capture(), "context_freeze_mismatch")
        self.assertEqual(self.calls, [])

    def test_diagnostic_types_are_predeclared(self):
        self.context["diagnostic_profile"]["host_resource_sampling_enabled"] = 0
        self.save_context()
        self.require_reason(self.run_capture(), "invalid_diagnostic_profile")
        self.assertEqual(self.calls, [])

    def test_existing_archive_is_never_sealed_retroactively(self):
        self.archive.mkdir()
        (self.archive / "existing").write_bytes(b"retained")
        self.require_reason(self.run_capture(), "archive_already_exists")
        self.assertEqual(self.calls, [])
        self.assertEqual((self.archive / "existing").read_bytes(), b"retained")

    def test_existing_prelaunch_receipt_is_not_overwritten(self):
        sidecar = self.archive.with_name(self.archive.name + "-prelaunch.json")
        sidecar.write_bytes(b"retained")
        self.require_reason(self.run_capture(), "prelaunch_already_exists")
        self.assertEqual(sidecar.read_bytes(), b"retained")
        self.assertEqual(self.calls, [])

    def test_context_cannot_be_replaced_after_launch(self):
        def change(_):
            self.context["host"]["cpu"] = "after the run"
            self.save_context()
        self.require_reason(self.run_capture(change), "context_changed_during_capture")
        self.assertFalse((self.archive / RUN_ARTIFACT).exists())

    def test_freeze_cannot_change_during_launch(self):
        self.require_reason(self.run_capture(lambda _: fixtures.mutate(
            self.freeze, lambda freeze: freeze.update(note="after the run"))),
            "freeze_changed_during_capture")

    def test_prelaunch_sidecar_cannot_change_during_launch(self):
        self.require_reason(self.run_capture(lambda _: self.archive.with_name(
            self.archive.name + "-prelaunch.json").write_bytes(b"replaced")),
            "prelaunch_changed_during_capture")

    def test_reversed_clock_preserves_unqualified_capture(self):
        self.require_reason(self.run_capture(ticks=(2, 1, 3)), "context_not_prelaunch")
        self.assertTrue((self.archive / RUN_ARTIFACT).is_file())

    def test_unknown_actual_cache_is_not_relabelled(self):
        self.require_reason(self.run_capture(lambda archive: fixtures.mutate(
            archive / "legacy-gates.json", lambda legacy:
            legacy["run_manifest"].update(cold_warm_mode="unknown"))),
            "missing_runtime_cache_mode", "UNTESTED")
        receipt = json.loads((self.archive / RUN_ARTIFACT).read_text(encoding="utf-8"))
        self.assertNotIn("cold_warm_mode", receipt)
        legacy = json.loads((self.archive / "legacy-gates.json").read_text(encoding="utf-8"))
        self.assertEqual(legacy["run_manifest"]["cold_warm_mode"], "unknown")

    def test_known_actual_cache_must_match_predeclared_mode(self):
        self.context.update(runtime_cache_mode="cold", warm_protocol=None)
        self.save_context()
        self.require_reason(self.run_capture(), "predeclared_runtime_cache_mismatch")

    def test_actual_diagnostics_must_match_predeclared_load(self):
        self.require_reason(self.run_capture(lambda archive: fixtures.mutate(
            archive / "legacy-gates.json", lambda legacy:
            legacy["run_manifest"].update(host_resource_sampling_enabled=True))),
            "predeclared_diagnostic_mismatch")

    def test_missing_required_artifact_is_not_filled_from_old_run(self):
        self.require_reason(self.run_capture(lambda archive:
            (archive / "diagnostic_bot.jsonl").unlink()), "missing:diagnostic_bot.jsonl", "UNTESTED")

    def test_changed_archive_bytes_fail_offline_verification(self):
        self.assertEqual(self.run_capture()["status"], "PASS")
        (self.archive / "logs/perf_baseline.jsonl").write_bytes(b"changed\n")
        self.require_reason(verify_capture(self.freeze, self.archive),
                            "artifact_hash_mismatch:logs/perf_baseline.jsonl")

    def test_rehashed_postlaunch_declaration_is_still_rejected(self):
        self.assertEqual(self.run_capture()["status"], "PASS")
        self.rewrite_record(lambda record: record.update(declared_at_utc="2026-12-01T00:00:00Z"))
        self.require_reason(verify_capture(self.freeze, self.archive), "context_not_prelaunch")

    def test_receipt_host_cannot_replace_declaration(self):
        self.assertEqual(self.run_capture()["status"], "PASS")
        fixtures.mutate(self.archive / RUN_ARTIFACT, lambda receipt:
                        receipt["host"].update(host_id="different host"))
        self.require_reason(verify_capture(self.freeze, self.archive), "capture_context_substituted")

    def test_current_runner_shape_works_without_rewriting_it(self):
        def change(archive):
            route = json.loads((archive / "bot-route.json").read_text(encoding="utf-8"))
            route.update(movement_mode="fly", record_replay=False)
            self.fixture.set_bot_route(archive, route)
            # The reused synthetic helper writes an old receipt; actual runner does not.
            (archive / RUN_ARTIFACT).unlink()
        self.assertEqual(self.run_capture(change)["status"], "PASS")
        route = json.loads((self.archive / "bot-route.json").read_text(encoding="utf-8"))
        self.assertEqual((route["movement_mode"], route["record_replay"]), ("fly", False))

    def test_actual_backend_cannot_be_weakened_by_capture_only_status(self):
        self.require_reason(self.run_capture(lambda archive: fixtures.mutate(
            archive / "legacy-gates.json", lambda legacy:
            legacy["metrics"].update(backend_mesher_mode="cpu"))),
            "frontier_actual_backend_mismatch")


if __name__ == "__main__":
    unittest.main()
