"""Reconcile selected Release events. Run on the original evidence host."""
import copy
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CONTRACT = ROOT / "S4_02_A09_VISUAL_EVENTS_2026_12_13.json"


def check(ok):
    if not ok:
        raise ValueError("visual evidence mismatch")


def verified(item):
    data = Path(item["path"]).read_bytes()
    check(hashlib.sha256(data).hexdigest() == item["sha256"])
    return data


def reconcile(reports, trial):
    icons, models, startup, atlas, gui, render, capture = reports
    check(trial["status"] == "PASS")
    old = icons["results"]["full_queue"]["callbacks"][0]
    icon = trial["inventory_icon_codec_owner"]["full_queue"]["callbacks"][0]
    check(icon["jobs"] == old["jobs"] == 256)
    for field in ("service_bytes", "pack_bytes", "codec_live", "published_bytes"):
        check(icon[field] == old[field])
    for event in (old, icon):
        check(event["ordinary_live"] == event["pixel_and_path_bytes"] + event["service_bytes"])

    loads = trial["visual_loader_construction"]["gltf_publication"]
    check(loads == models["results"] and len(loads) == 4 and startup["result"]["peak"] == 1)
    cases = atlas["result"]["cases"]
    check(len(cases) == 2 and {c["reject_transfer"] for c in cases} == {True, False})
    for c in cases:
        check(c["pass"] and c["restored"] and c["gl_retired"] and not c["after_destruction"])
        check(c["failed_window"] == c["retry_window"] == 44928)

    g = gui["result"]
    q = g["queued"]
    check(g["passed"] and g["cancelled"]["retired"] == 2 and g["closed"]["retired"] == 27)
    for field in ("buffers", "buffer_bytes", "images", "image_bytes"):
        check(q[field] == g["aliases"][field] == g["application"][field] + g["pack"][field])
    check(g["aliases"]["references"] - q["references"] == 27)

    r = render["result"]
    w = trial["compute_gpu_storage"]["draw_overlap"]
    check(w == r["window"] and w["retained"] == r["geometry"] + r["effects"] + r["compute"])
    check(w["at_dispatch"] == w["retained"] + r["transport"])
    check(w["after_draw_release"] == r["compute"])
    f = trial["flight_capture_cpu_storage"]
    s = f["pending"]["current"]
    check(s == capture["runs"][0]["pending"] and f["verified_receipts"] == 8)
    check(s["frame_pixel_bytes"] == 8 * f["frame_pixel_bytes"] and f["pack_bytes"] == 3 * f["frame_pixel_bytes"])
    check(s["codec_pending_request_bytes"] > 0 and not f["after_shutdown"]["current"]["tracked_live_bytes"])
    return {
        "W38-42": dict(cpu_live=icon["ordinary_live"] + icon["codec_live"], gl_pack=icon["pack_bytes"],
                       pixel_path_delta=icon["pixel_and_path_bytes"] - old["pixel_and_path_bytes"]),
        "W43-50": dict(controlled_requests=loads, startup_peak_active=startup["result"]["peak"]),
        "W59-62": dict(gl_staging=cases[0]["retry_window"], cpu_at_upload=[c["ordinary_at_upload"] for c in cases]),
        "W63-66": dict(gl_unique=q["buffer_bytes"] + q["image_bytes"], repeated_references=27),
        "W67-69": dict(gl_dispatch=w["at_dispatch"], gl_retained=w["retained"]),
        "W70-71": dict(cpu_live=s["tracked_live_bytes"], pending=s["codec_pending_request_bytes"], gl_pack=f["pack_bytes"]),
    }


def main():
    contract = json.loads(CONTRACT.read_bytes())
    reports = [json.loads(verified(item)) for item in contract["inputs"]]
    for report in reports:
        check(report["status"].startswith("PASS") and report["A09_complete"] is False)
        verified(report["contract"])
        for log in report.get("logs", []):
            verified(log)
    trials = [json.loads(verified(run["report"])) for run in reports[-1]["runs"]]
    check(len(trials) == 2)
    result = reconcile(reports, trials[0])
    check(list(result) == contract["cases"] and result == reconcile(reports, trials[1]))
    controls = [
        (0, "results", "full_queue", "callbacks", 0, "jobs"),
        (2, "result", "peak"),
        (3, "result", "cases", 0, "restored"),
        (4, "result", "aliases", "buffer_bytes"),
        (5, "result", "transport"),
        (6, "runs", 0, "pending", "codec_pending_request_bytes"),
    ]
    for path in controls:
        changed = copy.deepcopy(reports)
        node = changed
        for key in path[:-1]:
            node = node[key]
        node[path[-1]] = 0
        try:
            reconcile(changed, trials[0])
        except ValueError:
            continue
        raise RuntimeError(path)
    print(json.dumps(dict(events=result, rejected_controls=len(controls), matching_runs=2)))


if __name__ == "__main__":
    main()
