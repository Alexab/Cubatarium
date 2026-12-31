"""Partition completed terrain requests and check R21 post-arrival floor jobs."""
from datetime import datetime
import re
from statistics import median
from v01_floor_lag import verified
from v01_unload_fields import D, Path, read, json, digest, main

contract = D/"S6_V01_LAUNCH_R25_2026_12_16.json"


def logs(root, hashes=None):
    for path in sorted((root/"logs").glob("*.log.INFO.*")):
        if hashes:
            assert digest(path) == hashes[str(path.relative_to(root))]
        with path.open(errors="replace") as stream:
            yield from stream


def follow(spec):
    r24 = read(verified(spec["prior"]))
    r23 = read(verified(r24["prior"]))
    jobs = read(verified(r24["lag"]))["r21"]["jobs"]
    run = r23["runs"]["r21"]
    targets = {}
    for job, row in read(verified(spec["historical"]))["r21"]["rows"].items():
        times = [r["times"][0] for r in row["rays"] if r["state"] == "completed"]
        if times:
            x,y,z = jobs[job]["section"]
            assert len(set(times)) == 1
            targets[job] = dict(column=f"({x},{z})", band=f"{16*y}:{16*y+15}",
                                rays=len(times), epoch=times[0],
                                arrival=max(c["completed"] for c in row["columns"].values()))
    for line in logs(Path(run["root"]), read(verified(run["report"]))["hashes"]):
        if "[RelightAudit] job_submit" not in line and "[RelightAudit] worker_done" not in line:
            continue
        f = dict(re.findall(r"(\w+)=(\S+)", line))
        t = str(datetime.strptime(line[:25], "I%Y%m%d %H:%M:%S.%f"))
        for target in targets.values():
            if "job_submit" in line and t >= target["arrival"] and "submitted" not in target:
                if f["column"] == target["column"] and int(f["band"].split(":")[0]) <= -64 <= int(f["band"].split(":")[1]):
                    target.update(actual_band=f["band"], submitted=t, job=f["job"])
            if "worker_done" in line and f["job"] == target.get("job"):
                target.update(done=t, worker=f)
    assert sum(t["rays"] for t in targets.values()) == 6
    return targets


def stages(spec):
    fields = ("through_slices_ms","restore_round_ms","ready_wait_ms")
    rows = []
    samples = set()
    jobs = {}
    starts = {}
    for line in logs(Path(spec["artifacts"])):
        if "[RelightAudit] job_submit" in line:
            f = dict(re.findall(r"(\w+)=(\S+)", line))
            if f["band"].startswith("-64:"):
                jobs[f["job"]] = (line[:25], int(f["column"][1:].split(",")[0]))
        if "[RelightUnknownInput]" in line:
            f = dict(re.findall(r"(\w+)=(\S+)", line))
            x,y,z = map(int,f["coord"].strip("()").split(","))
            if f["job"] in jobs and y >= 4 and x == jobs[f["job"]][1]-1:
                samples.add((f"({x},0,{z})",jobs[f["job"]][0]))
        if "[WorldColumnSource] source=disk outcome=queued" in line:
            f = dict(re.findall(r"(\w+)=(\S+)", line))
            starts[f["coord"],f["demand_id"]] = line[:25]
        if "[WorldColumnSource] source=disk outcome=complete" not in line:
            continue
        f = dict(re.findall(r"(\w+)=(\S+)", line))
        if f["retry"] == "0":
            rows.append(dict(f,start=starts.get((f["coord"],f["demand_id"])),end=line[:25]))
    eight = [r for r in rows if r["timing_slices"] == "8"]
    errors = [r for r in rows if min(float(r[k]) for k in fields) < 0 or
              abs(sum(float(r[k]) for k in fields)-float(r["elapsed_ms"])) > 1]
    forward = [r for r in eight if r["start"] and any(
        c == r["coord"] and r["start"] <= t <= r["end"] for c,t in samples)]
    result = dict(forward_count=len(forward),
                  forward_dominant={k:sum(max(fields,key=lambda p:float(r[p]))==k for r in forward) for k in fields},
                  forward_medians={k:median(float(r[k]) for r in forward) for k in fields} if forward else {},
                  total=len(rows), eight=len(eight), errors=errors,
                  medians={k:median(float(r[k]) for r in eight)
                           for k in (*fields,"elapsed_ms")} if eight else {},
                  follow=follow(spec))
    Path(spec["timing_output"]).write_text(json.dumps(result,indent=2)+"\n")
    assert eight and not errors


if __name__ == "__main__":
    stages(read(contract))
    main(contract)
