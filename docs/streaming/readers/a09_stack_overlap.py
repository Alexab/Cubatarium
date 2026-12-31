"""Validate engine-owned registrations and pool slots in a single desktop run."""
from copy import deepcopy
import json
from pathlib import Path
import sys

from a09_stack_window import PHASES, read, require, run as check_windows


def intervals(rows):
    previous = None
    changes = {}
    for phase in PHASES:
        row = rows[phase]
        pool = row["pool"]
        owners = row["owners"]
        require(pool["stable"] and pool["covered"] and pool["callers"] == 1 and
                pool["workers"] >= owners["job_pool"]["active"], "slots")
        peak = row["reservation_peak"]
        roles = peak["owners"]
        require(set(roles) == set(owners) and
                0 < peak["revision"] <= row["registry_revision"], "peak identity")
        require(sum(v["reserved_bytes"] for v in roles.values()) == peak["reserved_bytes"] and
                peak["reserved_bytes"] >= sum(v["reserved_bytes"] for v in owners.values()), "peak bytes")
        for role, value in roles.items():
            require(0 <= value["active"] <= owners[role]["entered"] and
                    (value["reserved_bytes"] > 0) == bool(value["active"]), "peak role")
        if previous:
            old = previous["reservation_peak"]
            require(pool["epoch"] >= previous["pool"]["epoch"] and
                    (pool["epoch"] != previous["pool"]["epoch"] or pool == previous["pool"]), "pool epoch")
            delta = {}
            for role, v in owners.items():
                before = previous["owners"][role]
                enters, exits, borrowed = (v[k] - before[k] for k in ("entered", "retired", "borrowed"))
                require(min(enters, exits, borrowed) >= 0 and
                        v["active"] == before["active"] + enters - exits, "retirement")
                if enters or exits or borrowed:
                    delta[role] = dict(entered=enters, retired=exits, borrowed=borrowed)
                if old != peak:
                    require(max(0, before["active"] - exits) <= roles[role]["active"] <=
                            before["active"] + enters, "peak lifetime")
            if old != peak:
                require(peak["reserved_bytes"] > old["reserved_bytes"] and
                        peak["revision"] > previous["registry_revision"], "peak transition")
            changes[phase] = delta
        previous = row
    require(not pool["workers"] and all(v["active"] == int(k == "main")
            for k, v in owners.items()), "final retirement")
    return changes


def run(folder):
    summary = check_windows(folder)
    require(not summary["incomplete"], "incomplete windows")
    report = read(folder / "desktop-normal-shutdown.json")
    rows = {k: report[k]["checkpoint"]["registered_stack_window"] for k in PHASES}
    changes = intervals(rows)
    before = rows["before_owner_release"]
    capture = before["owners"]["frame_capture"]
    require(capture["entered"] == capture["retired"] == 1 and not capture["active"], "capture")
    flight = read(folder / "flight_sim_report.json")
    cpu = flight["window_capture_cpu_storage"]
    require(cpu["before_shutdown"]["worker_handle_observed"] and
            not cpu["after_shutdown"]["worker_handle_observed"], "capture join")
    peak = before["reservation_peak"]
    require(peak["owners"]["frame_capture"]["active"] == 1, "capture overlap")
    require(before["owners"]["job_pool"]["active"] == before["pool"]["workers"] > 0,
            "pool utilization")
    require(rows["after_owner_release"]["pool"]["workers"] == 0, "pool shutdown")
    controls = []
    for reason in ("peak bytes", "slots", "retirement"):
        bad = deepcopy(rows)
        target = bad["before_owner_release"]
        if reason == "slots":
            target["pool"]["workers"] -= 1
        elif reason == "peak bytes":
            target["reservation_peak"]["owners"]["frame_capture"]["reserved_bytes"] += 1
        else:
            bad["after_owner_release"]["owners"]["job_pool"]["retired"] -= 1
        try:
            intervals(bad)
        except ValueError as exc:
            require(str(exc) == reason, reason)
            controls.append(reason)
        else:
            raise ValueError("missed " + reason)
    return dict(summary=summary, changes=changes, controls=controls,
                pool={k: v["pool"] for k, v in rows.items()}, reservation_peak=peak,
                scope="Peak registered reservation only. Pool slots sampled at checkpoints only. "
                      "No commit peak, provider storage or cross-run maximum inferred.")


if __name__ == "__main__":
    print(json.dumps(run(Path(sys.argv[1])), indent=2))
