"""CPU Full direct hidden top-face control using native smoke and exact frame joins."""
import json
from pathlib import Path
import sys
import time

D = Path(__file__).resolve().parents[1]
ROOT = D.parents[1]
sys.path.insert(0,str(ROOT/"tools"))
import engine_hidden_face_native_control as hidden
import engine_smoke_run as smoke
from engine_bound_field_evidence import read_bound_field


def read(path):
    return json.loads(path.read_bytes())


spec = read(D/"S6_V01_LAUNCH_R17_2026_12_16.json")
out = Path(spec["artifacts"])
runtime = ROOT/"bin"


def check_inputs():
    for key in ("api","matrix","r14","runner","shader","config"):
        item = spec[key]
        assert smoke.digest(Path(item["path"])) == item["sha256"], key
    assert smoke.digest(runtime/hidden.SHADER) == spec["shader"]["sha256"]
    assert smoke.world_fingerprint(runtime/"worlds"/hidden.WORLD) == spec["world"]


def run(phase):
    options = dict(spec["options"][phase])
    folder = out/phase
    assert Path(options["artifacts"]) == folder
    options["artifacts"] = folder
    assert options["process_timeout"] == 240 and options["hidden_face_phase"] == phase
    started = time.monotonic()
    try:
        verdict = smoke.run(**options)
    finally:
        check_inputs()
    components = {k:v["status"] for k,v in verdict["components"].items()}
    report = dict(phase=phase,seconds=time.monotonic()-started,aggregate=verdict["status"],
                  components=components,restored=True)
    (out/(phase+".json")).write_text(json.dumps(report,indent=2))
    print(report)
    assert all(components[k]=="PASS" for k in hidden.LIVE_COMPONENTS)


def verify():
    scene, rays = hidden.references(ROOT)
    result = hidden.verify(out,scene,rays,out)
    result["observed"] = {}
    for phase in hidden.PHASES:
        folder = out/phase
        config = read(folder/"config.unpacked-meshing.json")["render"]
        assert config["lighting_mode"] == "full" and config["gpu_packed_meshing"] is False
        route = read(folder/"route.json")
        assert route["source_world_sha256"] == spec["world"]
        assert route["diagnostic_environment"]["CUBATARIUM_FORCE_CPU"] == "1"
        logs = sorted((folder/"logs").glob("*.log.INFO.*"))
        backend = set()
        for path in logs:
            with path.open(errors="replace") as stream:
                for line in stream:
                    if "[RenderBackend] Bound " in line:
                        backend.add(line.split("[RenderBackend] Bound ")[1].strip())
        assert backend == {"mesher=cpu_greedy store=cpu_staging cull=cpu_frustum"}
        trace = folder/"joined-opaque-depth.jsonl"
        count = 0
        with trace.open() as stream:
            for row in map(json.loads,stream):
                pixel = hidden.field(row,"x"),hidden.field(row,"y")
                if pixel not in hidden.PIXELS or (phase=="omission" and pixel==hidden.TARGET):
                    continue
                field = read_bound_field(row)
                assert field and field["draw_table"] is False and field["geometry_command"][0]>0
                assert row["renderer_pixel_opaque_light_source_kind"] == 1
                count += 1
        assert count == len(result["common_frames"])*(1 if phase=="omission" else 2)
        paths = [folder/p for p in ("route.json","fixture.json","flight_sim_report.json",
                 "hidden-face-shader.json","smoke-verdict.json","legacy-gates.json")]
        perf, = (folder/"logs").glob("perf*.jsonl")
        result["observed"][phase] = dict(direct=count,backend=sorted(backend),
            legacy=read(folder/"legacy-gates.json").get("pass"),run=read(out/(phase+".json")),
            hashes={str(p.relative_to(folder)):smoke.digest(p) for p in [*paths,perf,trace,*logs]})
    (out/"joined.json").write_text(json.dumps(result,indent=2))
    print(result["status"],len(result["common_frames"]))


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    check_inputs()
    if sys.argv[1]=="verify":
        verify()
    else:
        run(sys.argv[1])
