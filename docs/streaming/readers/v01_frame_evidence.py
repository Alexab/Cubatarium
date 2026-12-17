"""Verify the single prior-frame GPU binding independently of RGB and bound field evidence."""
import re
from v01_frame_binding_repeat import base, spec, out, read, Path, json, digest, inspect, source, exe
from engine_source_hole_draw_reference import evaluate_records
from engine_bound_field_evidence import read_bound_field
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
    assert not camera["missing_coverage"] and camera["faults"]==0
    assert camera["status"]=="PASS"
    assert camera["action_frame"]>65
    action=read(root/"world-actions.json")
    entry=read(root/"bot-route.json")["world_actions"]["entries"][0]
    assert action["observations"][0]["frame_epoch"]==camera["action_frame"]
    logs=sorted((root/"logs").glob("*.log.INFO.*"))
    markers=[]
    for path in logs:
        assert digest(path)==report["hashes"][str(path.relative_to(root))]
        with path.open(errors="replace") as stream:
            for line in stream:
                if "[PriorFrameBinding]" in line:
                    markers.append({k:int(v) for k,v in re.findall(r"(current|donor|packed)=(\d+)",line)})
    assert len(markers)==int(fault)
    perf=Path(read(root/"flight_sim_report.json")["perf_jsonl"])
    draw=report["draw"]
    if fault:
        assert draw["status"]=="FAIL" and draw["reason"]=="malformed_source_hole_draw_evidence"
        marker,=markers
        errors=[]
        donor=[]
        key="renderer_pixel_opaque_bound_field"
        def replay():
            for row in json_rows(perf):
                if row.get("kind")=="renderer_pixel_probe":
                    xy=row["renderer_pixel_x"],row["renderer_pixel_y"]
                    try:
                        field=read_bound_field(row)
                    except ValueError as exc:
                        assert str(exc)=="bound field from another frame"
                        assert xy==(864,405) and row["frame_epoch"]==marker["current"]
                        assert marker["donor"]<marker["current"] and row[key]["frame_epoch"]==marker["donor"]
                        assert row[key]["packed"]==marker["packed"]>0
                        errors.append(row[key])
                        row=dict(row)
                        row[key]=dict(row[key],frame_epoch=row["frame_epoch"])
                        assert read_bound_field(row)==row[key]
                    else:
                        if xy==(864,405) and row["frame_epoch"]==marker["donor"]:
                            donor.append(field)
                yield row
        draw=evaluate_records(read(Path(base["fixture"]["path"])),replay(),logs,
            action_frame=camera["action_frame"],world_epoch=camera["world_epoch"],
            cell=entry["cell"],expected=entry["expected"],replacement=entry["replacement"],
            initial_extra_emitters=[entry["cell"]])
        assert len(errors)==1 and donor==errors
        marker["field"]=donor[0]
    return dict(markers=markers,original_draw=report["draw"]["status"], camera=camera["status"], faults=camera["faults"],
                draw=draw,perf=digest(perf),components=report["components"])


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    assert digest(source)==spec["source"]["sha256"]
    assert digest(exe)==read(out/"exact-restored-identity.json")["exe"]
    healthy=Path(spec["healthy"]["path"])
    assert digest(healthy)==spec["healthy"]["sha256"]
    results={}
    phases=["healthy","one-fault"]
    if (out/"restore-retry/flight_sim_report.json").exists():
        phases.append("exact-restored")
    for phase in phases:
        root=Path(spec["healthy_root"]) if phase=="healthy" else out/("restore-retry" if phase=="exact-restored" else phase)
        if phase=="exact-restored":
            retry=read(Path(__file__).resolve().parents[1]/"S6_V01_LAUNCH_R29B_RETRY_2026_12_16.json")
            assert retry["command"][6]==str(root) and retry["exe"]["sha256"]==digest(exe)
            (out/"exact-restored.json").write_text(json.dumps(inspect(dict(base,artifacts=str(root))),indent=2))
        report=read(healthy if phase=="healthy" else out/(phase+".json"))
        assert json.loads(json.dumps(inspect(dict(base,artifacts=str(root)))))==report
        results[phase]=evaluate(phase,root,report)
    (out/"comparison.json").write_text(json.dumps(results,indent=2))
    print("restored", "evaluated" if "exact-restored" in results else "INCOMPLETE")
    for phase,item in results.items():
        assert item["draw"]["status"]=="PASS",phase
