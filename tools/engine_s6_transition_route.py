"""Validate authored W261 inputs only, without claiming native observations."""
import copy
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


def main():
    route = load("S6_V01_TRANSITION_ROUTE_2026_12_16.json")
    rows = [r for r in load("S6_COMPLETE_MATRIX_CANDIDATE_2026_12_11.json")["rows"]
            if r["id"].endswith("-" + SCENE)]
    entries = load("S6_V01_OPTICS_INPUTS_2026_12_16.json")["entries"]
    validate(route, rows, entries)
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
