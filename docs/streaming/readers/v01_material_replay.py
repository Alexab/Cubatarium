"""Cross-check real handoffs and retain independent light/coverage results."""
import copy
from v01_material_chain import chain, D, ROOT, Path, read, json, verified, digest
from v01_removal import camera, draw

if not __debug__:
    raise RuntimeError("Enable assertions")
spec=read(D/"S6_V01_LAUNCH_R35_2026_12_16.json")
root=Path(spec["output"])
scene=read(verified(spec["fixture"]))
rows,_=chain.stages(chain.GPU)
row=rows[0]
stage=root/row["id"]
first=read(root/(row["id"]+".handoff.json"))
world=ROOT/"bin/worlds"/first["source"]
pack=scene["rgb_fixture"]["pack_id"]
pose=copy.deepcopy(row)
pose["pose"]["pitch"]+=1
rejected=[]
for label,folder,case,expected,material in [
        ("digest",world,row,"0"*64,"stone"),("pose",world,pose,first["before"],"stone"),
        ("cell",world,row,first["before"],"glowstone"),
        ("missing",world.parent/"EngineSmoke_missing_r35",row,first["before"],"stone")]:
    try:
        chain.verified_save(folder,case,expected,pack,material)
    except ValueError as exc:
        rejected.append([label,str(exc)])
    else:
        raise AssertionError(label)
try:
    chain.material_receipt(row,stage,first["target"],first["before"],{first["source"]},2,pack)
except ValueError as exc:
    assert str(exc)=="wrong input world"
    rejected.append(["world",str(exc)])
else:
    raise AssertionError("foreign input")
results={}
for row in rows:
    key=row["id"]
    folder=root/key
    entry=row["route"]["world_actions"]["entries"][0]
    extra=[entry["cell"]] if entry["expected"]=="glowstone" else []
    report=read(folder/"flight_sim_report.json")
    logs=sorted((folder/"logs").glob("*.log.INFO.*"))
    gpu=0
    for log in logs:
        with log.open(errors="replace") as stream:
            gpu+=sum("transport=gpu dispatches=15 readbacks=1" in line for line in stream)
    result=dict(camera=camera(scene,folder,initial_extra_emitters=extra),
                gpu_dispatch_records=gpu,perf=digest(Path(report["perf_jsonl"])),
                logs={p.name:digest(p) for p in logs})
    if "replacement" in entry:
        result["draw"]=draw(scene,folder,initial_extra_emitters=extra)
    results[key]=result
    print(key,gpu,[(k,v["status"],v.get("reason"),v.get("missing_coverage")) for k,v in result.items() if k in ("camera","draw")])
(root/"replay.json").write_text(json.dumps(dict(results=results,rejected=rejected),indent=2))
