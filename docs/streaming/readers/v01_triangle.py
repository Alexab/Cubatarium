"""Indexed greedy fragment candidates. Never infer ownership from execution order."""
from v01_draw import (D, Path, read, verified, digest, json, inspect_grid, evidence,
                      current, progress, inspect, classify_stages, Counter)
import math
import struct


def value(word):
    return struct.unpack("<f",struct.pack("<I",word))[0]


def triangle(p, slot, h, r):
    t = p["triangles"][str(slot)]
    if not t:
        return ["unresolved"]
    enabled, mode, winding, provoking, depth = p["raster"]
    assert winding in (2304,2305) and provoking in (36429,36430)
    assert h[16] in (0,1) and mode in (1028,1029,1032)
    a,b,c = t["vertices"]
    index = t["indices"][0 if provoking==36429 else 2]
    issues = []
    # In these two profiles MDI uses baseVertex. Direct draws offset
    # glVertexAttribPointer and glDrawElements reports local vertex IDs.
    expected = index + (t["base"] if h[13] else 0)
    if h[1]*3+2 >= t["count"] or h[2] != expected:
        issues.append("index")
    if any(v[3]!=h[3] for v in (a,b,c)):
        issues.append("vertex_face")
    u,v = ([q[i]-a[i] for i in range(3)] for q in (b,c))
    normal = [u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]]
    if normal[(2,0,2,0,1,1)[h[3]]] * (1,1,-1,-1,1,-1)[h[3]] <= 0:
        issues.append("normal")
    # Homogeneous signed area keeps its sign when clipping to positive w.
    x,y,w = a[4:]
    s,z,q = b[4:]
    m,n,k = c[4:]
    area = x*(z*k-q*n) - y*(s*k-q*m) + w*(s*n-z*m)
    if not area or ((area>0)==(winding==2305)) != bool(h[16]):
        issues.append("winding")
    if enabled and mode in (1032,1028 if h[16] else 1029):
        issues.append("culled")
    prior = r["renderer_pixel_opaque_bound_field"]
    if prior["captured"]:
        if t["material"]!=r["renderer_pixel_opaque_vertex_light_block_id"]:
            issues.append("material")
        if t["chunk"]!=[r["renderer_pixel_opaque_chunk_"+i] for i in "xyz"]:
            issues.append("chunk")
        if [t["count"],t["first"],t["base"]]!=prior["geometry_command"]:
            issues.append("command")
    return issues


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
            assert len(p["hits"]) == min(p["count"],64)
            max_count = max(max_count,p["count"])
            for hit in p["hits"]:
                assert len(hit)==18 and hit[14:16]==list(key[-2:])
                assert 0<=value(hit[0])<=1 and all(math.isfinite(value(i)) for i in hit[8:12])
            packets[key] = p
    centers = [key for key in packets if key[-2:]==(1280,720)]
    assert len(centers)==24 and len({key[1] for key in centers})==24
    assert len(caps)==1 and 0<max_count<=64
    with (root/"window.jsonl").open() as stream:
        frames = {f["streaming_frame_epoch"]:f for f in map(json.loads,stream) if "frame" in f}
    perf, = (root/"logs").glob("perf*.jsonl")
    results, stages, detail = Counter(), Counter(), []
    checks, raster, cases = Counter(), Counter(), []
    controls = set()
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
            outcome = ("overflow" if p["count"]>64 else "absent" if not p["count"] else
                       "unequal" if not exact else "multiple" if len(exact)>1 else "single")
            slots = [j for j,h in enumerate(p["hits"]) if value(h[0])==p["depth"]]
            assert set(p.get("triangles",{}))==set(map(str,slots))
            for j in slots:
                h = p["hits"][j]
                assert h[13]==int(root.name=="stock")
                issues = triangle(p,j,h,r)
                if not issues and len(controls)<2:
                    for field,label in ((2,"index"),(16,"winding")):
                        altered = h.copy()
                        altered[field] ^= 1
                        assert label in triangle(p,j,altered,r)
                        controls.add(label)
                raster[tuple(p["raster"])] += 1
                checks[outcome, "front" if h[16] else "back", ",".join(issues) or "ok"] += 1
                if issues or outcome!="single" or h[3]!=r["renderer_pixel_opaque_vertex_light_face_index"]:
                    cases.append(dict(key=key,slot=j,issues=issues,outcome=outcome,face=h[3],front=h[16],
                                      prior_face=r["renderer_pixel_opaque_vertex_light_face_index"],
                                      prior_material=r["renderer_pixel_opaque_vertex_light_block_id"],
                                      triangle=p["triangles"][str(j)]))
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
    assert controls=={"index","winding"}
    assert not any(outcome=="unrecorded_center" for _,outcome in results)
    assert sum(results.values())==sum(grid["total"].values())
    return dict(sha256=digest(path),centers=len(centers),rejected=sorted(controls),caps=list(caps),max_count=max_count,packets=len(packets),
                results=[[*k,v] for k,v in results.items()],stages=[[*k,v] for k,v in stages.items()],
                checks=[[*k,v] for k,v in checks.items()],raster=[[*k,v] for k,v in raster.items()],
                cases=cases,detail=detail)

if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_PIXEL_R5_2026_12_13.json")
    verified(spec["r4"])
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
    (root/"triangle-join.json").write_text(json.dumps(result,indent=2))
