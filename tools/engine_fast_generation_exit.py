"""Verify the scoped busy-generation fast-exit witness and parent terminal.

This proves one retained busy worker at the last in-process checkpoint and a
matching parent-observed exit. It does not prove normal teardown or process-byte
retirement.
"""

import argparse
import hashlib
import json
from pathlib import Path, PureWindowsPath
import uuid


MAX_UINT = (1 << 64)-1
OWNERS = {"scheduler", "populator", "control", "buffer_budget", "result_slots"}
COUNTS = {"worker_thread_id", "worker_threads", "pool_active", "pool_pending", "queued_count", "completed_count"}
BEFORE_FIELDS = OWNERS | COUNTS | {"active_coord", "queued_coord", "active_token", "queued_token", "gate_waiting", "active_token_current", "queued_token_current"}
LAST_FIELDS = OWNERS | COUNTS | {"gate_waiting", "active_token_current", "queued_token_current", "busy_detach", "stream_scheduler_cleared", "stream_populator_cleared", "owners_retained", "active_published", "queued_published"}
SOURCE_WORLD_SHA256 = "820e89c6c84294655a4f38b0abdc009439799e81edbe8d629c2c11fbfe3fee75"
CONFIG_SHA256 = "b6cfe0701bcf00c2433cc0aaad85951fbe588abd24949fe59761d0369962fd93"
WORLD_PROFILE_SHA256 = "3bf60742874a149f67be29284d0cb5278d85075aceda723d33647ba115e3a064"
SOURCE_COVERAGE = ["src", "cmake", "shaders", "tools", "CMakeLists.txt", "CMakePresets.json", "vcpkg.json", "vcpkg-configuration.json"]


def require(value, message):
    if not value:
        raise ValueError(message)


def natural(value, label, positive=False):
    require(type(value) is int and int(positive) <= value <= MAX_UINT, "invalid unsigned " + label)
    return value


def exact(value, fields, label):
    require(isinstance(value, dict) and value.keys() == fields, "missing exact " + label)


def no_duplicates(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, "duplicate JSON field: " + key)
        result[key] = value
    return result


def nonempty(value, label):
    require(isinstance(value, str) and value.strip() == value and value != "", "missing " + label)
    return value


def coordinate(value):
    require(isinstance(value, list) and len(value) == 3
            and all(type(x) is int and -(1 << 31) <= x < (1 << 31) for x in value), "invalid generation coordinate")
    return value


def validate_witness(witness):
    exact(witness, {"schema", "status", "phase", "pid", "world", "run_id", "flight_run_id", "frame_count", "exit_code", "before", "last_in_process"}, "busy fast-exit witness")
    require(witness["schema"] == "fast-generation-exit.v1" and witness["status"] == "PASS"
            and witness["phase"] == "before_fast_process_exit", "unqualified, idle or normal-shutdown receipt")
    natural(witness["pid"], "application PID", True)
    require(witness["pid"] < (1 << 32), "invalid Windows process PID")
    nonempty(witness["world"], "runtime clone world"); nonempty(witness["flight_run_id"], "native flight run ID")
    nonempty(witness["run_id"], "fast-exit invocation nonce")
    require(uuid.UUID(witness["run_id"]).version == 4, "fast-exit nonce is not an authored uuid4 invocation")
    natural(witness["frame_count"], "native frame count", True)
    require(type(witness["exit_code"]) is int and witness["exit_code"] == 0, "native fast-exit code failed")
    before, last = witness["before"], witness["last_in_process"]
    exact(before, BEFORE_FIELDS, "live worker and queued successor prefix")
    exact(last, LAST_FIELDS, "last busy-detach observation")
    for key in OWNERS | COUNTS | {"active_token", "queued_token"}:
        natural(before[key], "before " + key, key in OWNERS | {"worker_thread_id", "worker_threads", "active_token", "queued_token"})
    for key in OWNERS | COUNTS:
        natural(last[key], "last " + key, key in OWNERS | {"worker_thread_id"})
    require(before["worker_thread_id"] < (1 << 32) and len({before[k] for k in OWNERS}) == len(OWNERS),
            "busy generation lacks distinct typed owners or an actual worker thread")
    require(coordinate(before["active_coord"]) != coordinate(before["queued_coord"])
            and before["active_token"] != before["queued_token"], "active and queued generation requests are not distinct")
    require(before["pool_active"] == before["queued_count"] == 1
            and before["pool_pending"] == before["completed_count"] == 0
            and all(before[k] is True for k in ("gate_waiting", "active_token_current", "queued_token_current")),
            "missing the actual live worker/queued successor before cancellation")
    require(all(last[k] == before[k] for k in OWNERS | {"worker_thread_id"}),
            "busy detach replaced or lost its scheduler/populator/control/gate-dependent owners")
    require(last["pool_active"] == 1
            and last["worker_threads"] == last["pool_pending"] == last["queued_count"] == last["completed_count"] == 0,
            "last observation is idle, joined, still queued or not an actual detach")
    require(all(last[k] is True for k in ("gate_waiting", "busy_detach", "stream_scheduler_cleared", "stream_populator_cleared", "owners_retained"))
            and all(last[k] is False for k in ("active_token_current", "queued_token_current", "active_published", "queued_published")),
            "busy worker was released/published, cancellation failed or retained fast-exit branch is missing")
    return {"pid": witness["pid"], "world": witness["world"], "run_id": witness["run_id"],
            "flight_run_id": witness["flight_run_id"], "frame_count": witness["frame_count"],
            "owners": {k:before[k] for k in sorted(OWNERS)}, "worker_thread_id": before["worker_thread_id"],
            "active_request": {"coord": before["active_coord"], "token": before["active_token"]},
            "queued_request": {"coord": before["queued_coord"], "token": before["queued_token"]}}


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def hash_value(value, label):
    require(isinstance(value, str) and len(value) == 64 and all(c in "0123456789abcdef" for c in value), "invalid SHA256 " + label)
    return value


def verify_documents(witness, route, parent, app, record, record_bytes, executable_sha256):
    joined = validate_witness(witness)
    require(isinstance(route, dict) and route.get("schema") == "engine-smoke-route.v1", "missing actual smoke route")
    require(route.get("world_source") == "World_261" and route.get("world_seed") == 3940561794
            and route.get("source_world_sha256") == SOURCE_WORLD_SHA256
            and route.get("config_sha256") == CONFIG_SHA256,
            "inherited World_261 source/seed/Full config identity changed")
    require(isinstance(route.get("world_profile"), dict)
            and digest(json.dumps(route["world_profile"], sort_keys=True, separators=(",", ":")).encode()) == WORLD_PROFILE_SHA256,
            "inherited procedural Full profile changed")
    require(route.get("startup_only") is True and route.get("normal_shutdown") is False
            and route.get("probe_generation_shutdown") is False and route.get("probe_fast_generation_exit") is True,
            "route selects idle/normal/unqualified shutdown instead of the fast-generation case")
    require(route.get("fixture_world") == joined["world"] != "World_261"
            and route.get("fast_generation_exit_run_id") == joined["run_id"], "busy receipt clone/invocation nonce mismatch")
    command = route.get("command")
    require(isinstance(command, list) and all(isinstance(v, str) for v in command)
            and "--normal-shutdown" not in command and "--world" in command
            and command.index("--world")+1 < len(command) and command[command.index("--world")+1] == joined["world"]
            and "--strict-no-relocation" in command, "actual native command does not preserve the declared fast clone route")
    environment = route.get("diagnostic_environment")
    require(isinstance(environment, dict)
            and environment.get("CUBA_FLIGHT_QA_FAST_GENERATION_EXIT_RUN_ID") == joined["run_id"],
            "actual diagnostic environment invocation nonce is missing or swapped")
    receipt_path = environment.get("CUBA_FLIGHT_QA_FAST_GENERATION_EXIT")
    require(isinstance(receipt_path, str) and PureWindowsPath(receipt_path).is_absolute()
            and "--artifact-root" in command and command.index("--artifact-root")+1 < len(command)
            and PureWindowsPath(receipt_path) == PureWindowsPath(command[command.index("--artifact-root")+1])/"fast-generation-exit.json",
            "actual diagnostic receipt path differs from the native command artifact root")
    require(isinstance(parent, dict) and type(parent.get("process_rc")) is int and parent["process_rc"] == 0
            and parent.get("hang_killed") is False and parent.get("teleport_cruise") is False
            and type(parent.get("process_pid")) is int and parent["process_pid"] == joined["pid"],
            "missing matching parent-observed PID/exit0/no-hang terminal")
    require(isinstance(app, dict) and type(app.get("exit_code")) is int and app["exit_code"] == 0
            and app.get("world") == joined["world"] and app.get("loading_seen") is True
            and type(app.get("ingame_frames")) is int and app["ingame_frames"] == joined["frame_count"]
            and app.get("teleport_cruise") is False and app.get("strict_no_relocation") is True
            and type(app.get("diagnostic_relocations_after_start")) is int and app["diagnostic_relocations_after_start"] == 0,
            "native startup/world/frame/strict route observation does not match the busy exit")
    manifest = app.get("manifest")
    require(isinstance(manifest, dict) and manifest.get("build_type") == "Release" and manifest.get("route") == "flight-sim"
            and manifest.get("run_id") == joined["flight_run_id"] and manifest.get("frame_count") == joined["frame_count"]
            and manifest.get("teleport_cruise") is False,
            "native flight manifest identity differs from the busy receipt (A21 ID is a different namespace)")
    require(isinstance(record, dict) and record.get("schema") == "engine-release-build.v1" and record.get("config") == "Release",
            "missing retained canonical Release provenance")
    hash_value(executable_sha256, "retained executable")
    require(record.get("exe_sha256") == route.get("exe_sha256") == executable_sha256,
            "retained executable differs from canonical/route executable identity")
    provenance = route.get("build_provenance")
    require(isinstance(provenance, dict) and provenance.get("status") == "PASS"
            and provenance.get("record_sha256") == digest(record_bytes) and provenance.get("record") == record,
            "route current-build validation is absent or retained canonical record bytes differ")
    source = record.get("source")
    require(isinstance(source, dict) and source.keys() == {"sha256", "files", "coverage"}
            and source["coverage"] == SOURCE_COVERAGE and isinstance(source["files"], dict) and source["files"],
            "missing declared canonical compilation-input coverage")
    for name, identity in source["files"].items():
        nonempty(name, "declared compilation input")
        if identity != "MISSING": hash_value(identity, name)
    source_sha = digest(json.dumps(source["files"], sort_keys=True, separators=(",", ":")).encode())
    require(hash_value(source["sha256"], "canonical source snapshot") == source_sha,
            "canonical source snapshot file identities do not match their content digest")
    a21 = parent.get("run_manifest")
    require(isinstance(a21, dict) and a21.get("schema") == "a21_run_manifest.v1"
            and a21.get("world") == joined["world"] and a21.get("world_seed_or_hash") == 3940561794
            and a21.get("exe_hash") == executable_sha256 and isinstance(a21.get("build_flags"), dict)
            and a21["build_flags"].get("config") == "Release", "parent A21 world/executable/Release join failed")
    return {"schema": "fast-generation-exit-validation.v1", "status": "PASS",
            "scope_status": "SCOPED_BUSY_GENERATION_FAST_PROCESS_EXIT",
            **joined, "exe_sha256": executable_sha256, "source_snapshot_sha256": source_sha,
            "source_world_sha256": SOURCE_WORLD_SHA256, "config_sha256": CONFIG_SHA256,
            "canonical_record_sha256": digest(record_bytes), "parent_process_rc": 0, "parent_hang_killed": False,
            "queued_successor_cancelled": True, "same_busy_owners_retained_through_last_checkpoint": True,
            "actual_busy_detach_observed": True, "worker_still_busy_at_last_in_process_observation": True,
            "current_worktree_consulted_for_retrospective_identity": False, "normal_teardown_proven": False,
            "detached_owner_memory_freed_claimed": False, "process_bytes_or_high_water_composition_claimed": False,
            "parent_legacy_performance_gates_replaced": False, "full_S0_S6_complete": False,
            "open": ["W81 search/transient backing and remaining platform/CRT/provider/driver owners", "C06/E11 unsupplied shared domains",
                     "whole runtime/process memory and original native/backend/performance/memory matrices", "S4.02/full S0-S6"]}


def verify_artifacts(directory):
    directory = Path(directory).resolve()
    names = ("route.json", "legacy-gates.json", "flight_sim_report.json", "fast-generation-exit.json", "release-provenance.json", "verified-Cubatarium.exe")
    try:
        inputs = {name:(directory/name).read_bytes() for name in names}
    except OSError as error:
        raise ValueError("missing required fast-exit evidence artifact: " + str(error)) from error
    values = {name:json.loads(raw, object_pairs_hook=no_duplicates) for name, raw in inputs.items() if name.endswith(".json")}
    result = verify_documents(values["fast-generation-exit.json"], values["route.json"], values["legacy-gates.json"],
                              values["flight_sim_report.json"], values["release-provenance.json"], inputs["release-provenance.json"], digest(inputs["verified-Cubatarium.exe"]))
    require(all((directory/name).read_bytes() == raw for name, raw in inputs.items()), "fast-exit evidence changed during strict replay")
    return {**result, "inputs": [{"path":(directory/name).as_posix(), "size_bytes":len(raw), "sha256":digest(raw)} for name, raw in inputs.items()]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--artifacts", type=Path, required=True); parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = verify_artifacts(args.artifacts)
    except (KeyError, TypeError, ValueError, OSError) as error:
        parser.exit(1, str(error)+"\n")
    args.output.write_text(json.dumps(result, indent=2, allow_nan=False)+"\n", encoding="utf-8")


if __name__ == "__main__": main()
