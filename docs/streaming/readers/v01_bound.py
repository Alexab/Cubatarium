"""Join observed draw bindings to W261 geometry. Never infer a missing draw."""
from collections import Counter
import math
from v01_ray import D, Path, read, verified, digest, json, ray, evaluate
from engine_bound_field_evidence import read_bound_field


def seam(spec):
    prior = verified(spec["prior"])
    gap, = read(prior)["stock"]["publication_gaps"]
    root = prior.parent/"stock"
    assert digest(root/"window.jsonl") == read(prior)["stock"]["inspection"]["window_sha256"]
    perf, = (root/"logs").glob("perf*.jsonl")
    assert digest(perf) == read(prior)["stock"]["perf"]
    with (root/"window.jsonl").open() as stream:
        f, = [v for v in map(json.loads,stream) if v.get("frame") == gap["frame"]]
    with perf.open() as stream:
        r, = [v for v in map(json.loads,stream) if v.get("kind") == "renderer_pixel_probe"
              and v["frame_epoch"] == gap["epoch"] == f["streaming_frame_epoch"]
              and [v["renderer_pixel_x"],v["renderer_pixel_y"]] == gap["pixel"]]
    direction = ray(f,*gap["pixel"])
    eye = f["camera"]["position"]
    surface = [r["renderer_pixel_opaque_surface_"+a] for a in "xyz"]
    t = (47.5-eye[1])/direction[1]
    crossing = [p+t*d for p,d in zip(eye,direction)]
    assert t > 0 and math.dist(crossing,surface) < .01
    candidates = [[math.floor((p+sign*.002*d+.5)/16) for p,d in zip(crossing,direction)]
                  for sign in (-1,1)]
    assert candidates == [gap["section"],[-14,2,6]]
    assert not r["renderer_pixel_opaque_bound_field"]["requested"]
    return dict(gap=gap, surface=surface, crossing=crossing, candidates=candidates,
                status="INCOMPLETE", reason="No original draw witness identifying the triangle")


def classify(r, frame):
    try:
        e = read_bound_field(r)
    except ValueError as exc:
        return str(exc)
    if e is None:
        return "missing_capture"
    if frame["world_epoch"] != e["world_epoch"] or frame["streaming_frame_epoch"] != e["frame_epoch"]:
        return "frame_or_world"
    for src, dst in (("geometry_incarnation","incarnation"),("geometry_content","chunk_content_revision"),
                     ("field_revision","field_light_rev")):
        if e[src] != r["renderer_pixel_opaque_"+dst]:
            return src
    if not all(r["renderer_pixel_opaque_"+k] for k in ("vertex_light_valid","draw_ready","drawable")):
        return "missing_surface"
    return "draw_revision_join"

def bindings(spec, matrix, key):
    summary = evaluate(spec, matrix, key)
    q = Path(spec["artifacts"])/key
    assert read(q/"route.json")["observe_bound_light"]
    targets = {v["frame"] for v in summary["inspection"]["views"]}
    with (q/"window.jsonl").open() as stream:
        frames = {f["streaming_frame_epoch"]:f for f in map(json.loads,stream) if "frame" in f}
    assert not summary["unresolved"]
    counts, inspected, sections, controls = Counter(), Counter(), set(), 0
    examples = {}
    outside = Counter()
    perf, = (q/"logs").glob("perf*.jsonl")
    with perf.open() as stream:
        for r in map(json.loads,stream):
            if r["kind"] != "renderer_pixel_probe" or not r["renderer_pixel_opaque_surface_valid"]:
                continue
            frame = frames[r["frame_epoch"]]
            result = classify(r,frame)
            counts[result] += 1
            if frame["frame"] in targets:
                inspected[result] += 1
            name = "renderer_pixel_opaque_bound_field"
            e = r[name]
            coord = tuple(r["renderer_pixel_opaque_chunk_"+a] for a in "xyz")
            eye = frame["camera"]["position"]
            distance = math.hypot(*(max(16*c-.5-p, p-(16*c+15.5), 0)
                                    for c,p in zip(coord,eye)))
            if distance > 32:
                outside[result] += 1
            examples.setdefault(result, dict(frame=frame["frame"], section=coord, evidence=e,
                pixel=[r["renderer_pixel_x"],r["renderer_pixel_y"]]))
            if result == "draw_revision_join":
                sections.add((e["world_epoch"],coord,e["geometry_incarnation"],e["field_incarnation"]))
                for change in (dict(frame_epoch=e["frame_epoch"]+1),
                               dict(field_revision=e["field_revision"]+1),dict(captured=False)):
                    assert classify(dict(r, **{name:dict(e,**change)}),frame) != result
                    controls += 1
    assert sum(counts.values()) == summary["surfaces"]
    return dict(summary=summary, counts=counts, outside32=outside, inspections=inspected, examples=examples,
                section_field_identities=len(sections), controls=controls,
                scope="Draw-time capture and current revisions only. Independent field incarnation and material expected values still required.")


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_BOUND_2026_12_13.json")
    matrix = read(verified(spec["matrix"]))
    result = dict(prior=seam(spec))
    for key in ("stock","cpu"):
        result[key] = bindings(spec,matrix,key)
        print(key, result[key]["counts"], result[key]["inspections"], result[key]["controls"], result[key]["outside32"])
    (Path(spec["artifacts"])/"bound-join.json").write_text(json.dumps(result, indent=2))
