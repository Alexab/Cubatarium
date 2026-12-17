"""Verify the single missing AIR owner independently of RGB and bound field evidence."""
import re
from v01_air_identity import base, spec, out, read, Path, json, digest, inspect, source, exe
from engine_source_hole_draw_reference import evaluate_records
from engine_rgb_reference import json_rows


def evaluate(phase, root, report):
    route = read(root/"route.json")
    camera = report["camera"]
    fault = phase == "one-fault"
    if phase == "healthy":
        assert route["exe_sha256"] == spec["original_exe"]["sha256"]
    else:
        identity = read(out/(phase+"-identity.json"))
        assert identity["exe"] == route["exe_sha256"]
        assert (identity["source"] != digest(source)) == fault
    assert report["lifecycle"]["status"] == "PASS"
    assert all(v=="PASS" for k,v in report["components"].items() if k not in ("performance","visual"))
    assert not camera["missing_coverage"] and camera["faults"]==int(fault)
    assert camera["status"]==("FAIL" if fault else "PASS")
    assert camera["action_frame"]>65
    action=read(root/"world-actions.json")
    entry=read(root/"bot-route.json")["world_actions"]["entries"][0]
    assert action["observations"][0]["frame_epoch"]==camera["action_frame"]
    logs=sorted((root/"logs").glob("*.log.INFO.*"))
    target=[]
    zeros=[]
    for path in logs:
        assert digest(path)==report["hashes"][str(path.relative_to(root))]
        with path.open(errors="replace") as stream:
            for line in stream:
                if "[RgbReferenceMaterial] " in line:
                    witness=json.loads(line.split("[RgbReferenceMaterial] ",1)[1])
                    assert Path(witness["world_folder"]).resolve()==Path(action["world_folder"]).resolve()
                if "[CameraLightSample]" not in line:
                    continue
                f=dict(re.findall(r"(\w+)=(\S+)",line))
                if f["field_incarnation"]=="0":
                    zeros.append(int(f["frame_epoch"]))
                if f["frame_epoch"]=="65":
                    target.append(f)
    assert zeros==([65] if fault else [])
    sample,=target
    assert sample["cell"]=="(22,-47,51)" and sample["coord"]=="(1,-3,3)"
    assert (sample["ready"],sample["physical"],sample["resident"])==("1","1","0")
    assert sample["sky"]=="0" and sample["block_light"]=="13"
    assert int(sample["world_epoch"])==camera["world_epoch"]
    perf=Path(read(root/"flight_sim_report.json")["perf_jsonl"])
    draw=report["draw"]
    if fault:
        assert draw["reason"]=="missing_verified_source_camera_contract"
        draw=evaluate_records(read(Path(base["fixture"]["path"])),json_rows(perf),logs,
            action_frame=camera["action_frame"],world_epoch=camera["world_epoch"],
            cell=entry["cell"],expected=entry["expected"],replacement=entry["replacement"],
            initial_extra_emitters=[entry["cell"]])
    return dict(sample=sample, camera=camera["status"], faults=camera["faults"],
                draw=draw,perf=digest(perf),components=report["components"])


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    assert digest(source)==spec["source"]["sha256"]
    assert digest(exe)==read(out/"exact-restored-identity.json")["exe"]
    healthy=Path(spec["healthy"]["path"])
    assert digest(healthy)==spec["healthy"]["sha256"]
    results={}
    for phase in ("healthy","one-fault","exact-restored"):
        root=Path(spec["healthy_root"]) if phase=="healthy" else out/phase
        report=read(healthy if phase=="healthy" else out/(phase+".json"))
        assert json.loads(json.dumps(inspect(dict(base,artifacts=str(root)))))==report
        results[phase]=evaluate(phase,root,report)
    (out/"comparison.json").write_text(json.dumps(results,indent=2))
    for phase,item in results.items():
        assert item["draw"]["status"]=="PASS",phase
