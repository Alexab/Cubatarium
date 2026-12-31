"""Compare the retained mesh and its lighting handoff on the two motor routes."""
from a09_miss_hold import D, Path, check, json, read, ref

TARGET = (-23, -4, 3)


def trace(folder):
    perf, = (folder / "logs").glob("perf*.jsonl")
    events = []
    with perf.open("rb") as stream:
        for line in stream:
            if not line.startswith((b'{"kind":"visual_lifecycle_trace"', b'{"kind":"demand_transition_trace"',
                                    b'{"kind":"first_mesh_completion_trace"', b'{"kind":"job_trace"')):
                continue
            row = json.loads(line)
            if tuple(row.get("c" + axis) for axis in "xyz") != TARGET:
                continue
            events.append({k: row[k] for k in (
                "kind", "world_epoch", "incarnation", "frame_epoch", "job_id", "attempt_id",
                "previous_attempt_id", "stage", "event", "elapsed_ms", "latency_ms",
                "has_settled_light", "settled_light_rev", "desired_light_rev",
                "source_geom_rev", "published_geom_rev", "published_light_rev") if k in row})
    ordered = sorted(events, key=lambda x: x["frame_epoch"])
    completions = [r for r in ordered if r["kind"] == "first_mesh_completion_trace"]
    jobs = []
    for completion in completions:
        job = completion["job_id"]
        published = [r for r in ordered if r.get("job_id") == job and r.get("stage") == "published"
                     and r["frame_epoch"] == completion["frame_epoch"]]
        if not published:
            continue
        owner = published[0]
        same = [r for r in ordered if r.get("world_epoch") == owner["world_epoch"]
                and r.get("incarnation") == owner["incarnation"] and r["frame_epoch"] <= owner["frame_epoch"]]
        waiting = [r for r in same if r.get("stage") == "awaiting_light" and r.get("job_id") == job]
        reminted = [r for r in same if r.get("event") == "attempt_reminted"]
        jobs.append(dict(job=job, published=owner["frame_epoch"], latency_ms=completion["latency_ms"],
                         waiting_frames=owner["frame_epoch"] - waiting[0]["frame_epoch"] if waiting else None,
                         remints=len(reminted)))
    return dict(log=ref(perf), jobs=jobs, events=ordered)


def waiting_jobs(folder):
    perf, = (folder / "logs").glob("perf*.jsonl")
    jobs = {}
    for line in binary_events(perf):
        if not line.startswith(b'{"kind":"visual_lifecycle_trace"'):
            continue
        row = json.loads(line)
        if row["stage"] not in ("awaiting_light", "published"):
            continue
        identity = tuple(row[k] for k in ("world_epoch","incarnation","job_id","cx","cy","cz"))
        jobs.setdefault(identity, {})[row["stage"]] = row
    waits = [j for j in jobs.values() if "awaiting_light" in j]
    pairs = []
    for job in waits:
        if "published" not in job:
            continue
        start, end = job["awaiting_light"], job["published"]
        assert start["frame_epoch"] <= end["frame_epoch"]
        pairs.append(dict(coord=[start[k] for k in ("cx","cy","cz")], job=start["job_id"],
                          frames=end["frame_epoch"]-start["frame_epoch"],
                          ms=round(end["elapsed_ms"]-start["elapsed_ms"],3)))
    return dict(wait_records=len(waits), matched=len(pairs), unmatched=len(waits)-len(pairs),
                slowest=sorted(pairs, key=lambda x:x["ms"], reverse=True)[:3])


def binary_events(perf):
    with perf.open("rb") as stream:
        yield from stream


def main():
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D / "S4_02_A09_LIGHT_RETRY_2026_12_13.json")
    root = Path(spec["artifacts"])
    old = Path(read(D / "S4_02_A09_MISS_HOLD_2026_12_13.json")["artifacts"])
    results = {}
    for key in ("stock", "cpu"):
        result = check(spec, key)
        before = trace(old / key)
        after = trace(root / key)
        assert before["jobs"] and before["jobs"][0]["remints"] > 0
        result["prior_waits"] = waiting_jobs(old / key)
        result["observed_waits"] = waiting_jobs(root / key)
        result.update(before=before, after=after, target=TARGET)
        result["target_verified"] = bool(after["jobs"]) and all(
            j["latency_ms"] < 30000 and not j["remints"] for j in after["jobs"])
        result["tail_pass"] = result["controls"] and result["clean"] and result["negative"]
        results[key] = result
        print(key, before["jobs"], after["jobs"], result["tail_pass"], result["metrics"])
    (root / "join.json").write_text(json.dumps(results, indent=2)+"\n", encoding="utf-8")
    if not all(r["target_verified"] and r["tail_pass"] for r in results.values()):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
