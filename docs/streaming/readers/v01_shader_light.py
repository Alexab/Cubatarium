"""R9. Verify the actual tagged shader fetch independently of CPU ray selection."""
from v01_tag import (D, Path, read, verified, json, inspect_grid, progress, Counter,
                     rows, select, join, validate)


def check(p, h, t, light, shader):
    if not h[12] or not 0 <= shader <= 255:
        return "no_fetch"
    if not light:
        return "missing_binding"
    if not light["valid"] or not light["current"]:
        return "invalid_binding"
    if light["epoch"] != p["epoch"]:
        return "epoch"
    if light["handle"] != h[4:8]:
        return "handle"
    if light["program"] != p["program"] or light["mdi"] != bool(h[13]):
        return "program"
    if light["command"] != [t["count"], t["first"], t["base"]]:
        return "command"
    if not 0 <= light["sample"] <= 255:
        return "sample"
    return "match" if light["sample"] == shader else "different"


def compare_light(root, result):
    packets = rows(root.parent / (root.name + "-fragment.jsonl"))
    counts, controls, pairs = Counter(), set(), Counter()
    unresolved = {}
    for case in result["cases"]:
        p = packets[tuple(case["key"])]
        slot, reason = select(p)
        assert not reason and slot == case["slot"]
        assert len(p["shader_light"]) == len(p["hits"])
        shader = p["shader_light"][slot]
        hit = p["hits"][slot]
        t = p["triangles"][str(slot)]
        light = t and t["light"]
        status = check(p, hit, t, light, shader)
        if status == "match" and not controls:
            assert check(p, hit, t, light, shader ^ 1) == "different"
            assert check(p, hit, t, dict(light, epoch=p["epoch"]+1), shader) == "epoch"
            bad = [hit[4] ^ 1, *hit[5:8]]
            assert check(p, hit, t, dict(light, handle=bad), shader) == "handle"
            controls.update(["shader", "epoch", "handle"])
        cpu = case["cpu"]
        ray = cpu["sample"] if cpu and cpu["valid"] and cpu["captured"] else None
        if status != "match":
            unresolved[tuple(case["key"])] = dict(key=case["key"], status=status, triangle=t,
                                                  hit=hit, shader=shader, stages=None)
        case.update(shader=shader, bound=light, light_status=status)
        counts[case["verdict"], bool(case["issues"]), status] += 1
        if case["verdict"] == "current_draw" and case["issues"]:
            pairs[ray, shader, status, cpu is not None and cpu["handle"] == hit[4:8]] += 1
    if unresolved:
        perf, = (root / "logs").glob("perf*.jsonl")
        with perf.open() as stream:
            for line in stream:
                if "renderer_pixel_probe" not in line:
                    continue
                r = json.loads(line)
                if r["kind"] != "renderer_pixel_probe":
                    continue
                key = tuple(r[name] for name in ("renderer_pixel_probe_id", "frame_epoch",
                                                  "renderer_pixel_x", "renderer_pixel_y"))
                if key in unresolved:
                    stages = r["renderer_pixel_primary_stages"]
                    unresolved[key].update(stages=stages, frame_cap=bool(stages & 128))
        assert all(r["stages"] is not None for r in unresolved.values())
    result["unresolved"] = list(unresolved.values())
    result.update(light_counts=[[*k,n] for k,n in counts.items()],
                  conflict_samples=[[*k,n] for k,n in pairs.items()], light_controls=sorted(controls))
    print(root.name, result["light_counts"], result["conflict_samples"], flush=True)


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D / "S6_PIXEL_R9_2026_12_16.json")
    verified(spec["r8"])
    root = Path(spec["artifacts"])
    matrix, baseline = read(verified(spec["matrix"])), read(verified(spec["baseline"]))
    result = {}
    for key in ("stock", "cpu"):
        grid = inspect_grid(spec, matrix, key, baseline)
        summary = grid["evidence"]["summary"]
        assert len(summary["inspection"]["views"]) == 24
        assert summary["components"]["controller_replay"] == "PASS"
        assert not progress(root / key)["faults"]
        result[key] = join(root / key, grid)
        validate(root / key, result[key])
        compare_light(root / key, result[key])
    (root / "winner.json").write_text(json.dumps(result, indent=2))
    assert all(len(item["controls"]) == len(item["tag_controls"]) == len(item["light_controls"]) == 3 for item in result.values())
