"""Replay the scoped vertical route independently of horizontal travel gates."""
import copy
import json
from pathlib import Path
import sys

from engine_s6_transition_route import authored, check_rows


def check(route, report, rows):
    bot = report["diagnostic_bot"]
    if (route != authored() or report["diagnostic_relocations_after_start"] != 0
            or bot["enabled"] is not True or bot["state"] != "complete"
            or bot["waypoints_visited"] != 4):
        return {"status": "FAIL", "reason": "route_or_completion"}
    return check_rows(rows)


def main(root):
    route, report = (json.loads((root / name).read_text(encoding="utf-8"))
                     for name in ("bot-route.json", "flight_sim_report.json"))
    rows = [json.loads(line) for line in
            (root / "diagnostic_bot.jsonl").read_text(encoding="utf-8").splitlines()]
    result = check(route, report, rows)
    if result["status"] != "PASS":
        raise ValueError(result)
    rejected = []
    for fault in ("relative", "down", "time", "material", "surface", "interval",
                  "assignment", "capture", "phase", "bot", "relocation", "bounds"):
        r, f, data = copy.deepcopy((route, report, rows))
        wet = next(row for row in data if row["capture_request"])
        if fault == "relative":
            r["relative"] = True
        elif fault == "down":
            for row in data:
                row["down"] = 0
        elif fault == "time":
            wet["time"] = -2
        elif fault == "material":
            wet["eye_fluid_id"] += 1
        elif fault == "surface":
            wet["eye_surface_y"] += 1
        elif fault == "interval":
            wet["eye_column_valid"] = False
        elif fault == "assignment":
            wet["external_position_assignments"] += 1
        elif fault == "capture":
            wet["capture_request"] = 0
        elif fault == "phase":
            wet["eye_in_fluid"] = False
        elif fault == "bot":
            f["diagnostic_bot"]["state"] = "failed"
        elif fault == "relocation":
            f["diagnostic_relocations_after_start"] = 1
        else:
            wet["position"][2] = 90
        verdict = check(r, f, data)
        if verdict["status"] != "FAIL":
            raise ValueError(fault)
        rejected.append([fault, verdict["reason"]])
    print(json.dumps(dict(observed=result, rejected=rejected)))


if __name__ == "__main__":
    main(Path(sys.argv[1]))
