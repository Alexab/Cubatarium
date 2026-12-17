"""Validate authored W261 inputs and live eye observations separately."""
import copy
import math
import json
from pathlib import Path

DOCS = Path(__file__).resolve().parents[1] / "docs" / "streaming"
SCENE = "air-water-surface-transition"


def load(name):
    return json.loads((DOCS / name).read_text(encoding="utf-8"))


def validate(route, rows, entries):
    points = [dict(position=[22, y, 51], inspect=True, inspection_targets=[[14, -47.5, 51]])
              for y in (-53, -42, -53, -42)]
    expected = dict(schema="diagnostic-flight-route.v1", relative=False,
                    movement_mode="fly", record_replay=False, waypoints=points)
    if json.dumps(route, sort_keys=True) != json.dumps(expected, sort_keys=True):
        raise ValueError("absolute read-only crossing")
    profiles = {"desktop-gpu-full-mdi", "desktop-cpu-full-direct", "gles-full"}
    if len(rows) != 3 or {r["backend_profile"] for r in rows} != profiles:
        raise ValueError("profile coverage")
    for row in rows:
        binding = entries[row["id"]]
        if (row["id"] != f"optics-{row['backend_profile']}-{SCENE}"
                or row["backend_profile"] != binding["backend"]
                or row["save_profile"] != "W261" or row["seed"] != 3940561794
                or row["functional_timeout_seconds"] != 600
                or row["route"]["natural_movement_only"] is not True
                or row["route"]["case"] != SCENE or binding["scene"] != SCENE
                or row["phases"] != ["observer-ON", "observer-OFF"]
                or row["phases"] != binding["phases"]
                or row["expected_components"] != binding["gates"]):
            raise ValueError("matrix binding")


def authored():
    route = load("S6_V01_TRANSITION_ROUTE_2026_12_16.json")
    rows = [r for r in load("S6_COMPLETE_MATRIX_CANDIDATE_2026_12_11.json")["rows"]
            if r["id"].endswith("-" + SCENE)]
    entries = load("S6_V01_OPTICS_INPUTS_2026_12_16.json")["entries"]
    validate(route, rows, entries)
    return route


def observe(trace):
    if not trace.is_file():
        return {"status": "UNTESTED", "reason": "missing_transition_trace"}
    return check_rows((json.loads(line) for line in trace.read_text(encoding="utf-8").splitlines()))


def check_rows(rows):
    points = authored()["waypoints"]
    previous = -1
    inputs = set()
    last = {}
    phases, captures = [], []
    initial = None
    directions = set()
    try:
        for row in rows:
            if not math.isfinite(row["time"]) or row["time"] < previous:
                raise ValueError("time")
            previous = row["time"]
            last = row
            x, y, z = row["position"]
            if initial is None:
                initial = row["external_position_assignments"]
                if math.dist((x, y, z), (22, -58.88, 51)) > 2:
                    raise ValueError("start")
            if (row["schema"] != "diagnostic-bot-trace.v1" or
                    row["external_position_assignments"] != initial or
                    row["rider_carry_position_assignments"] or row["mount_support_id"] or
                    not (20 <= x <= 24 and 49 <= z <= 53 and -60.5 < y < -16.5)):
                raise ValueError("movement")
            for key in ("up", "down"):
                if row[key]:
                    directions.add(key)
                    inputs.add((row["waypoints_visited"], key))
            wet = y < -47.5
            if row["eye_in_fluid"] is not wet or (wet and not row["eye_column_valid"]):
                raise ValueError("eye")
            if type(row["eye_column_valid"]) is not bool:
                raise ValueError("invalid_interval")
            if row["eye_column_valid"] and (
                    not row["water_block_id"] or row["eye_fluid_id"] != row["water_block_id"]
                    or row["eye_surface_y"] != -47.5 or row["eye_surface_block_y"] != -48
                    or row["eye_bottom_block_y"] != -60):
                raise ValueError("water_column")
            if not phases or phases[-1]["wet"] != wet:
                phases.append(dict(wet=wet, time=row["time"], y=y))
            if row["capture_request"]:
                i = len(captures) // 13
                if (i >= 4 or row["waypoints_visited"] != i or
                        row["capture_id"] != len(captures) or not row["flying"] or
                        row["state"] != "inspect" or math.dist((x, y, z), points[i]["position"]) > .7 or wet != (i % 2 == 0)):
                    raise ValueError("capture")
                captures.append(row["capture_id"])
    except (ValueError, KeyError, TypeError, IndexError) as exc:
        return dict(status="FAIL", reason=str(exc), phases=phases, captures=len(captures))
    complete = ([p["wet"] for p in phases] == [True, False, True, False]
                and len(captures) == 52 and last.get("state") == "complete"
                and last.get("waypoints_visited") == 4
                and {(0, "up"), (1, "up"), (2, "down"), (3, "up")} <= inputs)
    return dict(status="PASS" if complete else "FAIL", reason="transition_observations",
                phases=phases, captures=len(captures), directions=sorted(directions))


def main():
    route = authored()
    rows = [r for r in load("S6_COMPLETE_MATRIX_CANDIDATE_2026_12_11.json")["rows"]
            if r["id"].endswith("-" + SCENE)]
    entries = load("S6_V01_OPTICS_INPUTS_2026_12_16.json")["entries"]
    rejected = []
    for fault in ("no_descent", "relative", "phase", "profile", "deadline", "outside"):
        bad, cases = copy.deepcopy((route, rows))
        if fault == "no_descent":
            bad["waypoints"][2]["position"][1] = -42
        elif fault == "relative":
            bad["relative"] = True
        elif fault == "phase":
            cases[0]["phases"].pop()
        elif fault == "profile":
            cases[-1]["backend_profile"] = "desktop-cpu-full-direct"
        elif fault == "deadline":
            cases[1]["functional_timeout_seconds"] += 1
        else:
            bad["waypoints"][0]["position"][2] = 90
        try:
            validate(bad, cases, entries)
        except ValueError:
            rejected.append(fault)
        else:
            raise RuntimeError(fault)
    print(json.dumps(dict(rejected=rejected, bindings=[
        [row["id"], phase] for row in rows for phase in row["phases"]])))


if __name__ == "__main__":
    main()
