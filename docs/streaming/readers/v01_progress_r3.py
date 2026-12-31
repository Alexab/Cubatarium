"""Validate idle-abort grants separately from observed work and publication."""
from v01_preview import D, Path, read, verified, json, inspect_grid, evidence, seam, observed, pressure


def progress(q):
    with (q/"window.jsonl").open() as stream:
        samples = [(f["streaming_frame_epoch"], f["mesh"]) for f in map(json.loads,stream) if "frame" in f]
    grants = [(epoch,m) for epoch,m in samples if m["progress"]]
    faults = []
    interval = [(e,m) for e,m in samples if 839<=e<=1248]
    for e,m in samples:
        if not (0 <= m["completed"] <= m["consumed"] <= m["post"] and (not m["deferred"] or not m["consumed"])):
            faults.append([e,m])
        if m["critical"] and not (m["progress"] and m["drain"] == 1 and not m["deferred"]
                                  and m["consumed"] <= 1 and m["critical_ms"] >= 0):
            faults.append([e,m])
    for epoch,m in grants:
        if not (epoch > 0 and epoch % 4 == 0 and m["abort"] == 1
                and m["schedule"] in (0,1) and m["drain"] in (0,1)
                and (m["schedule"] or m["drain"])
                and (not m["schedule"] or (m["headroom"] > 0 and not m["pressure"]))):
            faults.append([epoch,m])
    def totals(rows):
        return dict(frames=len(rows), **{k:sum(m[k] for _,m in rows)
                    for k in ("schedule","drain","first","remesh","drained","limited","prior_zero","post","deferred","consumed","completed","progress","critical","exceeded")})
    return dict(observed=len(samples),critical=totals([(e,m) for e,m in samples if m["critical"]]),
                peak_ms=max(m["critical_ms"] for e,m in samples),
                critical_window=totals([(e,m) for e,m in interval if m["critical"]]),interval=totals(interval),
                stale=totals([(e,m) for e,m in interval if m["limited"] and m["prior_zero"]]),grants=totals(grants),
                window=totals([(e,m) for e,m in grants if 839<=e<=1248]),
                faults=faults, first_grants=grants[:3])


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_PROGRESS_R3_2026_12_13.json")
    matrix = read(verified(spec["matrix"]))
    baseline = read(verified(spec["baseline"]))
    prior = read(verified(spec["preview"]))
    root = Path(spec["artifacts"])
    result = dict(prior=seam(spec),scope="Per-frame limits and observed operations. No per-section convergence, timing or visual acceptance.")
    for key in ("stock","cpu"):
        work = progress(root/key)
        print(key,work["interval"],work["stale"],work["grants"],work["window"],"faults",len(work["faults"]),flush=True)
        grid = inspect_grid(spec,matrix,key,baseline)
        live = evidence(root/key,grid,{(-4,3,-1)})
        profile = dict(grid=grid,live=live)
        after = pressure(root/key,profile)
        result[key] = dict(**profile,before=prior[key]["after"],after=after,progress=work,
                           edits=observed(root/key,profile))
        print(key,grid["total"],after)
    (root/"progress-join.json").write_text(json.dumps(result, indent=2))
    for key in ("stock","cpu"):
        assert not result[key]["progress"]["faults"]
        assert result[key]["grid"]["total"] is not None
        summary = result[key]["grid"]["evidence"]["summary"]
        assert len(summary["inspection"]["views"]) == 24 and summary["components"]["controller_replay"] == "PASS"