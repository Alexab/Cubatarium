"""Indexed greedy fragment candidates. Never infer ownership from execution order."""
from v01_draw import (D, Path, read, verified, digest, json, inspect_grid, evidence,
                      current, progress, inspect, classify_stages, Counter)
import math
import struct


def value(word):
    return struct.unpack("<f",struct.pack("<I",word))[0]


def fragments(root, grid):
    path = root.parent/(root.name+"-fragment.jsonl")
    packets = {}
    caps = set()
    max_count = 0
    with path.open() as stream:
        for p in map(json.loads,stream):
            key = p["probe"],p["epoch"],p["x"],p["y"]
            assert key not in packets and 0 <= p["depth"] <= 1
            major,minor,slots,bits,kind = p["gl"]
            assert (major,minor)>=(3,3) and slots>=8 and bits==24 and kind==35863
            caps.add(tuple(p["gl"]))
            assert len(p["hits"]) == min(p["count"],32)
            max_count = max(max_count,p["count"])
            for hit in p["hits"]:
                assert len(hit)==16 and hit[-2:]==list(key[-2:])
                assert 0<=value(hit[0])<=1 and all(math.isfinite(value(i)) for i in hit[8:12])
            packets[key] = p
    assert len(caps)==1 and max_count>0
    with (root/"window.jsonl").open() as stream:
        frames = {f["streaming_frame_epoch"]:f for f in map(json.loads,stream) if "frame" in f}
    perf, = (root/"logs").glob("perf*.jsonl")
    results, stages, detail = Counter(), Counter(), []
    with perf.open() as stream:
        for line in stream:
            if "renderer_pixel_probe" not in line:
                continue
            r = json.loads(line)
            if r["kind"]!="renderer_pixel_probe" or not r["renderer_pixel_opaque_surface_valid"]:
                continue
            key = r["renderer_pixel_probe_id"],r["frame_epoch"],r["renderer_pixel_x"],r["renderer_pixel_y"]
            if key not in packets:
                assert key[-2:]==(1280,720)
                results[current(r,frames[key[1]]),"unrecorded_center"] += 1
                continue
            p = packets[key]
            assert abs(r["renderer_pixel_pretransparent_depth"]-p["depth"])<0.000001
            verdict = current(r,frames[key[1]])
            stage = classify_stages(r["renderer_pixel_primary_stages"],r["renderer_pixel_primary_depth_steps"])
            exact = [h for h in p["hits"] if value(h[0]) == p["depth"]]
            outcome = ("overflow" if p["count"]>32 else "absent" if not p["count"] else
                       "unequal" if not exact else "multiple" if len(exact)>1 else "single")
            results[verdict,outcome] += 1
            if verdict=="missing_capture":
                stages[stage,outcome] += 1
            if outcome=="single":
                h = exact[0]
                bound = r["renderer_pixel_opaque_bound_field"]
                conflict = []
                if bound["captured"]:
                    match = (p["program"]==bound["program"] and h[4:8]==bound["handle"]
                             and h[3]==r["renderer_pixel_opaque_vertex_light_face_index"])
                    count, _, base = bound["geometry_command"]
                    within = h[1]*3+2 < count and (not bound["draw_table"] or base <= h[2] < base+count)
                    if not match or not within:
                        for issue,ok in (("handle",h[4:8]==bound["handle"]),("face",h[3]==r["renderer_pixel_opaque_vertex_light_face_index"]),
                                         ("program",p["program"]==bound["program"]),("bounds",within)):
                            if not ok:
                                conflict.append(issue)
                                stages["conflict",issue] += 1
                    stages["existing_binding",str(match)] += 1
                    stages["mdi_bounds" if bound["draw_table"] else "direct_primitive_only",str(within)] += 1
                    stages["table_mode",str(h[13]==int(bound["draw_table"]))] += 1
                    stages["physical",str(h[12])] += 1
                if verdict!="current_draw" or conflict:
                    detail.append(dict(key=key,conflict=conflict,prior_handle=bound["handle"],prior_face=r["renderer_pixel_opaque_vertex_light_face_index"],stage=stage,verdict=verdict,primitive=h[1],
                        vertex=h[2],face=h[3],handle=h[4:8],surface=list(map(value,h[8:11])),
                        plane=value(h[11]),physical=h[12],table=h[13]))
    assert sum(results.values())==sum(grid["total"].values())
    return dict(sha256=digest(path),caps=list(caps),max_count=max_count,packets=len(packets),
                results=[[*k,v] for k,v in results.items()],stages=[[*k,v] for k,v in stages.items()],
                detail=detail)

if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_PIXEL_R4_2026_12_13.json")
    root = Path(spec["artifacts"])
    old = verified(read(verified(spec["r3"]["contract"]))["r3"])
    matrix, baseline = read(verified(spec["matrix"])), read(verified(spec["baseline"]))
    result = {}
    for key in ("stock","cpu"):
        before = inspect(old.parent/key,read(old)[key]["grid"],True)
        assert before["gaps"] == ({"indices":124,"no_indices":117} if key=="stock" else {"indices":157})
        grid = inspect_grid(spec,matrix,key,baseline)
        assert grid["total"] is not None
        summary = grid["evidence"]["summary"]
        assert len(summary["inspection"]["views"]) == 24 and summary["components"]["controller_replay"] == "PASS"
        work = progress(root/key)
        assert not work["faults"]
        draw = inspect(root/key,grid)
        live = evidence(root/key,grid,{(-4,3,-1)})
        frag = fragments(root/key,grid)
        print(key,frag["caps"],frag["results"],frag["stages"],flush=True)
        result[key] = dict(fragments=frag,before=before,draw=draw,grid=grid,progress=work,live=live)
        print(key,draw["total"],draw["missing_stage_cap_steps_count"],flush=True)
    (root/"pixel-join.json").write_text(json.dumps(result,indent=2))
