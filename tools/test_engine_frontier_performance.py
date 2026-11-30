import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from engine_frontier_performance import METRIC, evaluate, file_hash


def write(path, payload):
    path.write_text(json.dumps(payload) + "\n", encoding="utf-8")


def mutate(path, callback):
    payload = json.loads(path.read_text(encoding="utf-8"))
    callback(payload)
    write(path, payload)


class FrontierPerformanceTest(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        folder = Path(temp.name)
        self.freeze = folder / "matrix.json"
        self.approval = folder / "approval.json"
        self.baseline = folder / "baseline"
        self.candidate = folder / "candidate"
        for path in (self.baseline, self.candidate):
            self.make_archive(path)
        write(self.freeze, {
            "schema": "engine-s6-05-matrix-freeze.v1",
            "core_runtime_config_sha256": file_hash(self.baseline / "config.original.json"),
            "approved_core_rows": [{
                "id": "frontier", "seed": 3940561794, "save": "World_261",
                "save_sha256": "c" * 64, "timeout_wall_seconds": 600,
                "run_options": {"render_distance": 4, "idle_seconds": 5, "stop_seconds": 20,
                                "fly_seconds": 300, "minimum_chunks": 8},
                "route": {"requested_yaw": 180, "requested_pitch": -25,
                          "saved_or_prepared_eye": [21, 68, 51],
                          "waypoints_relative_to_start": [[0, 6, 0], [-176, 6, 0]]},
            }],
        })
        write(self.approval, {
            "schema": "engine-frontier-performance-approval.v1",
            "metric": METRIC, "approved_by": "fixture owner", "approved_at_utc": "2026-11-21T13:30:00Z",
            "matrix_freeze_sha256": file_hash(self.freeze),
            "baseline_run_sha256": file_hash(self.baseline / "performance-run.json"),
            "maximum_ms": 65, "maximum_baseline_ratio": 1.2, "minimum_steady_periods": 10,
        })
        self.approval_hash = file_hash(self.approval)
        self.update_receipt(self.candidate, approval_sha256=self.approval_hash)

    def make_archive(self, archive):
        (archive / "logs").mkdir(parents=True)
        baseline = archive == self.baseline
        world = "EngineSmoke_" + archive.name
        source = ("1" if baseline else "2") * 40
        exe = ("a" if baseline else "b") * 64
        perf = f"logs/perf_{archive.name}.jsonl"
        write(archive / perf, {"kind": "header", "schema": "perf_jsonl.v2"})
        perf_path = str(archive / perf)
        write(archive / "config.original.json", {"render_distance_chunks": 4})
        write(archive / "bot-route.json", {
            "schema": "diagnostic-flight-route.v1", "relative": True,
            "waypoints": [{"position": [0, 6, 0], "inspect": True},
                          {"position": [-176, 6, 0], "inspect": True}],
        })
        bot_route_hash = file_hash(archive / "bot-route.json")
        write(archive / "route.json", {
            "schema": "engine-smoke-route.v1",
            "world_source": "World_261", "world_seed": 3940561794, "source_world_sha256": "c" * 64,
            "fixture_world": world, "world_profile": {"terrain": "procedural"},
            "prepared_world_sha256": "d" * 64, "config_sha256": "e" * 64,
            "exe_sha256": exe, "git_sha": source,
            "build_provenance": {"status": "PASS", "record": {
                "schema": "engine-release-build.v1", "config": "Release", "exe_sha256": exe}},
            "bot_route_sha256": bot_route_hash, "fixture_scene": None,
            "render_distance_override": 4, "idle_seconds": 5, "stop_seconds": 20,
            "fly_seconds": 300, "minimum_chunks": 8, "yaw": 180, "pitch": -25,
            "synchronous_meshing": False, "unpacked_meshing_requested": False,
            "capture_encode_delay_ms": 0,
            "diagnostic_environment": {
                "CUBATARIUM_GIT_SHA": source,
                "CUBA_FLIGHT_CAPTURE_DIR": str(archive / "captures"),
                "CUBA_FLIGHT_CAPTURE_INTERVAL_SEC": "10",
            },
        })
        trace = [
            ([21, 68, 51], "takeoff", 0), ([21, 74, 51], "inspect", 0),
            ([-155, 74, 51], "inspect", 1), ([-155, 74, 51], "complete", 2),
        ]
        with (archive / "diagnostic_bot.jsonl").open("w", encoding="utf-8") as out:
            for index, (position, state, visited) in enumerate(trace):
                out.write(json.dumps(dict(schema="diagnostic-bot-trace.v1", time=index,
                                          position=position, state=state, waypoints_visited=visited)) + "\n")
        write(archive / "flight_sim_report.json", {
            "world": world, "exit_code": 0, "perf_jsonl": perf_path, "teleport_cruise": False,
            "strict_no_relocation": True, "diagnostic_relocations_after_start": 0,
            "manifest": {"git_sha": source, "build_type": "Release"},
            "diagnostic_bot": {"enabled": True, "state": "complete", "waypoints_visited": 2},
        })
        write(archive / "legacy-gates.json", {
            "run_outcome": "success", "process_rc": 0, "process_timeout_s": 600,
            "perf_jsonl": perf_path, "steady_periods": 41,
            "run_manifest": {
                "exe_hash": exe, "git_sha": source, "world": world, "world_seed_or_hash": 3940561794,
                "runtime_world_matches_requested": True, "backend": "desktop-gl",
                "build_flags": {"config": "Release", "platform": "Windows-test"},
                "world_metadata_hash": "f" * 64, "analyzer_script_sha256": "a" * 64,
                "flight_runner_sha256": "b" * 64, "manifest_helper_sha256": "c" * 64,
                "gl_capabilities": {"gl_version": "3.3"}, "gpu_driver": "driver", "resolution": "1280x720",
                "cold_warm_mode": "warm", "warm_protocol": "existing save", "fog_on": False,
                "route": {"schema": "flight-route.v1", "world": world, "diagnostic_route_sha256": bot_route_hash,
                          "strict_no_relocation": True, "teleport_cruise": False, "yaw_deg": 180, "pitch_deg": -25,
                          "idle_sec": 5, "fly_phase_sec": 300, "stop_phase_sec": 20},
                "frame_perf_enabled": True, "host_resource_sampling_enabled": False,
                "period_warmup_stamp": False, "schema_perf": "perf_jsonl.v2",
            },
            "metrics": {METRIC: 60 if baseline else 63, "backend_mesher_mode": "gpu_greedy",
                        "backend_lighting_mode": "gpu_full", "backend_store_mode": "mdi_vertex_pool",
                        "backend_cull_mode": "gpu_frustum"},
        })
        write(archive / "smoke-verdict.json", {
            "malformed_trace_rows": 0,
            "components": {part: {"status": "PASS"}
                           for part in ("build_provenance", "runtime", "route", "startup", "inspection")},
        })
        self.update_receipt(
            archive, schema="engine-frontier-performance-run.v1",
            started_at_utc="2026-11-21T12:30:00Z" if baseline else "2026-11-22T12:30:00Z",
            finished_at_utc="2026-11-21T12:45:00Z" if baseline else "2026-11-22T12:45:00Z",
            host={"host_id": "same physical host", "cpu": "CPU", "gpu": "GPU", "memory_bytes": 1024,
                  "storage_profile": "same volume", "power_profile": "same mode"},
            cache_protocol="same saved-world cache conditions",
        )

    def update_receipt(self, archive, **changes):
        path = archive / "performance-run.json"
        data = json.loads(path.read_text(encoding="utf-8")) if path.exists() else {}
        data.update(changes)
        data["artifact_sha256"] = {item.relative_to(archive).as_posix(): file_hash(item)
                                    for item in archive.rglob("*") if item.is_file() and item != path}
        write(path, data)

    def verdict(self):
        return evaluate(self.freeze, self.baseline, self.candidate, self.approval, self.approval_hash)

    def test_scoped_pass_allows_different_release_binary_and_capture_directory(self):
        verdict = self.verdict()
        self.assertEqual(verdict["status"], "PASS")
        self.assertEqual(verdict["baseline_ratio"], 1.05)
        self.assertEqual(verdict["matrix_performance_component"], "UNTESTED")

    def set_bot_route(self, archive, payload):
        write(archive / "bot-route.json", payload)
        route_hash = file_hash(archive / "bot-route.json")
        mutate(archive / "route.json", lambda route: route.update(bot_route_sha256=route_hash))
        mutate(archive / "legacy-gates.json", lambda legacy:
               legacy["run_manifest"]["route"].update(diagnostic_route_sha256=route_hash))
        self.update_receipt(archive)

    def test_current_runner_five_key_fly_route_is_supported(self):
        for archive in (self.baseline, self.candidate):
            route = json.loads((archive / "bot-route.json").read_text(encoding="utf-8"))
            route.update(movement_mode="fly", record_replay=False)
            self.set_bot_route(archive, route)
        # Updating the baseline receipt still requires a newly pinned approval.
        mutate(self.approval, lambda approval: approval.update(
            baseline_run_sha256=file_hash(self.baseline / "performance-run.json")))
        self.approval_hash = file_hash(self.approval)
        self.update_receipt(self.candidate, approval_sha256=self.approval_hash)
        self.assertEqual(self.verdict()["status"], "PASS")

    def test_route_extensions_types_and_schema_are_strict(self):
        original = json.loads((self.candidate / "bot-route.json").read_text(encoding="utf-8"))
        for change in (
            {"movement_mode": "walk", "record_replay": False},
            {"movement_mode": "fly", "record_replay": True},
            {"movement_mode": "fly", "record_replay": 0},
            {"movement_mode": "fly", "record_replay": "false"},
            {"movement_mode": False, "record_replay": False},
            {"movement_mode": "fly"},
            {"record_replay": False},
            {"movement_mode": "fly", "record_replay": False, "unknown": False},
            {"schema": "other"}, {"relative": 1},
        ):
            with self.subTest(change=change):
                self.set_bot_route(self.candidate, dict(original, **change))
                self.assertEqual(self.verdict()["reason"], "bot_route_identity_mismatch")

    def test_thresholds_independently_reject(self):
        legacy = self.candidate / "legacy-gates.json"
        mutate(legacy, lambda report: report["metrics"].update({METRIC: 66}))
        self.update_receipt(self.candidate)
        verdict = self.verdict()
        self.assertEqual((verdict["status"], verdict["absolute_pass"], verdict["relative_pass"]),
                         ("FAIL", False, True))
        mutate(self.approval, lambda approval: approval.update(maximum_ms=100, maximum_baseline_ratio=1.05))
        self.approval_hash = file_hash(self.approval)
        self.update_receipt(self.candidate, approval_sha256=self.approval_hash)
        verdict = self.verdict()
        self.assertEqual((verdict["status"], verdict["absolute_pass"], verdict["relative_pass"]),
                         ("FAIL", True, False))

    def test_identity_mismatches(self):
        for filename, change, expected in (
            ("route.json", lambda payload: payload.update(config_sha256="0" * 64),
             "matched_identity_mismatch:config"),
            ("route.json", lambda payload: payload.update(world_seed=5), "frontier_save_mismatch"),
            ("route.json", lambda payload: payload.update(render_distance_override=8),
             "frontier_route_option:render_distance_override"),
            ("route.json", lambda payload: payload["diagnostic_environment"].update(CUBA_EXTRA_TRACE="1"),
             "matched_identity_mismatch:diagnostic"),
            ("legacy-gates.json", lambda payload: payload["run_manifest"].update(gpu_driver="other"),
             "matched_identity_mismatch:profile"),
            ("performance-run.json", lambda payload: payload["host"].update(host_id="different machine"),
             "matched_identity_mismatch:host"),
        ):
            with self.subTest(expected=expected):
                path = self.candidate / filename
                original = path.read_bytes()
                mutate(path, change)
                self.update_receipt(self.candidate)
                self.assertEqual(self.verdict()["reason"], expected)
                path.write_bytes(original)
                self.update_receipt(self.candidate)

    def test_unapproved_and_late_budget_rejected(self):
        no_budget = evaluate(self.freeze, self.baseline, self.candidate, None, None)
        self.assertEqual((no_budget["status"], no_budget["reason"]),
                         ("UNTESTED", "no_approved_performance_baseline"))
        mutate(self.approval, lambda payload: payload.update(maximum_ms=200))
        self.assertEqual(self.verdict()["reason"], "approval_hash_mismatch")
        self.approval_hash = file_hash(self.approval)
        self.update_receipt(self.candidate, approval_sha256=self.approval_hash,
                            started_at_utc="2026-11-21T13:20:00Z")
        self.assertEqual(self.verdict()["reason"], "approval_not_pinned_before_candidate")

    def test_lost_receipt_and_missing_scope_remain_untested(self):
        receipt = self.candidate / "performance-run.json"
        receipt.unlink()
        verdict = self.verdict()
        self.assertEqual((verdict["status"], verdict["reason"]),
                         ("UNTESTED", "missing:performance-run.json"))

    def test_altered_measurement_is_rejected(self):
        perf = self.candidate / "logs/perf_candidate.jsonl"
        write(perf, {"kind": "replaced"})
        self.assertEqual(self.verdict()["reason"], "artifact_hash_mismatch:logs/perf_candidate.jsonl")

    def test_short_metric_and_unknown_cache_do_not_pass(self):
        legacy = self.candidate / "legacy-gates.json"
        mutate(legacy, lambda report: report.update(steady_periods=3))
        self.update_receipt(self.candidate)
        self.assertEqual(self.verdict()["reason"], "insufficient_steady_periods")
        mutate(legacy, lambda report: report["run_manifest"].update(cold_warm_mode="unknown"))
        self.update_receipt(self.candidate)
        verdict = self.verdict()
        self.assertEqual((verdict["status"], verdict["reason"]), ("UNTESTED", "missing_runtime_cache_mode"))


if __name__ == "__main__":
    unittest.main()
