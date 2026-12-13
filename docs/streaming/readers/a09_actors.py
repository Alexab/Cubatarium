"""Reproduce the isolated actor census or verify its retained evidence."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

if not __debug__:
    raise RuntimeError("Assertions required")
r = Path.cwd()
sys.path.insert(0, str(r / "tools"))
from engine_build_provenance import source_snapshot, validate_record
from engine_smoke_run import isolated_fixture, world_fingerprint

d = r / "docs/streaming"
b = r / "build/desktop-msvc/s4-blockmerge-source/a09-actors-r1"
rigs = sys.argv[1:2] == ["--rigs"]
appearance = rigs or sys.argv[1:2] == ["--appearance"]
if appearance:
    b = b.parent / ("a09-rigs-r1" if rigs else "a09-appearance-r1")
actor = b / "actor"
runtime = r / "bin"


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def save(path, data):
    with path.open("x", encoding="utf-8") as f:
        json.dump(data, f, indent=2)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


spec = read(d / "S4_02_A09_VISUAL_2026_12_13.json")
qa = read(d / "S4_02_A09_VISUAL_ACTOR_2026_12_13.json")
world = r / spec["world"]
source = source_snapshot(r)


def restored():
    assert sha(runtime / "config.json") == spec["config"]["sha256"]
    assert world_fingerprint(world) == spec["source_world_sha256"]


if sys.argv[1 + int(appearance):] == ["--run"]:
    restored()
    b.mkdir()
    provenance = read(r / "build/desktop-msvc/release-provenance.json")
    validate_record(provenance, source, runtime / "Cubatarium.exe")
    save(b / "provenance.json", provenance)
    behavior = runtime / "qa_behavior.txt"
    assert not behavior.exists()
    with isolated_fixture(runtime, world.name, actor) as (fixture, digest):
        assert digest == spec["source_world_sha256"]
        def adapt(value):
            return value.replace(spec["artifacts"], str(b)).replace("{isolated_world}", fixture.name)
        cmd = [adapt(v) for v in qa["commands"]["actor"]]
        flags = {k: adapt(v) for k, v in qa["env"].items()}
        flags["CUBA_FLIGHT_QA_BEHAVIOR"] = "human,human,badger"
        env = {k: v for k, v in os.environ.items() if not k.startswith(("CUBA_", "CUBATARIUM_"))}
        env.update(flags)
        (b / "actor-domain").mkdir()
        (actor / "captures").mkdir()
        save(b / "launch.json", dict(command=cmd, flags=flags, fixture=fixture.name))
        with (b / "actor.log").open("xb") as log:
            run = subprocess.run(cmd, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=720)
        save(b / "exit.json", run.returncode)
    if behavior.exists():
        behavior.rename(actor / behavior.name)
    assert source == source_snapshot(r)
    restored()

flight = read(actor / "flight_sim_report.json")
assert flight["world"] == read(b / "launch.json")["fixture"]
assert flight["strict_no_relocation"] and not flight["diagnostic_relocations_after_start"]
assert read(actor / "desktop-normal-shutdown.json")["context_released"]
legacy = read(actor / "legacy-gates.json")
assert legacy["process_rc"] == 0 and not legacy["hang_killed"]
def check_storage(row, worlds):
    fields = ("local_bytes", "shared_backing", "poses", "matrices", "bounds")
    if appearance:
        fields += ("cache_bytes", "control_bytes", "scratch_bytes")
        assert row["worlds"] == worlds and row["cache_bytes"] > 0
        assert row["entries"] >= row["cache_sources"] >= row["shared_sources"] >= 0
        assert row["sources"] >= row["shared_sources"]
        assert row["unique_sources"] == row["sources"] + row["cache_sources"] - row["shared_sources"]
        assert bool(row["cache_sources"]) == bool(row["control_bytes"])
    if rigs:
        fields += ("hierarchy_bytes", "skin_bytes", "clip_bytes", "name_bytes")
        assert row["gltf"] + row["skeletons"] <= row["visuals"]
        assert row["hierarchies"] <= row["skeletons"] and row["palettes"] <= row["gltf"]
        assert bool(row["hierarchies"]) == bool(row["hierarchy_bytes"])
        assert bool(row["gltf"]) == bool(row["clip_bytes"])
    assert row["selected_bytes"] == sum(row[k] for k in fields)


phases = {}
for phase in ("menu", "in-game", "frame-60", "terminal"):
    report = read(b / "actor-domain" / ("flight-" + phase + ".json"))
    assert report["phase"] == phase
    row = report["actor_storage"]
    assert row["supported"] and row["visuals"] >= row["references"] >= row["sources"]
    check_storage(row, report["worlds"])
    if rigs:
        assets = report["retained_visual_asset_storage"]
        assert assets["status"] == "PASS" and not assets["unmeasured_references"]
        assert assets["assets"]["palette"]["references"]["world"] == row["palettes"]
    phases[phase] = row
print(phases)
end = phases["terminal"]
if rigs:
    assert min(end[k] for k in ("hierarchies", "skin_bytes", "clip_bytes", "palettes")) > 0
    for name in ("hierarchies", "gltf"):
        try:
            check_storage(dict(end, **{name: 0}), end["worlds"])
        except AssertionError:
            continue
        raise AssertionError(name)
if appearance:
    assert end["shared_sources"] > 0
    for key in ("unique_sources", "selected_bytes", "worlds"):
        try:
            check_storage(dict(end, **{key: end[key]+1}), end["worlds"])
        except AssertionError:
            continue
        raise AssertionError(key)
assert end["references"] > end["sources"] > 0 and end["shared_backing"] > 0
assert end["skeletons"] >= 2 and end["bones"] and end["poses"] and end["matrices"]
result = dict(phases=phases, legacy_pass=legacy["pass"], exit_code=read(b / "exit.json"),
              source=read(b / "provenance.json")["source"]["sha256"],
              hashes={str(p.relative_to(b)): sha(p) for p in sorted(b.rglob("*.json"))
                      if p.name != "verification.json" and "captures" not in p.parts})
out = b / "verification.json"
if out.exists():
    assert read(out) == result
else:
    save(out, result)
