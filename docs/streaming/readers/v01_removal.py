"""Preserve native removal failures and separate camera diagnostics from lifecycle proof."""
from collections import Counter
import json
from pathlib import Path
import re
import sys

D = Path(__file__).resolve().parents[1]
ROOT = D.parents[1]
sys.path.insert(0,str(ROOT/"tools"))
from engine_smoke_run import world_fingerprint, digest
from engine_world_actions import read_disk_cell
from engine_round_trip_evidence import evaluate as returned
from engine_source_camera_reference import evaluate as camera
from engine_source_draw_reference import evaluate as draw


def read(path):
    return json.loads(path.read_bytes())


def inspect(spec):
    q = Path(spec["artifacts"])
    for key in ("fixture","matrix","config","actions"):
        assert digest(Path(spec[key]["path"])) == spec[key]["sha256"]
    scene = read(Path(spec["fixture"]["path"]))
    pack = ROOT/"bin/resource_packs"/scene["rgb_fixture"]["pack_id"]
    assert world_fingerprint(pack) == spec["pack"]
    route = read(q/"route.json")
    original = ROOT/"bin/worlds"/spec["world"]
    assert route["source_world_sha256"] == route["prepared_world_sha256"] == spec["source"] == world_fingerprint(original)
    bot = read(q/"bot-route.json")
    assert bot["world_actions"] == read(Path(spec["actions"]["path"]))
    report = read(q/"flight_sim_report.json")
    actions = read(q/"world-actions.json")
    first,last = actions["observations"]
    cell = first["cell"]
    target = ROOT/"bin/worlds"/route["fixture_world"]
    assert target == Path(actions["world_folder"]) and target != original
    assert cell == last["cell"] == [22,-49,51]
    assert first["before_id"] == 376 and first["after_id"] == last["after_id"] == 0
    src,dst = [read_disk_cell(w,cell) for w in (original,target)]
    assert src["id"] == 376 and dst["id"] == 0
    verdict = read(q/"smoke-verdict.json")
    lifecycle = returned(q,report,bot)
    assert lifecycle == verdict["components"]["route"]
    trace = (q/"round-trip-residency.log").read_text()
    batches = re.findall(r"source=disk_save_waiting .*?value=(\d+)",trace)
    extra = [cell]
    logs = sorted((q/"logs").glob("*.log.INFO.*"))
    counts = Counter()
    frames = set()
    epochs = set()
    examples = []
    for path in logs:
        with path.open(errors="replace") as stream:
            for line in stream:
                if "[CameraLightSample]" not in line:
                    continue
                f = dict(re.findall(r"\b(\w+)=(\S+)",line))
                epoch = int(f["frame_epoch"])
                epochs.add(int(f["world_epoch"]))
                if epoch in frames:
                    counts["duplicates"] += 1
                frames.add(epoch)
                if epoch == first["frame_epoch"]:
                    counts["unordered"] += 1
                    continue
                if f["ready"] != "1" or f["physical"] != "1" or f["resident"] != "0":
                    counts["unavailable"] += 1
                    continue
                pos = tuple(map(int,f["cell"].strip("()").split(",")))
                def light(sources):
                    return max(0,15-min(sum(abs(a-b) for a,b in zip(pos,e)) for e in sources))
                emitters = scene["lighting_fixture"]["emitters"]
                before,after = light(emitters+extra),light(emitters)
                phase = "before" if epoch < first["frame_epoch"] else "after"
                expected = before if phase=="before" else after
                counts[phase] += 1
                if before != after:
                    counts[phase+"_changed_region"] += 1
                if int(f["block_light"]) != expected or int(f["sky"]) != 0:
                    counts["mismatch"] += 1
                    if len(examples)<5:
                        examples.append(dict(frame=epoch,cell=pos,expected=expected,actual=int(f["block_light"])))
    return dict(status=verdict["status"],components={k:v["status"] for k,v in verdict["components"].items()},
                lifecycle=lifecycle,incarnations=[first["incarnation"],last["incarnation"]],
                batches=batches,trace_summary=trace.splitlines()[-1],original=src,final=dst,
                camera=camera(scene,q,initial_extra_emitters=extra),draw=draw(scene,q,initial_extra_emitters=extra),
                diagnostic_only=dict(counts=dict(counts),examples=examples,frame_range=[min(frames),max(frames)],
                    frames=len(frames),reported=report["ingame_frames"],world_epochs=sorted(epochs)),
                hashes={str(p.relative_to(q)):digest(p) for p in [*logs,*q.glob("*.json"),q/"round-trip-residency.log"]})


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    print(json.dumps(inspect(read(D/"S6_V01_LAUNCH_R18_2026_12_16.json")),indent=2))
