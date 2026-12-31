"""R6 fixed far pilot. A periodic PNG without a matching receipt is not a pose."""
from collections import Counter
import struct
from v01_pose import D, Path, read, verified, digest, json, sample
from engine_wet_rgb_reference import _same_numbers, _point
from v01_triangle import value


def inspect(root, spec, model, phase):
    q = root/phase
    command = spec["commands"][phase]
    outcome = read(root/(phase+".outcome.json"))
    assert outcome["command"] == command["command"] and outcome["restored"]
    route = read(q/"route.json")
    assert route["source_world_sha256"] == spec["world"]
    assert route["config_sha256"] == command["config_sha256"] == digest(q/"config.optics.json")
    assert route["exe_sha256"] == read(root/"release-provenance.json")["exe_sha256"]
    report = read(q/"flight_sim_report.json")
    assert report["strict_no_relocation"] and not report["teleport_cruise"]
    assert report["diagnostic_relocations_after_start"] == report["rider_carry_assignments_after_start"] == 0
    smoke = read(q/"smoke-verdict.json")
    parts = smoke["components"]
    assert all(parts[k]["status"]=="PASS" for k in ("runtime","build_provenance","startup","normal_shutdown"))
    window = sample(q/"window.jsonl",report["resolution"])
    assert window == parts["qhd_window"] and window["status"]=="PASS"
    with (q/"window.jsonl").open() as stream:
        frames = [f for f in map(json.loads,stream) if "frame" in f]
    camera = model["camera"]
    direction = model["recipe"]["direction"]
    aligned = [f for f in frames if _same_numbers(f["eye"],camera,.025)
               and _same_numbers(f["camera"]["front"],direction,.005)]
    poses = {f["streaming_frame_epoch"] for f in aligned}
    assert len(poses)==len(aligned)
    fragments = q/"opaque-fragments.jsonl"
    assert fragments.exists()==(phase=="ON")
    candidates = []
    if fragments.exists():
        with fragments.open() as stream:
            for p in map(json.loads,stream):
                assert (p["x"],p["y"])==(1280,720) and p["count"]<=64
                if p["epoch"] in poses:
                    exact = [i for i,h in enumerate(p["hits"]) if value(h[0])==p["depth"]]
                    candidates.append(dict(epoch=p["epoch"],exact=exact,packet=p))
    perf, = (q/"logs").glob("perf*.jsonl")
    modes, rays = Counter(), Counter()
    with perf.open() as stream:
        for line in stream:
            if "renderer_pixel_probe" not in line and '"kind":"period"' not in line:
                continue
            r = json.loads(line)
            if r["kind"]=="period" and r["backend_mesher"]:
                modes[tuple(r["backend_"+k] for k in ("mesher","store","cull","lighting_mode"))]+=1
            if r["kind"]=="renderer_pixel_probe":
                ok = (_same_numbers(_point(r,"camera_pos"),camera,.025)
                      and _same_numbers(_point(r,"ray_origin"),camera,.025)
                      and _same_numbers(_point(r,"ray_direction"),direction,.005))
                rays[ok,r["frame_epoch"] in poses]+=1
    assert set(modes)=={("gpu_greedy","mdi_vertex_pool","gpu_frustum","gpu_full")}
    images = []
    for path in sorted((q/"captures").glob("*.png")):
        assert struct.unpack(">II",path.read_bytes()[16:24])==(2560,1440)
        images.append(dict(file=path.name,sha256=digest(path),receipt=path.with_suffix(".png.json").exists()))
    return dict(frames=len(frames), first=frames[0]["eye"],last=frames[-1]["eye"],
        delta_y=frames[-1]["eye"][1]-camera[1],aligned=sorted(poses),candidates=candidates,
        scale=frames[0]["scale"],modes=[[*k,n] for k,n in modes.items()],rays=[[*k,n] for k,n in rays.items()],
        images=images,components={k:v["status"] for k,v in parts.items()},status=smoke["status"],
        hashes={p.name:digest(p) for p in [q/"route.json",q/"window.jsonl",q/"smoke-verdict.json",
                q/"flight_sim_report.json",perf,fragments] if p.exists()})


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_V01_LAUNCH_R6_2026_12_16.json")
    root = Path(spec["output"]).parent
    model = read(verified(read(verified(spec["r3"]))["output"]))["models"]["wet_far"]
    pair = {}
    for phase in ("ON","OFF"):
        result = pair[phase] = inspect(root,spec,model,phase)
        print(phase,result["frames"],result["aligned"][:10],len(result["candidates"]),result["rays"],len(result["images"]))
    Path(spec["output"]).write_text(json.dumps(pair,indent=2))
