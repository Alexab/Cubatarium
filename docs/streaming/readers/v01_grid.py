"""Verify the sampled QHD draw and live field identity, including remote sections."""
from collections import Counter
from v01_bound import D, Path, read, verified, json, bindings, classify, seam


def current(r, frame):
    verdict = classify(r, frame)
    if verdict != "draw_revision_join":
        return verdict
    actual = r["renderer_pixel_opaque_field_incarnation"]
    if (type(actual) is not int or actual <= 0 or
            actual != r["renderer_pixel_opaque_bound_field"]["field_incarnation"]):
        return "field_incarnation_mismatch"
    return "current_draw"


def measure(spec, matrix, key, baseline):
    report = bindings(spec, matrix, key)
    q = Path(spec["artifacts"])/key
    with (q/"window.jsonl").open() as stream:
        frames = {f["streaming_frame_epoch"]:f for f in map(json.loads,stream) if "frame" in f}
    inspected = {v["epoch"] for v in report["summary"]["inspection"]["views"]}
    total, views, remote, materials = Counter(), Counter(), Counter(), Counter()
    control_count = 0
    differences = []
    perf, = (q/"logs").glob("perf*.jsonl")
    with perf.open() as stream:
        for r in map(json.loads,stream):
            if r["kind"] != "renderer_pixel_probe" or not r["renderer_pixel_opaque_surface_valid"]:
                continue
            epoch = r["frame_epoch"]
            frame = frames[epoch]
            outcome = current(r, frame)
            if outcome not in ("current_draw", "missing_capture"):
                differences.append(dict(reason=outcome, frame=frame["frame"], epoch=epoch,
                    pixel=[r["renderer_pixel_x"],r["renderer_pixel_y"]],
                    section=[r["renderer_pixel_opaque_chunk_"+a] for a in "xyz"],
                    bound=r["renderer_pixel_opaque_bound_field"],
                    current={k:r["renderer_pixel_opaque_"+k] for k in (
                        "incarnation","chunk_content_revision","field_incarnation","field_light_rev",
                        "mesh_revision","published_geom_rev","published_light_rev","draw_ready")}))
            total[outcome] += 1
            if epoch in inspected:
                views[outcome] += 1
            eye = frame["camera"]["position"]
            coord = [r["renderer_pixel_opaque_chunk_"+a] for a in "xyz"]
            if sum(max(16*c-.5-p, p-(16*c+15.5), 0)**2 for c,p in zip(coord,eye)) > 32**2:
                remote[outcome] += 1
            if outcome == "current_draw":
                materials[r["renderer_pixel_opaque_vertex_light_block_id"]] += 1
                field = "renderer_pixel_opaque_field_incarnation"
                assert current(dict(r, **{field:r[field]+1}),frame) == "field_incarnation_mismatch"
                control_count += 1
    assert sum(total.values()) == report["summary"]["surfaces"]
    return dict(total=total, views=views, remote=remote, materials=materials,
                differences=differences, identity_controls=control_count, previous=baseline[key]["counts"], evidence=report,
                scope="Live field identity plus draw and revision checks. No independent expected lighting or pixel verdict.")


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_GRID_2026_12_13.json")
    matrix = read(verified(spec["matrix"]))
    baseline = read(verified(spec["baseline"]))
    result = dict(prior=seam(spec))
    for key in ("stock","cpu"):
        row = measure(spec,matrix,key,baseline)
        print(key, row["total"], row["views"], row["remote"], len(row["materials"]))
        result[key] = row
    (Path(spec["artifacts"])/"grid-join.json").write_text(json.dumps(result, indent=2))
