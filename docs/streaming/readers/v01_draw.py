"""Join the primary CPU search to each actual opaque surface, preserving unknowns."""
from collections import Counter
from v01_demand import D, Path, read, verified, digest, json, inspect_grid, evidence, current
from v01_progress_r3 import progress


def classify_stages(bits, steps):
    path = bits & 127
    assert 0 <= bits <= 255 and path in (0, 1, 3, 7, 15, 31, 63, 127)
    assert 0 <= steps <= 65535 and (path >= 63 or steps == 65535)
    return ("no_batch", "no_witness", "no_binding", "ineligible", "no_ray",
            "distance", "plane", "plane_pass")[path.bit_length()]


def inspect(root, grid, previous=False):
    proof = grid["evidence"]["summary"]
    perf, = (root/"logs").glob("perf*.jsonl")
    assert digest(perf) == proof["perf"]
    assert digest(root/"window.jsonl") == proof["inspection"]["window_sha256"]
    with (root/"window.jsonl").open() as stream:
        frames = {f["streaming_frame_epoch"]:f for f in map(json.loads,stream) if "frame" in f}
    total, paths, gaps, details, sections = (Counter() for _ in range(5))
    with perf.open() as stream:
        for line in stream:
            if "renderer_pixel_probe" not in line:
                continue
            r = json.loads(line)
            if r["kind"] != "renderer_pixel_probe" or not r["renderer_pixel_opaque_surface_valid"]:
                continue
            epoch = r["frame_epoch"]
            verdict = current(r,frames[epoch])
            total[verdict] += 1
            o = {k[22:]:v for k,v in r.items() if k.startswith("renderer_pixel_opaque_")}
            if verdict == "missing_capture":
                gaps["indices" if o["source_index_count"] else "no_indices"] += 1
            if previous:
                continue
            bits = r["renderer_pixel_primary_stages"]
            steps = r["renderer_pixel_primary_depth_steps"]
            stage = classify_stages(bits, steps)
            kind = ("packed" if o["light_source_kind"] == 2 else
                    "neighbor" if o["source_neighbor_recovered"] else "primary")
            paths[(kind,stage,verdict)] += 1
            if kind == "primary" and o["vertex_light_valid"]:
                assert stage == "plane_pass"
            if verdict == "missing_capture":
                bucket = str(steps) if steps < 5 else ("unavailable" if steps == 65535 else "5+")
                details[(stage,bool(bits & 128),bucket)] += 1
                sections[(stage,epoch,*[o["chunk_"+a] for a in "xyz"])] += 1
    assert total == grid["total"]
    if not previous:
        assert sum(details.values()) == total["missing_capture"]
    return dict(total=total,gaps=gaps,paths=[[*k,n] for k,n in paths.items()],
                missing_stage_cap_steps_count=[[*k,n] for k,n in details.items()],
                sections=[[*k,n] for k,n in sections.most_common()])


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_DRAW_2026_12_13.json")
    root = Path(spec["artifacts"])
    old = verified(spec["r3"])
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
        result[key] = dict(before=before,draw=draw,grid=grid,progress=work,live=live)
        print(key,draw["total"],draw["missing_stage_cap_steps_count"],flush=True)
    (root/"draw-join.json").write_text(json.dumps(result,indent=2))
