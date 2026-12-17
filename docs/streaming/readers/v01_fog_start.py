"""Compare initial fog to the first streaming range without changing the far reference."""
from v01_far_receipt import D, Path, read, verified, inspect, join, json, digest
from collections import Counter


def ranges(q, result, earlier):
    cfg = read(q/"config.optics.json")
    render = cfg["render"]
    end = max(32, cfg["render_distance_chunks"]*16-render["distance_fog_end_margin_blocks"])
    start = max(16, end*render["distance_fog_start_ratio"])
    assert [start,end] == [18,36]
    def distance(ray):
        return [ray["fog"]["renderer_pixel_fog_"+name] for name in ("start","end")]
    old, = earlier["first_rays"]
    first, = result["first_rays"]
    assert earlier["hashes"]["route.json"] and distance(old) == [30.6,36]
    assert first["aligned"] and first["material"]==560 and result["images"][0]["epoch"]==0
    perf, = (q/"logs").glob("perf*.jsonl")
    presented, samples = Counter(), Counter()
    with perf.open() as stream:
        for line in stream:
            if "renderer_pixel_probe" not in line and '"kind":"period"' not in line:
                continue
            r = json.loads(line)
            if r["kind"]=="period":
                presented[r["fog_presented_start_blocks"],r["fog_presented_horizon_blocks"]]+=1
            elif r["kind"]=="renderer_pixel_probe":
                samples[r["renderer_pixel_fog_start"],r["renderer_pixel_fog_end"]]+=1
    return dict(config_sha256=digest(q/"config.optics.json"), expected=[start,end], prior=distance(old),
                observed=distance(first), presented=[[*k,n] for k,n in presented.items()],
                probes=[[*k,n] for k,n in samples.items()],
                passed=distance(first)==[start,end] and presented[start,end]>0 and
                       set(samples)=={(start,end)})


def main():
    spec = read(D/"S6_V01_LAUNCH_R8_2026_12_16.json")
    root = Path(spec["output"]).parent
    old = read(verified(spec["r7"]))
    model = read(verified(read(verified(spec["r3"]))["output"]))["models"]["wet_far"]
    pair, pixels = {}, {}
    for k in ("ON","OFF"):
        result = pair[k] = inspect(root,spec,model,k)
        pixels[k] = join(root/k,result,model)
        result["ranges"] = ranges(root/k,result,old["results"][k])
        result["scene_delta_rgb"] = [x-round(y) for x,y in zip(
            result["first_rays"][0]["scene_rgba"],model["prediction"]["final_rgb"])]
        print(k,result["ranges"],result["scene_delta_rgb"],flush=True)
    a,b = pair.values()
    same = (a["first_camera"]==b["first_camera"] and
            a["images"][0]["pose"]==b["images"][0]["pose"] and
            all(r["images"][0]["aligned"] for r in pair.values()))
    pair["comparison"] = dict(same_camera=same)
    if same:
        delta = bytes(abs(x-y) for x,y in zip(pixels["ON"],pixels["OFF"]))
        changed = [i//4 for i in range(0,len(delta),4) if any(delta[i:i+4])]
        if changed:
            xs = [i%2560 for i in changed]
            pair["comparison"]["bounds_top_left"] = [min(xs),min(changed)//2560,max(xs),max(changed)//2560]
        pair["comparison"].update(max_rgba=[max(delta[i::4]) for i in range(4)],changed_pixels=len(changed))
    print(pair["comparison"])
    Path(spec["output"]).write_text(json.dumps(pair,indent=2))
    assert all(r["ranges"]["passed"] for r in (a,b))


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    main()
