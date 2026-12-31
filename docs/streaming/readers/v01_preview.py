"""Join the retained CPU section history and compare streaming pressure at fixed epochs."""
from statistics import median
from v01_demand import D, Path, read, verified, json, inspect_grid, evidence, seam, identity
from v01_edit import observed, digest


def pressure(q, profile, original=False):
    perf, = (q/"logs").glob("perf*.jsonl")
    assert digest(perf) == profile["grid"]["evidence"]["summary"]["perf"]
    periods, events, stages, decisions = [], [], [], []
    with perf.open() as stream:
        for r in map(json.loads,stream):
            if r["kind"] == "period" and 839 <= r["frame_epoch"] <= 1248:
                periods.append(r)
            if not original or r["kind"] not in ("demand_transition_trace","visual_lifecycle_trace","mesh_watched_schedule_trace"):
                continue
            if identity(r) != (-4,3,-1,4,749):
                continue
            if r["kind"] == "visual_lifecycle_trace":
                stages.append([r[x] for x in ("frame_epoch","stage","terminal_reason","source_geom_rev","published_geom_rev")])
            elif r["kind"] == "mesh_watched_schedule_trace":
                decisions.append(r["frame_epoch"])
            elif r["event"] == "mesh_revision_bumped" and r["frame_epoch"] > 839:
                events.append(r)
    assert periods
    out = dict(n=len(periods),heavy=sum(p["phase_abort_heavy"] for p in periods),
               zero_both=sum(p["mesh_schedule_final"] == p["mesh_drain_final"] == 0 for p in periods),
               remesh_active=sum(p["mesh_dirty_schedule_ok_remesh_n"] > 0 for p in periods),
               median_ms={k:median(p[k] for p in periods) for k in (
                   "prep_refresh_ring_resync_ms","stream_ms","mesh_emerge_prep_ms","world_streaming_phase_ms")})
    if original:
        assert len(events)==413 and all(r["published_geom_rev"]==1 for r in events)
        events.sort(key=lambda r:(r["frame_epoch"],r["mesh_revision_after"]))
        out.update(stages=stages, schedule_observations=decisions, later_bumps=len(events),
                   normal_remesh_queue=sum(r["mesh_dirty_queue_kind"]==3 for r in events),
                   last_epoch=events[-1]["frame_epoch"], last_queue_age=events[-1]["mesh_dirty_queue_age_frames"],
                   elapsed_ms=events[-1]["event_ms"]-events[0]["event_ms"])
    return out


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_PREVIEW_2026_12_13.json")
    matrix = read(verified(spec["matrix"]))
    baseline = read(verified(spec["baseline"]))
    previous = verified(spec["edit"])
    prior = read(previous)
    root = Path(spec["artifacts"])
    result = dict(prior=seam(spec),scope="Period summaries are sparse and workloads differ. No timing or visual acceptance.")
    for key in ("stock","cpu"):
        before = pressure(previous.parent/key,prior[key],key=="cpu")
        grid = inspect_grid(spec,matrix,key,baseline)
        assert grid["total"] is not None, grid["faults"]
        summary = grid["evidence"]["summary"]
        assert len(summary["inspection"]["views"]) == 24 and summary["components"]["controller_replay"] == "PASS"
        live = evidence(root/key,grid,{(-4,3,-1)})
        profile = dict(grid=grid,live=live)
        after = pressure(root/key,profile)
        result[key] = dict(**profile,before=before,after=after,edits=observed(root/key,profile))
        print(key,grid["total"],before["zero_both"],before["n"],after)
    (root/"preview-join.json").write_text(json.dumps(result, indent=2))
