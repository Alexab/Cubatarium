"""Evaluate failed-camera pixels independently without changing the normal verdict."""
import re
from v01_stale_source import base, spec, out, read, Path, json, digest, inspect, source, exe
from engine_source_hole_draw_reference import evaluate_records
from engine_rgb_reference import json_rows

if not __debug__:
    raise RuntimeError("Enable assertions")
scene = read(Path(base["fixture"]["path"]))
assert digest(source) == spec["source"]["sha256"]
assert digest(exe) == read(out/"exact-restored-identity.json")["exe"]
assert digest(Path(spec["healthy"]["path"])) == spec["healthy"]["sha256"]
healthy = read(Path(spec["healthy"]["path"]))
for key,value in json.loads(json.dumps(inspect(base))).items():
    assert value == healthy[key], key
for phase in ("healthy","one-fault","exact-restored"):
    fault = phase == "one-fault"
    q = Path(base["artifacts"]) if phase == "healthy" else out/phase
    data = read(Path(spec["healthy"]["path"]) if phase == "healthy" else out/(phase+".json"))
    route = read(q/"route.json")
    identity = read(out/(phase+"-identity.json")) if phase!="healthy" else spec["original_exe"]
    assert route["exe_sha256"] == identity.get("exe",identity.get("sha256"))
    assert all(v=="PASS" for k,v in data["components"].items() if k not in ("performance","visual"))
    assert data["lifecycle"]["status"]=="PASS"
    cam = data["camera"]
    if not fault:
        assert cam["status"]==data["draw"]["status"]=="PASS"
        continue
    assert cam["status"]=="FAIL" and cam["faults"]>0
    logs = sorted((q/"logs").glob("*.log.INFO.*"))
    action = read(q/"world-actions.json")
    entry = read(q/"bot-route.json")["world_actions"]["entries"][0]
    pivot = cam["action_frame"]
    assert pivot == action["observations"][0]["frame_epoch"]
    mismatches = 0
    for log in logs:
        assert digest(log)==data["hashes"][str(log.relative_to(q))]
        with log.open(errors="replace") as stream:
            for line in stream:
                if "[RgbReferenceMaterial] " in line:
                    witness=json.loads(line.split("[RgbReferenceMaterial] ",1)[1])
                    assert Path(witness["world_folder"]).resolve()==Path(action["world_folder"]).resolve()
                if "[CameraLightSample]" not in line:
                    continue
                f=dict(re.findall(r"(\w+)=(\S+)",line))
                frame=int(f["frame_epoch"])
                if frame==pivot:
                    continue
                assert f["ready"]=="1" and f["sky"]=="0"
                pos=tuple(map(int,f["cell"].strip("()").split(",")))
                def level(cell):
                    return max(0,15-sum(abs(a-b) for a,b in zip(cell,pos)))
                clean=max(map(level,scene["lighting_fixture"]["emitters"]))
                stale=max(clean,level(entry["cell"]))
                assert int(f["block_light"])==stale
                mismatches+=frame>pivot and stale!=clean
    assert mismatches==cam["faults"]
    perf=Path(read(q/"flight_sim_report.json")["perf_jsonl"])
    draw=evaluate_records(scene,json_rows(perf),logs,action_frame=pivot,world_epoch=cam["world_epoch"],
        cell=entry["cell"],expected=entry["expected"],replacement=entry["replacement"],
        initial_extra_emitters=[entry["cell"]])
    (out/"independent.json").write_text(json.dumps(dict(draw=draw,stale=mismatches,perf=digest(perf)),indent=2))
    print(draw["counts"],draw["missing_coverage"])

    from engine_source_hole_reference import HoleReference
    from engine_bound_field_evidence import read_bound_field
    from engine_rgb_reference import material_contract, shade_dry_floor, valid_material_witness
    import math
    assert draw["status"]=="FAIL"
    before,after=draw["counts"].values()
    for c in (before,after):
        assert not any(c[k] for k in ("geometry_faults","missing_bound","field_unjoined","unwitnessed"))
    assert not before["field_faults"] and not before["rgb_faults"]
    assert after["field_faults"] and after["rgb_faults"]
    model=HoleReference(scene,scene["lighting_fixture"]["emitters"],entry["cell"])
    materials,witnesses=material_contract(scene,logs)
    faces=set()
    changed=0
    for row in json_rows(perf):
        if row.get("kind")!="renderer_pixel_probe" or row["frame_epoch"]<=pivot:
            continue
        def vec(key):
            return [row["renderer_pixel_"+key+"_"+axis] for axis in "xyz"]
        origin,direction=vec("ray_origin"),vec("ray_direction")
        surface=model.surface(origin,direction)
        if surface is None:
            continue
        pos=surface.air
        clean=model.block_level(pos)
        stale=max(clean,level(entry["cell"]))
        assert read_bound_field(row)["packed"]==stale<<4
        if stale==clean:
            continue
        changed+=1
        camera=vec("camera_pos")
        hit=[a+b*surface.distance for a,b in zip(origin,direction)]
        material=materials[surface.material]
        assert valid_material_witness(witnesses[row["frame_epoch"],surface.material],material)
        predicted,_,_=shade_dry_floor(row,material["rgba"],stale,
            math.dist(camera,hit),math.hypot(hit[0]-camera[0],hit[2]-camera[2]))
        for key in ("renderer_pixel_pretransparent_rgba","renderer_pixel_rgba"):
            assert max(abs(((row[key]>>s)&255)-v) for s,v in zip((24,16,8,0),predicted))<=2
        if surface.hole:
            faces.add(surface.face)
    assert changed==after["field_faults"] and faces==set(range(5))
    (out/"stale-match.json").write_text(json.dumps(dict(camera=mismatches,field=changed,
        rgb_checked=changed,hole_faces=sorted(faces))))
