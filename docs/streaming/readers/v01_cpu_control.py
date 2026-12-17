"""Air-border CPU direct control. Reuse the smoke lease and Release shader overlay."""
from contextlib import contextmanager, redirect_stdout
from pathlib import Path
import json
import sys
import time

from v01_cpu_zero import ROOT, D, read, replay, zero, digest
import engine_smoke_run as smoke
from engine_build_provenance import inspect_build

spec = read(D/"S6_V01_LAUNCH_R16_2026_12_16.json")
out = Path(spec["artifacts"])
runtime = ROOT/"bin"


def verified(record):
    path = Path(record["path"])
    assert digest(path) == record["sha256"]
    return path


def sources():
    for key in ("matrix","reader","shader","config"):
        verified(spec[key])
    assert digest(runtime/zero.SHADER) == zero.ORDINARY_SHA
    prior = read(verified(spec["r15"]))
    baseline = Path(prior["artifacts"])/"baseline"
    proof = inspect_build(ROOT,runtime/"Cubatarium.exe")
    assert proof["status"] == "PASS"
    assert proof["record_sha256"] == read(baseline/"route.json")["build_provenance"]["record_sha256"]
    pilot = read(verified(spec["baseline"]))
    assert all(digest(baseline/name)==value for name,value in pilot["hashes"].items())
    return prior,baseline,proof,pilot


def run(phase):
    assert phase in ("zero","restored")
    prior,baseline,proof,pilot = sources()
    folder = out/phase
    args = prior["command"][2:]
    assert args[args.index("--world")+1] == zero.WORLD
    assert args[args.index("--fixture-scene")+1] == "dry-rgb-air-border"
    assert {"--force-cpu-backends","--no-packed-meshing","--normal-shutdown"} <= set(args)
    args[args.index("--artifacts")+1] = str(folder)
    lease = smoke.isolated_fixture

    @contextmanager
    def cpu_fixture(root,world,artifacts):
        assert root == runtime and world == zero.WORLD and artifacts == folder
        with lease(root,world,artifacts) as pair:
            assert pair[1] == zero.WORLD_SHA
            with zero.shader_overlay(ROOT,root,artifacts,phase,proof):
                yield pair

    previous = sys.argv
    started = time.monotonic()
    code = None
    with (out/(phase+".log")).open("x") as log:
        try:
            sys.argv = args
            smoke.isolated_fixture = cpu_fixture
            with redirect_stdout(log):
                code = smoke.main()
        finally:
            smoke.isolated_fixture = lease
            sys.argv = previous
            result = dict(phase=phase,seconds=time.monotonic()-started,exit=code,args=args,
                          config=digest(runtime/"config.json"),shader=digest(runtime/zero.SHADER),
                          world=smoke.world_fingerprint(runtime/"worlds"/zero.WORLD))
            (out/(phase+".json")).write_text(json.dumps(result,indent=2))
            assert result["config"] == spec["config"]["sha256"]
            assert result["shader"] == zero.ORDINARY_SHA and result["world"] == zero.WORLD_SHA
    print(phase,code,result["seconds"])


def identity(q):
    route = read(q/"route.json")
    scene = read(q/"fixture.json")
    pack = scene["rgb_fixture"]
    assert digest(q/"bot-route.json") == route["bot_route_sha256"]
    return dict(route={k:route[k] for k in ("exe_sha256","world_seed","source_world_sha256",
                    "config_sha256","bot_route_sha256","render_distance_override","fly_seconds",
                    "idle_seconds","stop_seconds","yaw","pitch","minimum_chunks")},
                release=route["build_provenance"]["record_sha256"],
                materials=pack["source_material_sha256"],
                textures={k:v for k,v in pack["files_sha256"].items() if k!="pack.json"},
                scene={k:v for k,v in scene.items() if k!="rgb_fixture"})


def verify():
    prior,baseline,proof,pilot = sources()
    common = identity(baseline)
    result = {"baseline":pilot}
    for phase in ("zero","restored"):
        q = out/phase
        assert identity(q) == common, phase
        state = read(out/(phase+".json"))
        assert state["exit"] == (1 if phase=="zero" else 2)
        assert state["world"] == zero.WORLD_SHA and state["shader"] == zero.ORDINARY_SHA
        assert state["config"] == spec["config"]["sha256"]
        active = zero.ZERO_SHA if phase=="zero" else zero.ORDINARY_SHA
        assert read(q/zero.SHADER_RECEIPT) == dict(phase=phase,source=zero.ORDINARY_SHA,
                   installed=active,before_rollback=active,restored=zero.ORDINARY_SHA,tracked_after=zero.ORDINARY_SHA)
        evidence = replay(q,phase)
        expected = dict(pilot["components"])
        if phase=="zero":
            expected[zero.RGB] = "FAIL"
        assert evidence["components"] == expected
        result[phase] = evidence
    (out/"joined.json").write_text(json.dumps(result,indent=2))
    print({k:(v["positive"],v["rgb"]["faults"]) for k,v in result.items()})


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    if sys.argv[1]=="verify":
        verify()
    else:
        run(sys.argv[1])
