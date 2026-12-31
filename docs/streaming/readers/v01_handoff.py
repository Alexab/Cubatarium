"""Evaluate the authored 26-block case separately from the original eight-block ray."""
from collections import Counter
from v01_far_receipt import D, Path, read, verified, inspect, join, json, _point, _same_numbers
from engine_wet_rgb_reference import HANDOFF_CASE, CASES, predict, evaluate


def trace(q, model, result):
    perf, = (q/"logs").glob("perf*.jsonl")
    cfg = read(q/"config.optics.json")
    render = cfg["render"]
    end = cfg["render_distance_chunks"]*16-render["distance_fog_end_margin_blocks"]
    assert [end*render["distance_fog_start_ratio"], end] == model["recipe"]["air_range"] == [16,36]
    with (q/"window.jsonl").open() as stream:
        frames = {f["streaming_frame_epoch"]:f for f in map(json.loads,stream) if "frame" in f}
    groups, ranges, samples = Counter(), Counter(), {}
    packets = {}
    if q.name == "ON":
        with (q/"opaque-fragments.jsonl").open() as stream:
            for a in map(json.loads,stream):
                key = (a["epoch"],a["probe"])
                assert key not in packets
                packets[key] = a
    materials = []
    for log in (q/"logs").glob("*.log.INFO.*"):
        for line in log.open(errors="replace"):
            if "[RgbReferenceMaterial] " in line:
                m = json.loads(line.split("[RgbReferenceMaterial] ",1)[1])
                if m["material_id"]==560:
                    materials.append(m)
    diagnostic = Counter()
    colors = Counter()
    expected = model["prediction"]
    assert expected == json.loads(json.dumps(predict(CASES[HANDOFF_CASE])))
    with perf.open() as stream:
        for line in stream:
            if "renderer_pixel_probe" not in line:
                continue
            row = json.loads(line)
            if row["kind"]!="renderer_pixel_probe":
                continue
            epoch = row["frame_epoch"]
            x,y = row["renderer_pixel_x"],row["renderer_pixel_y"]
            if (x,y)!=(1280,720):
                continue
            probe = row["renderer_pixel_probe_id"]
            p = "renderer_pixel_"
            receipt = dict(schema="engine-wet-rgb-join.v1",case=HANDOFF_CASE,frame_epoch=epoch,
                           probe_id=probe,pixel=[x,y])
            verdict = evaluate(HANDOFF_CASE,receipt,[row],native_submerged=True)
            origin, direction = _point(row,"ray_origin"), _point(row,"ray_direction")
            aligned = (epoch in result["aligned"] and _same_numbers(origin,model["camera"],.025)
                       and _same_numbers(direction,model["recipe"]["direction"],.005))
            fog = [row[p+"fog_"+k] for k in ("start","end")]
            ranges[tuple(fog)] += 1
            key = (aligned,verdict["status"],verdict["reason"])
            groups[key] += 1
            if aligned or epoch == 0:
                assert (epoch,probe) not in samples
                hit = row[p+"opaque_hit_distance"]
                rgb = list(row[p+"rgba"].to_bytes(4,"big"))[:3]
                colors[tuple(rgb)] += 1
                packet = packets.get((epoch,probe))
                if packet and len(packet.get("triangles",{})) == 1:
                    j,t = next(iter(packet["triangles"].items()))
                    if t and t["light"]:
                        light = t["light"]
                        code = packet["shader_light"][int(j)]
                        if (t["material"]==560 and packet["hits"][int(j)][3]==4 and
                                light["valid"] and light["current"] and light["epoch"]==epoch and
                                code==light["sample"]==0 and row[p+"shader_day_factor"]==1 and
                                row[p+"shader_sky_scale"]==1 and fog==[16,36] and hit>8):
                            # Diagnostic replay only. The authored reference above is unchanged.
                            ambient = row[p+"shader_min_ambient"]*.8
                            air = ((hit-16)/20)**(row[p+"fog_density"]*row[p+"fog_env_multiplier"])
                            weight = air*(1-air)
                            replay = [round(weight*f*ambient+(1-weight)*w)
                                      for f,w in zip((180,96,48),(24,80,176))]
                            diagnostic[tuple(x-y for x,y in zip(rgb,replay))]+=1
                samples[epoch,probe] = dict(receipt=receipt,frame=frames[epoch]["frame"],
                    direction=direction,origin=origin,aligned=aligned,verdict=verdict,
                    distance=hit,residual=hit-expected["distance"],fog=fog,
                    material=row[p+"opaque_vertex_light_block_id"],face=row[p+"opaque_vertex_light_face_index"],
                    rgb=rgb,delta=[v-w for v,w in zip(rgb,expected["final_rgb"])])
    return dict(materials=materials,colors=[[*k,n] for k,n in colors.items()],
                diagnostic_delta=[[*k,n] for k,n in diagnostic.items()],groups=[[*k,v] for k,v in groups.items()], ranges=[[*k,v] for k,v in ranges.items()],
                samples=list(samples.values()))


def main():
    spec = read(D/"S6_V01_LAUNCH_R9_2026_12_16.json")
    root = Path(spec["output"]).parent
    old = read(verified(spec["r8"]))
    models = read(verified(read(verified(spec["r3"]))["output"]))["models"]
    assert models["wet_far"]["recipe"]["air_range"] == [4,12]
    assert all(old["results"][k]["scene_delta_rgb"] == [-111,-60,8] for k in ("ON","OFF"))
    model = models[HANDOFF_CASE]
    pair, pixels = {}, {}
    for k in ("ON","OFF"):
        result = pair[k] = inspect(root,spec,model,k)
        pixels[k] = join(root/k,result,model)
        result["trace"] = t = trace(root/k,model,result)
        print(k,result["frames"],len(result["aligned"]),t["groups"],t["ranges"],flush=True)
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


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    main()
