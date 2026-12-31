"""Reconstruct perspective rays from angles and lens, independently of voxel probes."""
import math
from collections import defaultdict
from v01_pose import D, Path, read, verified, digest, json, check
from v01_inspection import grid
from v01_light import transports


def ray(frame, x, y):
    # Pixel centers, OpenGL lower-left origin. No inverse matrices or observed hits.
    cam = frame["camera"]
    w, h = frame["framebuffer"]
    assert 0 <= x < w and 0 <= y < h and cam["viewport"] == frame["viewport"]
    yaw, pitch = map(math.radians, frame["angles"])
    cy, sy = math.cos(yaw), math.sin(yaw)
    cp, sp = math.cos(pitch), math.sin(pitch)
    forward = (cp*cy, sp, cp*sy)
    right = (-sy, 0, cy)
    up = (-sp*cy, cp, -sp*sy)
    assert cam["world_up"] == [0, 1, 0] and math.dist(forward, cam["front"]) < 1e-5
    assert 0 < cam["fov_deg"] < 180 and abs(cam["aspect_ratio"] - w/h) < 1e-6
    tangent = math.tan(math.radians(cam["fov_deg"])/2)
    proj = cam["projection"]
    assert proj[11] == -1 and proj[8:10] == [0, 0]
    assert abs(proj[5]*tangent-1) < 1e-5 and abs(proj[0]*tangent*w/h-1) < 1e-5
    u, v = (tangent*(2*p+1-size)/h for p, size in ((x,w), (y,h)))
    length = math.hypot(1, u, v)
    return [(f + r*u + a*v)/length for f,r,a in zip(forward, right, up)]

def evaluate(spec, matrix, key):
    q = Path(spec["artifacts"])/key
    evidence = check(spec, matrix, key)
    case, = [c for c in matrix["rows"] if c["id"] == spec[key]["case"]]
    inspected = grid(q, evidence, case)
    transport = transports(read(q/"flight_sim_report.json"), key)
    assert transport["requested_transport_observed"]
    frames = defaultdict(list)
    by_sequence = {}
    with (q/"window.jsonl").open() as stream:
        for frame in map(json.loads, stream):
            if "frame" in frame:
                frames[frame["streaming_frame_epoch"]].append(frame)
                by_sequence[frame["frame"]] = frame
    assert len({f["world_epoch"] for f in by_sequence.values()}) == 1
    probes = set()
    surfaces, no_surface, gaps = 0, 0, []
    inspection_frames = {v["frame"] for v in inspected["views"]}
    errors, origins = [], []
    missing = defaultdict(int)
    perf, = (q/"logs").glob("perf*.jsonl")
    assert digest(perf) == evidence["perf_sha256"]
    with perf.open() as stream:
        for record in map(json.loads, stream):
            if record["kind"] != "renderer_pixel_probe":
                continue
            epoch = record["frame_epoch"]
            if len(frames.get(epoch, [])) != 1:
                missing[epoch] += 1
                continue
            frame, = frames[epoch]
            probes.add(frame["frame"])
            x, y = (record["renderer_pixel_"+axis] for axis in "xy")
            direction = ray(frame, x, y)
            observed = [record["renderer_pixel_ray_direction_"+a] for a in "xyz"]
            origin = [record["renderer_pixel_ray_origin_"+a] for a in "xyz"]
            opaque = {k.removeprefix("renderer_pixel_opaque_"):v for k,v in record.items()
                      if k.startswith("renderer_pixel_opaque_")}
            if opaque["surface_valid"]:
                surfaces += 1
                if (opaque["world_epoch"] != frame["world_epoch"] or not opaque["incarnation"]
                        or not opaque["drawable"] or not opaque["draw_ready"]
                        or not opaque["published_geom_rev"]):
                    gaps.append(dict(frame=frame["frame"], epoch=epoch, pixel=[x,y],
                                     inspection=frame["frame"] in inspection_frames,
                                     section=[opaque["chunk_"+a] for a in "xyz"],
                                     **{k:opaque[k] for k in ("world_epoch","incarnation","drawable",
                                        "draw_ready","published_geom_rev","published_light_rev",
                                        "mesh_revision","source_candidate_chunks","source_neighbor_matches")}))
            else:
                no_surface += 1
            errors.append(math.dist(direction, observed))
            origins.append(math.dist(frame["camera"]["position"], origin))
    assert errors and len(errors)+sum(missing.values()) == read(q/"smoke-verdict.json")["components"]["visual"]["samples"]
    for view in inspected["views"]:
        f = by_sequence[view["frame"]]
        view.update(epoch=f["streaming_frame_epoch"], world=f["world_epoch"],
                    sampled=f["frame"] in probes, origin=f["camera"]["position"],
                    corners=[ray(f,x,y) for y in (0,1439) for x in (0,2559)])
    assert not frames.get(-1)
    assert len(frames.get(epoch, [])) == 1
    assert math.dist(ray(frame,x,1439-y), observed) > math.dist(ray(frame,x,y), observed)
    assert math.dist(ray(f,0,0),ray(f,0,1439)) > 0.1
    try:
        ray(dict(f,camera=dict(f["camera"],fov_deg=f["camera"]["fov_deg"]/2)),0,0)
    except AssertionError:
        pass
    else:
        raise AssertionError("incorrect lens accepted")
    return dict(surfaces=surfaces, no_surface=no_surface, publication_gaps=gaps,
                joined=len(errors), unresolved=dict(missing), sampled_frames=len(probes),
                max_direction_error=max(errors), max_origin_error=max(origins),
                sampled_inspections=sum(i["sampled"] for i in inspected["views"]),
                transport=transport, components=evidence["components"], perf=digest(perf),
                inspection=inspected, visual="INCOMPLETE")


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_RAY_2026_12_13.json")
    matrix = read(verified(spec["matrix"]))
    result = {}
    for key in ("stock","cpu"):
        result[key] = evaluate(spec, matrix, key)
        print(key, {k:v for k,v in result[key].items() if k not in ("inspection","publication_gaps")}, "gaps", len(result[key]["publication_gaps"]))
    (Path(spec["artifacts"])/"ray-join.json").write_text(json.dumps(result, indent=2))
