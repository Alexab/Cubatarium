#!/usr/bin/env python3
"""Compare matched G1 inspection frames, independently of the CTest verdict.

Requires Pillow, numpy and scikit-image. Without an explicit list of 24
minimum SSIM values the output is calibration evidence only (exit 2).
Scoring against thresholds requires both complete gate manifests and
config.stock.json. Partial exports can still be used for calibration.
"""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from engine_smoke_run import digest, inspection_evidence
from fixture_worlds import DEFAULT_MANIFEST, load_manifest

# Two independent arrivals (DiagnosticFlightController::kArrive), plus
# readback error on each side (engine_smoke_run.capture_receipt_matches).
# These are bounds on matching views, independent of the SSIM thresholds.
MAX_POSITION_DELTA = 2 * (0.65 + 0.05)
MAX_ANGLE_DELTA = 2 * 2.0


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def run_identity(folder, *, scoring):
    route = read(folder / "route.json")
    bot = folder / "bot-route.json"
    if route["bot_route_sha256"] != digest(bot) or read(bot).get("purpose") != "round_trip":
        raise ValueError(f"{folder}: route mismatch")
    identity = {name: route[name] for name in ("world_source", "source_world_sha256",
                                              "bot_route_sha256", "stock_config_sha256")}
    if not any(record["world"] == identity["world_source"] and
               record.get("block_fingerprint") and
               record["world_fingerprint"] == identity["source_world_sha256"]
               for record in load_manifest(DEFAULT_MANIFEST)):
        raise ValueError(f"{folder}: unpinned gate world")
    stock = folder / "config.stock.json"
    if (not re.fullmatch(r"[a-f0-9]{64}", identity["stock_config_sha256"]) or
            ((scoring or stock.exists()) and digest(stock) != identity["stock_config_sha256"])):
        raise ValueError(f"{folder}: stock configuration mismatch")
    report = read(folder / "flight_sim_report.json")
    run = report["world"]
    command = route["command"]
    if (not re.fullmatch(r"EngineSmoke_[a-f0-9]{32}", run) or
            "--world" not in command or command[command.index("--world") + 1] != run or
            route.get("fixture_world", run) != run):
        raise ValueError(f"{folder}: flight report does not match the run")
    if scoring and (route.get("schema") != "engine-smoke-route.v1" or
                    route.get("gate_flight") is not True or route.get("fixture_world") != run or
                    route.get("config_sha256") != identity["stock_config_sha256"] or
                    route.get("prepared_world_sha256") != identity["source_world_sha256"]):
        raise ValueError(f"{folder}: expected an unmodified gate world and stock config")
    receipt = inspection_evidence(folder, report)
    if (receipt.get("requested") != 24 or receipt["verified"] != 24 or
            report["diagnostic_bot"].get("inspection_capture_queued_n") != 24 or
            receipt.get("join_strength") != "request_readback_frame_pose_png"):
        raise ValueError(f"{folder}: expected 24 verified frames, got {receipt}")
    return identity, run, tuple(report["resolution"])


def thresholds(values):
    if (not isinstance(values, list) or len(values) != 24 or
            not all(type(v) in (float, int) and 0 < v <= 1 for v in values)):
        raise ValueError("provide 24 minimum SSIM values in (0, 1] in capture ID order")
    return values


def image_ssim(paths):
    import numpy as np
    from PIL import Image
    from skimage.metrics import structural_similarity

    images = []
    for path in paths:
        with Image.open(path) as image:
            images.append(np.asarray(image.convert("RGB")))
    return float(structural_similarity(*images, channel_axis=2, data_range=255))


def compare(reference, candidate, limits=None):
    if limits is not None:
        limits = thresholds(limits)
    if reference.samefile(candidate):
        raise ValueError("the reference and candidate must be different runs")
    identity, ref_id, viewport = run_identity(reference, scoring=limits is not None)
    other, candidate_id, other_viewport = run_identity(candidate, scoring=limits is not None)
    if ref_id == candidate_id:
        raise ValueError("both reports identify the same run")
    if other != identity:
        raise ValueError("world, route or stock configuration differs")
    if viewport != other_viewport:
        raise ValueError(f"different viewport sizes: {viewport} and {other_viewport}")
    rows = []
    for index in range(24):
        paths = [root / "captures" / f"inspection_{index:04}.png" for root in (reference, candidate)]
        a, b = [read(path.with_suffix(".png.json")) for path in paths]
        if any((row["width"], row["height"]) != viewport for row in (a, b)):
            raise ValueError(f"capture {index}: different viewport sizes")
        pos = math.dist(a["position"], b["position"])
        angle = max(abs(math.remainder(a[key] - b[key], 360)) for key in ("yaw", "pitch"))
        if pos > MAX_POSITION_DELTA or angle > MAX_ANGLE_DELTA:
            raise ValueError(f"capture {index}: camera differs by {pos:g} blocks, {angle:g} degrees")
        score = image_ssim(paths)
        if not -1 <= score <= 1:
            raise ValueError(f"capture {index}: invalid SSIM")
        rows.append({"capture_id": index, "ssim": score, "position_delta_blocks": pos,
                     "angle_delta_deg": angle, "minimum": None if limits is None else limits[index]})
    status = "UNTESTED"
    if limits is not None:
        status = "PASS" if all(row["ssim"] >= row["minimum"] for row in rows) else "FAIL"
    return {"scope": "inspection image similarity only", "status": status, "identity": identity,
            "max_position_delta_blocks": MAX_POSITION_DELTA, "max_angle_delta_deg": MAX_ANGLE_DELTA,
            "reference_run": ref_id, "candidate_run": candidate_id,
            "reference": str(reference), "candidate": str(candidate), "views": rows}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--thresholds", type=Path, help="reviewed JSON array of 24 minimum SSIM values")
    args = parser.parse_args()
    try:
        limits = thresholds(read(args.thresholds)) if args.thresholds else None
        result = compare(args.reference, args.candidate, limits)
    except (ValueError, KeyError, TypeError, IndexError, AttributeError, OSError, ImportError) as error:
        print(f"comparison unavailable: {error}", file=sys.stderr)
        return 2
    print(json.dumps(result, indent=2))
    return {"PASS": 0, "FAIL": 1, "UNTESTED": 2}[result["status"]]


if __name__ == "__main__":
    raise SystemExit(main())
