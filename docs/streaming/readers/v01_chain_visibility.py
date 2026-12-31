"""Audit sampled visibility of the unchanged R35 route without granting acceptance."""
from collections import Counter
from v01_material_chain import D, Path, read, verified, json, digest, ROOT, world_fingerprint
from engine_source_hole_reference import HoleReference
from engine_rgb_reference import json_rows
from engine_bound_field_evidence import read_bound_field


def removal(scene,perf,draw):
    cell=[22,-49,51]
    emitters=scene["lighting_fixture"]["emitters"]
    models=[HoleReference(scene,emitters+[cell]),HoleReference(scene,emitters,cell)]
    missed=[]
    faces=Counter()
    counts=[Counter(),Counter()]
    for row in json_rows(perf):
        if row.get("kind")!="renderer_pixel_probe" or row["frame_epoch"]==draw["action_frame"]:
            continue
        epoch=row["frame_epoch"]
        phase=int(epoch>draw["action_frame"])
        def vec(key):
            return [row["renderer_pixel_"+key+"_"+axis] for axis in "xyz"]
        hit=models[phase].surface(vec("ray_origin"),vec("ray_direction"))
        if hit is None:
            continue
        if hit.hole:
            faces[hit.face]+=1
        bound=read_bound_field(row)
        assert bound and bound["world_epoch"]==draw["world_epoch"]
        z={k[22:]:v for k,v in row.items() if k.startswith("renderer_pixel_opaque_")}
        assert abs(z["hit_distance"]-hit.distance)<=.05+.001*hit.distance
        assert z["surface_valid"]==1 and z["vertex_light_face_index"]==hit.face
        assert z["vertex_light_block_id"]==hit.material
        flags=(z["drawable"],z["draw_ready"],z["preview_shader_override"])
        if flags==(1,1,0):
            counts[phase]["field_checked"]+=1
            continue
        counts[phase]["field_unjoined"]+=1
        missed.append(dict(epoch=epoch,phase=phase,xy=[row["renderer_pixel_x"],row["renderer_pixel_y"]],
            section=vec("opaque_chunk"),solid=hit.solid,flags=flags,source=z["light_source_kind"],
            baked_preview=z["vertex_light_preview"],packed=bound["packed"],
            expected=models[phase].block_level(hit.air)<<4,
            revisions={k:v for k,v in z.items() if k.endswith("_rev")}))
    for n,key in enumerate(("before","after")):
        for field in ("field_checked","field_unjoined"):
            assert counts[n][field]==draw["counts"][key][field]
    assert len(missed)==59
    summary=dict(faces=faces,flags=Counter(str(m["flags"]) for m in missed),
        epochs=Counter(m["epoch"] for m in missed),sources=Counter(m["source"] for m in missed),
        packed_mismatch=sum(m["packed"]!=m["expected"] for m in missed),
        baked_preview=sum(m["baked_preview"] for m in missed))
    return dict(summary=summary,missed=missed)


def main():
    spec=read(D/"S6_V01_LAUNCH_R36_2026_12_16.json")
    previous=read(verified(spec["prior"]))
    matrix=read(verified(spec["matrix"]))
    scene=read(verified(spec["fixture"]))
    supplement=read(verified(spec["comparison"]))
    rows={r["id"]:r for r in matrix["rows"]}
    parent=None
    summary={}
    for key,files in spec["runs"].items():
        row=rows[key]
        for item in files.values():
            verified(item)
        root=Path(files["route.json"]["path"]).parent
        receipt=verified(previous["runs"][key]["receipt"])
        item=read(receipt)
        assert item["previous"]==parent
        parent=digest(receipt)
        for side,field in (("source","before"),("target","after")):
            world=ROOT/"bin/worlds"/item[side]
            assert world_fingerprint(world)==item[field]
            user=read(world/"users.json")["Username"]
            assert all(user[k]==v for k,v in row["pose"].items())
        route=read(root/"route.json")
        bot=read(root/"bot-route.json")
        cmd=route["command"]
        assert float(cmd[cmd.index("--process-timeout")+1])==row["functional_timeout_seconds"]
        assert bot["waypoints"]==row["route"]["waypoints"]
        assert bot["world_actions"]==row["route"]["world_actions"]
        assert route["world_seed"]==row["seed"]
        assert all(route[k]==row["route"]["requested_"+k] for k in ("yaw","pitch"))
        report=read(root/"flight_sim_report.json")
        perf=Path(report["perf_jsonl"])
        result=previous["results"]["results"][key]
        assert digest(perf)==result["perf"]
        for file,h in result["logs"].items():
            assert digest(root/"logs"/file)==h
        summary[key]=dict(camera=result["camera"]["status"],draw=result.get("draw",{}).get("status"),
            action_frame=read(root/"world-actions.json")["observations"][0]["frame_epoch"],
            elapsed=report["wall_elapsed_sec"],targets=[len(p.get("inspection_targets",[])) for p in bot["waypoints"]])
        if key=="source-removal-return":
            rays=removal(scene,perf,result["draw"])
    output=dict(rows=summary,removal=rays,supplement=supplement["waypoints"])
    Path(spec["output"]).write_text(json.dumps(output,indent=2))
    print(summary,rays["summary"])


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    main()
