"""Time sampled unknown lighting inputs against Release column arrivals."""
from collections import defaultdict, Counter
from datetime import datetime
import json
import re
from statistics import median
from v01_floor_lag import D, Path, read, verified, digest


def analyze(spec, lag):
    root = Path(spec["root"])
    hashes = read(verified(spec["report"]))["hashes"]
    jobs = {}
    epochs = defaultdict(list)
    starts = {}
    intervals = defaultdict(list)
    for path in sorted((root/"logs").glob("*.log.INFO.*")):
        assert digest(path) == hashes[str(path.relative_to(root))]
        with path.open(errors="replace") as stream:
            for line in stream:
                if not any(k in line for k in ("[RequiredWorldInputs]", "[RelightAudit] job_submit",
                                               "[WorldColumnSource] source=disk")):
                    continue
                f = dict(re.findall(r"(\w+)=(\S+)", line))
                t = datetime.strptime(line[:25], "I%Y%m%d %H:%M:%S.%f")
                if "[RequiredWorldInputs]" in line:
                    epochs[int(f["epoch"])].append(t)
                elif "job_submit" in line:
                    if f["job"] in lag["jobs"]:
                        assert f["job"] not in jobs
                        jobs[f["job"]] = t
                elif f["outcome"] in ("queued", "complete"):
                    key = f["coord"], f["demand_id"]
                    if f["outcome"] == "queued":
                        starts[key] = t
                    elif key in starts:
                        intervals[key[0]].append((starts.pop(key), t, f))
    assert jobs.keys() == lag["jobs"].keys()
    rows = {}
    counts = Counter()
    for job, t in jobs.items():
        sample = lag["jobs"][job]["examples"]
        row = rows[job] = dict(submitted=str(t), columns={}, rays=[])
        ends = []
        for x,z in sorted({(x,z) for x,_,z in sample}):
            coord = f"({x},0,{z})"
            matches = [(a,b,f) for a,b,f in intervals[coord] if a <= t <= b]
            col = row["columns"][coord] = dict(matches=len(matches))
            if len(matches) == 1:
                a,b,f = matches[0]
                ends.append(b)
                col.update(queued=str(a), completed=str(b), timing=f)
        for m in lag["missing"]:
            if (m["prior_section_context"] or {}).get("job") != job:
                continue
            times = epochs[m["key"][0]]
            state = "unresolved"
            if len(times) == 1 and len(ends) == len(row['columns']):
                assert t <= times[0]
                state = "pending" if times[0] < max(ends) else "completed"
            counts[state] += 1
            row["rays"].append(dict(key=m["key"], times=list(map(str,times)), state=state))
    metrics = [r["timing"] for row in rows.values() for r in row["columns"].values() if "timing" in r]
    fields = ("elapsed_ms","file_read_ms","worker_queue_ms","result_wait_ms","deserialize_apply_ms")
    return dict(rows=rows, summary=dict(jobs=len(rows), sampled=sum(len(r['columns']) for r in rows.values()), matched=len(metrics), rays=counts,
                medians={k:median(float(f[k]) for f in metrics) for k in fields} if metrics else {}))


if __name__ == "__main__":
    spec = read(D/"S6_V01_LAUNCH_R24_2026_12_16.json")
    lag = read(verified(spec["lag"]))
    result = {k:analyze(run,lag[k]) for k,run in read(verified(spec["prior"]))["runs"].items()}
    assert sum(len(v["rows"]) for v in result.values()) == 46
    assert sum(sum(v["summary"]["rays"].values()) for v in result.values()) == 127
    Path(spec["output"]).write_text(json.dumps(result,indent=2)+"\n")
    for run in result.values():
        print(run["summary"])
