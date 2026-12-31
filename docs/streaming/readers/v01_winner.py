"""Join the opaque color tag to the actual bound-light selection. Diagnostic only."""
from v01_triangle import (D, Path, read, verified, digest, json, inspect_grid, current,
                          progress, Counter, value, triangle, fragments)


def select(p):
    tag = p.get("owner", {})
    if not tag.get("enabled") or tag["bits"] != 8:
        return None, "unsupported"
    if tag["indexed"] != tag["opaque"] or tag["depth"] != p["depth"]:
        return None, "changed"
    slot = tag["indexed"] - 64
    if not 0 <= slot < p["count"] <= 64:
        return None, "invalid_slot"
    if value(p["hits"][slot][0]) != p["depth"]:
        return None, "depth"
    return slot, None


def compare(p, slot, r, cpu):
    hit = p["hits"][slot]
    issues = triangle(p, slot, hit, r)
    t = p["triangles"][str(slot)]
    if not cpu or not t:
        return issues + ([] if cpu else ["missing_cpu"])
    bound = r["renderer_pixel_opaque_bound_field"]
    for field in ("handle", "program", "captured", "valid"):
        assert cpu[field] == bound[field]
    for name, expected in (("face", hit[3]), ("handle", hit[4:8]), ("program", p["program"]),
                           ("material", t["material"]), ("primitive", hit[1]),
                           ("indices", t["indices"]), ("points", [v[:3] for v in t["vertices"]])):
        if cpu[name] != expected:
            issues.append("cpu_" + name)
    if not (cpu["valid"] and cpu["captured"] and cpu["matches"]):
        issues.append("bound")
    return issues


def rows(path):
    result = {}
    with path.open() as stream:
        for row in map(json.loads, stream):
            key = tuple(row[name] for name in ("probe", "epoch", "x", "y"))
            assert key not in result
            result[key] = row
    return result


def join(root, grid):
    prior = fragments(root, grid)
    packets = rows(root.parent / (root.name + "-fragment.jsonl"))
    sidecar = root.parent / (root.name + "-owner.jsonl")
    selected = rows(sidecar)
    with (root / "window.jsonl").open() as stream:
        frames = {f["streaming_frame_epoch"]: f for f in map(json.loads, stream) if "frame" in f}
    perf, = (root / "logs").glob("perf*.jsonl")
    controls, cases, counts = set(), [], Counter()
    candidates = Counter()
    with perf.open() as stream:
        for line in stream:
            if "renderer_pixel_probe" not in line:
                continue
            r = json.loads(line)
            if r["kind"] != "renderer_pixel_probe" or not r["renderer_pixel_opaque_surface_valid"]:
                continue
            key = r["renderer_pixel_probe_id"], r["frame_epoch"], r["renderer_pixel_x"], r["renderer_pixel_y"]
            p, cpu = packets[key], selected.get(key)
            slot, reason = select(p)
            issues = [reason] if reason else compare(p, slot, r, cpu)
            checks = {j: compare(p, int(j), r, cpu) for j in p.get("triangles", {})}
            matches = [int(j) for j, errors in checks.items() if not errors]
            if matches and not controls:
                test_slot = matches[0]
                simulated = dict(p["owner"], enabled=True, bits=8, depth=p["depth"],
                                 indexed=64 + test_slot, opaque=64 + test_slot)
                assert select(dict(p, owner=simulated)) == (test_slot, None)
                bad = dict(simulated, indexed=128, opaque=128)
                assert select(dict(p, owner=bad)) == (None, "invalid_slot")
                controls.add("invalid_slot")
                for name, changed in (("face", cpu["face"] ^ 1),
                                      ("indices", [cpu["indices"][0] ^ 1, *cpu["indices"][1:]])):
                    assert "cpu_" + name in compare(p, test_slot, r, dict(cpu, **{name: changed}))
                    controls.add(name)
            verdict = current(r, frames[key[1]])
            ties = len(p.get("triangles", {})) > 1
            counts[verdict, ties, ",".join(issues) or "consistent"] += 1
            candidates[verdict, ties, len(matches)] += 1
            cases.append(dict(checks=checks, matches=matches, key=key, verdict=verdict, slot=slot, ties=ties, issues=issues, cpu=cpu))
    assert len(cases) == sum(grid["total"].values())
    return dict(candidates=[[*k, n] for k, n in candidates.items()], counts=[[*k, n] for k, n in counts.items()], controls=sorted(controls),
                sidecar=digest(sidecar), cases=cases, prior=prior)


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D / "S6_PIXEL_R6_2026_12_16.json")
    verified(spec["r5"])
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
        print(key, result[key]["controls"], result[key]["counts"], flush=True)
    (root / "winner.json").write_text(json.dumps(result, indent=2))
    assert all(len(item["controls"]) == 3 for item in result.values())
