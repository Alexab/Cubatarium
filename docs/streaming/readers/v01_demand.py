"""Tie W261 draw differences to retained demand records without inferring absent events."""
from collections import Counter, defaultdict
from v01_grid import D, Path, read, verified, json, measure, seam, current
from v01_ray import digest, check
from v01_inspection import matches
from v01_light import transports


def inspect_grid(spec, matrix, key, baseline):
    q = Path(spec["artifacts"])/key
    proof = check(spec, matrix, key)
    with (q/"window.jsonl").open() as stream:
        frames = {f["frame"]: f for f in map(json.loads,stream) if "frame" in f}
    case, = [c for c in matrix["rows"] if c["id"] == spec[key]["case"]]
    bases = [proof["first_tick"]["yaw"],case["route"]["requested_yaw"]]
    faults = []
    for i in range(24):
        r = read(q/"captures"/f"inspection_{i:04}.png.json")
        f = frames[r["frame_sequence"]]
        expected = [bases[i//12]+90*((i%12)//3),[-45,0,45][i%3]]
        if not matches(f,r,expected):
            faults.append(dict(id=i,frame=f["frame"],expected=expected,actual=f["angles"],receipt=r))
    if not faults:
        return measure(spec,matrix,key,baseline)
    # Retain exact pose failure. Only analyze raw demand observations for this run.
    transport = transports(read(q/"flight_sim_report.json"),key)
    assert transport["requested_transport_observed"]
    return dict(exact_grid="FAIL",faults=faults,transport=transport,total=None,differences=[],
                evidence=dict(summary=dict(perf=proof["perf_sha256"],components=proof["components"],
                    inspection=dict(window_sha256=proof["frames"]["sha256"]))))


def identity(row):
    return tuple(row[k] for k in ("cx", "cy", "cz", "world_epoch", "incarnation"))


def evidence(q, grid, watched):
    targets = grid["differences"]
    summary = grid["evidence"]["summary"]
    perf, = (q/"logs").glob("perf*.jsonl")
    assert digest(perf) == summary["perf"]
    assert digest(q/"window.jsonl") == summary["inspection"]["window_sha256"]
    with (q/"window.jsonl").open() as stream:
        frames = {f["streaming_frame_epoch"]:f for f in map(json.loads,stream) if "frame" in f}
    bumps = defaultdict(list)
    pixels, lifecycle = {}, defaultdict(list)
    missed, reasons = Counter(), Counter()
    with perf.open() as stream:
        for r in map(json.loads,stream):
            if r["kind"] == "demand_transition_trace" and r["event"] == "mesh_revision_bumped":
                bumps[identity(r)].append(r)
                reasons[r["mesh_revision_bump_reason"]] += 1
            if r["kind"] == "visual_lifecycle_trace":
                lifecycle[identity(r)].append(r)
            if r["kind"] != "renderer_pixel_probe" or not r["renderer_pixel_opaque_surface_valid"]:
                continue
            epoch = r["frame_epoch"]
            verdict = current(r,frames[epoch])
            o = {k[22:]:v for k,v in r.items() if k.startswith("renderer_pixel_opaque_")}
            if verdict == "missing_capture":
                missed[(o["draw_ready"],o["ref_flags"],o["vertex_light_valid"],o["source_candidate_chunks"])] += 1
            elif verdict != "current_draw":
                key = (epoch,r["renderer_pixel_x"],r["renderer_pixel_y"])
                assert key not in pixels
                pixels[key] = o
    if grid["total"] is None:
        return dict(reasons=reasons,frequent_or_watched=group_bumps(bumps,watched),records=[],scope="Demand only. Grid FAIL")
    assert sum(missed.values()) == grid["total"].get("missing_capture",0)
    records = []
    for item in targets:
        epoch = item["epoch"]
        o = pixels.pop((epoch,*item["pixel"]))
        section = [o["chunk_"+a] for a in "xyz"]
        assert item["section"] == section and item["bound"] == o["bound_field"]
        assert frames[epoch]["frame"] == item["frame"]
        owner = (*section,o["world_epoch"],o["incarnation"])
        events = bumps[owner]
        later = [e for e in events if e["frame_epoch"] > epoch]
        records.append(dict(section=section, epoch=epoch, world=owner[3], incarnation=owner[4],
            draw_revision=o["published_geom_rev"], mesh_revision=o["mesh_revision"],
            demand={k:v for k,v in o.items() if k.startswith(("demand_", "mesh_dirty_", "mesh_work_", "relight_owner"))},
            observed_bumps=len(events), later_bumps=len(later),
            later_published=sorted({e["published_geom_rev"] for e in later}),
            retained_stages=Counter(e["stage"] for e in lifecycle[owner]),
            reasons=Counter(e["mesh_revision_bump_reason"] for e in events)))
    assert not pixels
    groups = group_bumps(bumps,watched)
    return dict(records=records,reasons=reasons,frequent_or_watched=sorted(groups,key=lambda g:-g["n"]),
                missing=[dict(draw_ready=a,refs=b,vertex_valid=c,candidates=d,n=n)
                         for (a,b,c,d),n in sorted(missed.items())])


def group_bumps(bumps,watched):
    groups = []
    for owner, events in bumps.items():
        if not events or (len(events)<20 and owner[:3] not in watched):
            continue
        events.sort(key=lambda e:(e["frame_epoch"],e["mesh_revision_after"]))
        edits = [e for e in events if e["mesh_revision_bump_reason"] == "invalidate_edit_neighborhood"]
        per_epoch = Counter(e["frame_epoch"] for e in edits)
        groups.append(dict(edit_bumps=len(edits),edit_epochs=len(per_epoch),
            additional_in_epoch=len(edits)-len(per_epoch),max_per_epoch=max(per_epoch.values(),default=0),
            edit_with_dirty=sum(bool(e["mesh_dirty_queue_kind"]) for e in edits),
            edit_inflight=sum(bool(e["async_builder_inflight"] or e["gpu_extract_inflight"]
                                   or e["pending_gpu_apply"]) for e in edits),
            owner=owner, n=len(events), first=events[0]["frame_epoch"],
            last=events[-1]["frame_epoch"], epochs=len({e["frame_epoch"] for e in events}),
            first_before=events[0]["mesh_revision_before"], last_after=events[-1]["mesh_revision_after"],
            published=sorted({e["published_geom_rev"] for e in events}),
            reasons=Counter(e["mesh_revision_bump_reason"] for e in events),
            queues=Counter(e["mesh_dirty_queue_kind"] for e in events),
            scheduled=sum(e["mesh_scheduled_this_frame"] for e in events)))
    return sorted(groups,key=lambda g:-g["n"])


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_DEMAND_2026_12_13.json")
    matrix = read(verified(spec["matrix"]))
    baseline = read(verified(spec["baseline"]))
    old_path = verified(spec["grid"])
    old = read(old_path)
    root = Path(spec["artifacts"])
    result = dict(prior=seam(spec), scope="Sparse transition observations only. No final convergence or visual acceptance.")
    watched = {tuple(x["section"]) for k in ("stock","cpu") for x in old[k]["differences"]}
    for key in ("stock","cpu"):
        history = evidence(old_path.parent/key,old[key],watched)
        grid = inspect_grid(spec,matrix,key,baseline)
        live = evidence(root/key,grid,watched)
        print(key,grid["total"],live["reasons"],len(live["records"]))
        result[key] = dict(history=history,grid=grid,live=live)
    (root/"demand-join.json").write_text(json.dumps(result, indent=2))
