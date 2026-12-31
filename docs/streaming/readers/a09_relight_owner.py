"""Join sparse focus samples to frontier publications without inventing admission times."""
from a09_miss_hold import D, Path, json, read, ref


def matches(row, job):
    epoch, incarnation, _, *coord = job["identity"]
    first = min(job["selected"] + job["radius"])
    return (incarnation and row["incarnation"] == incarnation
            and row["world_epoch"] in (0, epoch)
            and [row["c" + axis] for axis in "xyz"] == coord
            and first - 24 <= row["frame_epoch"] <= job["published"])


def inspect(path, jobs):
    samples = []
    with path.open("rb") as stream:
        for line in stream:
            if line.startswith(b'{"kind":"focus_slice_trace"'):
                samples.append(json.loads(line))
    result = []
    for job in jobs:
        hits = []
        for r in samples:
            if not matches(r, job):
                continue
            for key, value in (("cx", r["cx"]+1), ("incarnation", r["incarnation"]+1),
                               ("world_epoch", job["identity"][0]+1), ("frame_epoch", job["published"]+1)):
                assert not matches(dict(r, **{key: value}), job)
            hits.append({k: r[k] for k in ("frame_epoch", "world_epoch", "relight_queue_kind",
                         "relight_owner_flags", "mesh_work_owner_flags", "column_flow_ticket_flags",
                         "relight_queue_index", "focus_column_terrain_complete", "desired_geom_rev",
                         "has_settled_light", "attempt_id")})
        result.append(dict(coord=job["coord"], identity=job["identity"],
                           observations=sorted(hits, key=lambda x:x["frame_epoch"])))
    return result


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D / "S4_02_A09_RELIGHT_OWNER_2026_12_13.json")
    for field in ("prior", "source"):
        assert ref(Path(spec[field]["path"]))["sha256"] == spec[field]["sha256"]
    prior = read(Path(spec["prior"]["path"]))["results"]
    epoch = read(D / "S4_02_A09_FRONTIER_2026_12_13.json")["inputs"]
    assert ref(Path(epoch["path"]))["sha256"] == epoch["sha256"]
    routes = read(Path(epoch["path"]))
    out = {}
    for key, count in (("stock", 8), ("cpu", 16)):
        perf = routes[key]["current"]["perf"]
        path = Path(perf["path"])
        assert ref(path) == perf
        jobs = prior[key]["rows"]
        assert len(jobs) == count and not prior[key]["moving_pass"]
        rows = inspect(path, jobs)
        out[key] = rows
        print(key, len(rows), sum(bool(r["observations"]) for r in rows),
              sum(any(x["relight_queue_kind"] == 7 for x in r["observations"]) for r in rows))
    target, = [r for r in out["cpu"] if r["coord"] == [-17,-4,7]]
    before, after = target["observations"]
    assert [(r["frame_epoch"], r["relight_queue_kind"], r["relight_queue_index"],
             r["desired_geom_rev"], r["has_settled_light"], r["mesh_work_owner_flags"])
            for r in (before, after)] == [(1183,7,-1,0,0,1536), (1207,6,-1,1,0,1024)]
    assert all(r["focus_column_terrain_complete"] and not r["column_flow_ticket_flags"]
               for r in (before, after))
    Path(spec["artifact"]).write_text(json.dumps(out, indent=2) + "\n")
