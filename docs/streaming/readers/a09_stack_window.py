from copy import deepcopy
from a09_a10_checkpoint import PHASES, read, require
from pathlib import Path


def check(row):
    require(row["stable"] is True and row["status"] == "PASS", "cohort")
    owners = row["owners"]
    require(set(owners) == {"main", "job_pool", "audio", "frame_capture", "frame_watchdog",
                            "fluid_summary", "sky_field", "profiler", "profiler_timer"}, "roles")
    require(owners["main"]["active"] == 1, "main")
    active = reserved = committed = guard = 0
    for v in owners.values():
        require(all(type(i) is int and i >= 0 for i in v.values()), "values")
        require(v["active"] == v["sampled"] == v["entered"] - v["retired"], "balance")
        require(v["guard_bytes"] <= v["committed_bytes"] <= v["reserved_bytes"] and
                bool(v["active"]) == bool(v["committed_bytes"]) == bool(v["reserved_bytes"]), "dimensions")
        active += v["active"]
        reserved += v["reserved_bytes"]
        committed += v["committed_bytes"]
        guard += v["guard_bytes"]
    require(active == row["registered"], "coverage")
    require(sum(v["entered"] + v["retired"] for v in owners.values()) == row["registry_revision"], "revision")
    t = row["linked_template"]
    width = t["initialized_bytes"] + t["zero_fill_bytes"]
    require(t["supported"] and width and active * width == t["payload_within_loader_bytes"], "template")
    return dict(active=active, reserved=reserved, committed_within_reserved=committed,
                guard_within_committed=guard, template_within_loader=active * width,
                by_role={k: v["active"] for k, v in owners.items() if v["active"]})


def run(folder):
    desktop = read(folder / "desktop-normal-shutdown.json")
    smoke = read(folder / "smoke-verdict.json")
    route = read(folder / "route.json")
    require(route["build_provenance"]["status"] == desktop["status"] == "PASS", "release")
    require(all(smoke["components"][k]["status"] == "PASS" for k in
                ("runtime", "startup", "observation", "normal_shutdown", "build_provenance")), "smoke")
    require(route["fixture_world"] == read(folder / "flight_sim_report.json")["world"], "world")
    output = {}
    incomplete = {}
    pid = desktop[PHASES[0]]["checkpoint"]["process_id"]
    previous = 0
    for phase in PHASES:
        cp = desktop[phase]["checkpoint"]
        require(cp["process_id"] == pid and cp["status"] == "PASS" and
                cp["before"]["observed"] and cp["after"]["observed"], "process")
        row = cp["registered_stack_window"]
        require(row["registry_revision"] >= previous, "revision order")
        previous = row["registry_revision"]
        if row["status"] != "PASS":
            incomplete[phase] = row["status"]
            continue
        output[phase] = check(row)
        for reason in ("cohort", "dimensions", "revision", "template"):
            bad = deepcopy(row)
            if reason == "cohort":
                bad["stable"] = False
            elif reason == "dimensions":
                bad["owners"]["main"]["committed_bytes"] += bad["owners"]["main"]["reserved_bytes"]
            elif reason == "revision":
                bad["registry_revision"] += 1
            else:
                bad["linked_template"]["payload_within_loader_bytes"] += 1
            try:
                check(bad)
            except ValueError as exc:
                require(str(exc) == reason, reason)
            else:
                raise ValueError("missed " + reason)
    return dict(pid=pid, world=route["fixture_world"], phases=output, incomplete=incomplete,
                smoke=smoke["status"], controls_rejected=4 * len(output))


if __name__ == "__main__":
    import json
    import sys
    folder = Path(sys.argv[1])
    print(json.dumps(run(folder), indent=2))
