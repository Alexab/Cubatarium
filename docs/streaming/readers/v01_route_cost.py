"""Compare Release flight timings without conflating bot time and wall time."""
from collections import Counter
from datetime import datetime
import re
from v01_removal import D, Path, read, json, digest


def verified(item):
    path=Path(item["path"])
    assert digest(path)==item["sha256"]
    return path


def analyze(run):
    bot=[json.loads(line) for line in verified(run["bot"]).open()]
    assert bot[-1]["state"]=="complete"
    visits=[next(row["time"] for row in bot if row["waypoints_visited"]==n) for n in (1,2,3)]
    timed_out="HANG-KILLED exit=124" in verified(run["runner"]).read_text(errors="replace")
    cameras={}
    sync=[]
    reuse=[]
    edits=[]
    shutdown=[]
    times=[]
    for item in run["logs"]:
        with verified(item).open(errors="replace") as stream:
            for line in stream:
                if not line.endswith("\n") or not re.match(r"I\d{8} ",line):
                    continue
                t=datetime.strptime(line[:25],"I%Y%m%d %H:%M:%S.%f")
                times.append(t)
                if "[CameraLightSample]" in line:
                    epoch=int(re.search(r"frame_epoch=(\d+)",line)[1])
                    assert epoch not in cameras
                    cameras[epoch]=t
                if "sync_geometry event=apply" in line:
                    sync.append((t,dict(re.findall(r"(\w+)=(\S+)",line))))
                if "sync_geometry event=reuse" in line:
                    reuse.append(t)
                if "sync_edit event=select" in line:
                    edits.append(t)
                if "shutdown requested_n=" in line:
                    shutdown.append(t)
    first=min(times)
    def elapsed(t):
        return round((t-first).total_seconds(),3)
    keys=("wall_ms","physics_block_ms","render_total_ms","world_streaming_phase_ms","swap_wait_ms")
    sums=Counter()
    epochs=set()
    incomplete=0
    with verified(run["perf"]).open() as stream:
        for line in stream:
            if not line.endswith("\n"):
                incomplete+=1
                continue
            if '"spike"' not in line:
                continue
            row=json.loads(line)
            if row["kind"]!="spike" or row["frame_epoch"] not in cameras:
                continue
            epoch=row["frame_epoch"]
            assert epoch not in epochs
            epochs.add(epoch)
            for k in keys:
                sums[k]+=row[k]
    min_camera,max_camera=min(cameras.values()),max(cameras.values())
    live=[f for t,f in sync if min_camera<=t<=max_camera]
    stats=dict(apply=len(live),reuse=sum(min_camera<=t<=max_camera for t in reuse),
               incomplete=sum(f["inputs_complete"]=="0" for f in live),
               unchanged=sum(f["changed"]=="0" for f in live),
               **{k:round(sum(float(f[k]) for f in live)/1000,3) for k in ("capture_ms","compute_ms")})
    return dict(sync_in_camera_interval_seconds=stats,timeout=timed_out,visits=visits,bot_complete=bot[-1]["time"],
                first_camera=elapsed(min(cameras.values())),last_camera=elapsed(max(cameras.values())),
                last_info=elapsed(max(times)),shutdown=[elapsed(t) for t in shutdown],
                edits=len(edits),last_edit=elapsed(max(edits)),paints=len(cameras),
                spikes=len(epochs),incomplete_perf_lines=incomplete,
                sampled_seconds={k:round(v/1000,3) for k,v in sums.items()})


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec=read(D/"S6_V01_LAUNCH_R30_2026_12_16.json")
    verified(spec["previous"])
    results={name:analyze(run) for name,run in spec["runs"].items()}
    assert len(results)==4 and sum(r["timeout"] for r in results.values())==2
    Path(spec["output"]).write_text(json.dumps(results,indent=2))
    for k,v in results.items():
        print(k,v)
