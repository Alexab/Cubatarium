"""Persist one real terrain edit, inventory change and walk, then reopen in a new Release process."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import sys

from engine_build_provenance import inspect_build
from engine_smoke_run import isolated_fixture, world_fingerprint


ROOT = Path(__file__).resolve().parents[1]
BIN = ROOT / "bin"


def read(path):
    return json.loads(path.read_bytes())


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write(path, data):
    with path.open("x", encoding="utf-8") as file:
        json.dump(data, file, indent=2)
        file.write("\n")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def session(fixture, artifacts, mode):
    folder = artifacts / mode
    folder.mkdir()
    marker = fixture / "flight-save-fixture.json"
    write(marker, dict(schema="flight-save-fixture.v1", world=fixture.name,
                       mode=mode, output=str(artifacts)))
    route = dict(schema="diagnostic-flight-route.v1", relative=True, movement_mode="walk",
                 waypoints=[dict(position=[2.25, 0, 0], inspect=False)])
    if mode == "read":
        route.update(purpose="startup_observation", waypoints=[])
    write(folder / "route.json", route)
    env = {k: v for k, v in os.environ.items() if not k.startswith(
        ("CUBA_FLIGHT_", "CUBA_DEBUG_", "CUBA_VISUAL_BLACK_", "CUBATARIUM_FORCE_CPU"))}
    env["CUBA_FLIGHT_QA_PROGRESS"] = str(artifacts)
    command = [sys.executable, "-B", str(ROOT / "tools/flight_sim_run.py"),
               "--world", fixture.name, "--require-existing-world", "--fly-stop",
               "--strict-no-relocation", "--diagnostic-route", str(folder / "route.json"),
               "--level-forward", "--min-alt-above-sea", "0", "--no-hold-forward",
               "--idle-sec", "2", "--fly-phase-sec", "200", "--stop-phase-sec", "2",
               "--normal-shutdown", "--no-metrics", "--process-timeout", "510",
               "--artifact-root", str(folder), "--report", str(folder / "legacy-gates.json")]
    write(folder / "command.json", command)
    with (folder / "run.log").open("xb") as file:
        status = subprocess.run(command, cwd=ROOT, env=env, stdout=file, stderr=subprocess.STDOUT,
                                timeout=570).returncode
    marker.unlink()
    require((folder / "flight_sim_report.json").is_file(),
            f"{mode} ended without native report (exit {status}), see {folder / 'logs'}")
    native = read(folder / "flight_sim_report.json")
    shutdown = read(folder / "desktop-normal-shutdown.json")
    legacy = read(folder / "legacy-gates.json")
    summary = dict(legacy_status=status, native_exit=native["exit_code"],
                   bot=native["diagnostic_bot"], shutdown=shutdown["status"],
                   report=digest(folder / "flight_sim_report.json"),
                   teardown=digest(folder / "desktop-normal-shutdown.json"))
    write(folder / "result.json", summary)
    require(native["world"] == fixture.name and native["loading_seen"] and
            native["exit_code"] == 0 and not native["teleport_cruise"] and
            native["diagnostic_relocations_after_start"] == 0 and
            native["rider_carry_assignments_after_start"] == 0 and
            native["diagnostic_bot"]["state"] == "complete" and shutdown["status"] == "PASS" and
            shutdown["context_released"] and legacy["process_rc"] == 0 and not legacy["hang_killed"],
            "incomplete native progress session")
    return summary


def compare(before, saved, loaded):
    return dict(block_changed=saved["before"] != saved["block"],
                block_reopened=loaded["resident"] and loaded["cell"] == saved["cell"] and
                loaded["block"] == saved["block"],
                inventory_changed=any(before["inventory"][key] != saved["inventory"][key]
                                      for key in ("owned_slots", "creative_slots",
                                                  "inventory_recovery", "creative_recovery")),
                inventory_reopened=loaded["inventory"] == saved["inventory"],
                player_moved=math.dist(before["eye"], saved["eye"]) >= 1.0,
                position_reopened=math.dist(loaded["eye"], saved["eye"]) <= .1)


def run(artifacts, source):
    exe = BIN / "Cubatarium.exe"
    proof = inspect_build(ROOT, exe)
    require(proof["status"] == "PASS", "Release build identity")
    config = digest(BIN / "config.json")
    with isolated_fixture(BIN, source, artifacts) as (fixture, original):
        sessions = {mode: session(fixture, artifacts, mode) for mode in ("write", "read")}
        values = [read(artifacts / name) for name in ("entered.json", "saved.json", "reopened.json")]
        checks = compare(*values)
    checks.update(source_unchanged=original == world_fingerprint(BIN / "worlds" / source),
                  config_restored=config == digest(BIN / "config.json"))
    result = dict(status="PASS" if all(checks.values()) else "FAIL", source=source,
                  original=original, fixture=fixture.name, exe=digest(exe), checks=checks,
                  sessions=sessions, position_error=math.dist(values[1]["eye"], values[2]["eye"]))
    write(artifacts / "progress.json", result)
    print(result["status"], source, checks)
    return 0 if all(checks.values()) else 1


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--world", required=True)
    args = parser.parse_args()
    raise SystemExit(run(args.artifacts.resolve(), args.world))
