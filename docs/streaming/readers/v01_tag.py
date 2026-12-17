"""Validate indexed ownership state and retain every conflict from both profiles."""
from v01_winner import (D, Path, read, verified, json, inspect_grid, progress, Counter,
                        value, rows, select, join)


def eligible(s):
    if not (s["mask"] and s["write"] and s["depth"] and not s["logic"] and
            not s["stereo"] and not s["readFbo"] and s["read"] in (1026,1029) and
            s["draw"] in (1026,1029) and not any(s["pack"])):
        return False
    return not s["blend"] or (s["secondary"] == 1 and s["equation"] == 32774 and
                              s["factors"][:2] == [770,771] and
                              s["active"] == [0x8589,0x88FB,1,0])


def validate(root, result):
    packets = rows(root.parent / (root.name + "-fragment.jsonl"))
    order = Counter()
    states, conflicts, controls = Counter(), Counter(), set()
    for case in result["cases"]:
        p = packets[tuple(case["key"])]
        tag = p["owner"]
        state = tag["state"]
        states[json.dumps(state, sort_keys=True)] += 1
        if tag["enabled"]:
            assert eligible(state)
        slot = case["slot"]
        if slot is None:
            continue
        if not controls:
            assert not eligible(dict(state, blend=True, secondary=-1))
            for field, altered in (("opaque", tag["opaque"] ^ 1), ("depth", -1)):
                assert select(dict(p, owner=dict(tag, **{field: altered}))) == (None, "changed")
            controls.update(["blend", "opaque", "depth"])
        h = p["hits"][slot]
        cpu = case["cpu"]
        if cpu and case["verdict"] == "current_draw" and case["issues"]:
            axis = (2,0,2,0,1,1)[h[3]]
            gpu = p["triangles"][str(slot)]
            same_plane = bool(gpu and all(v[axis] == value(h[11])
                                         for v in cpu["points"] + gpu["vertices"]))
            alternatives = [(j, value(other[0]) - p["depth"]) for j, other in enumerate(p["hits"])
                            if other[1] == cpu["primitive"] and other[3] == cpu["face"]
                            and other[4:8] == cpu["handle"]]
            relation = ("none" if not alternatives else "multiple" if len(alternatives) > 1 else
                        "equal" if alternatives[0][1] == 0 else
                        "behind" if alternatives[0][1] > 0 else "ahead")
            order[p["raster"][-1], relation, h[1] < cpu["primitive"], same_plane] += 1
            case["alternatives"] = alternatives
            case["trace"] = dict(gpu=gpu, hit=h, cpu_face=cpu["face"], same_plane=same_plane,
                                 gpu_surface=list(map(value,h[8:11])))
            conflicts[cpu["face"], h[3], h[16], same_plane, tuple(case["issues"])] += 1
    result.update(order=[[*k,n] for k,n in order.items()], states=[[json.loads(k), n] for k,n in states.items()],
                  conflicts=[[*k,n] for k,n in conflicts.items()], tag_controls=sorted(controls))


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D / "S6_PIXEL_R7_2026_12_16.json")
    verified(spec["r6"])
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
        print(key, result[key]["controls"], result[key]["counts"], flush=True)
    (root / "winner.json").write_text(json.dumps(result, indent=2))
    assert all(len(item["controls"]) == len(item["tag_controls"]) == 3 for item in result.values())
