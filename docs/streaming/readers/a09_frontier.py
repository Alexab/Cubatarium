"""Separate raw radius observations from the selected missing mesh on both Release routes."""
from collections import defaultdict
from a09_job_epoch import identity, inspect, matches
from a09_miss_hold import D, Path, json, read, ref


def coords(row, prefix=""):
    return tuple(row[prefix + "c" + axis] for axis in "xyz")


def analyze(folder, prior, expected):
    current = inspect(folder)
    assert current == prior and current["longest_seconds"] == expected * 2 > 4
    frames = {s["frame_epoch"]: coords(s, "miss_") for s in current["exact_samples"]}
    assert len(frames) == expected
    raw, jobs, completions = {}, defaultdict(dict), defaultdict(list)
    prefix = "near_focus_hole_probe_witness_"
    with Path(current["perf"]["path"]).open("rb") as stream:
        for line in stream:
            if not line.startswith((b'{"kind":"period"', b'{"kind":"job_trace"',
                                    b'{"kind":"visual_lifecycle_trace"', b'{"kind":"first_mesh_completion_trace"')):
                continue
            row = json.loads(line)
            frame = row["frame_epoch"]
            if row["kind"] == "period":
                if frame in frames:
                    raw[frame] = coords(row, prefix) if row[prefix + "valid"] else None
            elif row["kind"] == "first_mesh_completion_trace":
                completions[coords(row)].append(row)
            elif row["stage"] in ("started", "built", "awaiting_light", "published"):
                jobs[identity(row)].setdefault(row["stage"], row)
    assert raw.keys() == frames.keys()
    rows = []
    for c in sorted(set(frames.values()) | (set(raw.values()) - {None})):
        selected = [f for f in frames if frames[f] == c]
        radius = sorted(f for f in raw if raw[f] == c)
        first = min(selected + radius)
        candidates = [j for key, j in jobs.items() if key[3:] == c and "published" in j
                      and (not selected or any(x["job_id"] == key[2] for x in completions[c]))]
        assert len(candidates) == 1, (c, len(candidates))
        job, = candidates
        end = job["published"]
        result = dict(coord=c, selected=selected, radius=radius, identity=identity(end),
                      published=end["frame_epoch"], after_publication=[f for f in selected+radius if f > end["frame_epoch"]], total_ms=end["elapsed_ms"])
        rows.append(result)
        if selected:
            completion, = completions[c]
            assert (completion["frame_epoch"], completion["job_id"]) == (end["frame_epoch"], end["job_id"])
            result["queue_age_frames"] = completion["queue_age_frames"]
        if not {"started", "built"} <= job.keys():

            result["missing"] = sorted({"started", "built"} - job.keys())
            if "awaiting_light" in job:
                assert matches(job["awaiting_light"], end)
                result["light_to_publish_ms"] = end["elapsed_ms"] - job["awaiting_light"]["elapsed_ms"]
            continue
        start, built = job["started"], job["built"]
        assert matches(start, end) and matches(built, end)
        assert start["elapsed_ms"] <= built["elapsed_ms"]
        assert not matches(start, dict(end, cx=c[0]+1))
        assert not matches(start, dict(end, frame_epoch=start["frame_epoch"]-1))
        result.update(start=start["frame_epoch"], first_to_start_frames=start["frame_epoch"]-first,
                      creation_to_start_ms=start["elapsed_ms"], build_ms=built["stage_ms"])
        if "awaiting_light" in job:
            wait = job["awaiting_light"]
            assert matches(wait, end) and wait["elapsed_ms"] >= built["elapsed_ms"]
            result["light_to_publish_ms"] = end["elapsed_ms"] - wait["elapsed_ms"]
    return dict(incomplete=[r["coord"] for r in rows if "missing" in r], rows=rows, invalid_radius=[f for f in raw if raw[f] is None],
                moving_seconds=current["longest_seconds"], moving_pass=False)


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D / "S4_02_A09_FRONTIER_2026_12_13.json")
    path = Path(spec["inputs"]["path"])
    assert ref(path)["sha256"] == spec["inputs"]["sha256"]
    prior = read(path)
    output = {k: analyze(path.parent / k, prior[k]["current"], n) for k, n in (("stock", 9), ("cpu", 12))}
    Path(spec["artifact"]).write_text(json.dumps(output, indent=2) + "\n")
