"""Compare archived Release frontier wall times under a preregistered budget."""

from __future__ import annotations

import argparse
from datetime import datetime
import json
import math
from pathlib import Path, PureWindowsPath
import re

from engine_build_provenance import file_hash
from engine_route_path_evidence import evaluate as evaluate_route_path, vector


METRIC = "fly_only_wall_ms_med"
BASE_ARTIFACTS = (
    "route.json", "bot-route.json", "config.original.json", "legacy-gates.json",
    "flight_sim_report.json", "diagnostic_bot.jsonl", "smoke-verdict.json",
)
RUN_OPTIONS = {
    "render_distance": "render_distance_override",
    "idle_seconds": "idle_seconds",
    "stop_seconds": "stop_seconds",
    "fly_seconds": "fly_seconds",
    "minimum_chunks": "minimum_chunks",
}
ROUTE_MODES = (
    "sprint", "startup_only", "round_trip", "walking", "record_replay",
    "observe_bound_light", "probe_partial_air_cancellation", "probe_disk_read_failure",
    "probe_terrain_save_failure", "probe_generation_shutdown", "probe_first_paint_debt",
    "flat_publication_requested", "face_repair_only_requested", "flow_only_requested",
)
HOST_TEXT_FIELDS = ("host_id", "cpu", "gpu", "power_profile", "storage_profile")


class Rejected(ValueError):
    def __init__(self, reason, status="FAIL"):
        super().__init__(reason)
        self.status = status


def require(condition, reason, status="FAIL"):
    if not condition:
        raise Rejected(reason, status)


def load(path: Path) -> dict:
    require(path.is_file(), f"missing:{path.name}", "UNTESTED")
    value = json.loads(path.read_text(encoding="utf-8-sig"))
    require(isinstance(value, dict), f"malformed:{path.name}")
    return value


def is_hash(value) -> bool:
    return isinstance(value, str) and re.fullmatch(r"[0-9a-f]{64}", value) is not None


def positive_number(value) -> bool:
    return type(value) in (float, int) and math.isfinite(value) and value > 0


def utc(value: str) -> datetime:
    require(isinstance(value, str) and value.endswith("Z"), "timestamp_not_utc")
    return datetime.fromisoformat(value)


def frozen_frontier(freeze: dict) -> dict:
    require(freeze["schema"] == "engine-s6-05-matrix-freeze.v1", "unknown_matrix_freeze")
    rows = [row for row in freeze["approved_core_rows"] if row["id"] == "frontier"]
    require(len(rows) == 1, "missing_unique_frontier_row")
    return rows[0]


def normalized_diagnostics(route: dict, manifest: dict) -> dict:
    environment = route["diagnostic_environment"].copy()
    require(environment.pop("CUBATARIUM_GIT_SHA", None) == route["git_sha"],
            "diagnostic_source_mismatch")
    if "CUBA_FLIGHT_CAPTURE_DIR" in environment:
        # Each archive has its own output root. Presence of capture stays part of the workload.
        require(PureWindowsPath(environment["CUBA_FLIGHT_CAPTURE_DIR"]).name == "captures",
                "unexpected_capture_destination")
        environment["CUBA_FLIGHT_CAPTURE_DIR"] = "<archive capture directory>"
    require(all(isinstance(value, str) for value in environment.values()),
            "invalid_diagnostic_environment")
    for name in ("frame_perf_enabled", "host_resource_sampling_enabled", "period_warmup_stamp"):
        require(type(manifest.get(name)) is bool, f"missing_diagnostic_identity:{name}", "UNTESTED")
    require(manifest["frame_perf_enabled"] and manifest.get("schema_perf") == "perf_jsonl.v2",
            "missing_frame_timing_profile", "UNTESTED")
    return {
        "environment": environment,
        "frame_perf_enabled": manifest["frame_perf_enabled"],
        "host_resource_sampling_enabled": manifest["host_resource_sampling_enabled"],
        "period_warmup_stamp": manifest["period_warmup_stamp"],
        "period_warmup_protocol": manifest.get("period_warmup_protocol"),
        "perf_schema": manifest["schema_perf"],
    }


def check_run(archive: Path, receipt: dict, freeze: dict, row: dict) -> tuple[dict, float, int]:
    require(receipt["schema"] == "engine-frontier-performance-run.v1", "unknown_run_receipt")
    host = receipt.get("host")
    require(isinstance(host, dict), "missing_host_identity", "UNTESTED")
    for name in HOST_TEXT_FIELDS:
        require(isinstance(host.get(name), str) and bool(host[name].strip()),
                f"missing_host_identity:{name}", "UNTESTED")
    require(type(host.get("memory_bytes")) is int and host["memory_bytes"] > 0,
            "missing_host_identity:memory_bytes", "UNTESTED")
    require(isinstance(receipt.get("cache_protocol"), str) and bool(receipt["cache_protocol"].strip()),
            "missing_cache_protocol", "UNTESTED")

    hashes = receipt["artifact_sha256"]
    for name in BASE_ARTIFACTS:
        verify_hash(archive, hashes, name)
    route = load(archive / "route.json")
    bot_route = load(archive / "bot-route.json")
    legacy = load(archive / "legacy-gates.json")
    flight = load(archive / "flight_sim_report.json")
    verdict = load(archive / "smoke-verdict.json")
    require(route["schema"] == "engine-smoke-route.v1", "unknown_smoke_route")
    require(legacy["run_outcome"] == "success" and type(legacy["process_rc"]) is int and
            legacy["process_rc"] == 0 and type(flight["exit_code"]) is int and
            flight["exit_code"] == 0, "unsuccessful_runtime")
    require(type(verdict["malformed_trace_rows"]) is int and verdict["malformed_trace_rows"] == 0,
            "malformed_runtime_trace")
    for component in ("build_provenance", "runtime", "route", "startup", "inspection"):
        require(verdict["components"][component]["status"] == "PASS",
                f"scope_component_unsatisfied:{component}")

    require(route["world_source"] == row["save"] and route["world_seed"] == row["seed"] and
            route["source_world_sha256"] == row["save_sha256"], "frontier_save_mismatch")
    require(hashes["config.original.json"] == freeze["core_runtime_config_sha256"] and
            is_hash(route["config_sha256"]), "frontier_config_mismatch")
    legacy_keys = {"schema", "relative", "waypoints"}
    current_keys = legacy_keys | {"movement_mode", "record_replay"}
    supported_route = (set(bot_route) == legacy_keys or
                       (set(bot_route) == current_keys and
                        bot_route["movement_mode"] == "fly" and
                        bot_route["record_replay"] is False))
    require(route["bot_route_sha256"] == hashes["bot-route.json"] and
            bot_route.get("schema") == "diagnostic-flight-route.v1" and
            bot_route.get("relative") is True and supported_route,
            "bot_route_identity_mismatch")
    expected_points = row["route"]["waypoints_relative_to_start"]
    require(bot_route["waypoints"] == [{"position": p, "inspect": True} for p in expected_points],
            "frontier_waypoints_mismatch")
    for source, target in RUN_OPTIONS.items():
        require(route[target] == row["run_options"][source], f"frontier_route_option:{target}")
    require(legacy["process_timeout_s"] == row["timeout_wall_seconds"] and
            route["yaw"] == row["route"]["requested_yaw"] and
            route["pitch"] == row["route"]["requested_pitch"] and flight["strict_no_relocation"] is True,
            "frontier_route_mode_mismatch")
    require(all(route.get(flag, False) is False for flag in ROUTE_MODES) and
            all(route.get(name) is None for name in ("fixture_scene", "source_observation_scene",
                                                     "debt_target", "secondary_residency_column")),
            "unexpected_frontier_variant")
    require(route["synchronous_meshing"] is False and route["unpacked_meshing_requested"] is False
            and route["capture_encode_delay_ms"] == 0, "frontier_profile_mismatch")
    trace = archive / "diagnostic_bot.jsonl"
    path_verdict = evaluate_route_path(trace, flight, bot_route,
                                       minimum_chunks=route["minimum_chunks"])
    require(path_verdict["status"] == "PASS", f"frontier_path:{path_verdict['reason']}",
            path_verdict["status"])
    with trace.open(encoding="utf-8") as stream:
        first_position = json.loads(next(line for line in stream if line.strip()))["position"]
    expected_eye = row["route"]["saved_or_prepared_eye"]
    require(vector(expected_eye) and math.dist(first_position, expected_eye) <= 0.7,
            "frontier_saved_pose_mismatch")

    manifest = legacy["run_manifest"]
    metrics = legacy["metrics"]
    build = route["build_provenance"]["record"]
    require(is_hash(route["exe_sha256"]) and build["schema"] == "engine-release-build.v1" and
            route["build_provenance"]["status"] == "PASS" and build["config"] == "Release" and
            build["exe_sha256"] == route["exe_sha256"] == manifest["exe_hash"] and
            re.fullmatch(r"[0-9a-f]{40}", route["git_sha"]) is not None and
            route["git_sha"] == manifest["git_sha"] == flight["manifest"]["git_sha"] and
            manifest["build_flags"]["config"] == flight["manifest"]["build_type"] == "Release",
            "release_artifact_mismatch")
    require(manifest["world_seed_or_hash"] == row["seed"] and
            manifest["runtime_world_matches_requested"] is True and
            flight["world"] == manifest["world"] == route["fixture_world"],
            "runtime_save_mismatch")
    require(manifest["backend"] == "desktop-gl" and
            manifest["build_flags"]["platform"].startswith("Windows-") and
            metrics["backend_lighting_mode"] == "gpu_full" and
            metrics["backend_mesher_mode"] == "gpu_greedy" and
            metrics["backend_store_mode"] == "mdi_vertex_pool",
            "frontier_actual_backend_mismatch")
    require(manifest["cold_warm_mode"] in ("cold", "warm"),
            "missing_runtime_cache_mode", "UNTESTED")

    manifest_route = manifest["route"].copy()
    require(manifest_route.pop("world") == route["fixture_world"], "manifest_route_save_mismatch")
    require(manifest_route["schema"] == "flight-route.v1" and
            manifest_route["diagnostic_route_sha256"] == hashes["bot-route.json"] and
            manifest_route["strict_no_relocation"] is True and manifest_route["teleport_cruise"] is False,
            "manifest_route_mismatch")
    for recorded, requested in (("yaw_deg", "yaw"), ("pitch_deg", "pitch"), ("idle_sec", "idle_seconds"),
                                ("fly_phase_sec", "fly_seconds"), ("stop_phase_sec", "stop_seconds")):
        require(manifest_route[recorded] == route[requested], f"manifest_route_option:{recorded}")
    perf_path = "logs/" + PureWindowsPath(legacy["perf_jsonl"]).name
    require(PureWindowsPath(flight["perf_jsonl"]).name == PureWindowsPath(perf_path).name,
            "perf_stream_mismatch")
    require(re.fullmatch(r"logs/perf_[^/\\]+\.jsonl", perf_path) is not None, "invalid_perf_stream_path")
    verify_hash(archive, hashes, perf_path)

    profile_fields = ("world_metadata_hash", "gl_capabilities", "gpu_driver", "resolution",
                      "cold_warm_mode", "warm_protocol", "fog_on", "build_flags",
                      "analyzer_script_sha256", "flight_runner_sha256", "manifest_helper_sha256")
    profile = {field: manifest[field] for field in profile_fields}
    for field in ("world_metadata_hash", "analyzer_script_sha256", "flight_runner_sha256",
                  "manifest_helper_sha256"):
        require(is_hash(profile[field]), f"missing_profile_identity:{field}", "UNTESTED")
    for field in ("gl_capabilities", "gpu_driver", "resolution"):
        require(bool(profile[field]), f"missing_profile_identity:{field}", "UNTESTED")
    if profile["cold_warm_mode"] == "warm":
        require(bool(profile["warm_protocol"]), "missing_warm_protocol", "UNTESTED")
    profile["backend"] = [metrics[f"backend_{facet}_mode"]
                          for facet in ("mesher", "store", "cull", "lighting")]
    require(all(isinstance(facet, str) and facet for facet in profile["backend"]),
            "missing_actual_backend", "UNTESTED")
    profile["process_timeout_s"] = legacy["process_timeout_s"]

    wall_ms = metrics.get(METRIC)
    steady_periods = legacy.get("steady_periods")
    require(positive_number(wall_ms) and type(steady_periods) is int and steady_periods > 0,
            "missing_fly_period_latency", "UNTESTED")
    identity = {
        "host": host,
        "cache_protocol": receipt["cache_protocol"],
        "profile": profile,
        "route": (manifest_route, route.get("normal_shutdown", False)),
        "config": route["config_sha256"],
        "world": (route["world_profile"], route["prepared_world_sha256"]),
        "diagnostic": normalized_diagnostics(route, manifest),
    }
    require(isinstance(route["world_profile"], dict) and bool(route["world_profile"])
            and is_hash(route["prepared_world_sha256"]),
            "missing_prepared_world_identity", "UNTESTED")
    return identity, wall_ms, steady_periods


def verify_hash(archive: Path, hashes: dict, name: str):
    path = archive / name
    require(path.is_file(), f"missing:{name}", "UNTESTED")
    require(name in hashes, f"missing_hash:{name}", "UNTESTED")
    require(is_hash(hashes[name]) and file_hash(path) == hashes[name], f"artifact_hash_mismatch:{name}")


def evaluate(freeze_path: Path, baseline: Path, candidate: Path, approval_path: Path | None,
             approval_sha256: str | None) -> dict:
    result = {
        "schema": "engine-frontier-performance-evidence.v1",
        "metric": METRIC,
        "scope": "matched frontier flight-period wall time only",
        "matrix_performance_component": "UNTESTED",
    }
    role = "approval"
    try:
        require(approval_path is not None and approval_sha256 is not None,
                "no_approved_performance_baseline", "UNTESTED")
        approval = load(approval_path)
        require(is_hash(approval_sha256) and file_hash(approval_path) == approval_sha256,
                "approval_hash_mismatch")
        require(approval["schema"] == "engine-frontier-performance-approval.v1" and
                approval["metric"] == METRIC and bool(approval["approved_by"].strip()),
                "invalid_approval")
        approved = utc(approval["approved_at_utc"])
        max_ms = approval["maximum_ms"]
        max_ratio = approval["maximum_baseline_ratio"]
        min_periods = approval["minimum_steady_periods"]
        require(positive_number(max_ms) and positive_number(max_ratio) and
                type(min_periods) is int and min_periods > 0, "invalid_approved_budget")

        freeze = load(freeze_path)
        require(file_hash(freeze_path) == approval["matrix_freeze_sha256"], "matrix_freeze_hash_mismatch")
        row = frozen_frontier(freeze)
        role = "baseline"
        base_path = baseline / "performance-run.json"
        base_receipt = load(base_path)
        require(file_hash(base_path) == approval["baseline_run_sha256"], "baseline_receipt_hash_mismatch")
        require(utc(base_receipt["started_at_utc"]) < utc(base_receipt["finished_at_utc"]) < approved,
                "baseline_not_observed_before_approval")
        base_identity, base_ms, base_periods = check_run(baseline, base_receipt, freeze, row)
        role = "candidate"
        candidate_receipt = load(candidate / "performance-run.json")
        require(candidate_receipt.get("approval_sha256") == approval_sha256 and
                approved < utc(candidate_receipt["started_at_utc"]) < utc(candidate_receipt["finished_at_utc"]),
                "approval_not_pinned_before_candidate")
        require(candidate_receipt["artifact_sha256"]["flight_sim_report.json"] !=
                base_receipt["artifact_sha256"]["flight_sim_report.json"], "baseline_reused_as_candidate")
        identity, wall_ms, periods = check_run(candidate, candidate_receipt, freeze, row)
        for domain, value in base_identity.items():
            require(value == identity[domain], f"matched_identity_mismatch:{domain}")
        require(min(base_periods, periods) >= min_periods, "insufficient_steady_periods", "UNTESTED")
        ratio = wall_ms / base_ms
        require(math.isfinite(ratio), "invalid_latency_ratio")
        absolute_pass = wall_ms <= max_ms
        relative_pass = ratio <= max_ratio
        passed = absolute_pass and relative_pass
        return dict(result, status="PASS" if passed else "FAIL",
                    reason="approved_frontier_wall_time" if passed else "approved_wall_time_exceeded",
                    baseline_ms=base_ms, candidate_ms=wall_ms, baseline_ratio=ratio,
                    baseline_steady_periods=base_periods, candidate_steady_periods=periods,
                    maximum_ms=max_ms, maximum_baseline_ratio=max_ratio,
                    absolute_pass=absolute_pass, relative_pass=relative_pass,
                    approval_sha256=approval_sha256)
    except Rejected as exc:
        return dict(result, status=exc.status, reason=str(exc), input=role)
    except (OSError, KeyError, TypeError, ValueError, AttributeError, OverflowError):
        return dict(result, status="FAIL", reason="malformed_performance_evidence", input=role)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--freeze", type=Path, required=True)
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--candidate", type=Path, required=True)
    parser.add_argument("--approval", type=Path)
    parser.add_argument("--approval-sha256")
    args = parser.parse_args()
    verdict = evaluate(args.freeze, args.baseline, args.candidate, args.approval, args.approval_sha256)
    print(json.dumps(verdict, indent=2, allow_nan=False))
    return {"PASS": 0, "FAIL": 1, "UNTESTED": 2}[verdict["status"]]


if __name__ == "__main__":
    raise SystemExit(main())
