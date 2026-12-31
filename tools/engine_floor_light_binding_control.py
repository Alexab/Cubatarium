"""Reject a real foreign-frame GPU light receipt on an isolated native floor trace excerpt."""
import argparse
from copy import deepcopy
from hashlib import sha256
import json
from pathlib import Path
import tempfile

from engine_bound_field_evidence import read_bound_field
from engine_build_provenance import file_hash
from engine_floor_light_reference import evaluate
from engine_s6_negative_archive import load_json, primary_checkout, scratch_build


ARCHIVE = "build/desktop-msvc/engine-bound-positive-floor-rgb-restored-20261120-native"
FILES = {
    "fixture.json": "bd2b0c3d87b6b0d7ae1f679f4a0a1d538b93acf90a9fcb2d0e20b220de040646",
    "fixture-floor-light-reference.json": "32d9ad9c18a695fb3322182758934a021879b614e5e2871f83e7fa425d4b95aa",
    "flight_sim_report.json": "d77c537f5aaf1b14dde771ba45c0d54574e19208210330deb5db3593a53d7c73",
    "logs/perf_20261120-021934_13952.jsonl": "54c1b28054e1a1f76f2f95c78b2ccbd0c26b0732df6a9b8a84d54ed79e6ecd7a",
}
EXCERPT_SHA256 = "340969d3edd9c451dba795419101f0441d66aba84805ff43c56a3c46c7c25f8f"
EPOCHS = (4860, 4845, 3490)
TARGET = (4860, 4860, 928, 315)
DONOR = (4845, 4845, 928, 315)
FIELD = "renderer_pixel_opaque_bound_field"


def identity(row):
    return (row["frame_epoch"], row["renderer_pixel_probe_id"], row["renderer_pixel_x"], row["renderer_pixel_y"])


def copy_excerpt(perf):
    """Retain every original pixel row in the three fixed coverage epochs."""
    frames = {epoch: [] for epoch in EPOCHS}
    samples = {}
    with perf.open("rb") as stream:
        for line in stream:
            if b'"renderer_pixel_probe"' not in line:
                continue
            row = json.loads(line)
            if row.get("kind") != "renderer_pixel_probe" or row["frame_epoch"] not in frames:
                continue
            frames[row["frame_epoch"]].append(line)
            key = identity(row)
            if key in (TARGET, DONOR):
                if key in samples:
                    raise ValueError("duplicate target or donor native paint")
                samples[key] = row, line
    data = b"".join(line for lines in frames.values() for line in lines)
    if sha256(data).hexdigest() != EXCERPT_SHA256 or samples.keys() != {TARGET, DONOR}:
        raise ValueError("the retained native excerpt or its chosen paint differs")
    return data, samples


def wrong_frame_binding(samples):
    receiver, _ = samples[TARGET]
    donor, _ = samples[DONOR]
    receiving_binding = read_bound_field(receiver)
    foreign_binding = read_bound_field(donor)
    if (receiving_binding is None or foreign_binding is None or
            {key for key in receiving_binding.keys() | foreign_binding.keys()
             if receiving_binding.get(key) != foreign_binding.get(key)} != {"frame_epoch"}):
        raise ValueError("the native pair must differ only by its binding frame")
    changed = deepcopy(receiver)
    changed[FIELD] = foreign_binding
    try:
        read_bound_field(changed)
    except ValueError as error:
        if str(error) == "bound field from another frame":
            return changed, receiving_binding, foreign_binding
        raise
    raise ValueError("native binding from another frame was accepted")


def replay(root):
    archive = primary_checkout(root) / ARCHIVE
    scene = load_json(archive / "fixture.json", FILES["fixture.json"])
    report = load_json(archive / "flight_sim_report.json", FILES["flight_sim_report.json"])
    field_certificate = "fixture-floor-light-reference.json"
    kept = load_json(archive / field_certificate, FILES[field_certificate])
    perf = Path(report["perf_jsonl"]).resolve()
    if perf.parent != (archive / "logs").resolve() or file_hash(perf) != FILES[perf.relative_to(archive).as_posix()]:
        raise ValueError("the retained production trace differs from the selected archive")
    full = evaluate(scene, perf)
    if full != kept or full["status"] != "PASS" or full["checked"] != 2974:
        raise ValueError("the native positive floor reference did not reproduce")
    excerpt, samples = copy_excerpt(perf)
    changed, receiving_binding, foreign_binding = wrong_frame_binding(samples)
    _, line = samples[TARGET]
    ending = b"\r\n" if line.endswith(b"\r\n") else b"\n"
    injected = json.dumps(changed, separators=(",", ":")).encode("utf-8") + ending
    if excerpt.count(line) != 1:
        raise ValueError("the isolated fault must affect exactly one native paint")
    fault_trace = excerpt.replace(line, injected, 1)

    own_build = scratch_build(root)
    with tempfile.TemporaryDirectory(prefix="s6-03-floor-binding-", dir=own_build) as scratch_name:
        scratch = Path(scratch_name).resolve()
        if scratch.parent != own_build:
            raise ValueError("the scratch path escapes the isolated build")
        trace = scratch / "floor-paints.jsonl"
        trace.write_bytes(excerpt)
        if trace.samefile(perf):
            raise ValueError("the copied input aliases the retained trace")
        positive = evaluate(scene, trace)
        if positive["status"] != "PASS" or positive["checked"] != 138 or positive["source_counts"]["bound_gpu"] != 138:
            raise ValueError("the fixed excerpt lacks positive draw-bound coverage")
        try:
            trace.write_bytes(fault_trace)
            negative = evaluate(scene, trace)
        finally:
            trace.write_bytes(excerpt)
        if negative != {"status": "FAIL", "reason": "malformed_floor_reference_trace"}:
            raise ValueError(f"production floor reducer missed the native binding swap: {negative}")
        restored = evaluate(scene, trace)
        if file_hash(trace) != EXCERPT_SHA256 or restored != positive:
            raise ValueError("restored native excerpt differs from its complete positive verdict")
    if any(file_hash(archive / name) != digest for name, digest in FILES.items()):
        raise ValueError("a retained historical input changed during the isolated replay")
    return dict(schema="engine-s6-03-native-floor-frame-binding-negative.v1", status="PASS",
                source_archive=ARCHIVE, source_sha256=FILES, sealed_full_positive=full, excerpt_epochs=EPOCHS,
                excerpt_sha256=EXCERPT_SHA256, excerpt_positive=positive,
                target=TARGET, donor=DONOR, original_binding=receiving_binding, wrong_binding=foreign_binding,
                fault_trace_sha256=sha256(fault_trace).hexdigest(), changed_rows=1, changed_binding_fields=["frame_epoch"],
                binding_rejection="bound field from another frame", production_rejection=negative,
                restored_excerpt_sha256=EXCERPT_SHA256, restored_positive_equal=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()
    print(json.dumps(replay(Path(__file__).resolve().parents[1]), indent=2))
