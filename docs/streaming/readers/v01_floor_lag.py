"""Join missing floor rays to native mesh owners and bounded relight history."""
from collections import Counter, defaultdict
from pathlib import Path
import json
import re
import sys

D = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(D.parents[1]/"tools"))
from engine_smoke_run import digest
from engine_source_hole_reference import HoleReference
from engine_air_field_identity_control import FIXTURE, FIXTURE_SHA256


def read(path):
    return json.loads(path.read_bytes())


def verified(item):
    path = Path(item["path"])
    assert digest(path) == item["sha256"]
    return path


def analyze(spec, scene):
    root = Path(spec["root"])
    report = read(verified(spec["report"]))
    expected = read(verified(spec["geometry"]))
    model = HoleReference(scene,scene["lighting_fixture"]["emitters"],[22,-49,51])
    wanted = {tuple(c//16 for c in h["xyz"]) for h in expected}
    inputs = defaultdict(list)
    history = defaultdict(list)
    workers = {}
    submissions = {}
    unknown = defaultdict(list)
    for path in sorted((root/"logs").glob("*.log.INFO.*")):
        assert digest(path) == report["hashes"][str(path.relative_to(root))]
        with path.open(errors="replace") as stream:
            for line in stream:
                if not any(k in line for k in ("[RequiredWorldInputs]","[RelightAudit] worker_done",
                                               "[RelightUnknownInput]", "[RelightAudit] job_submit",
                                               "[RelightAudit] slice_handoff")):
                    continue
                f = dict(re.findall(r"(\w+)=(\S+)",line))
                timestamp = line.split()[1]
                if "[RequiredWorldInputs]" in line:
                    inputs[int(f["epoch"])].append((timestamp,f))
                elif "[RelightUnknownInput]" in line:
                    unknown[f["job"]].append(list(map(int,f["coord"].strip("()").split(","))))
                elif "[RelightAudit] job_submit" in line:
                    assert f["job"] not in submissions
                    submissions[f["job"]] = f["source"]
                elif "worker_done" in line:
                    workers[f["job"]] = int(f["unknown_inputs"])
                else:
                    coord = tuple(map(int,f["coord"].strip("()").split(",")))
                    if coord in wanted:
                        history[coord].append((timestamp,f))
    missing = []
    observed = defaultdict(set)
    keys = set()
    rebuilt = []
    with verified(spec["perf"]).open() as stream:
        for line in stream:
            if '"renderer_pixel_probe"' not in line:
                continue
            row = json.loads(line)
            epoch = row["frame_epoch"]
            if row["kind"]!="renderer_pixel_probe" or epoch<=report["camera"]["action_frame"]:
                continue
            z = {k[15:]:v for k,v in row.items() if k.startswith("renderer_pixel_")}
            vec = lambda key: [z[key+"_"+c] for c in "xyz"]
            coord = tuple(vec("voxel_chunk"))
            if coord in wanted and z["voxel_chunk_published_geom_rev"]>0 and z["opaque_hit_distance"]>0:
                if abs(z["voxel_hit_distance"]-z["opaque_hit_distance"]) <= .05+.001*z["voxel_hit_distance"]:
                    observed[coord].add(epoch)
            origin = vec("ray_origin")
            s = model.surface(origin,vec("ray_direction"))
            if not s:
                continue
            depth = z["opaque_hit_distance"]
            if (abs(depth-s.distance)<=.05+.001*s.distance and z["opaque_surface_valid"]==1 and
                z["opaque_vertex_light_face_index"]==s.face and z["opaque_vertex_light_block_id"]==s.material):
                continue
            key = epoch,z["probe_id"],z["x"],z["y"]
            assert key not in keys
            keys.add(key)
            assert tuple(vec("voxel_hit"))==tuple(s.solid) and coord==tuple(c//16 for c in s.solid)
            assert z["voxel_hit_block_id"]==s.material and abs(z["voxel_hit_distance"]-s.distance)<.01
            rebuilt.append(dict(frame=epoch,xyz=list(s.solid),hole=s.hole,depth=depth,origin=origin,
                expected=s.distance,level=model.block_level(s.air),bound=z["opaque_bound_field"]["captured"]))
            time,req = inputs[epoch][-1]
            focus = list(map(int,req["focus"].strip("()").split(",")))
            radius = max(abs(coord[0]-focus[0]),abs(coord[2]-focus[1]))
            assert radius<=int(req["presentation"])==3
            chunk = {k[12:]:v for k,v in z.items() if k.startswith("voxel_chunk_")}
            assert not chunk["published_geom_rev"] and not chunk["source_index_count"]
            assert chunk["pending_light"] and not chunk["has_settled_light"]
            flags = chunk["work_owner_flags"]
            owner = "awaiting_light" if flags&4096 else "dirty" if flags&1 else "building" if flags&2 else "other"
            prior = [f for t,f in history[coord] if t<time]
            context = None
            if prior:
                h = prior[-1]
                context = dict(job=h["job"], unknown_inputs=workers.get(h["job"]),
                    settled=h["settled_current"], deferred=h["defer_until_lit"],
                    field=h["field_light_rev"], published=h["mesh_published"])
            missing.append(dict(key=key,section=coord,radius=radius,owner=owner,flags=flags,
                field=chunk["field_light_rev"],stage=chunk["demand_active_stage"],
                desired=chunk["demand_desired_geom_rev"],prior_section_context=context))
    assert rebuilt==expected
    for hit in missing:
        hit["next_observed"] = min((n for n in observed[hit["section"]] if n>hit["key"][0]),default=None)
    jobs = {}
    for hit in missing:
        ctx = hit["prior_section_context"]
        if not ctx:
            continue
        job = ctx["job"]
        # The native logger lists at most eight unknown inputs per job.
        assert 0 < len(unknown[job]) <= min(8,workers[job])
        jobs[job] = dict(source=submissions[job],unknown_total=workers[job],
                         section=hit["section"],examples=unknown[job])
    summary = dict(sources=dict(Counter(j["source"] for j in jobs.values())),total=len(missing),frames=len({h["key"][0] for h in missing}),
        owners=dict(Counter(h["owner"] for h in missing)),radii=dict(Counter(h["radius"] for h in missing)),
        later=sum(h["next_observed"] is not None for h in missing),
        prior_unknown=sum((h["prior_section_context"] or {}).get("unknown_inputs",0)>0 for h in missing))
    return dict(summary=summary,missing=missing,jobs=jobs)


if __name__=="__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_V01_LAUNCH_R23_2026_12_16.json")
    verified(spec["prior"])
    for item in spec["sources"]:
        verified(item)
    path = D.parents[1]/FIXTURE
    assert digest(path)==FIXTURE_SHA256
    result = {k:analyze(v,read(path)) for k,v in spec["runs"].items()}
    Path(spec["output"]).write_text(json.dumps(result,indent=2))
    print({k:v["summary"] for k,v in result.items()})
