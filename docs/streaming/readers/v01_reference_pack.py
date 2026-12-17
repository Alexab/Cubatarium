"""Live constant texture control on a private copy of the saved dry cave."""
import copy
import math
import shutil
import subprocess
import sys
from v01_removal import D, ROOT, Path, read, inspect, json, digest, world_fingerprint
from v01_route_cost import verified
from engine_rgb_reference import (prepare, constant_png, material_contract, valid_material_witness,
                                  shade_dry_floor, json_rows)
from engine_source_hole_reference import HoleReference
from engine_source_draw_reference import evaluate as draw

spec = read(D/"S6_V01_LAUNCH_R33_2026_12_16.json")
base = read(verified(spec["route"]))
out = Path(spec["output"])
original = ROOT/"bin/worlds"/base["world"]
world = original.parent/spec["world"]
scene = read(verified(base["fixture"]))
old_pack = Path(scene["rgb_fixture"]["pack_path"])
pack = old_pack.parent/("EngineSmoke_rgb_"+world.name.removeprefix("EngineSmoke_"))
texture = pack/spec["texture"]


def unchanged():
    verified(spec["exe"])
    verified(base["config"])
    assert world_fingerprint(original)==base["source"]
    assert world_fingerprint(old_pack)==base["pack"]


def exercise():
    unchanged()
    assert world.parent==original.parent and not world.exists() and not pack.exists()
    shutil.copytree(original,world)
    assert world_fingerprint(world)==base["source"]
    metadata = world/"world_data.json"
    data = read(metadata)
    assert data["resource_packs"]["secondary"]==[old_pack.name]
    data["resource_packs"]["secondary"]=[]
    metadata.write_text(json.dumps(data,indent=2)+"\n")
    clean = prepare(copy.deepcopy(scene),world)
    assert Path(clean["rgb_fixture"]["pack_path"])==pack
    normal = texture.read_bytes()
    assert normal==(old_pack/spec["texture"]).read_bytes()
    source = world_fingerprint(world)
    for name,cmd in spec["runs"].items():
        fixture=copy.deepcopy(clean)
        changed = name=="one-fault"
        try:
            if changed:
                texture.write_bytes(constant_png(spec["rgba"]))
                fixture["rgb_fixture"]["files_sha256"][spec["texture"]]=digest(texture)
            archive=out/(name+"-pack")
            shutil.copytree(pack,archive)
            path=Path(cmd[-1])
            path.write_text(json.dumps(fixture,indent=2)+"\n")
            run=dict(base,world=world.name,source=source,pack=world_fingerprint(pack),
                     fixture=dict(path=str(path),sha256=digest(path)),artifacts=cmd[6])
            (out/(name+"-inputs.json")).write_text(json.dumps(run,indent=2))
            with (out/(name+".log")).open("xb") as log:
                proc=subprocess.run(cmd,stdout=log,stderr=subprocess.STDOUT)
            print(name,proc.returncode,flush=True)
            unchanged()
            assert world_fingerprint(pack)==world_fingerprint(archive)==run["pack"]
            if (Path(cmd[6])/"flight_sim_report.json").exists():
                result=inspect(run)
                (out/(name+".json")).write_text(json.dumps(result,indent=2))
                print(result["camera"]["status"],result["draw"]["status"],flush=True)
        finally:
            if changed:
                texture.write_bytes(normal)
    assert world_fingerprint(pack)==world_fingerprint(out/"healthy-pack")


def check():
    unchanged()
    assert world_fingerprint(pack)==world_fingerprint(out/"healthy-pack")
    summaries={}
    for name,cmd in spec["runs"].items():
        root=Path(cmd[6])
        run=read(out/(name+"-inputs.json"))
        fixture=read(verified(run["fixture"]))
        actual=read(out/(name+".json"))
        assert world_fingerprint(world)==run["source"]
        assert read(root/"route.json")["exe_sha256"]==spec["exe"]["sha256"]
        assert all(v=="PASS" for k,v in actual["components"].items() if k not in ("performance","visual"))
        assert actual["camera"]["status"]==actual["lifecycle"]["status"]=="PASS"
        archive=out/(name+"-pack")
        assert world_fingerprint(archive)==run["pack"]
        rgb=fixture["rgb_fixture"]
        rgb["pack_path"]=str(archive)
        files={p.relative_to(archive).as_posix():digest(p) for p in archive.rglob("*") if p.is_file()}
        assert files==rgb["files_sha256"]
        delta=[k for k,v in files.items() if digest(out/"healthy-pack"/k)!=v]
        fault=name=="one-fault"
        assert delta==([spec["texture"]] if fault else [])
        assert (archive/spec["texture"]).read_bytes()==(constant_png(spec["rgba"]) if fault else texture.read_bytes())
        replay=draw(fixture,root,initial_extra_emitters=[[22,-49,51]])
        assert json.loads(json.dumps(replay))==actual["draw"]
        assert not replay["missing_coverage"]
        assert replay["status"]==("FAIL" if fault else "PASS")
        for counts in replay["counts"].values():
            assert not any(counts[k] for k in ("geometry_faults","field_faults","field_unjoined","missing_bound","unwitnessed"))
        summaries[name]=dict(counts=replay["counts"],draw=replay["status"],camera=actual["camera"]["status"])
        if fault:
            summaries[name]["measured"]=verify_color(root,fixture,replay)
    (out/"comparison.json").write_text(json.dumps(summaries,indent=2))


def verify_color(root,fixture,replay):
    materials,witnesses=material_contract(fixture,sorted((root/"logs").glob("*.log.INFO.*")))
    expected=dict(materials[376],rgba=spec["rgba"])
    sources=fixture["lighting_fixture"]["emitters"]
    cell=[22,-49,51]
    models=[HoleReference(fixture,sources+[cell]),HoleReference(fixture,sources,cell)]
    counts=[0,0]
    authored_misses=[0,0]
    for row in json_rows(Path(read(root/"flight_sim_report.json")["perf_jsonl"])):
        if row.get("kind")!="renderer_pixel_probe" or row["frame_epoch"]==replay["action_frame"]:
            continue
        def vec(key):
            return [row["renderer_pixel_"+key+"_"+axis] for axis in "xyz"]
        phase=int(row["frame_epoch"]>replay["action_frame"])
        origin,direction=vec("ray_origin"),vec("ray_direction")
        surface=models[phase].surface(origin,direction)
        if surface is None or surface.material!=376:
            continue
        level=models[phase].block_level(surface.air)
        if level<=0:
            continue
        witness=witnesses[row["frame_epoch"],376]
        assert valid_material_witness(witness,expected) and not valid_material_witness(witness,materials[376])
        hit=[a+b*surface.distance for a,b in zip(origin,direction)]
        camera=vec("camera_pos")
        predicted,_,_=shade_dry_floor(row,spec["rgba"],level,math.dist(camera,hit),
                                      math.hypot(camera[0]-hit[0],camera[2]-hit[2]))
        authored,_,_=shade_dry_floor(row,materials[376]["rgba"],level,math.dist(camera,hit),
                                     math.hypot(camera[0]-hit[0],camera[2]-hit[2]))
        missed=True
        for key in ("renderer_pixel_pretransparent_rgba","renderer_pixel_rgba"):
            assert max(abs(((row[key]>>s)&255)-v) for s,v in zip((24,16,8,0),predicted))<=2
            missed &= max(abs(((row[key]>>s)&255)-v) for s,v in zip((24,16,8,0),authored))>2
        authored_misses[phase]+=int(missed)
        counts[phase]+=1
    assert min(counts)>0 and counts==[replay["counts"][k]["rgb_faults"] for k in ("before","after")]
    return dict(changed_matches=counts,authored_misses=authored_misses)


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    if sys.argv[1:]==["--exercise"]:
        exercise()
    else:
        check()
