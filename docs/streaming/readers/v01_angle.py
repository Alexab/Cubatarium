"""Confirm regression coverage for short-tick W261 inspection turns."""
from v01_demand import D, Path, read, verified, json, inspect_grid, evidence, seam


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_ANGLE_2026_12_13.json")
    matrix = read(verified(spec["matrix"]))
    baseline = read(verified(spec["baseline"]))
    old = read(verified(spec["demand"]))
    failures = old["stock"]["grid"]["faults"]
    assert [f["id"] for f in failures] == [2,11]
    root = Path(spec["artifacts"])
    result = dict(prior=seam(spec), previous_failures=failures)
    history = read(verified(spec["grid"]))
    watched = {tuple(x["section"]) for k in ("stock","cpu") for x in history[k]["differences"]}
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
    (root/"angle-join.json").write_text(json.dumps(result, indent=2))
