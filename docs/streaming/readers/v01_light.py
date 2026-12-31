"""Join completed snapshot transports to the paired W261 flight reports."""
from v01_pose import D, Path, check, json, read, verified


def transports(report, key):
    counts = report["relight_snapshots_process_after_loop"]
    assert set(counts) == {"cpu", "gpu", "cpu_fallback"}
    assert all(type(v) is int and v >= 0 for v in counts.values())
    if key == "stock":
        observed = counts["gpu"] > 0
    else:
        observed = counts["cpu"] > 0 and counts["gpu"] == counts["cpu_fallback"] == 0
    return dict(counts=counts, requested_transport_observed=observed,
                scope="Process through flight loop exit, including loading. No per-frame or installed-light claim.")


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_LIGHT_R2_2026_12_13.json")
    matrix = read(verified(spec["matrix"]))
    root = Path(spec["artifacts"])
    previous = read(verified(spec["prior_failure"]))
    assert previous["cpu"]["snapshot_transport"]["counts"]["gpu"] > 0
    result = {}
    for key in ("stock", "cpu"):
        row = check(spec, matrix, key)
        row["snapshot_transport"] = transports(read(root/key/"flight_sim_report.json"), key)
        print(key, row["snapshot_transport"], row["components"])
        assert row["snapshot_transport"]["requested_transport_observed"], key
        result[key] = row
    (root/"join.json").write_text(json.dumps(result, indent=2))
