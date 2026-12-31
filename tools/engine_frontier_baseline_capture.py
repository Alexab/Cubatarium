"""Capture and seal one frontier baseline; comparison budgets remain separate.

The context is declared before calling the existing isolated Release runner.
Qualification reuses check_run and never relabels an unknown runtime cache mode.
This command neither builds the application nor approves a candidate budget.
"""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path, PureWindowsPath
import re
from uuid import uuid4

from engine_frontier_performance import (
    BASE_ARTIFACTS, HOST_TEXT_FIELDS, METRIC, Rejected, check_run, file_hash,
    frozen_frontier, load, require, utc,
)


CONTEXT_SCHEMA = "engine-frontier-baseline-context.v1"
PRELAUNCH_SCHEMA = "engine-frontier-baseline-prelaunch.v1"
CONTEXT_ARTIFACT = "baseline-context.json"
RUN_ARTIFACT = "performance-run.json"


def encoded(value) -> bytes:
    return (json.dumps(value, sort_keys=True, indent=2, allow_nan=False) + "\n").encode("utf-8")


def context_hash(value) -> str:
    return hashlib.sha256(encoded(value)).hexdigest()


def write_new(path: Path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("xb") as stream:
        stream.write(encoded(value))


def timestamp(clock) -> str:
    now = clock()
    require(isinstance(now, datetime) and now.tzinfo is not None and
            now.utcoffset() == timezone.utc.utcoffset(now), "clock_not_utc")
    return now.isoformat(timespec="microseconds").replace("+00:00", "Z")


def validate_context(context: dict, freeze_sha256: str):
    require(set(context) == {"schema", "matrix_freeze_sha256", "host", "cache_protocol",
                             "runtime_cache_mode", "warm_protocol", "diagnostic_profile"},
            "invalid_context_fields")
    require(context["schema"] == CONTEXT_SCHEMA, "unknown_context_schema")
    require(context["matrix_freeze_sha256"] == freeze_sha256, "context_freeze_mismatch")
    host = context["host"]
    require(isinstance(host, dict), "missing_host_identity", "UNTESTED")
    for name in HOST_TEXT_FIELDS:
        require(isinstance(host.get(name), str) and bool(host[name].strip()),
                f"missing_host_identity:{name}", "UNTESTED")
    require(type(host.get("memory_bytes")) is int and host["memory_bytes"] > 0,
            "missing_host_identity:memory_bytes", "UNTESTED")
    require(isinstance(context["cache_protocol"], str) and bool(context["cache_protocol"].strip()),
            "missing_cache_protocol", "UNTESTED")
    require(context["runtime_cache_mode"] in ("cold", "warm"), "undeclared_cache_mode", "UNTESTED")
    if context["runtime_cache_mode"] == "warm":
        require(isinstance(context["warm_protocol"], str) and bool(context["warm_protocol"].strip()),
                "missing_warm_protocol", "UNTESTED")
    else:
        require(context["warm_protocol"] is None, "unexpected_cold_warm_protocol")
    diagnostic = context["diagnostic_profile"]
    require(isinstance(diagnostic, dict) and set(diagnostic) == {
        "environment", "frame_perf_enabled", "host_resource_sampling_enabled",
        "period_warmup_stamp", "period_warmup_protocol", "perf_schema"},
        "invalid_diagnostic_profile")
    require(isinstance(diagnostic["environment"], dict) and all(
        isinstance(k, str) and isinstance(v, str) for k, v in diagnostic["environment"].items())
        and "CUBATARIUM_GIT_SHA" not in diagnostic["environment"], "invalid_diagnostic_environment")
    require(diagnostic["frame_perf_enabled"] is True and
            type(diagnostic["host_resource_sampling_enabled"]) is bool and
            type(diagnostic["period_warmup_stamp"]) is bool and
            (diagnostic["period_warmup_protocol"] is None or
             isinstance(diagnostic["period_warmup_protocol"], str)) and
            diagnostic["perf_schema"] == "perf_jsonl.v2", "invalid_diagnostic_profile")


def launch_options(row: dict) -> dict:
    options = row["run_options"]
    return dict(fly_seconds=options["fly_seconds"], stop_seconds=options["stop_seconds"],
                idle_seconds=options["idle_seconds"], yaw=row["route"]["requested_yaw"],
                pitch=row["route"]["requested_pitch"], minimum_chunks=options["minimum_chunks"],
                process_timeout=row["timeout_wall_seconds"], render_distance=options["render_distance"])


def empty_verdict() -> dict:
    return dict(schema="engine-frontier-baseline-capture-evidence.v1", metric=METRIC,
                scope="predeclared-context baseline archive qualification only",
                baseline_qualified=False, matrix_performance_component="UNTESTED",
                candidate_comparison="OPEN", full_frame_startup_memory_queue_matrix="OPEN")


def verify_capture(freeze_path: Path, archive: Path) -> dict:
    """Verify an immutable capture or its complete copy, without launching anything."""
    result = empty_verdict()
    try:
        freeze = load(freeze_path)
        row = frozen_frontier(freeze)
        record = load(archive / CONTEXT_ARTIFACT)
        receipt = load(archive / RUN_ARTIFACT)
        freeze_sha = file_hash(freeze_path)
        require(record["schema"] == PRELAUNCH_SCHEMA and
                re.fullmatch(r"[0-9a-f]{32}", record["capture_id"]) is not None,
                "invalid_prelaunch_record")
        require(record["matrix_freeze_sha256"] == receipt["matrix_freeze_sha256"] == freeze_sha,
                "capture_freeze_mismatch")
        context = record["context"]
        validate_context(context, freeze_sha)
        require(record["context_sha256"] == context_hash(context), "prelaunch_context_mismatch")
        require(record["launch_options"] == launch_options(row) and
                record["world"] == row["save"], "prelaunch_route_mismatch")
        require(receipt["capture_id"] == record["capture_id"] and
                receipt["prelaunch_context_sha256"] == file_hash(archive / CONTEXT_ARTIFACT),
                "capture_context_join_mismatch")
        require(utc(record["declared_at_utc"]) <= utc(receipt["started_at_utc"]) <
                utc(receipt["finished_at_utc"]), "context_not_prelaunch")
        require(receipt["host"] == context["host"] and
                receipt["cache_protocol"] == context["cache_protocol"], "capture_context_substituted")
        require(receipt["artifact_sha256"][CONTEXT_ARTIFACT] == file_hash(archive / CONTEXT_ARTIFACT),
                "artifact_hash_mismatch:baseline-context.json")
        identity, wall_ms, periods = check_run(archive, receipt, freeze, row)
        require(identity["profile"]["cold_warm_mode"] == context["runtime_cache_mode"] and
                identity["profile"]["warm_protocol"] == context["warm_protocol"],
                "predeclared_runtime_cache_mismatch")
        require(identity["diagnostic"] == context["diagnostic_profile"],
                "predeclared_diagnostic_mismatch")
        return dict(result, status="PASS", reason="qualified_baseline_archive_only",
                    baseline_qualified=True, wall_ms=wall_ms, steady_periods=periods,
                    receipt_sha256=file_hash(archive / RUN_ARTIFACT),
                    context_sha256=file_hash(archive / CONTEXT_ARTIFACT))
    except Rejected as exc:
        return dict(result, status=exc.status, reason=str(exc))
    except (OSError, KeyError, TypeError, ValueError, AttributeError, OverflowError):
        return dict(result, status="FAIL", reason="malformed_baseline_capture")


def capture(freeze_path: Path, context_path: Path, archive: Path, *, launch=None, clock=None) -> dict:
    """Run once with a fresh archive. No approval or numeric budget is fabricated."""
    result = empty_verdict()
    phase = "prelaunch"
    try:
        clock = clock or (lambda: datetime.now(timezone.utc))
        freeze = load(freeze_path)
        row = frozen_frontier(freeze)
        freeze_sha = file_hash(freeze_path)
        context = load(context_path)
        input_sha = file_hash(context_path)
        validate_context(context, freeze_sha)
        require(not archive.exists(), "archive_already_exists")
        sidecar = archive.with_name(archive.name + "-prelaunch.json")
        require(not sidecar.exists(), "prelaunch_already_exists")
        record = dict(schema=PRELAUNCH_SCHEMA, capture_id=uuid4().hex,
                      declared_at_utc=timestamp(clock), matrix_freeze_sha256=freeze_sha,
                      context=context, context_sha256=context_hash(context),
                      context_input_sha256=input_sha, world=row["save"], launch_options=launch_options(row))
        write_new(sidecar, record)
        started = timestamp(clock)
        phase = "launch"
        if launch is None:
            from engine_smoke_run import run
            launch = run
        launch(row["save"], archive, **record["launch_options"])
        finished = timestamp(clock)
        phase = "seal"
        require(file_hash(freeze_path) == freeze_sha, "freeze_changed_during_capture")
        require(file_hash(context_path) == input_sha, "context_changed_during_capture")
        require(file_hash(sidecar) == context_hash(record), "prelaunch_changed_during_capture")
        require(archive.is_dir(), "missing_archive", "UNTESTED")
        write_new(archive / CONTEXT_ARTIFACT, record)
        legacy = load(archive / "legacy-gates.json")
        perf_name = "logs/" + PureWindowsPath(legacy["perf_jsonl"]).name
        require(re.fullmatch(r"logs/perf_[^/\\]+\.jsonl", perf_name) is not None,
                "invalid_perf_stream_path")
        names = (*BASE_ARTIFACTS, CONTEXT_ARTIFACT, perf_name)
        hashes = {}
        for name in names:
            require((archive / name).is_file(), f"missing:{name}", "UNTESTED")
            hashes[name] = file_hash(archive / name)
        receipt = dict(schema="engine-frontier-performance-run.v1", started_at_utc=started,
                       finished_at_utc=finished, host=context["host"],
                       cache_protocol=context["cache_protocol"], artifact_sha256=hashes,
                       capture_id=record["capture_id"], matrix_freeze_sha256=freeze_sha,
                       prelaunch_context_sha256=file_hash(archive / CONTEXT_ARTIFACT))
        write_new(archive / RUN_ARTIFACT, receipt)
        return verify_capture(freeze_path, archive)
    except Rejected as exc:
        return dict(result, status=exc.status, reason=str(exc), phase=phase)
    except (OSError, KeyError, TypeError, ValueError, AttributeError, OverflowError, RuntimeError) as exc:
        return dict(result, status="FAIL", reason="capture_failed:" + type(exc).__name__, phase=phase)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--freeze", type=Path, required=True)
    parser.add_argument("--context", type=Path, required=True)
    parser.add_argument("--artifacts", type=Path, required=True, help="fresh existing-runner archive destination")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    require(not args.output.exists(), "output_already_exists")
    verdict = capture(args.freeze, args.context, args.artifacts)
    write_new(args.output, verdict)
    print(json.dumps(verdict, indent=2, allow_nan=False))
    return {"PASS": 0, "FAIL": 1, "UNTESTED": 2}[verdict["status"]]


if __name__ == "__main__":
    raise SystemExit(main())
