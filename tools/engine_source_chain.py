"""Source chain adapter. CLI only prints plans. Execution requires an admitted cave snapshot."""
import json
import re
import subprocess
import sys
import time
from pathlib import Path

from engine_smoke_run import ROOT, world_fingerprint, digest
from engine_world_actions import validate_plan

DOC = ROOT/"docs/streaming"
GPU = "desktop-gpu-full-mdi"
CPU = "desktop-cpu-full-direct"


def read(path):
    return json.loads(path.read_bytes())


def require(ok, context):
    if not ok:
        raise ValueError(context)


def stages(profile):
    require(profile in (GPU, CPU), "desktop only")
    spec = read(DOC/"S6_V01_LAUNCH_R12_2026_12_16.json")
    path = DOC/Path(spec["matrix"]["path"]).name
    require(digest(path) == spec["matrix"]["sha256"], "matrix drift")
    rows = {r["id"]:r for r in read(path)["rows"]}
    parent = rows[CPU+"-source-edit-removal-chain"]
    steps = [rows[key] for key in parent["route"]["historical_rows"]]
    require([r["id"] for r in steps] == spec["cases"][:4], "chain order")
    for row in steps:
        route = row["route"]
        validate_plan(route["world_actions"], round_trip=route["mode"]=="round_trip")
    return steps, parent["functional_timeout_seconds"] if profile == CPU else None


def command(profile, row, source, directory, actions, timeout):
    require(profile in (GPU, CPU), "desktop only")
    route = row["route"]
    cmd = [sys.executable, "-B", str(ROOT/"tools/engine_smoke_run.py"), "--world", source,
           "--artifacts", str(directory), "--world-actions", str(actions),
           "--normal-shutdown", "--exact-action-save", "--process-timeout", str(timeout),
           {"round_trip":"--round-trip","startup_observation":"--startup-only"}[route["mode"]]]
    for key in ("fly_seconds","stop_seconds","idle_seconds","render_distance","minimum_chunks","yaw","pitch"):
        cmd.extend(["--"+key.replace("_","-"), str(route[("requested_" if key in ("yaw","pitch") else "")+key])])
    if profile == CPU:
        cmd.append("--force-cpu-backends")
    return cmd


def verify_step(row, folder, expected, seen):
    route = read(folder/"route.json")
    name = route["fixture_world"]
    require(re.fullmatch("EngineSmoke_[0-9a-f]{32}",name) and name not in seen, "fixture identity")
    require(route["source_world_sha256"] == route["prepared_world_sha256"] == expected,
            "wrong predecessor")
    require(route["world_seed"] == row["seed"], "seed")
    trip = row["route"]["mode"] == "round_trip"
    require(route["round_trip"] is trip and route["startup_only"] is (not trip), "mode")
    bot = read(folder/"bot-route.json")
    require(digest(folder/"bot-route.json") == route["bot_route_sha256"] and
            bot["isolated_world"] == name and bot["world_actions"] == row["route"]["world_actions"],
            "action binding")
    require(bot["waypoints"] == row["route"]["waypoints"], "route drift")
    verdict = read(folder/"smoke-verdict.json")
    require(verdict["status"] == "PASS" and
            all(verdict["components"][key]["status"] == "PASS" for key in ("world_actions","normal_shutdown"))
            and read(folder/"world-actions-evidence.json") == verdict["components"]["world_actions"],
            "persisted edit or shutdown failed")
    return name


def admit(row, source, fingerprint):
    """Match the retained cave, including the overlay outside the world tree."""
    from engine_world_actions import read_disk_cell
    spec = read(DOC/"S6_V01_LAUNCH_R13_2026_12_16.json")
    archived = row["preserved_historical_candidate"]
    require(source == archived["source_save"] and
            fingerprint == archived["archived_source_world_sha256"] == spec["world"], "cave identity")
    world = ROOT/"bin/worlds"/source
    require(world_fingerprint(world) == fingerprint, "cave content")
    meta = read(world/"world_data.json")
    require(digest(world/"world_data.json") == archived["current_source_metadata_sha256"] and
            meta["world_seed"] == row["seed"] and meta["resource_packs"]["secondary"] == [spec["pack"]],
            "cave metadata")
    user = read(world/"users.json")["Username"]
    require(all(user[k] == value for k,value in row["pose"].items()), "initial cave pose")
    pack = ROOT/"bin/resource_packs"/spec["pack"]
    require(world_fingerprint(pack) == spec["pack_hash"] and read(pack/"pack.json")["id"] == pack.name,
            "RGB pack")
    cell = row["route"]["world_actions"]["entries"][0]["cell"]
    disk = read_disk_cell(world,cell)
    require(cell == [22,-49,51] and disk["id"] == 560, "stone input")
    for name, material in (("stone",560),("glowstone",376)):
        definition = read(pack/"blocks"/(name+".json"))
        require(definition["id"] == material and definition["name"] == name, "material identity")
    return dict(source=source, fingerprint=fingerprint, catalog=meta["catalog_fingerprint"],
                pack=pack.name, pack_hash=spec["pack_hash"], cell=cell, disk=disk, pose=row["pose"])


def execute(profile, source, fingerprint, artifacts):
    steps, total = stages(profile)
    worlds = ROOT/"bin/worlds"
    require(re.fullmatch("EngineSmoke_[0-9a-f]{32}",source), "owned cave required")
    require(not artifacts.resolve().is_relative_to(worlds.resolve()), "artifacts inside worlds")
    artifacts.mkdir(parents=True, exist_ok=False)
    admit(steps[0],source,fingerprint)
    seen = {source}
    start = time.monotonic()
    for row in steps:
        key = row["id"]
        folder = artifacts/key
        actions = artifacts/(key+".json")
        actions.write_text(json.dumps(row["route"]["world_actions"]))
        require(world_fingerprint(worlds/source) == fingerprint, "input changed")
        timeout = row["functional_timeout_seconds"]
        if total is not None:
            timeout = min(timeout, total-(time.monotonic()-start))
        require(timeout > 0, "chain timeout")
        cmd = command(profile,row,source,folder,actions,timeout)
        with (artifacts/(key+".log")).open("wb") as stream:
            subprocess.run(cmd, check=True, stdout=stream, stderr=subprocess.STDOUT, cwd=ROOT)
        target = verify_step(row, folder, fingerprint, seen)
        require(world_fingerprint(worlds/source) == fingerprint, "source changed during run")
        require((worlds/target/"world_data.json").is_file(), "missing produced save")
        produced = world_fingerprint(worlds/target)
        receipt = dict(command=cmd, source=source, before=fingerprint, target=target, after=produced)
        (artifacts/(key+".handoff.json")).write_text(json.dumps(receipt,indent=2))
        seen.add(target)
        source, fingerprint = target, produced
        require(total is None or time.monotonic()-start <= total, "chain deadline exceeded")
    return source, fingerprint


if __name__ == "__main__":
    for backend in (GPU,CPU):
        rows, deadline = stages(backend)
        previous = "$admitted_cave"
        for row in rows:
            key = row["id"]
            print(json.dumps(dict(profile=backend, total_seconds=deadline, stage=key,
                actions=row["route"]["world_actions"], argv=command(backend,row,previous,key,
                key+".json",row["functional_timeout_seconds"]))))
            previous = "$"+key+".fixture_world"
