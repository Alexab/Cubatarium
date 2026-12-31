"""Exercise real mount support in a disposable Release world and fixed starting pose."""
from __future__ import annotations

import argparse
import json
import math
import os
from pathlib import Path
import subprocess
import sys

from engine_build_provenance import file_hash, source_snapshot, validate_record
from engine_smoke_fixtures import prepare_open_sky_plane
from engine_smoke_run import ROOT, isolated_fixture, world_fingerprint


def read(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))


def write(path: Path, payload):
    path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")


def prepare_world(world: Path, *, flying: bool, height: float) -> dict:
    plane = prepare_open_sky_plane(world, 1)
    floor = plane["plane_bounds"]["floor"]
    users_path = world / "users.json"
    users = read(users_path)
    user = users["Username"]
    feet = floor + height + 0.08
    eye = [plane["starting_eye"][0], feet + 1.62, plane["starting_eye"][2]]
    user["position"] = eye
    write(users_path, users)
    creatures_path = world / "creatures.json"
    creatures = read(creatures_path)
    player = user.get("player_creature_id")
    creatures["creatures"] = [row for row in creatures["creatures"] if row.get("id") == player]
    for row in creatures["creatures"]:
        row["body_origin"] = [eye[0], feet, eye[2]]
    write(creatures_path, creatures)
    fixture = dict(schema="flight-mount-support-fixture.v1", world=world.name,
                   flying=flying, floor=floor, starting_eye=eye, mount_rest_height=height)
    write(world / "flight_mount_support.json", fixture)
    return fixture


def evaluate(rows: list[dict], fixture: dict) -> dict:
    if len(rows) < 8:
        return dict(status="UNTESTED", reason="insufficient_native_frames", frames=len(rows))
    first = rows[0]
    mount = first["mount"]
    flying = fixture["flying"]
    if (not mount or first["candidate"] != mount or
            math.dist(first["eye"], fixture["starting_eye"]) > 0.025 or
            not all(row["schema"] == "flight-mount-support-native.v1" and row["mount"] == mount
                    and row["flying"] == flying and row["frame"] == frame
                    for frame, row in enumerate(rows, 1))):
        return dict(status="UNTESTED", reason="unqualified_starting_support", first=first)
    moved = max(math.dist(first["mount_position"], row["mount_position"]) for row in rows)
    moved_nearby = max((math.dist(first["mount_position"], row["mount_position"])
                        for row in rows if row["candidate"] == mount), default=0)
    supported = sum(row["support"] == mount for row in rows)
    drift = max(math.dist(first["eye"], row["eye"]) for row in rows)
    external = rows[-1]["external"] - first["external"]
    carry = rows[-1]["rider_carry"] - first["rider_carry"]
    observations = dict(frames=len(rows), mount=mount, mount_displacement=moved,
                        mount_displacement_nearby=moved_nearby, supported_frames=supported,
                        maximum_eye_drift=drift, external_assignments=external, rider_carry_assignments=carry)
    if moved_nearby < 0.1:
        return dict(status="UNTESTED", reason="no_moving_support_candidate", **observations)
    ok = (supported == 0 and carry == external == 0 and drift <= 0.001 if flying
          else supported > 0 and carry > 0 and external == carry and drift > 0.1)
    return dict(status="PASS" if ok else "FAIL", reason="flying_without_support" if flying
                else "walking_rider_carry", **observations)


def run(world_name: str, artifacts: Path, flying: bool) -> dict:
    runtime = ROOT / "bin"
    provenance_path = ROOT / "build/desktop-msvc/release-provenance.json"
    provenance = validate_record(read(provenance_path), source_snapshot(ROOT), runtime / "Cubatarium.exe")
    definition = runtime / "models/creatures/warthog/creature.json"
    height = read(definition)["bounds"]["rest"][1]
    with isolated_fixture(runtime, world_name, artifacts) as (world, source_sha256):
        fixture = prepare_world(world, flying=flying, height=height)
        prepared_sha256 = world_fingerprint(world)
        native_trace = artifacts / "mount-support.jsonl"
        env = os.environ.copy()
        for key in list(env):
            if key.startswith("CUBA_FLIGHT_"):
                env.pop(key)
        env.update(CUBA_FLIGHT_QA_MOUNT_SUPPORT=str(native_trace),
                   CUBA_FLIGHT_QA_WORLD_MOTION="land_walk_pause",
                   CUBA_FLIGHT_QA_WORLD_MOVE_SPEED="1.0",
                   CUBA_FLIGHT_QA_WORLD_MOTION_LOG=str(artifacts / "actor-motion.jsonl"))
        command = [sys.executable, str(ROOT / "tools/flight_sim_run.py"), "--world", world.name,
                   "--require-existing-world", "--normal-shutdown", "--strict-no-relocation", "--no-fly",
                   "--seconds", "22", "--process-timeout", "230", "--artifact-root", str(artifacts),
                   "--report", str(artifacts / "legacy-gates.json")]
        with (artifacts / "runner.log").open("wb") as output:
            result = subprocess.run(command, cwd=ROOT, env=env, stdout=output,
                                    stderr=subprocess.STDOUT, timeout=250)
        native = read(artifacts / "legacy-gates.json")
        if native["process_rc"] != 0:
            raise RuntimeError(f"The native mount support process exited {native['process_rc']}. See {artifacts / 'logs'}")
        shutdown = read(artifacts / "desktop-normal-shutdown.json")
        if shutdown["status"] != "PASS" or not shutdown["context_released"]:
            raise RuntimeError("The native mount support process did not retire normally")
        rows = [json.loads(line) for line in native_trace.read_text(encoding="utf-8").splitlines()]
        verdict = evaluate(rows, fixture)
        if world_fingerprint(runtime / "worlds" / world_name) != source_sha256:
            raise RuntimeError("The saved source world changed during the control")
    return dict(schema="flight-mount-support-evidence.v1", fixture=fixture, evidence=verdict,
                source_world_sha256=source_sha256, prepared_world_sha256=prepared_sha256,
                exe_sha256=provenance["exe_sha256"], source_sha256=provenance["source"]["sha256"],
                definition_sha256=file_hash(definition), probe_trace_sha256=file_hash(native_trace),
                flight_report_sha256=file_hash(artifacts / "flight_sim_report.json"),
                restored_config_sha256=file_hash(runtime / "config.json"), runner_exit=result.returncode)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--world", default="World_261")
    parser.add_argument("--artifacts", required=True, type=Path)
    parser.add_argument("--mode", required=True, choices=("fly", "walk"))
    args = parser.parse_args()
    artifacts = args.artifacts.resolve()
    report = run(args.world, artifacts, args.mode == "fly")
    write(artifacts / "mount-support-verdict.json", report)
    print(json.dumps(report["evidence"]))
    return {"PASS": 0, "FAIL": 1, "UNTESTED": 2}[report["evidence"]["status"]]


if __name__ == "__main__":
    sys.exit(main())
