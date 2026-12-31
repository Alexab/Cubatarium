"""Join WDDM phases by adapter/node/segment without summing across providers."""
from a09_visual_join import D, Path, read, verified, json


def segments(snapshot, terminal=False):
    result = {}
    for adapter in snapshot["adapters"]:
        assert adapter["close_ntstatus"] == 0 and adapter["nodes"]
        for node in adapter["nodes"]:
            for kind in ("local", "non_local"):
                ident = (adapter["luid_high"], adapter["luid_low"], node["physical_adapter_index"], kind)
                assert ident not in result
                s = node[kind]
                value = s["current_usage_bytes"]
                if terminal and s["ntstatus"] == -1073741558:
                    assert value is None and not s["observed"]
                else:
                    assert s["observed"] and s["ntstatus"] == 0 and value >= 0
                    if terminal:
                        assert value == 0
                result[ident] = value
    assert result
    return result


def compare(samples):
    if any(row.keys() != samples[0].keys() for row in samples):
        raise ValueError("unmatched adapter/node/segment")
    return {k: [row[k] for row in samples] for k in samples[0]}


def main():
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D / "S4_02_A09_GPU_2026_12_13.json")
    root = Path(spec["artifacts"])
    assert read(verified(spec["first_failure"]))["exit"] != 0
    for name in ("build","build-r2","W59","W59-r2","W60","W61","W79"):
        assert read(root / (name+".outcome.json"))["exit"] == 0
    assert read(root / "W58-r2.outcome.json")["exit"] == 1
    w = read(root / "W58-r2.json")
    assert w["status"] == "FAIL" and w["verified_pixels"] == 2 and w["texture_retired"]
    assert w["texture_bytes"] == 67108864
    threshold = w["texture_bytes"] // 4
    phases = [segments(w[k]) for k in ("cold","warm","live","texture_deleted","context_retired")]
    trace = compare(phases)
    bad = phases[-1].copy()
    bad.pop(next(iter(bad)))
    try:
        compare([phases[0],bad])
    except ValueError:
        pass
    else:
        raise AssertionError("missing segment accepted")
    def released(live, retired):
        return live - retired >= threshold
    assert released(threshold,0) and not released(threshold,1)
    growing = [key for key,v in trace.items() if v[2]-v[1] >= threshold]
    assert growing and all(not released(trace[k][2],trace[k][4]) for k in growing)
    p = read(root / "W79.json")
    assert p["status"] == "PASS" and p["process_signaled"] and p["child_exit_code"] == 0
    assert p["verified_pixels_per_cycle"] == 2 and p["texture_bytes"] == w["texture_bytes"]
    names = "window_current texture_live texture_deleted context_detached window_destroyed glfw_terminated".split()
    assert len(p["cycles"]) == 2
    cycles = compare([segments(c[n]) for c in p["cycles"] for n in names] +
                     [segments(p["after_quiet_interval"]),segments(p["process_signaled_gpu"],True)])
    assert trace.keys() == cycles.keys()
    rows = [dict(key=k, fixture=trace[k], cycles=cycles[k], second_live_delta=cycles[k][7]-cycles[k][1])
            for k in growing]
    terrain = read(root / "W59-r2.json")
    assert terrain == read(root / "W59.json")
    images, mip = read(root / "W60.json"), read(root / "W61.json")
    for report in (terrain, images, mip):
        assert report["status"] == "PASS" and report["retired"]["logical_bytes"] == 0
        for v in report.values():
            if isinstance(v,dict) and "logical_bytes" in v:
                assert v["status"] == "PASS" and not v["overflow"] and not v["failed_queries"]
    assert terrain["aliased"]["unique_objects"] == 1 and terrain["aliased"]["references"] == 3
    assert terrain["packed_destructor_retired"] and terrain["queued_predecessor_read_verified"]
    assert images["bindings_preserved"] and images["failed_resize_retained_target"]
    assert images["resized"]["logical_bytes"] > images["initial"]["logical_bytes"]
    certs = read(D / "S4_02_A09_OWNERS_2026_12_13.json")["certificates"]
    assert mip == read(verified(certs[60]))["mip_fixture"]
    result = dict(W58="FAIL", threshold=threshold, W79="PASS_FIXTURE_ONLY", cycles=names*2+["quiet","exit"],
                  observations=rows, W59="PASS_FIXTURE_ONLY", W60="PASS_FIXTURE_ONLY", W61="PASS_MIP_ONLY")
    (root / "join.json").write_text(json.dumps(result, indent=2))
    print(result)


if __name__ == "__main__":
    main()
