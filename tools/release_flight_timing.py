"""Measure real frame intervals on an isolated read-only release flight."""
import csv
import hashlib
import json
import math
from pathlib import Path
import statistics
import sys


def require(cond, reason):
    if not cond:
        raise ValueError(reason)


def mesh_radius_summary(rows):
    """Split the repair witness from the cached census inside RD and on its rim."""
    bands = ("rd", "rd_plus_one")
    witnesses = [f"focus_missing_mesh_{b}" for b in (*bands, "unknown")]
    valid = []
    refresh = ("census_calls", "census_full", "census_incremental", "census_hits")
    has_refresh = any(k in rows[0] for k in refresh)
    for row in rows:
        flags = [row.get(k) for k in witnesses]
        require(all(v in (0, 1) for v in flags) and sum(flags) <= 1
                and sum(flags) == row.get("missing"), "mesh repair witness")
        require(row.get("mesh_radius_census_valid") in (0, 1), "mesh census validity")
        if has_refresh:
            for key in refresh:
                n = row.get(key, -1)
                require(n >= 0 and n == int(n), "mesh census refresh count")
            require(row["census_calls"] == row["census_full"] + row["census_incremental"]
                    and row["census_hits"] <= row["census_incremental"], "mesh census totals")
        # A stale focus or a shorter startup scan cannot certify zero missing columns.
        if row["mesh_radius_census_valid"]:
            for band in bands:
                missing = row.get(f"focus_visual_missing_mesh_{band}_n", -1)
                unfinished = row.get(f"unfinished_visual_{band}_n", -1)
                require(0 <= missing <= unfinished and missing == int(missing)
                        and unfinished == int(unfinished), "mesh census column count")
            valid.append(row)
    result = dict(valid_frames=len(valid), invalid_frames=len(rows) - len(valid),
                  unknown_witness_frames=sum(r[witnesses[-1]] > 0 for r in rows))
    for band in bands:
        key = f"focus_visual_missing_mesh_{band}_n"
        positive = [r for r in valid if r[key] > 0]
        metrics = dict(witness_frames=sum(r[f"focus_missing_mesh_{band}"] > 0 for r in rows),
                       missing_frames=len(positive) if valid else None,
                       max_missing_columns=max((int(r[key]) for r in valid), default=None))
        # Incremental includes cache hits. Even a non-hit call need not
        # have revisited this particular column.
        if has_refresh and valid:
            refreshed = sum(r["census_calls"] > r["census_hits"] for r in positive)
            metrics.update(missing_with_refresh_frames=refreshed,
                           missing_without_refresh_frames=len(positive) - refreshed)
        result[band] = metrics
    return result


def summary(rows, limits):
    require(rows, "empty segment")
    walls = sorted(r["wall_ms"] for r in rows)
    require(all(math.isfinite(x) and x > 0 for x in walls), "invalid interval")
    p95 = walls[math.ceil(.95 * len(walls)) - 1]
    slow = sum(x > 100 for x in walls)
    data = dict(frames=len(walls), seconds=sum(walls) / 1000,
                fps=len(walls) * 1000 / sum(walls),
                median_ms=statistics.median(walls), p95_ms=p95, max_ms=walls[-1],
                over_100_ms=slow, stutter_review=(
                    p95 > limits["p95_ms"] or walls[-1] > limits["max_ms"]
                    or slow / len(walls) > limits["above_100ms_fraction"]),
                mean_ms={k: statistics.mean(r[k] for r in rows)
                         for k in rows[0] if k.endswith("_ms")})
    if "mesh_radius_census_valid" in rows[0]:
        data["mesh_radius"] = mesh_radius_summary(rows)
    return data


LIGHT_ORIGINS = tuple(f"light_{band}_{kind}" for band in ("near", "ring", "far")
                      for kind in ("geometry", "level"))


def check_light_origins(row):
    counts = [row.get(k + "_calls", -1) for k in LIGHT_ORIGINS]
    times = [row.get(k + "_ms", -1) for k in LIGHT_ORIGINS]
    require(all(v >= 0 and v == int(v) for v in counts)
            and sum(counts) + row["reused"] == row["columns"], "light column count")
    require(all(t >= 0 and (n or t == 0) for n, t in zip(counts, times))
            and sum(times) <= row["relight_ms"] + .00001, "light interval overlap")


def phases(rows, count):
    require(len(rows) == count - 1, "truncated frame series")
    groups = {"motion": [], "stop": [], "other": []}
    # Earlier flight series have no per-column clocks.
    origins = any(key.startswith("light_") for key in rows[0]) if rows else False
    for i, row in enumerate(rows, 2):
        require(row["frame"] == i and all(math.isfinite(x) for x in row.values()),
                "missing or invalid frame")
        require(row["wall_ms"] > 0 and (row["forward"], row["stopped"]) in
                ((1, 0), (0, 0), (0, 1)), "invalid input phase")
        if origins:
            check_light_origins(row)
        key = "motion" if row["forward"] else "stop" if row["stopped"] else "other"
        require(not groups["stop"] or key == "stop", "motion after stop")
        groups[key].append(row)
    return groups


def read(path):
    return json.loads(path.read_bytes())


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def measure(folder, profile, spec, exe):
    route = read(folder / "route.json")
    report = read(folder / "flight_sim_report.json")
    result = read(folder / "smoke-verdict.json")
    native = read(folder / "legacy-gates.json")
    env = route["diagnostic_environment"]
    play = profile == "play"
    require(route["flight_timing"] == profile and env["CUBA_FLIGHT_FRAME_TIMINGS"] == "1"
            and ("--no-metrics" if play else "--metrics") in route["command"]
            and bool(report.get("perf_jsonl")) != play, "timing profile")
    require((env.get("CUBA_VISUAL_BLACK_TRACE") == "1") != play and
            (env.get("CUBATARIUM_RELIGHT_AUDIT") == "1") != play, "trace mismatch")
    require(route["exe_sha256"] == exe and route["world_source"] == "World_261"
            and route["source_world_sha256"] == spec["world"]
            and route["config_sha256"] == spec["config"]["sha256"]
            and read(folder / "config.original.json")["render_distance_chunks"] == 4
            and not route["sprint"] and route["stop_seconds"] == 20
            and report["resolution"] == [1280, 720], "build/world/profile")
    require(report["exit_code"] == native["process_rc"] == 0 and not native["hang_killed"]
            and report["strict_no_relocation"] and not report["teleport_cruise"]
            and report["diagnostic_relocations_after_start"] == 0
            and report["rider_carry_assignments_after_start"] == 0
            and not report["collision_stop_triggered"]
            and report["diagnostic_bot"]["state"] == "complete"
            and report["diagnostic_bot"]["waypoints_visited"] == 2
            and report["chunks_traveled_cheb"] == 19, "incomplete route")
    require(result["inspection_evidence"]["verified"] == 24 and all(
        result["components"][k]["status"] == "PASS" for k in
        ("runtime", "route", "route_path", "inspection", "normal_shutdown", "build_provenance")),
        "missing route or shutdown evidence")
    with (folder / "flight-frames.csv").open(newline="", encoding="utf-8") as stream:
        groups = phases([{k: float(v) for k, v in row.items()} for row in csv.DictReader(stream)],
                        report["ingame_frames"])
    samples = {k: summary(v, spec["engineering_limits"]) for k, v in groups.items()}
    moving = groups["motion"]
    require(samples["stop"]["seconds"] >= 19.8 and moving[0]["x"] - moving[-1]["x"] >= 300,
            "short travel or stop")
    slowest = sorted(moving, key=lambda x: -x["wall_ms"])[:10]
    return dict(profile=profile, folder=str(folder), segments=samples,
                minimum_met=samples["motion"]["fps"] >= spec["user_minimum_fps"],
                components={k: v["status"] for k, v in result["components"].items()},
                smoke_status=result["status"], slowest_motion=slowest,
                artifacts={name: digest(folder / name) for name in (
                    "route.json", "flight-frames.csv", "flight_sim_report.json", "bot-route.json",
                    "smoke-verdict.json", "legacy-gates.json", "desktop-normal-shutdown.json",
                    "diagnostic_bot.jsonl", "runner.log")})


def main(root):
    spec = read(root / "timing-contract.json")
    exe = digest(root / "Cubatarium.exe")
    require(read(root / "release-provenance.json")["exe_sha256"] == exe, "binary mismatch")
    runs = [measure(root / f"{label}{i}", label, spec, exe)
            for i, label in enumerate(spec["profiles"], 1)]
    require(len({x["artifacts"]["bot-route.json"] for x in runs}) == 1, "bot routes differ")
    for run in runs:
        print(run["profile"], run["segments"]["motion"])
    with (root / "timing-result.json").open("x", encoding="utf-8") as f:
        json.dump(dict(exe_sha256=exe, runs=runs), f, indent=2)


if __name__ == "__main__":
    main(Path(sys.argv[1]))
