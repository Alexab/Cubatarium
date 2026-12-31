"""Reconcile CPU revision checks separately from tagged R9 shader samples."""
from collections import Counter
import json
from v01_grid import current
from v01_winner import D, Path, read, verified, rows, select


def reconcile(inputs, cases):
    perf, window, fragments = map(verified, inputs)
    packets = rows(fragments)
    by_key = {tuple(c["key"]):c for c in cases}
    assert len(by_key) == len(cases)
    with window.open() as stream:
        frames = {f["streaming_frame_epoch"]:f for f in map(json.loads,stream) if "frame" in f}
    observations, seen, controls = [], set(), set()
    counts = Counter()
    with perf.open() as stream:
        for line in stream:
            if "renderer_pixel_probe" not in line:
                continue
            r = json.loads(line)
            if r["kind"] != "renderer_pixel_probe" or not r["renderer_pixel_opaque_surface_valid"]:
                continue
            key = tuple(r[name] for name in ("renderer_pixel_probe_id","frame_epoch","renderer_pixel_x","renderer_pixel_y"))
            assert key not in seen
            seen.add(key)
            c, p, f = by_key[key], packets[key], frames[key[1]]
            verdict = current(r,f)
            assert verdict == c["verdict"]
            slot, reason = select(p)
            assert not reason and slot == c["slot"]
            t = p["triangles"][str(slot)]
            assert t["light"] == c["bound"] and p["shader_light"][slot] == c["shader"]
            pref = "renderer_pixel_opaque_"
            bound = r[pref+"bound_field"]
            if verdict == "current_draw" and not controls:
                assert current(r,dict(f, streaming_frame_epoch=-1)) == "frame_or_world"
                for field, expected in (("chunk_content_revision","geometry_content"),("field_light_rev","field_revision")):
                    assert current(dict(r, **{pref+field:r[pref+field]+1}), f) == expected
                    controls.add(expected)
                controls.add("frame")
            chunk = [r[pref+"chunk_"+a] for a in "xyz"]
            counts[verdict,c["light_status"],bool(c["issues"]),chunk == t["chunk"]] += 1
            observations.append(dict(key=key, chunk=chunk, winner=t["chunk"], material=t["material"],
                batch=t["batch"], command=[t["count"],t["first"],t["base"]], world=f["world_epoch"],
                incarnation=r[pref+"incarnation"], content=r[pref+"chunk_content_revision"],
                geometry=bound.get("geometry_content"), field=r[pref+"field_light_rev"],
                bound_field=bound.get("field_revision"), shader=c["shader"], light=c["light_status"],
                verdict=verdict, stages=r["renderer_pixel_primary_stages"]))
    assert seen == set(by_key) and len(controls)==3
    gaps, geometry = [], []
    for a in observations:
        if a["light"] != "match":
            same = [o for o in observations if o["key"][1]==a["key"][1] and o["winner"]==a["winner"]
                    and o["light"]=="match"]
            gaps.append(dict(case=a, cap=bool(a["stages"] & 128), other_batches=sorted({o["batch"] for o in same}),
                             same_command=sum(o["command"]==a["command"] for o in same)))
        if a["verdict"]=="geometry_content":
            assert a["chunk"]==a["winner"] and a["content"]!=a["geometry"]
            group = [o for o in observations if o["chunk"]==a["chunk"]==o["winner"]
                     and o["world"]==a["world"] and o["incarnation"]==a["incarnation"]
                     and o["verdict"]=="current_draw"]
            geometry.append(dict(case=a, earlier=max((o for o in group if o["key"][1]<a["key"][1]),
                key=lambda o:o["key"][1],default=None), later=min((o for o in group if o["key"][1]>a["key"][1]),
                key=lambda o:o["key"][1],default=None)))
    return dict(counts=[[*k,n] for k,n in counts.items()], controls=sorted(controls), gaps=gaps, geometry=geometry)


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_PIXEL_R10_2026_12_16.json")
    report = read(verified(spec["r9"]))
    data = read(verified(report["artifacts"][0]))
    result = {}
    all_cases = []
    for k,inputs in spec["inputs"].items():
        assert inputs[2]["sha256"] == report["results"][k]["fragment_sha256"]
        result[k] = reconcile(inputs,data[k]["cases"])
        all_cases.extend(data[k]["cases"])
    assert len(all_cases)==2775
    assert Counter(c["verdict"] for c in all_cases)=={"current_draw":2470,"missing_capture":302,"geometry_content":3}
    assert sum(bool(c["issues"]) and c["verdict"]=="current_draw" for c in all_cases)==56
    assert sum(len(r["gaps"]) for r in result.values())==1
    Path(spec["output"]).write_text(json.dumps(result,indent=2))
