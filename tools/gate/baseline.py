#!/usr/bin/env python3
"""Record and check the picture and frame time baseline of a gate world.

record: three or more accepted gate flights of one build on one GPU give 24
minimum SSIM values, 24 brightness limits and frame time limits. The file starts unapproved.
check: compare new flights with the reference flight kept on that machine. The
pictures of every flight must pass. Frame times are judged by the median of the
given flights, and only three of them can fail: one slow flight is no proof.
Exit 0 PASS, 1 FAIL, 2 UNTESTED (unapproved, other GPU, slow but fewer than
three flights, or missing evidence).
"""
from __future__ import annotations

import argparse
import csv
import hashlib
from itertools import combinations
import json
import math
import re
from pathlib import Path
import statistics
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import compare_views as views

SCHEMA = "cubatarium.gate_baseline.v1"
PHASES = ("travel", "hold")
# A view may differ by twice the spread seen between equal builds, and never
# less than this, so that one lucky set of flights does not pin rounding noise.
MIN_VIEW_SLACK = 0.005
# SSIM averages the whole view, so a 40 pixel black hole costs only 0.002. The
# strongest brightness change of any tile finds it: at least 54 levels of 255
# against at most 31 between equal builds, from distant fog and near leaves.
TILE_PIXELS = 20
MIN_TILE_LIMIT, MAX_TILE_LIMIT = 25, 45
# The median of three equal flights stays within a few percent, a single one
# has been up to a third slower.
FRAME_TIME_SLACK = 1.25
SLOW_FRAME_SLACK = 1.0
UNSTABLE_SPREAD = 1.5
TIMED_FLIGHTS = 3


def frame_times(run):
    """Mean and 95th percentile in ms, and the share of frames over 50 ms."""
    samples = {phase: [] for phase in PHASES}
    count = 0
    with (run / "flight-frames.csv").open(newline="", encoding="utf-8-sig") as source:
        for row in csv.DictReader(source):
            count += 1
            if row["stopped"] not in ("0", "1") or row["forward"] not in ("0", "1"):
                raise ValueError(f"{run}: invalid flight flags")
            wall = float(row["wall_ms"])
            if not math.isfinite(wall) or wall < 0:
                raise ValueError(f"{run}: invalid frame time")
            if row["stopped"] == "1":
                samples["hold"].append(wall)
            elif row["forward"] == "1":
                samples["travel"].append(wall)
    counters = views.read(run / "smoke-verdict.json")["components"]["gate_counters"]
    if count != counters.get("frames"):
        raise ValueError(f"{run}: inconsistent flight frame count")
    result = {}
    for phase, walls in samples.items():
        if len(walls) < 200:
            raise ValueError(f"{run}: only {len(walls)} {phase} frames")
        walls.sort()
        result[phase] = {"mean_ms": sum(walls) / len(walls), "p95_ms": walls[int(len(walls) * .95)],
                         "over_50ms_percent": 100 * sum(w > 50 for w in walls) / len(walls)}
    return result


def graphics(run):
    metrics = views.read(run / "legacy-gates.json")["metrics"]
    return {"renderer": metrics["gl_renderer"], "driver": metrics["gl_version"]}


# Only the image and performance verdicts are supplied by this comparison.
# Older recordings may lack a Release build record but always identify the EXE.
OPEN_PARTS = {"visual", "performance", "build_provenance"}
REQUIRED = OPEN_PARTS | {"runtime", "startup", "route", "route_path", "inspection",
                         "gate_counters", "normal_shutdown"}


def accepted(run):
    verdict = views.read(run / "smoke-verdict.json")
    parts = verdict["components"]
    declared = set(verdict.get("required_components", []))
    missing = (REQUIRED - declared) | ((REQUIRED | declared) - parts.keys())
    bad = {name: part.get("status") for name, part in parts.items()
           if part.get("status") != "PASS" and
           not (name in OPEN_PARTS and part.get("status") == "UNTESTED")}
    if (missing or bad or verdict.get("schema") != "engine-smoke-verdict.v1" or
            verdict.get("status") not in {"PASS", "UNTESTED"} or verdict.get("malformed_trace_rows") != 0):
        raise ValueError(f"{run}: flight is not accepted: {bad or sorted(missing) or 'invalid verdict'}")
    inspection = parts["inspection"]
    if any(inspection.get(key) != 24 for key in ("requested", "queued", "verified")):
        raise ValueError(f"{run}: incomplete inspection")
    gate = parts["gate_counters"]
    hold = gate.get("hold_seconds")
    if (type(hold) not in (int, float) or not math.isfinite(hold) or hold < 19.999 or
            type(gate.get("periods")) is not int or gate["periods"] <= 0 or
            type(gate.get("frames")) is not int or gate["frames"] <= 0 or
            any(gate.get(k) != 0 for k in ("visual_holes_enter", "frames_with_holes", "visual_faults", "invalid")) or
            any(gate.get("maxima", {}).get(k) != 0
                for k in ("visual_holes", "visible_black_fully_dark_stalled_n")) or
            any(gate.get("final_period", {}).get(k) != 0
                for k in ("focus_visual_pending_light_n", "pending_light_focus_n"))):
        raise ValueError(f"{run}: incomplete or inconsistent gate counters")
    route = views.read(run / "route.json")
    sha = route.get("exe_sha256")
    if not isinstance(sha, str) or not re.fullmatch(r"[a-f0-9]{64}", sha):
        raise ValueError(f"{run}: expected executable SHA-256")
    if parts["build_provenance"]["status"] == "PASS":
        provenance = route.get("build_provenance", {})
        if (provenance.get("status") != "PASS" or provenance.get("record", {}).get("exe_sha256") != sha or
                not provenance.get("record_sha256") or
                provenance["record_sha256"] != parts["build_provenance"].get("record_sha256")):
            raise ValueError(f"{run}: build record differs from flight")
    return sha


def same_build(runs):
    if not runs:
        raise ValueError("at least one candidate is required")
    if len({accepted(run) for run in runs}) != 1:
        raise ValueError("flights come from different builds")


def capture_digest(run):
    digest = hashlib.sha256()
    for index in range(24):
        digest.update(bytes.fromhex(views.digest(run / "captures" / f"inspection_{index:04}.png")))
    return digest.hexdigest()


def tile_change(reference, candidate, index):
    import numpy as np
    from PIL import Image

    images = []
    for run in (reference, candidate):
        with Image.open(run / "captures" / f"inspection_{index:04}.png") as image:
            images.append(np.asarray(image.convert("RGB"), dtype=np.float32).mean(axis=2))
    change = images[0] - images[1]
    size = TILE_PIXELS
    rows, columns = change.shape[0] // size, change.shape[1] // size
    tiles = change[:rows * size, :columns * size].reshape(rows, size, columns, size)
    return float(np.abs(tiles.mean(axis=(1, 3))).max())


def view_limit(scores):
    worst = min(scores)
    return round(max(0.0001, worst - max(MIN_VIEW_SLACK, 1 - worst)), 4)


def frame_limits(runs):
    limits = {}
    for phase in PHASES:
        limits[phase] = {}
        for name in ("mean_ms", "p95_ms", "over_50ms_percent"):
            values = [run[phase][name] for run in runs]
            limit = statistics.median(values) * FRAME_TIME_SLACK
            if name == "over_50ms_percent":
                limit = statistics.median(values) + SLOW_FRAME_SLACK
            elif max(values) > UNSTABLE_SPREAD * min(values):
                raise ValueError(f"unstable {phase} {name}: {[round(v, 2) for v in values]}; "
                                 "let the machine cool and repeat the flights")
            limits[phase][name] = round(limit, 2)
    return limits


def record(runs):
    if len(runs) < 3:
        raise ValueError("record at least three flights")
    same_build(runs)
    machine = graphics(runs[0])
    if any(graphics(run) != machine for run in runs):
        raise ValueError("flights come from different GPUs or drivers")
    scores = [[] for _ in range(24)]
    changes = [[] for _ in range(24)]
    for reference, candidate in combinations(runs, 2):
        result = views.compare(reference, candidate)
        for row in result["views"]:
            scores[row["capture_id"]].append(row["ssim"])
            changes[row["capture_id"]].append(tile_change(reference, candidate, row["capture_id"]))
    identity, _, viewport = views.run_identity(runs[0], scoring=True)
    times = [frame_times(run) for run in runs]
    return {"schema": SCHEMA, "approved": False, "world": identity["world_source"], "identity": identity,
            "graphics": machine, "viewport": list(viewport), "flights": len(runs),
            "reference_captures_sha256": capture_digest(runs[0]),
            "view_minima": [view_limit(row) for row in scores],
            "view_worst_observed": [round(min(row), 4) for row in scores],
            "tile_limits": [round(min(MAX_TILE_LIMIT, max(MIN_TILE_LIMIT, 2 * max(row))), 1) for row in changes],
            "tile_worst_observed": [round(max(row), 1) for row in changes],
            "frame_time_limits": frame_limits(times),
            "frame_time_observed": [{phase: {k: round(v, 2) for k, v in run[phase].items()}
                                     for phase in PHASES} for run in times]}


def check(baseline, reference, candidates):
    if baseline.get("schema") != SCHEMA:
        raise ValueError(f"not a {SCHEMA} file")
    if len(baseline["tile_limits"]) != 24:
        raise ValueError("expected 24 tile limits")
    if capture_digest(reference) != baseline["reference_captures_sha256"]:
        raise ValueError("the reference flight is not the one the baseline was recorded from")
    same_build(candidates)  # The approved reference can be a different build.
    low, seen = [], set()
    for candidate in candidates:
        if graphics(candidate)["renderer"] != baseline["graphics"]["renderer"]:
            raise ValueError("the baseline belongs to another GPU")
        pictures = views.compare(reference, candidate, baseline["view_minima"])
        if pictures["identity"] != baseline["identity"]:
            raise ValueError("world, route or stock configuration differs from the baseline")
        if pictures["candidate_run"] in seen:
            raise ValueError("the same flight was given twice")
        seen.add(pictures["candidate_run"])
        name = str(candidate)
        low += [{"flight": name, "view": row["capture_id"], "ssim": round(row["ssim"], 4),
                 "minimum": row["minimum"]}
                for row in pictures["views"] if row["ssim"] < row["minimum"]]
        for index, limit in enumerate(baseline["tile_limits"]):
            change = tile_change(reference, candidate, index)
            if not change <= limit:
                low.append({"flight": name, "view": index, "tile_change": round(change, 1), "limit": limit})
    times = [frame_times(candidate) for candidate in candidates]
    slow = []
    for phase in PHASES:
        for name, limit in baseline["frame_time_limits"][phase].items():
            value = statistics.median(run[phase][name] for run in times)
            if value > limit:
                slow.append({"phase": phase, "metric": name, "median": round(value, 2), "limit": limit})
    timing = "PASS" if not slow else "FAIL" if len(candidates) >= TIMED_FLIGHTS else "UNTESTED"
    status = "FAIL" if low or timing == "FAIL" else timing
    if baseline.get("approved") is not True:
        status = "UNTESTED"
    return {"status": status, "approved": baseline.get("approved") is True, "flights": len(candidates),
            "same_driver": all(graphics(run)["driver"] == baseline["graphics"]["driver"] for run in candidates),
            "pictures": "FAIL" if low else "PASS", "views_out_of_limits": low,
            "frame_times": timing, "frame_times_over_limit": slow}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    make = commands.add_parser("record")
    make.add_argument("output", type=Path, help="new baseline file, never overwritten")
    make.add_argument("runs", type=Path, nargs="+", help="accepted flights, the first is the reference")
    test = commands.add_parser("check")
    test.add_argument("baseline", type=Path)
    test.add_argument("reference", type=Path)
    test.add_argument("candidates", type=Path, nargs="+", help="new flights, three to judge frame times")
    args = parser.parse_args(argv)
    try:
        if args.command == "record":
            result = record(args.runs)
            with args.output.open("x", encoding="utf-8", newline="\n") as output:
                output.write(json.dumps(result, indent=2) + "\n")
            print(f"{args.output}: lowest view minimum {min(result['view_minima'])}, not approved yet")
            return 0
        result = check(views.read(args.baseline), args.reference, args.candidates)
    except (ValueError, KeyError, TypeError, IndexError, AttributeError, OSError, ImportError) as error:
        print(f"baseline unavailable: {error}", file=sys.stderr)
        return 2
    print(json.dumps(result, indent=2))
    return {"PASS": 0, "FAIL": 1, "UNTESTED": 2}[result["status"]]


if __name__ == "__main__":
    raise SystemExit(main())
