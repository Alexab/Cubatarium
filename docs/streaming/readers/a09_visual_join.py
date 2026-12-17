"""Reconcile selected A09 evidence without upgrading native gate verdicts."""
import hashlib
import json
from pathlib import Path

D = Path(__file__).resolve().parents[1]


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verified(ref):
    path = Path(ref["path"])
    if digest(path) != ref["sha256"]:
        raise ValueError(path)
    return path


def match(row, expected):
    return row["kind"] == "spike" and all(row[k] == value for k, value in expected.items())


def main():
    if not __debug__:
        raise RuntimeError("Run with assertions enabled")
    receipts = {}
    inputs = {}
    for key in ("VISUAL", "LEGACY", "ACTORS", "APPEARANCE", "RIGS", "POSE", "COLD",
                "SKIN_UPLOAD", "CARRIER", "CUBE", "EQUIPMENT_METADATA", "FALLBACK"):
        suffix = "ACCEPTANCE" if key == "LEGACY" else "PROGRESS"
        path = D / f"S4_02_A09_{key}_{suffix}_2026_12_13.json"
        doc = read(path)
        inputs[path.name] = digest(path)
        receipts[key] = doc
        for ref in doc.get("reports", []):
            verified(ref)
        if "verification" in doc:
            verified(doc["verification"])
        if "required_postcommit_witness" in doc:
            witness = doc["required_postcommit_witness"]
            saved = read(Path(witness["path"]))
            assert saved["status"] == witness["status"] and verified(saved["receipt"]) == path
    visual = receipts["VISUAL"]["result"]
    reports = [read(verified(r)) for r in receipts["COLD"]["reports"]]
    sections = visual["fixture_cases"]
    assert len(set(sections)) == len(sections) == 13 and len(reports) == 2
    rows = {}
    for i, section in enumerate(sections, 38):
        cert, = D.glob(f"S4_02_E12_W{i}_*CERTIFICATE*.json")
        assert "PASS_E12_OPEN" in read(cert)["status"]
        for report in reports:
            assert report["status"] == report[section]["status"] == "PASS"
            assert report["selected_final_live"] == 0
        rows[f"W{i}"] = dict(section=section, certificate=cert.name, sha256=digest(cert))
    actor = visual["actor"]
    assert actor["foot_observations"] == 240 and actor["diagnostic_observed"]
    for key in ("ACTORS", "APPEARANCE", "RIGS"):
        sample = receipts[key]["result"]["phases"]["frame-60"]
        assert sample["supported"] and sample["visuals"] and sample["poses"]
    for ref in receipts["CARRIER"]["reports"][:2]:
        report = read(verified(ref))
        queued = report["legacy_owners"]["queued"]
        assert report["status"] == "PASS" and queued["supported"] and not queued["unknown"]
        assert min(queued[k] for k in ("equipment", "fp", "queued")) > 0
    logs = [r for r in visual["refs"] if Path(r["path"]).name.startswith("perf_")]
    assert len(logs) == 2
    routes = {}
    fields = ("rim_witness_latched visual_holes near_focus_holes focus_visual_missing_mesh_n "
              "near_focus_hole_probe_witness_valid focus_miss_mesh_dirty focus_miss_build_in_flight "
              "focus_miss_pending_gpu_apply").split()
    for key, ref in zip(("stock", "cpu"), logs):
        route = visual["paths"][key]
        assert set(visual["required"][key].values()) == {"PASS"}
        assert not route["legacy_pass"] and route["legacy_failed"] and route["aggregate"] == "UNTESTED"
        expected = {x["frame_epoch"]: x for x in route["tail"]}
        assert len(expected) == 5
        samples, periods = [], []
        with verified(ref).open(encoding="utf-8") as stream:
            for line in stream:
                if '"spike"' not in line and '"period"' not in line:
                    continue
                row = json.loads(line)
                target = expected.get(row.get("frame_epoch"))
                if target and row["kind"] == "period" and all(row[k] == v for k,v in target.items()):
                    periods.append(dict(target, **{k: row[k] for k in fields}))
                if not target or not match(row, target):
                    continue
                assert not match(dict(row, kind="period"), target)
                assert not match(dict(row, miss_cx=row["miss_cx"]+1), target)
                samples.append(dict(target, **{k: row[k] for k in fields}))
        assert [x["frame_epoch"] for x in periods] == list(expected), key
        frames = [x["frame_epoch"] for x in samples]
        assert len(frames) == len(set(frames))
        missing = sorted(set(expected) - set(frames))
        routes[key] = dict(log=ref, samples=samples, periods=periods, missing_spikes=missing, failed=route["legacy_failed"], aggregate=route["aggregate"])
    result = dict(status="INCOMPLETE" if any(r["missing_spikes"] for r in routes.values()) else "SCOPED_JOIN_ONLY", rows=rows, inputs=inputs, routes=routes,
                  foot_observations=actor["foot_observations"], actor_exit=actor["exit_code"])
    output = Path(read(D / "S4_02_A09_VISUAL_JOIN_2026_12_13.json")["output"])
    output.write_text(json.dumps(result, indent=2)+"\n", encoding="utf-8")
    print(len(rows), {k: len(v["samples"]) for k,v in routes.items()})


if __name__ == "__main__":
    main()
