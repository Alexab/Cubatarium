"""Verify A09 miss hold against exact Release samples, never averaged flags."""
import json
import hashlib
from pathlib import Path

D = Path(__file__).resolve().parents[1]


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def ref(path):
    with path.open("rb") as stream:
        return dict(path=str(path.resolve()), sha256=hashlib.file_digest(stream, "sha256").hexdigest())


def last_miss(perf, frames):
    last = next((r for r in reversed(frames) if r["focus_missing_mesh"]), None)
    if not last:
        return None
    coord = tuple(last["miss_c" + axis] for axis in "xyz")
    epoch = last["frame_epoch"]
    related = []
    with perf.open("rb") as stream:
        for line in stream:
            if not line.startswith((b'{"kind":"visual_lifecycle_trace"', b'{"kind":"demand_transition_trace"', b'{"kind":"job_trace"')):
                continue
            row = json.loads(line)
            if tuple(row.get("c" + axis) for axis in "xyz") != coord:
                continue
            related.append({k: row[k] for k in ("kind","frame_epoch","world_epoch","incarnation","attempt_id",
                "previous_attempt_id","job_id","stage","event","elapsed_ms") if k in row})
    window = [r for r in frames if epoch-9 <= r["frame_epoch"] <= epoch+2]
    positives = [r for r in window if r["near_focus_hole_probe_result"] == 1]
    hold = False
    if positives:
        start = positives[-1]["frame_epoch"]
        sequence = [r for r in window if r["frame_epoch"] >= start]
        hold = (len(sequence) >= 9 and all(r["frame_epoch"] == start+i and
                r["focus_missing_mesh"] == int(i < 8) and
                (i == 0 or r["near_focus_hole_probe_result"] != 1)
                for i,r in enumerate(sequence[:9])))
    return dict(coord=coord, final_epoch=epoch, consecutive_clear_after=sum(
        r["frame_epoch"] > epoch for r in frames), eight_refresh_transition=hold,
        window=window, related=sorted(related,key=lambda r:r["frame_epoch"]))


def check(spec, key):
    root = Path(spec["artifacts"])
    folder = root / key
    outcome = read(root / (key + ".outcome.json"))
    assert outcome["restored"] and outcome["command"] == spec[key]["command"]
    route = read(folder / "route.json")
    assert route["diagnostic_environment"]["CUBA_MISS_FRAME_TRACE"] == "1"
    assert route["source_world_sha256"] == read(D / "S4_02_A09_VISUAL_2026_12_13.json")["source_world_sha256"]
    assert route["exe_sha256"] == read(root / "release-provenance.json")["exe_sha256"]
    assert route["normal_shutdown"] and route["record_replay"] and "--strict-no-relocation" in route["command"]
    backend = "mesher=cpu_greedy store=cpu_staging cull=cpu_frustum" if key == "cpu" else "mesher=gpu_greedy store=mdi_vertex_pool cull=gpu_frustum"
    bound = set()
    for log in (folder / "logs").glob("*INFO*"):
        with log.open("rb") as stream:
            for line in stream:
                if b"[RenderBackend] Bound " in line:
                    bound.add(line.decode(errors="replace").strip().split("[RenderBackend] Bound ")[-1])
    assert bound == {backend}, bound
    actual = read(folder / "flight_sim_report.json")
    assert actual["strict_no_relocation"] and not actual["teleport_cruise"]
    assert actual["diagnostic_relocations_after_start"] == actual["rider_carry_assignments_after_start"] == 0
    smoke = read(folder / "smoke-verdict.json")
    status = {name: row["status"] for name, row in smoke["components"].items()}
    replay = read(folder / "controller-replay-evidence.json")
    assert replay == smoke["components"]["controller_replay"]
    if replay["status"] == "PASS":
        assert replay["transcript_sha256"] == ref(folder / "diagnostic_bot_replay.jsonl")["sha256"]
        assert replay["verifier_sha256"] == ref(root.parent / "Release/diagnostic_flight_replay.exe")["sha256"]
    legacy = read(folder / "legacy-gates.json")
    failed = {g: [n for n, ok in legacy[g].items() if ok is False] for g in ("gates", "gates_stop")}
    perf, = (folder / "logs").glob("perf*.jsonl")
    frames, periods = [], []
    with perf.open("rb") as stream:
        for line in stream:
            if line.startswith(b'{"kind":"miss_frame"'):
                frames.append(json.loads(line))
            if line.startswith(b'{"kind":"period"'):
                periods.append(json.loads(line)["frame_epoch"])
    assert len(periods) >= 5 and len(set(periods[-5:])) == 5
    tail = [row for row in frames if row["frame_epoch"] >= periods[-5]]
    assert len(tail) == len(set(row["frame_epoch"] for row in tail))
    selected = [row for row in tail if row["frame_epoch"] in periods[-5:]]
    assert [row["frame_epoch"] for row in selected] == periods[-5:]
    required = "runtime startup route inspection controller_replay build_provenance route_path normal_shutdown".split()
    controls = all(status[k] == "PASS" for k in required) and not legacy["hang_killed"] and legacy["process_rc"] == 0
    clean = all(not row["focus_missing_mesh"] and not row["visual_holes"] for row in tail)
    probes = [row for row in tail if row["near_focus_hole_probe_ran"]]
    negative = bool(probes) and all(row["near_focus_hole_probe_result"] == 0 for row in probes)
    return dict(last_miss=last_miss(perf,frames), backend=backend, frames=len(frames), tail_frames=len(tail), clean=clean,
                tail_probe_count=len(probes), negative=negative, selected=selected, controls=controls,
                aggregate=smoke["status"], components=status, replayed_ticks=replay.get("replayed_ticks"),
                legacy_failed=failed, legacy_pass=legacy["pass"], process_exit=legacy["process_rc"],
                metrics={k: v for k,v in legacy["metrics"].items() if k in (
                    "post_stop_mesh_missing_max", "post_stop_visible_black_max", "visual_holes_rate")},
                inputs=[ref(perf), ref(root / "release-provenance.json")] + [ref(folder / name) for name in (
                    "route.json", "smoke-verdict.json",
                    "legacy-gates.json", "controller-replay-evidence.json", "flight_sim_report.json")])


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D / "S4_02_A09_MISS_HOLD_2026_12_13.json")
    result = {key: check(spec, key) for key in ("stock", "cpu")}
    for key, row in result.items():
        print(key, {k: v for k,v in row.items() if k not in ("inputs", "selected", "components", "last_miss")})
    passed = all(row["clean"] and row["controls"] and row["negative"] for row in result.values())
    (Path(spec["artifacts"]) / "join.json").write_text(json.dumps(result, indent=2)+"\n", encoding="utf-8")
    if not passed:
        raise SystemExit(1)
