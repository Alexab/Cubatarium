"""Join the native unload acknowledgements to the unchanged route deadline."""
import math
import re
from v01_removal import inspect, read, D, Path, json, digest


def main(contract=D/"S6_V01_LAUNCH_R19_2026_12_16.json"):
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(contract)
    result = inspect(spec)
    q = Path(spec["artifacts"])
    trace = q/"round-trip-residency.log"
    lines = trace.read_text().splitlines()
    assert lines[-1].endswith("dropped=0 unpublished=0 complete=1")
    route = read(q/"bot-route.json")
    poses = list(map(json.loads,(q/"diagnostic_bot.jsonl").read_text().splitlines()))
    target = [a+b for a,b in zip(poses[0]["position"],route["waypoints"][1]["position"])]
    far = next(r["steady_tick_ms"] for r in poses if math.dist(target,r["position"])<=1.5)
    jobs = {}
    events = []
    for line in lines[:-1]:
        fields = dict(re.findall(r"(\w+)=(\S+)",line))
        name = fields["source"]
        tick = int(fields["tick_ms"])
        batch = fields["value"]
        if name == "disk_save_waiting":
            assert batch not in jobs
            jobs[batch] = dict(start=tick)
        elif name in ("unload_save_ack","unload_save_failed"):
            job = jobs[batch]
            assert "ack" not in job and tick>=job["start"]
            job.update(ack=tick,ok=name=="unload_save_ack",write_ms=tick-job["start"])
        elif name.startswith("unload_") or name=="disk_save_committed":
            job = jobs[batch]
            assert "decision" not in job and tick>=job["ack"]
            job.update(decision=name,tick=tick,wait_ms=tick-job["ack"])
        elif name in ("disk_column_queued","disk_column_complete") or (
                name=="remove" and fields["coord"]=="(1,-4,3)"):
            events.append(dict(name=name,tick=tick,relative_to_far_ms=tick-far,value=batch))
    assert list(jobs)==result["batches"]
    result.update(far_tick=far, jobs=jobs, events=events, trace=digest(trace),
                  poses=digest(q/"diagnostic_bot.jsonl"))
    print(json.dumps(result,indent=2))


if __name__=="__main__":
    main()
