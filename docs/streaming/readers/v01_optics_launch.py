"""Exercise the real smoke CLI up to, but excluding, the native flight child."""
import os
import shutil
import sys
import tempfile
from unittest.mock import patch
from a09_visual_join import D, Path, read, verified, json

ROOT = D.parents[1]
sys.path.insert(0,str(ROOT/"tools"))
import engine_smoke_run as smoke
import engine_optics_layers as dry


class Boundary(Exception):
    pass


def trial(command, model, phase, cpu, saved):
    with tempfile.TemporaryDirectory(dir=Path(command[6]).parent.parent.parent) as tmp:
        root = Path(tmp)
        runtime = root/"bin"
        source = runtime/"worlds/World_261"
        (source/"chunks").mkdir(parents=True)
        for file in ("users.json","world_data.json","creatures.json"):
            if (saved/file).is_file():
                shutil.copyfile(saved/file,source/file)
        blocks = runtime/"resource_packs"/dry.PRIMARY/"blocks"
        blocks.mkdir(parents=True)
        for name in ("stone","water","glowstone"):
            file = name+".json"
            shutil.copyfile(ROOT/"bin/resource_packs"/dry.PRIMARY/"blocks"/file,blocks/file)
        original = (ROOT/"bin/config.json").read_bytes()
        (runtime/"config.json").write_bytes(original)
        (runtime/"Cubatarium.exe").write_bytes(b"offline")
        before = smoke.world_fingerprint(source)
        args = command[2:].copy()
        out = root/"trial"
        args[args.index("--artifacts")+1] = str(out)
        inherited = dict(CUBA_WEST_WET_PACKET_PATH="old", CUBA_QHD_OWNER_LOG="old",
                         CUBA_QHD_FRAGMENT_LOG="old", CUBATARIUM_FORCE_CPU="1")
        with patch.object(smoke,"ROOT",root), patch.object(sys,"argv",args), patch.dict(os.environ,inherited), \
                patch("flight_sim_run.exe_writable",return_value=True), \
                patch("engine_build_provenance.inspect_build",return_value={}), \
                patch.object(smoke.subprocess,"check_output",return_value="offline"), \
                patch.object(smoke.subprocess,"Popen",side_effect=Boundary) as launch:
            try:
                smoke.main()
            except Boundary:
                pass
            launch.assert_called_once()
            env = launch.call_args.kwargs["env"]
            child = launch.call_args.args[0]
        assert child[1].endswith("flight_sim_run.py") and "--strict-no-relocation" in child
        assert "--no-hold-forward" in child and "--normal-shutdown" in child
        assert (runtime/"config.json").read_bytes()==original and not (runtime/".engine-smoke.lock").exists()
        assert smoke.world_fingerprint(source)==before
        route = read(out/"route.json")
        assert route["opaque_observer"]==phase
        assert route["pitch"]==model["pitch"] and route["yaw"]==model["yaw"]
        assert read(out/"bot-route.json")["waypoints"]==[]
        fixture = runtime/"worlds"/route["fixture_world"]
        assert read(fixture/"world_data.json")["environment"]["weather_auto"]["auto_enabled"]
        assert not any(n.startswith("CUBA_WEST_") for n in env)
        assert "CUBA_QHD_OWNER_LOG" not in env and env["CUBA_QHD_RAY_LIGHT"]=="1"
        assert env.get("CUBA_QHD_FRAGMENT_LOG")== (str(out/"opaque-fragments.jsonl") if phase=="ON" else None)
        assert env.get("CUBATARIUM_FORCE_CPU")==("1" if cpu else None)
        assert env["CUBA_RGB_REFERENCE"]=="1"
        render = read(out/"config.optics.json")["render"]
        assert render["lighting_mode"]=="full" and render["gpu_packed_meshing"] is not cpu
        assert render["async_meshing"]
        return route["config_sha256"]


def main():
    spec = read(D/"S6_V01_LAUNCH_R5_2026_12_16.json")
    inputs = read(verified(read(verified(spec["r3"]))["output"]))
    fixtures = read(verified(read(verified(spec["r4"]))["output"]))
    saved = Path(read(verified(inputs["candidate"]))["saves"]["W261"]["sealed_source_path"])
    for extra in (dict(walking=True),dict(force_cpu_backends=True),dict(world_actions={})):
        try:
            smoke.run("World_261",Path(spec["artifacts"]),fixture_scene=dry.SCENE,
                      startup_only=True,normal_shutdown=True,qhd_window=True,render_distance=4,
                      observe_bound_light=True,optics_observer="OFF",**extra)
        except ValueError as exc:
            assert "stationary isolated" in str(exc)
        else:
            raise AssertionError("invalid mode accepted")
    results = {}
    for name,row in inputs["entries"].items():
        if not row["ray"] or row["backend"]=="gles-full":
            continue
        cpu = row["backend"]=="desktop-cpu-full-direct"
        phases = {}
        for phase in ("ON","OFF"):
            command = ["python","-B","tools/engine_smoke_run.py","--world","World_261",
                       "--artifacts",str(Path(spec["artifacts"])/name/phase),
                       "--fixture-scene",fixtures[row["ray"]]["scene"],"--optics-observer",phase,
                       "--startup-only","--normal-shutdown","--qhd-window","--observe-bound-light",
                       "--render-distance","4","--minimum-chunks","8","--fly-seconds","65",
                       "--process-timeout","510"]
            if cpu:
                command.extend(["--force-cpu-backends","--no-packed-meshing"])
            sha = trial(command,inputs["models"][row["ray"]],phase,cpu,saved)
            phases[phase] = dict(command=command,config_sha256=sha)
        assert phases["ON"]["config_sha256"]==phases["OFF"]["config_sha256"]
        results[name] = phases
        print(name,flush=True)
    assert len(results)==10
    Path(spec["output"]).write_text(json.dumps(results,indent=2))


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    main()
