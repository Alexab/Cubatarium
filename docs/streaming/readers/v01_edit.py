"""Count observed per-section edit invalidations in comparable W261 runs."""
from v01_demand import D, Path, read, verified, json, inspect_grid, evidence, seam


from collections import Counter
from v01_ray import digest
from v01_demand import identity


def observed(folder, profile):
    perf, = (folder/"logs").glob("perf*.jsonl")
    assert digest(perf) == profile["grid"]["evidence"]["summary"]["perf"]
    counts = Counter()
    with perf.open() as stream:
        for r in map(json.loads,stream):
            if (r["kind"] == "demand_transition_trace" and r["event"] == "mesh_revision_bumped"
                    and r["mesh_revision_bump_reason"] == "invalidate_edit_neighborhood"):
                counts[(*identity(r),r["frame_epoch"])] += 1
    assert sum(counts.values()) == profile["live"]["reasons"]["invalidate_edit_neighborhood"] > 0
    return dict(observed=sum(counts.values()), distinct=len(counts),
                extra=sum(counts.values())-len(counts), maximum=max(counts.values()),
                histogram=dict(Counter(counts.values())))


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_EDIT_2026_12_13.json")
    matrix = read(verified(spec["matrix"]))
    baseline = read(verified(spec["baseline"]))
    old = read(verified(spec["demand"]))
    failures = old["stock"]["grid"]["faults"]
    assert [f["id"] for f in failures] == [2,11]
    root = Path(spec["artifacts"])
    result = dict(prior=seam(spec), previous_failures=failures)
    history = read(verified(spec["grid"]))
    watched = {tuple(x["section"]) for k in ("stock","cpu") for x in history[k]["differences"]}
    previous = verified(spec["angle"])
    prior = read(previous)
    for key in ("stock","cpu"):
        grid = inspect_grid(spec,matrix,key,baseline)
        live = evidence(root/key,grid,watched)
        assert grid["total"] is not None, grid["faults"]
        summary = grid["evidence"]["summary"]
        views = summary["inspection"]["views"]
        assert len(views) == 24 and summary["components"]["controller_replay"] == "PASS"
        for f in failures:
            assert views[f["id"]]["angles"] == f["expected"]
        print(key, len(views), grid["total"], live["reasons"])
        result[key] = dict(grid=grid,live=live)
        before = observed(previous.parent/key,prior[key])
        after = observed(root/key,result[key])
        result[key].update(before=before,after=after)
        print(key, before, after)
    result["scope"] = "Retained transition rows only. A streaming epoch may span multiple physics ticks."
    (root/"edit-join.json").write_text(json.dumps(result, indent=2))
