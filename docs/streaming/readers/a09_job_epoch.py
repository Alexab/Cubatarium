"""Correlate retained mesh owners and keep the original moving gate unchanged."""
from collections import Counter, defaultdict
from itertools import groupby
from a09_miss_hold import D, Path, check, json, read, ref

IDENTITY = ("world_epoch", "incarnation", "job_id", "cx", "cy", "cz")
TERMINAL = {"published", "cancelled", "retired"}


def identity(row):
    return tuple(row[k] for k in IDENTITY)


def matches(start, end):
    return (all(identity(start)[:3]) and identity(start) == identity(end)
            and end["stage"] in TERMINAL and end["frame_epoch"] >= start["frame_epoch"]
            and end["elapsed_ms"] >= start["elapsed_ms"])


def inspect(folder):
    perf, = (folder / "logs").glob("perf*.jsonl")
    jobs = defaultdict(list)
    periods, samples = [], {}
    with perf.open("rb") as stream:
        for line in stream:
            if line.startswith(b'{"kind":"miss_frame"'):
                row = json.loads(line)
                samples[row["frame_epoch"]] = row
            elif line.startswith(b'{"kind":"period"'):
                row = json.loads(line)
                periods.append({k: row[k] for k in ("frame_epoch", "focus_missing_mesh",
                    "miss_cx", "miss_cy", "miss_cz", "focus_cx", "focus_cz")})
            elif line.startswith((b'{"kind":"job_trace"', b'{"kind":"visual_lifecycle_trace"')):
                row = json.loads(line)
                if row["stage"] in TERMINAL or row["stage"] == "awaiting_light":
                    jobs[identity(row)].append(row)
    counts, gaps, controls = Counter(), [], 0
    for key, records in jobs.items():
        starts = [r for r in records if r["stage"] == "awaiting_light"]
        if not starts:
            continue
        start = min(starts, key=lambda x:x["frame_epoch"])
        ends = {(r["stage"], r["terminal_reason"]) for r in records if matches(start, r)}
        if len(ends) != 1:
            gaps.append(dict(identity=key, stages=sorted(ends)))
            continue
        stage, reason = next(iter(ends))
        counts[stage + "/" + reason] += 1
        terminal = next(r for r in records if matches(start, r))
        for field in IDENTITY:
            assert not matches(start, dict(terminal, **{field: terminal[field] + 1}))
        assert not matches(start, dict(terminal, frame_epoch=start["frame_epoch"] - 1))
        controls += 7
    steady = periods[2:] if len(periods) > 2 else periods
    runs = [list(group) for flag, group in groupby(steady, key=lambda x:x["focus_missing_mesh"] > 0) if flag]
    longest = max(runs, key=len, default=[])
    seconds = 2 * len(longest)
    gates = read(folder / "legacy-gates.json")
    assert gates["metrics"]["miss_stuck_max_run_sec"] == seconds
    assert gates["gates"]["miss_stuck_max_run_sec_le_4"] == (seconds <= 4)
    coords = {(x["miss_cx"], x["miss_cy"], x["miss_cz"]) for x in longest}
    diagnostics = []
    for period in longest:
        frame = samples[period["frame_epoch"]]
        assert all(frame[k] == period[k] for k in ("miss_cx","miss_cy","miss_cz","focus_missing_mesh"))
        distance = max(abs(period["focus_c" + axis] - frame["miss_c" + axis]) for axis in "xz")
        diagnostics.append(dict(frame, distance=distance))
    return dict(exact_samples=diagnostics, perf=ref(perf), outcomes=dict(counts), missing=gaps, controls=controls,
                observed=sum(counts.values()) + len(gaps), periods=len(periods),
                longest_seconds=seconds, distinct_coordinates=len(coords), longest=longest)


def main():
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D / "S4_02_A09_JOB_EPOCH_2026_12_13.json")
    root = Path(spec["artifacts"])
    old = Path(read(D / "S4_02_A09_LIGHT_RETRY_2026_12_13.json")["artifacts"])
    result = {}
    for key in ("stock", "cpu"):
        prior = inspect(old / key)
        current = inspect(root / key)
        route = check(spec, key)
        result[key] = dict(prior=prior, current=current, route=route)
        print(key, len(prior["missing"]), current["observed"], current["outcomes"],
              len(current["missing"]), current["longest_seconds"], current["distinct_coordinates"],
              route["controls"], route["clean"], route["negative"])
    (root / "join.json").write_text(json.dumps(result, indent=2)+"\n", encoding="utf-8")
    if not all(x["current"]["observed"] and not x["current"]["missing"] and
               x["route"]["controls"] for x in result.values()):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
